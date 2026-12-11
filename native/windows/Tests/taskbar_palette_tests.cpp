// Tests for the taskbar widget palette (Platform/TaskbarPalette.{h,cpp}; FR-009, US-005, SC-004, D-004).
//
// The palette is pure: the system theme, ColorPrevalence and the accent color go in, and the ink and the
// derived colors come out. No pixel under the widget is sampled, so no window is needed here. The expected
// colors are the values of Tokens.h, which mirror design/vitalis-design-system/tokens.json.

#include "TestHarness.h"

#include "Platform/TaskbarPalette.h"
#include "Platform/Tokens.h"

#include <cmath>
#include <cstdint>

namespace {

using vitalis::ContrastRatio;
using vitalis::MakeTaskbarPalette;
using vitalis::TaskbarPalette;
using vitalis::TaskbarPaletteInput;
using vitalis::UseDarkInk;
using vitalis::tokens::Rgba;

// The accent of the spike record (#0063B1, a dark accent) and a light accent (#FFB900).
constexpr std::uint32_t kDarkAccent = 0x0063B1;
constexpr std::uint32_t kLightAccent = 0xFFB900;

// An opaque color from 0xRRGGBB.
Rgba Opaque(std::uint32_t rgb)
{
    return Rgba{static_cast<std::uint8_t>((rgb >> 16) & 0xFF), static_cast<std::uint8_t>((rgb >> 8) & 0xFF),
                static_cast<std::uint8_t>(rgb & 0xFF), 0xFF};
}

// Exact comparison of the four channels (Rgba has no operator==).
bool SameColor(const Rgba& a, const Rgba& b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

// Exact comparison of the color channels only.
bool SameRgb(const Rgba& a, const Rgba& b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

TaskbarPaletteInput Input(bool lightTheme, bool accentOnTaskbar, std::uint32_t accentRgb)
{
    TaskbarPaletteInput input;
    input.systemUsesLightTheme = lightTheme;
    input.accentOnTaskbar = accentOnTaskbar;
    input.accent = Opaque(accentRgb);
    return input;
}

}  // namespace

// Light system theme with the accent off: the taskbar is the light token, so the dark ink (#111418).
TEST(taskbar_palette_light_theme_gives_dark_ink)
{
    const TaskbarPalette palette = MakeTaskbarPalette(Input(true, false, kDarkAccent));
    CHECK(SameColor(palette.ink, Opaque(0x111418)));
    CHECK(SameColor(palette.ink, vitalis::tokens::kLight.kTrayInk));
}

// Dark system theme with the accent off: the taskbar is the dark token, so the white ink.
TEST(taskbar_palette_dark_theme_gives_white_ink)
{
    const TaskbarPalette palette = MakeTaskbarPalette(Input(false, false, kDarkAccent));
    CHECK(SameColor(palette.ink, Opaque(0xFFFFFF)));
    CHECK(SameColor(palette.ink, vitalis::tokens::kDark.kTrayInk));
}

// With ColorPrevalence off the accent is not on the taskbar, so the accent does not change the ink.
TEST(taskbar_palette_accent_off_ignores_accent_color)
{
    CHECK(SameColor(MakeTaskbarPalette(Input(true, false, kLightAccent)).ink, Opaque(0x111418)));
    CHECK(SameColor(MakeTaskbarPalette(Input(false, false, kLightAccent)).ink, Opaque(0xFFFFFF)));
}

// ColorPrevalence on: the accent is the base. The light accent #FFB900 gives the dark ink under either theme.
TEST(taskbar_palette_light_accent_on_taskbar_gives_dark_ink)
{
    CHECK(SameColor(MakeTaskbarPalette(Input(false, true, kLightAccent)).ink, Opaque(0x111418)));
    CHECK(SameColor(MakeTaskbarPalette(Input(true, true, kLightAccent)).ink, Opaque(0x111418)));
}

// The dark accent #0063B1 gives the white ink under either theme.
TEST(taskbar_palette_dark_accent_on_taskbar_gives_white_ink)
{
    CHECK(SameColor(MakeTaskbarPalette(Input(false, true, kDarkAccent)).ink, Opaque(0xFFFFFF)));
    CHECK(SameColor(MakeTaskbarPalette(Input(true, true, kDarkAccent)).ink, Opaque(0xFFFFFF)));
}

// The base decides the ink by WCAG contrast. #0063B1 has more contrast with white than with the dark ink, and
// #FFB900 the opposite, so the two examples above follow from the ratios.
TEST(taskbar_palette_use_dark_ink_follows_base_contrast)
{
    CHECK(UseDarkInk(Opaque(0xECEEF1)));   // taskbar token, light theme
    CHECK(!UseDarkInk(Opaque(0x202226)));  // taskbar token, dark theme
    CHECK(UseDarkInk(Opaque(kLightAccent)));
    CHECK(!UseDarkInk(Opaque(kDarkAccent)));
    CHECK(ContrastRatio(Opaque(0xFFFFFF), Opaque(kDarkAccent)) >
          ContrastRatio(Opaque(0x111418), Opaque(kDarkAccent)));
    CHECK(ContrastRatio(Opaque(0x111418), Opaque(kLightAccent)) >
          ContrastRatio(Opaque(0xFFFFFF), Opaque(kLightAccent)));
}

// For a spread of accents, the ink is one of the two inks and has at least the contrast of the other one.
TEST(taskbar_palette_chosen_ink_has_the_higher_contrast)
{
    const std::uint32_t accents[] = {0x000000, 0x767676, 0x808080, 0xAAAAAA, 0xFFFFFF, 0x0063B1,
                                     0xFFB900, 0xE81123, 0x107C10, 0x00B7C3, 0x8764B8};
    for (const std::uint32_t accent : accents) {
        const TaskbarPalette palette = MakeTaskbarPalette(Input(false, true, accent));
        const Rgba base = Opaque(accent);
        const double inkRatio = ContrastRatio(palette.ink, base);
        CHECK(SameRgb(palette.ink, Opaque(0x111418)) || SameRgb(palette.ink, Opaque(0xFFFFFF)));
        CHECK(inkRatio >= ContrastRatio(Opaque(0x111418), base));
        CHECK(inkRatio >= ContrastRatio(Opaque(0xFFFFFF), base));
    }
}

// WCAG 2.x ratios: 21:1 for black on white, 1:1 for a color on itself, and 4.54:1 for #767676 on white (the
// published value). The ratio does not depend on the order of the two colors.
TEST(taskbar_palette_contrast_ratio_matches_wcag)
{
    CHECK(std::fabs(ContrastRatio(Opaque(0x000000), Opaque(0xFFFFFF)) - 21.0) < 1e-6);
    CHECK(std::fabs(ContrastRatio(Opaque(0x123456), Opaque(0x123456)) - 1.0) < 1e-9);
    CHECK(std::fabs(ContrastRatio(Opaque(0x767676), Opaque(0xFFFFFF)) - 4.54) < 0.01);
    CHECK(ContrastRatio(Opaque(kDarkAccent), Opaque(0xFFFFFF)) ==
          ContrastRatio(Opaque(0xFFFFFF), Opaque(kDarkAccent)));
}

// The label, dim and label dim are the ink at 0.65, 0.5 and 0.35 of its alpha, rounded to 8 bits:
// 255 * 0.65 = 165.75 gives 166, 255 * 0.5 = 127.5 gives 128 (rounded half up), and 255 * 0.35 = 89.25 gives 89.
// Their color channels are the ink's, under both themes.
TEST(taskbar_palette_secondary_inks_are_the_ink_at_fixed_alphas)
{
    const TaskbarPalette palettes[] = {MakeTaskbarPalette(Input(true, false, kDarkAccent)),
                                       MakeTaskbarPalette(Input(false, false, kDarkAccent))};
    for (const TaskbarPalette& palette : palettes) {
        CHECK_EQ(static_cast<int>(palette.ink.a), 255);
        CHECK(SameRgb(palette.label, palette.ink));
        CHECK(SameRgb(palette.dim, palette.ink));
        CHECK(SameRgb(palette.labelDim, palette.ink));
        CHECK_EQ(static_cast<int>(palette.label.a), 166);
        CHECK_EQ(static_cast<int>(palette.dim.a), 128);
        CHECK_EQ(static_cast<int>(palette.labelDim.a), 89);
    }
}

// The dark ink takes the status colors of the light token set: status-warn #9A6700 and status-crit #B3261E.
TEST(taskbar_palette_status_colors_follow_the_dark_ink_set)
{
    const TaskbarPalette light = MakeTaskbarPalette(Input(true, false, kDarkAccent));
    CHECK(SameColor(light.warning, vitalis::tokens::kLight.kStatusWarn));
    CHECK(SameColor(light.critical, vitalis::tokens::kLight.kStatusCrit));
    CHECK(SameColor(light.warning, Opaque(0x9A6700)));
    CHECK(SameColor(light.critical, Opaque(0xB3261E)));

    // A light accent on the taskbar also takes the dark ink, so the same set.
    const TaskbarPalette accent = MakeTaskbarPalette(Input(false, true, kLightAccent));
    CHECK(SameColor(accent.warning, Opaque(0x9A6700)));
    CHECK(SameColor(accent.critical, Opaque(0xB3261E)));
}

// The white ink takes the status colors of the dark token set: status-warn #F0B429 and status-crit #FF7B72.
TEST(taskbar_palette_status_colors_follow_the_white_ink_set)
{
    const TaskbarPalette dark = MakeTaskbarPalette(Input(false, false, kDarkAccent));
    CHECK(SameColor(dark.warning, vitalis::tokens::kDark.kStatusWarn));
    CHECK(SameColor(dark.critical, vitalis::tokens::kDark.kStatusCrit));
    CHECK(SameColor(dark.warning, Opaque(0xF0B429)));
    CHECK(SameColor(dark.critical, Opaque(0xFF7B72)));

    // A dark accent on the taskbar also takes the white ink, so the same set.
    const TaskbarPalette accent = MakeTaskbarPalette(Input(true, true, kDarkAccent));
    CHECK(SameColor(accent.warning, Opaque(0xF0B429)));
    CHECK(SameColor(accent.critical, Opaque(0xFF7B72)));
}

// WCAG threshold, gray #767676 (the published 4.54:1 on white). Against the dark ink #111418 it is about 4.07:1 and
// against white about 4.54:1, so the white ink has the higher ratio and is chosen, under either theme.
TEST(taskbar_palette_wcag_threshold_767676_takes_the_white_ink)
{
    const Rgba gray = Opaque(0x767676);
    CHECK(std::fabs(ContrastRatio(Opaque(0x111418), gray) - 4.07) < 0.02);
    CHECK(std::fabs(ContrastRatio(Opaque(0xFFFFFF), gray) - 4.54) < 0.02);
    CHECK(!UseDarkInk(gray));
    CHECK(SameColor(MakeTaskbarPalette(Input(true, true, 0x767676)).ink, vitalis::tokens::kDark.kTrayInk));
    CHECK(SameColor(MakeTaskbarPalette(Input(false, true, 0x767676)).ink, vitalis::tokens::kDark.kTrayInk));
}

// WCAG threshold, gray #808080. Against white it is about 3.95:1 and against the dark ink about 4.68:1, so the dark ink
// has the higher ratio and is chosen, under either theme.
TEST(taskbar_palette_wcag_threshold_808080_takes_the_dark_ink)
{
    const Rgba gray = Opaque(0x808080);
    CHECK(std::fabs(ContrastRatio(Opaque(0xFFFFFF), gray) - 3.95) < 0.02);
    CHECK(std::fabs(ContrastRatio(Opaque(0x111418), gray) - 4.68) < 0.02);
    CHECK(UseDarkInk(gray));
    CHECK(SameColor(MakeTaskbarPalette(Input(true, true, 0x808080)).ink, vitalis::tokens::kLight.kTrayInk));
    CHECK(SameColor(MakeTaskbarPalette(Input(false, true, 0x808080)).ink, vitalis::tokens::kLight.kTrayInk));
}
