// Fullscreen rule of the taskbar widget. Declaration and rule in FullscreenRule.h.
#include "FullscreenRule.h"

namespace vitalis {

namespace {

// True when both rectangles have the same edges.
bool SameRect(const RectPx& a, const RectPx& b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

// True when window contains the whole of monitor, edges included.
bool Contains(const RectPx& window, const RectPx& monitor)
{
    return window.left <= monitor.left && window.top <= monitor.top && window.right >= monitor.right &&
           window.bottom >= monitor.bottom;
}

// The desktop and the shell windows never count as full screen (ADR 0021 item 7). The XAML hosts of Explorer and the
// shell flyout windows cover the monitor without a caption, so they are listed too (measured on the owner's PC: the
// foreground class XamlExplorerHostIslandWindow hid the widget).
bool IsDesktopOrShell(const std::wstring& className)
{
    return className == L"Progman" || className == L"WorkerW" || className == L"Shell_TrayWnd" ||
           className == L"Shell_SecondaryTrayWnd" || className == L"XamlExplorerHostIslandWindow" ||
           className == L"ForegroundStaging" || className == L"Windows.UI.Core.CoreWindow" ||
           className == L"Shell_InputSwitchTopLevelWindow" || className == L"TopLevelWindowForOverflowXamlIsland";
}

bool IsFullScreenNotification(NotificationState state)
{
    return state == NotificationState::Busy || state == NotificationState::RunningD3DFullScreen ||
           state == NotificationState::PresentationMode;
}

// True when a rectangle has no area: its right edge is not past its left edge, or its bottom is not past its top.
bool IsEmpty(const RectPx& rect)
{
    return rect.right <= rect.left || rect.bottom <= rect.top;
}

}  // namespace

bool FullscreenRule::OnForeground(const ForegroundInfo& foreground, const RectPx& widgetMonitor,
                                  NotificationState state)
{
    // A foreground window or monitor that could not be read (all zero) gives no evidence of full screen: not hidden.
    if (IsEmpty(foreground.rect) || IsEmpty(foreground.monitor) || IsEmpty(widgetMonitor)) {
        foregroundHides_ = false;
        return Hidden();
    }
    const bool onWidgetMonitor = SameRect(foreground.monitor, widgetMonitor);
    const bool coversMonitor = onWidgetMonitor && !IsDesktopOrShell(foreground.className) && !foreground.hasCaption &&
                               Contains(foreground.rect, widgetMonitor);
    const bool notificationFullScreen = onWidgetMonitor && IsFullScreenNotification(state);
    foregroundHides_ = coversMonitor || notificationFullScreen;
    return Hidden();
}

void FullscreenRule::OnAppBarFullscreen(bool open)
{
    appBarOpen_ = open;
}

bool FullscreenRule::Hidden() const
{
    return foregroundHides_ || appBarOpen_;
}

}  // namespace vitalis
