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
#include <vector>

namespace vitalis {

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
    if (!disk.readText.empty()) {
        entries.push_back(PanelText{"read", disk.readText});
    }
    if (!disk.writeText.empty()) {
        entries.push_back(PanelText{"write", disk.writeText});
    }
    if (!disk.tempText.empty()) {
        entries.push_back(PanelText{"temperature", disk.tempText});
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
