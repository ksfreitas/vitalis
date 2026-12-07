// Tray icon renderer. Declarations and the design rules are in TrayRenderer.h.
#include "TrayRenderer.h"

#include "PixelMaster.h"
#include "Tokens.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace vitalis {

namespace {

using Microsoft::WRL::ComPtr;
using tokens::Rgba;

constexpr wchar_t kPrimaryFamily[] = L"Segoe UI Variable Text";
constexpr wchar_t kFallbackFamily[] = L"Segoe UI";
constexpr wchar_t kEmDash[] = L"\u2014";

// The unavailable dash is drawn in the ink at half its alpha: reduced contrast.
constexpr float kUnavailableInkScale = 0.5f;

// Label, number and bars use the full icon width; the bar track keeps the layout inset.
constexpr float kLabelScale = 0.34f;
constexpr float kNumberScale = 0.64f;
constexpr float kNumberScaleThreeDigits = 0.56f;
constexpr float kLabelBaselineScale = 0.36f;
constexpr float kBottomMarginScale = 0.06f;
constexpr float kBarThicknessScale = 0.25f;  // 4 px at 16 px
constexpr float kColumnsTopScale = 0.5f;

// Network icon proportions, in percent of the size (design README, section "Windows rendering", and the
// reference in components/bundle.js). Each is rounded half up to whole pixels by PercentOf.
constexpr int kNetLabelMinPx = 6;
constexpr int kNetLabelPercent = 34;
constexpr int kNetLabelBaselinePercent = 36;
constexpr int kNetNumberPercent = 58;        // value of up to three characters
constexpr int kNetNumberFourPercent = 50;    // value of four characters, the unit letter included
constexpr int kNetArrowHeightPercent = 30;
constexpr int kNetArrowWidthPercent = 26;
constexpr int kNetArrowStemPercent = 18;     // of the arrow width, at least 1 px
constexpr int kNetArrowHeadPercent = 60;     // of the arrow height
constexpr int kNetArrowGapPercent = 5;       // at least 1 px

int RoundToInt(float value)
{
    return static_cast<int>(std::lround(value));
}

// Percent of value, rounded half up, in integers: 26% of 20 is 5.2 and gives 5.
int PercentOf(int percent, int value)
{
    return (percent * value + 50) / 100;
}

float Clamp01(float value)
{
    if (!(value > 0.0f)) {  // also catches NaN
        return 0.0f;
    }
    return value > 1.0f ? 1.0f : value;
}

// Unpremultiplies one channel for an icon's straight-alpha DIB.
std::uint8_t Unpremultiply(std::uint8_t channel, std::uint32_t alpha)
{
    if (alpha == 0) {
        return 0;
    }
    const std::uint32_t value = (static_cast<std::uint32_t>(channel) * 255u + alpha / 2u) / alpha;
    return static_cast<std::uint8_t>(std::min<std::uint32_t>(value, 255u));
}

D2D1_COLOR_F ToD2D(const Rgba& color, float alphaScale = 1.0f)
{
    return D2D1::ColorF(static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f,
                        static_cast<float>(color.b) / 255.0f, static_cast<float>(color.a) / 255.0f * alphaScale);
}

// Colors of one icon: the ink for the label, the value color for the number, bar fill and
// columns, and the track for the empty part of bars and columns.
struct Palette {
    Rgba ink;
    Rgba value;
    Rgba track;
};

Palette MakePalette(const TrayIconSpec& spec)
{
    const tokens::ThemeColors& theme = spec.lightTaskbar ? tokens::kLight : tokens::kDark;
    Palette palette{theme.kTrayInk, theme.kTrayInk, theme.kTrayTrack};
    if (spec.alertColor && spec.state == 1) {
        palette.value = theme.kStatusWarn;
    } else if (spec.alertColor && spec.state == 2) {
        palette.value = theme.kStatusCrit;
    }
    return palette;
}

// The system's Segoe UI Variable Text when it is installed, Segoe UI otherwise.
std::wstring ChooseFamily(IDWriteFactory* dwrite)
{
    ComPtr<IDWriteFontCollection> fonts;
    if (dwrite == nullptr || FAILED(dwrite->GetSystemFontCollection(fonts.ReleaseAndGetAddressOf()))) {
        return kFallbackFamily;
    }
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (SUCCEEDED(fonts->FindFamilyName(kPrimaryFamily, &index, &exists)) && exists) {
        return kPrimaryFamily;
    }
    return kFallbackFamily;
}

// Text laid out for drawing at (x, y). The baseline lands on a whole row and the left edge on a whole column.
struct PlacedText {
    ComPtr<IDWriteTextLayout> layout;
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;  // advance width of the text, used to center a group with it
};

// Lays out text centered on centerX, with its baseline on baselineRow and tabular figures when
// asked. The font shrinks (up to four tries) until the measured width fits maxWidth.
bool PlaceText(IDWriteFactory* dwrite, const std::wstring& family, const std::wstring& text, float fontPx,
               DWRITE_FONT_WEIGHT weight, bool tabular, float maxWidth, int baselineRow, float centerX,
               PlacedText& placed)
{
    if (dwrite == nullptr || text.empty()) {
        return false;
    }
    const auto length = static_cast<UINT32>(text.size());
    float px = fontPx;
    for (int attempt = 0; attempt < 4; ++attempt) {
        ComPtr<IDWriteTextFormat> format;
        if (FAILED(dwrite->CreateTextFormat(family.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                            DWRITE_FONT_STRETCH_NORMAL, px, L"en-us", format.ReleaseAndGetAddressOf()))) {
            return false;
        }
        // A box much wider than the text, so the line never wraps; the measured width decides the size.
        ComPtr<IDWriteTextLayout> layout;
        if (FAILED(dwrite->CreateTextLayout(text.c_str(), length, format.Get(), maxWidth * 4.0f + px, px * 2.0f,
                                            layout.ReleaseAndGetAddressOf()))) {
            return false;
        }
        if (tabular) {
            ComPtr<IDWriteTypography> typography;
            if (SUCCEEDED(dwrite->CreateTypography(typography.ReleaseAndGetAddressOf()))) {
                const DWRITE_FONT_FEATURE tnum{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
                typography->AddFontFeature(tnum);
                layout->SetTypography(typography.Get(), DWRITE_TEXT_RANGE{0, length});
            }
        }
        DWRITE_TEXT_METRICS metrics{};
        DWRITE_LINE_METRICS line{};
        UINT32 lineCount = 0;
        if (FAILED(layout->GetMetrics(&metrics)) || FAILED(layout->GetLineMetrics(&line, 1, &lineCount)) ||
            lineCount == 0) {
            return false;
        }
        const float width = metrics.widthIncludingTrailingWhitespace;
        if (width > maxWidth && attempt < 3) {
            px *= 0.98f * maxWidth / width;
            continue;
        }
        placed.layout = layout;
        placed.width = width;
        placed.x = static_cast<float>(RoundToInt(centerX - width / 2.0f));
        placed.y = static_cast<float>(baselineRow) - line.baseline;
        return true;
    }
    return false;
}

// The icon's one solid brush is passed to every draw. Each draw sets the brush color first; a null brush (the target
// refused it when the icon began) draws nothing, as a refused brush did before.
void DrawPlaced(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, const PlacedText& text, const D2D1_COLOR_F& color)
{
    if (brush == nullptr) {
        return;
    }
    brush->SetColor(&color);
    target->DrawTextLayout(D2D1::Point2F(text.x, text.y), text.layout.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
}

// Fills a rectangle with whole-pixel edges, so bars, columns and the arrow have crisp ends.
void FillRect(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, int left, int top, int right, int bottom,
              const D2D1_COLOR_F& color)
{
    if (brush == nullptr) {
        return;
    }
    brush->SetColor(&color);
    target->FillRectangle(D2D1::RectF(static_cast<float>(left), static_cast<float>(top), static_cast<float>(right),
                                      static_cast<float>(bottom)),
                          brush);
}

void DrawBar(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, const TrayIconSpec& spec, const TrayLayout& layout,
             const Palette& palette, std::uint32_t size)
{
    const int left = layout.inset;
    const int right = static_cast<int>(size) - layout.inset;
    const int bottom = layout.valueBaseline;
    const int top = bottom - layout.barThickness;
    FillRect(target, brush, left, top, right, bottom, ToD2D(palette.track));
    const int fill = BarFillPixels(spec.level, size);
    if (fill > 0) {
        FillRect(target, brush, left, top, left + fill, bottom, ToD2D(palette.value));
    }
}

// Five columns, centered, with whole-pixel edges. Each column is a track of full height with
// the value column on top, normalized to the height the columns area allows.
void DrawColumns(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, const TrayIconSpec& spec, const TrayLayout& layout,
                 const Palette& palette, std::uint32_t size)
{
    const int iconSize = static_cast<int>(size);
    const int gap = std::max(1, RoundToInt(static_cast<float>(size) / 16.0f));
    const int width = std::max(1, RoundToInt(static_cast<float>(size) / 10.0f));
    const int total = 5 * width + 4 * gap;
    const int left = (iconSize - total) / 2;
    const int top = RoundToInt(kColumnsTopScale * static_cast<float>(size));
    const int bottom = layout.valueBaseline;
    for (int i = 0; i < 5; ++i) {
        const int x0 = left + i * (width + gap);
        const int x1 = x0 + width;
        FillRect(target, brush, x0, top, x1, bottom, ToD2D(palette.track));
        const int height = ColumnHeightPixels(spec.columns[i], size);
        if (height > 0) {
            FillRect(target, brush, x0, bottom - height, x1, bottom, ToD2D(palette.value));
        }
    }
}

// The network arrow: the only code that knows its shape, so the design can replace it without touching
// the layout. Whole pixels only: the stem is one rectangle, and the head is one rectangle per row, stepping
// from the tip to the base. The arrow occupies the rows [baseline - shape.height, baseline) and its columns
// start at left. A down arrow has its tip on the bottom row and its stem on top; an up arrow the reverse.
void DrawNetArrow(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, const NetArrowShape& shape, int left,
                  int baseline, bool down, const D2D1_COLOR_F& ink)
{
    const int top = baseline - shape.height;
    const int extra = (shape.width - shape.stemWidth) / 2;  // columns added on each side at the base; exact by parity
    const int stemLeft = left + extra;
    const int steps = std::max(1, shape.headHeight - 1);  // guards the division when the head is one row
    for (int i = 0; i < shape.headHeight; ++i) {  // i counts from the tip
        const int k = (2 * i * extra + steps) / (2 * steps);  // round half up, in integers
        const int row = down ? baseline - 1 - i : top + i;
        FillRect(target, brush, stemLeft - k, row, stemLeft + shape.stemWidth + k, row + 1, ink);
    }
    const int stemRows = shape.height - shape.headHeight;
    if (down) {
        FillRect(target, brush, stemLeft, top, stemLeft + shape.stemWidth, top + stemRows, ink);
    } else {
        FillRect(target, brush, stemLeft, top + shape.headHeight, stemLeft + shape.stemWidth, baseline, ink);
    }
}

// The network label row: the arrow, then the direction text (DN or UP). The arrow stands on the label baseline,
// and the group of arrow, gap and text is centered on the icon.
void DrawNetLabelRow(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, IDWriteFactory* dwrite,
                     const std::wstring& family, const TrayIconSpec& spec, const TrayLayout& layout, const D2D1_COLOR_F& ink,
                     std::uint32_t size)
{
    const float sizeF = static_cast<float>(size);
    const int iconSize = static_cast<int>(size);
    const NetArrowShape shape = ComputeNetArrowShape(size);
    PlacedText text;
    const bool hasText = PlaceText(dwrite, family, spec.label, layout.labelFontPx, DWRITE_FONT_WEIGHT_SEMI_BOLD, false,
                                   sizeF, layout.labelBaseline, sizeF / 2.0f, text);
    const int gap = hasText ? shape.gap : 0;
    const int textWidth = hasText ? RoundToInt(text.width) : 0;
    const int group = shape.width + gap + textWidth;
    const int left = std::max(0, (iconSize - group + 1) / 2);
    DrawNetArrow(target, brush, shape, left, layout.labelBaseline, spec.arrow == NetArrow::Down, ink);
    if (hasText) {
        text.x = static_cast<float>(left + shape.width + gap);
        DrawPlaced(target, brush, text, ink);
    }
}

// Draws everything except crisp digits, which the caller composes with the pixel master.
void DrawIndicator(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, IDWriteFactory* dwrite,
                   const std::wstring& family, const TrayIconSpec& spec, const TrayLayout& layout, const Palette& palette,
                   std::uint32_t size, const std::wstring& valueText, bool crispDigits)
{
    const float sizeF = static_cast<float>(size);
    const float centerX = sizeF / 2.0f;
    const bool network = spec.arrow != NetArrow::None;

    // Label, always in the ink. A network label is the arrow and the direction text. In crisp mode the
    // label of the other indicators is clipped above the pixel master's number rows.
    if (network) {
        DrawNetLabelRow(target, brush, dwrite, family, spec, layout, ToD2D(palette.ink), size);
    } else {
        if (crispDigits) {
            target->PushAxisAlignedClip(
                D2D1::RectF(0.0f, 0.0f, sizeF, static_cast<float>(pixelmaster::kNumberTop)),
                D2D1_ANTIALIAS_MODE_ALIASED);
        }
        PlacedText label;
        if (PlaceText(dwrite, family, spec.label, layout.labelFontPx, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, sizeF,
                      layout.labelBaseline, centerX, label)) {
            DrawPlaced(target, brush, label, ToD2D(palette.ink));
        }
        if (crispDigits) {
            target->PopAxisAlignedClip();
        }
    }

    // Value. An unavailable indicator shows a dash in the value row, whatever the style.
    if (spec.state == 3) {
        PlacedText dash;
        if (PlaceText(dwrite, family, std::wstring(kEmDash), layout.numberFontPx, DWRITE_FONT_WEIGHT_REGULAR, true,
                      sizeF, layout.valueBaseline, centerX, dash)) {
            DrawPlaced(target, brush, dash, ToD2D(palette.ink, kUnavailableInkScale));
        }
        return;
    }
    switch (spec.style) {
    case TrayIconSpec::Style::Number: {
        if (crispDigits) {
            break;  // drawn by PixelMaster::DrawDigits after the copy
        }
        // A network value keeps to one pixel less than the icon, so a long value shrinks instead of touching the edge.
        const float maxWidth = network ? sizeF - 1.0f : sizeF;
        PlacedText value;
        if (PlaceText(dwrite, family, valueText, layout.numberFontPx, DWRITE_FONT_WEIGHT_REGULAR, true, maxWidth,
                      layout.valueBaseline, centerX, value)) {
            DrawPlaced(target, brush, value, ToD2D(palette.value));
        }
        break;
    }
    case TrayIconSpec::Style::Bar:
        DrawBar(target, brush, spec, layout, palette, size);
        break;
    case TrayIconSpec::Style::Columns:
        DrawColumns(target, brush, spec, layout, palette, size);
        break;
    }
}

// 0xAARRGGBB, premultiplied, of a color for the pixel master.
std::uint32_t PremultipliedArgb(const Rgba& color)
{
    const std::uint32_t argb = (static_cast<std::uint32_t>(color.a) << 24) | (static_cast<std::uint32_t>(color.r) << 16) |
                               (static_cast<std::uint32_t>(color.g) << 8) | static_cast<std::uint32_t>(color.b);
    return pixelmaster::PremultiplyArgb(argb);
}

}  // namespace

NetArrowShape ComputeNetArrowShape(std::uint32_t sizePx)
{
    const int size = static_cast<int>(sizePx);
    NetArrowShape shape;
    shape.height = PercentOf(kNetArrowHeightPercent, size);
    const int rawWidth = PercentOf(kNetArrowWidthPercent, size);
    shape.stemWidth = std::max(1, PercentOf(kNetArrowStemPercent, rawWidth));
    shape.width = rawWidth;
    if ((shape.width - shape.stemWidth) % 2 != 0) {
        ++shape.width;  // the stem sits in the middle of the head
    }
    shape.headHeight = PercentOf(kNetArrowHeadPercent, shape.height);
    shape.gap = std::max(1, PercentOf(kNetArrowGapPercent, size));
    return shape;
}

TrayLayout ComputeTrayLayout(std::uint32_t sizePx, std::size_t digitCount, bool crisp, NetArrow arrow)
{
    const float sizeF = static_cast<float>(sizePx);
    const int size = static_cast<int>(sizePx);
    TrayLayout layout;
    if (arrow != NetArrow::None) {
        layout.labelFontPx = static_cast<float>(std::max(kNetLabelMinPx, PercentOf(kNetLabelPercent, size)));
        layout.numberFontPx = static_cast<float>(
            PercentOf(digitCount > 3 ? kNetNumberFourPercent : kNetNumberPercent, size));
        layout.labelBaseline = PercentOf(kNetLabelBaselinePercent, size);
    } else {
        layout.labelFontPx = kLabelScale * sizeF;
        layout.numberFontPx = (digitCount >= 3 ? kNumberScaleThreeDigits : kNumberScale) * sizeF;
        layout.labelBaseline = RoundToInt(kLabelBaselineScale * sizeF);
    }
    layout.valueBaseline = size - std::max(1, RoundToInt(kBottomMarginScale * sizeF));
    layout.inset = std::max(1, RoundToInt(sizeF / 16.0f));
    layout.barThickness = std::max(2, RoundToInt(kBarThicknessScale * sizeF));
    if (crisp && sizePx == 16 && arrow == NetArrow::None) {
        layout.labelBaseline = pixelmaster::kNumberTop;
    }
    return layout;
}

int BarFillPixels(float level, std::uint32_t sizePx)
{
    const TrayLayout layout = ComputeTrayLayout(sizePx, 0, false);
    const int trackWidth = static_cast<int>(sizePx) - 2 * layout.inset;  // the track spans the inset on both sides
    return RoundToInt(Clamp01(level) * static_cast<float>(trackWidth));
}

int ColumnHeightPixels(float value, std::uint32_t sizePx)
{
    const TrayLayout layout = ComputeTrayLayout(sizePx, 0, false);
    const int top = RoundToInt(kColumnsTopScale * static_cast<float>(sizePx));  // the columns area starts at mid-height
    return RoundToInt(Clamp01(value) * static_cast<float>(layout.valueBaseline - top));
}

TrayRenderer::TrayRenderer()
{
    // WIC needs COM on this thread. The renderer lives as long as the process, so the matching
    // uninitialize is not needed; RPC_E_CHANGED_MODE (COM already set up another way) is harmless.
    (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    void* d2d = nullptr;
    if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, &d2d))) {
        d2d_.Attach(static_cast<ID2D1Factory*>(d2d));
    }
    IUnknown* dwrite = nullptr;
    if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwrite))) {
        dwrite_.Attach(static_cast<IDWriteFactory*>(dwrite));
    }
    (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(wic_.ReleaseAndGetAddressOf()));
    fontFamily_ = ChooseFamily(dwrite_.Get());
}

