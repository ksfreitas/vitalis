// Tests for the taskbar widget renderer (Platform/WidgetRenderer.{h,cpp}; T043 to T046; contracts.md "Widget drawing").
//
// Golden tests compare every style with a PNG in native/windows/Tests/golden/widget, named
// <style>_<state>_<theme>_<scale>.png: the seven styles in the four states and both themes at 100 (56 goldens), and every
// style in the normal state at 150 (14 goldens). The PNG is decoded by WIC to premultiplied BGRA and compared per channel
// with a tolerance of 2, as in tray_renderer_tests.cpp. A missing golden fails its test. tests.exe --update-golden writes
// the PNGs instead of comparing them. The goldens assume the text family Segoe UI Variable Text; without it a golden that
// differs is skipped with a message. The structural tests read the pixels and need no golden file.

#include "TestHarness.h"

#include "Platform/TaskbarPalette.h"
#include "Platform/WidgetGlyphs.h"
#include "Platform/WidgetLayout.h"
#include "Platform/WidgetRenderer.h"
#include "Platform/WidgetSeries.h"

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace vitalis_test {
// Set by TestMain.cpp when tests.exe runs with --update-golden.
extern bool g_updateGoldenMode;
}  // namespace vitalis_test

namespace {

using Microsoft::WRL::ComPtr;
using vitalis::DiskBars;
using vitalis::ItemMeasure;
using vitalis::MeasureItem;
using vitalis::TaskbarPalette;
using vitalis::WidgetItemDraw;
using vitalis::WidgetItemKind;
using vitalis::WidgetItemState;
using vitalis::WidgetPart;
using vitalis::WidgetPartKind;
using vitalis::WidgetRect;
using vitalis::WidgetRenderer;
using vitalis::WidgetSeries;

constexpr int kGoldenTolerance = 2;                      // per channel, premultiplied values
constexpr int kTrackMaxAlpha = 100;                      // a track is alpha 64 to 77; a chart fill or ink is far above
constexpr int kInkAlpha = 200;                           // a full-strength color
constexpr int kDimMaxAlpha = 140;                        // dim is the ink at 0.5 (alpha 127) plus rounding
constexpr const wchar_t* kGoldenFontFamily = L"Segoe UI Variable Text";  // the text family of the golden PNGs

enum class Style { Text, Glyph, Ring, Area, Mirrored, Fused, NetArea };
enum class Theme { Light, Dark };

const char* StyleName(Style style)
{
    switch (style) {
    case Style::Text:
        return "text";
    case Style::Glyph:
        return "glyph";
    case Style::Ring:
        return "ring";
    case Style::Area:
        return "area";
    case Style::Mirrored:
        return "mirrored";
    case Style::Fused:
        return "fused";
    case Style::NetArea:
        return "net_area";
    }
    return "unknown";
}

const char* StateName(WidgetItemState state)
{
    switch (state) {
    case WidgetItemState::Normal:
        return "normal";
    case WidgetItemState::Warning:
        return "warning";
    case WidgetItemState::Critical:
        return "critical";
    case WidgetItemState::Unavailable:
        return "unavailable";
    }
    return "unknown";
}

const char* ThemeName(Theme theme)
{
    return theme == Theme::Light ? "light" : "dark";
}

// Factories and the renderer of the tests, made once. The offscreen target is a WIC bitmap, as TrayRenderer uses.
struct Context {
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IWICImagingFactory> wic;
    std::unique_ptr<WidgetRenderer> renderer;

    Context()
    {
        (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        void* d2dFactory = nullptr;
        if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, &d2dFactory))) {
            d2d.Attach(static_cast<ID2D1Factory*>(d2dFactory));
        }
        IUnknown* dwriteFactory = nullptr;
        if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwriteFactory))) {
            dwrite.Attach(static_cast<IDWriteFactory*>(dwriteFactory));
        }
        (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.ReleaseAndGetAddressOf()));
        renderer = std::make_unique<WidgetRenderer>(dwrite.Get(), d2d.Get());
    }
};

Context& GetContext()
{
    static Context context;
    return context;
}

// One rendered item: premultiplied BGRA, row 0 at the top.
struct Rendered {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
};

