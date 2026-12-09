#pragma once
// UI Automation provider of a panel (T094, FR-036). The panel window draws with Direct2D and has no controls, so
// this provider exposes its items: the header, the range buttons and the list rows (Invoke and SelectionItem, with the
// selected one marked), the chart summary, the numbers, the cards and the process rows. The root also has the scroll
// pattern of the body (ADR 0016). The items come from
// Platform/PanelA11yModel, built by the content when a client asks; nothing is kept per tick.
//
// Threading: UI Automation calls the provider from its own threads. Every call that needs the panel's data or changes its
// selection is sent to the window thread (PanelA11yCall) and served there by PanelWindow, so the content is only touched on
// the window thread. A call waits at most kCallTimeoutMs; a window that is gone answers UIA_E_ELEMENTNOTAVAILABLE. A request
// lives on the heap and is shared by the call and the window message (PanelA11yRequest), so the window thread never writes
// into the stack of a call that has stopped waiting.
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
#include "Platform/ScrollModel.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vitalis {

// The panel as the window thread reports it for one request: the items in reading order (on screen: clipped to the viewport),
// the root name, the window rectangle in screen pixels, the DPI of the window and the scroll state of the body (ADR 0016).
struct PanelA11yCapture {
    std::vector<A11yItem> items;
    std::wstring rootName;
    RECT windowRect{};
    unsigned dpi = 96;
    scroll::ScrollState scrollState;      // viewport (the visible height), content and offset, in DIP
};

// One request from the provider to the window thread (F-F05). It lives on the heap and is reference counted: the call holds
// one reference until it returns, and the window message holds the other until the window thread has finished with it. The
// last release deletes it, so a call that timed out leaves nothing on its own stack for the window thread to write into.
struct PanelA11yRequest {
    // Scroll: the body of the panel by a step (index is the PanelScrollInput ScrollKey); SetScrollPercent: the vertical
    // position (percent).
    enum class Action { Capture, SelectRange, FocusRange, SelectRow, FocusRow, FocusChart, Scroll, SetScrollPercent };
    Action action = Action::Capture;
    std::size_t index = 0;                // SelectRange and FocusRange: the range button; SelectRow and FocusRow: the list row
    double percent = 0.0;                 // SetScrollPercent: the vertical position, 0 to 100
    PanelA11yCapture capture;             // Capture: the snapshot, filled by the window thread
    bool ok = false;                      // set by the window thread
    std::atomic<bool> cancelled{false};   // set by the call when it stops waiting; the window thread then serves nothing

    void AddRef() { refs_.fetch_add(1); }
    void Release();  // deletes the request when the last reference goes

private:
    std::atomic<unsigned> refs_{1};
};

// The registered window message that carries a PanelA11yRequest in lParam. Registered, so no other window receives it.
UINT PanelA11yMessage();

// Sends one request to the panel window and waits for the window thread. True when the window served it. For a Capture, the
// snapshot is moved into snapshot when that is not null. percent is the value of SetScrollPercent. The window thread releases
// the message's reference.
bool PanelA11yCall(HWND window, PanelA11yRequest::Action action, std::size_t index, PanelA11yCapture* snapshot = nullptr,
                   double percent = 0.0);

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
    // last raised state, and a focus-changed event when the item with the keyboard focus moved. The caller (the window
    // thread) checks UiaClientsAreListening before it takes the capture.
    void RaiseIfChanged(const PanelA11yCapture& capture);

    // The items and the root name of the last snapshot, kept while the content generation of the window stays the same (F-F15).
    // CopyCached fills them into capture and returns true when the cached snapshot belongs to generation; StoreCached keeps a
    // new one. Both run on the window thread only.
    bool CopyCached(std::uint64_t generation, PanelA11yCapture& capture) const;
    void StoreCached(std::uint64_t generation, const PanelA11yCapture& capture);

    // Leaves UI Automation when the window is destroyed, so that UI Automation drops its references to this provider (F-F14).
    void Disconnect();

private:
    HWND window_ = nullptr;
    int instance_ = 0;  // part of the runtime ids of this panel's elements; unique per panel window in this process
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> root_;
    A11yFingerprint raised_;                           // the state of the last raised event (the baseline before any)
    std::uint64_t lastRaiseMs_ = kA11yNeverRaised;     // GetTickCount64 of the last raised event
    bool baselined_ = false;
    int focusRaised_ = -1;                             // the item with the keyboard focus at the last state seen (-1: none)
    std::vector<A11yItem> cachedItems_;                // the last snapshot of the content (F-F15)
    std::wstring cachedRootName_;
    std::uint64_t cachedGeneration_ = 0;               // the content generation the cached snapshot was built at
    bool cachedValid_ = false;
};

}  // namespace vitalis
