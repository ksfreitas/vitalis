// NOMINMAX keeps the min and max macros of windows.h out of std::min and std::max in this file.
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "PanelCommon.h"

#include "PanelGeometry.h"
#include "Platform/CpuCoresLayout.h"
#include "Platform/PanelWordIds.h"
#include "Platform/Strings.h"
#include "Platform/Utf8Text.h"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

namespace vitalis::panel {
namespace {

// Label style: 12 px, weight 400, sans. The tokens have no size for it, so it is set here.
constexpr int kLabelFontSize = 12;
constexpr int kLabelFontWeight = 400;

// Width given to a measured line, large enough for any text of the panel.
constexpr float kMeasureWidth = 1.0e6f;
// Hero value: right aligned in a box of this width.
constexpr float kHeroWidth = 200.0f;
// The state line starts this far below the top of the hero: hero row (32) and gap (2).
constexpr float kStateLineOffset = 34.0f;
// State dot: 8 px diameter, then a 4 px gap to the state word.
constexpr float kDotRadius = 4.0f;
constexpr float kDotGap = 4.0f;
// Focus ring: 2 DIP stroke, drawn 1 DIP inside its rectangle.
constexpr float kFocusWidth = 2.0f;
constexpr float kFocusInset = 1.0f;
// Extra width of the state word box, so that the measured word is never clipped.
constexpr float kWordSlack = 1.0f;
// Vertical offsets inside one process row: the name and the value share a baseline (see DrawProcessList), and the bar sits
// below them.
constexpr float kProcessNameHeight = 18.0f;  // body line height
constexpr float kProcessBarTop = 8.0f;
// Extra width of a number value box, so that its glyphs are never clipped.
constexpr float kNumberValueSlack = 2.0f;
// 100 ns ticks in one minute.
constexpr std::int64_t kTicksPerMinute = 600000000;
// Buffer count for the locale strings, with the terminator.
constexpr int kLocaleBufferSize = 16;
// Dash and gap of the dashed guide of a line chart, in DIP.
constexpr float kChartDashes[] = {2.0f, 3.0f};

// The drawing resources kept between paints (F-D07, F-F12). A brush belongs to the render target that made it, so the brushes
// are kept for one target at a time. A stroke style belongs to its factory, and the tabular typography to its DirectWrite
// factory. Each owner is held here, so the address the cache compares cannot be reused while its entry is kept.
struct BrushEntry {
    D2D1_COLOR_F color;
    ComPtr<ID2D1SolidColorBrush> brush;
};
struct DrawingCache {
    ComPtr<ID2D1RenderTarget> target;
    std::vector<BrushEntry> brushes;
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1StrokeStyle> roundStroke;
    ComPtr<ID2D1StrokeStyle> dashedStroke;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IDWriteTypography> typography;
};

DrawingCache& Cache()
{
    static DrawingCache cache;
    return cache;
}

// A text format of the design: family, size and weight, no wrap, leading alignment and character trimming
// with an ellipsis. Null when DirectWrite fails.
ComPtr<IDWriteTextFormat> MakeStyle(IDWriteFactory* dwrite, const wchar_t* family, int size, int weight)
{
    ComPtr<IDWriteTextFormat> format;
    if (dwrite == nullptr ||
        FAILED(dwrite->CreateTextFormat(family, nullptr, static_cast<DWRITE_FONT_WEIGHT>(weight),
                                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                        static_cast<float>(size), kStyleLocale, format.ReleaseAndGetAddressOf()))) {
        return nullptr;
    }
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

    // The trimming sign is an ellipsis in the font of the format; SetTrimming needs it.
    ComPtr<IDWriteInlineObject> sign;
    if (FAILED(dwrite->CreateEllipsisTrimmingSign(format.Get(), sign.ReleaseAndGetAddressOf()))) {
        return nullptr;
    }
    const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    format->SetTrimming(&trimming, sign.Get());
    return format;
}

// Typography with tabular figures, applied to every layout of this file. Null when DirectWrite fails.
ComPtr<IDWriteTypography> MakeTabularTypography(IDWriteFactory* dwrite)
{
    ComPtr<IDWriteTypography> typography;
    if (FAILED(dwrite->CreateTypography(typography.ReleaseAndGetAddressOf()))) {
        return nullptr;
    }
    const DWRITE_FONT_FEATURE tabular{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
    if (FAILED(typography->AddFontFeature(tabular))) {
        return nullptr;
    }
    return typography;
}

// The tabular typography of a DirectWrite factory: created on first use for that factory and kept by the drawing cache.
// Null when DirectWrite fails.
ComPtr<IDWriteTypography> TabularTypography(IDWriteFactory* dwrite)
{
    if (dwrite == nullptr) {
        return nullptr;
    }
    DrawingCache& cache = Cache();
    if (cache.dwrite.Get() != dwrite || cache.typography.Get() == nullptr) {
        cache.dwrite = dwrite;
        cache.typography = MakeTabularTypography(dwrite);
    }
    return cache.typography;
}

// Height given to a one-line layout: at least one line, taken as twice the font size.
float LineHeight(IDWriteTextFormat* format)
{
    return std::max(1.0f, format->GetFontSize() * 2.0f);
}

DWRITE_TEXT_ALIGNMENT AlignmentOf(Align align)
{
    switch (align) {
    case Align::Center:
        return DWRITE_TEXT_ALIGNMENT_CENTER;
    case Align::Right:
        return DWRITE_TEXT_ALIGNMENT_TRAILING;
    case Align::Left:
    default:
        return DWRITE_TEXT_ALIGNMENT_LEADING;
    }
}

// One-line layout with no wrap and tabular figures. Null when DirectWrite fails.
ComPtr<IDWriteTextLayout> MakeLayout(IDWriteFactory* dwrite, IDWriteTextFormat* format, const std::wstring& text,
                                     float width, float height)
{
    ComPtr<IDWriteTextLayout> layout;
    const UINT32 length = static_cast<UINT32>(text.size());
    if (FAILED(dwrite->CreateTextLayout(text.c_str(), length, format, width, height,
                                        layout.ReleaseAndGetAddressOf()))) {
        return nullptr;
    }
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    const ComPtr<IDWriteTypography> typography = TabularTypography(dwrite);
    if (!typography) {
        return nullptr;
    }
    layout->SetTypography(typography.Get(), DWRITE_TEXT_RANGE{0, length});
    return layout;
}

// 100 ns ticks of a FILETIME, as a signed value.
std::int64_t FileTimeTicks(const FILETIME& time)
{
    ULARGE_INTEGER value{};
    value.LowPart = time.dwLowDateTime;
    value.HighPart = time.dwHighDateTime;
    return static_cast<std::int64_t>(value.QuadPart);
}

}  // namespace

bool TextStyles::Valid() const
{
    return title && body && caption && captionMono && readout && label && hero;
}

TextStyles MakeTextStyles(IDWriteFactory* dwrite)
{
    TextStyles styles;
    styles.title = MakeStyle(dwrite, kSansFamily, tokens::kTitleFontSize, tokens::kTitleFontWeight);
    styles.body = MakeStyle(dwrite, kSansFamily, tokens::kBodyFontSize, tokens::kBodyFontWeight);
    styles.caption = MakeStyle(dwrite, kSansFamily, tokens::kCaptionFontSize, tokens::kCaptionFontWeight);
    styles.captionMono = MakeStyle(dwrite, kMonoFamily, tokens::kCaptionFontSize, tokens::kCaptionFontWeight);
    styles.readout = MakeStyle(dwrite, kMonoFamily, tokens::kReadoutFontSize, tokens::kReadoutFontWeight);
    styles.label = MakeStyle(dwrite, kSansFamily, kLabelFontSize, kLabelFontWeight);
    styles.hero = MakeStyle(dwrite, kSansFamily, tokens::kMetricHeroFontSize, tokens::kMetricHeroFontWeight);
    return styles;
}

D2D1_COLOR_F ToColor(const tokens::Rgba& color)
{
    return D2D1::ColorF(static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f,
                        static_cast<float>(color.b) / 255.0f, static_cast<float>(color.a) / 255.0f);
}

ComPtr<ID2D1SolidColorBrush> MakeBrush(ID2D1RenderTarget* rt, const tokens::Rgba& color)
{
    return MakeBrush(rt, ToColor(color));
}

ComPtr<ID2D1SolidColorBrush> MakeBrush(ID2D1RenderTarget* rt, const D2D1_COLOR_F& color)
{
    if (rt == nullptr) {
        return nullptr;
    }
    DrawingCache& cache = Cache();
    if (cache.target.Get() != rt) {
        // The brushes of another target are not valid for this one.
        cache.brushes.clear();
        cache.target = rt;
    }
    for (const BrushEntry& entry : cache.brushes) {
        if (entry.color.r == color.r && entry.color.g == color.g && entry.color.b == color.b && entry.color.a == color.a) {
            return entry.brush;
        }
    }
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(rt->CreateSolidColorBrush(color, brush.ReleaseAndGetAddressOf()))) {
        return nullptr;
    }
    cache.brushes.push_back(BrushEntry{color, brush});
    return brush;
}

ID2D1StrokeStyle* ChartStrokeStyle(ID2D1RenderTarget* rt, bool dashed)
{
    if (rt == nullptr) {
        return nullptr;
    }
    ComPtr<ID2D1Factory> factory;
    rt->GetFactory(factory.ReleaseAndGetAddressOf());
    if (factory.Get() == nullptr) {
        return nullptr;
    }
    DrawingCache& cache = Cache();
    if (cache.factory.Get() != factory.Get()) {
        // The stroke styles of another factory are not valid for this one.
        cache.roundStroke.Reset();
        cache.dashedStroke.Reset();
        cache.factory = factory;
    }
    ComPtr<ID2D1StrokeStyle>& style = dashed ? cache.dashedStroke : cache.roundStroke;
    if (style.Get() == nullptr) {
        const D2D1_STROKE_STYLE_PROPERTIES roundProps = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        const D2D1_STROKE_STYLE_PROPERTIES dashedProps = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_MITER, 10.0f,
            D2D1_DASH_STYLE_CUSTOM, 0.0f);
        const HRESULT hr = dashed
                               ? factory->CreateStrokeStyle(dashedProps, kChartDashes, 2, style.ReleaseAndGetAddressOf())
                               : factory->CreateStrokeStyle(roundProps, nullptr, 0, style.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            return nullptr;
        }
    }
    return style.Get();
}

