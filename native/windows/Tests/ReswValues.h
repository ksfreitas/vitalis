#pragma once
// Reads the text of one key of a .resw file of native/windows/Strings, for the tests that check text in both languages.
// The folder is found by walking up from the test executable, as strings_parity_tests.cpp does, so the tests run from
// any build root. Values are decoded from UTF-8.
#include <windows.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace vitalis_test {

namespace reswdetail {

// The Strings folder of the repository, or an empty path when the walk finds none.
inline std::filesystem::path StringsFolder()
{
    namespace fs = std::filesystem;
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    buffer.resize(length);
    for (fs::path dir = fs::path(buffer).parent_path(); !dir.empty(); dir = dir.parent_path()) {
        const fs::path strings = dir / "native" / "windows" / "Strings";
        if (fs::is_directory(strings)) {
            return strings;
        }
        if (dir == dir.root_path()) {
            break;
        }
    }
    return {};
}

inline std::wstring DecodeUtf8(const std::string& utf8)
{
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), size);
    return out;
}

}  // namespace reswdetail

// The text of key in <locale>\<file>, for example ReswValue("pt-BR", "Settings.About.resw", "settings.about.version").
// Empty when the folder, the file or the key is missing, so a test that compares against it fails loudly.
inline std::wstring ReswValue(const char* locale, const char* file, const char* key)
{
    const std::filesystem::path strings = reswdetail::StringsFolder();
    if (strings.empty()) {
        // No Strings folder found: no relative path is opened, so the check that uses the value fails.
        return {};
    }
    const std::filesystem::path path = strings / locale / file;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    std::stringstream buffer;
    buffer << in.rdbuf();
    const std::string text = buffer.str();

    const std::string nameAttribute = std::string("<data name=\"") + key + "\"";
    const std::size_t entry = text.find(nameAttribute);
    if (entry == std::string::npos) {
        return {};
    }
    const std::string open = "<value>";
    const std::string close = "</value>";
    const std::size_t begin = text.find(open, entry);
    const std::size_t end = text.find(close, begin == std::string::npos ? entry : begin);
    if (begin == std::string::npos || end == std::string::npos) {
        return {};
    }
    return reswdetail::DecodeUtf8(text.substr(begin + open.size(), end - begin - open.size()));
}

}  // namespace vitalis_test
