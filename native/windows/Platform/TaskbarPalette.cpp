// Colors of the taskbar widget (see TaskbarPalette.h). Pure: no Win32 call and no state.

#include "TaskbarPalette.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vitalis {
namespace {

// Alpha of the secondary inks, as a fraction of the ink's alpha (contracts.md, macOS parity).
constexpr double kLabelAlpha = 0.65;
constexpr double kDimAlpha = 0.5;
constexpr double kLabelDimAlpha = 0.35;

// One sRGB channel as linear light, with the WCAG 2.x transfer function.
double LinearChannel(std::uint8_t channel)
{
    const double value = static_cast<double>(channel) / 255.0;
    return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

// WCAG 2.x relative luminance: 0 for black, 1 for white.
double RelativeLuminance(const tokens::Rgba& color)
{
    return 0.2126 * LinearChannel(color.r) + 0.7152 * LinearChannel(color.g) + 0.0722 * LinearChannel(color.b);
}

// The color with its alpha scaled by factor and rounded to 8 bits (255 * 0.65 is 165.75, which rounds to 166).
tokens::Rgba WithAlpha(const tokens::Rgba& color, double factor)
{
    const long alpha = std::lround(static_cast<double>(color.a) * factor);
    return tokens::Rgba{color.r, color.g, color.b, static_cast<std::uint8_t>(alpha)};
}

// The base color: the accent when it is on the taskbar, otherwise the taskbar token of the system theme.
tokens::Rgba BaseColor(const TaskbarPaletteInput& input)
{
    if (input.accentOnTaskbar) {
        return input.accent;
    }
    return input.systemUsesLightTheme ? tokens::kLight.kTaskbar : tokens::kDark.kTaskbar;
}

}  // namespace

TaskbarPalette MakeTaskbarPalette(const TaskbarPaletteInput& input)
{
    // The token set follows the ink: the dark ink comes with the light set, the white ink with the dark set.
    const tokens::ThemeColors& colors = UseDarkInk(BaseColor(input)) ? tokens::kLight : tokens::kDark;

    TaskbarPalette palette{};
    palette.ink = colors.kTrayInk;
    palette.label = WithAlpha(colors.kTrayInk, kLabelAlpha);
    palette.dim = WithAlpha(colors.kTrayInk, kDimAlpha);
    palette.labelDim = WithAlpha(colors.kTrayInk, kLabelDimAlpha);
    palette.warning = colors.kStatusWarn;
    palette.critical = colors.kStatusCrit;
    return palette;
}

bool UseDarkInk(const tokens::Rgba& base)
{
    return ContrastRatio(tokens::kLight.kTrayInk, base) > ContrastRatio(tokens::kDark.kTrayInk, base);
}

double ContrastRatio(const tokens::Rgba& a, const tokens::Rgba& b)
{
    const double first = RelativeLuminance(a);
    const double second = RelativeLuminance(b);
    return (std::max(first, second) + 0.05) / (std::min(first, second) + 0.05);
}

}  // namespace vitalis
