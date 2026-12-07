// Tests of the rules of one row of the Disks page (Platform/DisksRowModel): the used space and its text in both languages,
// the label check and the live label, the Add and Remove rules, the first free volume, and the tray icon of a row
// (Platform/DiskChipIcon). The usage of a volume is read through Platform/VolumeUsageReader.
#include "TestHarness.h"

#include "Platform/DiskChipIcon.h"
#include "Platform/DisksRowModel.h"
#include "Platform/NumberFormat.h"
#include "Platform/VolumeUsageReader.h"

#include <windows.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace {

constexpr std::uint64_t kGiB = 1073741824ull;

// The texts of the Disks page, as Settings.Disks.resw has them.
const std::wstring kUsagePtBr = L"{0}% ocupado \u00B7 {1} livres de {2}";
const std::wstring kUsageEnUs = L"{0}% used \u00B7 {1} free of {2}";
const std::wstring kUnavailablePtBr = L"Indispon\u00EDvel";
const std::wstring kUnavailableEnUs = L"Unavailable";
const std::wstring kBarPtBr = L"Ocupado {0}%";
const std::wstring kBarEnUs = L"{0}% used";

vitalis::VolumeUsage Known(std::uint64_t total, std::uint64_t free)
{
    vitalis::VolumeUsage usage;
    usage.known = true;
    usage.totalBytes = total;
    usage.freeBytes = free;
    return usage;
}

}  // namespace

// ---- Used space

TEST(disks_used_fraction_is_the_used_share_of_the_volume)
{
    CHECK_EQ(vitalis::UsedFraction(Known(1000, 250)), 0.75);
    CHECK_EQ(vitalis::UsedFraction(Known(1000, 1000)), 0.0);
    CHECK_EQ(vitalis::UsedFraction(Known(1000, 0)), 1.0);
}

TEST(disks_used_fraction_is_clamped_between_zero_and_one)
{
    // Free space above the total (a volume that changed under the read) counts as nothing used, never as a negative share.
    CHECK_EQ(vitalis::UsedFraction(Known(100, 200)), 0.0);
    CHECK_EQ(vitalis::ClampFraction(-0.5), 0.0);
    CHECK_EQ(vitalis::ClampFraction(1.5), 1.0);
    CHECK_EQ(vitalis::ClampFraction(0.25), 0.25);
    CHECK_EQ(vitalis::ClampFraction(std::numeric_limits<double>::quiet_NaN()), 0.0);
}

TEST(disks_used_fraction_is_zero_when_unknown_or_empty)
{
    vitalis::VolumeUsage unknown;
    unknown.totalBytes = 1000;
    unknown.freeBytes = 0;
    CHECK_EQ(vitalis::UsedFraction(unknown), 0.0);
    CHECK_EQ(vitalis::UsedFraction(Known(0, 0)), 0.0);
}

TEST(disks_used_percent_rounds_half_up)
{
    CHECK_EQ(vitalis::UsedPercent(Known(1000, 250)), 75);
    CHECK_EQ(vitalis::UsedPercent(Known(8, 1)), 88);   // 87.5 rounds up
    CHECK_EQ(vitalis::UsedPercent(Known(8, 7)), 13);   // 12.5 rounds up
    CHECK_EQ(vitalis::UsedPercent(Known(3, 1)), 67);   // 66.67 rounds to 67
    CHECK_EQ(vitalis::UsedPercent(vitalis::VolumeUsage{}), 0);
}

TEST(disks_usage_line_in_pt_br_has_percent_and_binary_sizes)
{
    // 588 of 1000 GiB used: 59 percent, 412 GiB free of 1.000 GiB, with the Brazilian separators.
    const std::wstring line = vitalis::UsageLine(Known(1000 * kGiB, 412 * kGiB), kUsagePtBr, kUnavailablePtBr,
                                                 vitalis::PortugueseBrazilStyle());
    CHECK_EQ(line, std::wstring(L"59% ocupado \u00B7 412 GiB livres de 1.000 GiB"));
}