bool TrayRenderer::Render(const TrayIconSpec& spec, std::vector<std::uint8_t>& out)
{
    if (!IsReady() || spec.sizePx < kMinSizePx || spec.sizePx > kMaxSizePx) {
        return false;
    }
    const std::uint32_t size = spec.sizePx;
    const std::wstring valueText = spec.state == 3 ? std::wstring(kEmDash) : spec.text;

    // Crisp drawing exists at 16 px for the number style and for a live value (never the dash). A network
    // icon is then drawn whole by the pixel master when its value is one the net tables cover; the other
    // indicators are drawn by the pixel master when they have one or two digits. Anything else is vector.
    const bool crispAllowed = spec.crisp && size == 16 && spec.style == TrayIconSpec::Style::Number && spec.state != 3;
    const std::wstring_view textView(spec.text);
    const bool crispNet = crispAllowed && spec.arrow != NetArrow::None && pixelmaster::CanRenderCrispNet(textView);
    const bool crispDigits = crispAllowed && spec.arrow == NetArrow::None && pixelmaster::CanRenderCrisp(textView);
    const TrayLayout layout = ComputeTrayLayout(size, valueText.size(), crispDigits, spec.arrow);
    const Palette palette = MakePalette(spec);

    ComPtr<IWICBitmap> bitmap;
    if (FAILED(wic_->CreateBitmap(size, size, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad,
                                  bitmap.ReleaseAndGetAddressOf()))) {
        return false;
    }
    const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1RenderTarget> target;
    if (FAILED(d2d_->CreateWicBitmapRenderTarget(bitmap.Get(), properties, target.ReleaseAndGetAddressOf()))) {
        return false;
    }
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->BeginDraw();
    const D2D1_COLOR_F clear = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
    target->Clear(&clear);
    // One solid brush serves every shape of this icon; each draw sets its color first. If the target refuses the
    // brush, the shapes are skipped, as each refused brush skipped its shape before.
    ComPtr<ID2D1SolidColorBrush> brush;
    (void)target->CreateSolidColorBrush(clear, D2D1::BrushProperties(), brush.ReleaseAndGetAddressOf());
    if (!crispNet) {
        DrawIndicator(target.Get(), brush.Get(), dwrite_.Get(), fontFamily_, spec, layout, palette, size, valueText,
                      crispDigits);
    }
    if (FAILED(target->EndDraw())) {
        return false;
    }

    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * size * 4);
    if (FAILED(bitmap->CopyPixels(nullptr, size * 4, static_cast<UINT>(pixels.size()), pixels.data()))) {
        return false;
    }

    if (crispDigits) {
        std::string digits;
        digits.reserve(spec.text.size());
        for (const wchar_t c : spec.text) {
            digits.push_back(static_cast<char>(c));  // CanRenderCrisp accepted only ASCII digits
        }
        const pixelmaster::Origin origin = pixelmaster::NumberOrigin(digits);
        const Rgba value = palette.value;
        const std::uint32_t argb = 0xFF000000u | (static_cast<std::uint32_t>(value.r) << 16) |
                                   (static_cast<std::uint32_t>(value.g) << 8) | static_cast<std::uint32_t>(value.b);
        pixelmaster::DrawDigits(reinterpret_cast<pixelmaster::BGRA*>(pixels.data()), static_cast<int>(size),
                                origin.x, origin.y, digits, argb);
    }
    if (crispNet) {
        auto* bgra = reinterpret_cast<pixelmaster::BGRA*>(pixels.data());
        pixelmaster::DrawNetLabel16(bgra, static_cast<int>(size), spec.arrow == NetArrow::Down,
                                    PremultipliedArgb(palette.ink));
        pixelmaster::DrawNetNumber16(bgra, static_cast<int>(size), spec.text, PremultipliedArgb(palette.value));
    }
    out = std::move(pixels);
    return true;
}

