#include "IndicatorsRowModel.h"
#include "WidgetStyles.h"

#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace vitalis::settings {
namespace {

// The reason code of a module that needs the elevated mode (ADR 0010). It has its own unavailable text.
constexpr std::string_view kReasonNeedsElevation = "needs_elevation";

// The position of a style or a unit in its list, or the list length when it is not there.
template <typename T, std::size_t N>
std::size_t PositionOf(const T (&list)[N], const T& value)
{
    for (std::size_t i = 0; i < N; ++i) {
        if (list[i] == value) {
            return i;
        }
    }
    return N;
}

std::wstring StyleNameOf(std::string_view style, const RowTexts& texts)
{
    for (std::size_t i = 0; i < std::size(kStyleValues); ++i) {
        if (kStyleValues[i] == style) {
            return texts.styleNames[i];
        }
    }
    return texts.styleNames[0];
}

// The canonical macOS style of a taskbar style. bars and columns are aliases of the area chart (WidgetStyles.h draws them as
// chart), so they stand for chart; every other name is canonical. The style ComboBox lists the canonical styles only.
std::string_view CanonicalMacosStyle(std::string_view style)
{
    if (style == "bars" || style == "columns") {
        return "chart";
    }
    return style;
}

// The name of a macOS style in taskbar mode: the name of the drawing the style gets on Windows (ResolveStyle). The aliases bars
// and columns share the name of the area chart, and read_write has the name of the mirrored chart.
std::wstring MacosStyleNameOf(std::string_view style, const RowTexts& texts)
{
    switch (vitalis::ResolveStyle(std::string_view{}, style)) {
    case vitalis::StyleKind::AreaChart:
        return texts.macosStyleNames[0];
    case vitalis::StyleKind::Ring:
        return texts.macosStyleNames[1];
    case vitalis::StyleKind::Glyph:
        return texts.macosStyleNames[2];
    case vitalis::StyleKind::MirroredChart:
        return texts.macosStyleNames[4];
    case vitalis::StyleKind::Text:
    case vitalis::StyleKind::FusedNetwork:
        break;
    }
    return texts.macosStyleNames[3];
}

std::wstring RateUnitNameOf(RateUnit unit, const RowTexts& texts)
{
    const std::size_t position = PositionOf(kRateUnitChoices, unit);
    return position < std::size(kRateUnitChoices) ? texts.rateUnitNames[position] : texts.rateUnitNames[0];
}

// The ids of the two network indicators. Taskbar mode draws them as one fused item.
constexpr std::string_view kNetDownId = "net.down";
constexpr std::string_view kNetUpId = "net.up";

bool IsNetworkId(std::string_view id)
{
    return id == kNetDownId || id == kNetUpId;
}

// Whether ids holds the id.
bool ContainsId(const std::vector<std::string>& ids, std::string_view id)
{
    for (const std::string& stored : ids) {
        if (std::string_view(stored) == id) {
            return true;
        }
    }
    return false;
}

}  // namespace

std::optional<std::size_t> StyleIndexOf(std::string_view style)
{
    for (std::size_t i = 0; i < std::size(kStyleValues); ++i) {
        if (kStyleValues[i] == style) {
            return i;
        }
    }
    return std::nullopt;
}

std::string_view StyleFieldOf(bool taskbar)
{
    return taskbar ? std::string_view("style_macos") : std::string_view("style_windows");
}

std::vector<std::string_view> StyleValuesOf(std::string_view module, bool taskbar)
{
    std::vector<std::string_view> values;
    if (!taskbar) {
        values.assign(std::begin(kStyleValues), std::end(kStyleValues));
        return values;
    }
    const vitalis::ModuleStyles* row = vitalis::FindModuleStyles(module);
    if (row == nullptr) {
        return values;
    }
    for (const std::string_view style : row->styles) {
        if (style.empty()) {
            // The names of the module end here.
            break;
        }
        if (CanonicalMacosStyle(style) != style) {
            // An alias (bars) stands for chart, which the list holds already.
            continue;
        }
        values.push_back(style);
    }
    return values;
}

