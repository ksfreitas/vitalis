#include "MemoryHardwareText.h"

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace vitalis {
namespace {

// The bytes of one GiB.
constexpr double kBytesPerGiB = 1073741824.0;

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
    std::optional<std::uint64_t> installed;
    if (hardware && hardware->installedBytes) {
        installed = hardware->installedBytes;
    } else if (totalBytes && *totalBytes > 0) {
        installed = totalBytes;
    }

    std::wstring line;
    const auto append = [&line](const std::wstring& part) {
        if (part.empty()) {
            return;
        }
        if (!line.empty()) {
            line += L" ";
        }
        line += part;
    };
    if (installed) {
        append(FormatInstalledGiB(*installed, style) + L" " + units.gib);
    }
    if (hardware) {
        // The type is the core's word (DDR5 and the like), shown as it is. The core sends ASCII for it.
        if (!hardware->type.empty()) {
            std::wstring type;
            for (const char unit : hardware->type) {
                type += static_cast<wchar_t>(static_cast<unsigned char>(unit));
            }
            append(type);
        }
        if (hardware->speedMts && *hardware->speedMts > 0) {
            append(FormatInteger(*hardware->speedMts, style) + L" " + units.mts);
        }
    }
    return line;
}

}  // namespace vitalis