// Pixels of a DIP length at a scale. The bitmap of an item is its measure times the scale, rounded up.
std::uint32_t PixelCount(float dip, float scale)
{
    return static_cast<std::uint32_t>(std::ceil(dip * scale - 0.001f));
}

int Alpha(const Rendered& image, std::uint32_t x, std::uint32_t y)
{
    return image.pixels[(static_cast<std::size_t>(y) * image.width + x) * 4 + 3];
}

// Renders one item at the origin of an offscreen target sized to its measure at the scale of the draw, plus margin pixels
// on the right and at the bottom.
bool RenderItem(const WidgetItemDraw& draw, const TaskbarPalette& palette, Rendered& out, std::uint32_t margin = 0)
{
    Context& context = GetContext();
    if (!context.renderer || !context.d2d || !context.wic) {
        return false;
    }
    const ItemMeasure measure = MeasureItem(draw.spec, context.renderer->TextMeasure(), draw.compact);
    out.width = PixelCount(measure.width, draw.scale) + margin;
    out.height = PixelCount(measure.height, draw.scale) + margin;
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(context.wic->CreateBitmap(out.width, out.height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad,
                                         bitmap.ReleaseAndGetAddressOf()))) {
        return false;
    }
    const float dpi = 96.0f * draw.scale;
    const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
    ComPtr<ID2D1RenderTarget> target;
    if (FAILED(context.d2d->CreateWicBitmapRenderTarget(bitmap.Get(), properties, target.ReleaseAndGetAddressOf()))) {
        return false;
    }
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->BeginDraw();
    const D2D1_COLOR_F clear = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
    target->Clear(&clear);
    context.renderer->Draw(target.Get(), palette, draw, 0.0f, 0.0f);
    if (FAILED(target->EndDraw())) {
        return false;
    }
    out.pixels.resize(static_cast<std::size_t>(out.width) * out.height * 4);
    return SUCCEEDED(bitmap->CopyPixels(nullptr, out.width * 4, static_cast<UINT>(out.pixels.size()), out.pixels.data()));
}

TaskbarPalette PaletteFor(Theme theme)
{
    vitalis::TaskbarPaletteInput input;
    input.systemUsesLightTheme = theme == Theme::Light;
    input.accentOnTaskbar = false;
    return vitalis::MakeTaskbarPalette(input);
}

// Deterministic samples: a sawtooth of percent values, network rates in bytes per second and disk bars.
struct Fixture {
    WidgetSeries percent;
    WidgetSeries up;
    WidgetSeries down;
    DiskBars write{};
    DiskBars read{};
};

Fixture MakeFixture()
{
    Fixture fixture;
    for (int i = 0; i < 30; ++i) {
        const auto slot = static_cast<std::size_t>(i);
        fixture.percent.Push(static_cast<float>((i * 37) % 100) / 100.0f);
        fixture.up.Push(static_cast<float>(((i * 53) % 64) * 1024));
        fixture.down.Push(static_cast<float>(((i * 29) % 80) * 2048));
        fixture.write[slot] = static_cast<float>((i * 29) % 50) / 50.0f;
        fixture.read[slot] = static_cast<float>((i * 17) % 40) / 40.0f;
    }
    return fixture;
}

// The item of a style in a state. The series and bars point into the fixture, which must outlive the draw.
WidgetItemDraw MakeDraw(Style style, WidgetItemState state, const Fixture& fixture, float scale)
{
    WidgetItemDraw draw;
    draw.state = state;
    draw.scale = scale;
    switch (style) {
    case Style::Text:
        draw.spec.kind = WidgetItemKind::Text;
        draw.spec.label = L"CPU";
        draw.spec.value = L"53%";
        break;
    case Style::Glyph:
        draw.spec.kind = WidgetItemKind::Glyph;
        draw.spec.value = L"53%";
        draw.glyph = vitalis::GlyphId::Cpu;
        break;
    case Style::Ring:
        draw.spec.kind = WidgetItemKind::Ring;
        draw.spec.label = L"CPU";
        draw.spec.value = L"53%";
        draw.series = &fixture.percent;
        break;
    case Style::Area:
        draw.spec.kind = WidgetItemKind::Area;
        draw.spec.label = L"CPU";
        draw.spec.value = L"53%";
        draw.series = &fixture.percent;
        break;
    case Style::Mirrored:
        draw.spec.kind = WidgetItemKind::MirroredArea;
        draw.spec.label = L"SSD";
        draw.spec.value = L"181K";
        draw.writeBars = &fixture.write;
        draw.readBars = &fixture.read;
        break;
    case Style::Fused:
        draw.spec.kind = WidgetItemKind::FusedNetwork;
        draw.spec.value = L"21K";
        draw.spec.secondValue = L"446K";
        draw.spec.chart = true;
        draw.series = &fixture.up;
        draw.series2 = &fixture.down;
        break;
    case Style::NetArea:
        draw.spec.kind = WidgetItemKind::Area;
        draw.spec.label = L"DN";
        draw.spec.value = L"21K";
        draw.networkRates = true;
        draw.series = &fixture.up;
        break;
    }
    return draw;
}

