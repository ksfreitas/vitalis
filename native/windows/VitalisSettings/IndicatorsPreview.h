#pragma once
// Live preview of the Indicators page (FR-013, FR-028, US-005). The visible indicators are drawn by vitalis::TrayRenderer
// (Platform/TrayRenderer.h) once per taskbar theme and size: on a light and on a dark taskbar, each at 16 px and at
// 32 px (the 32 px row is the 2x scale of the 16 px row). Each icon is an Image whose source is a SoftwareBitmapSource of
// the rendered pixels, shown at its pixel size without stretching.
//
// The class owns the renderer for the life of the page. The four rows of icons belong to the page.

#include "Platform/TrayRenderer.h"

#include <winrt/Microsoft.UI.Xaml.Controls.h>

#include <cstdint>
#include <vector>

namespace vitalis::settings {

class IndicatorsPreview {
public:
    IndicatorsPreview(winrt::Microsoft::UI::Xaml::Controls::StackPanel light16,
                      winrt::Microsoft::UI::Xaml::Controls::StackPanel light32,
                      winrt::Microsoft::UI::Xaml::Controls::StackPanel dark16,
                      winrt::Microsoft::UI::Xaml::Controls::StackPanel dark32);

    // Replaces the icons of the four rows with specs, in display order. Each spec gets the taskbar theme and the
    // size of its row; the specs need neither.
    void Show(const std::vector<TrayIconSpec>& specs);

private:
    void Fill(const winrt::Microsoft::UI::Xaml::Controls::StackPanel& row, const std::vector<TrayIconSpec>& specs,
              bool lightTaskbar, std::uint32_t sizePx);

    TrayRenderer renderer_;
    winrt::Microsoft::UI::Xaml::Controls::StackPanel light16_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel light32_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel dark16_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel dark32_{ nullptr };
};

}  // namespace vitalis::settings
