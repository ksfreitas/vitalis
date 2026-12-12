#pragma once
// Live preview of the Indicators page (FR-013, FR-028, US-005). The visible indicators are drawn by vitalis::TrayRenderer
// (Platform/TrayRenderer.h) on a light and on a dark taskbar, at 24 px: the preview bars of the page. The icon of one row
// (its chip) is drawn at 32 px on the taskbar theme of the system. Each icon is an Image whose source is a
// SoftwareBitmapSource of the rendered pixels, shown at its pixel size without stretching.
//
// In taskbar mode the same two bars show the taskbar widget instead: Show(items) draws the items of the visible indicators
// with vitalis::WidgetRenderer (Platform/WidgetRenderer.h), in the order of the page, 14 DIP apart and 18 DIP high, on the
// taskbar color of each bar. Each bar gets one image. The sample series are fixed, so the preview is the same on every
// draw, and nothing is drawn on a timer.
//
// The class owns the renderers, the factories and the sample series for the life of the page. The two icon rows of the bars
// belong to the page.

#include "Platform/TrayRenderer.h"
#include "Platform/WidgetRenderer.h"
#include "Platform/WidgetStyles.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vitalis::settings {

// One item of the taskbar preview: a visible indicator, with the label and the value text of the tray preview (IndicatorSpec)
// and its drawing (style_macos of the display mode, resolved by ResolveStyle). Plain data. The caller keeps the items alive
// during Show.
struct TaskbarPreviewSpec {
    std::string id;                                       // catalog id, e.g. "cpu" or "net.up"
    std::string module;                                   // module code of the catalog, e.g. "cpu" or "net"
    vitalis::StyleKind style = vitalis::StyleKind::Text;  // the drawing of the macOS style
    vitalis::WidgetItemState state = vitalis::WidgetItemState::Normal;
    std::wstring label;                                   // caps label of the tray preview, e.g. L"CPU"
    std::wstring value;                                   // value text of the tray preview, e.g. L"53"
};

class IndicatorsPreview {
public:
    IndicatorsPreview(winrt::Microsoft::UI::Xaml::Controls::StackPanel light, winrt::Microsoft::UI::Xaml::Controls::StackPanel dark);

    // Replaces the icons of both bars with specs, in display order. Each spec gets the taskbar theme and the size of its bar.
    void Show(const std::vector<TrayIconSpec>& specs);

    // Taskbar mode: replaces the widget of both bars with items, in display order. Each bar gets one image, with the items
    // 14 DIP apart on the taskbar color of that bar. A net.up and a net.down that are both shown make one fused item.
    void Show(const std::vector<TaskbarPreviewSpec>& items);

    // One icon of sizePx on a light or a dark taskbar. A null Image when rendering fails.
    winrt::Microsoft::UI::Xaml::Controls::Image Icon(const TrayIconSpec& spec, bool lightTaskbar, std::uint32_t sizePx);

    // True when the system taskbar uses the light theme (SystemUsesLightTheme, HKCU). Dark when the value is missing.
    static bool SystemUsesLightTaskbar();

private:
    void Fill(const winrt::Microsoft::UI::Xaml::Controls::StackPanel& row, const std::vector<TrayIconSpec>& specs,
              bool lightTaskbar);

    // The widget of one bar: its items drawn on the taskbar color and with the palette of that bar. A null Image when there is
    // nothing to draw or when drawing fails.
    winrt::Microsoft::UI::Xaml::Controls::Image Strip(const std::vector<TaskbarPreviewSpec>& items, bool lightTaskbar);

    TrayRenderer renderer_;
    winrt::Microsoft::UI::Xaml::Controls::StackPanel light_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel dark_{ nullptr };

    // The Direct2D, DirectWrite and WIC factories of the widget, created once. widget_ is null when a factory is missing.
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic_;
    std::unique_ptr<vitalis::WidgetRenderer> widget_;

    // The fixed sample series of the widget, pushed once when the preview is created (no reading, no timer).
    vitalis::WidgetSeries percent_;  // percent items: 0 to 1
    vitalis::WidgetSeries up_;       // network upload: bytes per second
    vitalis::WidgetSeries down_;     // network download: bytes per second
    vitalis::DiskBars writeBars_{};  // disk write: 0 to 1 on one scale
    vitalis::DiskBars readBars_{};   // disk read: 0 to 1 on the same scale
};

}  // namespace vitalis::settings