void ReleaseDrawingCache()
{
    DrawingCache& cache = Cache();
    cache.brushes.clear();
    cache.target.Reset();
    cache.factory.Reset();
    cache.roundStroke.Reset();
    cache.dashedStroke.Reset();
    cache.dwrite.Reset();
    cache.typography.Reset();
}

tokens::Rgba SeriesColor(const tokens::ThemeColors& theme, int slot)
{
    switch (slot) {
    case 1:
        return theme.kSeriesB;
    case 2:
        return theme.kSeriesC;
    case 3:
        return theme.kSeriesD;
    case 4:
        return theme.kSeriesE;
    case 5:
        return theme.kSeriesF;
    default:
        return theme.kSeriesA;
    }
}

void FillRect(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, const tokens::Rgba& color, float radius)
{
    const ComPtr<ID2D1SolidColorBrush> brush = MakeBrush(rt, color);
    if (!brush) {
        return;
    }
    if (radius > 0.0f) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brush.Get());
    } else {
        rt->FillRectangle(rect, brush.Get());
    }
}

void StrokeRect(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, const tokens::Rgba& color, float radius, float width)
{
    const ComPtr<ID2D1SolidColorBrush> brush = MakeBrush(rt, color);
    if (!brush) {
        return;
    }
    if (radius > 0.0f) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brush.Get(), width);
    } else {
        rt->DrawRectangle(rect, brush.Get(), width);
    }
}