TEST(disks_usage_line_in_en_us_has_percent_and_binary_sizes)
{
    const std::wstring line = vitalis::UsageLine(Known(1000 * kGiB, 412 * kGiB), kUsageEnUs, kUnavailableEnUs,
                                                 vitalis::EnglishUnitedStatesStyle());
    CHECK_EQ(line, std::wstring(L"59% used \u00B7 412 GiB free of 1,000 GiB"));
}

TEST(disks_usage_line_uses_the_decimal_mark_of_the_language)
{
    // 94.3 GiB free: one decimal in the locale's mark, and the whole total has none.
    const std::uint64_t free = 943 * kGiB / 10;
    const std::wstring pt = vitalis::UsageLine(Known(512 * kGiB, free), kUsagePtBr, kUnavailablePtBr,
                                               vitalis::PortugueseBrazilStyle());
    const std::wstring en = vitalis::UsageLine(Known(512 * kGiB, free), kUsageEnUs, kUnavailableEnUs,
                                               vitalis::EnglishUnitedStatesStyle());
    CHECK_EQ(pt, std::wstring(L"82% ocupado \u00B7 94,3 GiB livres de 512 GiB"));
    CHECK_EQ(en, std::wstring(L"82% used \u00B7 94.3 GiB free of 512 GiB"));
}

TEST(disks_usage_line_of_an_unavailable_volume_is_the_unavailable_text)
{
    CHECK_EQ(vitalis::UsageLine(vitalis::VolumeUsage{}, kUsagePtBr, kUnavailablePtBr, vitalis::PortugueseBrazilStyle()),
             std::wstring(L"Indispon\u00EDvel"));
    CHECK_EQ(vitalis::UsageLine(vitalis::VolumeUsage{}, kUsageEnUs, kUnavailableEnUs, vitalis::EnglishUnitedStatesStyle()),
             std::wstring(L"Unavailable"));
}

TEST(disks_usage_bar_name_carries_the_percent_in_both_languages)
{
    CHECK_EQ(vitalis::UsageBarName(kBarPtBr, 38), std::wstring(L"Ocupado 38%"));
    CHECK_EQ(vitalis::UsageBarName(kBarEnUs, 38), std::wstring(L"38% used"));
}

// ---- Tray label

TEST(disks_label_trim_removes_white_space_at_both_ends)
{
    CHECK_EQ(vitalis::TrimLabel(L"  D: "), std::wstring(L"D:"));
    CHECK_EQ(vitalis::TrimLabel(L"\tSSD\r\n"), std::wstring(L"SSD"));
    CHECK_EQ(vitalis::TrimLabel(L" \t "), std::wstring());
}

TEST(disks_label_length_counts_characters_not_code_units)
{
    CHECK_EQ(vitalis::LabelCharCount(L"AB"), std::size_t{ 2 });
    // U+1D49C is one character and two UTF-16 code units.
    CHECK_EQ(vitalis::LabelCharCount(L"A\U0001D49C"), std::size_t{ 2 });
    CHECK_EQ(vitalis::LabelCharCount(L""), std::size_t{ 0 });
}

TEST(disks_label_check_accepts_one_to_four_characters)
{
    CHECK(vitalis::CheckLabel(L"C") == vitalis::LabelCheck::Valid);
    CHECK(vitalis::CheckLabel(L"SSD") == vitalis::LabelCheck::Valid);
    CHECK(vitalis::CheckLabel(L"ABCD") == vitalis::LabelCheck::Valid);
    CHECK(vitalis::CheckLabel(L" D: ") == vitalis::LabelCheck::Valid);
}

TEST(disks_label_check_rejects_empty_and_too_long)
{
    CHECK(vitalis::CheckLabel(L"") == vitalis::LabelCheck::Empty);
    CHECK(vitalis::CheckLabel(L"   ") == vitalis::LabelCheck::Empty);
    CHECK(vitalis::CheckLabel(L"ABCDE") == vitalis::LabelCheck::TooLong);
    // Five characters, even when the code units are fewer than five.
    CHECK(vitalis::CheckLabel(L"ABCD\U0001D49C") == vitalis::LabelCheck::TooLong);
}

