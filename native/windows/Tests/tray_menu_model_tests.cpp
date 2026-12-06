// Tests for the pure parts of the tray context menu (Platform/TrayMenuModel.{h,cpp}; FR-025, adr/0008).
// The Win32 menu, its item bitmaps and the uxtheme dark-mode opt-in live in Vitalis/Host and are not
// linked by the tests; they are checked by a run of Vitalis.exe on the owner's machine.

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

// The icon edge is the small icon size at the display DPI: 16 px at 96 DPI, scaled with the display.
TEST(tray_menu_icon_edge_follows_dpi)
{
    CHECK_EQ(vitalis::MenuIconEdgePx(96), 16u);
    CHECK_EQ(vitalis::MenuIconEdgePx(120), 20u);
    CHECK_EQ(vitalis::MenuIconEdgePx(144), 24u);
    CHECK_EQ(vitalis::MenuIconEdgePx(192), 32u);
}

// The glyph is white on the dark app theme and #1B1B1B on the light one, fully opaque.
TEST(tray_menu_glyph_color_follows_app_theme)
{
    const vitalis::tokens::Rgba dark = vitalis::MenuGlyphColor(false);
    CHECK_EQ(static_cast<int>(dark.r), 0xFF);
    CHECK_EQ(static_cast<int>(dark.g), 0xFF);
    CHECK_EQ(static_cast<int>(dark.b), 0xFF);
    CHECK_EQ(static_cast<int>(dark.a), 0xFF);

    const vitalis::tokens::Rgba light = vitalis::MenuGlyphColor(true);
    CHECK_EQ(static_cast<int>(light.r), 0x1B);
    CHECK_EQ(static_cast<int>(light.g), 0x1B);
    CHECK_EQ(static_cast<int>(light.b), 0x1B);
    CHECK_EQ(static_cast<int>(light.a), 0xFF);
}

// AppsUseLightTheme: 0 is the dark app theme, any other value the light one; a missing value reads as light.
TEST(tray_menu_apps_theme_value_maps_to_light_flag)
{
    CHECK(vitalis::LightAppThemeFromValue(std::nullopt));
    CHECK(vitalis::LightAppThemeFromValue(std::optional<std::uint32_t>(1u)));
    CHECK(!vitalis::LightAppThemeFromValue(std::optional<std::uint32_t>(0u)));
}
