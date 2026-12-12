#pragma once
// The window of the taskbar widget (T059; specs/archived/taskbar-widget/architecture.md Decision 4; adr/0021 item 2). One layered,
// topmost, no-activate popup carries every drawn item of the widget. It draws into a 32-bit premultiplied DIB through a
// software ID2D1DCRenderTarget bound to a memory DC, and it shows the DIB with UpdateLayeredWindow: the constant alpha of
// that call fades the whole widget, so an animation never redraws the content.
//
// The background is cleared to alpha 1/255 before each draw, so the whole rectangle takes the mouse and the taskbar shows
// through. The window never takes activation or focus (WS_EX_NOACTIVATE, MA_NOACTIVATE), has no taskbar button
// (WS_EX_TOOLWINDOW) and, once AttachToTaskbar is called, is owned by the taskbar window. It creates no thread. It has two
// timers, and each one exists only while it is needed; the host starts and stops them. The animation timer
// (kWidgetAnimationTimerId) runs while an auto-hide run is active (T072). The watch timer (kWidgetWatchTimerId) runs while the
// widget is on screen under a shown auto-hide taskbar (ADR 0021, amendment of 2026-12-11). It is used on the UI thread only.
//
// Input goes to the delegate in screen pixels. When an accessibility object is set, it answers WM_GETOBJECT. WM_DPICHANGED
// is not handled here: the host lays out again and calls Resize.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d2d1.h>
#include <wrl/client.h>

#include <cstdint>

namespace vitalis {

class Log;

}  // namespace vitalis

namespace vitalis::host {

class TaskbarWidgetAccessibility;

// Receives the mouse events of the widget, in screen pixels. Callbacks run on the UI thread.
class ITaskbarWidgetWindowDelegate {
public:
    // A left button release on the widget.
    virtual void OnWidgetLeftUp(POINT screen) = 0;
    // A right button release on the widget. The window does not pass it on, so no WM_CONTEXTMENU follows the same click.
    virtual void OnWidgetRightUp(POINT screen) = 0;
    // A context menu request: a press and hold by touch, or the keyboard (then the screen point is the cursor).
    virtual void OnWidgetContextMenu(POINT screen) = 0;
    // The animation timer of the window ticked (WM_TIMER with kWidgetAnimationTimerId). Runs on the UI thread.
    virtual void OnWidgetTimer() = 0;
    // The watch timer of the window ticked (WM_TIMER with kWidgetWatchTimerId). Runs on the UI thread.
    virtual void OnWidgetWatchTimer() = 0;

protected:
    virtual ~ITaskbarWidgetWindowDelegate() = default;
};

// The id and the period of the animation timer of the widget window (T072). The timer is set only while an auto-hide run
// is active; the watch timer below is the only other timer.
inline constexpr UINT_PTR kWidgetAnimationTimerId = 1;
inline constexpr UINT kWidgetAnimationPeriodMs = 16;
// The watch timer: while the taskbar is shown under auto-hide, the host reads the taskbar rectangle on each tick, because
// Windows delivers the taskbar's location events late while Explorer animates (ADR 0021, amendment of 2026-12-11).
inline constexpr UINT_PTR kWidgetWatchTimerId = 2;
inline constexpr UINT kWidgetWatchPeriodMs = 32;

class TaskbarWidgetWindow {
public:
    TaskbarWidgetWindow() = default;
    // Destroys the window and its drawing objects if they still exist.
    ~TaskbarWidgetWindow();

    TaskbarWidgetWindow(const TaskbarWidgetWindow&) = delete;
    TaskbarWidgetWindow& operator=(const TaskbarWidgetWindow&) = delete;

    // Registers the window class on first use, keeps the Direct2D factory and creates the hidden topmost popup. factory is
    // the single-threaded factory the host shares with its WidgetRenderer: Direct2D rejects resources of another factory, so
    // the render target of this window is made from it. The window holds a reference. The delegate must outlive the window;
    // log may be null. False when a step fails or factory is null (the object is left as Destroy leaves it). Calling it on a
    // created window returns true.
    bool Create(ITaskbarWidgetWindowDelegate& delegate, Log* log, ID2D1Factory* factory);
    // Clears the accessibility link and releases the render target, the DIB, the memory DC and the window. Create may follow.
    void Destroy();
    // The window handle, or null before Create and after Destroy.
    HWND Hwnd() const;
    // Sets the surface size in device pixels (each side at least 1). The DIB and the render target are recreated only when the
    // size changes; a change of the window's DPI alone sets the DPI of the target. False when the surface cannot be made.
    bool Resize(int widthPx, int heightPx);
    // The render target of the surface, with the identity transform and grayscale text antialiasing. Its DPI is the DPI of the
    // window, so DIP coordinates map to device pixels at the window's scale. Null while the surface is not made.
    ID2D1RenderTarget* Target();
    // Starts a draw and clears the surface to the 1/255 background. False when there is no surface or no target.
    bool BeginDraw();
    // Ends the draw that BeginDraw started. False when the draw failed. Any failure drops the target; the next BeginDraw makes
    // a new one.
    bool EndDraw();
    // Shows the surface with its top-left corner at topLeftPx (screen pixels) and the constant alpha (0 transparent, 255
    // opaque) through UpdateLayeredWindow. False when the surface is not made or the call fails.
    bool Present(POINT topLeftPx, std::uint8_t alpha);
    // Shows or hides the window without activating it.
    void SetVisible(bool visible);
    // Starts the animation timer of the window: WM_TIMER with kWidgetAnimationTimerId every kWidgetAnimationPeriodMs. False
    // when the window is not made or the timer cannot be set.
    bool StartAnimationTimer();
    // Stops the animation timer. Safe when it is not running.
    void StopAnimationTimer();
    // Starts the watch timer of the window: WM_TIMER with kWidgetWatchTimerId every kWidgetWatchPeriodMs. False when the window
    // is not made or the timer cannot be set.
    bool StartWatchTimer();
    // Stops the watch timer. Safe when it is not running.
    void StopWatchTimer();
    // Makes the taskbar window the owner of the widget window. Windows 11 moves the taskbar to a higher z-order band while the
    // Start menu or Search is open, and an owned window is drawn above its owner, so the widget stays above the taskbar then.
    // Ownership across processes is allowed and the window survives the destruction of its owner, so after an Explorer restart
    // this is called again with the new taskbar window. A null taskbar clears the owner.
    void AttachToTaskbar(HWND taskbar);
    // True while the window is shown.
    bool IsVisible() const;
    // The accessibility object that answers WM_GETOBJECT, or null. The window does not own it: the host clears the link before
    // it destroys the object.
    void SetAccessibility(TaskbarWidgetAccessibility* accessibility);

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT Dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    // Creates the render target bound to the DIB. False when Direct2D refuses.
    bool CreateTarget();
    // Releases the render target, selects the previous bitmap back into the memory DC and deletes the DIB.
    void ReleaseSurface();

    ITaskbarWidgetWindowDelegate* delegate_ = nullptr;
    Log* log_ = nullptr;
    TaskbarWidgetAccessibility* accessibility_ = nullptr;
    HWND hwnd_ = nullptr;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> target_;
    HDC memoryDc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ previousBitmap_ = nullptr;
    int width_ = 0;
    int height_ = 0;
    UINT dpi_ = 96;
};

}  // namespace vitalis::host
