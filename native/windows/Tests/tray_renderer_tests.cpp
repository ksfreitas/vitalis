// Tests for the tray icon renderer (Platform/TrayRenderer.{h,cpp}; FR-010, FR-011, FR-013, FR-014, US-011).
//
// Structural tests read the pixels and check the design rules. They never read a golden file.
// Golden tests compare every case with a PNG in native/windows/Tests/golden, named <case>_<size>.png.
// The PNG is decoded by WIC to premultiplied BGRA and compared per channel with a tolerance of 2,
// which absorbs the 8-bit rounding of premultiplication and of the PNG round trip.
// A missing golden fails its test. tools\windows\update-golden.ps1 writes the goldens: it runs
// tests.exe --update-golden, which writes the PNGs instead of comparing them.

#include "TestHarness.h"

#include "Platform/PixelMaster.h"
#include "Platform/Tokens.h"
#include "Platform/TrayRenderer.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace vitalis_test {
// Set by TestMain.cpp when tests.exe runs with --update-golden.
extern bool g_updateGoldenMode;
}  // namespace vitalis_test

namespace {

using Microsoft::WRL::ComPtr;
using vitalis::TrayIconSpec;
using vitalis::TrayLayout;
using vitalis::TrayRenderer;
using vitalis::tokens::Rgba;
using Style = TrayIconSpec::Style;

constexpr std::uint32_t kSizes[] = {16, 20, 24, 32, 40, 48};
constexpr int kGoldenTolerance = 2;   // per channel, premultiplied values
constexpr int kColorTolerance = 8;    // straight color of pixels with alpha >= kSolidAlpha
constexpr int kSolidAlpha = 128;
constexpr const wchar_t* kEmDash = L"\u2014";
constexpr const wchar_t* kDownLabel = L"\u2193K";  // network down arrow label, see the network arrow tests
constexpr const wchar_t* kUpLabel = L"\u2191K";    // network up arrow label
constexpr std::array<float, 5> kColumnValues = {0.2f, 0.5f, 0.9f, 0.4f, 0.7f};

TrayRenderer& Renderer()
{
    static TrayRenderer renderer;
    return renderer;
}

// Straight (non-premultiplied) channel value; zero where alpha is zero.
int Straight(int channel, int alpha)
{
    if (alpha == 0) {
        return 0;
    }
    return std::min(255, (channel * 255 + alpha / 2) / alpha);
}

struct Pixel {
    int b;
    int g;
    int r;
    int a;
};

Pixel PixelAt(const std::vector<std::uint8_t>& buffer, std::uint32_t size, std::uint32_t x, std::uint32_t y)
{
    const std::size_t i = (static_cast<std::size_t>(y) * size + x) * 4;
    return Pixel{buffer[i], buffer[i + 1], buffer[i + 2], buffer[i + 3]};
}

// True when the straight color of p is within tolerance of color on every channel.
bool NearColor(const Pixel& p, const Rgba& color, int tolerance)
{
    return std::abs(Straight(p.r, p.a) - color.r) <= tolerance &&
           std::abs(Straight(p.g, p.a) - color.g) <= tolerance &&
           std::abs(Straight(p.b, p.a) - color.b) <= tolerance;
}

double Luma(const Rgba& c)
{
    return (0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b) / 255.0;
}

// Solid pixels (alpha >= kSolidAlpha) inside rows [top, bottom), and how many of them match a color.
struct SolidStats {
    int total = 0;
    int matching = 0;
};

SolidStats Solid(const std::vector<std::uint8_t>& buffer, std::uint32_t size, std::uint32_t top,
                 std::uint32_t bottom, const Rgba& color)
{
    SolidStats stats;
    for (std::uint32_t y = top; y < bottom; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const Pixel p = PixelAt(buffer, size, x, y);
            if (p.a >= kSolidAlpha) {
                ++stats.total;
                if (NearColor(p, color, kColorTolerance)) {
                    ++stats.matching;
                }
            }
        }
    }
    return stats;
}

TrayIconSpec NumberSpec(const wchar_t* label, const wchar_t* text, bool light, std::uint8_t state = 0)
{
    TrayIconSpec spec;
    spec.label = label;
    spec.text = text;
    spec.state = state;
    spec.style = Style::Number;
    spec.lightTaskbar = light;
    return spec;
}

TrayIconSpec BarSpec(const wchar_t* label, float level, bool light, std::uint8_t state = 0)
{
    TrayIconSpec spec;
    spec.label = label;
    spec.state = state;
    spec.style = Style::Bar;
    spec.level = level;
    spec.lightTaskbar = light;
    return spec;
}

TrayIconSpec ColumnsSpec(const wchar_t* label, const std::array<float, 5>& values, bool light)
{
    TrayIconSpec spec;
    spec.label = label;
    spec.style = Style::Columns;
    spec.lightTaskbar = light;
    for (std::size_t i = 0; i < values.size(); ++i) {
        spec.columns[i] = values[i];
    }
    return spec;
}

// One golden case. The spec is 16 px by default; the golden test renders it at every size.
struct GoldenCase {
    const char* name;
    TrayIconSpec spec;
    bool crispOnly;  // crisp cases exist at 16 px only
};

