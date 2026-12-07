#pragma once
// The subtitle of the Memory panel header: the installed memory, its type and its configured speed, for example
// "64 GiB DDR5 6.000 MT/s" in the pt-BR style. Pure: the words of the units come from the caller (the string table).
// The CAS latency is not part of the line: Windows does not expose it without a driver (contracts.md, "hardware").

#include "CoreJson.h"
#include "CpuSubtitleText.h"
#include "NumberFormat.h"

#include <cstdint>
#include <optional>
#include <string>

namespace vitalis {

// The unit words of the line, from the string table: "GiB" and "MT/s".
struct MemoryUnits {
    std::wstring gib;
    std::wstring mts;
};

// The installed size as a number in GiB (2^30 bytes): no decimal when the size is whole at one decimal place (64, 63.96
// gives 64), otherwise one decimal in the locale's mark (1,5). The unit word is not part of the text.
std::wstring FormatInstalledGiB(std::uint64_t bytes, const NumberStyle& style);

// The subtitle: the size, the type and the configured speed, separated by spaces. The size is the installed bytes of the
// hardware; without them it is totalBytes when the caller has a total, and it is left out otherwise. The type is left
// out when the core sent none, the speed when it is unknown. Without any part the line is empty.
std::wstring ComposeMemorySubtitle(const std::optional<PanelMemoryHardware>& hardware,
                                   std::optional<std::uint64_t> totalBytes, const NumberStyle& style,
                                   const MemoryUnits& units);

// The same line cut to maxWidth (measure gives the width of a text in the subtitle style): when the whole line is wider, the
// type is left out first, then the speed; the size is never cut, so it stays even when it is wider than maxWidth.
std::wstring FitMemorySubtitle(const std::optional<PanelMemoryHardware>& hardware,
                               std::optional<std::uint64_t> totalBytes, const NumberStyle& style,
                               const MemoryUnits& units, float maxWidth, const TextWidth& measure);

}  // namespace vitalis
