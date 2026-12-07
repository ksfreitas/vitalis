// Tests for the pure parts of the tray context menu (Platform/TrayMenuModel.{h,cpp}; FR-025, adr/0008).
// The menu window (Vitalis/Host/TrayMenuWindow) is not linked by the tests; the layout, the model and the drawing are
// tested in tray_menu_layout_tests.cpp and tray_menu_render_tests.cpp, and the window by a run of Vitalis.exe.

#include "TestHarness.h"

#include "Platform/TrayMenuModel.h"

#include <cstdint>
#include <optional>

namespace {

using vitalis::MenuIcon;

}  // namespace

// The three items use the gear, info-in-circle and cancel (X) glyphs of Segoe Fluent Icons.
TEST(tray_menu_icons_are_gear_info_and_cancel_glyphs)
{
    CHECK_EQ(vitalis::MenuIconCodePoint(MenuIcon::Settings), 0xE713u);
    CHECK_EQ(vitalis::MenuIconCodePoint(MenuIcon::About), 0xE946u);
    CHECK_EQ(vitalis::MenuIconCodePoint(MenuIcon::Quit), 0xE711u);
}

// AppsUseLightTheme: 0 is the dark app theme, any other value the light one; a missing value reads as light.
TEST(tray_menu_apps_theme_value_maps_to_light_flag)
{
    CHECK(vitalis::LightAppThemeFromValue(std::nullopt));
    CHECK(vitalis::LightAppThemeFromValue(std::optional<std::uint32_t>(1u)));
    CHECK(!vitalis::LightAppThemeFromValue(std::optional<std::uint32_t>(0u)));
}
