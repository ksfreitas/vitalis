// Pure layout and model of the tray context menu. Declarations and the metrics are in TrayMenuLayout.h.
#include "TrayMenuLayout.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace vitalis {
namespace {

// DIPs are 1/96 inch.
constexpr unsigned kBaseDpi = 96;

unsigned EffectiveDpi(unsigned dpi)
{
    return dpi == 0 ? kBaseDpi : dpi;
}

// The value kept inside [low, high]. A range that is empty keeps the low end.
int ClampTo(int value, int low, int high)
{
    if (high < low) {
        return low;
    }
    return std::clamp(value, low, high);
}

// The side of the monitor that the taskbar sits on: the side where the work area is shorter than the monitor.
enum class Edge : std::uint8_t { Bottom, Top, Left, Right };

Edge TaskbarEdge(const TrayMenuRect& monitor, const TrayMenuRect& work)
{
    if (work.bottom < monitor.bottom) {
        return Edge::Bottom;
    }
    if (work.top > monitor.top) {
        return Edge::Top;
    }
    if (work.right < monitor.right) {
        return Edge::Right;
    }
    if (work.left > monitor.left) {
        return Edge::Left;
    }
    // No taskbar (hidden or auto-hide): the menu opens above the icon, as on the usual bottom taskbar.
    return Edge::Bottom;
}

TrayMenuRect RowOf(int left, int top, int right, int bottom)
{
    return TrayMenuRect{left, top, right, bottom};
}

}  // namespace

int TrayMenuDipsToPixels(int dips, unsigned dpi)
{
    // The 64-bit product keeps a large DPI from wrapping; the rounding is half up for positive values, as MulDiv does.
    const long long scaled = static_cast<long long>(dips) * EffectiveDpi(dpi);
    return static_cast<int>((scaled + kBaseDpi / 2) / kBaseDpi);
}

int TrayMenuTextPx(unsigned dpi)
{
    return TrayMenuDipsToPixels(kTrayMenuTextSizeDip, dpi);
}

int TrayMenuIconPx(unsigned dpi)
{
    return TrayMenuDipsToPixels(kTrayMenuIconSizeDip, dpi);
}

TrayMenuPalette TrayMenuPaletteFor(bool lightAppTheme)
{
    const tokens::ThemeColors& theme = lightAppTheme ? tokens::kLight : tokens::kDark;
    TrayMenuPalette palette;
    // Light: the raised card is the lightest surface, so the sunken pill is darker. Dark: the card is surface and the pill is
    // surface-raised, so the pill is lighter than the card in the dark theme.
    palette.card = lightAppTheme ? theme.kSurfaceRaised : theme.kSurface;
    palette.border = theme.kBorder;
    palette.pill = lightAppTheme ? theme.kSurfaceSunken : theme.kSurfaceRaised;
    palette.text = theme.kInk;
    palette.pillText = theme.kInk;
    palette.focus = theme.kFocus;
    return palette;
}

TrayMenuLayout LayoutTrayMenu(const std::vector<TrayMenuEntry>& entries, const std::vector<int>& labelWidthsPx, unsigned dpi)
{
    TrayMenuLayout layout;
    layout.fontPx = TrayMenuTextPx(dpi);
    layout.iconPx = TrayMenuIconPx(dpi);
    layout.radiusPx = TrayMenuDipsToPixels(kTrayMenuItemRadiusDip, dpi);
    layout.ringPx = TrayMenuDipsToPixels(kTrayMenuFocusRingDip, dpi);

    const int pad = TrayMenuDipsToPixels(kTrayMenuPaddingDip, dpi);
    const int itemPad = TrayMenuDipsToPixels(kTrayMenuItemPaddingDip, dpi);
    const int gap = TrayMenuDipsToPixels(kTrayMenuIconGapDip, dpi);
    const int rowHeight = TrayMenuDipsToPixels(kTrayMenuItemHeightDip, dpi);
    const int minWidth = TrayMenuDipsToPixels(kTrayMenuMinWidthDip, dpi);

    // The widest label decides the width above the minimum: padding, row padding, icon, gap, label, row padding, padding.
    int widestLabel = 0;
    for (std::size_t i = 0; i < entries.size() && i < labelWidthsPx.size(); ++i) {
        widestLabel = std::max(widestLabel, labelWidthsPx[i]);
    }
    const int content = 2 * pad + 2 * itemPad + layout.iconPx + gap + widestLabel;
    layout.width = std::max(minWidth, content);
    layout.height = 2 * pad + static_cast<int>(entries.size()) * rowHeight;

    layout.items.reserve(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const TrayMenuEntry& entry = entries[i];
        TrayMenuItemLayout item;
        item.command = entry.command;
        item.name = entry.label;
        item.glyph = MenuIconCodePoint(entry.icon);

        const int top = pad + static_cast<int>(i) * rowHeight;
        item.row = RowOf(pad, top, layout.width - pad, top + rowHeight);

        // The glyph starts after the row padding and is centered vertically; the label follows it.
        const int iconTop = item.row.top + (rowHeight - layout.iconPx) / 2;
        item.icon = RowOf(item.row.left + itemPad, iconTop, item.row.left + itemPad + layout.iconPx, iconTop + layout.iconPx);
        item.label = RowOf(item.icon.right + gap, item.row.top, item.row.right - itemPad, item.row.bottom);
        layout.items.push_back(std::move(item));
    }
    return layout;
}

