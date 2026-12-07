#pragma once
// Pure rules of the module panels (design ModuleDetails): the color role of the state dot, the limit unit text, the rows of
// the numbers card and of the process list, the subtitle line and the lookup of a key in the core's lists. No window and no
// Direct2D, so tests.exe checks them. The shell draws these values and takes its words from the string table
// (PanelWordIds.h gives the string ids of the state words and range labels).

#include "CoreJson.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace vitalis {

// One number of a numbers card: the core key and the string id of its label.
struct NumberSpec {
    std::string key;       // core "numbers" key, e.g. "user"
    unsigned labelId = 0;  // label string id, e.g. strings::IDS_PANEL_NUMBER_USER
};

// The entry of a list with the given key, or nullptr when there is none. The first entry with the key is returned.
const PanelText* FindText(const std::vector<PanelText>& entries, const std::string& key);

// A live text that carries a value: not empty, and not the em dash (U+2014) the core and the tables use for a missing value.
bool HasValueText(const std::wstring& text);

// The subtitle line: the non-empty texts of the subtitle entries, joined with a middle dot (U+00B7) between spaces. An
// entry whose text is empty or not valid UTF-8 is left out.
std::wstring SubtitleText(const PanelData& data);

// The unit that follows a limit of the hero: the percent sign (VtUnit 1) or the degree sign (VtUnit 4, Celsius). Empty for
// any other unit, which has no limit text.
std::wstring LimitUnitText(std::uint8_t unit);

namespace panel {

// One row of a numbers card: the label and the value, both as drawn.
struct NumberRow {
    std::wstring label;
    std::wstring value;
};

// One row of a process list: the name, the value and the bar length (0 to 1), all as drawn.
struct ProcessRowView {
    std::wstring name;
    std::wstring value;
    float fraction = 0.0f;
};

// The color of the state dot: the status colors of normal, warning and critical, or the muted ink of the other states.
enum class StateRole { Ok, Warn, Crit, Muted };

// The role of a VtState: 0 gives Ok, 1 Warn and 2 Crit; 3 (unavailable), 4 (no thresholds) and unknown codes give Muted.
StateRole StateRoleOf(std::uint8_t state);

}  // namespace panel

// The rows of a numbers card, in the order of numbers. A number whose key the entries do not have is skipped. labelText gives
// the text of a label string id.
std::vector<panel::NumberRow> BuildNumberRows(const std::vector<NumberSpec>& numbers, const std::vector<PanelText>& entries,
                                              const std::function<std::wstring(unsigned)>& labelText);

// The rows of a process list: the first maxRows processes in rank order (BuildProcessRows, with percentScale as there), then
// empty rows up to reservedRows, so the card keeps its height.
std::vector<panel::ProcessRowView> BuildProcessViews(const std::vector<PanelProcess>& processes, bool percentScale,
                                                     std::size_t maxRows, std::size_t reservedRows);

}  // namespace vitalis
