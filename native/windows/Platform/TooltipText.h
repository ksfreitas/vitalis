#pragma once
// Tooltip text of an indicator, shared by the tray icons (TrayModel) and the taskbar widget (TaskbarHost). Both name an
// indicator, its value and its state in the same tooltip format: the name key and the state key pick the strings of the
// string table, and FillTooltip puts them into the "tooltip.format" text. Pure: no string table is read here; the caller
// looks the keys up.

#include "CoreJson.h"

#include <cstdint>
#include <string>

namespace vitalis {

// The module code of a slot: its module code, or else the prefix of the indicator id ("disk" for "disk:0").
std::string ModuleOf(const LayoutSlot& slot);

// The string-table key of the name of a slot: "module.<code>.name", and the network names for net.down and net.up.
std::string NameKey(const LayoutSlot& slot);

// The string-table key of the state word of a reading state (VtState). Unknown codes read as unavailable.
std::string StateKey(std::uint8_t state);

// Replaces the placeholders {0}, {1} and {2} of format with the name, the value and the state word. A placeholder is a
// brace, one digit from 0 to 2 and a closing brace; any other text is copied as it is.
std::wstring FillTooltip(const std::wstring& format, const std::wstring& name, const std::wstring& value,
                         const std::wstring& state);

}  // namespace vitalis