void DrawOutsideFocusRing(ID2D1RenderTarget* rt, const D2D1_RECT_F& control, const tokens::ThemeColors& theme,
                          float radius)
{
    const DipEdges ring = FocusRingCenterline(DipEdges{control.left, control.top, control.right, control.bottom});
    StrokeRect(rt, D2D1::RectF(ring.left, ring.top, ring.right, ring.bottom), theme.kFocus, radius + kFocusRingOffset,
               kFocusRingWidth);
}

void FillDot(ID2D1RenderTarget* rt, float cx, float cy, float radius, const tokens::Rgba& color)
{
    const ComPtr<ID2D1SolidColorBrush> brush = MakeBrush(rt, color);
    if (!brush) {
        return;
    }
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush.Get());
}

void DrawRing(ID2D1RenderTarget* rt, const D2D1_RECT_F& box, float stroke, double percent, const tokens::Rgba& track,
              const tokens::Rgba& arc)
{
    if (rt == nullptr) {
        return;
    }
    const ComPtr<ID2D1SolidColorBrush> trackBrush = MakeBrush(rt, track);
    const ComPtr<ID2D1SolidColorBrush> arcBrush = MakeBrush(rt, arc);
    if (!trackBrush || !arcBrush) {
        return;
    }
    // The stroke sits inside the box: the centerline is half a stroke in from the edge.
    const float centerX = (box.left + box.right) / 2.0f;
    const float centerY = (box.top + box.bottom) / 2.0f;
    const float radius = (box.right - box.left - stroke) / 2.0f;
    if (radius <= 0.0f) {
        return;
    }
    const D2D1_ELLIPSE circle = D2D1::Ellipse(D2D1::Point2F(centerX, centerY), radius, radius);
    rt->DrawEllipse(circle, trackBrush.Get(), stroke);

    // The comparison is false for zero and for a value that is not a number, so neither draws an arc.
    if (!(percent > 0.0)) {
        return;
    }
    if (percent >= 100.0) {
        rt->DrawEllipse(circle, arcBrush.Get(), stroke);
        return;
    }
    ComPtr<ID2D1Factory> factory;
    rt->GetFactory(factory.ReleaseAndGetAddressOf());
    ComPtr<ID2D1PathGeometry> path;
    if (!factory || FAILED(factory->CreatePathGeometry(path.ReleaseAndGetAddressOf()))) {
        return;
    }
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(path->Open(sink.ReleaseAndGetAddressOf()))) {
        return;
    }
    const CorePoint end = CoreArcEnd(percent, radius, centerX, centerY);
    sink->BeginFigure(D2D1::Point2F(centerX, centerY - radius), D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(end.x, end.y), D2D1::SizeF(radius, radius), 0.0f,
                                  D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                  percent > 50.0 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) {
        return;
    }
    rt->DrawGeometry(path.Get(), arcBrush.Get(), stroke);
}

