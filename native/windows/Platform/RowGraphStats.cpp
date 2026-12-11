#include "RowGraphStats.h"

#include "ChartReadout.h"
#include "DiskSubtitleText.h"
#include "NumberFormat.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vitalis::rowgraph {
namespace {

// VtUnit codes of the row's history member (contracts.md, section 1). Code 0 and the unknown codes read as a plain number.
constexpr int kUnitPercent = 1;
constexpr int kUnitBytes = 2;
constexpr int kUnitBytesPerSecond = 3;
constexpr int kUnitCelsius = 4;
constexpr int kUnitHertz = 5;
constexpr int kUnitWatts = 6;
constexpr int kUnitRpm = 7;
constexpr int kUnitFps = 8;
constexpr int kUnitMilliseconds = 9;
constexpr int kUnitSeconds = 10;

// The degree sign (U+00B0) alone is what the Windows temperature chart writes (TemperaturePanelContent.cpp), and the macOS row
// reads the same. The em dash (U+2014) is the text of a value that is not a number, as FormatChartValue writes it. Both are
// code points, so this file stays ASCII.
const wchar_t kDegreeSign = static_cast<wchar_t>(0x00B0);
const wchar_t kEmDash = static_cast<wchar_t>(0x2014);

// The unit symbols of the readings in this file are literals, the accepted exception of AGENTS.md for language-neutral unit
// symbols. They are "%", " B", " KiB/s", "/s", " W", " rpm", " fps", " ms", " GHz", " MHz", " kHz" and " Hz", and the degree
// sign (kDegreeSign above).

// The wide spacing between the minimum and the average on one stats line. It is spacing, not a separator character.
const wchar_t kStatSpacing[] = L"    ";

// The lowest axis of a byte rate chart: 10 KiB/s, in bytes per second (macOS RowGraphModel.rateAxisFloor).
constexpr double kRateAxisFloorBytes = 10240.0;
// Bytes in one KiB: the scale of the binary byte rate chart, whose values read KiB/s.
constexpr double kBytesPerKibibyte = 1024.0;

// The byte count of a value, clamped to 0 .. 1.8e19 as the macOS wholeBytes rule does.
std::uint64_t WholeBytes(double value)
{
    const double clamped = std::min(std::max(value, 0.0), 1.8e19);
    return static_cast<std::uint64_t>(clamped);
}

// The value with at most `decimals` places and no zeros at the end of the fraction, and no decimal mark when nothing is left:
// "3,5", "3", "1.000" in pt-BR.
std::wstring Trimmed(double value, int decimals, const NumberStyle& style)
{
    std::wstring text = FormatNumber(value, decimals, style);
    if (decimals <= 0 || text.find(style.decimal) == std::wstring::npos) {
        return text;
    }
    while (!text.empty() && text.back() == L'0') {
        text.pop_back();
    }
    if (!text.empty() && text.back() == style.decimal) {
        text.pop_back();
    }
    return text;
}

// A byte rate as the row shows it: bit/s in Bits mode (FormatBitRate), else the binary bytes per second, auto-scaled by the
// size (512 B/s, 25 KiB/s, 1.5 MiB/s), as the macOS automatic rate does.
std::wstring RateText(double bytesPerSecond, ChartRateUnit rateMode, const NumberStyle& style)
{
    if (rateMode == ChartRateUnit::Bits) {
        return FormatBitRate(bytesPerSecond, style);
    }
    return FormatBinaryBytes(WholeBytes(bytesPerSecond), style) + L"/s";
}

// Hertz as GHz with two decimals, else whole MHz, kHz or Hz. A figure moves to the next unit when it rounds to 1000 of its own
// unit, as ChartReadout does for the rates: 999.6 kHz reads 1 MHz and 999.6 Hz reads 1 kHz. The GHz switch sits at 999.5 MHz,
// not at 1 GHz, so the MHz figure never reads 1000 (the core's format_frequency_hz).
std::wstring Frequency(double hertz, const NumberStyle& style)
{
    const double hz = std::max(hertz, 0.0);
    if (std::round(hz / 1e6) >= 1000.0) {
        return FormatNumber(hz / 1e9, 2, style) + L" GHz";
    }
    if (std::round(hz / 1e3) >= 1000.0) {
        return FormatNumber(hz / 1e6, 0, style) + L" MHz";
    }
    if (std::round(hz) >= 1000.0) {
        return FormatNumber(hz / 1e3, 0, style) + L" kHz";
    }
    return FormatNumber(hz, 0, style) + L" Hz";
}

// Seconds as H:MM with the seconds dropped: 2:05 for 7500 (macOS RowValueFormat.duration).
std::wstring Duration(double seconds)
{
    const double clamped = std::min(std::max(seconds, 0.0), 1e9);
    const std::int64_t minutes = static_cast<std::int64_t>(clamped) / 60;
    const std::int64_t rest = minutes % 60;
    return std::to_wstring(minutes / 60) + (rest < 10 ? L":0" : L":") + std::to_wstring(rest);
}

// True when some series has a figure, that is a peak, a minimum or an average that is not NaN.
bool HasFigures(const std::vector<SeriesStats>& stats)
{
    for (const SeriesStats& series : stats) {
        if (!std::isnan(series.peak) || !std::isnan(series.minimum) || !std::isnan(series.average)) {
            return true;
        }
    }
    return false;
}

}  // namespace

