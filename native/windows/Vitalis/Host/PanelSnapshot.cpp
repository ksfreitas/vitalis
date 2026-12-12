// Offscreen panel renderer (Host/PanelSnapshot.h). The panel is drawn as the window draws it: the content comes from the same
// factory (CreatePanelContent), the frame from the same function (DrawPanelContent), and the size from the same sizing rule
// (PanelSizeForDpi). The target is a WIC bitmap at the DPI of the render, made as the window's HWND target is (at the monitor's
// DPI, so one DIP is dpi / 96 pixels). The history of the chart is a fixed synthetic series with a gap, so the same options
// always give the same bytes.
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "PanelSnapshot.h"

#include "../Panels/ChartView.h"
#include "../Panels/IPanelContent.h"
#include "../Panels/PanelCommon.h"
#include "../Panels/PanelContentFactory.h"
#include "../Panels/PanelWindow.h"
#include "../Panels/RowGraphContent.h"
#include "Platform/CoreJson.h"
#include "Platform/HistoryResult.h"
#include "Platform/NumberFormat.h"
#include "Platform/PanelSizing.h"
#include "Platform/RangeSelection.h"
#include "Platform/Strings.h"
#include "Platform/Tokens.h"

#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <dxgiformat.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace vitalis::snapshot {
namespace {

using Microsoft::WRL::ComPtr;

// The start of the synthetic history: 1 January 2026, 00:00 UTC, in Unix milliseconds.
constexpr std::int64_t kHistoryStartMs = 1767225600000LL;
// The buckets from kGapFirst up to kGapLast (exclusive) are a gap: no reading, as after a pause. They show the gap of a chart.
constexpr std::size_t kGapFirst = 24;
constexpr std::size_t kGapLast = 30;
// Largest fixture file that is read. A built-in fixture is a few kilobytes.
constexpr std::uintmax_t kMaxFixtureBytes = std::uintmax_t{1} << 20;

// One log line on the standard error handle, when the caller redirected it.
void LogLine(const std::string& text)
{
    const HANDLE handle = GetStdHandle(STD_ERROR_HANDLE);
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
        return;
    }
    const std::string line = "render-panel: " + text + "\r\n";
    DWORD written = 0;
    WriteFile(handle, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
}

// The UTF-8 form of a wide text, for the log line.
std::string Utf8(const std::wstring& text)
{
    if (text.empty()) {
        return std::string();
    }
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return std::string();
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), length, out.data(), size, nullptr, nullptr);
    return out;
}

// An HRESULT as hexadecimal text, for the log line.
std::string Hex(HRESULT hr)
{
    char text[16] = {};
    std::snprintf(text, sizeof(text), "0x%08lX", static_cast<unsigned long>(hr));
    return text;
}

// Undoes this thread's COM initialization when this object made it (S_OK or S_FALSE). An apartment that was there already is kept.
class ComScope {
public:
    explicit ComScope(HRESULT hr)
        : owned_(SUCCEEDED(hr))
    {
    }
    ~ComScope()
    {
        if (owned_) {
            CoUninitialize();
        }
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;

private:
    bool owned_;
};

// The panel details of the options: a built-in fixture, or the document of a .json file. Nullopt with the reason in error.
std::optional<PanelData> LoadPanelData(const PanelSnapshotOptions& options, std::string& error)
{
    std::string text;
    if (options.fixtureIsFile) {
        std::error_code ec;
        const std::filesystem::path file(options.fixture);
        const std::uintmax_t size = std::filesystem::file_size(file, ec);
        if (ec || size > kMaxFixtureBytes) {
            error = "the fixture file cannot be read, or it is larger than 1 MiB: " + Utf8(options.fixture);
            return std::nullopt;
        }
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            error = "the fixture file cannot be opened: " + Utf8(options.fixture);
            return std::nullopt;
        }
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    } else {
        const std::string name = options.fixture.empty() ? options.module : detail::NarrowAscii(options.fixture);
        const std::optional<BuiltInFixture> fixture = FindBuiltInFixture(name);
        if (!fixture) {
            error = "unknown built-in fixture: " + name;
            return std::nullopt;
        }
        text = std::string(fixture->json);
    }

