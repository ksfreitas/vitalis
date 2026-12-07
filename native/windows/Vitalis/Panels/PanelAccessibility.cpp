#include "PanelAccessibility.h"

#include "Platform/PanelSizing.h"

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

// Class name of the panel window (PanelWindow.cpp).
constexpr wchar_t kPanelClassName[] = L"Vitalis.Panel";
// The longest a provider call waits for the window thread (the window may be busy with a paint).
constexpr UINT kCallTimeoutMs = 2000;
// The index of the root element. The items are 0 .. n-1 in the snapshot.
constexpr int kRootIndex = -1;
// The index that marks "no element" in Navigate.
constexpr int kNoTarget = -2;

// One value per panel window in this process, so the runtime ids of two panels never match.
std::atomic<int> gNextInstance{1};

// The HRESULTs of the UI Automation error codes (the SDK writes them as unsigned constants).
constexpr HRESULT kElementGone = static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE);
constexpr HRESULT kInvalidOperation = static_cast<HRESULT>(UIA_E_INVALIDOPERATION);

// The control type of an item; the root (null item) is the window.
long ControlTypeOf(const A11yItem* item)
{
    if (item == nullptr) {
        return UIA_WindowControlTypeId;
    }
    switch (item->role) {
    case A11yRole::RadioButton:
        return UIA_RadioButtonControlTypeId;
    case A11yRole::Image:
        return UIA_ImageControlTypeId;
    case A11yRole::ListItem:
        return UIA_ListItemControlTypeId;
    case A11yRole::Text:
        break;
    }
    return UIA_TextControlTypeId;
}

// The range buttons and the list rows are the selectable items: they have the Invoke and SelectionItem patterns.
bool HasSelectionPatterns(const A11yItem* item)
{
    return item != nullptr && (item->role == A11yRole::RadioButton || item->role == A11yRole::ListItem);
}

// The HRESULT of a call: S_OK when the window thread served it, the element-gone error when it did not.
HRESULT ResultOf(bool served)
{
    return served ? S_OK : kElementGone;
}

// The index of the item that has the keyboard focus in a snapshot, or -1 when no item has it (the focus is outside the panel).
int FocusedIndexOf(const std::vector<A11yItem>& items)
{
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].focused) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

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

// A UIA rectangle from the edges, in screen pixels.
UiaRect RectOf(double left, double top, double right, double bottom)
{
    return UiaRect{left, top, right - left, bottom - top};
}

