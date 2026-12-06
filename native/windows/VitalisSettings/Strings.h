// Text lookup for the settings window. The text comes from the STRINGTABLE of VitalisSettings.exe, generated from
// native/windows/Strings/<locale>/*.resw by tools/windows/resw-to-rc.ps1. Callers pass the ids of StringIds.h
// (vitalis::strings::IDS_...), so a key that does not exist fails to compile.
#pragma once

#include <string>

namespace vitalis::settings {

// Returns the text of a string id in the language of the system UI (pt-BR or en-US). When that language has no
// entry, the pt-BR text is used. A missing id returns "[<id>]" so the gap is visible. Never throws.
std::wstring Str(unsigned id);

}  // namespace vitalis::settings