    std::optional<PanelData> data = ParsePanelDetails(text);
    if (!data) {
        error = "the fixture is not a vt_panel_details document";
        return std::nullopt;
    }
    if (data->module != options.module) {
        error = "the fixture is for module '" + data->module + "', not for '" + options.module + "'";
        return std::nullopt;
    }
    return data;
}

// The factories of the render. The Direct2D factory is single-threaded: the render runs on this thread only.
struct Factories {
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IWICImagingFactory> wic;
};

bool CreateFactories(Factories& factories, std::string& error)
{
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factories.d2d.GetAddressOf()))) {
        error = "Direct2D is not available";
        return false;
    }
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(factories.dwrite.GetAddressOf())))) {
        error = "DirectWrite is not available";
        return false;
    }
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factories.wic.GetAddressOf())))) {
        error = "the Windows Imaging Component is not available";
        return false;
    }
    return true;
}

// A bitmap of the render, premultiplied as the render target writes it.
ComPtr<IWICBitmap> MakeBitmap(const Factories& factories, UINT width, UINT height, std::string& error)
{
    ComPtr<IWICBitmap> bitmap;
    const HRESULT hr = factories.wic->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad,
                                                   bitmap.GetAddressOf());
    if (FAILED(hr)) {
        error = "the bitmap cannot be created: " + Hex(hr);
        bitmap.Reset();
    }
    return bitmap;
}

// The target of the panel on a bitmap, made as the window makes its HWND target: at the DPI of the monitor, so that the
// window's 340 DIP become dpi / 96 pixels per DIP. A WIC target is a software target.
ComPtr<ID2D1RenderTarget> MakeTarget(const Factories& factories, IWICBitmap* bitmap, unsigned dpi, std::string& error)
{
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    props.dpiX = static_cast<float>(dpi);
    props.dpiY = static_cast<float>(dpi);
    ComPtr<ID2D1RenderTarget> target;
    const HRESULT hr = factories.d2d->CreateWicBitmapRenderTarget(bitmap, props, target.GetAddressOf());
    if (FAILED(hr)) {
        error = "the render target cannot be created: " + Hex(hr);
        target.Reset();
    }
    return target;
}

// Deterministic noise: a linear congruential generator, so the same seed gives the same values on every run.
class Noise {
public:
    explicit Noise(std::uint32_t seed)
        : state_(seed)
    {
    }
    // A value from -1 up to, not including, 1.
    float Next()
    {
        state_ = state_ * 1664525u + 1013904223u;
        return static_cast<float>(state_ >> 8) / static_cast<float>(1u << 23) - 1.0f;
    }

private:
    std::uint32_t state_;
};

// The shape of one series of the synthetic history: a base, a swing of a sine wave, the noise and whether the values are
// percentages (capped at 100).
struct Wave {
    float base;
    float swing;
    float noise;
    double rate;
    double phase;
    bool percent;
};

Wave WaveOf(const std::string& module, std::size_t series)
{
    if (module == "cpu") {
        return series == 0 ? Wave{30.0f, 12.0f, 4.0f, 0.23, 0.0, true} : Wave{8.0f, 4.0f, 2.0f, 0.31, 1.0, true};
    }
    if (module == "mem") {
        return series == 0 ? Wave{60.0f, 3.0f, 1.0f, 0.11, 0.0, true} : Wave{17.0f, 2.0f, 1.0f, 0.17, 2.0, true};
    }
    if (module == "disk") {
        return series == 0 ? Wave{3.0f, 2.0f, 1.5f, 0.29, 0.0, false} : Wave{1.0f, 0.8f, 0.5f, 0.37, 1.0, false};
    }
    if (module == "net") {
        return series == 0 ? Wave{900.0f, 450.0f, 250.0f, 0.4, 0.0, false} : Wave{120.0f, 60.0f, 40.0f, 0.5, 1.0, false};
    }
    if (module == "tmp") {
        return Wave{55.0f, 8.0f, 2.0f, 0.19, 0.0, false};
    }
    // gpu: one series per GPU, each with its own phase.
    return Wave{35.0f + 10.0f * static_cast<float>(series % 3), 25.0f, 10.0f, 0.2, static_cast<double>(series), true};
}

