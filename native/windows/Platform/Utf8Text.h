#pragma once
// UTF-8 to UTF-16 for the text the core sends (names, values and labels of the panels). Win32 conversion only: no window
// and no drawing, so tests.exe links it.

#include <string>

namespace vitalis {

// UTF-8 to UTF-16. Empty for empty or invalid input.
std::wstring Utf8ToUtf16(const std::string& text);

}  // namespace vitalis
