#pragma once
// Pure rules of the Disk and Network panel layouts (design ModuleDetails): the history keys of a disk, the mirrored
// chart series of the disk and network charts, the selection of a disk, the used-percentage text, the day totals, the
// latency line, the link row of the numbers card and the scale of a history. No window and no Direct2D, so tests.exe checks them. The layouts in
// Vitalis/Panels draw these values and take their words from the string table.

#include "CoreJson.h"
#include "HistoryResult.h"
#include "NumberFormat.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vitalis {

// The index SelectedDiskIndex gives when there are no disks.
inline constexpr std::size_t kNoDisk = static_cast<std::size_t>(-1);

// One series of a mirrored chart: its history key and its color slot (0..5 = series-a .. series-f).
struct MirroredSeries {
    std::string key;
    int colorSlot = 0;
};

// The history key of one metric of a volume, "disk.<volume id>.<metric>" (metric "read", "write" or "used").
// Empty when the volume id is empty.
std::string DiskSeriesKey(const std::string& volumeId, std::string_view metric);

// The volume id that the history keys of a disk use: its own id, or the volume id that the core sends for the
// system disk, whose id is empty. Empty when neither is known.
std::string DiskVolumeId(const PanelDisk& disk);

// The series of the disk chart of one volume: read above the zero line (series-e, slot 4), write below it (series-b,
// slot 1). Empty when the volume id is empty.
std::vector<MirroredSeries> DiskChartSeries(const std::string& volumeId);

// The series of the network chart: received above the zero line (series-a, slot 0), sent below it (series-b, slot 1).
std::vector<MirroredSeries> NetworkChartSeries();

// The index of the disk with the id selectedId. Without such a disk, the first one (the system disk by default).
// kNoDisk when there are no disks. The list keeps the order of the core (the order of the settings).
std::size_t SelectedDiskIndex(const std::vector<PanelDisk>& disks, const std::string& selectedId);

// The occupied percentage of a disk as UTF-8 text, e.g. "40%", in the given number style. The em dash when the disk
// has no value.
std::string DiskUsedText(const PanelDisk& disk, const NumberStyle& style);

// Replaces the first "{0}" of format with value. A format without it is returned unchanged.
std::wstring FillPlaceholder(const std::wstring& format, const std::wstring& value);

// The string key of a connection code, e.g. "net.connection.wifi" for "wifi" (the codes of contracts.md). "unknown"
// and the codes that the table does not know give "panel.net.connection.unknown".
std::string ConnectionKey(const std::string& code);

// The words of a wireless link, from the string table: the standard word, the band word and the channel template with its
// {0}, e.g. "canal {0}". An empty word is a part the link does not have, or a code the table does not know; the row text
// leaves it out.
struct LinkWords {
    std::wstring standard;
    std::wstring band;
    std::wstring channelFormat;
};

// The string key of a Wi-Fi standard code: "panel.net.wifi.standard.<code>" for legacy, wifi4, wifi5, wifi6, wifi6e and
// wifi7. Empty for any other code.
std::string WifiStandardKey(const std::string& code);

// The string key of a band code: "panel.net.wifi.band.ghz_2_4" for "2.4", "panel.net.wifi.band.ghz_5" for "5" and
// "panel.net.wifi.band.ghz_6" for "6". Empty for any other code.
std::string WifiBandKey(const std::string& code);

// The key of the link row of the numbers card: "link_speed" for an ethernet link with a speed text, "link_wifi" for a
// wireless link with at least one known part (a known standard, a known band or a channel), and empty otherwise.
std::string LinkRowKey(const PanelLink& link);

// The text of the link row, UTF-8: the speed text of an ethernet link; for a wireless link the words that are not empty,
// in the order standard, band and channel, joined by a middle dot (U+00B7) with a space on each side. The channel word is
// channelFormat with its {0} replaced by the channel number. Empty for any other kind.
std::string LinkRowText(const PanelLink& link, const LinkWords& words);

// The day totals of the network panel, as the core formats them.
struct DayTotals {
    std::string received;
    std::string sent;
};

// The totals from the numbers "today_down" and "today_up". Nullopt unless both are present.
std::optional<DayTotals> DayTotalsOf(const PanelData& data);

// True when the data has the latency line: a "latency" number with text. The core sends that number only while the
// latency reading is enabled.
bool HasLatencyLine(const PanelData& data);

// The keys of the numbers card of the network panel, in the card's order: download, upload, latency, the link speed and the
// Wi-Fi link row. The total is not one of them; it is the hero (NetworkHeroText).
std::vector<std::string> NetworkNumberKeys();

// The hero text of the network panel: the text of the "total" number (the download and upload together) when it has text,
// else the hero text of the data.
std::string NetworkHeroText(const PanelData& data);

// True when the network rates of the data are in bit/s: the text of the "total" number when it has text, else the text of
// the "down" number, ends with "bit/s". False when neither has text.
bool NetworkRatesAreBits(const PanelData& data);

// Multiplies every value of a history (averages, maxima and peaks) by factor. Gaps (NaN) stay gaps.
void ScaleHistory(HistoryResult& history, float factor);

// UTF-16 to UTF-8. Empty for empty input.
std::string ToUtf8(std::wstring_view text);

}  // namespace vitalis