std::vector<GoldenCase> GoldenCases()
{
    TrayIconSpec alertOff = NumberSpec(L"MEM", L"82", true, 1);
    alertOff.alertColor = false;
    TrayIconSpec crisp53 = NumberSpec(L"CPU", L"53", true);
    crisp53.crisp = true;
    TrayIconSpec crisp181 = NumberSpec(L"SSD", L"181", true);
    crisp181.crisp = true;
    return {
        {"number_light_53", NumberSpec(L"CPU", L"53", true), false},
        {"number_dark_53", NumberSpec(L"CPU", L"53", false), false},
        {"number_light_181", NumberSpec(L"SSD", L"181", true), false},
        {"number_light_warn_82", NumberSpec(L"MEM", L"82", true, 1), false},
        {"number_dark_crit_96", NumberSpec(L"CPU", L"96", false, 2), false},
        {"number_light_alert_off_82", alertOff, false},
        {"unavailable_light", NumberSpec(L"GPU", kEmDash, true, 3), false},
        {"bar_light_53", BarSpec(L"CPU", 0.53f, true), false},
        {"bar_dark_53", BarSpec(L"CPU", 0.53f, false), false},
        {"columns_light", ColumnsSpec(L"CPU", kColumnValues, true), false},
        {"columns_dark", ColumnsSpec(L"CPU", kColumnValues, false), false},
        {"crisp_53", crisp53, true},
        {"crisp_181", crisp181, true},
        {"net_down_dark", NumberSpec(kDownLabel, L"21", false), false},
        {"net_up_dark", NumberSpec(kUpLabel, L"21", false), false},
        {"net_down_light", NumberSpec(kDownLabel, L"21", true), false},
        {"net_up_light", NumberSpec(kUpLabel, L"21", true), false},
        {"net_down_446_dark", NumberSpec(kDownLabel, L"446", false), false},
        {"net_up_446_dark", NumberSpec(kUpLabel, L"446", false), false},
    };
}

bool AppliesAt(const GoldenCase& golden, std::uint32_t size)
{
    return !golden.crispOnly || size == 16;
}

// Renders a case at a size; returns false if rendering failed.
bool RenderCase(const TrayIconSpec& base, std::uint32_t size, std::vector<std::uint8_t>& out)
{
    TrayIconSpec spec = base;
    spec.sizePx = size;
    return Renderer().Render(spec, out);
}

// ---------------------------------------------------------------------------
// Golden files
// ---------------------------------------------------------------------------

// The golden directory is native/windows/Tests/golden, found by walking up from the exe
// until a folder holds Tests/TestHarness.h. Returns an empty path if none is found.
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
bool WritePng(const std::filesystem::path& file, std::uint32_t size, const std::vector<std::uint8_t>& premultiplied)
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
        FAILED(frame->Initialize(options.Get())) ||
        FAILED(frame->SetSize(size, size))) {
        return false;
    }
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&format)) ||
        FAILED(frame->WritePixels(size, size * 4, static_cast<UINT>(straight.size()), straight.data())) ||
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

