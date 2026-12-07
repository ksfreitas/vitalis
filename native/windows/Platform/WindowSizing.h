#pragma once
// Sizes of the settings window (VitalisSettings.exe) as pure functions, with no window or monitor access, so the tests
// run without a display. Sizes in DIP are 96 per inch; sizes in pixels are the physical pixels of the window.

namespace vitalis {

struct PixelSize {
    int width = 0;
    int height = 0;
};

// Default size of the settings window in DIP. It is used when the window opens, clamped to the work area.
inline constexpr PixelSize kSettingsDefaultDip{1040, 760};

// Smallest size the user can resize the settings window to, in DIP. Below the width of kNavCompactBelowDip (780) the
// navigation shows only its icons, and the cards wrap their controls (SettingsLayout.h), so the layout holds here.
inline constexpr PixelSize kSettingsMinimumDip{640, 560};

// A length in DIP scaled to dpi and rounded to the nearest pixel, as MulDiv does. A dpi of 0 counts as 96.
int ScaleDip(int dip, unsigned dpi);

// Default size of the settings window at dpi, no larger than workArea (the work area of its monitor, in pixels).
PixelSize SettingsDefaultSize(unsigned dpi, PixelSize workArea);

// Minimum size of the settings window at dpi, no larger than workArea. A small work area lowers it, so the window
// always fits on its monitor.
PixelSize SettingsMinimumSize(unsigned dpi, PixelSize workArea);

}  // namespace vitalis
