#pragma once
// UI Automation provider of the tray context menu (FR-036, US-013; adr/0008 amendment of 2026-12-06). The menu window draws
// with Direct2D and has no controls, so this provider exposes its tree: the root is a Menu named like the app, and each
// item is a MenuItem named by its label, with the Invoke pattern, keyboard focusable, with its bounding rectangle and with
// the focus change event. It is a sibling of Panels/PanelAccessibility and follows the same rules:
//   - nothing is built until a client asks for the root (WM_GETOBJECT with UiaRootObjectId); the window owns the provider;
//   - the window thread serves every call through a registered message (SendMessageTimeout), so the menu state is only
//     touched on the window thread;
//   - a focus event is raised only while a client listens (UiaClientsAreListening).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// The COM base types come first: UIAutomationCore.h uses the interface keyword and IUnknown.
#include <objbase.h>
#include <oleauto.h>
#include <UIAutomation.h>
#include <wrl/client.h>

#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

namespace vitalis {

// One item of the menu as the window thread reports it: its label, its rectangle in screen pixels and its focus.
struct TrayMenuA11yItem {
    std::wstring name;
    RECT rect{};
    bool focused = false;
};

// The menu as the window thread reports it for one request: the items in order, the root name and the window rectangle.
struct TrayMenuA11yCapture {
    std::vector<TrayMenuA11yItem> items;
    std::wstring rootName;
    RECT windowRect{};
};

// One request from the provider to the window thread (F-F05). It lives on the heap and is reference counted: the call holds
// one reference until it returns, and the window message holds the other until the window thread has finished with it. The
// last release deletes it, so a call that timed out leaves nothing on its own stack for the window thread to write into.
struct TrayMenuA11yRequest {
    enum class Action { Capture, Invoke, Focus };
    Action action = Action::Capture;
    std::size_t index = 0;                // Invoke and Focus: the item
    TrayMenuA11yCapture capture;          // Capture: the snapshot, filled by the window thread
    bool ok = false;                      // set by the window thread
    std::atomic<bool> cancelled{false};   // set by the call when it stops waiting; the window thread then serves nothing

    void AddRef() { refs_.fetch_add(1); }
    void Release();  // deletes the request when the last reference goes

private:
    std::atomic<unsigned> refs_{1};
};

// The registered window message that carries a TrayMenuA11yRequest in lParam.
UINT TrayMenuA11yMessage();

// Sends one request to the menu window and waits for the window thread. True when the window served it. For a Capture, the
// snapshot is moved into snapshot when that is not null. The window thread releases the message's reference.
bool TrayMenuA11yCall(HWND window, TrayMenuA11yRequest::Action action, std::size_t index, TrayMenuA11yCapture* snapshot = nullptr);

// The root element of one menu window. Created by the window at the first WM_GETOBJECT for UiaRootObjectId.
class TrayMenuAccessibility {
public:
    explicit TrayMenuAccessibility(HWND window);
    ~TrayMenuAccessibility();

    TrayMenuAccessibility(const TrayMenuAccessibility&) = delete;
    TrayMenuAccessibility& operator=(const TrayMenuAccessibility&) = delete;

    // The result of WM_GETOBJECT for UiaRootObjectId: the root element, created on first use.
    LRESULT Return(WPARAM wParam, LPARAM lParam);

    // Raises the focus change of item index, when a client listens. The caller checks nothing else.
    void RaiseFocus(std::size_t index);

private:
    HWND window_ = nullptr;
    int instance_ = 0;  // part of the runtime ids of this menu's elements; unique per menu in this process
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> root_;
};

}  // namespace vitalis
