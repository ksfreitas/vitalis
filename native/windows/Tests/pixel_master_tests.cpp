// Pixel-exact tests for the pixel-master digits (Platform/PixelMaster.{h,cpp}).
#include "TestHarness.h"

#include "Platform/PixelMaster.h"
#include "Platform/PixelMasterData.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace {

using vitalis::pixelmaster::BGRA;
using vitalis::pixelmaster::CanRenderCrispNet;
using vitalis::pixelmaster::DigitStringWidth;
using vitalis::pixelmaster::DrawDigits;
using vitalis::pixelmaster::DrawNetLabel16;
using vitalis::pixelmaster::DrawNetNumber16;
using vitalis::pixelmaster::NumberOrigin;
using vitalis::pixelmaster::PremultiplyArgb;

constexpr std::uint32_t kOpaqueWhite = 0xFFFFFFFFu;

// Packs a pixel as 0xAARRGGBB, the color order used by PixelMaster.
std::uint32_t Packed(const BGRA& p)
{
    return (static_cast<std::uint32_t>(p.a) << 24) | (static_cast<std::uint32_t>(p.r) << 16) |
           (static_cast<std::uint32_t>(p.g) << 8) | static_cast<std::uint32_t>(p.b);
}

BGRA Unpacked(std::uint32_t argb)
{
    return BGRA{static_cast<std::uint8_t>(argb & 0xFFu), static_cast<std::uint8_t>((argb >> 8) & 0xFFu),
                static_cast<std::uint8_t>((argb >> 16) & 0xFFu), static_cast<std::uint8_t>(argb >> 24)};
}

// A 16 x 16 icon buffer with stride 16, cleared to transparent.
struct Icon {
    std::array<BGRA, 16 * 16> px{};
    BGRA* data() { return px.data(); }
};

// Renders alpha as '#' (lit) or '.' (transparent): 16 rows of 16 characters, one newline each.
std::string Picture(const BGRA* px, int stride)
{
    std::string out;
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            out += px[y * stride + x].a != 0 ? '#' : '.';
        }
        out += '\n';
    }
    return out;
}

// Joins rows into the same layout Picture produces.
std::string Rows(std::initializer_list<const char*> rows)
{
    std::string out;
    for (const char* row : rows) {
        out += row;
        out += '\n';
    }
    return out;
}

}  // namespace

