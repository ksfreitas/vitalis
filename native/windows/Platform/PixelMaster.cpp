// Pixel-master drawing for the 16 px tray icon. Declarations and rules are in PixelMaster.h.
#include "PixelMaster.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vitalis::pixelmaster {

namespace {

constexpr std::uint32_t kChannelMax = 255;

// Rounded channel * alpha / 255, for 8-bit premultiplied math.
constexpr std::uint32_t MulDiv255(std::uint32_t value, std::uint32_t alpha)
{
    return (value * alpha + kChannelMax / 2) / kChannelMax;
}

std::uint8_t ToChannel(std::uint32_t value)
{
    return static_cast<std::uint8_t>(std::min(value, kChannelMax));
}

// One or two ASCII digits. Works for std::string_view and std::wstring_view.
template <typename StringView>
bool IsCrispDigits(StringView digits)
{
    if (digits.empty() || digits.size() > 2) {
        return false;
    }
    for (const auto c : digits) {
        if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

// Width of count digits: glyphs side by side with kDigitGap pixels between them.
int WidthOf(std::size_t count)
{
    if (count == 0) {
        return 0;
    }
    const int digitCount = static_cast<int>(count);
    return digitCount * kGlyphWidth + (digitCount - 1) * kDigitGap;
}

// Source-over of a premultiplied source onto a premultiplied destination pixel:
// out = src + dst * (255 - srcA) / 255, per channel, with the destination alpha treated the same way.
void BlendOver(BGRA& dst, std::uint32_t src)
{
    const std::uint32_t srcAlpha = src >> 24;
    const std::uint32_t srcR = (src >> 16) & 0xFFu;
    const std::uint32_t srcG = (src >> 8) & 0xFFu;
    const std::uint32_t srcB = src & 0xFFu;
    const std::uint32_t keep = kChannelMax - srcAlpha;

    dst.b = ToChannel(srcB + MulDiv255(dst.b, keep));
    dst.g = ToChannel(srcG + MulDiv255(dst.g, keep));
    dst.r = ToChannel(srcR + MulDiv255(dst.r, keep));
    dst.a = ToChannel(srcAlpha + MulDiv255(dst.a, keep));
}

// Net icon layout, in rows of the 16 x 16 icon. The label band is rows 1 to 5.
constexpr int kNetLabelTop = 1;
// Four-glyph net numbers use 3 x 5 glyphs on rows 9 to 13 (two or three characters use 4 x 7 on rows 8 to 14).
constexpr int kNetNumberTop = 8;
constexpr int kNetNumber3x5Top = 9;
// Label group: arrow, 1 px gap, then two 3 x 5 letters with 1 px gaps. Width 5 + 1 + 2 * 4 - 1 = 13.
constexpr int kNetLabelWidth = kArrow5x5Cols + 1 + 2 * (kLetters3x5Cols + 1) - 1;

bool IsAsciiDigit(wchar_t c)
{
    return c >= L'0' && c <= L'9';
}

// The byte units K, M, G and the bit/s units k, m, g, t (lowercase, decimal steps).
bool IsNetUnit(wchar_t c)
{
    return c == L'K' || c == L'M' || c == L'G' || c == L'k' || c == L'm' || c == L'g' || c == L't';
}

// Source-over of one 1 px cell at (x, y), dropped when it falls outside the 16 x 16 square.
void PutCell(BGRA* dst, int stride, int x, int y, std::uint32_t colorPremultiplied)
{
    if (x < 0 || y < 0 || x >= kIconSize || y >= kIconSize) {
        return;
    }
    BlendOver(dst[y * stride + x], colorPremultiplied);
}

// Draws the lit cells of a glyph that is cols cells wide, with its top-left corner at (x, y).
template <std::size_t Cells>
void DrawGlyph(BGRA* dst, int stride, int x, int y, int cols, const std::array<std::uint8_t, Cells>& cells,
               std::uint32_t colorPremultiplied)
{
    for (std::size_t cell = 0; cell < Cells; ++cell) {
        if (cells[cell] != 0) {
            PutCell(dst, stride, x + static_cast<int>(cell) % cols, y + static_cast<int>(cell) / cols,
                    colorPremultiplied);
        }
    }
}

// The cells of the glyph whose symbol is at the same index in symbols, or nullptr when there is none.
template <std::size_t Count, std::size_t Cells>
const std::array<std::uint8_t, Cells>* FindGlyph(const std::array<std::array<std::uint8_t, Cells>, Count>& table,
                                                 std::string_view symbols, char symbol)
{
    const std::size_t index = symbols.find(symbol);
    if (index == std::string_view::npos || index >= Count) {
        return nullptr;
    }
    return &table[index];
}

}  // namespace

bool CanRenderCrisp(std::wstring_view digits)
{
    return IsCrispDigits(digits);
}

int DigitStringWidth(std::string_view digits)
{
    return WidthOf(digits.size());
}

int DigitStringWidth(std::wstring_view digits)
{
    return WidthOf(digits.size());
}

Origin NumberOrigin(std::string_view digits)
{
    // Only meaningful for strings up to kIconSize px wide, which CanRenderCrisp accepts.
    return Origin{(kIconSize - DigitStringWidth(digits)) / 2, kNumberTop};
}

void DrawDigits(BGRA* dst, int stride, int x, int y, std::string_view digits, std::uint32_t colorPremultiplied)
{
    if (dst == nullptr || !IsCrispDigits(digits)) {
        return;
    }
    constexpr int kCellCount = kDigitRows * kDigitCols;
    for (std::size_t index = 0; index < digits.size(); ++index) {
        const auto& glyph = kDigits3x5[static_cast<std::size_t>(digits[index] - '0')];
        const int glyphX = x + static_cast<int>(index) * (kGlyphWidth + kDigitGap);
        for (int cell = 0; cell < kCellCount; ++cell) {
            if (glyph[static_cast<std::size_t>(cell)] == 0) {
                continue;
            }
            const int cellX = glyphX + (cell % kDigitCols) * kDigitScale;
            const int cellY = y + (cell / kDigitCols) * kDigitScale;
            for (int dy = 0; dy < kDigitScale; ++dy) {
                for (int dx = 0; dx < kDigitScale; ++dx) {
                    const int px = cellX + dx;
                    const int py = cellY + dy;
                    if (px < 0 || py < 0 || px >= kIconSize || py >= kIconSize) {
                        continue;
                    }
                    BlendOver(dst[py * stride + px], colorPremultiplied);
                }
            }
        }
    }
}

bool CanRenderCrispNet(std::wstring_view number)
{
    const std::size_t count = number.size();
    if (count < 2 || count > 4) {
        return false;
    }
    for (std::size_t i = 0; i + 1 < count; ++i) {
        if (!IsAsciiDigit(number[i])) {
            return false;
        }
    }
    return IsNetUnit(number[count - 1]);
}

void DrawNetLabel16(BGRA* dst, int stride, bool down, std::uint32_t colorPremultiplied)
{
    if (dst == nullptr) {
        return;
    }
    const auto& arrow = down ? kArrow5x5Down : kArrow5x5Up;
    const std::string_view letters = down ? "DN" : "UP";
    const int x = (kIconSize - kNetLabelWidth) / 2;
    DrawGlyph(dst, stride, x, kNetLabelTop, kArrow5x5Cols, arrow, colorPremultiplied);
    for (std::size_t i = 0; i < letters.size(); ++i) {
        const auto* cells = FindGlyph(kLetters3x5, kLetters3x5Symbols, letters[i]);
        if (cells != nullptr) {
            const int letterX = x + kArrow5x5Cols + 1 + static_cast<int>(i) * (kLetters3x5Cols + 1);
            DrawGlyph(dst, stride, letterX, kNetLabelTop, kLetters3x5Cols, *cells, colorPremultiplied);
        }
    }
}

void DrawNetNumber16(BGRA* dst, int stride, std::wstring_view number, std::uint32_t colorPremultiplied)
{
    if (dst == nullptr || !CanRenderCrispNet(number)) {
        return;
    }
    const std::size_t count = number.size();
    if (count == 4) {
        // Three digits and a unit: 3 x 5 glyphs from x 0, one px apart.
        for (std::size_t i = 0; i < count; ++i) {
            const wchar_t c = number[i];
            const std::array<std::uint8_t, kDigitCols * kDigitRows>* cells =
                IsAsciiDigit(c) ? &kDigits3x5[static_cast<std::size_t>(c - L'0')]
                                : FindGlyph(kLetters3x5, kLetters3x5Symbols, static_cast<char>(c));
            if (cells != nullptr) {
                const int glyphX = static_cast<int>(i) * (kLetters3x5Cols + 1);
                DrawGlyph(dst, stride, glyphX, kNetNumber3x5Top, kLetters3x5Cols, *cells, colorPremultiplied);
            }
        }
        return;
    }
    // Two or three characters: 4 x 7 glyphs, centred. The gap is 2 px for two characters, 1 px for three.
    const int n = static_cast<int>(count);
    const int gap = n > 2 ? 1 : 2;
    const int width = n * kDigits4x7Cols + (n - 1) * gap;
    const int x0 = (kIconSize - width) / 2;
    for (std::size_t i = 0; i < count; ++i) {
        const auto* cells = FindGlyph(kDigits4x7, kDigits4x7Symbols, static_cast<char>(number[i]));
        if (cells != nullptr) {
            const int glyphX = x0 + static_cast<int>(i) * (kDigits4x7Cols + gap);
            DrawGlyph(dst, stride, glyphX, kNetNumberTop, kDigits4x7Cols, *cells, colorPremultiplied);
        }
    }
}

std::uint32_t PremultiplyArgb(std::uint32_t argb)
{
    const std::uint32_t alpha = argb >> 24;
    const std::uint32_t r = MulDiv255((argb >> 16) & 0xFFu, alpha);
    const std::uint32_t g = MulDiv255((argb >> 8) & 0xFFu, alpha);
    const std::uint32_t b = MulDiv255(argb & 0xFFu, alpha);
    return (alpha << 24) | (r << 16) | (g << 8) | b;
}

}  // namespace vitalis::pixelmaster