// One element of a panel: the root (index kRootIndex) or one item (its index in the snapshot). It keeps no content: every
// property is read from a snapshot that the window thread takes when the call comes. Reference counted, as COM requires.
class PanelElement final : public IRawElementProviderSimple,
                           public IRawElementProviderFragment,
                           public IRawElementProviderFragmentRoot,
                           public IInvokeProvider,
                           public ISelectionItemProvider {
public:
    PanelElement(HWND window, int index, int instance) : window_(window), index_(index), instance_(instance) {}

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
        } else if (riid == __uuidof(IInvokeProvider)) {
            *ppv = static_cast<IInvokeProvider*>(this);
        } else if (riid == __uuidof(ISelectionItemProvider)) {
            *ppv = static_cast<ISelectionItemProvider*>(this);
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
        if (patternId != UIA_InvokePatternId && patternId != UIA_SelectionItemPatternId) {
            return S_OK;
        }
        PanelA11yCapture capture;
        const A11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        // Only the range buttons and the list rows have the patterns: Invoke selects them, SelectionItem shows which one is
        // selected.
        if (!HasSelectionPatterns(item)) {
            return S_OK;
        }
        if (patternId == UIA_InvokePatternId) {
            *pRetVal = static_cast<IInvokeProvider*>(this);
        } else {
            *pRetVal = static_cast<ISelectionItemProvider*>(this);
        }
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        VariantInit(pRetVal);
        PanelA11yCapture capture;
        const A11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        switch (propertyId) {
        case UIA_ControlTypePropertyId:
            SetLong(pRetVal, ControlTypeOf(item));
            return S_OK;
        case UIA_NamePropertyId:
            return SetString(pRetVal, item != nullptr ? item->name : capture.rootName);
        case UIA_IsControlElementPropertyId:
        case UIA_IsContentElementPropertyId:
        case UIA_IsEnabledPropertyId:
            SetBool(pRetVal, true);
            return S_OK;
        case UIA_IsKeyboardFocusablePropertyId:
            SetBool(pRetVal, item != nullptr && item->focusable);
            return S_OK;
        case UIA_HasKeyboardFocusPropertyId:
            // The keyboard focus is on this item (the root never has it; its child does).
            SetBool(pRetVal, item != nullptr && item->focused);
            return S_OK;
        case UIA_IsOffscreenPropertyId:
            SetBool(pRetVal, false);
            return S_OK;
        case UIA_SelectionItemIsSelectedPropertyId:
            SetBool(pRetVal, item != nullptr && item->selected);
            return S_OK;
        case UIA_FrameworkIdPropertyId:
            return SetString(pRetVal, L"Win32");
        case UIA_ClassNamePropertyId:
            if (item == nullptr) {
                return SetString(pRetVal, kPanelClassName);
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
        PanelA11yCapture capture;
        const A11yItem* item = nullptr;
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
            *pRetVal = static_cast<IRawElementProviderFragment*>(new PanelElement(window_, target, instance_));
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
        PanelA11yCapture capture;
        const A11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        SAFEARRAY* ids = SafeArrayCreateVector(VT_I4, 0, 3);
        if (ids == nullptr) {
            return E_OUTOFMEMORY;
        }
        const LONG values[3] = {static_cast<LONG>(UiaAppendRuntimeId), static_cast<LONG>(instance_),
                                static_cast<LONG>(index_ + 1)};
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
        PanelA11yCapture capture;
        const A11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        const RECT& window = capture.windowRect;
        if (item == nullptr) {
            *pRetVal = RectOf(window.left, window.top, window.right, window.bottom);
            return S_OK;
        }
        const PanelRect pixels =
            A11yRectToPixels(item->rect, capture.dpi, PanelRect{window.left, window.top, 0, 0});
        *pRetVal = RectOf(pixels.left, pixels.top, pixels.right, pixels.bottom);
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
        PanelA11yCapture capture;
        const A11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        // Focus moves to a range button, the chart or a list row: the focus stop, which then shows its focus ring.
        if (item == nullptr || !item->focusable) {
            return S_OK;
        }
        if (item->role == A11yRole::RadioButton) {
            return ResultOf(PanelA11yCall(window_, PanelA11yRequest::Action::FocusRange, item->rangeIndex));
        }
        if (item->role == A11yRole::Image) {
            return ResultOf(PanelA11yCall(window_, PanelA11yRequest::Action::FocusChart, 0));
        }
        if (item->role == A11yRole::ListItem) {
            return ResultOf(PanelA11yCall(window_, PanelA11yRequest::Action::FocusRow, item->rowIndex));
        }
        return S_OK;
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
        *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(new PanelElement(window_, kRootIndex, instance_));
        return S_OK;
    }

    // IRawElementProviderFragmentRoot
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = nullptr;
        PanelA11yCapture capture;
        const A11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        const RECT& window = capture.windowRect;
        for (std::size_t i = 0; i < capture.items.size(); ++i) {
            const PanelRect pixels =
                A11yRectToPixels(capture.items[i].rect, capture.dpi, PanelRect{window.left, window.top, 0, 0});
            if (x >= pixels.left && x < pixels.right && y >= pixels.top && y < pixels.bottom) {
                *pRetVal = static_cast<IRawElementProviderFragment*>(
                    new PanelElement(window_, static_cast<int>(i), instance_));
                return S_OK;
            }
        }
        if (x >= window.left && x < window.right && y >= window.top && y < window.bottom) {
            *pRetVal = static_cast<IRawElementProviderFragment*>(new PanelElement(window_, kRootIndex, instance_));
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = nullptr;
        PanelA11yCapture capture;
        const A11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        // The item that has the keyboard focus in this snapshot; none when the focus is outside the panel.
        const int focused = FocusedIndexOf(capture.items);
        if (focused >= 0) {
            *pRetVal = static_cast<IRawElementProviderFragment*>(new PanelElement(window_, focused, instance_));
        }
        return S_OK;
    }

    // IInvokeProvider
    HRESULT STDMETHODCALLTYPE Invoke() override { return SelectThisRange(); }

    // ISelectionItemProvider
    HRESULT STDMETHODCALLTYPE Select() override { return SelectThisRange(); }

    HRESULT STDMETHODCALLTYPE AddToSelection() override { return SelectThisRange(); }

    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override
    {
        // One range is always selected, so a range cannot be deselected.
        return kInvalidOperation;
    }

    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        PanelA11yCapture capture;
        const A11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        *pRetVal = item != nullptr && item->selected ? TRUE : FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_SelectionContainer(IRawElementProviderSimple** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = nullptr;
        return S_OK;
    }

private:
    // The snapshot of the panel from the window thread and this element's item in it (null for the root). Fails when
    // the window is gone or the item has left the panel.
    HRESULT Resolve(PanelA11yCapture& capture, const A11yItem*& item) const
    {
        item = nullptr;
        if (!PanelA11yCall(window_, PanelA11yRequest::Action::Capture, 0, &capture)) {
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

    // Invoke and Select on a range button or a list row: the same change as a click on it.
    HRESULT SelectThisRange()
    {
        PanelA11yCapture capture;
        const A11yItem* item = nullptr;
        const HRESULT hr = Resolve(capture, item);
        if (FAILED(hr)) {
            return hr;
        }
        if (item != nullptr && item->role == A11yRole::RadioButton) {
            return ResultOf(PanelA11yCall(window_, PanelA11yRequest::Action::SelectRange, item->rangeIndex));
        }
        if (item != nullptr && item->role == A11yRole::ListItem) {
            return ResultOf(PanelA11yCall(window_, PanelA11yRequest::Action::SelectRow, item->rowIndex));
        }
        return kInvalidOperation;
    }

    HWND window_;
    int index_;
    int instance_;
    std::atomic<ULONG> refs_{1};
};

}  // namespace

void PanelA11yRequest::Release()
{
    if (refs_.fetch_sub(1) == 1) {
        delete this;
    }
}

UINT PanelA11yMessage()
{
    static const UINT message = RegisterWindowMessageW(L"Vitalis.PanelA11yRequest");
    return message;
}

bool PanelA11yCall(HWND window, PanelA11yRequest::Action action, std::size_t index, PanelA11yCapture* snapshot)
{
    if (window == nullptr) {
        return false;
    }
    // One reference for this call; the message gets the second one, released by the window thread (WindowProc).
    PanelA11yRequest* request = new (std::nothrow) PanelA11yRequest();
    if (request == nullptr) {
        return false;
    }
    request->action = action;
    request->index = index;
    request->AddRef();
    DWORD_PTR result = 0;
    const LRESULT sent = SendMessageTimeoutW(window, PanelA11yMessage(), 0, reinterpret_cast<LPARAM>(request),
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

PanelAccessibility::PanelAccessibility(HWND window)
    : window_(window), instance_(gNextInstance.fetch_add(1))
{
}

PanelAccessibility::~PanelAccessibility() = default;

LRESULT PanelAccessibility::Return(WPARAM wParam, LPARAM lParam)
{
    if (!root_) {
        root_.Attach(static_cast<IRawElementProviderSimple*>(new PanelElement(window_, kRootIndex, instance_)));
    }
    return UiaReturnRawElementProvider(window_, wParam, lParam, root_.Get());
}

void PanelAccessibility::Disconnect()
{
    // A null provider for this window disconnects it: UI Automation releases the references it holds (F-F14).
    if (root_) {
        static_cast<void>(UiaReturnRawElementProvider(window_, 0, 0, nullptr));
    }
}

bool PanelAccessibility::CopyCached(std::uint64_t generation, PanelA11yCapture& capture) const
{
    if (!cachedValid_ || cachedGeneration_ != generation) {
        return false;
    }
    capture.items = cachedItems_;
    capture.rootName = cachedRootName_;
    return true;
}

void PanelAccessibility::StoreCached(std::uint64_t generation, const PanelA11yCapture& capture)
{
    cachedItems_ = capture.items;
    cachedRootName_ = capture.rootName;
    cachedGeneration_ = generation;
    cachedValid_ = true;
}

void PanelAccessibility::RaiseIfChanged(const PanelA11yCapture& capture)
{
    if (!root_ || !UiaClientsAreListening()) {
        return;
    }
    const int focused = FocusedIndexOf(capture.items);
    const A11yFingerprint current = FingerprintOf(capture.rootName, capture.items);
    if (!baselined_) {
        // The first state seen is the baseline: the client read the text it asked for, so nothing is announced.
        baselined_ = true;
        raised_ = current;
        focusRaised_ = focused;
        return;
    }
    if (focused != focusRaised_) {
        // The keyboard focus moved. A focus that left the panel has no element to name, so it raises nothing.
        focusRaised_ = focused;
        if (focused >= 0) {
            ComPtr<IRawElementProviderSimple> element;
            element.Attach(static_cast<IRawElementProviderSimple*>(new PanelElement(window_, focused, instance_)));
            static_cast<void>(UiaRaiseAutomationEvent(element.Get(), UIA_AutomationFocusChangedEventId));
        }
    }
    const std::uint64_t nowMs = GetTickCount64();
    if (ShouldRaiseA11yEvent(raised_, current, lastRaiseMs_, nowMs) == A11yEventKind::None) {
        return;
    }
    // Both kinds raise the same event: the client re-reads the children. Only the text kind is held back by the interval.
    raised_ = current;
    lastRaiseMs_ = nowMs;
    static_cast<void>(UiaRaiseStructureChangedEvent(root_.Get(), StructureChangeType_ChildrenInvalidated, nullptr, 0));
}

}  // namespace vitalis