void DrawCard(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, const tokens::ThemeColors& theme)
{
    FillRect(rt, rect, theme.kSurfaceRaised, kCardRadius);
}

void DrawFocusRing(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, const tokens::ThemeColors& theme, float radius)
{
    const D2D1_RECT_F inset = D2D1::RectF(rect.left + kFocusInset, rect.top + kFocusInset, rect.right - kFocusInset,
                                          rect.bottom - kFocusInset);
    StrokeRect(rt, inset, theme.kFocus, radius, kFocusWidth);
}

void DrawLine(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, IDWriteTextFormat* format, const std::wstring& text,
              const D2D1_RECT_F& rect, const tokens::Rgba& color, Align align)
{
    if (rt == nullptr || dwrite == nullptr || format == nullptr || text.empty()) {
        return;
    }
    const ComPtr<ID2D1SolidColorBrush> brush = MakeBrush(rt, color);
    if (!brush) {
        return;
    }
    const float width = rect.right - rect.left;
    const float height = std::max({1.0f, rect.bottom - rect.top, LineHeight(format)});
    const ComPtr<IDWriteTextLayout> layout = MakeLayout(dwrite, format, text, width, height);
    if (!layout) {
        return;
    }
    layout->SetTextAlignment(AlignmentOf(align));
    rt->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

float MeasureLine(IDWriteFactory* dwrite, IDWriteTextFormat* format, const std::wstring& text)
{
    if (dwrite == nullptr || format == nullptr || text.empty()) {
        return 0.0f;
    }
    const ComPtr<IDWriteTextLayout> layout = MakeLayout(dwrite, format, text, kMeasureWidth, LineHeight(format));
    if (!layout) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) {
        return 0.0f;
    }
    return metrics.widthIncludingTrailingWhitespace;
}

float LineBaseline(IDWriteFactory* dwrite, IDWriteTextFormat* format)
{
    if (dwrite == nullptr || format == nullptr) {
        return 0.0f;
    }
    // Any one-line text gives the baseline of the format: the metrics of a single line do not depend on its glyphs.
    const ComPtr<IDWriteTextLayout> layout = MakeLayout(dwrite, format, L"0", kMeasureWidth, LineHeight(format));
    if (!layout) {
        return 0.0f;
    }
    DWRITE_LINE_METRICS metrics{};
    UINT32 count = 0;
    if (FAILED(layout->GetLineMetrics(&metrics, 1, &count)) || count == 0) {
        return 0.0f;
    }
    return metrics.baseline;
}

