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

// The separator between the parts of a Wi-Fi link row: a middle dot (U+00B7) with a space on each side.
const wchar_t kLinkSeparator[] = L" \x00B7 ";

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

std::string DiskUsedText(const PanelDisk& disk, const NumberStyle& style)
{
    const float value = disk.usedPct ? static_cast<float>(*disk.usedPct) : std::numeric_limits<float>::quiet_NaN();
    return ToUtf8(FormatChartValue(value, 0, style, L"%"));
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

std::string WifiStandardKey(const std::string& code)
{
    if (code == "legacy" || code == "wifi4" || code == "wifi5" || code == "wifi6" || code == "wifi6e" || code == "wifi7") {
        return "panel.net.wifi.standard." + code;
    }
    return {};
}

std::string WifiBandKey(const std::string& code)
{
    if (code == "2.4") {
        return "panel.net.wifi.band.ghz_2_4";
    }
    if (code == "5") {
        return "panel.net.wifi.band.ghz_5";
    }
    if (code == "6") {
        return "panel.net.wifi.band.ghz_6";
    }
    return {};
}

std::string LinkRowKey(const PanelLink& link)
{
    if (link.kind == "ethernet") {
        return link.speedText.empty() ? std::string() : std::string("link_speed");
    }
    if (link.kind == "wifi") {
        const bool known = !WifiStandardKey(link.standard).empty() || !WifiBandKey(link.band).empty() || link.channel.has_value();
        return known ? std::string("link_wifi") : std::string();
    }
    return {};
}

std::string LinkRowText(const PanelLink& link, const LinkWords& words)
{
    if (link.kind == "ethernet") {
        return link.speedText;
    }
    if (link.kind != "wifi") {
        return {};
    }
    std::wstring text;
    const auto append = [&text](const std::wstring& part) {
        if (part.empty()) {
            return;
        }
        if (!text.empty()) {
            text += kLinkSeparator;
        }
        text += part;
    };
    append(words.standard);
    append(words.band);
    if (link.channel.has_value()) {
        append(FillPlaceholder(words.channelFormat, std::to_wstring(*link.channel)));
    }
    return ToUtf8(text);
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

std::vector<std::string> NetworkNumberKeys()
{
    return {"down", "up", "latency", "link_speed", "link_wifi"};
}

std::string NetworkHeroText(const PanelData& data)
{
    const PanelText* total = FindNumber(data, "total");
    if (total != nullptr && !total->text.empty()) {
        return total->text;
    }
    return data.hero.text;
}

bool NetworkRatesAreBits(const PanelData& data)
{
    const PanelText* total = FindNumber(data, "total");
    const PanelText* down = FindNumber(data, "down");
    std::string rate;
    if (total != nullptr && !total->text.empty()) {
        rate = total->text;
    } else if (down != nullptr) {
        rate = down->text;
    }
    // The core writes a bit/s rate with the bit/s unit at the end, e.g. "850 kbit/s"; a byte rate ends with "B/s".
    constexpr std::string_view kBitSuffix = "bit/s";
    return rate.size() >= kBitSuffix.size() && rate.compare(rate.size() - kBitSuffix.size(), kBitSuffix.size(), kBitSuffix) == 0;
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
    for (float& minimum : history.periodMin) {
        minimum *= factor;
    }
    for (float& average : history.periodAvg) {
        average *= factor;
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
