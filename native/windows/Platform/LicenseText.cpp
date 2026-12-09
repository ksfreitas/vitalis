// The reading of the third-party license notices. See LicenseText.h for the contract of each function.
#include "LicenseText.h"

#include "Utf8Text.h"

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

namespace vitalis::settings {

namespace {

// The UTF-8 byte order mark (EF BB BF) that some editors write at the start of a file.
constexpr std::string_view kUtf8ByteOrderMark{ "\xEF\xBB\xBF", 3 };

// The file is read in chunks of this many bytes.
constexpr std::size_t kChunkBytes = 4096;

bool HasByteOrderMark(const std::string& bytes)
{
    return std::string_view(bytes).substr(0, kUtf8ByteOrderMark.size()) == kUtf8ByteOrderMark;
}

// Every line ending becomes one carriage return: CRLF and LF both give CR. A lone CR is kept as it is.
std::wstring NormalizeLineEndings(const std::wstring& text)
{
    std::wstring out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const wchar_t c = text[i];
        if (c == L'\n') {
            out.push_back(L'\r');
        }
        else if (c == L'\r') {
            out.push_back(L'\r');
            if (i + 1 < text.size() && text[i + 1] == L'\n') {
                ++i;
            }
        }
        else {
            out.push_back(c);
        }
    }
    return out;
}

// Reads the bytes of a file into bytes. Returns false when the file cannot be opened or a read fails.
bool ReadBytes(const std::filesystem::path& file, std::string& bytes)
{
    std::ifstream stream(file, std::ios::binary);
    if (!stream) {
        return false;
    }
    char chunk[kChunkBytes]{};
    while (stream.read(chunk, static_cast<std::streamsize>(kChunkBytes)) || stream.gcount() > 0) {
        bytes.append(chunk, static_cast<std::size_t>(stream.gcount()));
    }
    return !stream.bad();
}

}  // namespace

std::filesystem::path LicenseFileIn(const std::filesystem::path& licensesFolder)
{
    return licensesFolder / L"THIRD-PARTY-NOTICES.md";
}

std::wstring ReadLicenseText(const std::filesystem::path& file)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error)) {
        return {};
    }
    // The size is checked before the file is read, so an oversized file is never loaded on the UI thread.
    const std::uintmax_t size = std::filesystem::file_size(file, error);
    if (error || size > kLicenseTextMaxBytes) {
        return {};
    }
    std::string bytes;
    if (!ReadBytes(file, bytes) || bytes.empty()) {
        return {};
    }
    if (HasByteOrderMark(bytes)) {
        bytes.erase(0, kUtf8ByteOrderMark.size());
    }
    // Utf8ToUtf16 gives an empty text for empty and for invalid UTF-8, so both come out empty here.
    return NormalizeLineEndings(vitalis::Utf8ToUtf16(bytes));
}

}  // namespace vitalis::settings
