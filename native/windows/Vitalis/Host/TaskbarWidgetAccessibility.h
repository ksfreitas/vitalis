#pragma once
// UI Automation provider of the taskbar widget (T064; specs/archived/taskbar-widget/contracts.md; architecture Decision 14; adr/0021
// item 10). The widget window draws its indicators, so this provider exposes them as a list: the root is a List named by
// IDS_WIDGET_LIST_NAME, and each drawn indicator is a ListItem named in the tooltip format (name, value, state), with the
// Invoke pattern that opens its panel. Items have bounding rectangles in screen pixels. The widget never takes focus, so no
// element is keyboard focusable. It follows the rules of the panel providers (Panels/PanelAccessibility.h):
//   - nothing is built until a client asks for the root (WM_GETOBJECT with UiaRootObjectId);
//   - an invoke is posted to the widget window, so the delegate runs on the UI thread;
//   - structure and name events are raised only while a client listens (UiaClientsAreListening).
// UI Automation calls arrive on other threads, so the items live in a state shared with the elements and guarded by a mutex.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// The COM base types come first: UIAutomationCore.h uses the interface keyword, IUnknown and VARIANT.
#include <objbase.h>
#include <oleauto.h>
#include <UIAutomation.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vitalis::host {

// One drawn indicator as the host reports it, in layout order.
struct AccessibleItem {
    std::uint16_t slot = 0;  // LayoutSlot.slot of the indicator; the delegate receives it on invoke
    std::wstring name;       // the tooltip text (name, value and state), ready for the screen reader; read on demand
    // The stable part of the name: the indicator name and its severity state, without the value text. A change of the key
    // raises a name event for the slot; a change of the value text alone raises none.
    std::wstring key;
    RECT rect{};  // the item rectangle in screen pixels
};

// Receives the invokes of the items. Runs on the UI thread.
class ITaskbarWidgetAccessibilityDelegate {
public:
    virtual void OnAccessibleInvoke(std::uint16_t slot) = 0;

protected:
    virtual ~ITaskbarWidgetAccessibilityDelegate() = default;
};

// The registered window message that carries an invoke from a UI Automation thread to the widget window. wParam is the slot.
UINT TaskbarWidgetInvokeMessage();

// The items and the flags that the elements read. Defined in TaskbarWidgetAccessibility.cpp.
struct TaskbarWidgetAccessibilityState;

class TaskbarWidgetAccessibility {
public:
    // window: the widget window, whose rectangle the root reports and which receives the invokes. delegate: receives them.
    TaskbarWidgetAccessibility(HWND window, ITaskbarWidgetAccessibilityDelegate& delegate);
    // Disconnects the providers.
    ~TaskbarWidgetAccessibility();

    TaskbarWidgetAccessibility(const TaskbarWidgetAccessibility&) = delete;
    TaskbarWidgetAccessibility& operator=(const TaskbarWidgetAccessibility&) = delete;

    // Replaces the items, in display order. A structure event is raised when the slots, their order or their rectangles
    // change; a name event for a slot when its key changes. A changed value text alone raises no event. Events are raised
    // only when the root has been asked for and a UI Automation client listens; otherwise the items are only stored.
    void Update(std::vector<AccessibleItem> items);
    // Tells the provider whether the widget window is shown. IsOffscreen of the root and of every item follows it. The host
    // calls it with the same value it gives the window. The provider starts hidden.
    void SetWidgetVisible(bool visible);
    // The result of WM_GETOBJECT: the root element for UiaRootObjectId, created on first use. 0 for any other object id, after
    // Disconnect and while the widget is hidden, so the window then leaves the message to DefWindowProc.
    LRESULT HandleGetObject(HWND hwnd, WPARAM wParam, LPARAM lParam);
    // Runs the invoke of a slot. The widget window calls it on the UI thread for the invoke message.
    void RunInvoke(std::uint16_t slot);
    // Releases the root provider with UiaDisconnectProvider and clears the items. Afterwards every element reports gone.
    void Disconnect();

private:
    std::shared_ptr<TaskbarWidgetAccessibilityState> state_;
    ITaskbarWidgetAccessibilityDelegate& delegate_;
    // The root element, created by the first WM_GETOBJECT. Touched on the UI thread only.
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> root_;
};

}  // namespace vitalis::host
