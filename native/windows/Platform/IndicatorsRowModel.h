#pragma once
// Pure rules of one row of the Indicators page of VitalisSettings: the summary line, the style and network unit choices,
// the order of the rows and its patch, the availability of an indicator from capabilities.json, the field path of a
// validation error and the reset patch. No WinUI and no strings: the shell passes the texts of its language in RowTexts,
// so tests.exe checks both languages against Strings/<locale>/Settings.Indicators.resw.
//
// The core stays the authority for every rule (contracts.md). These functions only show and order what the core stores.

#include "CoreJson.h"

#include <cstddef>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vitalis::settings {

// ---- Style of an indicator (the windows_styles of the catalog, contracts.md)

// The stored values, in the order of the style ComboBox.
inline constexpr std::string_view kStyleValues[] = { "number", "bar", "columns" };

// The index of a stored style in kStyleValues, or nullopt for any other text.
std::optional<std::size_t> StyleIndexOf(std::string_view style);

// The stored style member of a display mode (contracts.md, "Layout style member on Windows"): style_macos in taskbar mode,
// style_windows in tray mode.
std::string_view StyleFieldOf(bool taskbar);

// The style values the ComboBox offers for a module in a display mode, in order. Tray mode offers kStyleValues for every
// module. Taskbar mode offers the canonical macOS names of the module from WidgetStyles.h: the aliases bars and columns are
// left out, since they stand for chart. A module the table does not know offers none.
std::vector<std::string_view> StyleValuesOf(std::string_view module, bool taskbar);

// The position of a style in StyleValuesOf(module, taskbar), or nullopt when the mode does not offer it. In taskbar mode an
// alias is looked up as the canonical style it draws as (bars and columns are chart).
std::optional<std::size_t> StyleIndexIn(std::string_view module, bool taskbar, std::string_view style);

// The style the page shows for a stored value: the canonical value when the mode offers it for the module (an alias of
// taskbar mode is its chart), else the default of the mode (number in tray mode, the default of the module in taskbar mode).
std::string_view ShownStyleOf(std::string_view module, bool taskbar, std::string_view style);

// ---- Network unit (the "unit" member of net.down and net.up, contracts.md, "Network labels")

enum class RateUnit { Auto, Kib, Mib, Bit };

// The items of the unit ComboBox, in order: automatic, KiB/s, MiB/s, bit/s. Bit is appended last so the positions of the
// older items do not move.
inline constexpr RateUnit kRateUnitChoices[] = { RateUnit::Auto, RateUnit::Kib, RateUnit::Mib, RateUnit::Bit };

// The stored value of a unit: "auto", "kib", "mib" or "bit".
std::string_view RateUnitValue(RateUnit unit);

// The unit of a stored value, or nullopt for any other text.
std::optional<RateUnit> RateUnitOf(std::string_view value);

// ---- Summary line (the description of the row)

// The texts of one row in the language of the window. The shell fills them from its resource files.
struct RowTexts {
    std::wstring hidden;                 // "Oculto na bandeja"
    std::wstring unavailable;            // "Indisponivel neste computador"
    std::wstring needsElevation;         // "Requer o modo elevado": the text of needs_elevation; empty keeps unavailable
    std::wstring thresholds;             // "{0} - atencao em {1} - critico em {2}": style, warning, critical
    std::wstring rate;                   // "{0} - {1}": style, rate unit
    std::wstring styleNames[3];          // the names of kStyleValues, in order
    std::wstring macosStyleNames[5];     // the names of the taskbar drawings: area chart, ring, glyph, text, mirrored chart
    std::wstring rateUnitNames[4];       // the names of kRateUnitChoices, in order
};

// The name of a style value of a display mode in the language of texts: the tray name in tray mode. In taskbar mode it is the
// name of the drawing the value gets on Windows, so the aliases bars and columns share the name of the area chart.
std::wstring StyleChoiceName(std::string_view style, bool taskbar, const RowTexts& texts);

// What the summary line of one row needs.
struct RowSummaryInput {
    std::string style = "number";        // the style the mode shows (ShownStyleOf)
    bool taskbar = false;                // true when style is a macOS style of the taskbar mode
    bool visible = false;
    bool unavailable = false;            // an explicit available:false (ModuleState::unavailable): dimmed, with its text
    std::string unavailableReason;       // the reason code of an unavailable row; needs_elevation has its own text
    bool thresholds = true;              // false for net.down and net.up
    std::optional<std::wstring> warn;    // formatted with its unit by the shell, e.g. "70%" or "80 degC"
    std::optional<std::wstring> crit;
    RateUnit rateUnit = RateUnit::Auto;  // used when thresholds is false
};

