// Tests for the Memory header subtitle when it has a width (Platform/MemoryHardwareText, FitMemorySubtitle): the physical total
// is the fallback size when the hardware has no installed size, and a line that is too wide loses its type first, then its
// speed, and never its size. The width callback is fake: seven DIP per character.
#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/MemoryHardwareText.h"
#include "Platform/NumberFormat.h"

#include <cstdint>
#include <optional>
#include <string>

namespace {

constexpr std::uint64_t kGiB = 1073741824ull;

float SevenPerChar(const std::wstring& text)
{
    return 7.0f * static_cast<float>(text.size());
}

vitalis::MemoryUnits Units()
{
    vitalis::MemoryUnits units;
    units.gib = L"GiB";
    units.mts = L"MT/s";
    return units;
}

// The owner's memory: 64 GiB of DDR5 at 6000 MT/s in two modules.
vitalis::PanelMemoryHardware OwnerHardware()
{
    vitalis::PanelMemoryHardware hardware;
    hardware.modules = 2;
    hardware.installedBytes = 64 * kGiB;
    hardware.type = "DDR5";
    hardware.speedMts = 6000;
    return hardware;
}

}  // namespace

// The whole line fits: the same text as the unlimited subtitle, "64 GiB DDR5 6.000 MT/s" (22 characters, 154 DIP).
TEST(memory_fit_keeps_the_whole_line_when_it_fits)
{
    CHECK_EQ(vitalis::FitMemorySubtitle(OwnerHardware(), std::nullopt, vitalis::PortugueseBrazilStyle(), Units(), 154.0f,
                                        SevenPerChar),
             std::wstring(L"64 GiB DDR5 6.000 MT/s"));
}

// Too wide: the type goes first, so "64 GiB 6.000 MT/s" (17 characters, 119 DIP) fits in 120 DIP.
TEST(memory_fit_drops_the_type_first)
{
    CHECK_EQ(vitalis::FitMemorySubtitle(OwnerHardware(), std::nullopt, vitalis::PortugueseBrazilStyle(), Units(), 120.0f,
                                        SevenPerChar),
             std::wstring(L"64 GiB 6.000 MT/s"));
}

// Still too wide without the type: the speed goes next, and the size is what remains.
TEST(memory_fit_then_drops_the_speed_and_keeps_the_size)
{
    CHECK_EQ(vitalis::FitMemorySubtitle(OwnerHardware(), std::nullopt, vitalis::PortugueseBrazilStyle(), Units(), 80.0f,
                                        SevenPerChar),
             std::wstring(L"64 GiB"));
}

// The size is never cut: when even it is too wide, it is returned whole (the drawing trims it as a last resort).
TEST(memory_fit_never_cuts_the_size)
{
    CHECK_EQ(vitalis::FitMemorySubtitle(OwnerHardware(), std::nullopt, vitalis::PortugueseBrazilStyle(), Units(), 10.0f,
                                        SevenPerChar),
             std::wstring(L"64 GiB"));
}

// The physical total is the size when the hardware has no installed bytes: 16 GiB, DDR5, 6.000 MT/s.
TEST(memory_subtitle_uses_the_total_when_installed_bytes_are_absent)
{
    vitalis::PanelMemoryHardware hardware = OwnerHardware();
    hardware.installedBytes.reset();
    CHECK_EQ(vitalis::ComposeMemorySubtitle(hardware, 16 * kGiB, vitalis::PortugueseBrazilStyle(), Units()),
             std::wstring(L"16 GiB DDR5 6.000 MT/s"));
    CHECK_EQ(vitalis::FitMemorySubtitle(hardware, 16 * kGiB, vitalis::PortugueseBrazilStyle(), Units(), 500.0f,
                                        SevenPerChar),
             std::wstring(L"16 GiB DDR5 6.000 MT/s"));
}

// The installed bytes of the hardware win over the total.
TEST(memory_subtitle_prefers_installed_bytes_over_the_total)
{
    CHECK_EQ(vitalis::ComposeMemorySubtitle(OwnerHardware(), 16 * kGiB, vitalis::PortugueseBrazilStyle(), Units()),
             std::wstring(L"64 GiB DDR5 6.000 MT/s"));
}

// Without hardware the total is the only size; the line is then the size alone.
TEST(memory_subtitle_total_alone_when_no_hardware)
{
    CHECK_EQ(vitalis::FitMemorySubtitle(std::nullopt, 16 * kGiB, vitalis::EnglishUnitedStatesStyle(), Units(), 500.0f,
                                        SevenPerChar),
             std::wstring(L"16 GiB"));
}