// Renders the case at every size it applies to and compares each result with its golden PNG.
// In update mode the PNG is written instead.
void CheckGolden(const GoldenCase& golden)
{
    const std::filesystem::path dir = GoldenDirectory();
    if (dir.empty()) {
        std::printf("golden directory not found: no Tests\\TestHarness.h above the tests.exe folder\n");
        CHECK(false);
        return;
    }
    for (const std::uint32_t size : kSizes) {
        if (!AppliesAt(golden, size)) {
            continue;
        }
        std::vector<std::uint8_t> actual;
        CHECK(RenderCase(golden.spec, size, actual));
        const std::filesystem::path file = dir / (std::string(golden.name) + "_" + std::to_string(size) + ".png");

        if (vitalis_test::g_updateGoldenMode) {
            if (WritePng(file, size, actual)) {
                std::printf("golden written: %s\n", file.string().c_str());
            } else {
                std::printf("could not write golden: %s\n", file.string().c_str());
                CHECK(false);
            }
            continue;
        }
        if (!std::filesystem::exists(file)) {
            std::printf("golden missing: %s\n  run tools\\windows\\update-golden.ps1 to write it\n",
                        file.string().c_str());
            CHECK(false);
            continue;
        }
        std::vector<std::uint8_t> expected;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        if (!ReadPng(file, expected, width, height) || width != size || height != size ||
            expected.size() != actual.size()) {
            std::printf("golden unreadable or not %u x %u: %s\n", size, size, file.string().c_str());
            CHECK(false);
            continue;
        }
        int mismatches = 0;
        int firstIndex = -1;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            if (std::abs(static_cast<int>(actual[i]) - static_cast<int>(expected[i])) > kGoldenTolerance) {
                if (firstIndex < 0) {
                    firstIndex = static_cast<int>(i);
                }
                ++mismatches;
            }
        }
        if (mismatches > 0) {
            const int pixel = firstIndex / 4;
            std::printf("%s: %d channel values differ by more than %d, first at x=%d y=%d\n",
                        file.string().c_str(), mismatches, kGoldenTolerance,
                        pixel % static_cast<int>(size), pixel / static_cast<int>(size));
        }
        CHECK_EQ(mismatches, 0);
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Golden tests (tests.exe --update-golden runs only these)
// ---------------------------------------------------------------------------

#define TRAY_GOLDEN(id)                                       \
    TEST(tray_renderer_golden_##id)                           \
    {                                                         \
        for (const GoldenCase& golden : GoldenCases()) {      \
            if (std::string(golden.name) == #id) {            \
                CheckGolden(golden);                          \
            }                                                 \
        }                                                     \
    }

TRAY_GOLDEN(number_light_53)
TRAY_GOLDEN(number_dark_53)
TRAY_GOLDEN(number_light_181)
TRAY_GOLDEN(number_light_warn_82)
TRAY_GOLDEN(number_dark_crit_96)
TRAY_GOLDEN(number_light_alert_off_82)
TRAY_GOLDEN(unavailable_light)
TRAY_GOLDEN(bar_light_53)
TRAY_GOLDEN(bar_dark_53)
TRAY_GOLDEN(columns_light)
TRAY_GOLDEN(columns_dark)
TRAY_GOLDEN(crisp_53)
TRAY_GOLDEN(crisp_181)
TRAY_GOLDEN(net_down_dark)
TRAY_GOLDEN(net_up_dark)
TRAY_GOLDEN(net_down_light)
TRAY_GOLDEN(net_up_light)
TRAY_GOLDEN(net_down_446_dark)
TRAY_GOLDEN(net_up_446_dark)

// ---------------------------------------------------------------------------
// Structural tests (independent of the golden files)
// ---------------------------------------------------------------------------

// Every buffer is exactly size x size x 4 bytes, for every style and size up to 256 px.
TEST(tray_renderer_buffer_is_size_squared_times_four)
{
    for (const std::uint32_t size : {16u, 20u, 24u, 32u, 40u, 48u, 256u}) {
        for (const GoldenCase& golden : GoldenCases()) {
            if (!AppliesAt(golden, size)) {
                continue;
            }
            std::vector<std::uint8_t> out;
            CHECK(RenderCase(golden.spec, size, out));
            CHECK_EQ(out.size(), static_cast<std::size_t>(size) * size * 4);
        }
    }
}

// Premultiplied alpha: no channel is larger than alpha, for every pixel of every case.
TEST(tray_renderer_premultiplied_invariant_holds)
{
    int violations = 0;
    for (const std::uint32_t size : kSizes) {
        for (const GoldenCase& golden : GoldenCases()) {
            if (!AppliesAt(golden, size)) {
                continue;
            }
            std::vector<std::uint8_t> out;
            CHECK(RenderCase(golden.spec, size, out));
            for (std::uint32_t y = 0; y < size; ++y) {
                for (std::uint32_t x = 0; x < size; ++x) {
                    const Pixel p = PixelAt(out, size, x, y);
                    if (p.r > p.a || p.g > p.a || p.b > p.a) {
                        ++violations;
                    }
                }
            }
        }
    }
    CHECK_EQ(violations, 0);
}

// The ink comes from the taskbar theme: dark on a light taskbar, light on a dark one.
TEST(tray_renderer_ink_is_dark_on_light_taskbar_and_light_on_dark)
{
    CHECK(Luma(vitalis::tokens::kLight.kTrayInk) < 0.25);
    CHECK(Luma(vitalis::tokens::kDark.kTrayInk) > 0.75);
    for (const std::uint32_t size : {16u, 32u, 48u}) {
        for (const bool light : {true, false}) {
            const Rgba ink = light ? vitalis::tokens::kLight.kTrayInk : vitalis::tokens::kDark.kTrayInk;
            const std::vector<TrayIconSpec> specs = {
                NumberSpec(L"CPU", L"53", light),
                BarSpec(L"CPU", 0.53f, light),
                ColumnsSpec(L"CPU", kColumnValues, light),
            };
            for (const TrayIconSpec& base : specs) {
                std::vector<std::uint8_t> out;
                CHECK(RenderCase(base, size, out));
                const SolidStats stats = Solid(out, size, 0, size, ink);
                CHECK(stats.total > 0);
                CHECK_EQ(stats.total - stats.matching, 0);
            }
        }
    }
}

// The warning color colors the value only: the number area is status-warn, the label stays ink.
TEST(tray_renderer_warning_colors_only_the_value)
{
    const Rgba warn = vitalis::tokens::kLight.kStatusWarn;
    const Rgba ink = vitalis::tokens::kLight.kTrayInk;
    for (const std::uint32_t size : kSizes) {
        const TrayLayout layout = vitalis::ComputeTrayLayout(size, 2, false);
        std::vector<std::uint8_t> out;
        CHECK(RenderCase(NumberSpec(L"MEM", L"82", true, 1), size, out));

        const SolidStats label = Solid(out, size, 0, static_cast<std::uint32_t>(layout.labelBaseline), ink);
        CHECK(label.total > 0);
        CHECK_EQ(label.total - label.matching, 0);

        const SolidStats warnAboveValue =
            Solid(out, size, 0, static_cast<std::uint32_t>(layout.labelBaseline), warn);
        CHECK_EQ(warnAboveValue.matching, 0);

        const SolidStats value = Solid(out, size, static_cast<std::uint32_t>(layout.labelBaseline), size, warn);
        CHECK(value.matching > 0);
        CHECK_EQ(value.total - value.matching, 0);
    }
}

// With alert color off, the value keeps the ink even in a warning state.
TEST(tray_renderer_alert_color_off_keeps_the_ink)
{
    const Rgba warn = vitalis::tokens::kLight.kStatusWarn;
    const Rgba ink = vitalis::tokens::kLight.kTrayInk;
    TrayIconSpec spec = NumberSpec(L"MEM", L"82", true, 1);
    spec.alertColor = false;
    for (const std::uint32_t size : kSizes) {
        std::vector<std::uint8_t> out;
        CHECK(RenderCase(spec, size, out));
        CHECK_EQ(Solid(out, size, 0, size, warn).matching, 0);
        const SolidStats stats = Solid(out, size, 0, size, ink);
        CHECK(stats.total > 0);
        CHECK_EQ(stats.total - stats.matching, 0);
    }
}

// Critical state on the dark taskbar: the value is status-crit (dark theme), the label is light ink.
TEST(tray_renderer_critical_value_uses_dark_theme_status_color)
{
    const Rgba crit = vitalis::tokens::kDark.kStatusCrit;
    const Rgba ink = vitalis::tokens::kDark.kTrayInk;
    for (const std::uint32_t size : kSizes) {
        const TrayLayout layout = vitalis::ComputeTrayLayout(size, 2, false);
        std::vector<std::uint8_t> out;
        CHECK(RenderCase(NumberSpec(L"CPU", L"96", false, 2), size, out));
        const SolidStats value = Solid(out, size, static_cast<std::uint32_t>(layout.labelBaseline), size, crit);
        CHECK(value.matching > 0);
        CHECK_EQ(value.total - value.matching, 0);
        const SolidStats label = Solid(out, size, 0, static_cast<std::uint32_t>(layout.labelBaseline), ink);
        CHECK(label.total > 0);
        CHECK_EQ(label.total - label.matching, 0);
    }
}

// Normal and no-threshold states never use a status color, even with alert color on.
TEST(tray_renderer_normal_and_no_threshold_states_use_ink)
{
    for (const bool light : {true, false}) {
        const vitalis::tokens::ThemeColors& theme = light ? vitalis::tokens::kLight : vitalis::tokens::kDark;
        for (const std::uint8_t state : {std::uint8_t{0}, std::uint8_t{4}}) {
            std::vector<std::uint8_t> out;
            CHECK(RenderCase(NumberSpec(L"CPU", L"53", light, state), 24, out));
            CHECK_EQ(Solid(out, 24, 0, 24, theme.kStatusWarn).matching, 0);
            CHECK_EQ(Solid(out, 24, 0, 24, theme.kStatusCrit).matching, 0);
        }
    }
}

// The bar fill takes the state color; the track and label stay ink.
TEST(tray_renderer_bar_fill_takes_the_state_color)
{
    const Rgba warn = vitalis::tokens::kLight.kStatusWarn;
    for (const std::uint32_t size : {16u, 32u}) {
        const TrayLayout layout = vitalis::ComputeTrayLayout(size, 2, false);
        std::vector<std::uint8_t> out;
        CHECK(RenderCase(BarSpec(L"MEM", 0.82f, true, 1), size, out));
        const auto fillTop = static_cast<std::uint32_t>(layout.valueBaseline - layout.barThickness);
        const SolidStats fill = Solid(out, size, fillTop, static_cast<std::uint32_t>(layout.valueBaseline), warn);
        CHECK(fill.matching > 0);
        CHECK_EQ(Solid(out, size, 0, fillTop, warn).matching, 0);
    }
}

// Unavailable draws an em dash in ink at reduced contrast: its alpha stays below full ink and
// no status color appears, even with alert color on.
TEST(tray_renderer_unavailable_draws_dash_in_reduced_ink)
{
    const Rgba ink = vitalis::tokens::kLight.kTrayInk;
    for (const std::uint32_t size : {16u, 32u}) {
        const TrayLayout layout = vitalis::ComputeTrayLayout(size, 1, false);
        std::vector<std::uint8_t> out;
        CHECK(RenderCase(NumberSpec(L"GPU", kEmDash, true, 3), size, out));
        int maxAlpha = 0;
        int colorMismatches = 0;
        for (std::uint32_t y = static_cast<std::uint32_t>(layout.labelBaseline); y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                const Pixel p = PixelAt(out, size, x, y);
                maxAlpha = std::max(maxAlpha, p.a);
                if (p.a >= 64 && !NearColor(p, ink, kColorTolerance)) {
                    ++colorMismatches;
                }
            }
        }
        CHECK(maxAlpha > 0);
        CHECK(maxAlpha <= 140);  // half of 255, with rounding
        CHECK_EQ(colorMismatches, 0);
        CHECK_EQ(Solid(out, size, 0, size, vitalis::tokens::kLight.kStatusWarn).matching, 0);
        CHECK_EQ(Solid(out, size, 0, size, vitalis::tokens::kLight.kStatusCrit).matching, 0);
    }
}

// Crisp 16 px, two digits: the number rows (kNumberTop to the bottom) are exactly the PixelMaster bytes.
TEST(tray_renderer_crisp_two_digits_match_pixel_master_in_number_rows)
{
    namespace pm = vitalis::pixelmaster;
    TrayIconSpec spec = NumberSpec(L"CPU", L"53", true);
    spec.crisp = true;
    std::vector<std::uint8_t> out;
    CHECK(RenderCase(spec, 16, out));

    std::vector<pm::BGRA> expected(16 * 16, pm::BGRA{0, 0, 0, 0});
    const std::uint32_t ink = 0xFF000000u | (0x11u << 16) | (0x14u << 8) | 0x18u;
    const pm::Origin origin = pm::NumberOrigin("53");
    pm::DrawDigits(expected.data(), 16, origin.x, origin.y, "53", ink);

    int mismatches = 0;
    for (int y = pm::kNumberTop; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * 16 + x) * 4;
            const pm::BGRA& e = expected[static_cast<std::size_t>(y * 16 + x)];
            if (out[i] != e.b || out[i + 1] != e.g || out[i + 2] != e.r || out[i + 3] != e.a) {
                ++mismatches;
            }
        }
    }
    CHECK_EQ(mismatches, 0);

    // The label still draws in the band above the digits.
    const SolidStats label = Solid(out, 16, 0, pm::kNumberTop, vitalis::tokens::kLight.kTrayInk);
    CHECK(label.total > 0);
}

