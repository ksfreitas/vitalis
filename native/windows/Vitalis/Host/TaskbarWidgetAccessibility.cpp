#include "TaskbarWidgetAccessibility.h"

#include "Platform/Strings.h"
#include "StringIds.h"

#include <oleauto.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "UIAutomationCore.lib")
#pragma comment(lib, "oleaut32.lib")

namespace vitalis::host {

// The state that the root and the items share. The UI thread writes it (Update, SetWidgetVisible, Disconnect, RunInvoke); UI
// Automation calls read it on their own threads. Every access takes the mutex.
struct TaskbarWidgetAccessibilityState {
    std::mutex mutex;
    HWND window = nullptr;                // the widget window: its rectangle, and the target of the invoke message
    std::wstring rootName;                // IDS_WIDGET_LIST_NAME in the language of the system, loaded once
    int instance = 0;                     // part of the runtime ids of this widget's items; unique in this process
    std::vector<AccessibleItem> items;    // in display order
    bool alive = true;                    // false after Disconnect: every element then reports gone
    bool visible = false;                 // the widget window is shown (SetWidgetVisible); hidden until the host says so
};

namespace {

using Microsoft::WRL::ComPtr;

// The slot of the root element. The layout slots are 0 .. 65535, so -1 never names an item.
constexpr int kRootSlot = -1;
// The slot that marks "no element" in Navigate.
constexpr int kNoTarget = -2;
// The class name the root reports: the window class of TaskbarWidgetWindow.cpp.
constexpr wchar_t kWidgetClassName[] = L"Vitalis.TaskbarWidget";
// The HRESULTs of the UI Automation error codes (the SDK writes them as unsigned constants).
constexpr HRESULT kElementGone = static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE);
constexpr HRESULT kInvalidOperation = static_cast<HRESULT>(UIA_E_INVALIDOPERATION);

// One value per widget in this process, so the runtime ids of two widgets never match.
std::atomic<int> gNextInstance{1};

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

bool SameRect(const RECT& a, const RECT& b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

// One element of the widget: the root (slot kRootSlot) or one item, bound to the slot of its indicator. The element keeps no
// content: every property is read from the shared state when the call comes, at the item the slot names now. When the slot is
// no longer listed, the element reports gone. Reference counted, as COM requires.
class WidgetElement final : public IRawElementProviderSimple,
                            public IRawElementProviderFragment,
                            public IRawElementProviderFragmentRoot,
                            public IInvokeProvider {
public:
    WidgetElement(std::shared_ptr<TaskbarWidgetAccessibilityState> state, int slot) : state_(std::move(state)), slot_(slot) {}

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
        } else if (riid == __uuidof(IRawElementProviderFragmentRoot) && slot_ == kRootSlot) {
            *ppv = static_cast<IRawElementProviderFragmentRoot*>(this);
        } else if (riid == __uuidof(IInvokeProvider) && slot_ != kRootSlot) {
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
        // Only the items have the Invoke pattern.
        if (patternId != UIA_InvokePatternId || slot_ == kRootSlot) {
            return S_OK;
        }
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
        std::lock_guard<std::mutex> lock(state_->mutex);
        const AccessibleItem* item = nullptr;
        const HRESULT hr = Locate(item);
        if (FAILED(hr)) {
            return hr;
        }
        const bool isRoot = item == nullptr;
        switch (propertyId) {
        case UIA_ControlTypePropertyId:
            SetLong(pRetVal, isRoot ? UIA_ListControlTypeId : UIA_ListItemControlTypeId);
            return S_OK;
        case UIA_NamePropertyId:
            // The name is read now, so it carries the current value text.
            return SetString(pRetVal, isRoot ? state_->rootName : item->name);
        case UIA_IsControlElementPropertyId:
        case UIA_IsContentElementPropertyId:
        case UIA_IsEnabledPropertyId:
            SetBool(pRetVal, true);
            return S_OK;
        case UIA_IsKeyboardFocusablePropertyId:
        case UIA_HasKeyboardFocusPropertyId:
            // The widget never takes keyboard focus.
            SetBool(pRetVal, false);
            return S_OK;
        case UIA_IsOffscreenPropertyId:
            // Offscreen while the widget window is hidden (SetWidgetVisible).
            SetBool(pRetVal, !state_->visible);
            return S_OK;
        case UIA_FrameworkIdPropertyId:
            return SetString(pRetVal, L"Win32");
        case UIA_ClassNamePropertyId:
            if (isRoot) {
                return SetString(pRetVal, kWidgetClassName);
            }
            return S_OK;
        case UIA_NativeWindowHandlePropertyId:
            if (isRoot) {
                SetLong(pRetVal, static_cast<LONG>(reinterpret_cast<INT_PTR>(state_->window)));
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
        std::lock_guard<std::mutex> lock(state_->mutex);
        const AccessibleItem* item = nullptr;
        const HRESULT hr = Locate(item);
        if (FAILED(hr)) {
            return hr;
        }
        const int count = static_cast<int>(state_->items.size());
        // The target is a slot, so the element it yields stays bound to that indicator.
        int target = kNoTarget;
        if (slot_ == kRootSlot) {
            if (direction == NavigateDirection_FirstChild && count > 0) {
                target = state_->items.front().slot;
            } else if (direction == NavigateDirection_LastChild && count > 0) {
                target = state_->items.back().slot;
            }
        } else {
            // Locate found the slot, so it has a position in the list.
            const int position = PositionOf(slot_);
            switch (direction) {
            case NavigateDirection_Parent:
                target = kRootSlot;
                break;
            case NavigateDirection_NextSibling:
                if (position + 1 < count) {
                    target = state_->items[static_cast<std::size_t>(position + 1)].slot;
                }
                break;
            case NavigateDirection_PreviousSibling:
                if (position > 0) {
                    target = state_->items[static_cast<std::size_t>(position - 1)].slot;
                }
                break;
            default:
                break;
            }
        }
        if (target != kNoTarget) {
            *pRetVal = static_cast<IRawElementProviderFragment*>(new WidgetElement(state_, target));
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = nullptr;
        if (slot_ == kRootSlot) {
            return S_OK;  // a fragment root has no runtime id
        }
        std::lock_guard<std::mutex> lock(state_->mutex);
        const AccessibleItem* item = nullptr;
        const HRESULT hr = Locate(item);
        if (FAILED(hr)) {
            return hr;
        }
        SAFEARRAY* ids = SafeArrayCreateVector(VT_I4, 0, 3);
        if (ids == nullptr) {
            return E_OUTOFMEMORY;
        }
        // The slot names the indicator, so its id stays the same while the list changes around it.
        const LONG values[3] = {static_cast<LONG>(UiaAppendRuntimeId), static_cast<LONG>(state_->instance),
                                static_cast<LONG>(item->slot) + 1};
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
        std::lock_guard<std::mutex> lock(state_->mutex);
        const AccessibleItem* item = nullptr;
        const HRESULT hr = Locate(item);
        if (FAILED(hr)) {
            return hr;
        }
        RECT rect{};
        if (item != nullptr) {
            rect = item->rect;
        } else if (!GetWindowRect(state_->window, &rect)) {
            return kElementGone;
        }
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
        // Nothing in the widget can take keyboard focus.
        return kInvalidOperation;
    }

    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        if (slot_ == kRootSlot) {
            AddRef();
            *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(this);
            return S_OK;
        }
        *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(new WidgetElement(state_, kRootSlot));
        return S_OK;
    }

    // IRawElementProviderFragmentRoot
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        *pRetVal = nullptr;
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (!state_->alive) {
            return kElementGone;
        }
        for (const AccessibleItem& item : state_->items) {
            const RECT& rect = item.rect;
            if (x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom) {
                *pRetVal = static_cast<IRawElementProviderFragment*>(new WidgetElement(state_, static_cast<int>(item.slot)));
                return S_OK;
            }
        }
        RECT window{};
        if (GetWindowRect(state_->window, &window) && x >= window.left && x < window.right && y >= window.top && y < window.bottom) {
            *pRetVal = static_cast<IRawElementProviderFragment*>(new WidgetElement(state_, kRootSlot));
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** pRetVal) override
    {
        if (pRetVal == nullptr) {
            return E_POINTER;
        }
        // Nothing in the widget has keyboard focus.
        *pRetVal = nullptr;
        return S_OK;
    }

    // IInvokeProvider: the invoke runs on the UI thread. It is posted to the widget window, which calls RunInvoke.
    HRESULT STDMETHODCALLTYPE Invoke() override
    {
        if (slot_ == kRootSlot) {
            return kInvalidOperation;
        }
        std::uint16_t slot = 0;
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            const AccessibleItem* item = nullptr;
            const HRESULT hr = Locate(item);
            if (FAILED(hr)) {
                return hr;
            }
            slot = item->slot;
        }
        const BOOL posted = PostMessageW(state_->window, TaskbarWidgetInvokeMessage(), static_cast<WPARAM>(slot), 0);
        return posted != FALSE ? S_OK : kElementGone;
    }

private:
    // The caller holds the state's mutex. item is the item of this element, or null for the root. An item element is gone when
    // its slot is no longer listed, or when the provider is disconnected.
    HRESULT Locate(const AccessibleItem*& item) const
    {
        item = nullptr;
        if (!state_->alive) {
            return kElementGone;
        }
        if (slot_ == kRootSlot) {
            return S_OK;
        }
        const int position = PositionOf(slot_);
        if (position < 0) {
            return kElementGone;
        }
        item = &state_->items[static_cast<std::size_t>(position)];
        return S_OK;
    }

    // The caller holds the state's mutex. The position of a slot in the list, or -1 when the slot is not listed.
    int PositionOf(int slot) const
    {
        for (std::size_t i = 0; i < state_->items.size(); ++i) {
            if (static_cast<int>(state_->items[i].slot) == slot) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    std::shared_ptr<TaskbarWidgetAccessibilityState> state_;
    int slot_;  // kRootSlot for the root, otherwise the slot of the indicator
    std::atomic<ULONG> refs_{1};
};

}  // namespace

UINT TaskbarWidgetInvokeMessage()
{
    static const UINT message = RegisterWindowMessageW(L"Vitalis.TaskbarWidgetInvoke");
    return message;
}

TaskbarWidgetAccessibility::TaskbarWidgetAccessibility(HWND window, ITaskbarWidgetAccessibilityDelegate& delegate)
    : state_(std::make_shared<TaskbarWidgetAccessibilityState>()), delegate_(delegate)
{
    state_->window = window;
    state_->instance = gNextInstance.fetch_add(1);
    // The list name comes from the string table, in the language of the system, as the tray menu's name does.
    state_->rootName = LoadStringForLanguage(strings::IDS_WIDGET_LIST_NAME, SystemLanguage());
}

TaskbarWidgetAccessibility::~TaskbarWidgetAccessibility()
{
    Disconnect();
}

void TaskbarWidgetAccessibility::Update(std::vector<AccessibleItem> items)
{
    // Nothing is compared and no event is built unless the root exists and a client listens (lightness). The items are
    // replaced in every case.
    const bool listening = root_ != nullptr && UiaClientsAreListening() != FALSE;
    struct NameChange {
        int slot;
        std::wstring oldName;
        std::wstring newName;
    };
    std::vector<NameChange> renamed;
    bool structureChanged = false;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (listening) {
            const std::vector<AccessibleItem>& previous = state_->items;
            structureChanged = previous.size() != items.size();
            const std::size_t common = std::min(previous.size(), items.size());
            for (std::size_t i = 0; i < common; ++i) {
                // A slot that moved to another place is a structure change; its name is not compared with the old one.
                if (previous[i].slot != items[i].slot) {
                    structureChanged = true;
                    continue;
                }
                if (!SameRect(previous[i].rect, items[i].rect)) {
                    structureChanged = true;
                }
                // Only the key raises an event. A value text that changed alone is stored below and read on demand.
                if (previous[i].key != items[i].key) {
                    renamed.push_back(NameChange{static_cast<int>(items[i].slot), previous[i].name, items[i].name});
                }
            }
        }
        state_->items = std::move(items);
    }
    if (!listening) {
        return;
    }
    if (structureChanged) {
        static_cast<void>(UiaRaiseStructureChangedEvent(root_.Get(), StructureChangeType_ChildrenInvalidated, nullptr, 0));
    }
    for (const NameChange& change : renamed) {
        ComPtr<IRawElementProviderSimple> element;
        element.Attach(static_cast<IRawElementProviderSimple*>(new WidgetElement(state_, change.slot)));
        VARIANT oldValue{};
        VARIANT newValue{};
        static_cast<void>(SetString(&oldValue, change.oldName));
        static_cast<void>(SetString(&newValue, change.newName));
        static_cast<void>(UiaRaiseAutomationPropertyChangedEvent(element.Get(), UIA_NamePropertyId, oldValue, newValue));
        static_cast<void>(VariantClear(&oldValue));
        static_cast<void>(VariantClear(&newValue));
    }
}

void TaskbarWidgetAccessibility::SetWidgetVisible(bool visible)
{
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->visible = visible;
}

LRESULT TaskbarWidgetAccessibility::HandleGetObject(HWND hwnd, WPARAM wParam, LPARAM lParam)
{
    // Only the root object id is answered here; any other id goes to DefWindowProc.
    if (static_cast<LONG>(lParam) != static_cast<LONG>(UiaRootObjectId)) {
        return 0;
    }
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        // A hidden widget answers nothing: the window leaves the message to DefWindowProc.
        if (!state_->alive || !state_->visible) {
            return 0;
        }
    }
    if (!root_) {
        root_.Attach(static_cast<IRawElementProviderSimple*>(new WidgetElement(state_, kRootSlot)));
    }
    return UiaReturnRawElementProvider(hwnd, wParam, lParam, root_.Get());
}

void TaskbarWidgetAccessibility::RunInvoke(std::uint16_t slot)
{
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (!state_->alive) {
            return;
        }
    }
    delegate_.OnAccessibleInvoke(slot);
}

void TaskbarWidgetAccessibility::Disconnect()
{
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->alive = false;
        state_->items.clear();
    }
    if (root_) {
        static_cast<void>(UiaDisconnectProvider(root_.Get()));
        root_.Reset();
    }
}

}  // namespace vitalis::host