// The summary line. An unavailable row says so first, then a hidden row, then the style with its limits or its unit.
// An unavailable row for needs_elevation says the elevated-mode text instead, when the shell gave one; otherwise it keeps the
// generic text. A threshold row without its limits shows the style only.
std::wstring RowSummary(const RowSummaryInput& input, const RowTexts& texts);

// ---- Reorder

enum class MoveTo { Up, Down, Start, End };

// The new order after the row at index moves: result[i] is the old index of the row that ends at position i. Empty when
// the move changes nothing: the row already is at the end it moves toward, the list is shorter than two rows, or index is
// outside the list.
std::vector<std::size_t> MovedOrder(std::size_t count, std::size_t index, MoveTo move);

// The new order after the row at from is put at position to (a drag ends anywhere). Empty when from or to is outside the
// list, or when they are the same.
std::vector<std::size_t> MovedOrderTo(std::size_t count, std::size_t from, std::size_t to);

// The items in the order of an order from MovedOrder. An empty order, or one of another length, keeps the items as they are.
template <typename T>
std::vector<T> InOrder(const std::vector<T>& items, const std::vector<std::size_t>& order)
{
    if (order.size() != items.size()) {
        return items;
    }
    std::vector<T> result;
    result.reserve(items.size());
    for (const std::size_t index : order) {
        result.push_back(items[index]);
    }
    return result;
}

// ---- Groups

// The groups of the rows that the Indicators page shows as one item. ids are the stored indicator ids in the stored order.
// With taskbarMode false every id is its own group. With taskbarMode true, "net.down" and "net.up" make ONE group when
// both are in ids (the taskbar widget draws them as one fused item, and macOS has one network item); the group sits at the
// index of its first member. A group lists the indexes of its members in ascending order. The groups come in the order of
// their first member. A network id without the other one stays alone.
std::vector<std::vector<std::size_t>> IndicatorGroups(const std::vector<std::string>& ids, bool taskbarMode);

// The stored order after the groups moved. groupOrder is an order of the groups as MovedOrder and MovedOrderTo give it for
// a list with one item per group (the group index at each new position). The result lists the stored indexes: the members
// of each group stay together and keep their relative order. At each new position it holds the OLD stored index, as InOrder
// reads an order. An empty groupOrder, one of another length than groups, or one that is not a permutation gives an empty
// result (nothing moves).
std::vector<std::size_t> StoredOrderFromGroups(const std::vector<std::vector<std::size_t>>& groups,
                                               const std::vector<std::size_t>& groupOrder);

// The index of the group that holds the stored index, or groups.size() when no group does.
std::size_t GroupOfIndex(const std::vector<std::vector<std::size_t>>& groups, std::size_t storedIndex);

// ---- Patches (merge patches of vt_settings_update)

// The reset of the indicators to the catalog list: a null member takes the default (contracts.md, "Reset a section").
std::string ResetIndicatorsPatch();

// The patch that replaces the indicators with entries, each one the JSON text of an indicator, in their order.
std::string IndicatorsPatchOf(const std::vector<std::string>& entries);

// ---- Availability (capabilities.json)

// What capabilities.json says about a module. Unknown is the state of every module when there is no readable document, or
// when the document does not mention the module: the indicator is normal and editable, because nothing says it is missing.
// Only an explicit available:false is Unavailable (the row is dimmed and its controls are disabled).
enum class ModuleStatus { Unknown, Available, Unavailable };

struct ModuleState {
    ModuleStatus status = ModuleStatus::Unknown;
    std::string reason;  // reason code of an unavailable module ("no_hardware", "no_sensor", ...); empty otherwise

    bool unavailable() const
    {
        return status == ModuleStatus::Unavailable;
    }
};

// The state of a module from capabilities.json (see ModuleStatus). A missing, empty, malformed or unlisted document is
// Unknown.
ModuleState ModuleStateOf(std::string_view module, const std::optional<vitalis::Capabilities>& capabilities);

// ---- Validation errors

// The index and member of a validation field path such as "indicators[2].warn".
struct IndicatorField {
    std::size_t index = 0;
    std::string member;
};

// The field of an indicator, or nullopt for any other path (for example "disks[0].label").
std::optional<IndicatorField> ParseIndicatorField(std::string_view field);

// ---- Text

// Replaces each {n} in text with the n-th value. A placeholder without a value stays as it is.
std::wstring FormatText(std::wstring_view text, std::initializer_list<std::wstring> values);

}  // namespace vitalis::settings
