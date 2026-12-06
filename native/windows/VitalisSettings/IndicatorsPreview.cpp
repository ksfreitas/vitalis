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
    xaml::Automation::AutomationProperties::SetName(image, name);
    return image;
}

}  // namespace

IndicatorsPreview::IndicatorsPreview(xc::StackPanel light16, xc::StackPanel light32, xc::StackPanel dark16,
                                     xc::StackPanel dark32)
    : light16_(std::move(light16)), light32_(std::move(light32)), dark16_(std::move(dark16)), dark32_(std::move(dark32))
{
}

void IndicatorsPreview::Show(const std::vector<TrayIconSpec>& specs)
{
    Fill(light16_, specs, true, 16);
    Fill(light32_, specs, true, 32);
    Fill(dark16_, specs, false, 16);
    Fill(dark32_, specs, false, 32);
}

void IndicatorsPreview::Fill(const xc::StackPanel& row, const std::vector<TrayIconSpec>& specs, bool lightTaskbar,
                             std::uint32_t sizePx)
{
    row.Children().Clear();
    for (TrayIconSpec spec : specs) {
        spec.lightTaskbar = lightTaskbar;
        spec.sizePx = sizePx;
        std::vector<std::uint8_t> pixels;
        if (!renderer_.Render(spec, pixels)) {
            continue;
        }
        const std::wstring name = spec.label + L" " + spec.text;
        row.Children().Append(MakeIcon(pixels, sizePx, winrt::hstring{ name }));
    }
}

}  // namespace vitalis::settings
