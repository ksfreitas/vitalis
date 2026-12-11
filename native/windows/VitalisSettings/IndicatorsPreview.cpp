#include "pch.h"

#include "IndicatorsPreview.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>

#include <d2d1helper.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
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

// The widget strip of the taskbar preview: one image of premultiplied BGRA pixels (widthPx x heightPx, row 0 at the top), shown
// at its pixel size. Its name is the name of its items.
xc::Image MakeStrip(const std::vector<std::uint8_t>& pixels, std::uint32_t widthPx, std::uint32_t heightPx, const winrt::hstring& name)
{
    const auto count = static_cast<std::uint32_t>(pixels.size());
    streams::Buffer buffer{ count };
    buffer.Length(count);
    std::memcpy(buffer.data(), pixels.data(), pixels.size());

    imaging::SoftwareBitmap bitmap{ imaging::BitmapPixelFormat::Bgra8, static_cast<int32_t>(widthPx),
                                    static_cast<int32_t>(heightPx), imaging::BitmapAlphaMode::Premultiplied };
    bitmap.CopyFromBuffer(buffer);

    xaml::Media::Imaging::SoftwareBitmapSource source;
    // The image shows once the source has the pixels; the operation is not awaited on the UI thread.
    (void)source.SetBitmapAsync(bitmap);

    xc::Image image;
    image.Source(source);
    image.Width(widthPx);
    image.Height(heightPx);
    image.Stretch(xaml::Media::Stretch::None);
    image.HorizontalAlignment(xaml::HorizontalAlignment::Left);
    image.VerticalAlignment(xaml::VerticalAlignment::Center);
    xaml::Automation::AutomationProperties::SetName(image, name);
    return image;
}

// True when one of the items has the catalog id.
bool HasId(const std::vector<TaskbarPreviewSpec>& items, std::string_view id)
{
    return std::any_of(items.begin(), items.end(),
                       [id](const TaskbarPreviewSpec& item) { return std::string_view{ item.id } == id; });
}

// The first item with the catalog id, or nullptr.
const TaskbarPreviewSpec* FindId(const std::vector<TaskbarPreviewSpec>& items, std::string_view id)
{
    for (const TaskbarPreviewSpec& item : items) {
        if (std::string_view{ item.id } == id) {
            return &item;
        }
    }
    return nullptr;
}

// The glyph of an item drawn with the glyph style: its module, except the GPU temperature (gtp), which is a sensor.
vitalis::GlyphId GlyphOf(const TaskbarPreviewSpec& item)
{
    if (item.id == "gtp") {
        return vitalis::GlyphId::Sensors;
    }
    if (item.module == "cpu") {
        return vitalis::GlyphId::Cpu;
    }
    if (item.module == "gpu") {
        return vitalis::GlyphId::Gpu;
    }
    if (item.module == "mem") {
        return vitalis::GlyphId::Memory;
    }
    if (item.module == "disk") {
        return vitalis::GlyphId::Disk;
    }
    if (item.module == "net") {
        return vitalis::GlyphId::Network;
    }
    return vitalis::GlyphId::Sensors;  // tmp
}

}  // namespace

IndicatorsPreview::IndicatorsPreview(xc::StackPanel light, xc::StackPanel dark)
    : light_(std::move(light)), dark_(std::move(dark))
{
    // The widget factories, created once. The renderer above has set COM up on this thread (its constructor does it first).
    void* d2d = nullptr;
    if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, &d2d))) {
        d2d_.Attach(static_cast<ID2D1Factory*>(d2d));
    }
    IUnknown* dwrite = nullptr;
    if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwrite))) {
        dwrite_.Attach(static_cast<IDWriteFactory*>(dwrite));
    }
    (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic_.ReleaseAndGetAddressOf()));
    if (d2d_ && dwrite_) {
        widget_ = std::make_unique<vitalis::WidgetRenderer>(dwrite_.Get(), d2d_.Get());
    }

    // The sample series, fixed so that every draw is the same. Percent samples are 0 to 1, network samples are bytes per second.
    // The disk bars share one scale, max(largest sample, 1 MiB/s), as contracts.md gives for the disk history.
    for (std::size_t i = 0; i < vitalis::WidgetSeries::kSampleCount; ++i) {
        percent_.Push(static_cast<float>((i * 37) % 100) / 100.0f);
        up_.Push(static_cast<float>(((i * 53) % 64) * 1024));
        down_.Push(static_cast<float>(((i * 29) % 80) * 2048));
    }
    constexpr float kMibPerSecond = 1048576.0f;
    float scale = kMibPerSecond;
    for (std::size_t i = 0; i < writeBars_.size(); ++i) {
        writeBars_[i] = static_cast<float>(((i * 53) % 64) * 1024);
        readBars_[i] = static_cast<float>(((i * 29) % 80) * 2048);
        scale = std::max(scale, std::max(writeBars_[i], readBars_[i]));
    }
    for (std::size_t i = 0; i < writeBars_.size(); ++i) {
        writeBars_[i] /= scale;
        readBars_[i] /= scale;
    }
}

void IndicatorsPreview::Show(const std::vector<TrayIconSpec>& specs)
{
    Fill(light_, specs, true);
    Fill(dark_, specs, false);
}

void IndicatorsPreview::Show(const std::vector<TaskbarPreviewSpec>& items)
{
    const xc::Image lightStrip = Strip(items, true);
    light_.Children().Clear();
    if (lightStrip) {
        light_.Children().Append(lightStrip);
    }
    const xc::Image darkStrip = Strip(items, false);
    dark_.Children().Clear();
    if (darkStrip) {
        dark_.Children().Append(darkStrip);
    }
}