void DrawSectionTitle(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                      const tokens::ThemeColors& theme, const std::wstring& text, float left, float top)
{
    DrawLine(rt, dwrite, styles.title.Get(), text, D2D1::RectF(left, top, kWidth - kPad, top + kTitleHeight),
             theme.kInk, Align::Left);
}

void DrawHero(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles, const tokens::ThemeColors& theme,
              const std::wstring& text, std::uint8_t state, const std::wstring& stateLine, float right, float top)
{
    // The value takes the color of its state role: ink, or the warning or critical status color.
    const ThemeColorField valueField = HeroValueColorField(HeroValueRole(state));
    DrawLine(rt, dwrite, styles.hero.Get(), text, D2D1::RectF(right - kHeroWidth, top, right, top + kHeroHeight),
             theme.*valueField, Align::Right);

    // State line: the dot, a gap, then the state line (the word and its limit), all right aligned to right.
    const float lineWidth = MeasureLine(dwrite, styles.caption.Get(), stateLine);
    const float lineTop = top + kStateLineOffset;
    const float lineLeft = right - lineWidth - kWordSlack;
    DrawLine(rt, dwrite, styles.caption.Get(), stateLine,
             D2D1::RectF(lineLeft, lineTop, right, lineTop + kCaptionHeight), theme.kInkMuted, Align::Right);
    const float dotCenterX = right - lineWidth - kDotGap - kDotRadius;
    const float dotCenterY = lineTop + kCaptionHeight / 2.0f;
    FillDot(rt, dotCenterX, dotCenterY, kDotRadius, StateColor(theme, state));
}

void DrawSubtitle(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                  const tokens::ThemeColors& theme, const std::wstring& text, float left, float top, float maxWidth)
{
    DrawLine(rt, dwrite, styles.captionMono.Get(), text,
             D2D1::RectF(left, top, left + maxWidth, top + kCaptionHeight), theme.kInkMuted, Align::Left);
}

void DrawNumbersGrid(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                     const tokens::ThemeColors& theme, const std::vector<NumberRow>& rows, float left, float right,
                     float top)
{
    // The label and the value share a baseline: each top is moved by its own baseline distance from the common one.
    const float labelBaseline = LineBaseline(dwrite, styles.label.Get());
    const float valueBaseline = LineBaseline(dwrite, styles.readout.Get());
    const float commonBaseline = std::max(labelBaseline, valueBaseline);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const NumberRow& row = rows[i];
        const float rowTop = top + static_cast<float>(i) * kNumberRowPitch;
        const float valueTop = rowTop + commonBaseline - valueBaseline;
        const float labelTop = rowTop + commonBaseline - labelBaseline;

        // The value is measured first, so that the label can be trimmed before it.
        const float valueWidth = MeasureLine(dwrite, styles.readout.Get(), row.value) + kNumberValueSlack;
        // A critical row draws its value in the critical status color (NumberRow.critical).
        DrawLine(rt, dwrite, styles.readout.Get(), row.value,
                 D2D1::RectF(right - valueWidth, valueTop, right, valueTop + kReadoutHeight),
                 row.critical ? theme.kStatusCrit : theme.kInk, Align::Right);
        DrawLine(rt, dwrite, styles.label.Get(), row.label,
                 D2D1::RectF(left, labelTop, right - valueWidth - kGap, labelTop + kReadoutHeight), theme.kInkMuted,
                 Align::Left);

        // The detail follows the label on the same baseline. It is cut with an ellipsis where the value starts, and it is
        // left out when the label has used up the room, so it never overlaps the label.
        if (!row.detail.empty()) {
            const float labelWidth = MeasureLine(dwrite, styles.label.Get(), row.label);
            const float detailLeft = left + labelWidth + kGap;
            const float detailRight = right - valueWidth - kGap;
            if (detailLeft < detailRight) {
                DrawLine(rt, dwrite, styles.label.Get(), row.detail,
                         D2D1::RectF(detailLeft, labelTop, detailRight, labelTop + kReadoutHeight), theme.kInkMuted,
                         Align::Left);
            }
        }
    }
}