// Crisp mode with three digits, and crisp mode at any size other than 16, draw the vector icon.
TEST(tray_renderer_crisp_three_digits_fall_back_to_vector)
{
    TrayIconSpec threeDigits = NumberSpec(L"SSD", L"181", true);
    TrayIconSpec threeDigitsCrisp = threeDigits;
    threeDigitsCrisp.crisp = true;
    std::vector<std::uint8_t> vector16;
    std::vector<std::uint8_t> crisp16;
    CHECK(RenderCase(threeDigits, 16, vector16));
    CHECK(RenderCase(threeDigitsCrisp, 16, crisp16));
    CHECK(vector16 == crisp16);

    TrayIconSpec twoDigitsCrisp = NumberSpec(L"CPU", L"53", true);
    twoDigitsCrisp.crisp = true;
    TrayIconSpec twoDigits = NumberSpec(L"CPU", L"53", true);
    std::vector<std::uint8_t> vector20;
    std::vector<std::uint8_t> crisp20;
    CHECK(RenderCase(twoDigits, 20, vector20));
    CHECK(RenderCase(twoDigitsCrisp, 20, crisp20));
    CHECK(vector20 == crisp20);
}

// Number font size: 64% of the icon height (56% with three digits), within 1 px at every size.
TEST(tray_renderer_number_height_scales_with_size)
{
    for (const std::uint32_t size : kSizes) {
        const TrayLayout two = vitalis::ComputeTrayLayout(size, 2, false);
        const TrayLayout three = vitalis::ComputeTrayLayout(size, 3, false);
        const float expectTwo = 0.64f * static_cast<float>(size);
        const float expectThree = 0.56f * static_cast<float>(size);
        CHECK(std::abs(two.numberFontPx - expectTwo) <= 1.0f);
        CHECK(std::abs(three.numberFontPx - expectThree) <= 1.0f);
        // Whole-pixel baselines: the value sits 6% above the bottom edge, at least 1 px.
        CHECK(two.valueBaseline < static_cast<int>(size));
        CHECK(two.valueBaseline >= static_cast<int>(size) - std::max(1, static_cast<int>(0.06f * size + 0.5f)));
    }
}

