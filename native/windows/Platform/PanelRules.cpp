#include "PanelRules.h"

#include "ChartReadout.h"
#include "PanelDetailViews.h"
#include "ProcessRows.h"
#include "Utf8Text.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vitalis {
namespace {

// The power summary keys of the power card. They are never rows of a prefix card.
bool IsPowerSummaryKey(const std::string& key)
{
    return key == "power_total" || key == "power_system";
}

// The string key of the label of a sensor row whose entry has no label. The shell's string table gives its words.
constexpr std::wstring_view kUnnamedSensorKey = L"panel.tmp.zone.unnamed";

}  // namespace

const PanelText* FindText(const std::vector<PanelText>& entries, const std::string& key)
{
    for (const PanelText& entry : entries) {
        if (entry.key == key) {
            return &entry;
        }
    }
    return nullptr;
}

bool HasValueText(const std::wstring& text)
{
    return !text.empty() && text != L"\u2014";
}

std::wstring SubtitleText(const PanelData& data)
{
    std::wstring text;
    for (const PanelText& entry : data.subtitle) {
        const std::wstring part = Utf8ToUtf16(entry.text);
        if (part.empty()) {
            continue;
        }
        if (!text.empty()) {
            text += L" ";
            text += static_cast<wchar_t>(0x00B7);  // middle dot
            text += L" ";
        }
        text += part;
    }
    return text;
}

std::wstring LimitUnitText(std::uint8_t unit)
{
    constexpr std::uint8_t kUnitPercent = 1;
    constexpr std::uint8_t kUnitCelsius = 4;
    if (unit == kUnitPercent) {
        return L"%";
    }
    if (unit == kUnitCelsius) {
        return L"\u00b0";
    }
    return {};
}

namespace panel {

StateRole StateRoleOf(std::uint8_t state)
{
    switch (state) {
    case 0:
        return StateRole::Ok;
    case 1:
        return StateRole::Warn;
    case 2:
        return StateRole::Crit;
    default:
        return StateRole::Muted;
    }
}

StateRole HeroValueRole(int state)
{
    switch (state) {
    case 0:
    case 4:
        return StateRole::Ink;
    case 1:
        return StateRole::Warn;
    case 2:
        return StateRole::Crit;
    default:
        return StateRole::Muted;
    }
}

ThemeColorField HeroValueColorField(StateRole role)
{
    switch (role) {
    case StateRole::Warn:
        return &tokens::ThemeColors::kStatusWarn;
    case StateRole::Crit:
        return &tokens::ThemeColors::kStatusCrit;
    case StateRole::Muted:
        return &tokens::ThemeColors::kInkMuted;
    case StateRole::Ok:
    case StateRole::Ink:
    default:
        return &tokens::ThemeColors::kInk;
    }
}

}  // namespace panel

std::vector<panel::NumberRow> BuildNumberRows(const std::vector<NumberSpec>& numbers, const std::vector<PanelText>& entries,
                                              const std::function<std::wstring(unsigned)>& labelText)
{
    std::vector<panel::NumberRow> rows;
    for (const NumberSpec& number : numbers) {
        const PanelText* entry = FindText(entries, number.key);
        if (entry != nullptr) {
            rows.push_back(panel::NumberRow{labelText(number.labelId), Utf8ToUtf16(entry->text), Utf8ToUtf16(entry->label),
                                            entry->code == kNumberCodeCritical});
        }
    }
    return rows;
}

DynamicRows DynamicRowsOf(const std::vector<PanelText>& entries, const std::string& prefix, std::size_t cap)
{
    DynamicRows rows;
    for (const PanelText& entry : entries) {
        if (entry.key.starts_with(prefix) && !IsPowerSummaryKey(entry.key)) {
            rows.entries.push_back(entry);
        }
    }
    rows.total = rows.entries.size();
    rows.shown = std::min(rows.total, cap);
    rows.scrolls = rows.total > cap;
    return rows;
}

PowerSummary PowerSummaryOf(const std::vector<PanelText>& entries)
{
    PowerSummary summary;
    if (const PanelText* total = FindText(entries, "power_total")) {
        summary.total = *total;
    }
    if (const PanelText* system = FindText(entries, "power_system")) {
        summary.system = *system;
    }
    return summary;
}

std::vector<panel::NumberRow> BuildDynamicNumberRows(const std::vector<PanelText>& entries,
                                                     const std::function<std::wstring(const PanelText&)>& labelText)
{
    std::vector<panel::NumberRow> rows;
    rows.reserve(entries.size());
    for (const PanelText& entry : entries) {
        std::wstring label = labelText ? labelText(entry) : Utf8ToUtf16(entry.label);
        rows.push_back(panel::NumberRow{std::move(label), Utf8ToUtf16(entry.text), Utf8ToUtf16(entry.label),
                                        entry.code == kNumberCodeCritical});
    }
    return rows;
}