// The number of series of a module's chart, as its content sets them: one per GPU, two for the charts with a pair, one for the
// temperature.
std::size_t SeriesCountOf(const std::string& module, const PanelData& data)
{
    if (module == "gpu") {
        return std::max<std::size_t>(1, data.gpus.size());
    }
    if (module == "tmp") {
        return 1;
    }
    return 2;  // cpu, mem, disk and net
}

// The factor from the values of a chart's unit to the values of its history. The disk and network contents convert the history
// from bytes per second to MiB/s and KiB/s, so their synthetic values are in bytes per second. The other charts use their own
// unit.
float HistoryUnitOf(const std::string& module)
{
    if (module == "disk") {
        return 1048576.0f;  // MiB
    }
    if (module == "net") {
        return 1024.0f;  // KiB
    }
    return 1.0f;
}

// The history of the chart: bars buckets per series, oldest first, with the gap and the peaks of each series.
HistoryResult MakeHistory(const std::string& module, std::size_t series, unsigned rangeIndex, std::size_t bars)
{
    HistoryResult result;
    result.bars = static_cast<std::uint32_t>(bars);
    result.series = static_cast<std::uint32_t>(series);
    result.startWallMs = kHistoryStartMs;
    result.stepMs = kRangeSeconds[rangeIndex] * 1000u / static_cast<std::uint32_t>(bars);

    const float unit = HistoryUnitOf(module);
    const float gap = std::numeric_limits<float>::quiet_NaN();
    result.samples.resize(series);
    result.peaks.assign(series, gap);
    for (std::size_t s = 0; s < series; ++s) {
        const Wave wave = WaveOf(module, s);
        Noise noise(static_cast<std::uint32_t>(s + 1) * 2654435761u);
        float peak = gap;
        result.samples[s].resize(bars);
        for (std::size_t b = 0; b < bars; ++b) {
            const float jitter = noise.Next();
            ChartSample& sample = result.samples[s][b];
            if (b >= kGapFirst && b < kGapLast) {
                sample.avg = gap;
                sample.max = gap;
                continue;
            }
            float avg = wave.base + wave.swing * static_cast<float>(std::sin(static_cast<double>(b) * wave.rate + wave.phase)) +
                        wave.noise * jitter;
            avg = std::max(0.0f, avg);
            float max = avg * 1.1f + 0.5f;
            if (wave.percent) {
                avg = std::min(avg, 100.0f);
                max = std::min(max, 100.0f);
            }
            const float scaledMax = max * unit;
            sample.avg = avg * unit;
            sample.max = scaledMax;
            if (std::isnan(peak) || scaledMax > peak) {
                peak = scaledMax;
            }
        }
        result.peaks[s] = peak;
    }
    return result;
}

// Writes the bitmap as a PNG file. The folder of the file is created when it is missing. The bitmap is opaque, so its
// premultiplied values are the straight ones.
bool WritePng(const Factories& factories, IWICBitmap* bitmap, UINT width, UINT height, const std::wstring& path, std::string& error)
{
    std::error_code ec;
    const std::filesystem::path file(path);
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }

    ComPtr<IWICFormatConverter> converter;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> frameOptions;
    HRESULT hr = factories.wic->CreateFormatConverter(converter.GetAddressOf());
    if (SUCCEEDED(hr)) {
        hr = converter->Initialize(bitmap, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeCustom);
    }
    if (SUCCEEDED(hr)) {
        hr = factories.wic->CreateStream(stream.GetAddressOf());
    }
    if (SUCCEEDED(hr)) {
        hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    }
    if (SUCCEEDED(hr)) {
        hr = factories.wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf());
    }
    if (SUCCEEDED(hr)) {
        hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    }
    if (SUCCEEDED(hr)) {
        hr = encoder->CreateNewFrame(frame.GetAddressOf(), frameOptions.GetAddressOf());
    }
    if (SUCCEEDED(hr)) {
        hr = frame->Initialize(frameOptions.Get());
    }
    if (SUCCEEDED(hr)) {
        hr = frame->SetSize(width, height);
    }
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) {
        hr = frame->SetPixelFormat(&format);
    }
    if (SUCCEEDED(hr)) {
        hr = frame->WriteSource(converter.Get(), nullptr);
    }
    if (SUCCEEDED(hr)) {
        hr = frame->Commit();
    }
    if (SUCCEEDED(hr)) {
        hr = encoder->Commit();
    }
    if (FAILED(hr)) {
        error = "the PNG cannot be written to " + Utf8(path) + ": " + Hex(hr);
        return false;
    }
    return true;
}

