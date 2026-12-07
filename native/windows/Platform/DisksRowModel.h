#pragma once
// Rules of one row of the Disks page of the settings window (VitalisSettings DisksPage): the used space of a volume and
// its text, the label check and the live label of the tray icon, the Add and Remove rules, and the first volume that no
// disk monitors. Pure: no WinUI and no Win32, so tests.exe checks the rules. The texts come from the caller (the string
// table), and the numbers follow the NumberStyle of the caller.

#include "NumberFormat.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vitalis {

// Most disks the settings list (the core's MAX_DISKS).
inline constexpr std::size_t kMaxMonitoredDisks = 8;
// Slot of the system disk. It is never removed.
inline constexpr int kSystemDiskSlot = 0;
// Longest tray label, in characters (the core's MAX_DISK_LABEL_CHARS).
inline constexpr std::size_t kMaxTrayLabelChars = 4;

// The used space of one volume at the time it was read. known is false when the volume could not be read.
struct VolumeUsage {
    bool known = false;
    std::uint64_t totalBytes = 0;
    std::uint64_t freeBytes = 0;  // free space of the whole volume
};

// Clamps a fraction to 0 to 1. NaN gives 0.
double ClampFraction(double value);

// The used share of the volume, 0 to 1. Unknown usage and an empty volume give 0; free space above the total gives 0 used.
double UsedFraction(const VolumeUsage& usage);

// The used share in whole percent, rounded half up, 0 to 100.
int UsedPercent(const VolumeUsage& usage);

// The usage line of a row, e.g. "59% ocupado · 412 GiB livres de 1.000 GiB". pattern has {0} (the percent), {1} (the free
// space) and {2} (the total space); the sizes are formatted by FormatBinaryBytes in the style. Unknown usage gives the
// unavailable text.
std::wstring UsageLine(const VolumeUsage& usage, const std::wstring& pattern, const std::wstring& unavailable,
                       const NumberStyle& style);

// The accessible name of the usage bar, e.g. "Ocupado 59%": pattern has {0} (the percent).
std::wstring UsageBarName(const std::wstring& pattern, int percent);

// Characters as the core counts them: a low surrogate is the second half of one character.
std::size_t LabelCharCount(std::wstring_view text);

// The text without the white space (space, tab, CR, LF) at both ends.
std::wstring TrimLabel(std::wstring_view text);

// The check of a label, on the trimmed text: Valid is 1 to kMaxTrayLabelChars characters.
enum class LabelCheck { Valid, Empty, TooLong };
LabelCheck CheckLabel(std::wstring_view text);

// The label the tray icon shows while the field is edited: the trimmed text when it is valid, the placeholder when it is
// empty, and the stored label when it is too long. The caller passes the placeholder from its string table.
std::wstring LivePreviewLabel(std::wstring_view typed, std::wstring_view stored, std::wstring_view placeholder);
// LivePreviewLabel with the "?" placeholder. Kept for callers that have not moved to the string table yet; new callers use
// the overload above.
std::wstring LivePreviewLabel(std::wstring_view typed, std::wstring_view stored);

// The Add button: LimitReached at kMaxMonitoredDisks disks (checked first), NoVolumes when the volume list is unknown or
// lists no volume, NoFreeVolume when every listed volume is monitored, and Enabled otherwise.
enum class AddState { Enabled, LimitReached, NoFreeVolume, NoVolumes };
// anyVolume: the volume list lists at least one volume (false when it is unknown). freeVolume: a listed volume that no disk
// monitors.
AddState AddAvailabilityOf(std::size_t disks, bool anyVolume, bool freeVolume);
// AddAvailabilityOf for a list that is known and not empty.
AddState AddAvailability(std::size_t disks, bool freeVolume);

// A row whose volume is not in the list is disconnected. That is said only when the list was read: an unknown list says
// nothing about the volume. A system disk (empty volume id: the core resolves its volume at runtime) is never disconnected.
bool DiskVolumeDisconnected(bool volumesKnown, bool volumeListed, bool volumeIdEmpty);

// The Remove button: every slot except the system disk's.
bool CanRemoveDisk(int slot);

// Index of the first volume that no disk monitors, from monitored (one flag per volume, true when a disk monitors it), or -1.
int FirstFreeVolume(const std::vector<bool>& monitored);

}  // namespace vitalis
