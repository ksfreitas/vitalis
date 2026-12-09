#pragma once
// Pure rules of the module panels (design ModuleDetails): the color role of the state dot, the limit unit text, the rows of
// the numbers card and of the process list, the subtitle line and the lookup of a key in the core's lists. No window and no
// Direct2D, so tests.exe checks them. The shell draws these values and takes its words from the string table
// (PanelWordIds.h gives the string ids of the state words and range labels).

#include "CoreJson.h"
#include "NumberFormat.h"
#include "SensorNames.h"
#include "Tokens.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace vitalis {

// One number of a numbers card: the core key and the string id of its label.
struct NumberSpec {
    std::string key;       // core "numbers" key, e.g. "user"
    unsigned labelId = 0;  // label string id, e.g. strings::IDS_PANEL_NUMBER_USER
};

// The code of a numbers entry whose row is critical. BuildNumberRows sets NumberRow.critical for an entry with this code, and
// the value is then drawn in the critical status color. The shell sets it itself, on the disk panel's failing health row.
inline constexpr char kNumberCodeCritical[] = "critical";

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
    // True when the value is critical and is drawn in the critical status color. BuildNumberRows sets it for an entry whose
    // code is kNumberCodeCritical; the default is false.
    bool critical = false;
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

// The numbers of one dynamic card (contracts.md, "Panel JSON additions"): every entry whose key starts with prefix, in the
// order of the data. The power summary keys power_total and power_system are never rows, whatever the prefix; PowerSummaryOf
// gives them. total is the count of the matching entries and shown the rows the card shows at once, min(total, cap). When
// total is more than cap, scrolls is set and the card scrolls the rest (ADR 0016).
struct DynamicRows {
    std::vector<PanelText> entries;  // the matching entries, in the data's order
    std::size_t total = 0;           // the count of the matching entries
    std::size_t shown = 0;           // the rows shown at once: min(total, cap)
    bool scrolls = false;            // total > cap
};
DynamicRows DynamicRowsOf(const std::vector<PanelText>& entries, const std::string& prefix, std::size_t cap);

// The summary numbers of the power card: power_total (the sum of the measured parts, with sum set) and power_system (the
// system's draw). Each is absent when the core sends none.
struct PowerSummary {
    std::optional<PanelText> total;
    std::optional<PanelText> system;
};
PowerSummary PowerSummaryOf(const std::vector<PanelText>& entries);

// The rows of a dynamic card as the numbers card draws them, in the order of entries: the label from labelText (the raw
// name of the entry when labelText is empty), the value, and the raw name of the entry as the detail.
std::vector<panel::NumberRow> BuildDynamicNumberRows(const std::vector<PanelText>& entries,
                                                     const std::function<std::wstring(const PanelText&)>& labelText);

// The rows of a dynamic card as drawn: BuildDynamicNumberRows, with the detail of each row from detailText when one is given
// (the raw name of the entry otherwise). An empty detail from detailText gives the row no secondary text, so a name that the
// label already shows is not shown twice.
std::vector<panel::NumberRow> BuildDynamicCardRows(const std::vector<PanelText>& entries,
                                                   const std::function<std::wstring(const PanelText&)>& labelText,
                                                   const std::function<std::wstring(const PanelText&)>& detailText);

// The sensor name of a sensor row (zones, fans and power) from its entry: ClassifySensor of the entry's label, which is the
// raw sensor id. An entry with no label (the core sends none for an unnamed sensor), or a label that is not valid UTF-8, has
// the key panel.tmp.zone.unnamed, so the row never has an empty label. The shell maps the key to its words (PanelWording.h).
SensorName SensorNameOf(const PanelText& entry);

// The rows of a card with the power summary (the Power card of the Temperature panel): DynamicRowsOf, and when summaryRows is
// set, the power_total and power_system entries of the data after the rows, the total first. total, shown and scrolls count
// all of them, so the card scrolls the summary rows with the others (ADR 0016). With summaryRows false it is DynamicRowsOf.
DynamicRows DynamicRowsWithSummary(const std::vector<PanelText>& entries, const std::string& prefix, std::size_t cap,
                                   bool summaryRows);

// The Health row of a disk from its health code (1 verified, 2 failing; 0 and other codes give no row) and its endurance used
// in percent (negative when unknown). A verified disk shows the endurance left, 100 minus the used percent clamped to 0 to 100,
// and no row without a percentage. A failing disk always shows a critical row: the endurance left when it is known, else the
// word alone.
struct DiskHealthRow {
    bool show = false;
    bool critical = false;
    int remainingPercent = -1;  // 0 to 100 when known; -1 when the row shows the word alone
};
DiskHealthRow DiskHealthRowFor(int health, int pctUsed);

// The endurance left as text, formatted as the used percentage is: no decimals, the percent sign, the number style.
std::string RemainingPercentText(int remainingPercent, const NumberStyle& style);

// The numbers of the selected disk of the disk panel, in the card's order: read, write, temperature and health. A number
// without a value has no entry, so it has no row: the temperature only when the core sends its text, the health only when
// DiskHealthRowFor shows a row. The health text is the endurance left, or failingWord when that is unknown. The health entry
// carries kNumberCodeCritical when its row is critical.
std::vector<PanelText> DiskNumberEntries(const PanelDisk& disk, const NumberStyle& style, const std::string& failingWord);

// The rows of a process list: the first maxRows processes in rank order (BuildProcessRows, with percentScale as there), then
// empty rows up to reservedRows, so the card keeps its height.
std::vector<panel::ProcessRowView> BuildProcessViews(const std::vector<PanelProcess>& processes, bool percentScale,
                                                     std::size_t maxRows, std::size_t reservedRows);

}  // namespace vitalis