TEST(disks_live_label_follows_the_field_while_it_is_valid)
{
    CHECK_EQ(vitalis::LivePreviewLabel(L"  d: ", L"SSD", L"?"), std::wstring(L"d:"));
    CHECK_EQ(vitalis::LivePreviewLabel(L"X", L"SSD", L"?"), std::wstring(L"X"));
}

TEST(disks_live_label_shows_a_placeholder_when_empty_and_the_stored_label_when_too_long)
{
    CHECK_EQ(vitalis::LivePreviewLabel(L"", L"SSD", L"?"), std::wstring(L"?"));
    CHECK_EQ(vitalis::LivePreviewLabel(L"   ", L"SSD", L"?"), std::wstring(L"?"));
    CHECK_EQ(vitalis::LivePreviewLabel(L"ABCDE", L"D:", L"?"), std::wstring(L"D:"));
}

TEST(disks_live_label_takes_the_empty_placeholder_from_the_caller)
{
    // The placeholder is the caller's string (the string table), so the rule never adds a text of its own.
    CHECK_EQ(vitalis::LivePreviewLabel(L"", L"SSD", L"-"), std::wstring(L"-"));
    CHECK_EQ(vitalis::LivePreviewLabel(L"  ", L"SSD", L"-"), std::wstring(L"-"));
    CHECK_EQ(vitalis::LivePreviewLabel(L"X", L"SSD", L"-"), std::wstring(L"X"));
    CHECK_EQ(vitalis::LivePreviewLabel(L"ABCDE", L"D:", L"-"), std::wstring(L"D:"));
}

// ---- Add and Remove

TEST(disks_add_is_enabled_below_the_limit_with_a_free_volume)
{
    CHECK(vitalis::AddAvailability(0, true) == vitalis::AddState::Enabled);
    CHECK(vitalis::AddAvailability(7, true) == vitalis::AddState::Enabled);
    CHECK_EQ(vitalis::kMaxMonitoredDisks, std::size_t{ 8 });
}

TEST(disks_add_says_the_limit_is_reached_at_eight_disks)
{
    CHECK(vitalis::AddAvailability(8, true) == vitalis::AddState::LimitReached);
    // The limit is the reason even when no volume is free as well.
    CHECK(vitalis::AddAvailability(8, false) == vitalis::AddState::LimitReached);
}

TEST(disks_add_says_every_volume_is_monitored_when_none_is_free)
{
    CHECK(vitalis::AddAvailability(3, false) == vitalis::AddState::NoFreeVolume);
    CHECK(vitalis::AddAvailability(0, false) == vitalis::AddState::NoFreeVolume);
}

TEST(disks_remove_keeps_the_system_disk)
{
    CHECK(!vitalis::CanRemoveDisk(vitalis::kSystemDiskSlot));
    CHECK_EQ(vitalis::kSystemDiskSlot, 0);
    CHECK(vitalis::CanRemoveDisk(1));
    CHECK(vitalis::CanRemoveDisk(7));
}

TEST(disks_first_free_volume_is_the_first_one_no_disk_monitors)
{
    CHECK_EQ(vitalis::FirstFreeVolume({ true, false, true }), 1);
    CHECK_EQ(vitalis::FirstFreeVolume({ false, true }), 0);
    CHECK_EQ(vitalis::FirstFreeVolume({ true, true }), -1);
    CHECK_EQ(vitalis::FirstFreeVolume({}), -1);
}

// ---- Volume usage reading

TEST(disks_volume_usage_of_the_system_drive_is_known)
{
    wchar_t directory[260] = {};
    const UINT length = GetSystemDirectoryW(directory, 260);
    CHECK(length >= 3);
    const std::wstring root = std::wstring(directory, 3);  // "C:\"
    const vitalis::VolumeUsage usage = vitalis::ReadVolumeUsage(root);
    CHECK(usage.known);
    CHECK(usage.totalBytes > 0);
    CHECK(usage.freeBytes <= usage.totalBytes);
}

