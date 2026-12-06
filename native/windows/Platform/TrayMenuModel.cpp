// Pure parts of the tray context menu. Declarations and the design notes are in TrayMenuModel.h.
#include "TrayMenuModel.h"

#include <algorithm>

namespace vitalis {

namespace {

// The 16 px edge of the small icon at 96 DPI, and the bounds of the edge.
constexpr std::uint32_t kBaseEdgePx = 16;
constexpr std::uint32_t kBaseDpi = 96;
constexpr std::uint32_t kMinEdgePx = 16;
constexpr std::uint32_t kMaxEdgePx = 256;

}  // namespace

std::uint32_t MenuIconCodePoint(MenuIcon icon)
{
    switch (icon) {
    case MenuIcon::Settings:
        return 0xE713u;
    case MenuIcon::About:
        return 0xE946u;
    case MenuIcon::Quit:
        return 0xE711u;
    }
    return 0xE711u;
}

std::uint32_t MenuIconEdgePx(std::uint32_t dpi)
{
    // Rounded to the nearest pixel; the 64-bit product keeps a large DPI from wrapping.
    const std::uint64_t scaled = (static_cast<std::uint64_t>(dpi) * kBaseEdgePx + kBaseDpi / 2) / kBaseDpi;
    const std::uint64_t bounded = std::clamp<std::uint64_t>(scaled, kMinEdgePx, kMaxEdgePx);
    return static_cast<std::uint32_t>(bounded);
}

tokens::Rgba MenuGlyphColor(bool lightAppTheme)
{
    if (lightAppTheme) {
        return tokens::Rgba{0x1B, 0x1B, 0x1B, 0xFF};
    }
    return tokens::Rgba{0xFF, 0xFF, 0xFF, 0xFF};
}

bool LightAppThemeFromValue(std::optional<std::uint32_t> value)
{
    return !value.has_value() || *value != 0;
}

}  // namespace vitalis