// True when index names one of the rows with a history (IPanelContent::HistoryRows, counted from 0). False with the reason in error
// otherwise. The row graph and the highlighted row of the panel both count their rows this way.
bool CheckHistoryRowIndex(const std::vector<RowHit>& rows, std::size_t index, std::string& error)
{
    if (index < rows.size()) {
        return true;
    }
    error = "the fixture has " + std::to_string(rows.size()) + " rows with a history, so row " + std::to_string(index) +
            " does not exist";
    return false;
}

// Renders the panel of data with the options and writes the PNG. Nothing is kept after it returns.
bool RenderPanelPng(const PanelSnapshotOptions& options, const PanelData& data, std::string& error)
{
    Factories factories;
    if (!CreateFactories(factories, error)) {
        return false;
    }
    std::unique_ptr<IPanelContent> content = CreatePanelContent(options.module);
    if (!content) {
        error = "no panel content for module " + options.module;
        return false;
    }
    content->Update(data);
    const unsigned rangeIndex = options.range ? static_cast<unsigned>(*options.range) : static_cast<unsigned>(kDefaultRangeIndex);
    if (options.range) {
        content->AccessibleSelectRange(static_cast<std::size_t>(*options.range));
    }
    content->SetHistory(MakeHistory(options.module, SeriesCountOf(options.module, data), rangeIndex,
                                    vitalis::panel::ChartView::kBars));

    // --highlight-row: the row drawn as the active row, with its highlight and its chart icon. The index is counted among the rows
    // with a history, as --row counts them; the content takes the id of that row.
    if (options.highlightRow) {
        const std::vector<RowHit> rows = content->HistoryRows();
        const std::size_t index = static_cast<std::size_t>(*options.highlightRow);
        if (!CheckHistoryRowIndex(rows, index, error)) {
            return false;
        }
        content->SetHighlightedHistoryRow(rows[index].id);
    }

    // The height comes from a measure with a target, as the window measures (PanelWindow::Relayout). The target of the measure
    // is a single pixel: the measure reads the factories, not the size.
    ComPtr<IWICBitmap> probe = MakeBitmap(factories, 1, 1, error);
    if (!probe) {
        return false;
    }
    ComPtr<ID2D1RenderTarget> probeTarget = MakeTarget(factories, probe.Get(), options.dpi, error);
    if (!probeTarget) {
        return false;
    }
    const float heightDip = content->Measure(static_cast<float>(kPanelWidthDip), probeTarget.Get(), factories.dwrite.Get());
    const PanelSize size = PanelSizeForDpi(heightDip, options.dpi);
    if (size.width < 1 || size.height < 1) {
        error = "the panel has no size to draw";
        return false;
    }

    const UINT width = static_cast<UINT>(size.width);
    const UINT height = static_cast<UINT>(size.height);
    ComPtr<IWICBitmap> bitmap = MakeBitmap(factories, width, height, error);
    if (!bitmap) {
        return false;
    }
    ComPtr<ID2D1RenderTarget> target = MakeTarget(factories, bitmap.Get(), options.dpi, error);
    if (!target) {
        return false;
    }

    const tokens::ThemeColors& theme = options.light ? tokens::kLight : tokens::kDark;
    target->BeginDraw();
    DrawPanelContent(target.Get(), *content, heightDip, theme);
    const HRESULT ended = target->EndDraw();
    // The drawing cache keeps the target and the factories. The snapshot draws once, so they are dropped here.
    vitalis::panel::ReleaseDrawingCache();
    if (FAILED(ended)) {
        error = "the panel cannot be drawn: " + Hex(ended);
        return false;
    }
    return WritePng(factories, bitmap.Get(), width, height, options.outPath, error);
}

