#include "PanelRules.h"

#include "ProcessRows.h"
#include "Utf8Text.h"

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

}  // namespace panel

std::vector<panel::NumberRow> BuildNumberRows(const std::vector<NumberSpec>& numbers, const std::vector<PanelText>& entries,
                                              const std::function<std::wstring(unsigned)>& labelText)
{
    std::vector<panel::NumberRow> rows;
    for (const NumberSpec& number : numbers) {
        const PanelText* entry = FindText(entries, number.key);
        if (entry != nullptr) {
            rows.push_back(panel::NumberRow{labelText(number.labelId), Utf8ToUtf16(entry->text)});
        }
    }
    return rows;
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
