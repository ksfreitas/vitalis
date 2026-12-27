#pragma once
// Panel window of an indicator (T088; architecture Decision 2; design HoverDetail and PopoverPanel).
//
// A topmost WS_POPUP tool window, 340 DIP wide and as high as its content needs. A body taller than the work area
// scrolls with the native bar (ADR 0016). It sits beside the
// indicator's icon on the side away from the taskbar and stays inside the work area of the icon's monitor
// with an 8 px margin. It draws with Direct2D into an HWND render target that exists while the window
// is open. The surface color fills the panel with a 1 px border; on Windows 11 22H2 and later DWM rounds
// the corners. The transient backdrop of the design is not used (see ApplyWindowAttributes). It repaints on
// demand: Update invalidates.
//
// The open and close rules are in Platform/PanelController. This window reports activation, key and paint events to
// its delegate.
//
// Lifetime: the window is destroyed with Destroy(), which is safe inside its own window procedure. The
// Direct2D and DirectWrite objects are released when the window is destroyed (FR-031). The C++ object is
// deleted later by its owner, outside the window procedure, so the delegate never deletes it.
//
// Transition (ADR 0023): the window is layered and its opacity fades in and out (Platform/PanelFade), driven by
// a timer that runs only during a fade. A window that fades out is a picture only: it takes no input, serves no
// accessibility request and destroys itself at the end, so it lives a little longer than the panel's state.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "IPanelContent.h"
#include "Platform/PanelFade.h"
#include "Platform/ScrollModel.h"
#include "RowGraphWindow.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vitalis {

// Events of a panel window. They run inside the window procedure, so the receiver must not delete the window
// object; calling PanelWindow::Destroy is fine.
class IPanelWindowDelegate {
public:
    virtual ~IPanelWindowDelegate() = default;

    // The window lost the keyboard to another window: a click outside it, the taskbar or a menu. The panel closes
    // (owner decision, 2026-12-06).
    virtual void OnPanelDeactivated() = 0;
    // Esc was pressed in the panel.
    virtual void OnPanelEscape() = 0;
    // The first frame of this window was painted (WM_PAINT finished).
    virtual void OnPanelFirstPaint() = 0;
    // A click or a key was used by the content: the owner may refresh the history now.
    virtual void OnPanelInteraction() = 0;
    // A floating row chart asks for the history of its row: the same query as the panel's history, made now (vt_history_query).
    // nullopt when the core gives no reply.
    virtual std::optional<HistoryResult> OnPanelQueryHistory(const std::string& seriesCsv, std::uint32_t rangeS, std::uint32_t bars) = 0;
    // The window asked for the keyboard and Windows refused it. fallbackGranted tells whether the attach fallback got it.
    // Raised at most once per window.
    virtual void OnPanelFocusDenied(bool /*fallbackGranted*/) {}
    // A fade of the panel ended (ADR 0023): opening is true for a fade in, elapsedMs is the time since it started and steps
    // the number of timer ticks that set the opacity. For diagnostics only.
    virtual void OnPanelFadeFinished(bool /*opening*/, std::int64_t /*elapsedMs*/, int /*steps*/) {}
};

class PanelAccessibility;
struct PanelA11yRequest;