// The units of a row's history, as the core codes them (VtUnit, the Unit of catalog.rs): 1 percent, 2 bytes, 3 bytes per second,
// 4 degrees Celsius, 5 hertz, 6 watts, 7 revolutions per minute, 8 frames per second, 9 milliseconds and 10 seconds. Each unit
// has a wave: its base, its swing and whether its values are percentages, capped at 100.
struct RowWave {
    float base;
    float swing;
    bool percent;
};

RowWave RowWaveOf(int vtUnit)
{
    switch (vtUnit) {
    case 1:
        return RowWave{45.0f, 30.0f, true};
    case 2:
        return RowWave{8.0e9f, 2.0e9f, false};
    case 3:
        return RowWave{1572864.0f, 1048576.0f, false};  // 1.5 MiB/s with a swing of 1 MiB/s, in bytes per second
    case 4:
        return RowWave{60.0f, 10.0f, false};
    case 5:
        return RowWave{4.6e9f, 0.4e9f, false};
    case 6:
        return RowWave{60.0f, 20.0f, false};
    case 7:
        return RowWave{1200.0f, 300.0f, false};
    case 8:
        return RowWave{118.0f, 12.0f, false};
    case 9:
        return RowWave{14.0f, 4.0f, false};
    case 10:
        return RowWave{10.0f, 3.0f, false};
    default:
        return RowWave{1.0f, 0.5f, false};
    }
}

// The reply a row chart gets in place of a query: bars buckets per series, a smooth wave per series in the unit of the row (the byte
// rates in bytes per second, as the core stores them), and the stats of the waves. Each series has its own phase, so the lines do
// not lie on each other. The same arguments always give the same values.
HistoryResult MakeRowHistory(int vtUnit, std::size_t series, std::uint32_t rangeSeconds, std::uint32_t bars)
{
    constexpr double kPi = 3.14159265358979323846;
    const RowWave wave = RowWaveOf(vtUnit);
    HistoryResult result;
    result.bars = bars;
    result.series = static_cast<std::uint32_t>(series);
    result.startWallMs = kHistoryStartMs;
    result.stepMs = rangeSeconds * 1000u / bars;
    result.flags = 1;  // the stats are present
    result.samples.resize(series);
    result.peaks.resize(series);
    result.periodMin.resize(series);
    result.periodAvg.resize(series);
    for (std::size_t s = 0; s < series; ++s) {
        const double phase = 0.9 * static_cast<double>(s);
        const float base = wave.base * (1.0f - 0.1f * static_cast<float>(s));
        float peak = 0.0f;
        float minimum = std::numeric_limits<float>::max();
        double sum = 0.0;
        result.samples[s].resize(bars);
        for (std::uint32_t b = 0; b < bars; ++b) {
            // Two cycles across the window.
            const double angle = 4.0 * kPi * static_cast<double>(b) / static_cast<double>(bars) + phase;
            float avg = std::max(0.0f, base + wave.swing * static_cast<float>(std::sin(angle)));
            float max = avg * 1.05f;
            if (wave.percent) {
                avg = std::min(avg, 100.0f);
                max = std::min(max, 100.0f);
            }
            result.samples[s][b] = ChartSample{avg, max};
            peak = std::max(peak, max);
            minimum = std::min(minimum, avg);
            sum += static_cast<double>(avg);
        }
        result.peaks[s] = peak;
        result.periodMin[s] = minimum;
        result.periodAvg[s] = static_cast<float>(sum / static_cast<double>(bars));
    }
    return result;
}

