// Pixel-master drawing for the 16 px tray icon. Declarations and rules are in PixelMaster.h.
#include "PixelMaster.h"

#include <algorithm>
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

std::uint32_t PremultiplyArgb(std::uint32_t argb)
{
    const std::uint32_t alpha = argb >> 24;
    const std::uint32_t r = MulDiv255((argb >> 16) & 0xFFu, alpha);
    const std::uint32_t g = MulDiv255((argb >> 8) & 0xFFu, alpha);
    const std::uint32_t b = MulDiv255(argb & 0xFFu, alpha);
    return (alpha << 24) | (r << 16) | (g << 8) | b;
}

}  // namespace vitalis::pixelmaster
