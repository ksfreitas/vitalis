#pragma once
// Pure parts of the tray context menu (FR-025, adr/0008): the icon of each item, its glyph code point and the reading of
// the app theme value. No Win32 calls here, so the tests link this file alone. The layout and the item model are in
// TrayMenuLayout.h, the drawing in TrayMenuDraw.h and the window in Vitalis/Host/TrayMenuWindow.h.

#include <cstdint>
#include <optional>

namespace vitalis {

// The icon of each context menu item, in display order: Settings, About, Quit.
enum class MenuIcon : std::uint8_t { Settings, About, Quit };

// Code point of the icon's glyph in Segoe Fluent Icons (Segoe MDL2 Assets on older systems):
// gear for Settings, info in a circle for About, cancel (X) for Quit. All three are in the BMP.
std::uint32_t MenuIconCodePoint(MenuIcon icon);

// The app theme from the AppsUseLightTheme value: 0 is the dark theme, any other value the light
// one. A missing value reads as light, which is the Windows default.
bool LightAppThemeFromValue(std::optional<std::uint32_t> value);

}  // namespace vitalis
