#pragma once
// The subtitle of the Disk panel header (design ModuleDetails): the free space of the listed disks, "<free> dispon\u00edveis", and
// the rest of the line after " \u00b7 ". Pure: the words come from the caller (the string table), and the width of a text comes
// from a callback, so tests.exe checks the rules without DirectWrite.

#include "CpuSubtitleText.h"
#include "NumberFormat.h"

#include <cstdint>
#include <optional>
#include <string>

namespace vitalis {

// A byte count with binary units, as the core formats its byte texts (format_bytes): B, KiB, MiB, GiB, TiB or PiB, the largest
// unit whose rounded number stays below 1024; whole bytes have no decimal, any other unit one decimal in the locale's mark,
// and a whole number has no decimal (1,1 TiB, 94,3 GiB, 512 KiB, 1 MiB). The group separator follows the style.
std::wstring FormatBinaryBytes(std::uint64_t bytes, const NumberStyle& style);

// The words of the line, from the string table: the free space with its placeholder {0}, e.g. "{0} dispon\u00edveis", and the same
// for a sum with a disk left out, e.g. "ao menos {0} dispon\u00edveis".
struct DiskSubtitleWords {
    std::wstring freeFormat;
    std::wstring partialFormat;
};

// The subtitle. freeTotalBytes is the free space of the listed disks; without it the line is rest, as it is. partial is the
// flag of the core (a disk has no known free space and is left out of the sum). rest is the text after the free space ("" for
// none), and it is the part that is cut: when the line is wider than maxWidth, rest is cut with an ellipsis (U+2026), and the
// free space is never cut. Without room for any part of rest the line is the free space alone.
std::wstring ComposeDiskSubtitle(std::optional<std::uint64_t> freeTotalBytes, bool partial, const std::wstring& rest,
                                 const NumberStyle& style, const DiskSubtitleWords& words, float maxWidth,
                                 const TextWidth& measure);

}  // namespace vitalis
