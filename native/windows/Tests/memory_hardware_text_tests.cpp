// Tests for the Memory header subtitle (Platform/MemoryHardwareText): the installed size in GiB, the type as the core
// sends it and the configured speed, with each part left out when the core does not give it. Both number styles are
// checked with fixed styles, so the result does not depend on the machine's region.
#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/MemoryHardwareText.h"
#include "Platform/NumberFormat.h"

#include <cstdint>
#include <optional>
#include <string>

namespace {

constexpr std::uint64_t kGiB = 1073741824ull;

vitalis::MemoryUnits Units()
{
    vitalis::MemoryUnits units;
    units.gib = L"GiB";
    units.mts = L"MT/s";
    return units;
}

vitalis::PanelMemoryHardware Hardware(std::optional<std::uint64_t> bytes, const std::string& type,
                                      std::optional<std::int64_t> speed)
{
    vitalis::PanelMemoryHardware hardware;
    hardware.modules = 2;
    hardware.installedBytes = bytes;
    hardware.type = type;
    hardware.speedMts = speed;
    return hardware;
}

}  // namespace

TEST(memory_subtitle_full_line_in_portuguese_style)
{
    // The owner's machine: 64 GiB, DDR5 at 6000 MT/s.
    const std::wstring text = vitalis::ComposeMemorySubtitle(Hardware(64 * kGiB, "DDR5", 6000), std::nullopt,
                                                             vitalis::PortugueseBrazilStyle(), Units());
    CHECK_EQ(text, std::wstring(L"64 GiB DDR5 6.000 MT/s"));
}

TEST(memory_subtitle_full_line_in_english_style)
{
    const std::wstring text = vitalis::ComposeMemorySubtitle(Hardware(64 * kGiB, "DDR5", 6000), std::nullopt,
                                                             vitalis::EnglishUnitedStatesStyle(), Units());
    CHECK_EQ(text, std::wstring(L"64 GiB DDR5 6,000 MT/s"));
}

TEST(memory_subtitle_without_type_keeps_size_and_speed)
{
    const std::wstring text = vitalis::ComposeMemorySubtitle(Hardware(64 * kGiB, "", 6000), std::nullopt,
                                                             vitalis::PortugueseBrazilStyle(), Units());
    CHECK_EQ(text, std::wstring(L"64 GiB 6.000 MT/s"));
}

TEST(memory_subtitle_without_speed_keeps_size_and_type)
{
    const std::wstring text = vitalis::ComposeMemorySubtitle(Hardware(64 * kGiB, "DDR5", std::nullopt), std::nullopt,
                                                             vitalis::PortugueseBrazilStyle(), Units());
    CHECK_EQ(text, std::wstring(L"64 GiB DDR5"));
}

TEST(memory_subtitle_only_the_size_when_type_and_speed_are_absent)
{
    const std::wstring text = vitalis::ComposeMemorySubtitle(Hardware(64 * kGiB, "", std::nullopt), std::nullopt,
                                                             vitalis::EnglishUnitedStatesStyle(), Units());
    CHECK_EQ(text, std::wstring(L"64 GiB"));
}

TEST(memory_subtitle_without_installed_bytes_uses_the_total_when_given)
{
    // The SMBIOS sizes are missing: the total the shell already has gives the size, with the same GiB text.
    const std::wstring text = vitalis::ComposeMemorySubtitle(Hardware(std::nullopt, "DDR5", 6000), 16ull * kGiB,
                                                             vitalis::PortugueseBrazilStyle(), Units());
    CHECK_EQ(text, std::wstring(L"16 GiB DDR5 6.000 MT/s"));
}

TEST(memory_subtitle_without_installed_bytes_or_total_leaves_the_size_out)
{
    const std::wstring text = vitalis::ComposeMemorySubtitle(Hardware(std::nullopt, "DDR5", 6000), std::nullopt,
                                                             vitalis::PortugueseBrazilStyle(), Units());
    CHECK_EQ(text, std::wstring(L"DDR5 6.000 MT/s"));
}

TEST(memory_subtitle_total_alone_gives_the_size)
{
    const std::wstring text = vitalis::ComposeMemorySubtitle(std::nullopt, 16ull * kGiB,
                                                             vitalis::EnglishUnitedStatesStyle(), Units());
    CHECK_EQ(text, std::wstring(L"16 GiB"));
}

TEST(memory_subtitle_zero_installed_size_is_absent_like_a_zero_total)
{
    // A zero size from the hardware is no size: the total gives it, or the size is left out, as for a zero total.
    CHECK_EQ(vitalis::ComposeMemorySubtitle(Hardware(0ull, "DDR5", 6000), 16ull * kGiB, vitalis::PortugueseBrazilStyle(),
                                            Units()),
             std::wstring(L"16 GiB DDR5 6.000 MT/s"));
    CHECK_EQ(vitalis::ComposeMemorySubtitle(Hardware(0ull, "DDR5", 6000), std::nullopt, vitalis::PortugueseBrazilStyle(),
                                            Units()),
             std::wstring(L"DDR5 6.000 MT/s"));
}

TEST(memory_subtitle_zero_speed_is_left_out)
{
    CHECK_EQ(vitalis::ComposeMemorySubtitle(Hardware(64 * kGiB, "DDR5", 0), std::nullopt, vitalis::PortugueseBrazilStyle(),
                                            Units()),
             std::wstring(L"64 GiB DDR5"));
}

TEST(memory_subtitle_without_hardware_and_total_is_empty)
{
    CHECK_EQ(vitalis::ComposeMemorySubtitle(std::nullopt, std::nullopt, vitalis::PortugueseBrazilStyle(), Units()),
             std::wstring());
    // A zero total is no total.
    CHECK_EQ(vitalis::ComposeMemorySubtitle(std::nullopt, 0ull, vitalis::PortugueseBrazilStyle(), Units()),
             std::wstring());
}

TEST(memory_subtitle_size_has_one_decimal_only_when_not_whole)
{
    // 1.5 GiB is not whole: one decimal in the locale's mark.
    const std::uint64_t oneAndAHalf = kGiB + kGiB / 2;
    CHECK_EQ(vitalis::FormatInstalledGiB(oneAndAHalf, vitalis::PortugueseBrazilStyle()), std::wstring(L"1,5"));
    CHECK_EQ(vitalis::FormatInstalledGiB(oneAndAHalf, vitalis::EnglishUnitedStatesStyle()), std::wstring(L"1.5"));
    // 63.96 GiB is whole at one decimal (64.0), so it reads 64 with no decimal.
    CHECK_EQ(vitalis::FormatInstalledGiB(68676527062ull, vitalis::PortugueseBrazilStyle()), std::wstring(L"64"));
    CHECK_EQ(vitalis::FormatInstalledGiB(64 * kGiB, vitalis::EnglishUnitedStatesStyle()), std::wstring(L"64"));
}

TEST(memory_subtitle_installed_bytes_win_over_the_total)
{
    const std::wstring text = vitalis::ComposeMemorySubtitle(Hardware(8 * kGiB, "DDR4", 3200), 16ull * kGiB,
                                                             vitalis::EnglishUnitedStatesStyle(), Units());
    CHECK_EQ(text, std::wstring(L"8 GiB DDR4 3,200 MT/s"));
}