const WidgetPart* FindPart(const ItemMeasure& measure, WidgetPartKind kind)
{
    for (std::size_t i = 0; i < measure.partCount; ++i) {
        if (measure.parts[i].kind == kind) {
            return &measure.parts[i];
        }
    }
    return nullptr;
}

// The largest alpha of the pixels whose centers lie in box (the item is drawn at the origin at 100%).
int MaxAlphaIn(const Rendered& image, const WidgetRect& box)
{
    int maxAlpha = 0;
    for (std::uint32_t y = 0; y < image.height; ++y) {
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const float cx = static_cast<float>(x) + 0.5f;
            const float cy = static_cast<float>(y) + 0.5f;
            if (cx < box.left || cx > box.right || cy < box.top || cy > box.bottom) {
                continue;
            }
            maxAlpha = std::max(maxAlpha, Alpha(image, x, y));
        }
    }
    return maxAlpha;
}

// The largest alpha of the whole image.
int MaxAlpha(const Rendered& image)
{
    return MaxAlphaIn(image, WidgetRect{0.0f, 0.0f, static_cast<float>(image.width), static_cast<float>(image.height)});
}

// The number of pixels whose centers lie in box and that have any alpha.
int InkCountIn(const Rendered& image, const WidgetRect& box)
{
    int count = 0;
    for (std::uint32_t y = 0; y < image.height; ++y) {
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const float cx = static_cast<float>(x) + 0.5f;
            const float cy = static_cast<float>(y) + 0.5f;
            if (cx < box.left || cx > box.right || cy < box.top || cy > box.bottom) {
                continue;
            }
            if (Alpha(image, x, y) > 0) {
                ++count;
            }
        }
    }
    return count;
}

// ---------------------------------------------------------------------------
// Golden files (the mechanism of tray_renderer_tests.cpp)
// ---------------------------------------------------------------------------

// Straight (non-premultiplied) channel value; zero where alpha is zero.
int Straight(int channel, int alpha)
{
    if (alpha == 0) {
        return 0;
    }
    return std::min(255, (channel * 255 + alpha / 2) / alpha);
}

// The golden directory is native/windows/Tests/golden, found by walking up from the exe until a folder holds
// Tests/TestHarness.h. Returns an empty path if none is found.
std::filesystem::path GoldenDirectory()
{
    wchar_t module[1024] = {};
    const DWORD length = GetModuleFileNameW(nullptr, module, 1024);
    if (length == 0 || length >= 1024) {
        return {};
    }
    std::filesystem::path dir = std::filesystem::path(module).parent_path();
    while (!dir.empty()) {
        if (std::filesystem::exists(dir / "Tests" / "TestHarness.h")) {
            return dir / "Tests" / "golden";
        }
        const std::filesystem::path parent = dir.parent_path();
        if (parent == dir) {
            break;
        }
        dir = parent;
    }
    return {};
}

