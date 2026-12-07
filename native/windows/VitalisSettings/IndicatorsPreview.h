#pragma once
// Live preview of the Indicators page (FR-013, FR-028, US-005). The visible indicators are drawn by vitalis::TrayRenderer
// (Platform/TrayRenderer.h) on a light and on a dark taskbar, at 24 px: the preview bars of the page. The icon of one row
// (its chip) is drawn at 32 px on the taskbar theme of the system. Each icon is an Image whose source is a
// SoftwareBitmapSource of the rendered pixels, shown at its pixel size without stretching.
//
// The class owns the renderer for the life of the page. The two icon rows of the bars belong to the page.

#include "Platform/TrayRenderer.h"

#include <winrt/Microsoft.UI.Xaml.Controls.h>

#include <cstdint>
#include <vector>

namespace vitalis::settings {

class IndicatorsPreview {
public:
    IndicatorsPreview(winrt::Microsoft::UI::Xaml::Controls::StackPanel light, winrt::Microsoft::UI::Xaml::Controls::StackPanel dark);

    // Replaces the icons of both bars with specs, in display order. Each spec gets the taskbar theme and the size of its bar.
    void Show(const std::vector<TrayIconSpec>& specs);

    // One icon of sizePx on a light or a dark taskbar. A null Image when rendering fails.
    winrt::Microsoft::UI::Xaml::Controls::Image Icon(const TrayIconSpec& spec, bool lightTaskbar, std::uint32_t sizePx);

    // True when the system taskbar uses the light theme (SystemUsesLightTheme, HKCU). Dark when the value is missing.
    static bool SystemUsesLightTaskbar();

private:
    void Fill(const winrt::Microsoft::UI::Xaml::Controls::StackPanel& row, const std::vector<TrayIconSpec>& specs,
              bool lightTaskbar);

    TrayRenderer renderer_;
    winrt::Microsoft::UI::Xaml::Controls::StackPanel light_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel dark_{ nullptr };
};

}  // namespace vitalis::settings