void DrawProcessList(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                     const tokens::ThemeColors& theme, const std::vector<ProcessRowView>& rows, float left, float right,
                     float top)
{
    const float barLeft = left + kProcessNameWidth + kProcessColumnGap;
    const float barRight = barLeft + kProcessBarWidth;
    const float valueLeft = right - kProcessValueWidth;
    const float barRadius = std::min(kSmallRadius, kProcessBarHeight / 2.0f);

    // The name and the value share a baseline: each top is moved by its own baseline distance from the common one.
    const float nameBaseline = LineBaseline(dwrite, styles.body.Get());
    const float valueBaseline = LineBaseline(dwrite, styles.readout.Get());
    const float commonBaseline = std::max(nameBaseline, valueBaseline);

    for (std::size_t i = 0; i < rows.size(); ++i) {
        const ProcessRowView& row = rows[i];
        // A row without a process (the card reserves its rows) stays empty, with the same pitch.
        if (row.name.empty() && row.value.empty()) {
            continue;
        }
        const float rowTop = top + static_cast<float>(i) * kProcessRowPitch;
        const float nameTop = rowTop + commonBaseline - nameBaseline;
        const float valueTop = rowTop + commonBaseline - valueBaseline;

        DrawLine(rt, dwrite, styles.body.Get(), row.name,
                 D2D1::RectF(left, nameTop, left + kProcessNameWidth, nameTop + kProcessNameHeight), theme.kInk,
                 Align::Left);

        // Track of the bar, then the filled part for the clamped fraction.
        const float barTop = rowTop + kProcessBarTop;
        const float barBottom = barTop + kProcessBarHeight;
        FillRect(rt, D2D1::RectF(barLeft, barTop, barRight, barBottom), theme.kSurfaceSunken, kSmallRadius);
        const float fraction = std::clamp(row.fraction, 0.0f, 1.0f);
        const float filledWidth = kProcessBarWidth * fraction;
        if (filledWidth > 0.0f) {
            FillRect(rt, D2D1::RectF(barLeft, barTop, barLeft + filledWidth, barBottom), SeriesColor(theme, 0),
                     barRadius);
        }

        DrawLine(rt, dwrite, styles.readout.Get(), row.value,
                 D2D1::RectF(valueLeft, valueTop, right, valueTop + kReadoutHeight), theme.kInk, Align::Right);
    }
}

void DrawProcessEmptyLine(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                          const tokens::ThemeColors& theme, const std::wstring& text, float left, float right,
                          float rowTop)
{
    if (text.empty()) {
        return;
    }
    // The line sits where a name sits, so its baseline is the name's baseline in the first row.
    const float nameBaseline = LineBaseline(dwrite, styles.body.Get());
    const float commonBaseline = std::max(nameBaseline, LineBaseline(dwrite, styles.readout.Get()));
    const float top = rowTop + commonBaseline - nameBaseline;
    DrawLine(rt, dwrite, styles.body.Get(), text, D2D1::RectF(left, top, right, top + kProcessNameHeight), theme.kInkMuted,
             Align::Left);
}

std::wstring Text(unsigned id)
{
    static const LANGID kLanguage = SystemLanguage();
    return LoadStringForLanguage(id, kLanguage);
}

std::wstring Utf16(const std::string& text)
{
    return vitalis::Utf8ToUtf16(text);
}

std::wstring StateWord(std::uint8_t state)
{
    return Text(StateWordId(state));
}

tokens::Rgba StateColor(const tokens::ThemeColors& theme, std::uint8_t state)
{
    switch (StateRoleOf(state)) {
    case StateRole::Ok:
        return theme.kStatusOk;
    case StateRole::Warn:
        return theme.kStatusWarn;
    case StateRole::Crit:
        return theme.kStatusCrit;
    case StateRole::Muted:
    default:
        return theme.kInkMuted;
    }
}

bool DayFirstDates()
{
    wchar_t buffer[kLocaleBufferSize] = {};
    const int count = GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IDATE, buffer, kLocaleBufferSize);
    if (count <= 1) {
        return false;
    }
    // LOCALE_IDATE: 0 = month-day-year, 1 = day-month-year, 2 = year-month-day. Only 1 is day first.
    return buffer[0] == L'1';
}

std::int32_t LocalUtcOffsetMinutes()
{
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    FILETIME local{};
    if (!FileTimeToLocalFileTime(&utc, &local)) {
        return 0;
    }
    // Both values are 100 ns ticks of the same instant, so the difference is the bias of the local zone.
    const std::int64_t ticks = FileTimeTicks(local) - FileTimeTicks(utc);
    return static_cast<std::int32_t>(ticks / kTicksPerMinute);
}

}  // namespace vitalis::panel