// Same input, same pixels.
TEST(tray_renderer_render_is_deterministic)
{
    for (const std::uint32_t size : {16u, 48u}) {
        for (const GoldenCase& golden : GoldenCases()) {
            if (!AppliesAt(golden, size)) {
                continue;
            }
            std::vector<std::uint8_t> first;
            std::vector<std::uint8_t> second;
            CHECK(RenderCase(golden.spec, size, first));
            CHECK(RenderCase(golden.spec, size, second));
            CHECK(first == second);
        }
    }
}

// Nothing is drawn in the bottom margin (6% of the height): only antialiasing overshoot of round
// digits may reach its last row, at low alpha.
TEST(tray_renderer_keeps_the_bottom_margin_empty)
{
    int violations = 0;
    for (const std::uint32_t size : kSizes) {
        for (const GoldenCase& golden : GoldenCases()) {
            if (!AppliesAt(golden, size)) {
                continue;
            }
            std::vector<std::uint8_t> out;
            CHECK(RenderCase(golden.spec, size, out));
            for (std::uint32_t x = 0; x < size; ++x) {
                if (PixelAt(out, size, x, size - 1).a > 64) {
                    ++violations;
                }
            }
        }
    }
    CHECK_EQ(violations, 0);
}

// The bar fill is the track width times the level, in whole pixels.
TEST(tray_renderer_bar_fill_width_follows_level)
{
    for (const std::uint32_t size : {16u, 32u, 48u}) {
        const TrayLayout layout = vitalis::ComputeTrayLayout(size, 2, false);
        const int trackWidth = static_cast<int>(size) - 2 * layout.inset;
        const int fillWidth = static_cast<int>(0.53f * static_cast<float>(trackWidth) + 0.5f);
        std::vector<std::uint8_t> out;
        CHECK(RenderCase(BarSpec(L"CPU", 0.53f, true), size, out));
        const auto top = static_cast<std::uint32_t>(layout.valueBaseline - layout.barThickness);
        const auto bottom = static_cast<std::uint32_t>(layout.valueBaseline);
        int fullCoverage = 0;
        for (std::uint32_t y = top; y < bottom; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                if (PixelAt(out, size, x, y).a == 255) {
                    ++fullCoverage;
                }
            }
        }
        const int rows = static_cast<int>(bottom - top);
        CHECK(std::abs(fullCoverage - fillWidth * rows) <= rows);
        CHECK(fullCoverage > 0);
    }
}

