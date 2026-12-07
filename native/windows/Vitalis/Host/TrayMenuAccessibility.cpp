#include "TrayMenuAccessibility.h"

#include <oleauto.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <utility>

#pragma comment(lib, "UIAutomationCore.lib")
#pragma comment(lib, "oleaut32.lib")

namespace vitalis {
namespace {

using Microsoft::WRL::ComPtr;

// The longest a provider call waits for the window thread (the window may be busy with a paint).
constexpr UINT kCallTimeoutMs = 2000;
// The index of the root element. The items are 0 .. n-1 in the snapshot.
constexpr int kRootIndex = -1;
// The index that marks "no element" in Navigate.
constexpr int kNoTarget = -2;
// The class name of the menu window (TrayMenuWindow.cpp).
constexpr wchar_t kMenuClassName[] = L"Vitalis.TrayMenu";

// One value per menu in this process, so the runtime ids of two menus never match.
std::atomic<int> gNextInstance{1};

// The HRESULTs of the UI Automation error codes (the SDK writes them as unsigned constants).
constexpr HRESULT kElementGone = static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE);
constexpr HRESULT kInvalidOperation = static_cast<HRESULT>(UIA_E_INVALIDOPERATION);

HRESULT SetString(VARIANT* out, const std::wstring& text)
{
    out->vt = VT_BSTR;
    out->bstrVal = SysAllocStringLen(text.data(), static_cast<UINT>(text.size()));
    return out->bstrVal != nullptr ? S_OK : E_OUTOFMEMORY;
}

void SetBool(VARIANT* out, bool value)
{
    out->vt = VT_BOOL;
    out->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
}

void SetLong(VARIANT* out, LONG value)
{
    out->vt = VT_I4;
    out->lVal = value;
}

// One element of the menu: the root (index kRootIndex) or one item. It keeps no content: every property is read from a
// snapshot that the window thread takes when the call comes. Reference counted, as COM requires.
class MenuElement final : public IRawElementProviderSimple,
                          public IRawElementProviderFragment,
                          public IRawElementProviderFragmentRoot,
                          public IInvokeProvider {
public:
    MenuElement(HWND window, int index, int instance)
        : window_(window), index_(index), instance_(instance)
    {
    }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
    {
        if (ppv == nullptr) {
            return E_POINTER;
        }
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragmentRoot) && index_ == kRootIndex) {
            *ppv = static_cast<IRawElementProviderFragmentRoot*>(this);
        } else if (riid == __uuidof(IInvokeProvider) && index_ != kRootIndex) {
            *ppv = static_cast<IInvokeProvider*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG count = --refs_;
        if (count == 0) {
            delete this;
        }
        return count;
    }

