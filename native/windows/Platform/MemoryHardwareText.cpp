#include "MemoryHardwareText.h"

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace vitalis {
namespace {

// The bytes of one GiB.
constexpr double kBytesPerGiB = 1073741824.0;

// The three parts of the line, each empty when it is left out: the size with its unit, the type and the speed with its unit.
struct MemoryParts {
    std::wstring size;
    std::wstring type;
    std::wstring speed;
};

MemoryParts PartsOf(const std::optional<PanelMemoryHardware>& hardware, std::optional<std::uint64_t> totalBytes,
                    const NumberStyle& style, const MemoryUnits& units)
{
    // A zero size is no size, as a zero total is none: the total stands in, or the size is left out.
    std::optional<std::uint64_t> installed;
    if (hardware && hardware->installedBytes && *hardware->installedBytes > 0) {
        installed = hardware->installedBytes;
    } else if (totalBytes && *totalBytes > 0) {
        installed = totalBytes;
    }

    MemoryParts parts;
    if (installed) {
        parts.size = FormatInstalledGiB(*installed, style) + L" " + units.gib;
    }
    if (hardware) {
        // The type is the core's word (DDR5 and the like), shown as it is. The core sends ASCII for it.
        for (const char unit : hardware->type) {
            parts.type += static_cast<wchar_t>(static_cast<unsigned char>(unit));
        }
        if (hardware->speedMts && *hardware->speedMts > 0) {
            parts.speed = FormatInteger(*hardware->speedMts, style) + L" " + units.mts;
        }
    }
    return parts;
}

// The non-empty parts joined with spaces.
std::wstring Join(const std::vector<std::wstring>& parts)
{
    std::wstring line;
    for (const std::wstring& part : parts) {
        if (part.empty()) {
            continue;
        }
        if (!line.empty()) {
            line += L" ";
        }
        line += part;
    }
    return line;
}

}  // namespace

std::wstring FormatInstalledGiB(std::uint64_t bytes, const NumberStyle& style)
{
    const double gib = static_cast<double>(bytes) / kBytesPerGiB;
    // Whole at one decimal place: the tenths are a multiple of ten.
    const long long tenths = std::llround(gib * 10.0);
    const int decimals = tenths % 10 == 0 ? 0 : 1;
    return FormatNumber(gib, decimals, style);
}

std::wstring ComposeMemorySubtitle(const std::optional<PanelMemoryHardware>& hardware,
                                   std::optional<std::uint64_t> totalBytes, const NumberStyle& style,
                                   const MemoryUnits& units)
{
    const MemoryParts parts = PartsOf(hardware, totalBytes, style, units);
    return Join({parts.size, parts.type, parts.speed});
}

std::wstring FitMemorySubtitle(const std::optional<PanelMemoryHardware>& hardware,
                               std::optional<std::uint64_t> totalBytes, const NumberStyle& style,
                               const MemoryUnits& units, float maxWidth, const TextWidth& measure)
{
    const MemoryParts parts = PartsOf(hardware, totalBytes, style, units);
    // The whole line, then without the type, then without the speed: the size is what stays.
    const std::wstring whole = Join({parts.size, parts.type, parts.speed});
    if (measure(whole) <= maxWidth) {
        return whole;
    }
    const std::wstring withoutType = Join({parts.size, parts.speed});
    if (measure(withoutType) <= maxWidth) {
        return withoutType;
    }
    return parts.size;
}

}  // namespace vitalis
