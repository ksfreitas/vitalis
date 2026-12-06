#include "PanelDetailViews.h"

#include "ChartReadout.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cmath>
#include <limits>
#include <utility>

namespace vitalis {
namespace {

// The string key of the connection code "unknown" and of any code the table does not know.
constexpr char kUnknownConnectionKey[] = "panel.net.connection.unknown";

// The text of a number entry with the given key, or nullptr when the data has none.
const PanelText* FindNumber(const PanelData& data, const char* key)
{
    for (const PanelText& entry : data.numbers) {
        if (entry.key == key) {
            return &entry;
        }
    }
    return nullptr;
}

}  // namespace

std::string DiskSeriesKey(const std::string& volumeId, std::string_view metric)
{
    if (volumeId.empty()) {
        return {};
    }
    return "disk." + volumeId + "." + std::string(metric);
}

std::string DiskVolumeId(const PanelDisk& disk)
{
    return disk.id.empty() ? disk.volumeId : disk.id;
}

std::vector<MirroredSeries> DiskChartSeries(const std::string& volumeId)
{
    if (volumeId.empty()) {
        return {};
    }
    return {MirroredSeries{DiskSeriesKey(volumeId, "read"), 4}, MirroredSeries{DiskSeriesKey(volumeId, "write"), 1}};
}

std::vector<MirroredSeries> NetworkChartSeries()
{
    return {MirroredSeries{"net.rx", 0}, MirroredSeries{"net.tx", 1}};
}

std::size_t SelectedDiskIndex(const std::vector<PanelDisk>& disks, const std::string& selectedId)
{
    if (disks.empty()) {
        return kNoDisk;
    }
    for (std::size_t i = 0; i < disks.size(); ++i) {
        if (disks[i].id == selectedId) {
            return i;
        }
    }
    return 0;
}

std::string DiskUsedText(const PanelDisk& disk, wchar_t decimalSeparator)
{
    const float value = disk.usedPct ? static_cast<float>(*disk.usedPct) : std::numeric_limits<float>::quiet_NaN();
    return ToUtf8(FormatChartValue(value, 0, decimalSeparator, L"%"));
}

std::wstring FillPlaceholder(const std::wstring& format, const std::wstring& value)
{
    const std::wstring token = L"{0}";
    const std::size_t at = format.find(token);
    if (at == std::wstring::npos) {
        return format;
    }
    std::wstring out = format;
    out.replace(at, token.size(), value);
    return out;
}

std::string ConnectionKey(const std::string& code)
{
    if (code == "wifi" || code == "ethernet" || code == "cellular" || code == "other") {
        return "net.connection." + code;
    }
    return kUnknownConnectionKey;
}

std::optional<DayTotals> DayTotalsOf(const PanelData& data)
{
    const PanelText* received = FindNumber(data, "today_down");
    const PanelText* sent = FindNumber(data, "today_up");
    if (received == nullptr || sent == nullptr) {
        return std::nullopt;
    }
    return DayTotals{received->text, sent->text};
}

bool HasLatencyLine(const PanelData& data)
{
    const PanelText* latency = FindNumber(data, "latency");
    return latency != nullptr && !latency->text.empty();
}

void ScaleHistory(HistoryResult& history, float factor)
{
    for (std::vector<ChartSample>& series : history.samples) {
        for (ChartSample& sample : series) {
            sample.avg *= factor;
            sample.max *= factor;
        }
    }
    for (float& peak : history.peaks) {
        peak *= factor;
    }
}

std::string ToUtf8(std::wstring_view text)
{
    if (text.empty() || text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, text.data(), length, out.data(), size, nullptr, nullptr) <= 0) {
        return {};
    }
    return out;
}

}  // namespace vitalis