class PanelWindow : public panel::IRowGraphHost {
public:
    // Creates the window, sizes it from the content, shows it next to anchorRect (the indicator's icon, in screen
    // pixels; an empty rectangle anchors to the cursor) and activates it, so Esc reaches it. The first frame is
    // painted before the constructor returns. With animate the window starts invisible, as ArmFadeIn(true) leaves it:
    // the owner fills it and calls StartFadeIn. Check IsAlive: it is false when the window could not be created.
    PanelWindow(IPanelWindowDelegate& delegate, std::unique_ptr<IPanelContent> content, const RECT& anchorRect, bool animate);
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
    // Replaces the content (the module changed on a click or keyboard switch). Measures again and repaints.
    void SetContent(std::unique_ptr<IPanelContent> content);
    // Puts the body back at its top, for a switch to another module; the bars follow. A refresh of the same module keeps it.
    void ResetScroll();
    // The history query due now (see IPanelContent::HistoryDue), or nullopt.
    std::optional<PanelHistoryRequest> HistoryDue(std::uint64_t monoMs);
    // Hands the decoded response to the content and repaints.
    void SetHistory(const HistoryResult& result);
    // Re-anchors the window to another icon (a switch) and repaints.
    void MoveTo(const RECT& anchorRect);
    // Gives the window the keyboard: it becomes the foreground window. It asks for the foreground; when Windows refuses,
    // it retries with an attached input queue and reports the refusal to the delegate once.
    void Activate();
    // Makes the window invisible (animate) or fully opaque (not animate) before a change the user must not see half done.
    // A fade that is running stops. Nothing on a window that is fading out.
    void ArmFadeIn(bool animate);
    // Paints the content and fades the window in. Nothing when no fade was armed.
    void StartFadeIn();
    // Fades the window out and destroys it at the end. From this call on it is a picture only (ADR 0023). When the timer
    // cannot start, the window is destroyed at once.
    void FadeOut();
    // Destroys the window. The Direct2D and DirectWrite objects are released with it.
    void Destroy();

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT Dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    // The fade (ADR 0023). SetOpacity sets the alpha of the layered window. BeginFade starts the timer of a run of fade_ and
    // OnFadeTick applies one step of it; the last step stops the timer and, for a fade out, destroys the window.
    void SetOpacity(std::uint8_t alpha);
    void BeginFade(bool opening, std::int64_t nowMs);
    void OnFadeTick();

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
    // The body scrolls with the native bar when it is taller than the work area (ADR 0016). UpdateScrollBar sets the range,
    // the page and the position of the bar from scroll_. OnScrollChanged follows a change of the offset: the bar, the picture
    // and the accessible structure.
    void UpdateScrollBar();
    void OnScrollChanged();
    // Scrolls the item with the keyboard focus into view. True when the offset changed.
    bool RevealFocused();
    // Applies one request of the bar (the SB_* code of WM_VSCROLL). True when the offset changed.
    bool ScrollByBar(int request);
    // Moves to a percent of the scrollable range (UI Automation). True when the offset changed.
    bool ScrollToPercent(double percent);
    // The list of the content that scrolls inside the body (the disk list, ADR 0016): while the content reports one, a child
    // scroll bar sits over its viewport. UpdateInnerScrollBar creates, places and sizes that bar, and destroys it when the
    // content has no such list. Called after every relayout, every move of the body and every change of the list.
    void UpdateInnerScrollBar();
    // Applies one request of the list's bar (the SB_* code of WM_VSCROLL from the child bar). True when the offset changed.
    bool ScrollInnerByBar(int request);
    // The list changed: its bar, the picture and the accessible structure follow.
    void OnInnerScrolled();
    // The width of the native bar in DIP at dpi_: the width the window adds when the body scrolls.
    float ScrollBarWidthDip() const;
    // A DIP length in pixels at dpi_, rounded to the nearest pixel.
    int DipsToPixelsRounded(float dips) const;
    // UI Automation (T094). ServeAccessibility runs on the window thread for a request from the provider.
    // NotifyAccessibility passes the panel to the provider after a change, and only while a client listens. The provider
    // decides whether an event is raised: a structure change at once, a text change at most every 5 s (PanelAccessibility).
    void ServeAccessibility(PanelA11yRequest& request);
    void NotifyAccessibility();

    // IRowGraphHost (RowGraphWindow.h). The chart's DPI is Dpi() above.
    std::optional<HistoryResult> QueryRowHistory(const std::string& seriesCsv, std::uint32_t rangeSeconds,
                                                 std::uint32_t bars) override;
    std::size_t PanelRangeIndex() const override;
    ChartRateUnit RowRateUnit() const override;

    // The floating chart of the rows (FR-014, ADR 0020): made on the first hover or focus of a row, since it needs the handle.
    panel::RowGraphWindow* EnsureRowGraph();
    // Reports the row under the pointer, at (x, y) in content DIP, to the chart and to the content's highlight. True when it changed.
    bool TrackHoveredRow(float x, float y);
    // The content's highlight: the row under the pointer, else the row whose chart is still shown.
    void SyncHighlight();
    // Reports a change of the keyboard focus on a row with a history: the focus now is compared with the one reported last
    // (lastFocusedRow_), so a change the content made on its own (a row that went away) is reported too.
    void SyncRowGraphFocus();
    // The content moved under the pointer (a scroll, a reveal): the row under the last pointer position is found again, and the
    // chart and the highlight follow the rows.
    void FollowContentMove();
    // Passes the Left or Right step of the focused row to its chart (the content reports it once).
    void StepRowGraphRange();
    // After a tick: the chart gets its row's current history and place, or nullptr when the row is gone.
    void RefreshRowGraph();
    // The panel's rows are gone or the panel closes: the chart is closed and the pointer's row forgotten.
    void ClosePanelRowGraph();
    // True when lParam is the handle of this panel's chart window (the window the chart activates is never it: it never activates).
    bool IsRowGraphWindow(LPARAM lParam) const;
    // The chart's anchor of a row: its id, its screen rectangle and its text.
    panel::RowGraphAnchor AnchorOf(const RowHit& hit) const;
    // The row's rectangle as screen pixels: the body's offset is taken off y, then the DIPs become pixels and the client rectangle is
    // moved to the screen.
    RECT ScreenRectOf(const RowHit& hit) const;

