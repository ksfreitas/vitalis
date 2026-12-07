#pragma once
// Panel window of an indicator (T088; architecture Decision 2; design HoverDetail and PopoverPanel).
//
// A topmost WS_POPUP tool window, 340 DIP wide and as high as its content needs. It sits beside the
// indicator's icon on the side away from the taskbar and stays inside the work area of the icon's monitor
// with an 8 px margin. It draws with Direct2D into an HWND render target that exists while the window
// is open. The surface color fills the panel with a 1 px border; on Windows 11 22H2 and later DWM rounds
// the corners. The transient backdrop of the design is not used (see ApplyWindowAttributes). It repaints on
// demand: Update invalidates.
//
// The hover lifecycle is in Platform/PanelController. This window reports pointer, key and timer events to
// its delegate and runs the one-shot close timer when asked.
//
// Lifetime: the window is destroyed with Destroy(), which is safe inside its own window procedure. The
// Direct2D and DirectWrite objects are released when the window is destroyed (FR-031). The C++ object is
// deleted later by its owner, outside the window procedure, so the delegate never deletes it.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "IPanelContent.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace vitalis {

// Events of a panel window. They run inside the window procedure, so the receiver must not delete the window
// object; calling PanelWindow::Destroy is fine.
class IPanelWindowDelegate {
public:
    virtual ~IPanelWindowDelegate() = default;

    // The pointer entered the panel (its first move, or a move after it left).
    virtual void OnPanelPointerEnter() = 0;
    // The pointer left the panel (WM_MOUSELEAVE).
    virtual void OnPanelPointerLeave() = 0;
    // Esc was pressed in the panel.
    virtual void OnPanelEscape() = 0;
    // The close timer started by StartCloseTimer fired.
    virtual void OnPanelCloseTimer() = 0;
    // The first frame of this window was painted (WM_PAINT finished).
    virtual void OnPanelFirstPaint() = 0;
    // A click or a key was used by the content: the owner may refresh the history now.
    virtual void OnPanelInteraction() = 0;
    // The window asked for the keyboard and Windows refused it. fallbackGranted tells whether the attach fallback got it.
    // Raised at most once per window.
    virtual void OnPanelFocusDenied(bool /*fallbackGranted*/) {}
};

class PanelAccessibility;
struct PanelA11yRequest;

class PanelWindow {
public:
    // Creates the window, sizes it from the content and shows it next to anchorRect (the indicator's icon, in
    // screen pixels; an empty rectangle anchors to the cursor). activate gives the window the keyboard
    // (keyboard open); otherwise it shows without activation (hover open). The first frame is painted
    // before the constructor returns. Check IsAlive: it is false when the window could not be created.
    PanelWindow(IPanelWindowDelegate& delegate, std::unique_ptr<IPanelContent> content, const RECT& anchorRect,
                bool activate);
    ~PanelWindow();

    PanelWindow(const PanelWindow&) = delete;
    PanelWindow& operator=(const PanelWindow&) = delete;

    // True while the window exists. False after creation failed or after Destroy.
    bool IsAlive() const { return hwnd_ != nullptr; }

    // The screen rectangle of the last placement, and the DPI of the icon's monitor that the placement used (diagnostics).
    RECT PlacedRect() const { return placed_; }
    UINT Dpi() const { return dpi_; }

    // Sets the details from vt_panel_details, resizes the window when the content height changed and repaints.
    void Update(const PanelData& data);
    // Replaces the content (the module changed on a hover or keyboard switch). Measures again and repaints.
    void SetContent(std::unique_ptr<IPanelContent> content);
    // The history query due now (see IPanelContent::HistoryDue), or nullopt.
    std::optional<PanelHistoryRequest> HistoryDue(std::uint64_t monoMs);
    // Hands the decoded response to the content and repaints.
    void SetHistory(const HistoryResult& result);
    // Re-anchors the window to another icon (a switch) and repaints.
    void MoveTo(const RECT& anchorRect);
    // Gives the window the keyboard: the window style loses WS_EX_NOACTIVATE and it becomes the foreground window.
    // It asks for the foreground; when Windows refuses, it retries with an attached input queue and reports the refusal
    // to the delegate once.
    void Activate();
    // Starts the one-shot close timer (OnPanelCloseTimer after delayMs). Replaces a timer that is running.
    void StartCloseTimer(std::uint32_t delayMs);
    // Stops the close timer when it runs.
    void CancelCloseTimer();
    // Destroys the window. The Direct2D and DirectWrite objects are released with it.
    void Destroy();

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT Dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    // Sizes and places the window from anchor_, the DPI of the icon's monitor and the content height.
    void Relayout();
    // Reads the DPI of the monitor of the anchor; releases the render target when it changed.
    void UpdateDpi();
    // Creates the HWND render target when it is missing. False when Direct2D refuses.
    bool EnsureTarget();
    void ReleaseTarget();
    void ReleaseDeviceResources();
    // The DWM attributes: rounded corners on Windows 11 22H2 and later.
    void ApplyWindowAttributes();
    void Paint();
    float PixelsToDips(int pixels) const;
    // UI Automation (T094). ServeAccessibility runs on the window thread for a request from the provider.
    // NotifyAccessibility passes the panel to the provider after a change, and only while a client listens. The provider
    // decides whether an event is raised: a structure change at once, a text change at most every 5 s (PanelAccessibility).
    void ServeAccessibility(PanelA11yRequest& request);
    void NotifyAccessibility();

    IPanelWindowDelegate& delegate_;
    std::unique_ptr<IPanelContent> content_;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
    RECT anchor_{};
    RECT placed_{};                // last placement in screen pixels
    UINT dpi_ = 96;
    float heightDip_ = 0.0f;       // content height from the last Relayout
    bool light_ = true;            // taskbar theme: light or dark tokens
    bool pointerInside_ = false;
    bool firstPaintDone_ = false;
    bool focusDenialReported_ = false;
    HWND hwnd_ = nullptr;
    // The UI Automation root of this panel. Created by the first client (WM_GETOBJECT); absent while no client asks.
    std::unique_ptr<PanelAccessibility> a11y_;
};

}  // namespace vitalis
