#pragma once
// Pure layout and behavior of the tray context menu (FR-025, adr/0008 amendment of 2026-12-06). The menu is a
// Direct2D popup window that copies the look of telaviva-oled's TrayMenuWindow (a WinUI flyout). Every size here is
// a DIP value taken from that file, converted to pixels at the DPI of the monitor. No Win32 or Direct2D calls here,
// so tests.exe checks the rules without a display: the metrics, the size and the item rectangles, the hit test, the
// keyboard and pointer model, the placement next to the taskbar and the palette.
//
// The metrics and where they come from (telaviva-oled/native/windows/TelaViva):
//   kTrayMenuPaddingDip      4   TrayMenuWindow.xaml:12  MenuPanel Padding="4"
//   kTrayMenuMinWidthDip   220   TrayMenuWindow.xaml:12  MenuPanel MinWidth="220"
//   kTrayMenuItemHeightDip  36   TrayMenuWindow.xaml:23  item Button MinHeight="36" (the owner's brief said about 40; the code says 36)
//   kTrayMenuItemPaddingDip 12   TrayMenuWindow.xaml:22  item Button Padding="12,0"
//   kTrayMenuIconSizeDip    16   TrayMenuWindow.xaml:70  FontIcon FontSize="16"
//   kTrayMenuIconGapDip     12   TrayMenuWindow.xaml:69  StackPanel Spacing="12" between icon and label
//   kTrayMenuItemRadiusDip   8   TrayMenuWindow.xaml:31  item Border CornerRadius="8" (the hover and focus pill)
//   kTrayMenuTextSizeDip    14   not set in the XAML: the WinUI body size, the owner's brief says 14 px
//   kTrayMenuMarginDip       4   TrayMenuWindow.xaml.cpp:45  kMenuMarginDip, the gap between the menu and the taskbar
// The card corners are the DWM round corners of the window (TrayMenuWindow.xaml.cpp:146 and :233), not a radius in code.
// The focus ring is 2 DIP, the app-drawn focus rule of design/vitalis-design-system/tokens.json (focus).

#include "Tokens.h"
#include "TrayMenuModel.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace vitalis {

inline constexpr int kTrayMenuPaddingDip = 4;
inline constexpr int kTrayMenuMinWidthDip = 220;
inline constexpr int kTrayMenuItemHeightDip = 36;
inline constexpr int kTrayMenuItemPaddingDip = 12;
inline constexpr int kTrayMenuIconSizeDip = 16;
inline constexpr int kTrayMenuIconGapDip = 12;
inline constexpr int kTrayMenuItemRadiusDip = 8;
inline constexpr int kTrayMenuTextSizeDip = 14;
inline constexpr int kTrayMenuMarginDip = 4;
inline constexpr int kTrayMenuFocusRingDip = 2;

// A rectangle in pixels, right and bottom exclusive, as RECT is.
struct TrayMenuRect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

struct TrayMenuSize {
    int width = 0;
    int height = 0;
};

// One item of the menu: its command id, its label and its icon, in display order.
struct TrayMenuEntry {
    std::uint32_t command = 0;
    MenuIcon icon = MenuIcon::Settings;
    std::wstring label;
};

// The colors of one menu, from the design tokens of the apps theme (or from the system colors in high contrast,
// which the window substitutes). card: the card fill; border: the 1 px frame; pill: the hovered or focused row;
// text: the label and the glyph; pillText: the label and the glyph on the pill; focus: the 2 px ring.
struct TrayMenuPalette {
    tokens::Rgba card{};
    tokens::Rgba border{};
    tokens::Rgba pill{};
    tokens::Rgba text{};
    tokens::Rgba pillText{};
    tokens::Rgba focus{};
};

// The palette of the apps theme (AppsUseLightTheme), from the tokens. Light: surface-raised card, surface-sunken pill. Dark:
// surface card, surface-raised pill, so the hovered pill is lighter than the card. Border for the frame, ink for the text
// and the pill text, focus for the ring, in both themes.
TrayMenuPalette TrayMenuPaletteFor(bool lightAppTheme);

// A DIP length in pixels at dpi, rounded half up as MulDiv does. A dpi of 0 counts as 96.
int TrayMenuDipsToPixels(int dips, unsigned dpi);

