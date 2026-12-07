// Tests for the disk panel's header subtitle (Platform/DiskSubtitleText): the free space of the listed disks in binary units,
// the "at least" text when a disk has no known free space, the rest of the line after " \u00b7 " cut with an ellipsis when it is
// too wide, and the byte text of FormatBinaryBytes as the core formats it (B, KiB, MiB, GiB, TiB, one decimal, trailing zeros
// dropped). The width callback is fake: seven DIP per character, so the cuts are exact.
#include "TestHarness.h"

#include "Platform/DiskSubtitleText.h"
#include "Platform/NumberFormat.h"

#include <cstdint>
#include <limits>
#include <optional>
#include <string>

namespace {

constexpr std::uint64_t kKiB = 1024ull;
constexpr std::uint64_t kMiB = 1024ull * kKiB;
constexpr std::uint64_t kGiB = 1024ull * kMiB;
constexpr std::uint64_t kTiB = 1024ull * kGiB;

float SevenPerChar(const std::wstring& text)
{
    return 7.0f * static_cast<float>(text.size());
}

vitalis::DiskSubtitleWords PortugueseWords()
{
    vitalis::DiskSubtitleWords words;
    words.freeFormat = L"{0} dispon\u00edveis";
    words.partialFormat = L"ao menos {0} dispon\u00edveis";
    return words;
}

vitalis::DiskSubtitleWords EnglishWords()
{
    vitalis::DiskSubtitleWords words;
    words.freeFormat = L"{0} available";
    words.partialFormat = L"at least {0} available";
    return words;
}

}  // namespace

TEST(disk_bytes_use_binary_units_with_one_decimal)
{
    CHECK_EQ(vitalis::FormatBinaryBytes(0, vitalis::PortugueseBrazilStyle()), std::wstring(L"0 B"));
    CHECK_EQ(vitalis::FormatBinaryBytes(512, vitalis::PortugueseBrazilStyle()), std::wstring(L"512 B"));
    CHECK_EQ(vitalis::FormatBinaryBytes(kKiB, vitalis::PortugueseBrazilStyle()), std::wstring(L"1 KiB"));
    CHECK_EQ(vitalis::FormatBinaryBytes(kKiB + kKiB / 2, vitalis::PortugueseBrazilStyle()), std::wstring(L"1,5 KiB"));
    CHECK_EQ(vitalis::FormatBinaryBytes(kKiB + kKiB / 2, vitalis::EnglishUnitedStatesStyle()), std::wstring(L"1.5 KiB"));
}

// The number moves to the next unit when its rounded value reaches 1024: 1023.999 KiB is 1 MiB.
TEST(disk_bytes_move_up_a_unit_after_rounding)
{
    CHECK_EQ(vitalis::FormatBinaryBytes(kMiB - 1, vitalis::PortugueseBrazilStyle()), std::wstring(L"1 MiB"));
}

// PiB is the top unit: the units stop there, so a value above it stays in PiB with more than 1024 of them.
TEST(disk_bytes_top_unit_is_pib)
{
    CHECK_EQ(vitalis::FormatBinaryBytes(1024ull * kTiB, vitalis::PortugueseBrazilStyle()), std::wstring(L"1 PiB"));
    // The largest 64-bit size is 16384 PiB (the double of it is exactly 2^64, so the division is exact).
    const std::uint64_t largest = std::numeric_limits<std::uint64_t>::max();
    CHECK_EQ(vitalis::FormatBinaryBytes(largest, vitalis::PortugueseBrazilStyle()), std::wstring(L"16.384 PiB"));
    CHECK_EQ(vitalis::FormatBinaryBytes(largest, vitalis::EnglishUnitedStatesStyle()), std::wstring(L"16,384 PiB"));
}

// The free space of the owner's disks: 94,3 GiB and 1,1 TiB, each shown in its own unit.
TEST(disk_bytes_group_thousands_and_keep_the_unit)
{
    CHECK_EQ(vitalis::FormatBinaryBytes(static_cast<std::uint64_t>(94.3 * static_cast<double>(kGiB)),
                                        vitalis::PortugueseBrazilStyle()),
             std::wstring(L"94,3 GiB"));
    CHECK_EQ(vitalis::FormatBinaryBytes(1000 * kGiB, vitalis::PortugueseBrazilStyle()), std::wstring(L"1.000 GiB"));
    CHECK_EQ(vitalis::FormatBinaryBytes(kTiB + kTiB / 10, vitalis::PortugueseBrazilStyle()), std::wstring(L"1,1 TiB"));
    CHECK_EQ(vitalis::FormatBinaryBytes(kTiB + kTiB / 10, vitalis::EnglishUnitedStatesStyle()), std::wstring(L"1.1 TiB"));
}

