// Fullscreen rule tests (architecture Decision 10; ADR 0019 item 7; FR-012, D-007). FullscreenRule is pure, so the
// inputs are plain data here: the foreground class, its rectangle and monitor, the widget's monitor, the
// SHQueryUserNotificationState value and the ABN_FULLSCREENAPP flag. These tests prove the logic only. The rule is
// Not verified on hardware (validation/spike-record.md, fullscreen sources), so they say nothing about real games.
#include "TestHarness.h"

#include "Platform/FullscreenRule.h"

using vitalis::ForegroundInfo;
using vitalis::FullscreenRule;
using vitalis::NotificationState;
using vitalis::RectPx;

namespace {

// The widget's monitor, and a monitor to its right.
const RectPx kWidgetMonitor{0, 0, 1920, 1080};
const RectPx kOtherMonitor{1920, 0, 3840, 1080};

// A window of ordinary size on the widget's monitor, so that only the rule under test can hide the widget.
const RectPx kSmallWindow{100, 100, 900, 700};

ForegroundInfo MakeForeground(const wchar_t* className, const RectPx& rect, const RectPx& monitor)
{
    return ForegroundInfo{className, rect, monitor};
}

// Feeds one foreground snapshot to a fresh rule with the widget on kWidgetMonitor; returns whether it hides.
bool HiddenFor(const ForegroundInfo& foreground, NotificationState state)
{
    FullscreenRule rule;
    return rule.OnForeground(foreground, kWidgetMonitor, state);
}

}  // namespace

TEST(fullscreen_rule_starts_shown)
{
    FullscreenRule rule;
    CHECK(!rule.Hidden());
}

TEST(fullscreen_rule_window_covering_the_widget_monitor_hides)
{
    CHECK(HiddenFor(MakeForeground(L"GameWindow", kWidgetMonitor, kWidgetMonitor), NotificationState::NotPresent));
}

TEST(fullscreen_rule_window_larger_than_the_monitor_hides)
{
    const RectPx larger{-10, -10, 1930, 1090};
    CHECK(HiddenFor(MakeForeground(L"GameWindow", larger, kWidgetMonitor), NotificationState::NotPresent));
}

TEST(fullscreen_rule_window_one_pixel_short_of_the_monitor_does_not_hide)
{
    // A borderless window with a 1 px gap on the right, the bottom or the top is not full screen (ADR 0019 item 7).
    const RectPx shortRight{0, 0, 1919, 1080};
    const RectPx shortBottom{0, 0, 1920, 1079};
    const RectPx gapTop{0, 1, 1920, 1080};
    CHECK(!HiddenFor(MakeForeground(L"GameWindow", shortRight, kWidgetMonitor), NotificationState::NotPresent));
    CHECK(!HiddenFor(MakeForeground(L"GameWindow", shortBottom, kWidgetMonitor), NotificationState::NotPresent));
    CHECK(!HiddenFor(MakeForeground(L"GameWindow", gapTop, kWidgetMonitor), NotificationState::NotPresent));
}

TEST(fullscreen_rule_maximized_window_with_caption_is_not_full_screen)
{
    // A maximized window keeps its caption. With the taskbar on auto-hide it extends about 9 px past the monitor
    // on each side (ADR 0019, Amendment). Windows does not count it as full screen, so the widget is not hidden.
    const RectPx maximized{-9, -9, kWidgetMonitor.right + 9, kWidgetMonitor.bottom + 9};
    ForegroundInfo foreground = MakeForeground(L"SunAwtFrame", maximized, kWidgetMonitor);
    foreground.hasCaption = true;
    CHECK(!HiddenFor(foreground, NotificationState::NotPresent));
}

TEST(fullscreen_rule_same_window_without_caption_is_full_screen)
{
    const RectPx maximized{-9, -9, kWidgetMonitor.right + 9, kWidgetMonitor.bottom + 9};
    ForegroundInfo foreground = MakeForeground(L"SunAwtFrame", maximized, kWidgetMonitor);
    foreground.hasCaption = false;
    CHECK(HiddenFor(foreground, NotificationState::NotPresent));
}