TEST(disks_volume_usage_of_a_missing_volume_is_unknown)
{
    const vitalis::VolumeUsage usage =
        vitalis::ReadVolumeUsage(L"\\\\?\\Volume{00000000-0000-0000-0000-000000000000}\\");
    CHECK(!usage.known);
    CHECK_EQ(vitalis::UsedFraction(usage), 0.0);
}

// ---- Tray icon of a row

TEST(disks_chip_is_a_32_px_bar_with_the_label)
{
    const vitalis::TrayIconSpec spec = vitalis::DiskChipSpec(L"D:", Known(1000, 250), 70.0, 90.0, true, false);
    CHECK_EQ(spec.label, std::wstring(L"D:"));
    CHECK(spec.style == vitalis::TrayIconSpec::Style::Bar);
    CHECK_EQ(spec.sizePx, vitalis::kDiskChipIconPx);
    CHECK_EQ(spec.sizePx, std::uint32_t{ 32 });
    CHECK(spec.alertColor);
    CHECK(!spec.lightTaskbar);
    CHECK(std::fabs(spec.level - 0.75f) < 0.001f);
}

TEST(disks_chip_state_follows_the_disk_thresholds)
{
    // 75 percent used: at or above warn (70), below crit (90).
    CHECK_EQ(vitalis::DiskChipSpec(L"D:", Known(1000, 250), 70.0, 90.0, true, false).state, std::uint8_t{ 1 });
    // 95 percent used: at or above crit.
    CHECK_EQ(vitalis::DiskChipSpec(L"D:", Known(1000, 50), 70.0, 90.0, true, false).state, std::uint8_t{ 2 });
    // 10 percent used: below warn.
    CHECK_EQ(vitalis::DiskChipSpec(L"D:", Known(1000, 900), 70.0, 90.0, true, false).state, std::uint8_t{ 0 });
    // A row without its thresholds is normal (0), as the core's state for a value without thresholds.
    CHECK_EQ(vitalis::DiskChipSpec(L"D:", Known(1000, 250), std::nullopt, std::nullopt, true, false).state,
             std::uint8_t{ 0 });
}

TEST(disks_chip_state_thresholds_are_inclusive_and_need_both_limits)
{
    // Exactly 70 percent used is at warn (the comparison is at or above); exactly 90 percent is at crit.
    CHECK_EQ(vitalis::DiskChipSpec(L"D:", Known(1000, 300), 70.0, 90.0, true, false).state, std::uint8_t{ 1 });
    CHECK_EQ(vitalis::DiskChipSpec(L"D:", Known(1000, 100), 70.0, 90.0, true, false).state, std::uint8_t{ 2 });
    // One limit alone gives the normal state, at 75 percent used.
    CHECK_EQ(vitalis::DiskChipSpec(L"D:", Known(1000, 250), 70.0, std::nullopt, true, false).state, std::uint8_t{ 0 });
    CHECK_EQ(vitalis::DiskChipSpec(L"D:", Known(1000, 250), std::nullopt, 90.0, true, false).state, std::uint8_t{ 0 });
}

TEST(disks_chip_of_an_unavailable_volume_shows_no_bar)
{
    const vitalis::TrayIconSpec spec = vitalis::DiskChipSpec(L"D:", vitalis::VolumeUsage{}, 70.0, 90.0, true, true);
    CHECK_EQ(spec.state, std::uint8_t{ 3 });
    CHECK(std::fabs(spec.level) < 0.001f);
    CHECK(spec.lightTaskbar);
}

TEST(disks_chip_of_a_known_empty_volume_shows_no_bar_like_the_usage_line)
{
    // A known volume with no size: the usage line says unavailable, so the chip shows no bar either.
    const vitalis::TrayIconSpec spec = vitalis::DiskChipSpec(L"D:", Known(0, 0), 70.0, 90.0, true, false);
    CHECK_EQ(spec.state, std::uint8_t{ 3 });
    CHECK(std::fabs(spec.level) < 0.001f);
    CHECK_EQ(vitalis::UsageLine(Known(0, 0), kUsagePtBr, kUnavailablePtBr, vitalis::PortugueseBrazilStyle()),
             kUnavailablePtBr);
}