// CreateIcon returns an icon of the requested size and the caller destroys it.
TEST(tray_renderer_create_icon_has_requested_size)
{
    for (const std::uint32_t size : {16u, 48u}) {
        TrayIconSpec spec = NumberSpec(L"CPU", L"53", true);
        spec.sizePx = size;
        HICON icon = Renderer().CreateIcon(spec);
        CHECK(icon != nullptr);
        if (icon == nullptr) {
            continue;
        }
        ICONINFO info{};
        CHECK(GetIconInfo(icon, &info) != FALSE);
        BITMAP bitmap{};
        CHECK(GetObjectW(info.hbmColor, sizeof(bitmap), &bitmap) != 0);
        CHECK_EQ(bitmap.bmWidth, static_cast<LONG>(size));
        CHECK_EQ(bitmap.bmHeight, static_cast<LONG>(size));
        CHECK_EQ(bitmap.bmBitsPixel, 32);
        DeleteObject(info.hbmColor);
        DeleteObject(info.hbmMask);
        DestroyIcon(icon);
    }
}

// ---------------------------------------------------------------------------
// Network arrows: labels U+2193 K (down) and U+2191 K (up). The arrow is drawn as geometry, so the
// tests read its shape from the pixels. ArrowShape mirrors the nominal geometry of DrawArrowLabel in
// Platform/TrayRenderer.cpp: height 30% of the size (at least 5 px at 16 px, 6 px above), stem
// max(1, size / 16) wide, head 30% of the size wide (one pixel more when its parity differs from the
// stem's) and half the arrow high. The head is stepped whole-pixel rows, not a triangle: row i from the
// apex is stemWidth + 2 * k_i wide, with k_i growing linearly from 0 to half the extra width at the base.
// ---------------------------------------------------------------------------