HICON TrayRenderer::CreateIcon(const TrayIconSpec& spec)
{
    std::vector<std::uint8_t> pixels;
    if (!Render(spec, pixels)) {
        return nullptr;
    }
    const int size = static_cast<int>(spec.sizePx);

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;  // top-down rows, the same order as the render buffer
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (color == nullptr || bits == nullptr) {
        if (color != nullptr) {
            DeleteObject(color);
        }
        return nullptr;
    }

    // Icons store straight alpha, so the premultiplication is undone while copying.
    auto* dst = static_cast<std::uint8_t*>(bits);
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        const auto alpha = static_cast<std::uint32_t>(pixels[i + 3]);
        for (std::size_t c = 0; c < 3; ++c) {
            dst[i + c] = Unpremultiply(pixels[i + c], alpha);
        }
        dst[i + 3] = pixels[i + 3];
    }

    // All-zero AND mask: the color bitmap's alpha decides what is visible.
    const int maskStride = ((size + 15) / 16) * 2;  // mask rows are padded to 16 bits
    std::vector<std::uint8_t> maskBits(static_cast<std::size_t>(maskStride) * static_cast<std::size_t>(size), 0);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, maskBits.data());
    if (mask == nullptr) {
        DeleteObject(color);
        return nullptr;
    }
    ICONINFO iconInfo{};
    iconInfo.fIcon = TRUE;
    iconInfo.hbmMask = mask;
    iconInfo.hbmColor = color;
    HICON icon = CreateIconIndirect(&iconInfo);
    // CreateIconIndirect copies the bitmaps, so the originals can go.
    DeleteObject(mask);
    DeleteObject(color);
    return icon;
}

}  // namespace vitalis