// Writes a premultiplied BGRA buffer as a PNG with straight alpha, so image viewers show the true colors.
bool WritePng(const std::filesystem::path& file, std::uint32_t width, std::uint32_t height,
              const std::vector<std::uint8_t>& premultiplied)
{
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.ReleaseAndGetAddressOf())))) {
        return false;
    }
    std::vector<std::uint8_t> straight(premultiplied.size());
    for (std::size_t i = 0; i < premultiplied.size(); i += 4) {
        const int a = premultiplied[i + 3];
        for (std::size_t c = 0; c < 3; ++c) {
            straight[i + c] = static_cast<std::uint8_t>(Straight(premultiplied[i + c], a));
        }
        straight[i + 3] = static_cast<std::uint8_t>(a);
    }
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);

    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(wic->CreateStream(stream.ReleaseAndGetAddressOf())) ||
        FAILED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) ||
        FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.ReleaseAndGetAddressOf())) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(frame.ReleaseAndGetAddressOf(), options.ReleaseAndGetAddressOf())) ||
        FAILED(frame->Initialize(options.Get())) || FAILED(frame->SetSize(width, height))) {
        return false;
    }
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&format)) ||
        FAILED(frame->WritePixels(height, width * 4, static_cast<UINT>(straight.size()), straight.data())) ||
        FAILED(frame->Commit()) || FAILED(encoder->Commit())) {
        return false;
    }
    return true;
}

// Reads a PNG and converts it to premultiplied BGRA (WIC does the premultiplication).
bool ReadPng(const std::filesystem::path& file, std::vector<std::uint8_t>& premultiplied, std::uint32_t& width,
             std::uint32_t& height)
{
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.ReleaseAndGetAddressOf())))) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                              decoder.ReleaseAndGetAddressOf())) ||
        FAILED(decoder->GetFrame(0, frame.ReleaseAndGetAddressOf())) || FAILED(frame->GetSize(&width, &height)) ||
        FAILED(wic->CreateFormatConverter(converter.ReleaseAndGetAddressOf())) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return false;
    }
    premultiplied.resize(static_cast<std::size_t>(width) * height * 4);
    return SUCCEEDED(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(premultiplied.size()),
                                           premultiplied.data()));
}

// Golden cases skipped because the renderer lacks the golden font. The last golden test of this file prints the total.
int skippedGoldens = 0;

// Counts and reports one skipped golden: the text family differs, so the golden is not compared.
void SkipGolden(const std::filesystem::path& file)
{
    ++skippedGoldens;
    std::printf("  golden skipped: %s needs %ls\n", file.string().c_str(), kGoldenFontFamily);
}

// Renders the case and compares it with its golden PNG. In update mode the PNG is written instead.
void CheckWidgetGolden(Style style, WidgetItemState state, Theme theme, int percent)
{
    const std::string stem = std::string(StyleName(style)) + "_" + StateName(state) + "_" + ThemeName(theme) + "_" +
                             std::to_string(percent);
    const std::filesystem::path dir = GoldenDirectory();
    if (dir.empty()) {
        std::printf("golden directory not found: no Tests\\TestHarness.h above the tests.exe folder\n");
        CHECK(false);
        return;
    }
    const std::filesystem::path file = dir / "widget" / (stem + ".png");
    const Fixture fixture = MakeFixture();
    const WidgetItemDraw draw = MakeDraw(style, state, fixture, static_cast<float>(percent) / 100.0f);
    Rendered actual;
    if (!RenderItem(draw, PaletteFor(theme), actual)) {
        CHECK(false);
        return;
    }

    if (vitalis_test::g_updateGoldenMode) {
        if (WritePng(file, actual.width, actual.height, actual.pixels)) {
            std::printf("golden written: %s\n", file.string().c_str());
        } else {
            std::printf("could not write golden: %s\n", file.string().c_str());
            CHECK(false);
        }
        return;
    }
    if (!std::filesystem::exists(file)) {
        std::printf("golden missing: %s\n  run tools\\windows\\update-golden.ps1 to write it\n", file.string().c_str());
        CHECK(false);
        return;
    }
    std::vector<std::uint8_t> expected;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    if (!ReadPng(file, expected, width, height)) {
        std::printf("golden unreadable: %s\n", file.string().c_str());
        CHECK(false);
        return;
    }
    // The font check comes before the size check: the text widths of the layout follow the font, so without the golden font
    // the item can differ in size as well as in pixels.
    const bool goldenFont = GetContext().renderer->FontFamily() == kGoldenFontFamily;
    if (width != actual.width || height != actual.height || expected.size() != actual.pixels.size()) {
        if (!goldenFont) {
            SkipGolden(file);
            return;
        }
        std::printf("golden not %u x %u: %s\n", actual.width, actual.height, file.string().c_str());
        CHECK(false);
        return;
    }
    int mismatches = 0;
    int firstIndex = -1;
    for (std::size_t i = 0; i < actual.pixels.size(); ++i) {
        if (std::abs(static_cast<int>(actual.pixels[i]) - static_cast<int>(expected[i])) > kGoldenTolerance) {
            if (firstIndex < 0) {
                firstIndex = static_cast<int>(i);
            }
            ++mismatches;
        }
    }
    if (mismatches > 0) {
        const int pixel = firstIndex / 4;
        const auto widthPx = static_cast<int>(actual.width);
        std::printf("%s: %d channel values differ by more than %d, first at x=%d y=%d\n", file.string().c_str(), mismatches,
                    kGoldenTolerance, pixel % widthPx, pixel / widthPx);
        std::printf("  text font family used by the renderer: %ls\n", GetContext().renderer->FontFamily().c_str());
        if (!goldenFont) {
            // Windows Server images, such as the CI runner, lack the golden font: the text differs by design.
            SkipGolden(file);
            return;
        }
    }
    CHECK_EQ(mismatches, 0);
}

}  // namespace

