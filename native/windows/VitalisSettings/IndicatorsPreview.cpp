#include "pch.h"

#include "IndicatorsPreview.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>

#include <cstring>
#include <string>
#include <utility>

namespace vitalis::settings {
namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;
namespace imaging = winrt::Windows::Graphics::Imaging;
namespace streams = winrt::Windows::Storage::Streams;

// The preview bars: icons at 24 px in 36 x 56 cells, as the design package draws them (preview.html:52-53).
constexpr std::uint32_t kBarIconPx = 24;
constexpr double kBarCellWidthDip = 36.0;
constexpr double kBarCellHeightDip = 56.0;

// An Image that shows one rendered icon (premultiplied BGRA, size x size pixels) at its pixel size.
xc::Image MakeIcon(const std::vector<std::uint8_t>& pixels, std::uint32_t sizePx, const winrt::hstring& name)
{
    const auto count = static_cast<std::uint32_t>(pixels.size());
    streams::Buffer buffer{ count };
    buffer.Length(count);
    std::memcpy(buffer.data(), pixels.data(), pixels.size());

    imaging::SoftwareBitmap bitmap{ imaging::BitmapPixelFormat::Bgra8, static_cast<int32_t>(sizePx),
                                     static_cast<int32_t>(sizePx), imaging::BitmapAlphaMode::Premultiplied };
    bitmap.CopyFromBuffer(buffer);

    xaml::Media::Imaging::SoftwareBitmapSource source;
    // The image shows once the source has the pixels; the operation is not awaited on the UI thread.
    (void)source.SetBitmapAsync(bitmap);

    xc::Image image;
    image.Source(source);
    image.Width(sizePx);
    image.Height(sizePx);
    image.Stretch(xaml::Media::Stretch::None);
    image.HorizontalAlignment(xaml::HorizontalAlignment::Center);
    image.VerticalAlignment(xaml::VerticalAlignment::Center);
    xaml::Automation::AutomationProperties::SetName(image, name);
    return image;
}

}  // namespace

IndicatorsPreview::IndicatorsPreview(xc::StackPanel light, xc::StackPanel dark)
    : light_(std::move(light)), dark_(std::move(dark))
{
}

void IndicatorsPreview::Show(const std::vector<TrayIconSpec>& specs)
{
    Fill(light_, specs, true);
    Fill(dark_, specs, false);
}

void IndicatorsPreview::Fill(const xc::StackPanel& row, const std::vector<TrayIconSpec>& specs, bool lightTaskbar)
{
    row.Children().Clear();
    for (const TrayIconSpec& spec : specs) {
        const xc::Image image = Icon(spec, lightTaskbar, kBarIconPx);
        if (!image) {
            continue;
        }
        xc::Border cell;
        cell.Width(kBarCellWidthDip);
        cell.Height(kBarCellHeightDip);
        cell.Child(image);
        row.Children().Append(cell);
    }
}

xc::Image IndicatorsPreview::Icon(const TrayIconSpec& spec, bool lightTaskbar, std::uint32_t sizePx)
{
    TrayIconSpec drawn = spec;
    drawn.lightTaskbar = lightTaskbar;
    drawn.sizePx = sizePx;
    std::vector<std::uint8_t> pixels;
    if (!renderer_.Render(drawn, pixels)) {
        return xc::Image{ nullptr };
    }
    const std::wstring name = spec.label + L" " + spec.text;
    return MakeIcon(pixels, sizePx, winrt::hstring{ name });
}

bool IndicatorsPreview::SystemUsesLightTaskbar()
{
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    return status == ERROR_SUCCESS && value != 0;
}

}  // namespace vitalis::settings
