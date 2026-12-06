// Pixel-exact tests for the pixel-master digits (Platform/PixelMaster.{h,cpp}).
#include "TestHarness.h"

#include "Platform/PixelMaster.h"
#include "Platform/PixelMasterData.h"

#include <array>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace {

using vitalis::pixelmaster::BGRA;
using vitalis::pixelmaster::DigitStringWidth;
using vitalis::pixelmaster::DrawDigits;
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