xc::Image IndicatorsPreview::Strip(const std::vector<TaskbarPreviewSpec>& items, bool lightTaskbar)
{
    if (!widget_ || items.empty()) {
        return xc::Image{ nullptr };
    }
    // The taskbar color of the bar (its background in the page) and the palette of its own theme.
    const vitalis::tokens::Rgba taskbar = lightTaskbar ? vitalis::tokens::kLight.kTaskbar : vitalis::tokens::kDark.kTaskbar;
    vitalis::TaskbarPaletteInput input;
    input.systemUsesLightTheme = lightTaskbar;
    const vitalis::TaskbarPalette palette = vitalis::MakeTaskbarPalette(input);

    // The drawn items with their left edges in DIP, 14 DIP apart. A net.up and a net.down that are both shown make one fused
    // item (upload above, download below) at the place of the first of them; the other one is not drawn again.
    constexpr float kGap = static_cast<float>(vitalis::tokens::kTaskbarWidgetItemGap);
    const bool fused = HasId(items, "net.up") && HasId(items, "net.down");
    const TaskbarPreviewSpec* upItem = fused ? FindId(items, "net.up") : nullptr;
    const TaskbarPreviewSpec* downItem = fused ? FindId(items, "net.down") : nullptr;
    std::vector<vitalis::WidgetItemDraw> draws;
    std::vector<float> lefts;
    draws.reserve(items.size());
    lefts.reserve(items.size());
    float left = 0.0f;
    bool fusedDrawn = false;
    for (const TaskbarPreviewSpec& item : items) {
        const bool netRate = item.id == "net.up" || item.id == "net.down";
        vitalis::WidgetItemDraw draw;
        draw.state = item.state;
        draw.spec.label = item.label;
        draw.spec.value = item.value;
        if (fused && netRate) {
            if (fusedDrawn || upItem == nullptr || downItem == nullptr) {
                continue;
            }
            fusedDrawn = true;
            draw.spec.kind = vitalis::WidgetItemKind::FusedNetwork;
            draw.spec.value = upItem->value;
            draw.spec.secondValue = downItem->value;
            draw.spec.chart = item.style != vitalis::StyleKind::Text;
            draw.series = &up_;
            draw.series2 = &down_;
        } else {
            switch (item.style) {
            case vitalis::StyleKind::AreaChart:
                draw.spec.kind = vitalis::WidgetItemKind::Area;
                if (item.module == "net") {
                    // A network rate: bytes per second on the single scale of its series.
                    draw.networkRates = true;
                    draw.series = item.id == "net.down" ? &down_ : &up_;
                } else {
                    draw.series = &percent_;
                }
                break;
            case vitalis::StyleKind::Ring:
                draw.spec.kind = vitalis::WidgetItemKind::Ring;
                draw.series = &percent_;
                break;
            case vitalis::StyleKind::MirroredChart:
                draw.spec.kind = vitalis::WidgetItemKind::MirroredArea;
                draw.writeBars = &writeBars_;
                draw.readBars = &readBars_;
                break;
            case vitalis::StyleKind::Glyph:
                draw.spec.kind = vitalis::WidgetItemKind::Glyph;
                draw.glyph = GlyphOf(item);
                break;
            default:
                draw.spec.kind = vitalis::WidgetItemKind::Text;
                break;
            }
        }
        draws.push_back(draw);
        lefts.push_back(left);
        left += vitalis::MeasureItem(draw.spec, widget_->TextMeasure(), draw.compact).width + kGap;
    }
    if (draws.empty()) {
        return xc::Image{ nullptr };
    }

    // The strip is as wide as its items and as high as one item (18 DIP). One device pixel per DIP, as the tray icons are drawn.
    const float totalDip = left - kGap;
    const std::uint32_t widthPx = static_cast<std::uint32_t>(std::ceil(totalDip));
    constexpr std::uint32_t kHeightPx = static_cast<std::uint32_t>(vitalis::tokens::kTaskbarWidgetItemHeight);
    if (widthPx == 0) {
        return xc::Image{ nullptr };
    }

    Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
    if (FAILED(wic_->CreateBitmap(widthPx, kHeightPx, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad,
                                  bitmap.ReleaseAndGetAddressOf()))) {
        return xc::Image{ nullptr };
    }
    const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    Microsoft::WRL::ComPtr<ID2D1RenderTarget> target;
    if (FAILED(d2d_->CreateWicBitmapRenderTarget(bitmap.Get(), properties, target.ReleaseAndGetAddressOf()))) {
        return xc::Image{ nullptr };
    }
    // The host draws the widget with grayscale text on a layered window; the preview follows the same rule.
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->BeginDraw();
    // The strip is opaque, in the taskbar color of the bar, and the items are drawn over it.
    const D2D1_COLOR_F clear = D2D1::ColorF(static_cast<float>(taskbar.r) / 255.0f, static_cast<float>(taskbar.g) / 255.0f,
                                            static_cast<float>(taskbar.b) / 255.0f, 1.0f);
    target->Clear(&clear);
    for (std::size_t i = 0; i < draws.size(); ++i) {
        widget_->Draw(target.Get(), palette, draws[i], lefts[i], 0.0f);
    }
    if (FAILED(target->EndDraw())) {
        return xc::Image{ nullptr };
    }

    const std::uint32_t stride = widthPx * 4;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(stride) * kHeightPx);
    if (FAILED(bitmap->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data()))) {
        return xc::Image{ nullptr };
    }

    std::wstring name;
    for (const TaskbarPreviewSpec& item : items) {
        if (!name.empty()) {
            name += L" ";
        }
        name += item.label + L" " + item.value;
    }
    return MakeStrip(pixels, widthPx, kHeightPx, winrt::hstring{ name });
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