std::optional<std::size_t> StyleIndexIn(std::string_view module, bool taskbar, std::string_view style)
{
    const std::string_view wanted = taskbar ? CanonicalMacosStyle(style) : style;
    const std::vector<std::string_view> values = StyleValuesOf(module, taskbar);
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (values[i] == wanted) {
            return i;
        }
    }
    return std::nullopt;
}

std::string_view ShownStyleOf(std::string_view module, bool taskbar, std::string_view style)
{
    const std::string_view wanted = taskbar ? CanonicalMacosStyle(style) : style;
    const std::vector<std::string_view> values = StyleValuesOf(module, taskbar);
    for (const std::string_view value : values) {
        if (value == wanted) {
            return value;
        }
    }
    // The mode does not offer the stored value: the default of the mode.
    return taskbar ? vitalis::DefaultStyle(module) : kStyleValues[0];
}

std::wstring StyleChoiceName(std::string_view style, bool taskbar, const RowTexts& texts)
{
    return taskbar ? MacosStyleNameOf(style, texts) : StyleNameOf(style, texts);
}

std::string_view RateUnitValue(RateUnit unit)
{
    switch (unit) {
    case RateUnit::Kib:
        return "kib";
    case RateUnit::Mib:
        return "mib";
    case RateUnit::Bit:
        return "bit";
    case RateUnit::Auto:
        break;
    }
    return "auto";
}

std::optional<RateUnit> RateUnitOf(std::string_view value)
{
    if (value == "auto") {
        return RateUnit::Auto;
    }
    if (value == "kib") {
        return RateUnit::Kib;
    }
    if (value == "mib") {
        return RateUnit::Mib;
    }
    if (value == "bit") {
        return RateUnit::Bit;
    }
    return std::nullopt;
}

std::wstring RowSummary(const RowSummaryInput& input, const RowTexts& texts)
{
    if (input.unavailable) {
        if (std::string_view(input.unavailableReason) == kReasonNeedsElevation && !texts.needsElevation.empty()) {
            return texts.needsElevation;
        }
        return texts.unavailable;
    }
    if (!input.visible) {
        return texts.hidden;
    }
    const std::wstring style = StyleChoiceName(input.style, input.taskbar, texts);
    if (!input.thresholds) {
        return FormatText(texts.rate, { style, RateUnitNameOf(input.rateUnit, texts) });
    }
    if (input.warn && input.crit) {
        return FormatText(texts.thresholds, { style, *input.warn, *input.crit });
    }
    return style;
}

std::vector<std::size_t> MovedOrderTo(std::size_t count, std::size_t from, std::size_t to)
{
    if (from >= count || to >= count || from == to) {
        return {};
    }
    // Take the row out, then put it back: after the removal the target is the position in the shorter list.
    std::vector<std::size_t> order(count);
    for (std::size_t i = 0; i < count; ++i) {
        order[i] = i;
    }
    order.erase(order.begin() + static_cast<std::ptrdiff_t>(from));
    order.insert(order.begin() + static_cast<std::ptrdiff_t>(to), from);
    return order;
}

std::vector<std::size_t> MovedOrder(std::size_t count, std::size_t index, MoveTo move)
{
    if (count < 2 || index >= count) {
        return {};
    }
    switch (move) {
    case MoveTo::Up:
        return index == 0 ? std::vector<std::size_t>{} : MovedOrderTo(count, index, index - 1);
    case MoveTo::Down:
        return index + 1 >= count ? std::vector<std::size_t>{} : MovedOrderTo(count, index, index + 1);
    case MoveTo::Start:
        return MovedOrderTo(count, index, 0);
    case MoveTo::End:
        return MovedOrderTo(count, index, count - 1);
    }
    return {};
}

