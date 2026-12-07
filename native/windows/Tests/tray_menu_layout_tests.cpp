// Tests for the pure parts of the tray context menu (Platform/TrayMenuLayout.{h,cpp}, Platform/TrayMenuModel.{h,cpp};
// FR-025, adr/0008 amendment of 2026-12-06): the metrics taken from telaviva-oled, the size and the item rectangles at
// each DPI, the hit test, the keyboard and pointer model, the placement next to the taskbar and the palette tokens.
// The Direct2D drawing is checked by tray_menu_render_tests.cpp.

#include "TestHarness.h"

#include "Platform/Tokens.h"
#include "Platform/TrayMenuLayout.h"
#include "Platform/TrayMenuModel.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <vector>

namespace {

using vitalis::LayoutTrayMenu;
using vitalis::MenuIcon;
using vitalis::TrayMenuRect;
using vitalis::TrayMenuSize;
using vitalis::TrayMenuEntry;
using vitalis::TrayMenuKey;
using vitalis::TrayMenuLayout;
using vitalis::TrayMenuModel;
using vitalis::TrayMenuOutcome;

// The three items of the menu in display order. The labels are ASCII; the real labels come from the string table.
std::vector<TrayMenuEntry> ThreeEntries()
{
    return {
        TrayMenuEntry{10, MenuIcon::Settings, L"Settings"},
        TrayMenuEntry{20, MenuIcon::About, L"About"},
        TrayMenuEntry{30, MenuIcon::Quit, L"Quit"},
    };
}

// Label widths in pixels: short labels, so the 220 DIP minimum width decides the size.
const std::vector<int> kShortLabels = {100, 100, 100};

TrayMenuLayout LayoutAt(unsigned dpi)
{
    return LayoutTrayMenu(ThreeEntries(), kShortLabels, dpi);
}

// -1 for no item, else the index.
long IndexOf(const std::optional<std::size_t>& index)
{
    return index ? static_cast<long>(*index) : -1L;
}

bool Inside(const TrayMenuRect& outer, const TrayMenuRect& inner)
{
    return inner.left >= outer.left && inner.top >= outer.top && inner.right <= outer.right && inner.bottom <= outer.bottom;
}

bool SameRect(const TrayMenuRect& a, const TrayMenuRect& b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

TrayMenuRect Card(const TrayMenuLayout& layout)
{
    return TrayMenuRect{0, 0, layout.width, layout.height};
}

bool SameColor(const vitalis::tokens::Rgba& a, const vitalis::tokens::Rgba& b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

// WCAG 2.x relative luminance of an sRGB color: 0 for black, 1 for white. The alpha channel is not used.
double RelativeLuminance(const vitalis::tokens::Rgba& color)
{
    const auto linear = [](std::uint8_t channel) {
        const double value = channel / 255.0;
        return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.r) + 0.7152 * linear(color.g) + 0.0722 * linear(color.b);
}

// WCAG 2.x contrast ratio of two opaque colors, from 1 (no contrast) to 21 (black on white).
double ContrastRatio(const vitalis::tokens::Rgba& a, const vitalis::tokens::Rgba& b)
{
    const double lighter = std::max(RelativeLuminance(a), RelativeLuminance(b));
    const double darker = std::min(RelativeLuminance(a), RelativeLuminance(b));
    return (lighter + 0.05) / (darker + 0.05);
}

}  // namespace

// The metrics are the values of telaviva-oled's TrayMenuWindow.xaml, in DIP (see Platform/TrayMenuLayout.h).
TEST(tray_menu_metrics_are_the_reference_values_in_dip)
{
    CHECK_EQ(vitalis::kTrayMenuItemHeightDip, 36);
    CHECK_EQ(vitalis::kTrayMenuMinWidthDip, 220);
    CHECK_EQ(vitalis::kTrayMenuPaddingDip, 4);
    CHECK_EQ(vitalis::kTrayMenuItemPaddingDip, 12);
    CHECK_EQ(vitalis::kTrayMenuIconSizeDip, 16);
    CHECK_EQ(vitalis::kTrayMenuIconGapDip, 12);
    CHECK_EQ(vitalis::kTrayMenuItemRadiusDip, 8);
    CHECK_EQ(vitalis::kTrayMenuTextSizeDip, 14);
    CHECK_EQ(vitalis::kTrayMenuMarginDip, 4);
    CHECK_EQ(vitalis::kTrayMenuFocusRingDip, 2);
}

// At 96 DPI the menu is 220 DIP wide (the minimum) and 4 + 36 * 3 + 4 DIP high.
TEST(tray_menu_size_at_96_dpi)
{
    const TrayMenuLayout layout = LayoutAt(96);
    CHECK_EQ(layout.width, 220);
    CHECK_EQ(layout.height, 116);
    CHECK_EQ(layout.fontPx, 14);
    CHECK_EQ(layout.iconPx, 16);
}

// At 120 DPI every DIP is 1.25 px: the padding 5 px, the rows 45 px, the minimum width 275 px.
TEST(tray_menu_size_at_120_dpi)
{
    const TrayMenuLayout layout = LayoutAt(120);
    CHECK_EQ(layout.width, 275);
    CHECK_EQ(layout.height, 145);
}

// At 144 DPI every DIP is 1.5 px: the padding 6 px, the rows 54 px, the minimum width 330 px.
TEST(tray_menu_size_at_144_dpi)
{
    const TrayMenuLayout layout = LayoutAt(144);
    CHECK_EQ(layout.width, 330);
    CHECK_EQ(layout.height, 174);
}

// At 192 DPI every DIP is 2 px: the padding 8 px, the rows 72 px, the minimum width 440 px.
TEST(tray_menu_size_at_192_dpi)
{
    const TrayMenuLayout layout = LayoutAt(192);
    CHECK_EQ(layout.width, 440);
    CHECK_EQ(layout.height, 232);
}

// A label wider than the minimum widens the menu: 4 + 12 + 16 + 12 + 300 + 12 + 4 = 360 DIP at 96 DPI.
TEST(tray_menu_width_grows_with_the_longest_label)
{
    const TrayMenuLayout layout = LayoutTrayMenu(ThreeEntries(), {100, 300, 100}, 96);
    CHECK_EQ(layout.width, 360);
}

// Text and glyphs are whole pixels at every DPI: 14 DIP is 17.5 px at 120 DPI and rounds half up to 18.
TEST(tray_menu_text_and_glyph_sizes_are_whole_pixels)
{
    CHECK_EQ(vitalis::TrayMenuTextPx(96), 14);
    CHECK_EQ(vitalis::TrayMenuTextPx(120), 18);
    CHECK_EQ(vitalis::TrayMenuTextPx(144), 21);
    CHECK_EQ(vitalis::TrayMenuTextPx(192), 28);
    CHECK_EQ(vitalis::TrayMenuIconPx(96), 16);
    CHECK_EQ(vitalis::TrayMenuIconPx(120), 20);
    CHECK_EQ(vitalis::TrayMenuIconPx(144), 24);
    CHECK_EQ(vitalis::TrayMenuIconPx(192), 32);
    CHECK_EQ(LayoutAt(120).fontPx, 18);
}

// Every row, icon and label lies inside the card, the rows stack without gaps, and the rows sit inside the padding.
TEST(tray_menu_rows_are_inside_the_card)
{
    const unsigned dpis[] = {96, 120, 144, 192};
    for (const unsigned dpi : dpis) {
        const TrayMenuLayout layout = LayoutAt(dpi);
        const int pad = vitalis::TrayMenuDipsToPixels(vitalis::kTrayMenuPaddingDip, dpi);
        CHECK_EQ(layout.items.size(), static_cast<std::size_t>(3));
        for (std::size_t i = 0; i < layout.items.size(); ++i) {
            const vitalis::TrayMenuItemLayout& item = layout.items[i];
            CHECK(Inside(Card(layout), item.row));
            CHECK_EQ(item.row.left, pad);
            CHECK_EQ(item.row.right, layout.width - pad);
            CHECK(Inside(item.row, item.icon));
            CHECK(Inside(item.row, item.label));
            if (i + 1 < layout.items.size()) {
                CHECK_EQ(item.row.bottom, layout.items[i + 1].row.top);
            }
        }
        CHECK_EQ(layout.items.front().row.top, pad);
        CHECK_EQ(layout.items.back().row.bottom, layout.height - pad);
    }
}

// The icon starts after the 12 DIP side padding, the label after the icon and the gap, and the icon is centered vertically.
TEST(tray_menu_icon_and_label_positions_follow_the_reference)
{
    const TrayMenuLayout layout = LayoutAt(96);
    const vitalis::TrayMenuItemLayout& item = layout.items.front();
    CHECK_EQ(item.icon.left, item.row.left + 12);
    CHECK_EQ(item.icon.right - item.icon.left, 16);
    CHECK_EQ(item.label.left, item.icon.right + 12);
    CHECK_EQ(item.label.right, item.row.right - 12);
    CHECK_EQ(item.icon.top - item.row.top, item.row.bottom - item.icon.bottom);
}

// Each item carries its label as the accessible name, and the glyph of its icon.
TEST(tray_menu_items_carry_name_and_glyph)
{
    const TrayMenuLayout layout = LayoutAt(96);
    CHECK(layout.items[0].name == L"Settings");
    CHECK(layout.items[1].name == L"About");
    CHECK(layout.items[2].name == L"Quit");
    CHECK_EQ(layout.items[0].command, static_cast<std::uint32_t>(10));
    CHECK_EQ(layout.items[0].glyph, 0xE713u);
    CHECK_EQ(layout.items[1].glyph, 0xE946u);
    CHECK_EQ(layout.items[2].glyph, 0xE711u);
}

// The hit test returns the row under the point, and nothing in the padding or outside the card.
TEST(tray_menu_hit_test_finds_the_row_under_the_point)
{
    const TrayMenuLayout layout = LayoutAt(96);
    CHECK_EQ(IndexOf(vitalis::TrayMenuHitTest(layout, 110, 22)), 0L);
    CHECK_EQ(IndexOf(vitalis::TrayMenuHitTest(layout, 110, 58)), 1L);
    CHECK_EQ(IndexOf(vitalis::TrayMenuHitTest(layout, 110, 94)), 2L);
    CHECK_EQ(IndexOf(vitalis::TrayMenuHitTest(layout, 2, 22)), -1L);     // left padding
    CHECK_EQ(IndexOf(vitalis::TrayMenuHitTest(layout, 110, 2)), -1L);    // top padding
    CHECK_EQ(IndexOf(vitalis::TrayMenuHitTest(layout, 110, 116)), -1L);  // below the card
    CHECK_EQ(IndexOf(vitalis::TrayMenuHitTest(layout, 220, 22)), -1L);   // right of the card
    CHECK_EQ(IndexOf(vitalis::TrayMenuHitTest(layout, -5, -5)), -1L);
}

// The hit test uses the rows of its own layout: at 144 DPI the first row ends at 60 px, so 59 is row 0 and 60 is row 1.
TEST(tray_menu_hit_test_uses_the_rows_of_its_dpi)
{
    const TrayMenuLayout layout = LayoutAt(144);
    CHECK_EQ(IndexOf(vitalis::TrayMenuHitTest(layout, 100, 59)), 0L);
    CHECK_EQ(IndexOf(vitalis::TrayMenuHitTest(layout, 100, 60)), 1L);
}

// Down moves through the items and wraps from the last to the first; Up wraps from the first to the last.
TEST(tray_menu_keys_move_with_wrap)
{
    TrayMenuModel model({10, 20, 30});
    CHECK_EQ(IndexOf(model.Focused()), -1L);
    CHECK(model.Key(TrayMenuKey::Down).kind == TrayMenuOutcome::Kind::Redraw);
    CHECK_EQ(IndexOf(model.Focused()), 0L);
    model.Key(TrayMenuKey::Down);
    CHECK_EQ(IndexOf(model.Focused()), 1L);
    model.Key(TrayMenuKey::Down);
    CHECK_EQ(IndexOf(model.Focused()), 2L);
    model.Key(TrayMenuKey::Down);
    CHECK_EQ(IndexOf(model.Focused()), 0L);
    model.Key(TrayMenuKey::Up);
    CHECK_EQ(IndexOf(model.Focused()), 2L);
    model.Key(TrayMenuKey::Up);
    CHECK_EQ(IndexOf(model.Focused()), 1L);
}

// The first Up of a menu with no focus goes to the last item, as the first Down goes to the first.
TEST(tray_menu_up_from_nothing_opens_at_the_last_item)
{
    TrayMenuModel model({10, 20, 30});
    model.Key(TrayMenuKey::Up);
    CHECK_EQ(IndexOf(model.Focused()), 2L);
}

// Home and End jump to the first and the last item.
TEST(tray_menu_home_and_end_jump_to_the_ends)
{
    TrayMenuModel model({10, 20, 30});
    model.Key(TrayMenuKey::End);
    CHECK_EQ(IndexOf(model.Focused()), 2L);
    model.Key(TrayMenuKey::Home);
    CHECK_EQ(IndexOf(model.Focused()), 0L);
}

// Enter and Space return the command id of the focused item; with no focus they return nothing.
TEST(tray_menu_enter_and_space_return_the_focused_command)
{
    TrayMenuModel model({10, 20, 30});
    CHECK(model.Key(TrayMenuKey::Enter).kind == TrayMenuOutcome::Kind::None);
    model.Key(TrayMenuKey::Down);
    model.Key(TrayMenuKey::Down);
    const TrayMenuOutcome enter = model.Key(TrayMenuKey::Enter);
    CHECK(enter.kind == TrayMenuOutcome::Kind::Command);
    CHECK_EQ(enter.command, static_cast<std::uint32_t>(20));
    const TrayMenuOutcome space = model.Key(TrayMenuKey::Space);
    CHECK(space.kind == TrayMenuOutcome::Kind::Command);
    CHECK_EQ(space.command, static_cast<std::uint32_t>(20));
}

// Escape closes the menu without a command, from any focus state.
TEST(tray_menu_escape_closes_without_a_command)
{
    TrayMenuModel model({10, 20, 30});
    CHECK(model.Key(TrayMenuKey::Escape).kind == TrayMenuOutcome::Kind::Close);
    model.Key(TrayMenuKey::Down);
    CHECK(model.Key(TrayMenuKey::Escape).kind == TrayMenuOutcome::Kind::Close);
}

// The pointer sets the focus. A Down after a hover continues from the hovered item.
TEST(tray_menu_hover_then_down_continues_from_the_hovered_item)
{
    TrayMenuModel model({10, 20, 30});
    model.PointerMove(std::optional<std::size_t>(1));
    CHECK_EQ(IndexOf(model.Focused()), 1L);
    model.Key(TrayMenuKey::Down);
    CHECK_EQ(IndexOf(model.Focused()), 2L);
}

// A pointer that leaves every item clears the hover, so the focus is gone and the next Down starts at the first item.
TEST(tray_menu_leaving_the_pointer_clears_the_hover)
{
    TrayMenuModel model({10, 20, 30});
    model.PointerMove(std::optional<std::size_t>(1));
    const TrayMenuOutcome left = model.PointerMove(std::nullopt);
    CHECK(left.kind == TrayMenuOutcome::Kind::Redraw);
    CHECK_EQ(IndexOf(model.Focused()), -1L);
    model.Key(TrayMenuKey::Down);
    CHECK_EQ(IndexOf(model.Focused()), 0L);
}

// Keyboard focus is not taken away by the pointer leaving the items.
TEST(tray_menu_keyboard_focus_survives_the_pointer_leaving)
{
    TrayMenuModel model({10, 20, 30});
    model.Key(TrayMenuKey::Down);
    model.PointerMove(std::nullopt);
    CHECK_EQ(IndexOf(model.Focused()), 0L);
    CHECK(model.FocusFromKeyboard());
}

// The focus ring is drawn only for keyboard focus: a hovered item shows the pill, a keyboard item also the ring.
TEST(tray_menu_focus_ring_only_for_keyboard_focus)
{
    TrayMenuModel model({10, 20, 30});
    model.PointerMove(std::optional<std::size_t>(0));
    CHECK(!model.FocusFromKeyboard());
    model.Key(TrayMenuKey::Down);
    CHECK(model.FocusFromKeyboard());
}

// A click on an item is its command; a click on nothing is not.
TEST(tray_menu_click_returns_the_item_command)
{
    TrayMenuModel model({10, 20, 30});
    const TrayMenuOutcome click = model.Click(std::optional<std::size_t>(1));
    CHECK(click.kind == TrayMenuOutcome::Kind::Command);
    CHECK_EQ(click.command, static_cast<std::uint32_t>(20));
    CHECK(model.Click(std::nullopt).kind == TrayMenuOutcome::Kind::None);
}

// The UI Automation focus of an item is keyboard focus: the ring is shown.
TEST(tray_menu_focus_from_automation_is_keyboard_focus)
{
    TrayMenuModel model({10, 20, 30});
    model.Focus(2);
    CHECK_EQ(IndexOf(model.Focused()), 2L);
    CHECK(model.FocusFromKeyboard());
}

// A menu under the bottom taskbar: the right edge is the anchor, the bottom edge is 4 DIP above the work area.
TEST(tray_menu_placement_above_bottom_taskbar)
{
    const TrayMenuLayout layout = LayoutAt(96);
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect work{0, 0, 1920, 1040};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(TrayMenuSize{layout.width, layout.height}, 1900, 1060, monitor, work, 96);
    CHECK(SameRect(placed, TrayMenuRect{1680, 920, 1900, 1036}));
}

// The bottom edge keeps 4 DIP at 144 DPI, which is 6 px, and the size is the one of that DPI.
TEST(tray_menu_placement_scales_with_dpi)
{
    const TrayMenuLayout layout = LayoutAt(144);
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect work{0, 0, 1920, 1040};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(TrayMenuSize{layout.width, layout.height}, 1900, 1060, monitor, work, 144);
    CHECK(SameRect(placed, TrayMenuRect{1570, 860, 1900, 1034}));
}

// A menu whose anchor is near the left edge is clamped inside the work area.
TEST(tray_menu_placement_clamps_to_the_work_area)
{
    const TrayMenuLayout layout = LayoutAt(96);
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect work{0, 0, 1920, 1040};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(TrayMenuSize{layout.width, layout.height}, 100, 1060, monitor, work, 96);
    CHECK_EQ(placed.left, 0);
    CHECK_EQ(placed.right, 220);
    CHECK_EQ(placed.bottom, 1036);
}

// A top taskbar opens the menu below the icon, 4 DIP under the work area's top edge.
TEST(tray_menu_placement_below_top_taskbar)
{
    const TrayMenuLayout layout = LayoutAt(96);
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect work{0, 40, 1920, 1080};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(TrayMenuSize{layout.width, layout.height}, 1900, 10, monitor, work, 96);
    CHECK(SameRect(placed, TrayMenuRect{1680, 44, 1900, 160}));
}

// A left taskbar opens the menu beside the icon, 4 DIP right of the work area, with its bottom at the anchor.
TEST(tray_menu_placement_beside_left_taskbar)
{
    const TrayMenuLayout layout = LayoutAt(96);
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect work{60, 0, 1920, 1080};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(TrayMenuSize{layout.width, layout.height}, 10, 1000, monitor, work, 96);
    CHECK(SameRect(placed, TrayMenuRect{64, 884, 284, 1000}));
}

// A right taskbar opens the menu beside the icon: its right edge is 4 DIP left of the work area and its bottom is the anchor.
TEST(tray_menu_placement_beside_right_taskbar)
{
    const TrayMenuLayout layout = LayoutAt(96);
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect work{0, 0, 1860, 1080};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(TrayMenuSize{layout.width, layout.height}, 1900, 500, monitor, work, 96);
    CHECK(SameRect(placed, TrayMenuRect{1636, 384, 1856, 500}));
}

// With no taskbar (the work area is the whole monitor) the menu opens above the anchor, as on a bottom taskbar.
TEST(tray_menu_placement_without_a_taskbar_opens_above_the_anchor)
{
    const TrayMenuLayout layout = LayoutAt(96);
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(TrayMenuSize{layout.width, layout.height}, 1900, 1060, monitor, monitor, 96);
    CHECK(SameRect(placed, TrayMenuRect{1680, 940, 1900, 1056}));
}

// A menu with no entries is the padding only: 220 DIP wide at 96 DPI and 2 x 4 DIP high, with no items to hit.
TEST(tray_menu_empty_list_is_the_padding_only)
{
    const std::vector<TrayMenuEntry> none;
    const std::vector<int> noWidths;
    const TrayMenuLayout layout = vitalis::LayoutTrayMenu(none, noWidths, 96);
    CHECK(layout.items.empty());
    CHECK_EQ(layout.width, 220);
    CHECK_EQ(layout.height, 8);
    CHECK(!vitalis::TrayMenuHitTest(layout, 110, 4).has_value());
}

// A focus index past the last item, and every key of a menu with no items, change nothing.
TEST(tray_menu_out_of_range_focus_and_empty_model_change_nothing)
{
    TrayMenuModel model({10, 20, 30});
    CHECK(model.Focus(3).kind == TrayMenuOutcome::Kind::None);
    CHECK_EQ(IndexOf(model.Focused()), -1L);
    CHECK(model.PointerMove(std::optional<std::size_t>(7)).kind == TrayMenuOutcome::Kind::None);
    CHECK_EQ(IndexOf(model.Focused()), -1L);

    const std::vector<std::uint32_t> none;
    TrayMenuModel empty(none);
    CHECK(empty.Key(TrayMenuKey::Down).kind == TrayMenuOutcome::Kind::None);
    CHECK(empty.Key(TrayMenuKey::Up).kind == TrayMenuOutcome::Kind::None);
    CHECK(empty.Key(TrayMenuKey::Home).kind == TrayMenuOutcome::Kind::None);
    CHECK(empty.Key(TrayMenuKey::End).kind == TrayMenuOutcome::Kind::None);
    CHECK(empty.Key(TrayMenuKey::Enter).kind == TrayMenuOutcome::Kind::None);
    CHECK_EQ(IndexOf(empty.Focused()), -1L);
}

// The palette is the design tokens of the apps theme. Light: surface-raised card, surface-sunken pill. Dark: surface card,
// surface-raised pill, so the hovered pill is lighter than the card. Frame is border and text is ink in both themes.
TEST(tray_menu_palette_uses_the_design_tokens)
{
    const vitalis::TrayMenuPalette light = vitalis::TrayMenuPaletteFor(true);
    CHECK(SameColor(light.card, vitalis::tokens::kLight.kSurfaceRaised));
    CHECK(SameColor(light.border, vitalis::tokens::kLight.kBorder));
    CHECK(SameColor(light.pill, vitalis::tokens::kLight.kSurfaceSunken));
    CHECK(SameColor(light.text, vitalis::tokens::kLight.kInk));
    CHECK(SameColor(light.pillText, vitalis::tokens::kLight.kInk));
    CHECK(SameColor(light.focus, vitalis::tokens::kLight.kFocus));

    const vitalis::TrayMenuPalette dark = vitalis::TrayMenuPaletteFor(false);
    CHECK(SameColor(dark.card, vitalis::tokens::kDark.kSurface));
    CHECK(SameColor(dark.border, vitalis::tokens::kDark.kBorder));
    CHECK(SameColor(dark.pill, vitalis::tokens::kDark.kSurfaceRaised));
    CHECK(SameColor(dark.text, vitalis::tokens::kDark.kInk));
    CHECK(SameColor(dark.pillText, vitalis::tokens::kDark.kInk));
    CHECK(SameColor(dark.focus, vitalis::tokens::kDark.kFocus));
}

// The hovered pill differs from the card in the direction of the tokens: darker in the light theme (raised card, sunken pill),
// lighter in the dark theme (surface card, raised pill).
TEST(tray_menu_pill_direction_against_the_card_per_theme)
{
    const vitalis::TrayMenuPalette light = vitalis::TrayMenuPaletteFor(true);
    CHECK(RelativeLuminance(light.pill) < RelativeLuminance(light.card));

    const vitalis::TrayMenuPalette dark = vitalis::TrayMenuPaletteFor(false);
    CHECK(RelativeLuminance(dark.pill) > RelativeLuminance(dark.card));
}

// The text and the focus ring on the pill meet WCAG contrast: ink on the pill at least 4.5:1 (label text), the 2 DIP focus
// ring on the pill at least 3:1 (non-text). The ratios are printed so the run shows the numbers.
TEST(tray_menu_pill_text_and_focus_contrast)
{
    const vitalis::TrayMenuPalette light = vitalis::TrayMenuPaletteFor(true);
    const double lightText = ContrastRatio(light.pillText, light.pill);
    const double lightFocus = ContrastRatio(light.focus, light.pill);
    const vitalis::TrayMenuPalette dark = vitalis::TrayMenuPaletteFor(false);
    const double darkText = ContrastRatio(dark.pillText, dark.pill);
    const double darkFocus = ContrastRatio(dark.focus, dark.pill);
    std::printf("tray menu pill contrast: light ink %.2f:1, light focus %.2f:1, dark ink %.2f:1, dark focus %.2f:1\n",
                lightText, lightFocus, darkText, darkFocus);
    CHECK(lightText >= 4.5);
    CHECK(lightFocus >= 3.0);
    CHECK(darkText >= 4.5);
    CHECK(darkFocus >= 3.0);
}
