#include "NetProcessCard.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <limits>
#include <string>
#include <vector>

namespace vitalis {
namespace {

// The em dash of a direction the core left out (U+2014).
constexpr wchar_t kEmDash[] = L"\u2014";

// UTF-8 to UTF-16 for a name or a rate from the core. Empty for empty or invalid input.
std::wstring Utf16(const std::string& text)
{
    if (text.empty() || text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, out.data(), size) <= 0) {
        return {};
    }
    return out;
}

// A direction text of the core, or the em dash when it is empty.
std::wstring DirectionText(const std::string& text)
{
    const std::wstring value = Utf16(text);
    return value.empty() ? std::wstring(kEmDash) : value;
}

}  // namespace

bool ShowNetProcessCard(const PanelData& data, bool processListPossible)
{
    return processListPossible && data.processListSent && !data.netProcessesReason.has_value();
}

std::vector<NetProcessLine> NetProcessLines(const PanelData& data, std::size_t maxRows)
{
    std::vector<NetProcessLine> lines;
    for (const PanelNetProcess& process : data.netProcesses) {
        if (lines.size() >= maxRows) {
            break;
        }
        NetProcessLine line;
        line.name = Utf16(process.name);
        line.received = DirectionText(process.downText);
        line.sent = DirectionText(process.upText);
        lines.push_back(line);
    }
    return lines;
}

}  // namespace vitalis
