#pragma once
// Placement rules of the tray context menu (FR-025, ADR 0008). The menu is the WinUI 3 window of Vitalis.exe
// (Vitalis/TrayMenuWindow.xaml): it takes its size from its content and places itself with these rules. No Win32 or
// XAML calls here, so tests.exe checks the rules without a display.

#include <cstdint>

namespace vitalis {

// The gap between the menu and the taskbar, in DIP (telaviva-oled's TrayMenuWindow.xaml.cpp kMenuMarginDip).
inline constexpr int kTrayMenuMarginDip = 4;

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

// A DIP length in pixels at dpi, rounded half up as MulDiv does. A dpi of 0 counts as 96.
int TrayMenuDipsToPixels(int dips, unsigned dpi);

// The rectangle of a menu of size next to the tray icon at the anchor point (screen pixels). The side of the monitor that
// the taskbar sits on decides the side: above a bottom taskbar (the bottom edge gap above the work area), below a top one,
// beside a left or right one. The anchor is first moved into the work area, so a cursor on the taskbar counts as the
// taskbar's edge. The menu's right edge is the anchor on a bottom taskbar, and the result is clamped to the work area.
TrayMenuRect PlaceTrayMenu(TrayMenuSize size, int anchorX, int anchorY, const TrayMenuRect& monitor, const TrayMenuRect& work,
                           unsigned dpi);

// True when the menu was asked from the keyboard (Shift+F10, the menu key, or Enter and Space on the icon): the cursor is
// not inside the icon the shell named. A right click on the icon has the cursor inside it. The rectangle follows the
// PtInRect rules: left and top are inside, right and bottom are outside, and an empty rectangle holds no point.
bool TrayMenuFromKeyboard(int cursorX, int cursorY, const TrayMenuRect& icon);

}  // namespace vitalis