std::vector<std::vector<std::size_t>> IndicatorGroups(const std::vector<std::string>& ids, bool taskbarMode)
{
    // The indexes of the network ids, ascending. They form one group only in taskbar mode, and only when both are in ids.
    std::vector<std::size_t> network;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (IsNetworkId(ids[i])) {
            network.push_back(i);
        }
    }
    const bool fused = taskbarMode && ContainsId(ids, kNetDownId) && ContainsId(ids, kNetUpId);

    std::vector<std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (!fused || !IsNetworkId(ids[i])) {
            groups.push_back({ i });
        } else if (i == network.front()) {
            // The fused group sits at the index of its first member and holds every network index.
            groups.push_back(network);
        }
    }
    return groups;
}

std::vector<std::size_t> StoredOrderFromGroups(const std::vector<std::vector<std::size_t>>& groups,
                                               const std::vector<std::size_t>& groupOrder)
{
    if (groupOrder.empty() || groupOrder.size() != groups.size()) {
        return {};
    }
    // Every group must appear exactly once in the order.
    std::vector<bool> seen(groups.size(), false);
    for (const std::size_t group : groupOrder) {
        if (group >= groups.size() || seen[group]) {
            return {};
        }
        seen[group] = true;
    }
    std::vector<std::size_t> order;
    for (const std::size_t group : groupOrder) {
        order.insert(order.end(), groups[group].begin(), groups[group].end());
    }
    return order;
}

std::size_t GroupOfIndex(const std::vector<std::vector<std::size_t>>& groups, std::size_t storedIndex)
{
    for (std::size_t group = 0; group < groups.size(); ++group) {
        for (const std::size_t member : groups[group]) {
            if (member == storedIndex) {
                return group;
            }
        }
    }
    return groups.size();
}

std::string ResetIndicatorsPatch()
{
    return R"({"indicators":null})";
}

std::string IndicatorsPatchOf(const std::vector<std::string>& entries)
{
    std::string patch = R"({"indicators":[)";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (i > 0) {
            patch += ',';
        }
        patch += entries[i];
    }
    patch += "]}";
    return patch;
}

ModuleState ModuleStateOf(std::string_view module, const std::optional<vitalis::Capabilities>& capabilities)
{
    ModuleState state;  // Unknown until an explicit entry says otherwise
    if (!capabilities) {
        return state;
    }
    const auto found = capabilities->modules.find(std::string(module));
    if (found == capabilities->modules.end()) {
        return state;
    }
    if (found->second.available) {
        state.status = ModuleStatus::Available;
        return state;
    }
    state.status = ModuleStatus::Unavailable;
    state.reason = found->second.reason;
    return state;
}

std::optional<IndicatorField> ParseIndicatorField(std::string_view field)
{
    constexpr std::string_view prefix = "indicators[";
    if (field.substr(0, prefix.size()) != prefix) {
        return std::nullopt;
    }
    std::size_t pos = prefix.size();
    std::size_t index = 0;
    bool digits = false;
    while (pos < field.size() && field[pos] >= '0' && field[pos] <= '9') {
        index = index * 10 + static_cast<std::size_t>(field[pos] - '0');
        digits = true;
        ++pos;
        if (index > 1000000) {
            return std::nullopt;
        }
    }
    if (!digits || field.substr(pos, 2) != "].") {
        return std::nullopt;
    }
    const std::string_view member = field.substr(pos + 2);
    if (member.empty()) {
        return std::nullopt;
    }
    return IndicatorField{ index, std::string(member) };
}

std::wstring FormatText(std::wstring_view text, std::initializer_list<std::wstring> values)
{
    std::wstring out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const bool placeholder = text[i] == L'{' && i + 2 < text.size() && text[i + 2] == L'}' &&
                                 text[i + 1] >= L'0' && text[i + 1] <= L'9';
        if (placeholder) {
            const std::size_t index = static_cast<std::size_t>(text[i + 1] - L'0');
            if (index < values.size()) {
                out += *(values.begin() + index);
                i += 3;
                continue;
            }
        }
        out += text[i];
        ++i;
    }
    return out;
}

}  // namespace vitalis::settings