namespace {

constexpr std::uint32_t kArrowSizes[] = {16, 20, 24, 32};
constexpr int kInkAlpha = 128;  // a pixel counts as ink from this alpha on

struct ArrowShape {
    int height = 0;      // rows, ending on the label baseline
    int headWidth = 0;   // columns at the head base, same parity as stemWidth
    int headHeight = 0;  // rows of the head, from its base to the apex
    int stemWidth = 0;   // columns of the stem
};

ArrowShape NominalArrow(std::uint32_t size)
{
    const float sizeF = static_cast<float>(size);
    ArrowShape shape;
    shape.height = std::max(size <= 16 ? 5 : 6, static_cast<int>(std::lround(0.30f * sizeF)));
    shape.stemWidth = std::max(1, static_cast<int>(std::lround(sizeF / 16.0f)));
    shape.headWidth = static_cast<int>(std::lround(0.30f * sizeF));
    if ((shape.headWidth - shape.stemWidth) % 2 != 0) {
        ++shape.headWidth;  // the head is symmetric around the stem
    }
    shape.headHeight = std::max(2, static_cast<int>(std::lround(0.5f * static_cast<float>(shape.height))));
    return shape;
}

// Width of head row `row`, counted from the apex (row 0 is the apex row, headHeight - 1 the base row).
int HeadRowWidth(const ArrowShape& shape, int row)
{
    const int extra = (shape.headWidth - shape.stemWidth) / 2;  // columns added on each side at the base
    const int steps = std::max(1, shape.headHeight - 1);       // guards the division when the head is one row
    const int k = (2 * row * extra + steps) / (2 * steps);     // round half up, in integers
    return shape.stemWidth + 2 * k;
}

// Opaque pixels the arrow must show: half of its nominal area, the stem rows plus the stepped head rows.
int RequiredArrowInk(const ArrowShape& shape)
{
    int nominal = shape.stemWidth * (shape.height - shape.headHeight);
    for (int row = 0; row < shape.headHeight; ++row) {
        nominal += HeadRowWidth(shape, row);
    }
    return nominal / 2;
}

// Rows [y0, y1) and columns [x0, x1) of the label band where the arrow sits. The columns stop
// before the unit letter, which starts right of the center.
struct Box {
    int x0;
    int x1;
    int y0;
    int y1;
};

Box ArrowBox(std::uint32_t size, const TrayLayout& layout)
{
    return Box{0, static_cast<int>(size / 2) + 1, 0, layout.labelBaseline};
}

// Pixels inside box with alpha of at least minAlpha.
int CountInk(const std::vector<std::uint8_t>& buffer, std::uint32_t size, const Box& box, int minAlpha)
{
    int count = 0;
    for (int y = box.y0; y < box.y1; ++y) {
        for (int x = box.x0; x < box.x1; ++x) {
            const Pixel p = PixelAt(buffer, size, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (p.a >= minAlpha) {
                ++count;
            }
        }
    }
    return count;
}

// Alpha sum of each row inside box, indexed by row; rows outside box stay 0.
std::vector<int> RowMass(const std::vector<std::uint8_t>& buffer, std::uint32_t size, const Box& box)
{
    std::vector<int> mass(size, 0);
    for (int y = box.y0; y < box.y1; ++y) {
        for (int x = box.x0; x < box.x1; ++x) {
            const Pixel p = PixelAt(buffer, size, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            mass[static_cast<std::size_t>(y)] += p.a;
        }
    }
    return mass;
}

// First and last row of box with any ink (alpha above zero); both stay -1 when there is none.
void InkRows(const std::vector<int>& mass, const Box& box, int& first, int& last)
{
    first = -1;
    last = -1;
    for (int y = box.y0; y < box.y1; ++y) {
        if (mass[static_cast<std::size_t>(y)] > 0) {
            if (first < 0) {
                first = y;
            }
            last = y;
        }
    }
}

}  // namespace

// The arrow shows enough solid pixels at 16, 20, 24 and 32 px, for both directions.
TEST(tray_renderer_network_arrows_have_ink_in_the_arrow_area)
{
    for (const std::uint32_t size : kArrowSizes) {
        const TrayLayout layout = vitalis::ComputeTrayLayout(size, 2, false);
        const ArrowShape shape = NominalArrow(size);
        for (const bool down : {true, false}) {
            std::vector<std::uint8_t> out;
            CHECK(RenderCase(NumberSpec(down ? kDownLabel : kUpLabel, down ? L"21" : L"446", true), size, out));
            CHECK(CountInk(out, size, ArrowBox(size, layout), kInkAlpha) >= RequiredArrowInk(shape));
        }
    }
}

// The head is the wide end: a down arrow has more ink below the middle of its extent, an up arrow
// more ink above it. Rows that hold the middle row itself count for neither side.
TEST(tray_renderer_network_arrow_points_the_right_way)
{
    for (const std::uint32_t size : kArrowSizes) {
        const TrayLayout layout = vitalis::ComputeTrayLayout(size, 2, false);
        const Box box = ArrowBox(size, layout);
        for (const bool down : {true, false}) {
            std::vector<std::uint8_t> out;
            CHECK(RenderCase(NumberSpec(down ? kDownLabel : kUpLabel, down ? L"21" : L"446", true), size, out));
            const std::vector<int> mass = RowMass(out, size, box);
            int first = -1;
            int last = -1;
            InkRows(mass, box, first, last);
            CHECK(first >= 0);
            if (first < 0) {
                continue;
            }
            int upper = 0;
            int lower = 0;
            for (int y = first; y <= last; ++y) {
                const int twice = 2 * y;
                if (twice < first + last) {
                    upper += mass[static_cast<std::size_t>(y)];
                } else if (twice > first + last) {
                    lower += mass[static_cast<std::size_t>(y)];
                }
            }
            CHECK(down ? lower > upper : upper > lower);
        }
    }
}

// The stem sits on whole pixels: the arrow's end row, the stem top of a down arrow or the stem bottom
// of an up arrow, holds exactly stemWidth pixels and every one of them is solid.
TEST(tray_renderer_network_arrow_stem_is_whole_pixels)
{
    for (const std::uint32_t size : kArrowSizes) {
        const TrayLayout layout = vitalis::ComputeTrayLayout(size, 2, false);
        const ArrowShape shape = NominalArrow(size);
        const Box box = ArrowBox(size, layout);
        for (const bool down : {true, false}) {
            std::vector<std::uint8_t> out;
            CHECK(RenderCase(NumberSpec(down ? kDownLabel : kUpLabel, down ? L"21" : L"446", true), size, out));
            int first = -1;
            int last = -1;
            InkRows(RowMass(out, size, box), box, first, last);
            CHECK(first >= 0);
            if (first < 0) {
                continue;
            }
            const int row = down ? first : last;
            int inkPixels = 0;
            int solidPixels = 0;
            for (int x = box.x0; x < box.x1; ++x) {
                const Pixel p = PixelAt(out, size, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(row));
                if (p.a > 0) {
                    ++inkPixels;
                    if (p.a == 255) {
                        ++solidPixels;
                    }
                }
            }
            CHECK_EQ(inkPixels, shape.stemWidth);
            CHECK_EQ(solidPixels, shape.stemWidth);
        }
    }
}

// The arrow is drawn on whole pixels: every pixel of its area is either empty or solid, with no
// antialiased edge, at 16, 20, 24 and 32 px in both directions. At 16 px the down arrow matches the
// 5 x 5 pattern exactly, and the up arrow is its vertical mirror.
TEST(tray_renderer_network_arrow_is_not_antialiased)
{
    for (const std::uint32_t size : kArrowSizes) {
        const TrayLayout layout = vitalis::ComputeTrayLayout(size, 2, false);
        const Box box = ArrowBox(size, layout);
        for (const bool down : {true, false}) {
            std::vector<std::uint8_t> out;
            CHECK(RenderCase(NumberSpec(down ? kDownLabel : kUpLabel, down ? L"21" : L"446", true), size, out));
            int partial = 0;
            for (int y = box.y0; y < box.y1; ++y) {
                for (int x = box.x0; x < box.x1; ++x) {
                    const int alpha =
                        PixelAt(out, size, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)).a;
                    if (alpha != 0 && alpha != 255) {
                        ++partial;
                    }
                }
            }
            CHECK_EQ(partial, 0);
        }
    }

    // 16 px pattern, row by row from the top of the arrow's ink: '#' is solid, '.' is empty.
    const TrayLayout layout = vitalis::ComputeTrayLayout(16, 2, false);
    const Box box = ArrowBox(16, layout);
    const std::array<const char*, 5> downPattern = {"..#..", "..#..", "#####", ".###.", "..#.."};
    const std::array<const char*, 5> upPattern = {"..#..", ".###.", "#####", "..#..", "..#.."};
    for (const bool down : {true, false}) {
        std::vector<std::uint8_t> out;
        CHECK(RenderCase(NumberSpec(down ? kDownLabel : kUpLabel, down ? L"21" : L"446", true), 16, out));
        int x0 = box.x1;
        int x1 = box.x0;
        int y0 = box.y1;
        int y1 = box.y0;
        for (int y = box.y0; y < box.y1; ++y) {
            for (int x = box.x0; x < box.x1; ++x) {
                if (PixelAt(out, 16, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)).a > 0) {
                    x0 = std::min(x0, x);
                    x1 = std::max(x1, x + 1);
                    y0 = std::min(y0, y);
                    y1 = std::max(y1, y + 1);
                }
            }
        }
        CHECK_EQ(x1 - x0, 5);
        CHECK_EQ(y1 - y0, 5);
        if (x1 - x0 != 5 || y1 - y0 != 5) {
            continue;
        }
        const std::array<const char*, 5>& pattern = down ? downPattern : upPattern;
        int mismatches = 0;
        for (int r = 0; r < 5; ++r) {
            for (int c = 0; c < 5; ++c) {
                const int alpha = PixelAt(out, 16, static_cast<std::uint32_t>(x0 + c),
                                          static_cast<std::uint32_t>(y0 + r)).a;
                const bool ink = pattern[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] == '#';
                if (alpha != (ink ? 255 : 0)) {
                    ++mismatches;
                }
            }
        }
        CHECK_EQ(mismatches, 0);
    }
}