    IPanelWindowDelegate& delegate_;
    std::unique_ptr<IPanelContent> content_;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
    RECT anchor_{};
    RECT placed_{};                // last placement in screen pixels
    UINT dpi_ = 96;
    float heightDip_ = 0.0f;       // content height from the last Relayout
    // The scroll of the body (ADR 0016): viewport is the visible height, content the whole height and offset how far the body is
    // scrolled, all in DIP. With no scrolling the viewport equals the content and the offset is 0.
    scroll::ScrollState scroll_;
    bool light_ = true;            // taskbar theme: light or dark tokens
    bool pointerInside_ = false;
    bool firstPaintDone_ = false;
    bool focusDenialReported_ = false;
    HWND hwnd_ = nullptr;
    // The scroll bar of the content's inner list, a child of hwnd_ without a tab stop; nullptr while the content has no list.
    HWND innerBar_ = nullptr;
    // The values last applied to the native bars. Relayout runs on every tick, so a call that would set the same values is skipped.
    // nullopt means unknown and the next call applies. The list's values are cleared when its bar is created or destroyed, and
    // the body's values when its bar changes visibility, and all of them when the window is destroyed.
    std::optional<bool> bodyBarShown_;         // the body's bar: shown (true) or hidden (false)
    std::optional<SCROLLINFO> bodyBarInfo_;    // range, page and position of the body's bar
    std::optional<RECT> innerBarRect_;         // placement of the list's bar in the client area
    std::optional<SCROLLINFO> innerBarInfo_;   // range, page and position of the list's bar
    // The UI Automation root of this panel. Created by the first client (WM_GETOBJECT); absent while no client asks.
    std::unique_ptr<PanelAccessibility> a11y_;
    // Counts the changes the accessible items could show (F-F15). The provider keeps its last snapshot only for the count it was
    // built at. Every window message that is dispatched counts, and so do Update, SetContent, SetHistory, MoveTo and an accessible
    // action, so a stale snapshot cannot be served.
    std::uint64_t contentGeneration_ = 0;
    // The floating chart of the rows (ADR 0020), created on first use; it is owned by this window, so it closes with it.
    std::unique_ptr<panel::RowGraphWindow> rowGraph_;
    // The row under the pointer, as the content reported it (RowIdAt); nullopt when the pointer is on no row with a history.
    std::optional<std::size_t> hoveredRow_;
    // The keyboard focus row as last reported to the chart (SyncRowGraphFocus); nullopt for none.
    std::optional<std::size_t> lastFocusedRow_;
    // The client position of the pointer at the last WM_MOUSEMOVE; nullopt once the pointer has left the panel.
    std::optional<POINT> lastPointer_;
    // The transition (ADR 0023).
    PanelFade fade_;
    bool fadeArmed_ = false;        // the window is invisible and waits for StartFadeIn
    bool fadingIn_ = false;         // the running fade is a fade in
    bool closing_ = false;          // the window is fading out: a picture only
    std::int64_t fadeStartMs_ = 0;  // when the running fade started
    int fadeSteps_ = 0;             // timer ticks of the running fade
};

// Paints a panel's content into rt the way the window paints it: the surface color over the whole panel, the content in
// (0, 0, kPanelWidthDip, heightDip) and the 1 px border inside the edge. PanelWindow::Paint and the offscreen renderer
// (Host/PanelSnapshot.cpp) both call it, so a render shows what the window shows. The caller runs BeginDraw and EndDraw;
// rt must be kPanelWidthDip DIP wide and the visible height high.
// offsetDip moves the content up and viewportHeightDip is the visible height of the panel (ADR 0016): the content is clipped
// to it, and the border is drawn around the visible part. The defaults (offset 0, the whole panel) paint the whole content.
void DrawPanelContent(ID2D1RenderTarget* rt, IPanelContent& content, float heightDip, const tokens::ThemeColors& theme,
                      float offsetDip = 0.0f, float viewportHeightDip = kUnlimitedViewportDip);

}  // namespace vitalis