std::vector<panel::NumberRow> BuildDynamicCardRows(const std::vector<PanelText>& entries,
                                                   const std::function<std::wstring(const PanelText&)>& labelText,
                                                   const std::function<std::wstring(const PanelText&)>& detailText)
{
    std::vector<panel::NumberRow> rows = BuildDynamicNumberRows(entries, labelText);
    if (detailText) {
        // BuildDynamicNumberRows gives one row per entry, in order, so the row and the entry have the same index.
        for (std::size_t i = 0; i < rows.size(); ++i) {
            rows[i].detail = detailText(entries[i]);
        }
    }
    return rows;
}

SensorName SensorNameOf(const PanelText& entry)
{
    const std::wstring raw = Utf8ToUtf16(entry.label);
    if (raw.empty()) {
        // No label: the unnamed key, with no number and no raw id, so the row is drawn with the words of that key.
        SensorName name;
        name.key = std::wstring(kUnnamedSensorKey);
        return name;
    }
    return ClassifySensor(raw);
}

DynamicRows DynamicRowsWithSummary(const std::vector<PanelText>& entries, const std::string& prefix, std::size_t cap,
                                   bool summaryRows)
{
    DynamicRows rows = DynamicRowsOf(entries, prefix, cap);
    if (!summaryRows) {
        return rows;
    }
    // The summary numbers come after the rows, the total first. The card counts and scrolls them with the rows.
    const PowerSummary summary = PowerSummaryOf(entries);
    if (summary.total) {
        rows.entries.push_back(*summary.total);
    }
    if (summary.system) {
        rows.entries.push_back(*summary.system);
    }
    rows.total = rows.entries.size();
    rows.shown = std::min(rows.total, cap);
    rows.scrolls = rows.total > cap;
    return rows;
}

DiskHealthRow DiskHealthRowFor(int health, int pctUsed)
{
    constexpr int kHealthVerified = 1;
    constexpr int kHealthFailing = 2;
    constexpr int kPercent = 100;
    // A negative used percentage is unknown, and then the row has no endurance left.
    const bool known = pctUsed >= 0;
    const int remaining = known ? std::clamp(kPercent - pctUsed, 0, kPercent) : -1;
    DiskHealthRow row;
    if (health == kHealthVerified) {
        // A verified disk shows its endurance left, and no row without a percentage.
        row.show = known;
        row.remainingPercent = remaining;
    } else if (health == kHealthFailing) {
        // A failing disk always shows a critical row.
        row.show = true;
        row.critical = true;
        row.remainingPercent = remaining;
    }
    return row;
}

std::string RemainingPercentText(int remainingPercent, const NumberStyle& style)
{
    return ToUtf8(FormatChartValue(static_cast<float>(remainingPercent), 0, style, L"%"));
}

std::vector<PanelText> DiskNumberEntries(const PanelDisk& disk, const NumberStyle& style, const std::string& failingWord)
{
    std::vector<PanelText> entries;
    // Each rate and the temperature carry the history of their field (history_<field>), so the rows open a chart (FR-010).
    if (!disk.readText.empty()) {
        PanelText read{"read", disk.readText};
        read.history = disk.historyRead;
        entries.push_back(read);
    }
    if (!disk.writeText.empty()) {
        PanelText write{"write", disk.writeText};
        write.history = disk.historyWrite;
        entries.push_back(write);
    }
    if (!disk.tempText.empty()) {
        PanelText temperature{"temperature", disk.tempText};
        temperature.history = disk.historyTemp;
        entries.push_back(temperature);
    }
    const DiskHealthRow health = DiskHealthRowFor(disk.health, disk.healthPctUsed);
    if (health.show) {
        PanelText entry{"health", health.remainingPercent >= 0 ? RemainingPercentText(health.remainingPercent, style) : failingWord};
        if (health.critical) {
            entry.code = kNumberCodeCritical;
        }
        entries.push_back(entry);
    }
    return entries;
}

std::vector<panel::ProcessRowView> BuildProcessViews(const std::vector<PanelProcess>& processes, bool percentScale,
                                                     std::size_t maxRows, std::size_t reservedRows)
{
    std::vector<panel::ProcessRowView> views;
    for (const ProcessRow& row : BuildProcessRows(processes, percentScale, maxRows)) {
        views.push_back(panel::ProcessRowView{Utf8ToUtf16(row.name), Utf8ToUtf16(row.text), row.fraction});
    }
    while (views.size() < reservedRows) {
        views.emplace_back();
    }
    return views;
}

}  // namespace vitalis
