#include "DisksRowModel.h"

#include "DiskSubtitleText.h"

#include <algorithm>
#include <cmath>

namespace vitalis {
namespace {

// Replaces {0}, {1}, ... in pattern with values, in order, at every occurrence of each token.
std::wstring Fill(const std::wstring& pattern, const std::vector<std::wstring>& values)
{
    std::wstring result = pattern;
    for (std::size_t index = 0; index < values.size(); ++index) {
        const std::wstring token = L"{" + std::to_wstring(index) + L"}";
        for (std::size_t at = result.find(token); at != std::wstring::npos;
             at = result.find(token, at + values[index].size())) {
            result.replace(at, token.size(), values[index]);
        }
    }
    return result;
}

// The free space of the volume, never more than its total (a volume that changed under the read has no negative use).
std::uint64_t FreeOf(const VolumeUsage& usage)
{
    return std::min(usage.freeBytes, usage.totalBytes);
}

}  // namespace

double ClampFraction(double value)
{
    if (!(value >= 0.0)) {  // also true for NaN
        return 0.0;
    }
    return value > 1.0 ? 1.0 : value;
}

double UsedFraction(const VolumeUsage& usage)
{
    if (!usage.known || usage.totalBytes == 0) {
        return 0.0;
    }
    const std::uint64_t used = usage.totalBytes - FreeOf(usage);
    return ClampFraction(static_cast<double>(used) / static_cast<double>(usage.totalBytes));
}

int UsedPercent(const VolumeUsage& usage)
{
    return static_cast<int>(std::floor(UsedFraction(usage) * 100.0 + 0.5));
}

std::wstring UsageLine(const VolumeUsage& usage, const std::wstring& pattern, const std::wstring& unavailable,
                       const NumberStyle& style)
{
    if (!usage.known || usage.totalBytes == 0) {
        return unavailable;
    }
    return Fill(pattern, { FormatInteger(UsedPercent(usage), style), FormatBinaryBytes(FreeOf(usage), style),
                           FormatBinaryBytes(usage.totalBytes, style) });
}

std::wstring UsageBarName(const std::wstring& pattern, int percent)
{
    return Fill(pattern, { std::to_wstring(percent) });
}

std::size_t LabelCharCount(std::wstring_view text)
{
    std::size_t count = 0;
    for (const wchar_t c : text) {
        if (c < 0xDC00 || c > 0xDFFF) {
            ++count;
        }
    }
    return count;
}

std::wstring TrimLabel(std::wstring_view text)
{
    const std::size_t first = text.find_first_not_of(L" \t\r\n");
    if (first == std::wstring_view::npos) {
        return {};
    }
    const std::size_t last = text.find_last_not_of(L" \t\r\n");
    return std::wstring(text.substr(first, last - first + 1));
}

LabelCheck CheckLabel(std::wstring_view text)
{
    const std::wstring trimmed = TrimLabel(text);
    const std::size_t length = LabelCharCount(trimmed);
    if (length == 0) {
        return LabelCheck::Empty;
    }
    return length > kMaxTrayLabelChars ? LabelCheck::TooLong : LabelCheck::Valid;
}

std::wstring LivePreviewLabel(std::wstring_view typed, std::wstring_view stored, std::wstring_view placeholder)
{
    switch (CheckLabel(typed)) {
    case LabelCheck::Valid:
        return TrimLabel(typed);
    case LabelCheck::Empty:
        return std::wstring(placeholder);
    case LabelCheck::TooLong:
        break;
    }
    return std::wstring(stored);
}

std::wstring LivePreviewLabel(std::wstring_view typed, std::wstring_view stored)
{
    // Only the legacy callers reach this text; it goes away with them.
    return LivePreviewLabel(typed, stored, L"?");
}

AddState AddAvailabilityOf(std::size_t disks, bool anyVolume, bool freeVolume)
{
    if (disks >= kMaxMonitoredDisks) {
        return AddState::LimitReached;
    }
    if (!anyVolume) {
        return AddState::NoVolumes;
    }
    if (!freeVolume) {
        return AddState::NoFreeVolume;
    }
    return AddState::Enabled;
}

AddState AddAvailability(std::size_t disks, bool freeVolume)
{
    return AddAvailabilityOf(disks, true, freeVolume);
}

bool DiskVolumeDisconnected(bool volumesKnown, bool volumeListed, bool volumeIdEmpty)
{
    return volumesKnown && !volumeIdEmpty && !volumeListed;
}

bool CanRemoveDisk(int slot)
{
    return slot != kSystemDiskSlot;
}

int FirstFreeVolume(const std::vector<bool>& monitored)
{
    for (std::size_t index = 0; index < monitored.size(); ++index) {
        if (!monitored[index]) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

}  // namespace vitalis