std::wstring FormatRowValue(double value, int vtUnit, const NumberStyle& style, ChartRateUnit rateMode)
{
    if (!std::isfinite(value)) {
        return std::wstring(1, kEmDash);
    }
    switch (vtUnit) {
    case kUnitPercent:
        return FormatNumber(value, 0, style) + L"%";
    case kUnitBytes:
        return FormatBinaryBytes(WholeBytes(value), style);
    case kUnitBytesPerSecond:
        return RateText(value, rateMode, style);
    case kUnitCelsius:
        return FormatNumber(value, 0, style) + std::wstring(1, kDegreeSign);
    case kUnitHertz:
        return Frequency(value, style);
    case kUnitWatts:
        return Trimmed(value, 1, style) + L" W";
    case kUnitRpm:
        return FormatNumber(value, 0, style) + L" rpm";
    case kUnitFps:
        return FormatNumber(value, 0, style) + L" fps";
    case kUnitMilliseconds:
        return Trimmed(value, 1, style) + L" ms";
    case kUnitSeconds:
        return Duration(value);
    default:
        return Trimmed(value, 1, style);
    }
}

RowChartPlan PlanRowChart(int vtUnit, std::size_t seriesCount, bool hasDownloadUpload, ChartRateUnit rateMode)
{
    RowChartPlan plan;
    // The order of the rule is the macOS one: a single series is always bars, even with a download or upload role.
    if (seriesCount <= std::size_t{1}) {
        plan.kind = ChartKind::StackedBars;
    } else if (hasDownloadUpload) {
        plan.kind = ChartKind::MirroredBars;
    } else {
        plan.kind = ChartKind::Lines;
    }
    plan.axis = vtUnit == kUnitPercent ? AxisUnit::Percent : AxisUnit::Other;

    switch (vtUnit) {
    case kUnitPercent:
        plan.suffix = L"%";
        plan.decimals = 0;
        break;
    case kUnitBytes:
        plan.suffix = L" B";
        plan.decimals = 0;
        break;
    case kUnitBytesPerSecond:
        if (rateMode == ChartRateUnit::Bits) {
            // Bits mode keeps the stored bytes per second: the readout writes bit/s and ignores the suffix and the decimals.
            plan.axisFloor = kRateAxisFloorBytes;
        } else {
            // Binary mode scales the bytes to KiB/s, the unit of the Windows network chart.
            plan.scale = kBytesPerKibibyte;
            plan.suffix = L" KiB/s";
            plan.decimals = 0;
            plan.axisFloor = kRateAxisFloorBytes / kBytesPerKibibyte;
        }
        break;
    case kUnitCelsius:
        plan.suffix = std::wstring(1, kDegreeSign);
        plan.decimals = 0;
        break;
    case kUnitHertz:
        // The stored hertz are divided by 1e9, so the readout is GHz.
        plan.scale = 1e9;
        plan.suffix = L" GHz";
        plan.decimals = 2;
        break;
    case kUnitWatts:
        plan.suffix = L" W";
        plan.decimals = 1;
        break;
    case kUnitRpm:
        plan.suffix = L" rpm";
        plan.decimals = 0;
        break;
    case kUnitFps:
        plan.suffix = L" fps";
        plan.decimals = 0;
        break;
    case kUnitMilliseconds:
        plan.suffix = L" ms";
        plan.decimals = 1;
        break;
    case kUnitSeconds:
        // No unit: the chart writes the plain number of seconds, as the macOS chart does not format a duration.
        plan.decimals = 0;
        break;
    default:
        plan.decimals = 1;
        break;
    }
    return plan;
}

std::vector<FooterLine> BuildFooterLines(const std::vector<SeriesStats>& stats, int vtUnit, const NumberStyle& style,
                                         ChartRateUnit rateMode, const StatsTexts& texts)
{
    if (!HasFigures(stats)) {
        return {FooterLine{texts.noData, FooterKind::NoData}};
    }
    const bool named = stats.size() > std::size_t{1};
    auto figure = [&](double value) { return FormatRowValue(value, vtUnit, style, rateMode); };

    std::vector<FooterLine> lines;
    for (const SeriesStats& series : stats) {
        // A series without a name gets no name line, so an empty name never adds an empty line before its figures.
        if (named && !series.name.empty()) {
            lines.push_back(FooterLine{series.name, FooterKind::Name});
        }
        lines.push_back(FooterLine{texts.peak + L": " + figure(series.peak), FooterKind::Peak});
        lines.push_back(FooterLine{texts.minimum + L" " + figure(series.minimum) + kStatSpacing + texts.average + L" " +
                                       figure(series.average),
                                   FooterKind::Stats});
    }
    return lines;
}

}  // namespace vitalis::rowgraph