// The arrow stays in the label band. Below the label baseline the icon is the same with and without
// the label; in crisp mode that holds below the pixel master's number rows, which are the baseline
// there too. The arrow adds ink inside the band, crisp mode included.
TEST(tray_renderer_network_arrow_stays_in_the_label_band)
{
    for (const std::uint32_t size : kArrowSizes) {
        for (const bool crisp : {false, true}) {
            if (crisp && size != 16) {
                continue;  // crisp digits exist at 16 px only
            }
            const TrayLayout layout = vitalis::ComputeTrayLayout(size, 2, crisp);
            for (const bool down : {true, false}) {
                TrayIconSpec withLabel = NumberSpec(down ? kDownLabel : kUpLabel, L"21", true);
                withLabel.crisp = crisp;
                TrayIconSpec without = withLabel;
                without.label.clear();
                std::vector<std::uint8_t> labelled;
                std::vector<std::uint8_t> bare;
                CHECK(RenderCase(withLabel, size, labelled));
                CHECK(RenderCase(without, size, bare));

                int differences = 0;
                for (std::uint32_t y = static_cast<std::uint32_t>(layout.labelBaseline); y < size; ++y) {
                    for (std::uint32_t x = 0; x < size; ++x) {
                        const std::size_t i = (static_cast<std::size_t>(y) * size + x) * 4;
                        for (std::size_t c = 0; c < 4; ++c) {
                            if (labelled[i + c] != bare[i + c]) {
                                ++differences;
                            }
                        }
                    }
                }
                CHECK_EQ(differences, 0);

                const Box box = ArrowBox(size, layout);
                CHECK(CountInk(labelled, size, box, kInkAlpha) > CountInk(bare, size, box, kInkAlpha));
            }
        }
    }
}
