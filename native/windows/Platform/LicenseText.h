#pragma once
// The third-party license notices that the About page of the settings window shows in a dialog. The file is read from the
// licenses folder beside VitalisSettings.exe, with Win32 calls only: no window and no drawing, so tests.exe links it.
#include <cstddef>
#include <filesystem>
#include <string>

namespace vitalis::settings {

// The notices file inside the licenses folder: folder / THIRD-PARTY-NOTICES.md.
std::filesystem::path LicenseFileIn(const std::filesystem::path& licensesFolder);

// The largest license file that is read, in bytes. A bigger file is not read at all, and its text is empty.
constexpr std::size_t kLicenseTextMaxBytes = 1024 * 1024;

// The text of a license file for a text box. A UTF-8 byte order mark is dropped, the text is converted from UTF-8, and
// every line ending (CRLF or LF) becomes one carriage return, the line break of the WinUI TextBox. The result is empty
// when the file is missing, unreadable, empty or larger than kLicenseTextMaxBytes, and when its bytes are not valid UTF-8.
std::wstring ReadLicenseText(const std::filesystem::path& file);

}  // namespace vitalis::settings
