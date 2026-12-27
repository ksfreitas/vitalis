#pragma once
#include "pch.h"

#include <winrt/Microsoft.UI.Xaml.h>

#include <string_view>

namespace vitalis::host {

// Line icon of a tray menu row: a 24 x 24 grid drawn with round-capped strokes in the primary text color (follows light,
// dark and high contrast). name is "gear", "info" or "power"; an unknown name or an empty one gives an empty element of the
// same size, so a row keeps its icon column. size is in DIP. The element is not in the accessibility tree (Raw view).
winrt::Microsoft::UI::Xaml::FrameworkElement MakeLineIcon(std::wstring_view name, double size, double strokeWidth = 1.5);

}  // namespace vitalis::host