// The text and glyph sizes in whole pixels at dpi (14 DIP and 16 DIP). The text is 18 px at 120 DPI, not 17.5.
int TrayMenuTextPx(unsigned dpi);
int TrayMenuIconPx(unsigned dpi);

// One item of the laid-out menu, in card pixels (the card's top-left corner is 0,0).
struct TrayMenuItemLayout {
    std::uint32_t command = 0;
    std::wstring name;     // the label: the accessible name of the item
    std::uint32_t glyph = 0;
    TrayMenuRect row;      // the row: the hover and focus pill and the hit area
    TrayMenuRect icon;     // the glyph box
    TrayMenuRect label;    // the text box, vertically centered in the row
};

struct TrayMenuLayout {
    int width = 0;
    int height = 0;
    int fontPx = 0;
    int iconPx = 0;
    int radiusPx = 0;   // corner radius of the pill
    int ringPx = 0;     // width of the focus ring
    std::vector<TrayMenuItemLayout> items;
};

// The menu of the entries at dpi. labelWidthsPx holds the width of each label in pixels at TrayMenuTextPx(dpi), measured by
// the drawing code (a missing width counts as 0). The width is the largest of the minimum and the content, and the rows
// stack below the top padding with no gap. A menu with no entries has the padding only.
TrayMenuLayout LayoutTrayMenu(const std::vector<TrayMenuEntry>& entries, const std::vector<int>& labelWidthsPx, unsigned dpi);

// The index of the row under the point (card pixels), or nothing in the padding and outside the card.
std::optional<std::size_t> TrayMenuHitTest(const TrayMenuLayout& layout, int x, int y);

// The rectangle of a menu of size next to the tray icon at the anchor point (screen pixels). The side of the monitor that
// the taskbar sits on decides the side: above a bottom taskbar (the bottom edge gap above the work area), below a top one,
// beside a left or right one. The anchor is first moved into the work area, so a cursor on the taskbar counts as the
// taskbar's edge. The menu's right edge is the anchor on a bottom taskbar, and the result is clamped to the work area.
TrayMenuRect PlaceTrayMenu(TrayMenuSize size, int anchorX, int anchorY, const TrayMenuRect& monitor, const TrayMenuRect& work,
                           unsigned dpi);

// The keys the menu handles.
enum class TrayMenuKey : std::uint8_t { Up, Down, Home, End, Enter, Space, Escape, Other };

// What the window does after an input. None: nothing changed. Redraw: the focus changed. Close: the menu closes with
// no command. Command: the menu closes and the command runs.
struct TrayMenuOutcome {
    enum class Kind : std::uint8_t { None, Redraw, Close, Command };
    Kind kind = Kind::None;
    std::uint32_t command = 0;
};

// The focus and the keyboard model of the menu. The focused item is the last one the keyboard or the pointer chose.
// Down moves to the next item and wraps; with no focus Down takes the first item and Up the last. Home and End jump
// to the ends. Enter and Space return the command of the focused item. Escape closes. A pointer over an item takes the
// focus; a pointer that leaves the items clears a focus that the pointer took, but not one from the keyboard.
class TrayMenuModel {
public:
    // commands: the command id of each item, in display order.
    explicit TrayMenuModel(std::vector<std::uint32_t> commands);

    std::size_t ItemCount() const { return commands_.size(); }

    // A key press.
    TrayMenuOutcome Key(TrayMenuKey key);
    // The pointer is over item (or over nothing, when item is empty): the focus follows the pointer.
    TrayMenuOutcome PointerMove(std::optional<std::size_t> item);
    // A click (the left button is released) on item, or on nothing: an item returns its command.
    TrayMenuOutcome Click(std::optional<std::size_t> item) const;
    // The focus set by UI Automation (SetFocus on an item): it counts as keyboard focus, so the ring is shown.
    TrayMenuOutcome Focus(std::size_t item);

    // The focused item, or nothing.
    std::optional<std::size_t> Focused() const { return focus_; }
    // True when the focus came from the keyboard: the focus ring is drawn only then.
    bool FocusFromKeyboard() const { return focus_.has_value() && source_ == Source::Keyboard; }

private:
    enum class Source : std::uint8_t { None, Keyboard, Pointer };
    TrayMenuOutcome SetFocus(std::optional<std::size_t> item, Source source);

    std::vector<std::uint32_t> commands_;
    std::optional<std::size_t> focus_;
    Source source_ = Source::None;
};

}  // namespace vitalis
