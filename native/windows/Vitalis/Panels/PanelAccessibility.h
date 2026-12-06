#pragma once
// UI Automation provider of a hover panel (T094, FR-036). The panel window draws with Direct2D and has no controls, so
// this provider exposes its items: the header, the range buttons and the list rows (Invoke and SelectionItem, with the
// selected one marked), the chart summary, the numbers, the cards and the process rows. The items come from
// Platform/PanelA11yModel, built by the content when a client asks; nothing is kept per tick.
//
// Threading: UI Automation calls the provider from its own threads. Every call that needs the panel's data or changes its
// selection is sent to the window thread (PanelA11yCall) and served there by PanelWindow, so the content is only touched on
// the window thread. A call waits at most kCallTimeoutMs; a window that is gone answers UIA_E_ELEMENTNOTAVAILABLE.
//
// Cost: nothing runs until a client asks for the root (WM_GETOBJECT with UiaRootObjectId). Change events are raised only
// while a client listens (UiaClientsAreListening). A change of the structure (the number or the roles of the items) is
// raised at once; a change of the text alone at most every kA11yTextIntervalMs; an unchanged text raises nothing.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// The COM base types come first: UIAutomationCore.h uses the interface keyword and IUnknown.
#include <objbase.h>
#include <oleauto.h>
#include <UIAutomation.h>
#include <wrl/client.h>

#include "Platform/PanelA11yModel.h"

#include <cstddef>
#include <string>
#include <vector>

namespace vitalis {

// The panel as the window thread reports it for one request: the items in reading order, the root name, the window
// rectangle in screen pixels and the DPI of the window.
struct PanelA11yCapture {
    std::vector<A11yItem> items;
    std::wstring rootName;
    RECT windowRect{};
    unsigned dpi = 96;
};

// One request from the provider to the window thread. The window sets ok when it served the request.
struct PanelA11yRequest {
    enum class Action { Capture, SelectRange, FocusRange, SelectRow, FocusRow };
    Action action = Action::Capture;
    std::size_t index = 0;                // SelectRange and FocusRange: the range button;
                                          // SelectRow and FocusRow: the list row
    PanelA11yCapture* capture = nullptr;  // Capture: receives the snapshot
    bool ok = false;                      // set by the window thread
};

// The registered window message that carries a PanelA11yRequest in lParam. Registered, so no other window receives it.
UINT PanelA11yMessage();

// Sends a request to the panel window and waits for the window thread. True when the window served it.
bool PanelA11yCall(HWND window, PanelA11yRequest& request);

// The root element of one panel window. Created by the window at the first WM_GETOBJECT for UiaRootObjectId. The window
// owns it; UI Automation may keep its own references, and those only reach the window through PanelA11yCall.
class PanelAccessibility {
public:
    explicit PanelAccessibility(HWND window);
    ~PanelAccessibility();

    PanelAccessibility(const PanelAccessibility&) = delete;
    PanelAccessibility& operator=(const PanelAccessibility&) = delete;

    // The result of WM_GETOBJECT for UiaRootObjectId: the root element, created on first use.
    LRESULT Return(WPARAM wParam, LPARAM lParam);

    // Raises a structure-changed event on the root when a client listens and ShouldRaiseA11yEvent asks for one against the
    // last raised state. The caller (the window thread) checks UiaClientsAreListening before it takes the capture.
    void RaiseIfChanged(const PanelA11yCapture& capture);

private:
    HWND window_ = nullptr;
    int instance_ = 0;  // part of the runtime ids of this panel's elements; unique per panel window in this process
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> root_;
    A11yFingerprint raised_;                           // the state of the last raised event (the baseline before any)
    std::uint64_t lastRaiseMs_ = kA11yNeverRaised;     // GetTickCount64 of the last raised event
    bool baselined_ = false;
};

}  // namespace vitalis
