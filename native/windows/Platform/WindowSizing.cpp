#include "WindowSizing.h"

#include <algorithm>

namespace vitalis {

namespace {

// The DPI of a DIP: 96 units per inch.
constexpr unsigned kBaseDpi = 96;

// Scales a size in DIP to dpi, each side on its own.
PixelSize ScaleSize(PixelSize dip, unsigned dpi)
{
    return PixelSize{ ScaleDip(dip.width, dpi), ScaleDip(dip.height, dpi) };
}

// The size, reduced on each side to the work area. The window never becomes larger than its monitor.
PixelSize FitToWorkArea(PixelSize size, PixelSize workArea)
{
    return PixelSize{ std::max(0, std::min(size.width, workArea.width)),
                      std::max(0, std::min(size.height, workArea.height)) };
}

}  // namespace

int ScaleDip(int dip, unsigned dpi)
{
    if (dpi == 0) {
        dpi = kBaseDpi;
    }
    // Rounds half up, as MulDiv does for positive values, so 110 DPI gives 1008 for 880 DIP.
    const long long scaled = static_cast<long long>(dip) * dpi;
    return static_cast<int>((scaled + kBaseDpi / 2) / kBaseDpi);
}

PixelSize SettingsDefaultSize(unsigned dpi, PixelSize workArea)
{
    return FitToWorkArea(ScaleSize(kSettingsDefaultDip, dpi), workArea);
}

PixelSize SettingsMinimumSize(unsigned dpi, PixelSize workArea)
{
    return FitToWorkArea(ScaleSize(kSettingsMinimumDip, dpi), workArea);
}

}  // namespace vitalis