// ---------------------------------------------------------------------------
// Golden tests, named widget_renderer_golden_*. --update-golden writes them too (TestMain.cpp matches both prefixes).
// ---------------------------------------------------------------------------

#define WIDGET_GOLDEN(style, state, theme, percent)                                       \
    TEST(widget_renderer_golden_##style##_##state##_##theme##_##percent)                  \
    {                                                                                     \
        CheckWidgetGolden(Style::style, WidgetItemState::state, Theme::theme, percent);   \
    }

// 100%: every style in every state and both themes.
WIDGET_GOLDEN(Text, Normal, Light, 100)
WIDGET_GOLDEN(Text, Warning, Light, 100)
WIDGET_GOLDEN(Text, Critical, Light, 100)
WIDGET_GOLDEN(Text, Unavailable, Light, 100)
WIDGET_GOLDEN(Text, Normal, Dark, 100)
WIDGET_GOLDEN(Text, Warning, Dark, 100)
WIDGET_GOLDEN(Text, Critical, Dark, 100)
WIDGET_GOLDEN(Text, Unavailable, Dark, 100)
WIDGET_GOLDEN(Glyph, Normal, Light, 100)
WIDGET_GOLDEN(Glyph, Warning, Light, 100)
WIDGET_GOLDEN(Glyph, Critical, Light, 100)
WIDGET_GOLDEN(Glyph, Unavailable, Light, 100)
WIDGET_GOLDEN(Glyph, Normal, Dark, 100)
WIDGET_GOLDEN(Glyph, Warning, Dark, 100)
WIDGET_GOLDEN(Glyph, Critical, Dark, 100)
WIDGET_GOLDEN(Glyph, Unavailable, Dark, 100)
WIDGET_GOLDEN(Ring, Normal, Light, 100)
WIDGET_GOLDEN(Ring, Warning, Light, 100)
WIDGET_GOLDEN(Ring, Critical, Light, 100)
WIDGET_GOLDEN(Ring, Unavailable, Light, 100)
WIDGET_GOLDEN(Ring, Normal, Dark, 100)
WIDGET_GOLDEN(Ring, Warning, Dark, 100)
WIDGET_GOLDEN(Ring, Critical, Dark, 100)
WIDGET_GOLDEN(Ring, Unavailable, Dark, 100)
WIDGET_GOLDEN(Area, Normal, Light, 100)
WIDGET_GOLDEN(Area, Warning, Light, 100)
WIDGET_GOLDEN(Area, Critical, Light, 100)
WIDGET_GOLDEN(Area, Unavailable, Light, 100)
WIDGET_GOLDEN(Area, Normal, Dark, 100)
WIDGET_GOLDEN(Area, Warning, Dark, 100)
WIDGET_GOLDEN(Area, Critical, Dark, 100)
WIDGET_GOLDEN(Area, Unavailable, Dark, 100)
WIDGET_GOLDEN(Mirrored, Normal, Light, 100)
WIDGET_GOLDEN(Mirrored, Warning, Light, 100)
WIDGET_GOLDEN(Mirrored, Critical, Light, 100)
WIDGET_GOLDEN(Mirrored, Unavailable, Light, 100)
WIDGET_GOLDEN(Mirrored, Normal, Dark, 100)
WIDGET_GOLDEN(Mirrored, Warning, Dark, 100)
WIDGET_GOLDEN(Mirrored, Critical, Dark, 100)
WIDGET_GOLDEN(Mirrored, Unavailable, Dark, 100)
WIDGET_GOLDEN(Fused, Normal, Light, 100)
WIDGET_GOLDEN(Fused, Warning, Light, 100)
WIDGET_GOLDEN(Fused, Critical, Light, 100)
WIDGET_GOLDEN(Fused, Unavailable, Light, 100)
WIDGET_GOLDEN(Fused, Normal, Dark, 100)
WIDGET_GOLDEN(Fused, Warning, Dark, 100)
WIDGET_GOLDEN(Fused, Critical, Dark, 100)
WIDGET_GOLDEN(Fused, Unavailable, Dark, 100)
WIDGET_GOLDEN(NetArea, Normal, Light, 100)
WIDGET_GOLDEN(NetArea, Warning, Light, 100)
WIDGET_GOLDEN(NetArea, Critical, Light, 100)
WIDGET_GOLDEN(NetArea, Unavailable, Light, 100)
WIDGET_GOLDEN(NetArea, Normal, Dark, 100)
WIDGET_GOLDEN(NetArea, Warning, Dark, 100)
WIDGET_GOLDEN(NetArea, Critical, Dark, 100)
WIDGET_GOLDEN(NetArea, Unavailable, Dark, 100)

// 150%: every style in the normal state and both themes.
WIDGET_GOLDEN(Text, Normal, Light, 150)
WIDGET_GOLDEN(Text, Normal, Dark, 150)
WIDGET_GOLDEN(Glyph, Normal, Light, 150)
WIDGET_GOLDEN(Glyph, Normal, Dark, 150)
WIDGET_GOLDEN(Ring, Normal, Light, 150)
WIDGET_GOLDEN(Ring, Normal, Dark, 150)
WIDGET_GOLDEN(Area, Normal, Light, 150)
WIDGET_GOLDEN(Area, Normal, Dark, 150)
WIDGET_GOLDEN(Mirrored, Normal, Light, 150)
WIDGET_GOLDEN(Mirrored, Normal, Dark, 150)
WIDGET_GOLDEN(Fused, Normal, Light, 150)
WIDGET_GOLDEN(Fused, Normal, Dark, 150)
WIDGET_GOLDEN(NetArea, Normal, Light, 150)
WIDGET_GOLDEN(NetArea, Normal, Dark, 150)

#undef WIDGET_GOLDEN

// The last golden test of the run: the total of the goldens skipped for the missing golden font, so the gap is visible.
TEST(widget_renderer_golden_skipped_total)
{
    std::printf("widget renderer goldens skipped without the golden font %ls: %d\n", kGoldenFontFamily, skippedGoldens);
}

// ---------------------------------------------------------------------------
// Structural tests (independent of the golden files)
// ---------------------------------------------------------------------------

// Same input, same pixels, and the pixels are not blank: some pixel is above the track alpha.
TEST(widget_renderer_render_is_deterministic)
{
    const Fixture fixture = MakeFixture();
    for (const Style style : {Style::Text, Style::Area, Style::Fused}) {
        const WidgetItemDraw draw = MakeDraw(style, WidgetItemState::Normal, fixture, 1.0f);
        Rendered first;
        Rendered second;
        CHECK(RenderItem(draw, PaletteFor(Theme::Light), first));
        CHECK(RenderItem(draw, PaletteFor(Theme::Light), second));
        CHECK(first.pixels == second.pixels);
        CHECK(MaxAlpha(first) > kTrackMaxAlpha);
    }
}

// The image is the measure of the item times the scale, and its buffer holds four bytes per pixel. A compact chart of a
// vertical taskbar is the stack above the chart: 18 + 16 DIP.
TEST(widget_renderer_image_size_is_measure_times_scale)
{
    const Fixture fixture = MakeFixture();
    for (const float scale : {1.0f, 1.5f}) {
        for (const Style style : {Style::Text, Style::Glyph, Style::Ring, Style::Area, Style::Mirrored, Style::Fused,
                                  Style::NetArea}) {
            const WidgetItemDraw draw = MakeDraw(style, WidgetItemState::Normal, fixture, scale);
            const ItemMeasure measure = MeasureItem(draw.spec, GetContext().renderer->TextMeasure(), false);
            Rendered image;
            CHECK(RenderItem(draw, PaletteFor(Theme::Light), image));
            CHECK_EQ(image.width, PixelCount(measure.width, scale));
            CHECK_EQ(image.height, PixelCount(measure.height, scale));
            CHECK_EQ(image.pixels.size(), static_cast<std::size_t>(image.width) * image.height * 4);
        }
    }
    WidgetItemDraw compact = MakeDraw(Style::Area, WidgetItemState::Normal, fixture, 1.0f);
    compact.compact = true;
    const ItemMeasure stacked = MeasureItem(compact.spec, GetContext().renderer->TextMeasure(), true);
    Rendered image;
    CHECK(RenderItem(compact, PaletteFor(Theme::Light), image));
    CHECK_EQ(PixelCount(stacked.height, 1.0f), 34u);
    CHECK_EQ(image.height, 34u);
}

// The measure bounds what is drawn: the item is drawn on a canvas 8 pixels larger than its measure in both directions, and no
// pixel beyond the measured width or height has any alpha. Scales 1.0 and 1.5, every style in the normal state.
TEST(widget_renderer_drawing_stays_inside_the_measured_size)
{
    const Fixture fixture = MakeFixture();
    constexpr std::uint32_t kMargin = 8;
    for (const float scale : {1.0f, 1.5f}) {
        for (const Style style : {Style::Text, Style::Glyph, Style::Ring, Style::Area, Style::Mirrored, Style::Fused,
                                  Style::NetArea}) {
            const WidgetItemDraw draw = MakeDraw(style, WidgetItemState::Normal, fixture, scale);
            const ItemMeasure measure = MeasureItem(draw.spec, GetContext().renderer->TextMeasure(), false);
            const std::uint32_t measuredWidth = PixelCount(measure.width, scale);
            const std::uint32_t measuredHeight = PixelCount(measure.height, scale);
            Rendered image;
            CHECK(RenderItem(draw, PaletteFor(Theme::Light), image, kMargin));
            CHECK_EQ(image.width, measuredWidth + kMargin);
            CHECK_EQ(image.height, measuredHeight + kMargin);
            int beyond = 0;
            for (std::uint32_t y = 0; y < image.height; ++y) {
                for (std::uint32_t x = 0; x < image.width; ++x) {
                    if ((x >= measuredWidth || y >= measuredHeight) && Alpha(image, x, y) > 0) {
                        ++beyond;
                    }
                }
            }
            CHECK_EQ(beyond, 0);
        }
    }
}

// An unavailable text stack draws the en dash in dim and the label in label dim: no pixel reaches full strength, and the
// dash leaves ink in the value row of MeasureItem. Both themes.
TEST(widget_renderer_unavailable_text_draws_dim_dash_only)
{
    const Fixture fixture = MakeFixture();
    const WidgetItemDraw draw = MakeDraw(Style::Text, WidgetItemState::Unavailable, fixture, 1.0f);
    const ItemMeasure measure = MeasureItem(draw.spec, GetContext().renderer->TextMeasure(), false);
    const WidgetPart* value = FindPart(measure, WidgetPartKind::Value);
    CHECK(value != nullptr);
    if (value == nullptr) {
        return;
    }
    for (const Theme theme : {Theme::Light, Theme::Dark}) {
        Rendered image;
        CHECK(RenderItem(draw, PaletteFor(theme), image));
        CHECK(MaxAlpha(image) > 0);
        CHECK(MaxAlpha(image) <= kDimMaxAlpha);
        CHECK(InkCountIn(image, value->rect) > 0);
    }
}

// A value with no reading draws the en dash in dim in the normal state, as the contract says: the value row has ink and no
// pixel of it reaches full strength. Text and Glyph items both draw it.
TEST(widget_renderer_empty_value_draws_dim_dash)
{
    const Fixture fixture = MakeFixture();
    for (const Style style : {Style::Text, Style::Glyph}) {
        WidgetItemDraw draw = MakeDraw(style, WidgetItemState::Normal, fixture, 1.0f);
        draw.spec.value = L"";
        const ItemMeasure measure = MeasureItem(draw.spec, GetContext().renderer->TextMeasure(), false);
        const WidgetPart* value = FindPart(measure, WidgetPartKind::Value);
        CHECK(value != nullptr);
        if (value == nullptr) {
            continue;
        }
        Rendered image;
        CHECK(RenderItem(draw, PaletteFor(Theme::Light), image));
        CHECK(InkCountIn(image, value->rect) > 0);
        // The value rect of the text stack spans the whole item band, so it also holds the label (ink at 0.65, alpha 166).
        // Neither the label nor the dash reaches full strength (255).
        const int limit = style == Style::Text ? 175 : kDimMaxAlpha;
        CHECK(MaxAlphaIn(image, value->rect) <= limit);
    }
}

// Warning and critical values draw the palette colors. The bottom middle pixel of the area chart is covered by the fill at
// full strength, so it has the palette color within 8 per channel, in light and dark.
TEST(widget_renderer_warning_and_critical_ink_matches_palette)
{
    const Fixture fixture = MakeFixture();
    for (const Theme theme : {Theme::Light, Theme::Dark}) {
        const TaskbarPalette palette = PaletteFor(theme);
        for (const WidgetItemState state : {WidgetItemState::Warning, WidgetItemState::Critical}) {
            const WidgetItemDraw draw = MakeDraw(Style::Area, state, fixture, 1.0f);
            const ItemMeasure measure = MeasureItem(draw.spec, GetContext().renderer->TextMeasure(), false);
            const WidgetPart* chart = FindPart(measure, WidgetPartKind::Chart);
            CHECK(chart != nullptr);
            if (chart == nullptr) {
                continue;
            }
            const auto& expected = state == WidgetItemState::Warning ? palette.warning : palette.critical;
            Rendered image;
            CHECK(RenderItem(draw, palette, image));
            const auto x = static_cast<std::uint32_t>((chart->rect.left + chart->rect.right) / 2.0f);
            const auto y = static_cast<std::uint32_t>(chart->rect.bottom) - 1;
            // Premultiplied BGRA; the fill is opaque, so the stored channels are the straight color.
            const std::size_t offset = (static_cast<std::size_t>(y) * image.width + x) * 4;
            CHECK_EQ(static_cast<int>(image.pixels[offset + 3]), 255);
            CHECK(std::abs(static_cast<int>(image.pixels[offset + 2]) - static_cast<int>(expected.r)) <= 8);
            CHECK(std::abs(static_cast<int>(image.pixels[offset + 1]) - static_cast<int>(expected.g)) <= 8);
            CHECK(std::abs(static_cast<int>(image.pixels[offset + 0]) - static_cast<int>(expected.b)) <= 8);
        }
    }
}

// An unavailable chart shows its track only: the area, the ring arc, the mirrored bars and axis are not drawn, for the
// single network chart and the fused chart too. The same chart in the normal state has full-strength pixels inside its box.
TEST(widget_renderer_unavailable_charts_draw_track_only)
{
    const Fixture fixture = MakeFixture();
    struct Case {
        Style style;
        WidgetPartKind part;
    };
    const Case cases[] = {
        {Style::Area, WidgetPartKind::Chart},
        {Style::Mirrored, WidgetPartKind::MirroredChart},
        {Style::Ring, WidgetPartKind::Ring},
        {Style::Fused, WidgetPartKind::MirroredChart},
        {Style::NetArea, WidgetPartKind::Chart},
    };
    const TaskbarPalette palette = PaletteFor(Theme::Light);
    for (const Case& test : cases) {
        const WidgetItemDraw normal = MakeDraw(test.style, WidgetItemState::Normal, fixture, 1.0f);
        const WidgetItemDraw unavailable = MakeDraw(test.style, WidgetItemState::Unavailable, fixture, 1.0f);
        const ItemMeasure measure = MeasureItem(normal.spec, GetContext().renderer->TextMeasure(), false);
        const WidgetPart* part = FindPart(measure, test.part);
        CHECK(part != nullptr);
        if (part == nullptr) {
            continue;
        }
        Rendered full;
        Rendered track;
        CHECK(RenderItem(normal, palette, full));
        CHECK(RenderItem(unavailable, palette, track));
        CHECK(MaxAlphaIn(track, part->rect) <= kTrackMaxAlpha);
        CHECK(MaxAlphaIn(full, part->rect) >= kInkAlpha);
    }
}