// "0" is 111 / 101 / 101 / 101 / 111, each cell 2 x 2 px.
TEST(pm_digit_zero_is_pixel_exact)
{
    Icon icon;
    DrawDigits(icon.data(), 16, 0, 0, "0", kOpaqueWhite);
    const std::string expected = Rows({
        "######..........",
        "######..........",
        "##..##..........",
        "##..##..........",
        "##..##..........",
        "##..##..........",
        "##..##..........",
        "##..##..........",
        "######..........",
        "######..........",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// "8" is 111 / 101 / 111 / 101 / 111.
TEST(pm_digit_eight_is_pixel_exact)
{
    Icon icon;
    DrawDigits(icon.data(), 16, 0, 0, "8", kOpaqueWhite);
    const std::string expected = Rows({
        "######..........",
        "######..........",
        "##..##..........",
        "##..##..........",
        "######..........",
        "######..........",
        "##..##..........",
        "##..##..........",
        "######..........",
        "######..........",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// Every lit cell of every digit is a 2 x 2 square at the cell's position, and nothing else is lit.
TEST(pm_every_digit_matches_its_cell_bitmap)
{
    for (int digit = 0; digit < 10; ++digit) {
        Icon icon;
        const char text[2] = {static_cast<char>('0' + digit), '\0'};
        DrawDigits(icon.data(), 16, 0, 0, std::string_view(text, 1), kOpaqueWhite);
        int mismatches = 0;
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x) {
                bool lit = false;
                if (x < 6 && y < 10) {
                    const int cell = (y / 2) * 3 + (x / 2);
                    lit = vitalis::pixelmaster::kDigits3x5[digit][cell] == 1;
                }
                if (lit != (icon.px[y * 16 + x].a != 0)) {
                    ++mismatches;
                }
            }
        }
        CHECK_EQ(mismatches, 0);
    }
}

// The 3 x 5 digit glyphs written out row by row (three cells per row, 1 = lit), so a wrong cell in the data table fails here.
TEST(pm_digit_glyphs_match_the_written_design)
{
    const std::array<std::array<const char*, 5>, 10> glyphs = {{
        {"111", "101", "101", "101", "111"},  // 0
        {"010", "110", "010", "010", "111"},  // 1
        {"111", "001", "111", "100", "111"},  // 2
        {"111", "001", "111", "001", "111"},  // 3
        {"101", "101", "111", "001", "001"},  // 4
        {"111", "100", "111", "001", "111"},  // 5
        {"111", "100", "111", "101", "111"},  // 6
        {"111", "001", "001", "001", "001"},  // 7
        {"111", "101", "111", "101", "111"},  // 8
        {"111", "101", "111", "001", "111"},  // 9
    }};
    for (std::size_t digit = 0; digit < glyphs.size(); ++digit) {
        Icon icon;
        const char text[2] = {static_cast<char>('0' + static_cast<int>(digit)), '\0'};
        DrawDigits(icon.data(), 16, 0, 0, std::string_view(text, 1), kOpaqueWhite);
        int mismatches = 0;
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x) {
                bool lit = false;
                if (x < 6 && y < 10) {
                    const char* row = glyphs[digit][static_cast<std::size_t>(y / 2)];
                    lit = row[x / 2] == '1';
                }
                if (lit != (icon.px[static_cast<std::size_t>(y * 16 + x)].a != 0)) {
                    ++mismatches;
                }
            }
        }
        CHECK_EQ(mismatches, 0);
    }
}

// Two digits: the second starts 7 px to the right (6 px glyph + 1 px gap); the gap column stays empty.
TEST(pm_two_digits_gap_and_offset)
{
    Icon icon;
    DrawDigits(icon.data(), 16, 0, 0, "11", kOpaqueWhite);
    const std::string expected = Rows({
        "..##.....##.....",
        "..##.....##.....",
        "####...####.....",
        "####...####.....",
        "..##.....##.....",
        "..##.....##.....",
        "..##.....##.....",
        "..##.....##.....",
        "######.######...",
        "######.######...",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// Three digits are never drawn in crisp mode (FR-011), and the measurement still reports 3 x 6 + 2 gaps.
TEST(pm_three_digits_not_crisp)
{
    CHECK(!vitalis::pixelmaster::CanRenderCrisp(L"123"));
    CHECK_EQ(DigitStringWidth("123"), 20);
    Icon icon;
    DrawDigits(icon.data(), 16, 0, 0, "123", kOpaqueWhite);
    const std::string blank = Rows({
        "................", "................", "................", "................",
        "................", "................", "................", "................",
        "................", "................", "................", "................",
        "................", "................", "................", "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), blank);
}

TEST(pm_can_render_crisp_accepts_one_or_two_digits)
{
    CHECK(vitalis::pixelmaster::CanRenderCrisp(L"0"));
    CHECK(vitalis::pixelmaster::CanRenderCrisp(L"8"));
    CHECK(vitalis::pixelmaster::CanRenderCrisp(L"53"));
    CHECK(vitalis::pixelmaster::CanRenderCrisp(L"00"));
    CHECK(!vitalis::pixelmaster::CanRenderCrisp(L""));
    CHECK(!vitalis::pixelmaster::CanRenderCrisp(L"100"));
    CHECK(!vitalis::pixelmaster::CanRenderCrisp(L"5a"));
    CHECK(!vitalis::pixelmaster::CanRenderCrisp(L"-1"));
    CHECK(!vitalis::pixelmaster::CanRenderCrisp(L" 1"));
}

// Width: 6 px per digit plus 1 px between digits. Number origin: centered, top at row 5.
TEST(pm_digit_width_and_origin)
{
    CHECK_EQ(DigitStringWidth("0"), 6);
    CHECK_EQ(DigitStringWidth("11"), 13);
    CHECK_EQ(DigitStringWidth("123"), 20);
    CHECK_EQ(DigitStringWidth(""), 0);
    CHECK_EQ(DigitStringWidth(L"53"), 13);
    CHECK_EQ(vitalis::pixelmaster::kNumberTop, 5);
    CHECK_EQ(NumberOrigin("53").x, 1);
    CHECK_EQ(NumberOrigin("53").y, 5);
    CHECK_EQ(NumberOrigin("7").x, 5);
    CHECK_EQ(NumberOrigin("7").y, 5);
}

// Premultiplication rounds to nearest: channel * alpha / 255.
TEST(pm_premultiply_argb)
{
    CHECK_EQ(PremultiplyArgb(0xFFFFFFFFu), 0xFFFFFFFFu);
    CHECK_EQ(PremultiplyArgb(0x80FF0000u), 0x80800000u);
    CHECK_EQ(PremultiplyArgb(0x40FFFFFFu), 0x40404040u);
    CHECK_EQ(PremultiplyArgb(0x00123456u), 0u);
    // 10 * 200 / 255 = 7.84 rounds to 8; a truncating premultiply would give 7.
    CHECK_EQ(PremultiplyArgb(0xC80A0000u), 0xC8080000u);
}

// Source-over: a premultiplied color onto transparent is written as is; onto opaque white it is
// blended, out = src + dst * (255 - srcA) / 255 per channel; an opaque color replaces the pixel.
TEST(pm_source_over_on_transparent_and_opaque)
{
    const std::uint32_t halfRed = PremultiplyArgb(0x80FF0000u);

    Icon transparent;
    DrawDigits(transparent.data(), 16, 0, 0, "0", halfRed);
    CHECK_EQ(Packed(transparent.px[0]), 0x80800000u);
    CHECK_EQ(Packed(transparent.px[2 * 16 + 2]), 0x00000000u);

    Icon white;
    for (BGRA& p : white.px) {
        p = Unpacked(kOpaqueWhite);
    }
    DrawDigits(white.data(), 16, 0, 0, "0", halfRed);
    // r = 128 + 127, g = 0 + 127, b = 0 + 127, a = 128 + 127.
    CHECK_EQ(Packed(white.px[0]), 0xFFFF7F7Fu);
    CHECK_EQ(Packed(white.px[2 * 16 + 2]), kOpaqueWhite);

    Icon replaced;
    for (BGRA& p : replaced.px) {
        p = Unpacked(kOpaqueWhite);
    }
    DrawDigits(replaced.data(), 16, 0, 0, "0", 0xFF000000u);
    CHECK_EQ(Packed(replaced.px[0]), 0xFF000000u);
}

// Lit pixels land only inside the 16 x 16 square, and rows are addressed with the stride.
// "0" at (13, 13) shows 3 px on rows 13 and 14 and 2 px on row 15; the rest of the 32 x 32 buffer is untouched.
TEST(pm_clips_to_icon_square_and_honours_stride)
{
    constexpr int kStride = 32;
    constexpr int kRows = 32;
    constexpr std::uint32_t kSentinel = 0x12345678u;
    std::vector<BGRA> buffer(static_cast<std::size_t>(kStride * kRows), Unpacked(kSentinel));

    DrawDigits(buffer.data(), kStride, 13, 13, "0", kOpaqueWhite);

    int mismatches = 0;
    for (int y = 0; y < kRows; ++y) {
        for (int x = 0; x < kStride; ++x) {
            const bool expectLit = ((y == 13 || y == 14) && x >= 13 && x <= 15) || (y == 15 && (x == 13 || x == 14));
            const std::uint32_t value = Packed(buffer[static_cast<std::size_t>(y * kStride + x)]);
            const bool changed = value != kSentinel;
            if (changed != expectLit) {
                ++mismatches;
            }
            if (expectLit && value != kOpaqueWhite) {
                ++mismatches;
            }
        }
    }
    CHECK_EQ(mismatches, 0);
}

// A negative origin clips on the left and top: "0" at (-2, -2) shows only its right column and bottom rows.
TEST(pm_negative_origin_clips)
{
    Icon icon;
    DrawDigits(icon.data(), 16, -2, -2, "0", kOpaqueWhite);
    const std::string expected = Rows({
        "..##............",
        "..##............",
        "..##............",
        "..##............",
        "..##............",
        "..##............",
        "####............",
        "####............",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// Empty strings and non-digit characters draw nothing.
TEST(pm_rejects_non_digit_input)
{
    const std::string blank = Rows({
        "................", "................", "................", "................",
        "................", "................", "................", "................",
        "................", "................", "................", "................",
        "................", "................", "................", "................",
    });
    Icon empty;
    DrawDigits(empty.data(), 16, 0, 0, "", kOpaqueWhite);
    CHECK_EQ(Picture(empty.data(), 16), blank);

    Icon mixed;
    DrawDigits(mixed.data(), 16, 0, 0, "5a", kOpaqueWhite);
    CHECK_EQ(Picture(mixed.data(), 16), blank);
}

namespace {

// Sixteen rows with nothing drawn.
std::string Blank()
{
    return Rows({
        "................", "................", "................", "................",
        "................", "................", "................", "................",
        "................", "................", "................", "................",
        "................", "................", "................", "................",
    });
}

// Counts partly transparent pixels, and opaque pixels that are not the opaque white ink.
int CountNotOpaqueWhite(const Icon& icon)
{
    int count = 0;
    for (const BGRA& p : icon.px) {
        if (p.a != 0 && p.a != 0xFFu) {
            ++count;
        } else if (p.a == 0xFFu && Packed(p) != kOpaqueWhite) {
            ++count;
        }
    }
    return count;
}

}  // namespace

// The net number and label are drawn with 1 px cells. CanRenderCrispNet accepts one to three digits and
// then a unit letter: K, M, G for bytes, or k, m, g, t for bit/s. Every other string falls back to the vector path.
TEST(pm_net_can_render_crisp_accepts_digits_and_unit)
{
    CHECK(CanRenderCrispNet(L"25K"));
    CHECK(CanRenderCrispNet(L"5K"));
    CHECK(CanRenderCrispNet(L"181K"));
    CHECK(CanRenderCrispNet(L"2M"));
    CHECK(CanRenderCrispNet(L"7G"));
    CHECK(CanRenderCrispNet(L"0K"));
    CHECK(CanRenderCrispNet(L"25k"));
    CHECK(CanRenderCrispNet(L"12m"));
    CHECK(CanRenderCrispNet(L"850k"));
    CHECK(CanRenderCrispNet(L"5g"));
    CHECK(CanRenderCrispNet(L"5t"));
}

TEST(pm_net_can_render_crisp_rejects_other_strings)
{
    CHECK(!CanRenderCrispNet(L""));
    CHECK(!CanRenderCrispNet(L"K"));
    CHECK(!CanRenderCrispNet(L"25"));
    CHECK(!CanRenderCrispNet(L"1234K"));
    CHECK(!CanRenderCrispNet(L"2X"));
    CHECK(!CanRenderCrispNet(L"5T"));
    CHECK(!CanRenderCrispNet(L"5b"));
    CHECK(!CanRenderCrispNet(L"K5"));
    CHECK(!CanRenderCrispNet(L"-5K"));
}

// Down label: the 5 x 5 arrow at cols 1 to 5, D at cols 7 to 9, N at cols 11 to 13, all in rows 1 to 5.
TEST(pm_net_label_down_is_pixel_exact)
{
    Icon icon;
    DrawNetLabel16(icon.data(), 16, true, kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "...#...##..#.#..",
        "...#...#.#.###..",
        ".#####.#.#.###..",
        "..###..#.#.###..",
        "...#...##..#.#..",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// Up label: the arrow points up, U at cols 7 to 9, P at cols 11 to 13.
TEST(pm_net_label_up_is_pixel_exact)
{
    Icon icon;
    DrawNetLabel16(icon.data(), 16, false, kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "...#...#.#.###..",
        "..###..#.#.#.#..",
        ".#####.#.#.###..",
        "...#...#.#.#....",
        "...#...###.#....",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// "25K": 4 x 7 glyphs on rows 8 to 14, gap 1 px, total width 14, starting at x = 1 (cols 1-4, 6-9, 11-14).
TEST(pm_net_number_25k_is_pixel_exact)
{
    Icon icon;
    DrawNetNumber16(icon.data(), 16, L"25K", kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "..##..####.#..#.",
        ".#..#.#....#.#..",
        "....#.###..##...",
        "...#.....#.##...",
        "..#......#.#.#..",
        ".#....#..#.#..#.",
        ".####..##..#..#.",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// "5K": two glyphs with a 2 px gap, total width 10, starting at x = 3 (cols 3-6 and 9-12).
TEST(pm_net_number_5k_is_pixel_exact)
{
    Icon icon;
    DrawNetNumber16(icon.data(), 16, L"5K", kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "...####..#..#...",
        "...#.....#.#....",
        "...###...##.....",
        "......#..##.....",
        "......#..#.#....",
        "...#..#..#..#...",
        "....##...#..#...",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// "181K": four 3 x 5 glyphs on rows 9 to 13 from x = 0, one px apart (cols 0-2, 4-6, 8-10, 12-14).
TEST(pm_net_number_181k_uses_three_by_five_glyphs)
{
    Icon icon;
    DrawNetNumber16(icon.data(), 16, L"181K", kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        ".#..###..#..#.#.",
        "##..#.#.##..#.#.",
        ".#..###..#..##..",
        ".#..#.#..#..#.#.",
        "###.###.###.#.#.",
        "................",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// Strings that CanRenderCrispNet rejects draw nothing, as in DrawDigits.
TEST(pm_net_number_rejects_unsupported_strings)
{
    const std::initializer_list<const wchar_t*> texts = {L"25", L"1234K", L"K", L"2X"};
    for (const wchar_t* text : texts) {
        Icon icon;
        DrawNetNumber16(icon.data(), 16, text, kOpaqueWhite);
        CHECK_EQ(Picture(icon.data(), 16), Blank());
    }
}

// Every drawn pixel is fully opaque or fully transparent: no antialiasing on the icon.
TEST(pm_net_pixels_are_opaque_and_never_antialiased)
{
    Icon label;
    DrawNetLabel16(label.data(), 16, true, kOpaqueWhite);
    Icon upLabel;
    DrawNetLabel16(upLabel.data(), 16, false, kOpaqueWhite);
    Icon twoDigits;
    DrawNetNumber16(twoDigits.data(), 16, L"25K", kOpaqueWhite);
    Icon fourChars;
    DrawNetNumber16(fourChars.data(), 16, L"181K", kOpaqueWhite);

    CHECK_EQ(CountNotOpaqueWhite(label), 0);
    CHECK_EQ(CountNotOpaqueWhite(upLabel), 0);
    CHECK_EQ(CountNotOpaqueWhite(twoDigits), 0);
    CHECK_EQ(CountNotOpaqueWhite(fourChars), 0);
}

// The ink is passed in: a half-transparent red lights its pixels with the premultiplied value and leaves the rest.
TEST(pm_net_draws_the_given_ink)
{
    const std::uint32_t halfRed = PremultiplyArgb(0x80FF0000u);
    Icon icon;
    DrawNetNumber16(icon.data(), 16, L"5K", halfRed);

    CHECK_EQ(Packed(icon.px[8 * 16 + 3]), 0x80800000u);
    CHECK_EQ(Packed(icon.px[0]), 0x00000000u);
}

namespace {

// The first cols columns of every row of a Picture() result. Picture writes 16 rows of 16 characters and a newline.
std::string LeftColumns(const std::string& picture, std::size_t cols)
{
    std::string out;
    for (std::size_t row = 0; row < 16; ++row) {
        out += picture.substr(row * 17, cols);
        out += '\n';
    }
    return out;
}

}  // namespace

// "12m" is 12 Mbit/s: the 4 x 7 digits and the lowercase m at x 11 to 14, on rows 8 to 14 (gap 1 px).
TEST(pm_net_bit_unit_12m_is_pixel_exact)
{
    Icon icon;
    DrawNetNumber16(icon.data(), 16, L"12m", kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "...#...##.......",
        "..##..#..#......",
        "...#.....#.###..",
        "...#....#..####.",
        "...#...#...#..#.",
        "...#..#....#..#.",
        "..###.####.#..#.",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// "5k" is 5 kbit/s: two 4 x 7 glyphs with a 2 px gap, total width 10, starting at x = 3 (cols 3-6 and 9-12).
TEST(pm_net_bit_unit_5k_is_pixel_exact)
{
    Icon icon;
    DrawNetNumber16(icon.data(), 16, L"5k", kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "...####..#......",
        "...#.....#......",
        "...###...#..#...",
        "......#..#.#....",
        "......#..##.....",
        "...#..#..#.#....",
        "....##...#..#...",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// "5t" is 5 Tbit/s: the same layout as "5k", with the t at cols 9 to 12.
TEST(pm_net_bit_unit_5t_is_pixel_exact)
{
    Icon icon;
    DrawNetNumber16(icon.data(), 16, L"5t", kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "...####...#.....",
        "...#......#.....",
        "...###...###....",
        "......#...#.....",
        "......#...#.....",
        "...#..#...#.....",
        "....##.....##...",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// "5g" is 5 Gbit/s: the same layout as "5k", with the g at cols 9 to 12.
TEST(pm_net_bit_unit_5g_is_pixel_exact)
{
    Icon icon;
    DrawNetNumber16(icon.data(), 16, L"5g", kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "...####.........",
        "...#......###...",
        "...###...#..#...",
        "......#..#..#...",
        "......#...###...",
        "...#..#.....#...",
        "....##....##....",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// "850k" is 850 kbit/s: four 3 x 5 glyphs on rows 9 to 13 from x = 0, one px apart (cols 0-2, 4-6, 8-10, 12-14).
TEST(pm_net_bit_unit_850k_uses_three_by_five_glyphs)
{
    Icon icon;
    DrawNetNumber16(icon.data(), 16, L"850k", kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "###.###.###.#...",
        "#.#.#...#.#.#.#.",
        "###.###.#.#.##..",
        "#.#...#.#.#.#.#.",
        "###.###.###.#.#.",
        "................",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// "850m" is 850 Mbit/s: the same layout as "850k", with the m at cols 12 to 14.
TEST(pm_net_bit_unit_850m_uses_three_by_five_glyphs)
{
    Icon icon;
    DrawNetNumber16(icon.data(), 16, L"850m", kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "###.###.###.....",
        "#.#.#...#.#.###.",
        "###.###.#.#.###.",
        "#.#...#.#.#.#.#.",
        "###.###.###.#.#.",
        "................",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// "850g" is 850 Gbit/s: the same layout as "850k", with the g at cols 12 to 14.
TEST(pm_net_bit_unit_850g_uses_three_by_five_glyphs)
{
    Icon icon;
    DrawNetNumber16(icon.data(), 16, L"850g", kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "###.###.###..##.",
        "#.#.#...#.#.#.#.",
        "###.###.#.#..##.",
        "#.#...#.#.#...#.",
        "###.###.###.##..",
        "................",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// "850t" is 850 Tbit/s: the same layout as "850k", with the t at cols 12 to 14.
TEST(pm_net_bit_unit_850t_uses_three_by_five_glyphs)
{
    Icon icon;
    DrawNetNumber16(icon.data(), 16, L"850t", kOpaqueWhite);
    const std::string expected = Rows({
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
        "###.###.###..#..",
        "#.#.#...#.#.###.",
        "###.###.#.#..#..",
        "#.#...#.#.#..#..",
        "###.###.###..##.",
        "................",
        "................",
    });
    CHECK_EQ(Picture(icon.data(), 16), expected);
}

// A bit/s letter is glued after the same digits as a byte letter, on the same cells: only the unit columns differ.
TEST(pm_net_bit_unit_keeps_the_digits_of_the_byte_unit)
{
    Icon megabit;
    DrawNetNumber16(megabit.data(), 16, L"12m", kOpaqueWhite);
    Icon megabyte;
    DrawNetNumber16(megabyte.data(), 16, L"12M", kOpaqueWhite);
    CHECK_EQ(LeftColumns(Picture(megabit.data(), 16), 11), LeftColumns(Picture(megabyte.data(), 16), 11));

    Icon kilobit;
    DrawNetNumber16(kilobit.data(), 16, L"850k", kOpaqueWhite);
    Icon kilobyte;
    DrawNetNumber16(kilobyte.data(), 16, L"850K", kOpaqueWhite);
    CHECK_EQ(LeftColumns(Picture(kilobit.data(), 16), 12), LeftColumns(Picture(kilobyte.data(), 16), 12));

    Icon fiveKilobit;
    DrawNetNumber16(fiveKilobit.data(), 16, L"5k", kOpaqueWhite);
    Icon fiveKilobyte;
    DrawNetNumber16(fiveKilobyte.data(), 16, L"5K", kOpaqueWhite);
    CHECK_EQ(LeftColumns(Picture(fiveKilobit.data(), 16), 9), LeftColumns(Picture(fiveKilobyte.data(), 16), 9));

    Icon fiveTerabit;
    DrawNetNumber16(fiveTerabit.data(), 16, L"5t", kOpaqueWhite);
    CHECK_EQ(LeftColumns(Picture(fiveTerabit.data(), 16), 9), LeftColumns(Picture(fiveKilobyte.data(), 16), 9));
}
