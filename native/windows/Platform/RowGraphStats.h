#pragma once
// Text and chart plan of the floating row chart (spec FR-010 to FR-016): the value of a row in its unit, the plan that
// draws a row's history (chart kind, axis, scale and readout), and the stats lines under the
// chart. Port of native/macos/Vitalis/PopoverPanels/RowGraphStats.swift and of the chart rules of RowGraphModel.swift
// (series, chartKind, chartAxisUnit, chartAxisFloor, statsEntries); the macOS tests are native/macos/Tests/RowGraphModelTests.swift.
// Pure: no window, no Direct2D and no Win32, so tests.exe checks it. Every word comes from the caller (StatsTexts, from the
// string table). The unit symbols are literals, the accepted exception of AGENTS.md for language-neutral unit symbols of
// readings. The literals of this file are "%", " B", " KiB/s", "/s", " W", " rpm", " fps", " ms", " GHz", " MHz", " kHz",
// " Hz" and the degree sign.
//
// For the caller:
//   - RowChartPlan maps onto ChartSpec (Vitalis/Panels/ChartView.h): kind, axis, unitSuffix and decimals. Two fields have no
//     ChartSpec field: scale, which the caller divides the stored values by before it gives them to the chart, and axisFloor,
//     which the caller raises the chart's axis maximum to.
//   - A figure of a period without data is NaN (kNoFigure).

#include "ChartGeometry.h"
#include "ChartReadout.h"
#include "NumberFormat.h"

#include <cstddef>
#include <limits>
#include <string>
#include <vector>

namespace vitalis::rowgraph {

// A figure with no data (NaN). The default of every figure of SeriesStats.
inline constexpr double kNoFigure = std::numeric_limits<double>::quiet_NaN();

// The period figures of one series of a row chart, in the unit of the row. A NaN figure is a period without data.
struct SeriesStats {
    std::wstring name;             // the series name; shown only when the chart has several series (the role name)
    double peak = kNoFigure;       // period peak
    double minimum = kNoFigure;    // period minimum
    double average = kNoFigure;    // period average
};

// The words of the stats text, already localized by the caller from the string table (en-US and pt-BR).
struct StatsTexts {
    std::wstring peak;           // the label of the peak line, e.g. "Period peak"; the line reads "<peak>: <value>"
    std::wstring minimum;        // the label of the minimum, e.g. "Minimum"
    std::wstring average;        // the label of the average, e.g. "Average"
    std::wstring noData;         // the one line without figures, e.g. "No data yet"
};

// How a row's history is drawn: the chart kind and axis, the scale of the stored values and the readout of a value.
struct RowChartPlan {
    ChartKind kind = ChartKind::Lines;
    AxisUnit axis = AxisUnit::Other;
    double scale = 1.0;      // divisor of the stored values before they go to the chart; 1 for none
    std::wstring suffix;     // the readout unit with its own space, e.g. L" KiB/s"; empty for none
    int decimals = 0;        // digits after the decimal mark in the readout
    double axisFloor = 0.0;  // lowest axis maximum, in the scaled values; 0 for none
};

// The value of a figure of a row in its unit, with the unit: "53%", "3.20 GHz", "1.5 MiB/s", "12.4 Mbit/s", "2:05". A value
// that is not a number gives the em dash. A unit the table does not know reads as a plain number with one decimal. The rate
// mode chooses the text of a byte rate (VtUnit 3): bit/s in Bits mode, else binary bytes per second, auto-scaled by size.
std::wstring FormatRowValue(double value, int vtUnit, const NumberStyle& style, ChartRateUnit rateMode);

// The plan of a row's chart. seriesCount is the number of series of the row's history; hasDownloadUpload is true when a
// series has the download or the upload role. One series gives stacked bars, download and upload give mirrored bars, and
// other series give lines (a sum of frequencies or of clock classes means nothing, so they never stack). A percent row has
// the fixed axis 0 to 100; every other unit has an automatic axis.
RowChartPlan PlanRowChart(int vtUnit, std::size_t seriesCount, bool hasDownloadUpload, ChartRateUnit rateMode);

// The kind of a footer line. The shell picks the text style of a line by its kind: Peak is the readout style in ink, Stats the
// mono caption, and Name and NoData the caption.
enum class FooterKind { Name, Peak, Stats, NoData };

// One line under the chart: its text, already localized and formatted, and its kind.
struct FooterLine {
    std::wstring text;
    FooterKind kind;
};

// The stats lines under the chart, each with its kind. With several series each non-empty name comes first, as a Name line.
// Then, per series, the Peak line and one Stats line with the minimum and the average, separated by wide spacing. When no
// series has a figure (none, or all NaN) the result is one NoData line, with texts.noData.
std::vector<FooterLine> BuildFooterLines(const std::vector<SeriesStats>& stats, int vtUnit, const NumberStyle& style,
                                         ChartRateUnit rateMode, const StatsTexts& texts);

}  // namespace vitalis::rowgraph