// Renders the floating row chart of the row options.row of the panel of data, with a synthetic history, and writes the PNG. The
// chart is drawn as the window draws it (RowGraphContent::Draw), at the width of the window and the height of its content.
bool RenderRowGraphPng(const PanelSnapshotOptions& options, const PanelData& data, std::string& error)
{
    Factories factories;
    if (!CreateFactories(factories, error)) {
        return false;
    }
    std::unique_ptr<IPanelContent> content = CreatePanelContent(options.module);
    if (!content) {
        error = "no panel content for module " + options.module;
        return false;
    }
    content->Update(data);

    // The rows with a history, in the order of the panel: the numbers rows first (IPanelContent::HistoryRows).
    const std::vector<RowHit> rows = content->HistoryRows();
    const std::size_t index = static_cast<std::size_t>(options.row.value_or(0u));
    if (!CheckHistoryRowIndex(rows, index, error)) {
        return false;
    }
    const RowHit& row = rows[index];

    // The chart opens on the panel's range. Its first request names the range and the bucket count that the reply is made for.
    vitalis::panel::RowGraphContent chart;
    chart.SetHeader(row.title, row.valueText);
    chart.Open(row.history, content->RowChartRateUnit(), content->HistoryRangeIndex());
    const std::optional<PanelHistoryRequest> request = chart.HistoryDue(0);
    if (!request) {
        error = "the row chart asks for no history";
        return false;
    }
    chart.ApplyReply(MakeRowHistory(row.history.unit, row.history.series.size(), request->rangeS, request->bars));
    const float heightDip = chart.Layout(vitalis::panel::kChartWidthDip);

    // The size of the window: its width and the height of its content, in pixels at the DPI of the render (the window's rule).
    const float scale = static_cast<float>(options.dpi) / 96.0f;
    const UINT width = static_cast<UINT>(std::lround(vitalis::panel::kChartWidthDip * scale));
    const UINT height = static_cast<UINT>(std::lround(heightDip * scale));
    if (width == 0u || height == 0u) {
        error = "the row chart has no size to draw";
        return false;
    }

    ComPtr<IWICBitmap> bitmap = MakeBitmap(factories, width, height, error);
    if (!bitmap) {
        return false;
    }
    ComPtr<ID2D1RenderTarget> target = MakeTarget(factories, bitmap.Get(), options.dpi, error);
    if (!target) {
        return false;
    }
    const vitalis::panel::TextStyles styles = vitalis::panel::MakeTextStyles(factories.dwrite.Get());
    if (!styles.Valid()) {
        error = "the text styles of the row chart cannot be created";
        return false;
    }

    const tokens::ThemeColors& theme = options.light ? tokens::kLight : tokens::kDark;
    target->BeginDraw();
    chart.Draw(target.Get(), factories.dwrite.Get(), styles, theme);
    const HRESULT ended = target->EndDraw();
    // The drawing cache keeps the target and the factories. The snapshot draws once, so they are dropped here.
    vitalis::panel::ReleaseDrawingCache();
    if (FAILED(ended)) {
        error = "the row chart cannot be drawn: " + Hex(ended);
        return false;
    }
    return WritePng(factories, bitmap.Get(), width, height, options.outPath, error);
}

}  // namespace

int RunPanelSnapshot(const PanelSnapshotRequest& request)
{
    if (!request.options) {
        LogLine(request.error.empty() ? std::string("the command line is not valid") : request.error);
        return kSnapshotExitUsage;
    }
    const PanelSnapshotOptions& options = *request.options;

    // The language and the number style are fixed before any text is read: the panel module keeps the language of its first read.
    if (!options.language.empty()) {
        SetSystemLanguageOverride(options.language == "en-US" ? kLangEnUs : kLangPtBr);
    }
    std::optional<ScopedNumberStyleOverride> numbers;
    if (!options.locale.empty()) {
        numbers.emplace(options.locale == "en-US" ? EnglishUnitedStatesStyle() : PortugueseBrazilStyle());
    }

    // The WIC factory needs COM on this thread. An apartment that is there already is kept; the WinRT parser accepts it.
    const ComScope com(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));

    std::string error;
    const std::optional<PanelData> data = LoadPanelData(options, error);
    if (!data) {
        LogLine(error);
        return kSnapshotExitFailed;
    }
    const bool rendered = options.rowGraph ? RenderRowGraphPng(options, *data, error) : RenderPanelPng(options, *data, error);
    if (!rendered) {
        LogLine(error);
        return kSnapshotExitFailed;
    }
    const std::string what =
        options.rowGraph ? options.module + " row " + std::to_string(options.row.value_or(0u)) : options.module;
    LogLine("wrote " + Utf8(options.outPath) + " (" + what + ", " + std::to_string(options.dpi) + " DPI)");
    return kSnapshotExitOk;
}

}  // namespace vitalis::snapshot
