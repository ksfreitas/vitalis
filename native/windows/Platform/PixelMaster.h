#pragma once
// Pixel-master drawing for the 16 px tray icon ("icone nitido", crisp mode).
//
// Draws the digit bitmaps from PixelMasterData.h: each lit cell is a 2 x 2 px square,
// digits are 1 px apart. UI-free: no Windows headers, so the tests build without them.
//
// Labels are not drawn here, except the network label: the design package defines the net
// letters and arrows (tools/gen-assets/data/net-glyphs.json), and DrawNetLabel16 draws them.
// Every other label (CPU, MEM, and so on) is drawn by the vector renderer in crisp mode.

#include "PixelMasterData.h"

#include <cstdint>
#include <string_view>

namespace vitalis::pixelmaster {

// One 32-bit premultiplied pixel, in memory order B, G, R, A (little-endian 0xAARRGGBB).
struct BGRA {
    std::uint8_t b;
    std::uint8_t g;
    std::uint8_t r;
    std::uint8_t a;
};
static_assert(sizeof(BGRA) == 4, "BGRA must be exactly one 32-bit pixel");

// Edge of the pixel-master icon in pixels. Drawing is clipped to this square.
inline constexpr int kIconSize = 16;

// Width of one glyph in pixels (3 cells of 2 px) and height (5 rows of 2 px = 10 px, 64% of 16 px).
inline constexpr int kGlyphWidth = kDigitCols * kDigitScale;
inline constexpr int kGlyphHeight = kDigitRows * kDigitScale;

// Bottom margin below the number: 6% of 16 px, rounded to 1 px.
inline constexpr int kBaselineMargin = 1;

// Top row of the number. The label band (34%, rows 0 to 4) is above it.
inline constexpr int kNumberTop = kIconSize - kBaselineMargin - kGlyphHeight;

// Top-left position of a drawn number, in pixels.
struct Origin {
    int x;
    int y;
};

// True for a value of one or two ASCII digits. Three-digit values are not drawn in
// crisp mode (FR-011): the caller falls back to the vector drawing.
bool CanRenderCrisp(std::wstring_view digits);

// Pixel width of a digit string: 6 px per digit, 1 px gap between digits. 0 when empty.
int DigitStringWidth(std::string_view digits);
int DigitStringWidth(std::wstring_view digits);

// Top-left position that centers the number horizontally on the icon, with its top at
// kNumberTop. Meant for strings that CanRenderCrisp accepts.
Origin NumberOrigin(std::string_view digits);

// Draws the digit string with its top-left corner at (x, y) into a 16 x 16 buffer.
// stride is the row length in pixels (not bytes). Each lit pixel is composited
// source-over with colorPremultiplied, which must be premultiplied 0xAARRGGBB.
// Pixels outside the 16 x 16 square are never written. Strings that CanRenderCrisp
// rejects (3 digits, empty, non-digit characters) draw nothing.
void DrawDigits(BGRA* dst, int stride, int x, int y, std::string_view digits, std::uint32_t colorPremultiplied);

// Network icon in crisp mode. These functions draw 1 px cells from the net tables in
// PixelMasterData.h, into the same 16 x 16 buffer and with the same ink rules as DrawDigits
// (source-over with colorPremultiplied, clipped to the square).

// True for a net value of two to four characters: one to three ASCII digits and then a unit
// letter. K, M or G is a byte unit (binary), k, m, g or t a bit/s unit (decimal), as in "25K",
// "181K", "2M" or "12m". Other strings fall back to the vector path.
bool CanRenderCrispNet(std::wstring_view number);

// Draws the network label for download (down = true: arrow down and "DN") or upload (arrow up
// and "UP"). The 5 x 5 arrow is at x 1 to 5 and the 3 x 5 letters at x 7 to 9 and 11 to 13,
// all in rows 1 to 5.
void DrawNetLabel16(BGRA* dst, int stride, bool down, std::uint32_t colorPremultiplied);

// Draws a net value that CanRenderCrispNet accepts, centred on the icon. Two or three characters
// use 4 x 7 glyphs on rows 8 to 14 (1 px gap for three characters, 2 px for two). Four characters
// use 3 x 5 glyphs on rows 9 to 13, starting at x 0 with 1 px gaps. Other strings draw nothing.
void DrawNetNumber16(BGRA* dst, int stride, std::wstring_view number, std::uint32_t colorPremultiplied);

// Converts straight 0xAARRGGBB to premultiplied 0xAARRGGBB, rounding to nearest.
std::uint32_t PremultiplyArgb(std::uint32_t argb);

}  // namespace vitalis::pixelmaster