    // IRawElementProviderSimple
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = ProviderOptions_ServerSideProvider;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID patternId, IUnknown** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = nullptr;
        if (patternId != UIA_InvokePatternId || index_ == kRootIndex) {
            return S_OK;
        }
        // Only the items have the Invoke pattern; the root has none.
        *pRetVal = static_cast<IInvokeProvider*>(this);
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        VariantInit(pRetVal);
        TrayMenuA11yCapture capture;
        const TrayMenuA11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        switch (propertyId) {
        case UIA_ControlTypePropertyId:
            SetLong(pRetVal, item != nullptr ? UIA_MenuItemControlTypeId : UIA_MenuControlTypeId);
            return S_OK;
        case UIA_NamePropertyId:
            return SetString(pRetVal, item != nullptr ? item->name : capture.rootName);
        case UIA_IsControlElementPropertyId:
        case UIA_IsContentElementPropertyId:
        case UIA_IsEnabledPropertyId:
            SetBool(pRetVal, true);
            return S_OK;
        case UIA_IsKeyboardFocusablePropertyId:
            SetBool(pRetVal, item != nullptr);
            return S_OK;
        case UIA_HasKeyboardFocusPropertyId:
            SetBool(pRetVal, item != nullptr && item->focused);
            return S_OK;
        case UIA_IsOffscreenPropertyId:
            SetBool(pRetVal, false);
            return S_OK;
        case UIA_FrameworkIdPropertyId:
            return SetString(pRetVal, L"Win32");
        case UIA_ClassNamePropertyId:
            if (item == nullptr) {
                return SetString(pRetVal, kMenuClassName);
            }
            return S_OK;
        case UIA_NativeWindowHandlePropertyId:
            if (item == nullptr) {
                SetLong(pRetVal, static_cast<LONG>(reinterpret_cast<INT_PTR>(window_)));
            }
            return S_OK;
        default:
            return S_OK;  // VT_EMPTY: the property is not supported
        }
    }

    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = nullptr;
        return S_OK;
    }

    // IRawElementProviderFragment
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = nullptr;
        TrayMenuA11yCapture capture;
        const TrayMenuA11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        const int count = static_cast<int>(capture.items.size());
        int target = kNoTarget;
        if (index_ == kRootIndex) {
            if (direction == NavigateDirection_FirstChild && count > 0) {
                target = 0;
            } else if (direction == NavigateDirection_LastChild && count > 0) {
                target = count - 1;
            }
        } else {
            switch (direction) {
            case NavigateDirection_Parent:
                target = kRootIndex;
                break;
            case NavigateDirection_NextSibling:
                if (index_ + 1 < count) {
                    target = index_ + 1;
                }
                break;
            case NavigateDirection_PreviousSibling:
                if (index_ > 0) {
                    target = index_ - 1;
                }
                break;
            default:
                break;
            }
        }
        if (target != kNoTarget) {
            *pRetVal = static_cast<IRawElementProviderFragment*>(new MenuElement(window_, target, instance_));
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = nullptr;
        if (index_ == kRootIndex) {
            return S_OK;  // a fragment root has no runtime id
        }
        SAFEARRAY* ids = SafeArrayCreateVector(VT_I4, 0, 3);
        if (ids == nullptr) {
            return E_OUTOFMEMORY;
        }
        const LONG values[3] = {static_cast<LONG>(UiaAppendRuntimeId), static_cast<LONG>(instance_), static_cast<LONG>(index_ + 1)};
        for (LONG position = 0; position < 3; ++position) {
            LONG value = values[position];
            SafeArrayPutElement(ids, &position, &value);
        }
        *pRetVal = ids;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        TrayMenuA11yCapture capture;
        const TrayMenuA11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        const RECT& rect = item != nullptr ? item->rect : capture.windowRect;
        *pRetVal = UiaRect{static_cast<double>(rect.left), static_cast<double>(rect.top),
                           static_cast<double>(rect.right - rect.left), static_cast<double>(rect.bottom - rect.top)};
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetFocus() override
    {
        if (index_ == kRootIndex) {
            return S_OK;
        }
        return TrayMenuA11yCall(window_, TrayMenuA11yRequest::Action::Focus, static_cast<std::size_t>(index_)) ? S_OK : kElementGone;
    }

    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        if (index_ == kRootIndex) {
            AddRef();
            *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(this);
            return S_OK;
        }
        *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(new MenuElement(window_, kRootIndex, instance_));
        return S_OK;
    }

    // IRawElementProviderFragmentRoot
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = nullptr;
        TrayMenuA11yCapture capture;
        const TrayMenuA11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        for (std::size_t i = 0; i < capture.items.size(); ++i) {
            const RECT& rect = capture.items[i].rect;
            if (x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom) {
                *pRetVal = static_cast<IRawElementProviderFragment*>(new MenuElement(window_, static_cast<int>(i), instance_));
                return S_OK;
            }
        }
        const RECT& window = capture.windowRect;
        if (x >= window.left && x < window.right && y >= window.top && y < window.bottom) {
            *pRetVal = static_cast<IRawElementProviderFragment*>(new MenuElement(window_, kRootIndex, instance_));
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = nullptr;
        TrayMenuA11yCapture capture;
        const TrayMenuA11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        for (std::size_t i = 0; i < capture.items.size(); ++i) {
            if (capture.items[i].focused) {
                *pRetVal = static_cast<IRawElementProviderFragment*>(new MenuElement(window_, static_cast<int>(i), instance_));
                break;
            }
        }
        return S_OK;
    }

    // IInvokeProvider: the same as a click on the item.
    HRESULT STDMETHODCALLTYPE Invoke() override
    {
        if (index_ < 0) {
            return kInvalidOperation;
        }
        return TrayMenuA11yCall(window_, TrayMenuA11yRequest::Action::Invoke, static_cast<std::size_t>(index_)) ? S_OK : kElementGone;
    }

