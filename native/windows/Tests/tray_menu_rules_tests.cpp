// Tests for the rules of the tray context menu (Platform/TrayMenuRules.{h,cpp}, ADR 0008) and for the input rule of a panel that
// is fading out (Platform/PanelFade.h, PanelClosingRoute, ADR 0023). No window is made, so tests.exe needs no display.

#include "TestHarness.h"

#include "Platform/PanelFade.h"
#include "Platform/TrayMenuRules.h"

#include <windows.h>

#include <cstddef>
#include <optional>

namespace {

using vitalis::PanelClosingMessage;
using vitalis::PanelClosingRoute;
using vitalis::TrayMenuKey;
using vitalis::TrayMenuRoute;
using vitalis::TrayMenuRowAfterKey;
using vitalis::TrayMenuShowRoute;

// The menu of the tests has three rows.
constexpr std::size_t kRows = 3;

std::size_t After(TrayMenuKey key, std::optional<std::size_t> focused)
{
    return TrayMenuRowAfterKey(key, focused, kRows);
}

}  // namespace

// Down and Up wrap at either end of a three-row menu, Home takes the first row and End the last, and with no row focused
// Down takes the first and Up the last.
TEST(tray_menu_row_after_key_wraps_and_starts_at_the_ends)
{
    CHECK_EQ(After(TrayMenuKey::Down, std::nullopt), std::size_t{0});
    CHECK_EQ(After(TrayMenuKey::Up, std::nullopt), std::size_t{2});
    CHECK_EQ(After(TrayMenuKey::Down, std::size_t{0}), std::size_t{1});
    CHECK_EQ(After(TrayMenuKey::Down, std::size_t{2}), std::size_t{0});
    CHECK_EQ(After(TrayMenuKey::Up, std::size_t{0}), std::size_t{2});
    CHECK_EQ(After(TrayMenuKey::Home, std::size_t{1}), std::size_t{0});
    CHECK_EQ(After(TrayMenuKey::End, std::size_t{1}), std::size_t{2});
    CHECK_EQ(After(TrayMenuKey::Home, std::nullopt), std::size_t{0});
    CHECK_EQ(After(TrayMenuKey::End, std::nullopt), std::size_t{2});
}

// A request is posted to the XAML menu only when it is available and its dispatcher runs. Unavailable wins over a dispatcher,
// and a menu with no dispatcher waits for one (the thread has not started its application yet).
TEST(tray_menu_show_route)
{
    CHECK(TrayMenuShowRoute(false, true) == TrayMenuRoute::Post);
    CHECK(TrayMenuShowRoute(false, false) == TrayMenuRoute::Wait);
    CHECK(TrayMenuShowRoute(true, true) == TrayMenuRoute::Fallback);
    CHECK(TrayMenuShowRoute(true, false) == TrayMenuRoute::Fallback);
}

// A panel that is fading out takes no input and changes nothing it shows (swallowed), lets the system handle activation, focus
// and accessibility, and handles painting, timers and destruction itself.
TEST(panel_closing_blocks_input_only)
{
    CHECK(PanelClosingRoute(WM_MOUSEMOVE) == PanelClosingMessage::Swallow);
    CHECK(PanelClosingRoute(WM_MOUSELEAVE) == PanelClosingMessage::Swallow);
    CHECK(PanelClosingRoute(WM_MOUSEWHEEL) == PanelClosingMessage::Swallow);
    CHECK(PanelClosingRoute(WM_LBUTTONDOWN) == PanelClosingMessage::Swallow);
    CHECK(PanelClosingRoute(WM_LBUTTONUP) == PanelClosingMessage::Swallow);
    CHECK(PanelClosingRoute(WM_KEYDOWN) == PanelClosingMessage::Swallow);
    CHECK(PanelClosingRoute(WM_VSCROLL) == PanelClosingMessage::Swallow);
    CHECK(PanelClosingRoute(WM_DPICHANGED) == PanelClosingMessage::Swallow);

    CHECK(PanelClosingRoute(WM_ACTIVATE) == PanelClosingMessage::SystemDefault);
    CHECK(PanelClosingRoute(WM_SETFOCUS) == PanelClosingMessage::SystemDefault);
    CHECK(PanelClosingRoute(WM_KILLFOCUS) == PanelClosingMessage::SystemDefault);
    CHECK(PanelClosingRoute(WM_GETOBJECT) == PanelClosingMessage::SystemDefault);

    CHECK(PanelClosingRoute(WM_PAINT) == PanelClosingMessage::Handle);
    CHECK(PanelClosingRoute(WM_TIMER) == PanelClosingMessage::Handle);
    CHECK(PanelClosingRoute(WM_DESTROY) == PanelClosingMessage::Handle);
}