// Without a free total the subtitle is the rest, unchanged: the disk's own note stays where it was.
TEST(disk_subtitle_without_free_total_is_the_rest)
{
    CHECK_EQ(vitalis::ComposeDiskSubtitle(std::nullopt, false, L"Desconectado", vitalis::PortugueseBrazilStyle(),
                                          PortugueseWords(), 292.0f, SevenPerChar),
             std::wstring(L"Desconectado"));
    CHECK_EQ(vitalis::ComposeDiskSubtitle(std::nullopt, false, L"", vitalis::PortugueseBrazilStyle(), PortugueseWords(),
                                          292.0f, SevenPerChar),
             std::wstring());
}

// The free total is the header: "<free> dispon\u00edveis" in pt-BR, "<free> available" in en-US.
TEST(disk_subtitle_shows_the_free_total)
{
    CHECK_EQ(vitalis::ComposeDiskSubtitle(static_cast<std::uint64_t>(1.2 * static_cast<double>(kTiB)), false, L"",
                                          vitalis::PortugueseBrazilStyle(), PortugueseWords(), 292.0f, SevenPerChar),
             std::wstring(L"1,2 TiB dispon\u00edveis"));
    CHECK_EQ(vitalis::ComposeDiskSubtitle(static_cast<std::uint64_t>(1.2 * static_cast<double>(kTiB)), false, L"",
                                          vitalis::EnglishUnitedStatesStyle(), EnglishWords(), 292.0f, SevenPerChar),
             std::wstring(L"1.2 TiB available"));
}

// A disk without a known free space makes the sum partial: "ao menos" (at least) in front of it.
TEST(disk_subtitle_partial_says_at_least)
{
    CHECK_EQ(vitalis::ComposeDiskSubtitle(static_cast<std::uint64_t>(1.2 * static_cast<double>(kTiB)), true, L"",
                                          vitalis::PortugueseBrazilStyle(), PortugueseWords(), 292.0f, SevenPerChar),
             std::wstring(L"ao menos 1,2 TiB dispon\u00edveis"));
    CHECK_EQ(vitalis::ComposeDiskSubtitle(static_cast<std::uint64_t>(1.2 * static_cast<double>(kTiB)), true, L"",
                                          vitalis::EnglishUnitedStatesStyle(), EnglishWords(), 292.0f, SevenPerChar),
             std::wstring(L"at least 1.2 TiB available"));
}

// The rest follows the free text after " \u00b7 " when both fit.
TEST(disk_subtitle_rest_follows_the_free_total_when_it_fits)
{
    CHECK_EQ(vitalis::ComposeDiskSubtitle(static_cast<std::uint64_t>(1.2 * static_cast<double>(kTiB)), false,
                                          L"Desconectado", vitalis::PortugueseBrazilStyle(), PortugueseWords(), 292.0f,
                                          SevenPerChar),
             std::wstring(L"1,2 TiB dispon\u00edveis \u00b7 Desconectado"));
}

// When the rest is too wide it is cut with an ellipsis; the free text is never cut. Head "1,2 TiB dispon\u00edveis" (19 characters)
// and the separator (3) take 154 DIP; a room of 224 DIP leaves 70 DIP, ten characters: nine of the rest and the ellipsis.
TEST(disk_subtitle_cuts_the_rest_and_keeps_the_free_total)
{
    CHECK_EQ(vitalis::ComposeDiskSubtitle(static_cast<std::uint64_t>(1.2 * static_cast<double>(kTiB)), false,
                                          L"Conex\u00e3o desconhecida", vitalis::PortugueseBrazilStyle(), PortugueseWords(),
                                          224.0f, SevenPerChar),
             std::wstring(L"1,2 TiB dispon\u00edveis \u00b7 Conex\u00e3o d\u2026"));
}

// A cut that ends on a space drops the space before the ellipsis.
TEST(disk_subtitle_cut_drops_a_trailing_space)
{
    CHECK_EQ(vitalis::ComposeDiskSubtitle(static_cast<std::uint64_t>(1.2 * static_cast<double>(kTiB)), false,
                                          L"Conex\u00e3o desconhecida", vitalis::PortugueseBrazilStyle(), PortugueseWords(),
                                          218.0f, SevenPerChar),
             std::wstring(L"1,2 TiB dispon\u00edveis \u00b7 Conex\u00e3o\u2026"));
}

// No room for even a cut rest: the free total alone.
TEST(disk_subtitle_without_room_for_the_rest_is_the_free_total)
{
    CHECK_EQ(vitalis::ComposeDiskSubtitle(static_cast<std::uint64_t>(1.2 * static_cast<double>(kTiB)), false,
                                          L"Desconectado", vitalis::PortugueseBrazilStyle(), PortugueseWords(), 154.0f,
                                          SevenPerChar),
             std::wstring(L"1,2 TiB dispon\u00edveis"));
}
