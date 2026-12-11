#include "TooltipText.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace vitalis {

// The module of a slot: its module code, or else the prefix of the indicator id ("disk" for "disk:0").
std::string ModuleOf(const LayoutSlot& slot)
{
    if (!slot.module.empty()) {
        return slot.module;
    }
    return slot.indicator.substr(0, slot.indicator.find_first_of(".:"));
}

// Name key of the tooltip. The network indicators have their own names (Download and Upload).
std::string NameKey(const LayoutSlot& slot)
{
    if (slot.indicator == "net.down") {
        return "module.net.down.name";
    }
    if (slot.indicator == "net.up") {
        return "module.net.up.name";
    }
    return "module." + ModuleOf(slot) + ".name";
}

// Key of the state word. Unknown codes read as unavailable.
std::string StateKey(std::uint8_t state)
{
    switch (state) {
    case 0:
        return "state.normal";
    case 1:
        return "state.warning";
    case 2:
        return "state.critical";
    case 4:
        return "state.no_thresholds";
    default:
        return "state.unavailable";
    }
}

// Replaces the placeholders {0}, {1} and {2} of format with the name, the value and the state word.
std::wstring FillTooltip(const std::wstring& format, const std::wstring& name, const std::wstring& value,
                         const std::wstring& state)
{
    const std::wstring* values[3] = {&name, &value, &state};
    std::wstring out;
    out.reserve(format.size() + name.size() + value.size() + state.size());
    for (std::size_t i = 0; i < format.size();) {
        const bool holder = format[i] == L'{' && i + 2 < format.size() && format[i + 2] == L'}' &&
                            format[i + 1] >= L'0' && format[i + 1] <= L'2';
        if (holder) {
            out += *values[format[i + 1] - L'0'];
            i += 3;
        } else {
            out += format[i];
            ++i;
        }
    }
    return out;
}

}  // namespace vitalis