TEST(fullscreen_rule_caption_does_not_stop_the_notification_state)
{
    // Source 2 does not look at the caption, so a captioned window on the widget's monitor still hides in a
    // full-screen state.
    ForegroundInfo foreground = MakeForeground(L"SunAwtFrame", kWidgetMonitor, kWidgetMonitor);
    foreground.hasCaption = true;
    CHECK(HiddenFor(foreground, NotificationState::RunningD3DFullScreen));
}

TEST(fullscreen_rule_progman_covering_the_monitor_does_not_hide)
{
    CHECK(!HiddenFor(MakeForeground(L"Progman", kWidgetMonitor, kWidgetMonitor), NotificationState::NotPresent));
}

TEST(fullscreen_rule_workerw_covering_the_monitor_does_not_hide)
{
    CHECK(!HiddenFor(MakeForeground(L"WorkerW", kWidgetMonitor, kWidgetMonitor), NotificationState::NotPresent));
}

TEST(fullscreen_rule_shell_tray_wnd_covering_the_monitor_does_not_hide)
{
    CHECK(!HiddenFor(MakeForeground(L"Shell_TrayWnd", kWidgetMonitor, kWidgetMonitor),
                     NotificationState::NotPresent));
}

TEST(fullscreen_rule_shell_secondary_tray_wnd_covering_the_monitor_does_not_hide)
{
    CHECK(!HiddenFor(MakeForeground(L"Shell_SecondaryTrayWnd", kWidgetMonitor, kWidgetMonitor),
                     NotificationState::NotPresent));
}

// The XAML host of Explorer covers the monitor without a caption, as the shell does. It hid the widget on the owner's
// PC, so it is listed with the shell windows (ADR 0019 item 7).
TEST(fullscreen_rule_shell_xaml_host_covering_the_monitor_is_not_full_screen)
{
    CHECK(!HiddenFor(MakeForeground(L"XamlExplorerHostIslandWindow", kWidgetMonitor, kWidgetMonitor),
                     NotificationState::NotPresent));
}

// The core window class covers the monitor without a caption as well, so it is listed with the shell windows too.
TEST(fullscreen_rule_core_window_covering_the_monitor_is_not_full_screen)
{
    CHECK(!HiddenFor(MakeForeground(L"Windows.UI.Core.CoreWindow", kWidgetMonitor, kWidgetMonitor),
                     NotificationState::NotPresent));
}

TEST(fullscreen_rule_fullscreen_window_on_another_monitor_does_not_hide)
{
    CHECK(!HiddenFor(MakeForeground(L"GameWindow", kOtherMonitor, kOtherMonitor), NotificationState::NotPresent));
}

TEST(fullscreen_rule_busy_on_the_widget_monitor_hides)
{
    CHECK(HiddenFor(MakeForeground(L"Notepad", kSmallWindow, kWidgetMonitor), NotificationState::Busy));
}

TEST(fullscreen_rule_running_d3d_full_screen_on_the_widget_monitor_hides)
{
    CHECK(HiddenFor(MakeForeground(L"Notepad", kSmallWindow, kWidgetMonitor),
                    NotificationState::RunningD3DFullScreen));
}

TEST(fullscreen_rule_presentation_mode_on_the_widget_monitor_hides)
{
    CHECK(HiddenFor(MakeForeground(L"Notepad", kSmallWindow, kWidgetMonitor), NotificationState::PresentationMode));
}

TEST(fullscreen_rule_notification_states_on_another_monitor_do_not_hide)
{
    const NotificationState fullScreenStates[] = {NotificationState::Busy, NotificationState::RunningD3DFullScreen,
                                                  NotificationState::PresentationMode};
    for (const NotificationState state : fullScreenStates) {
        CHECK(!HiddenFor(MakeForeground(L"Notepad", kSmallWindow, kOtherMonitor), state));
    }
}

TEST(fullscreen_rule_other_notification_states_do_not_hide)
{
    CHECK(!HiddenFor(MakeForeground(L"Notepad", kSmallWindow, kWidgetMonitor),
                     NotificationState::AcceptsNotifications));
    CHECK(!HiddenFor(MakeForeground(L"Notepad", kSmallWindow, kWidgetMonitor), NotificationState::NotPresent));
    CHECK(!HiddenFor(MakeForeground(L"Notepad", kSmallWindow, kWidgetMonitor), NotificationState::QuietTime));
    CHECK(!HiddenFor(MakeForeground(L"Notepad", kSmallWindow, kWidgetMonitor), NotificationState::App));
}

