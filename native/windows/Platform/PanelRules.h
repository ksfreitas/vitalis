#pragma once
// Pure rules of the module panels (design ModuleDetails): the color role of the state dot, the limit unit text, the rows of
// the numbers card and of the process list, the subtitle line and the lookup of a key in the core's lists. No window and no
// Direct2D, so tests.exe checks them. The shell draws these values and takes its words from the string table
// (PanelWordIds.h gives the string ids of the state words and range labels).

#include "CoreJson.h"
#include "Tokens.h"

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

// One row of a numbers card: the label, the value and the detail, all as drawn. The detail is the raw source name the core
// sends with an entry (e.g. a sensor name); empty when the entry has none.
struct NumberRow {
    std::wstring label;
    std::wstring value;
    std::wstring detail;
};

// One row of a process list: the name, the value and the bar length (0 to 1), all as drawn.
struct ProcessRowView {
    std::wstring name;
    std::wstring value;
    float fraction = 0.0f;
};

// The color role of a value. Ok, Warn and Crit color the state dot with the status colors; Muted is the muted ink of the
// other states. Ink is the role of a hero value in the normal and no-threshold states (HeroValueRole); StateRoleOf never
// gives it.
enum class StateRole { Ok, Warn, Crit, Muted, Ink };

// The role of a VtState: 0 gives Ok, 1 Warn and 2 Crit; 3 (unavailable), 4 (no thresholds) and unknown codes give Muted.
StateRole StateRoleOf(std::uint8_t state);

// The role of the hero value of a VtState: 0 (normal) and 4 (no thresholds) give Ink, 1 gives Warn, 2 gives Crit, and 3
// (unavailable) and unknown codes give Muted.
StateRole HeroValueRole(int state);

// A ThemeColors field that holds a color, as a pointer to member, so that a test can compare fields without a theme.
using ThemeColorField = tokens::Rgba tokens::ThemeColors::*;

// The theme field that colors a hero value of a role: Ink (and Ok) give kInk, Warn kStatusWarn, Crit kStatusCrit and Muted
// kInkMuted.
ThemeColorField HeroValueColorField(StateRole role);

}  // namespace panel

// The rows of a numbers card, in the order of numbers. A number whose key the entries do not have is skipped. labelText gives
// the text of a label string id. Each row's detail is the entry's label, converted from UTF-8; empty when the entry has none.
std::vector<panel::NumberRow> BuildNumberRows(const std::vector<NumberSpec>& numbers, const std::vector<PanelText>& entries,
                                              const std::function<std::wstring(unsigned)>& labelText);

// The rows of a process list: the first maxRows processes in rank order (BuildProcessRows, with percentScale as there), then
// empty rows up to reservedRows, so the card keeps its height.
std::vector<panel::ProcessRowView> BuildProcessViews(const std::vector<PanelProcess>& processes, bool percentScale,
                                                     std::size_t maxRows, std::size_t reservedRows);

}  // namespace vitalis