std::optional<std::size_t> TrayMenuHitTest(const TrayMenuLayout& layout, int x, int y)
{
    for (std::size_t i = 0; i < layout.items.size(); ++i) {
        const TrayMenuRect& row = layout.items[i].row;
        if (x >= row.left && x < row.right && y >= row.top && y < row.bottom) {
            return i;
        }
    }
    return std::nullopt;
}

TrayMenuRect PlaceTrayMenu(TrayMenuSize size, int anchorX, int anchorY, const TrayMenuRect& monitor, const TrayMenuRect& work,
                           unsigned dpi)
{
    const int gap = TrayMenuDipsToPixels(kTrayMenuMarginDip, dpi);
    // A cursor on the taskbar is moved to the work area's edge, so the menu sits the gap above the taskbar.
    const int x = ClampTo(anchorX, work.left, work.right);
    const int y = ClampTo(anchorY, work.top, work.bottom);

    int left = 0;
    int top = 0;
    switch (TaskbarEdge(monitor, work)) {
    case Edge::Bottom:
        left = x - size.width;
        top = y - gap - size.height;
        break;
    case Edge::Top:
        left = x - size.width;
        top = y + gap;
        break;
    case Edge::Left:
        left = x + gap;
        top = y - size.height;
        break;
    case Edge::Right:
        left = x - gap - size.width;
        top = y - size.height;
        break;
    }
    left = ClampTo(left, work.left, work.right - size.width);
    top = ClampTo(top, work.top, work.bottom - size.height);
    return TrayMenuRect{left, top, left + size.width, top + size.height};
}

TrayMenuModel::TrayMenuModel(std::vector<std::uint32_t> commands)
    : commands_(std::move(commands))
{
}

TrayMenuOutcome TrayMenuModel::Key(TrayMenuKey key)
{
    const std::size_t count = commands_.size();
    switch (key) {
    case TrayMenuKey::Down:
        if (count == 0) {
            return {};
        }
        return SetFocus(focus_ ? std::optional<std::size_t>((*focus_ + 1) % count) : std::optional<std::size_t>(0), Source::Keyboard);
    case TrayMenuKey::Up:
        if (count == 0) {
            return {};
        }
        return SetFocus(focus_ ? std::optional<std::size_t>((*focus_ + count - 1) % count)
                               : std::optional<std::size_t>(count - 1),
                        Source::Keyboard);
    case TrayMenuKey::Home:
        if (count == 0) {
            return {};
        }
        return SetFocus(std::optional<std::size_t>(0), Source::Keyboard);
    case TrayMenuKey::End:
        if (count == 0) {
            return {};
        }
        return SetFocus(std::optional<std::size_t>(count - 1), Source::Keyboard);
    case TrayMenuKey::Enter:
    case TrayMenuKey::Space:
        if (!focus_) {
            return {};
        }
        return TrayMenuOutcome{TrayMenuOutcome::Kind::Command, commands_[*focus_]};
    case TrayMenuKey::Escape:
        return TrayMenuOutcome{TrayMenuOutcome::Kind::Close, 0};
    case TrayMenuKey::Other:
        break;
    }
    return {};
}

TrayMenuOutcome TrayMenuModel::PointerMove(std::optional<std::size_t> item)
{
    if (item && *item < commands_.size()) {
        return SetFocus(item, Source::Pointer);
    }
    // The pointer left every item: only a focus the pointer took is cleared.
    if (source_ == Source::Pointer) {
        return SetFocus(std::nullopt, Source::None);
    }
    return {};
}

TrayMenuOutcome TrayMenuModel::Click(std::optional<std::size_t> item) const
{
    if (item && *item < commands_.size()) {
        return TrayMenuOutcome{TrayMenuOutcome::Kind::Command, commands_[*item]};
    }
    return {};
}

TrayMenuOutcome TrayMenuModel::Focus(std::size_t item)
{
    if (item >= commands_.size()) {
        return {};
    }
    return SetFocus(item, Source::Keyboard);
}

TrayMenuOutcome TrayMenuModel::SetFocus(std::optional<std::size_t> item, Source source)
{
    const Source next = item ? source : Source::None;
    if (item == focus_ && next == source_) {
        return {};
    }
    focus_ = item;
    source_ = next;
    return TrayMenuOutcome{TrayMenuOutcome::Kind::Redraw, 0};
}

}  // namespace vitalis