TEST(fullscreen_rule_app_bar_open_hides)
{
    FullscreenRule rule;
    rule.OnAppBarFullscreen(true);
    CHECK(rule.Hidden());
}

TEST(fullscreen_rule_app_bar_close_shows)
{
    FullscreenRule rule;
    rule.OnAppBarFullscreen(true);
    rule.OnAppBarFullscreen(false);
    CHECK(!rule.Hidden());
}

TEST(fullscreen_rule_app_bar_open_holds_while_the_foreground_clears)
{
    // The sources combine: the app bar flag still hides after the foreground rule has cleared.
    FullscreenRule rule;
    rule.OnAppBarFullscreen(true);
    CHECK(rule.OnForeground(MakeForeground(L"Notepad", kSmallWindow, kWidgetMonitor),
                            kWidgetMonitor, NotificationState::NotPresent));
    rule.OnAppBarFullscreen(false);
    CHECK(!rule.Hidden());
}

TEST(fullscreen_rule_shows_again_when_the_window_stops_covering_the_monitor)
{
    FullscreenRule rule;
    CHECK(rule.OnForeground(MakeForeground(L"GameWindow", kWidgetMonitor, kWidgetMonitor),
                            kWidgetMonitor, NotificationState::NotPresent));
    CHECK(!rule.OnForeground(MakeForeground(L"Notepad", kSmallWindow, kWidgetMonitor),
                             kWidgetMonitor, NotificationState::NotPresent));
    CHECK(!rule.Hidden());
}

// NotificationState values outside the QUNS list (0 and 8) hide nothing, on the widget's monitor or any other.
TEST(fullscreen_rule_notification_values_outside_the_list_hide_nothing)
{
    const NotificationState outside[] = {static_cast<NotificationState>(0), static_cast<NotificationState>(8)};
    for (const NotificationState state : outside) {
        CHECK(!HiddenFor(MakeForeground(L"Notepad", kSmallWindow, kWidgetMonitor), state));
        CHECK(!HiddenFor(MakeForeground(L"Notepad", kSmallWindow, kOtherMonitor), state));
    }
}

// An all-zero input (no foreground window could be read) gives not hidden, whatever the notification state.
TEST(fullscreen_rule_all_zero_input_gives_not_hidden)
{
    const ForegroundInfo zero{};
    const RectPx zeroMonitor{};
    FullscreenRule rule;
    CHECK(!rule.OnForeground(zero, zeroMonitor, NotificationState::NotPresent));
    CHECK(!rule.OnForeground(zero, zeroMonitor, NotificationState::Busy));
    CHECK(!rule.Hidden());
}

// An empty foreground rectangle or monitor, or an empty widget monitor, gives not hidden before any comparison, even when
// the notification state is full screen.
TEST(fullscreen_rule_empty_rectangles_give_not_hidden)
{
    const RectPx zero{};
    CHECK(!HiddenFor(MakeForeground(L"Notepad", zero, kWidgetMonitor), NotificationState::Busy));
    CHECK(!HiddenFor(MakeForeground(L"GameWindow", kWidgetMonitor, zero), NotificationState::Busy));

    FullscreenRule rule;
    CHECK(!rule.OnForeground(MakeForeground(L"GameWindow", kWidgetMonitor, kWidgetMonitor), zero,
                             NotificationState::Busy));
    // A rectangle with no area (left equals right) is empty as well.
    const RectPx flat{100, 100, 100, 700};
    CHECK(!HiddenFor(MakeForeground(L"Notepad", flat, kWidgetMonitor), NotificationState::PresentationMode));
}

// An empty input clears a hide that the last foreground gave: the window rule does not stay on.
TEST(fullscreen_rule_empty_input_clears_the_window_rule)
{
    FullscreenRule rule;
    CHECK(rule.OnForeground(MakeForeground(L"GameWindow", kWidgetMonitor, kWidgetMonitor), kWidgetMonitor,
                            NotificationState::NotPresent));
    CHECK(!rule.OnForeground(ForegroundInfo{}, RectPx{}, NotificationState::NotPresent));
    CHECK(!rule.Hidden());
}
