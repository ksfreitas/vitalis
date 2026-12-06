#pragma once
// Pure parts of the tray context menu (FR-025, adr/0008): the icon of each item, its glyph code point,
// the icon edge for a DPI, the glyph color of the app theme and the reading of the app theme value.
// No Win32 calls here, so the tests link this file alone. The menu itself is in Vitalis/Host/TrayMenuStyle.

#include "Tokens.h"

#include <cstdint>
#include <optional>

namespace vitalis {

// The icon of each context menu item, in display order: Settings, About, Quit.
enum class MenuIcon : std::uint8_t { Settings, About, Quit };

// Code point of the icon's glyph in Segoe Fluent Icons (Segoe MDL2 Assets on older systems):
// gear for Settings, info in a circle for About, cancel (X) for Quit. All three are in the BMP.
std::uint32_t MenuIconCodePoint(MenuIcon icon);

// Icon edge in pixels for a DPI: 16 at 96 DPI, scaled and rounded to the nearest pixel, and kept
// between 16 and 256. The host uses it only when the system reports no small icon size for the DPI.
std::uint32_t MenuIconEdgePx(std::uint32_t dpi);

// Glyph color: white on the dark app theme, #1B1B1B on the light one. Always opaque.
tokens::Rgba MenuGlyphColor(bool lightAppTheme);

// The app theme from the AppsUseLightTheme value: 0 is the dark theme, any other value the light
// one. A missing value reads as light, which is the Windows default.
bool LightAppThemeFromValue(std::optional<std::uint32_t> value);

}  // namespace vitalis
