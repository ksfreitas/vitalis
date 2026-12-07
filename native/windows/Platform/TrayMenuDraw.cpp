// Direct2D and DirectWrite drawing of the tray context menu. Declarations and the rules are in TrayMenuDraw.h.
#include "TrayMenuDraw.h"

#include "Tokens.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

namespace vitalis {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kLocale[] = L"en-us";
// A box wider and taller than any label: a label never wraps, and its width is the width of its text.
constexpr float kUnboundedLayout = 100000.0f;

D2D1_COLOR_F ToColor(const tokens::Rgba& color)
{
    return D2D1::ColorF(static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f,
                        static_cast<float>(color.b) / 255.0f, static_cast<float>(color.a) / 255.0f);
}

D2D1_RECT_F ToRect(const TrayMenuRect& rect)
{
    return D2D1::RectF(static_cast<float>(rect.left), static_cast<float>(rect.top), static_cast<float>(rect.right),
                       static_cast<float>(rect.bottom));
}

// A solid brush in the color, or false when the target refuses it.
bool MakeBrush(ID2D1RenderTarget* target, const tokens::Rgba& color, ComPtr<ID2D1SolidColorBrush>& brush)
{
    return SUCCEEDED(target->CreateSolidColorBrush(ToColor(color), D2D1::BrushProperties(), brush.ReleaseAndGetAddressOf()));
}

// A text format centered vertically. The label is aligned to the leading edge and never wraps; the glyph is centered on both axes.
ComPtr<IDWriteTextFormat> MakeFormat(IDWriteFactory* dwrite, const std::wstring& family, float size, bool glyph)
{
    ComPtr<IDWriteTextFormat> format;
    if (dwrite == nullptr ||
        FAILED(dwrite->CreateTextFormat(family.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, size, kLocale, format.ReleaseAndGetAddressOf()))) {
        return ComPtr<IDWriteTextFormat>();
    }
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    format->SetTextAlignment(glyph ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    return format;
}

}  // namespace

std::wstring ChooseTrayMenuFont(IDWriteFactory* dwrite, const wchar_t* primary, const wchar_t* fallback)
{
    if (dwrite == nullptr) {
        return fallback;
    }
    ComPtr<IDWriteFontCollection> fonts;
    if (FAILED(dwrite->GetSystemFontCollection(fonts.ReleaseAndGetAddressOf()))) {
        return fallback;
    }
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (SUCCEEDED(fonts->FindFamilyName(primary, &index, &exists)) && exists) {
        return primary;
    }
    return fallback;
}

void ConfigureTrayMenuTarget(ID2D1RenderTarget* target)
{
    // The layout is in device pixels, so the target maps one DIP to one pixel and the drawing adds no scale.
    if (target != nullptr) {
        target->SetDpi(kTrayMenuTargetDpi, kTrayMenuTargetDpi);
    }
}

TrayMenuPainter::TrayMenuPainter(IDWriteFactory* dwrite, int fontPx, int iconPx, const std::wstring& textFamily,
                                 const std::wstring& iconFamily)
    : dwrite_(dwrite)
{
    label_ = MakeFormat(dwrite, textFamily, static_cast<float>(fontPx), false);
    glyph_ = MakeFormat(dwrite, iconFamily, static_cast<float>(iconPx), true);
}

bool TrayMenuPainter::IsReady() const
{
    return dwrite_ && label_ && glyph_;
}

std::vector<int> TrayMenuPainter::MeasureLabels(const std::vector<TrayMenuEntry>& entries) const
{
    std::vector<int> widths;
    widths.reserve(entries.size());
    for (const TrayMenuEntry& entry : entries) {
        int width = 0;
        if (IsReady() && !entry.label.empty()) {
            ComPtr<IDWriteTextLayout> layout;
            if (SUCCEEDED(dwrite_->CreateTextLayout(entry.label.c_str(), static_cast<UINT32>(entry.label.size()), label_.Get(),
                                                    kUnboundedLayout, kUnboundedLayout, layout.ReleaseAndGetAddressOf()))) {
                DWRITE_TEXT_METRICS metrics{};
                if (SUCCEEDED(layout->GetMetrics(&metrics))) {
                    width = static_cast<int>(std::ceil(metrics.widthIncludingTrailingWhitespace));
                }
            }
        }
        widths.push_back(width);
    }
    return widths;
}

void TrayMenuPainter::Draw(ID2D1RenderTarget* target, const TrayMenuLayout& layout, const TrayMenuPalette& palette,
                           std::optional<std::size_t> highlighted, bool focusRing) const
{
    if (target == nullptr || !IsReady()) {
        return;
    }
    const float width = static_cast<float>(layout.width);
    const float height = static_cast<float>(layout.height);
    const float radius = static_cast<float>(layout.radiusPx);
    const float ring = static_cast<float>(layout.ringPx);

    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    // The card fills the whole window; DWM rounds its corners. The 1 px border is drawn inside the edge, as the panels do.
    target->Clear(ToColor(palette.card));
    ComPtr<ID2D1SolidColorBrush> brush;
    if (MakeBrush(target, palette.border, brush)) {
        target->DrawRectangle(D2D1::RectF(0.5f, 0.5f, width - 0.5f, height - 0.5f), brush.Get(), 1.0f);
    }

    for (std::size_t i = 0; i < layout.items.size(); ++i) {
        const TrayMenuItemLayout& item = layout.items[i];
        const bool active = highlighted.has_value() && *highlighted == i;

        if (active) {
            // The pill: the row itself, which is inset from the card by the padding and has 8 px corners.
            if (MakeBrush(target, palette.pill, brush)) {
                target->FillRoundedRectangle(D2D1::RoundedRect(ToRect(item.row), radius, radius), brush.Get());
            }
            // App-drawn focus is a 2 px ring in the focus token (tokens.json, focus). It is drawn inside the pill edge,
            // so it does not reach the neighbouring row, and only when the focus came from the keyboard: a pointer
            // highlight keeps the pill alone.
            if (focusRing && MakeBrush(target, palette.focus, brush)) {
                const float half = ring / 2.0f;
                const D2D1_RECT_F ringRect = D2D1::RectF(static_cast<float>(item.row.left) + half, static_cast<float>(item.row.top) + half,
                                                         static_cast<float>(item.row.right) - half,
                                                         static_cast<float>(item.row.bottom) - half);
                const float ringRadius = std::max(0.0f, radius - half);
                target->DrawRoundedRectangle(D2D1::RoundedRect(ringRect, ringRadius, ringRadius), brush.Get(), ring);
            }
        }

        // The glyph and the label: the text color, or the pill's text color on the highlighted row.
        if (MakeBrush(target, active ? palette.pillText : palette.text, brush)) {
            const wchar_t glyph = static_cast<wchar_t>(item.glyph);
            target->DrawText(&glyph, 1, glyph_.Get(), ToRect(item.icon), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE,
                             DWRITE_MEASURING_MODE_NATURAL);
            target->DrawText(item.name.c_str(), static_cast<UINT32>(item.name.size()), label_.Get(), ToRect(item.label), brush.Get(),
                             D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
        }
    }
}

}  // namespace vitalis