private:
    // The snapshot of the menu from the window thread and this element's item in it (null for the root). Fails when the
    // window is gone or the item has left the menu.
    HRESULT Resolve(TrayMenuA11yCapture& capture, const TrayMenuA11yItem*& item) const
    {
        item = nullptr;
        // The window thread fills the snapshot in the request, which the call moves into capture after the window has returned.
        // The request never holds the address of capture, so a timed-out call leaves nothing for the window thread to write.
        if (!TrayMenuA11yCall(window_, TrayMenuA11yRequest::Action::Capture, 0, &capture)) {
            return kElementGone;
        }
        if (index_ == kRootIndex) {
            return S_OK;
        }
        if (index_ < 0 || static_cast<std::size_t>(index_) >= capture.items.size()) {
            return kElementGone;
        }
        item = &capture.items[static_cast<std::size_t>(index_)];
        return S_OK;
    }

    HWND window_;
    int index_;
    int instance_;
    std::atomic<ULONG> refs_{1};
};

}  // namespace

UINT TrayMenuA11yMessage()
{
    static const UINT message = RegisterWindowMessageW(L"Vitalis.TrayMenuRequest");
    return message;
}

void TrayMenuA11yRequest::Release()
{
    if (refs_.fetch_sub(1) == 1) {
        delete this;
    }
}

bool TrayMenuA11yCall(HWND window, TrayMenuA11yRequest::Action action, std::size_t index, TrayMenuA11yCapture* snapshot)
{
    if (window == nullptr) {
        return false;
    }
    // One reference for this call; the message gets the second one, released by the window thread (WindowProc).
    TrayMenuA11yRequest* request = new (std::nothrow) TrayMenuA11yRequest();
    if (request == nullptr) {
        return false;
    }
    request->action = action;
    request->index = index;
    request->AddRef();
    DWORD_PTR result = 0;
    const LRESULT sent = SendMessageTimeoutW(window, TrayMenuA11yMessage(), 0, reinterpret_cast<LPARAM>(request),
                                             SMTO_ABORTIFHUNG, kCallTimeoutMs, &result);
    bool served = false;
    if (sent != 0) {
        // The window thread has finished with the request, so its fields may be read.
        served = request->ok;
        if (served && snapshot != nullptr) {
            *snapshot = std::move(request->capture);
        }
    } else {
        // Timed out or hung: the window thread may still reach the request later. It is marked cancelled and nothing is read.
        request->cancelled.store(true);
    }
    request->Release();
    return served;
}

TrayMenuAccessibility::TrayMenuAccessibility(HWND window)
    : window_(window), instance_(gNextInstance.fetch_add(1))
{
}

TrayMenuAccessibility::~TrayMenuAccessibility() = default;

LRESULT TrayMenuAccessibility::Return(WPARAM wParam, LPARAM lParam)
{
    if (!root_) {
        root_.Attach(static_cast<IRawElementProviderSimple*>(new MenuElement(window_, kRootIndex, instance_)));
    }
    return UiaReturnRawElementProvider(window_, wParam, lParam, root_.Get());
}

void TrayMenuAccessibility::RaiseFocus(std::size_t index)
{
    // No client listening: nothing is built and nothing is raised.
    if (!root_ || !UiaClientsAreListening()) {
        return;
    }
    ComPtr<IRawElementProviderSimple> element;
    element.Attach(static_cast<IRawElementProviderSimple*>(new MenuElement(window_, static_cast<int>(index), instance_)));
    static_cast<void>(UiaRaiseAutomationEvent(element.Get(), UIA_AutomationFocusChangedEventId));
}

}  // namespace vitalis
