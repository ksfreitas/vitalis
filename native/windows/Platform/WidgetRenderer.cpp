// Direct2D drawing of the taskbar widget items. Declarations and the drawing rules are in WidgetRenderer.h.
#include "WidgetRenderer.h"

#include "Tokens.h"

#include <dwrite_1.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

namespace vitalis {

// Per-draw state: the target, its brush and stroke style, the device origin of the item and the colors of its states.
struct WidgetFrame {
    ID2D1RenderTarget* target = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    ID2D1StrokeStyle* stroke = nullptr;
    float scale = 1.0f;
    float ox = 0.0f;  // origin of the item on the target, in DIP
    float oy = 0.0f;
    tokens::Rgba ink{};
    tokens::Rgba label{};
    tokens::Rgba dim{};
    tokens::Rgba labelDim{};
    tokens::Rgba track{};
    tokens::Rgba accent{};  // value color of the states warning and critical; ink in normal; dim when unavailable
};

namespace {

using Microsoft::WRL::ComPtr;
using tokens::Rgba;
using Levels = WidgetSeries::Levels;

constexpr float kPi = 3.14159265f;
constexpr float kTwoPi = 2.0f * kPi;
constexpr wchar_t kPrimaryFamily[] = L"Segoe UI Variable Text";
constexpr wchar_t kFallbackFamily[] = L"Segoe UI";
constexpr wchar_t kEnDash[] = {static_cast<wchar_t>(0x2013), L'\0'};
constexpr float kLayoutLimit = 10000.0f;  // the box of a text line; no line wraps (DWRITE_WORD_WRAPPING_NO_WRAP)
constexpr float kDefaultCapRatio = 0.7f;  // cap height over em, when the font metrics cannot be read
constexpr std::size_t kMaxCachedFormats = 48;
constexpr std::size_t kMaxCachedWidths = 64;   // text widths; the cache is cleared when it reaches this count
constexpr std::size_t kMaxCachedLayouts = 64;  // laid-out lines; cleared when it reaches this count
constexpr std::size_t kMaxCachedClips = 16;    // rounded clip masks of the chart boxes; cleared when it reaches this count
constexpr float kSizeSteps = 10.0f;            // font sizes are used at steps of 0.1 DIP
constexpr int kWeightMedium = 500;
constexpr int kWeightSemibold = 600;
constexpr int kWeightBold = 700;
constexpr float kItemHeight = static_cast<float>(tokens::kTaskbarWidgetItemHeight);
constexpr float kChartCorner = 2.0f;
constexpr float kLabelSize = 8.0f;
constexpr float kLabelTracking = 0.6f;
constexpr float kStackValueSize = 11.0f;
constexpr float kGlyphValueSize = 13.0f;
constexpr float kFusedValueSize = 10.0f;
// Baselines in bottom-up distances, as the macOS drawing gives them; they are converted to top-down positions.
constexpr float kStackValueUp = 1.5f;
constexpr float kLabelGapUp = 2.0f;
constexpr float kFusedLowerUp = 1.0f;
constexpr float kFusedRowGapUp = 1.5f;
constexpr float kArrowSize = 6.0f;
constexpr float kLineWidth = 1.0f;  // glyph and arrow strokes
constexpr float kRingRadius = 6.0f;
constexpr float kRingStroke = 2.0f;
constexpr float kAreaHeight = 14.0f;  // the chart box less 2 DIP
constexpr float kMirroredHalf = 7.0f;
constexpr float kAxisThickness = 1.0f;
constexpr float kLevelMax = 64.0f;
constexpr std::size_t kLastSample = WidgetSeries::kSampleCount - 1;
constexpr std::size_t kIntervals = WidgetSeries::kSampleCount - 1;

// Arrows of the fused network rows: a 6 DIP square, the tip on the top edge (up) or the bottom edge (down).
constexpr GlyphCommand MoveAt(float x, float y)
{
    return GlyphCommand{GlyphVerb::MoveTo, GlyphPaint::Stroke, x, y, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false};
}
constexpr GlyphCommand LineAt(float x, float y)
{
    return GlyphCommand{GlyphVerb::LineTo, GlyphPaint::Stroke, x, y, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false};
}
constexpr GlyphCommand kArrowUp[] = {MoveAt(3.0f, 6.0f), LineAt(3.0f, 0.0f), MoveAt(0.0f, 3.0f), LineAt(3.0f, 0.0f),
                                     LineAt(6.0f, 3.0f)};
constexpr GlyphCommand kArrowDown[] = {MoveAt(3.0f, 0.0f), LineAt(3.0f, 6.0f), MoveAt(0.0f, 3.0f), LineAt(3.0f, 6.0f),
                                       LineAt(6.0f, 3.0f)};

// Rounds a DIP value to a whole device pixel: round(v * scale) / scale.
float Snap(float value, float scale)
{
    return std::round(value * scale) / scale;
}

// The font size of the text caches: the nearest 0.1 DIP. Fitted sizes differ by 2 percent per step, so a sweep of widths
// would otherwise create a new format for every value.
float QuantizeSize(float sizeDip)
{
    return std::round(sizeDip * kSizeSteps) / kSizeSteps;
}

bool SameRect(const D2D1_RECT_F& a, const D2D1_RECT_F& b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

D2D1_COLOR_F ToD2D(const Rgba& color)
{
    return D2D1::ColorF(static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f,
                        static_cast<float>(color.b) / 255.0f, static_cast<float>(color.a) / 255.0f);
}

bool SameRgb(const Rgba& a, const Rgba& b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

// The tray-track of the token set whose tray-ink the palette uses. TaskbarPalette keeps no track of its own.
Rgba TrackOf(const TaskbarPalette& palette)
{
    return SameRgb(palette.ink, tokens::kLight.kTrayInk) ? tokens::kLight.kTrayTrack : tokens::kDark.kTrayTrack;
}

// The value color: the state color for warning and critical when alert color is on, dim when unavailable, ink otherwise.
Rgba AccentOf(const TaskbarPalette& palette, WidgetItemState state, bool alertColor)
{
    if (state == WidgetItemState::Unavailable) {
        return palette.dim;
    }
    if (alertColor && state == WidgetItemState::Warning) {
        return palette.warning;
    }
    if (alertColor && state == WidgetItemState::Critical) {
        return palette.critical;
    }
    return palette.ink;
}

D2D1_POINT_2F Abs(const WidgetFrame& frame, float x, float y)
{
    return D2D1::Point2F(frame.ox + x, frame.oy + y);
}

D2D1_ROUNDED_RECT BoxRounded(const WidgetFrame& frame, const WidgetRect& box)
{
    return D2D1::RoundedRect(D2D1::RectF(frame.ox + box.left, frame.oy + box.top, frame.ox + box.right, frame.oy + box.bottom),
                             kChartCorner, kChartCorner);
}

bool SamePoint(const D2D1_POINT_2F& a, const D2D1_POINT_2F& b)
{
    return std::fabs(a.x - b.x) < 1e-4f && std::fabs(a.y - b.y) < 1e-4f;
}

D2D1_POINT_2F PointOnCircle(const D2D1_POINT_2F& center, float radius, float angle)
{
    return D2D1::Point2F(center.x + radius * std::cos(angle), center.y + radius * std::sin(angle));
}

bool IsPrimitive(const GlyphCommand& command)
{
    return command.verb == GlyphVerb::Rect || command.verb == GlyphVerb::Ellipse;
}

// Writes the path verbs of commands into path. Every figure is stroked; Close ends its figure as a closed one. The
// direction of an arc follows GlyphCommand::clockwise: false sweeps from startAngle up to endAngle.
bool WritePath(ID2D1PathGeometry* path, std::span<const GlyphCommand> commands)
{
    ComPtr<ID2D1GeometrySink> sink;
    if (path == nullptr || FAILED(path->Open(sink.ReleaseAndGetAddressOf()))) {
        return false;
    }
    bool open = false;
    D2D1_POINT_2F start = D2D1::Point2F(0.0f, 0.0f);
    D2D1_POINT_2F current = start;
    for (const GlyphCommand& command : commands) {
        switch (command.verb) {
        case GlyphVerb::MoveTo:
            if (open) {
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
            }
            start = D2D1::Point2F(command.x, command.y);
            current = start;
            sink->BeginFigure(start, D2D1_FIGURE_BEGIN_HOLLOW);
            open = true;
            break;
        case GlyphVerb::LineTo:
            if (!open) {
                start = current;
                sink->BeginFigure(current, D2D1_FIGURE_BEGIN_HOLLOW);
                open = true;
            }
            current = D2D1::Point2F(command.x, command.y);
            sink->AddLine(current);
            break;
        case GlyphVerb::Close:
            if (open) {
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                open = false;
            }
            current = start;
            break;
        case GlyphVerb::Arc: {
            const D2D1_POINT_2F center = D2D1::Point2F(command.x, command.y);
            const D2D1_POINT_2F from = PointOnCircle(center, command.radius, command.startAngle);
            const D2D1_POINT_2F to = PointOnCircle(center, command.radius, command.endAngle);
            if (!open) {
                start = from;
                sink->BeginFigure(from, D2D1_FIGURE_BEGIN_HOLLOW);
                open = true;
            } else if (!SamePoint(current, from)) {
                sink->AddLine(from);
            }
            const float direction = command.clockwise ? -1.0f : 1.0f;
            float sweep = std::fmod((command.endAngle - command.startAngle) * direction, kTwoPi);
            if (sweep < 0.0f) {
                sweep += kTwoPi;
            }
            sink->AddArc(D2D1::ArcSegment(to, D2D1::SizeF(command.radius, command.radius), 0.0f,
                                          direction > 0.0f ? D2D1_SWEEP_DIRECTION_CLOCKWISE
                                                           : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                          sweep > kPi ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            current = to;
            break;
        }
        case GlyphVerb::Ellipse:
        case GlyphVerb::Rect:
            break;  // drawn as primitives, never part of a path run
        }
    }
    if (open) {
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
    }
    return SUCCEEDED(sink->Close());
}

ComPtr<ID2D1PathGeometry> MakePathGeometry(ID2D1Factory* factory, std::span<const GlyphCommand> commands)
{
    ComPtr<ID2D1PathGeometry> path;
    if (factory == nullptr || FAILED(factory->CreatePathGeometry(path.ReleaseAndGetAddressOf())) ||
        !WritePath(path.Get(), commands)) {
        path.Reset();
    }
    return path;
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

// Cap height over em of the first face of the family at a weight, from the font metrics.
float CapRatioOf(IDWriteFactory* dwrite, const std::wstring& family, int weight)
{
    ComPtr<IDWriteFontCollection> fonts;
    if (dwrite == nullptr || FAILED(dwrite->GetSystemFontCollection(fonts.ReleaseAndGetAddressOf()))) {
        return kDefaultCapRatio;
    }
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(fonts->FindFamilyName(family.c_str(), &index, &exists)) || !exists) {
        return kDefaultCapRatio;
    }
    ComPtr<IDWriteFontFamily> fontFamily;
    if (FAILED(fonts->GetFontFamily(index, fontFamily.ReleaseAndGetAddressOf()))) {
        return kDefaultCapRatio;
    }
    ComPtr<IDWriteFont> font;
    if (FAILED(fontFamily->GetFirstMatchingFont(static_cast<DWRITE_FONT_WEIGHT>(weight), DWRITE_FONT_STRETCH_NORMAL,
                                                DWRITE_FONT_STYLE_NORMAL, font.ReleaseAndGetAddressOf()))) {
        return kDefaultCapRatio;
    }
    ComPtr<IDWriteFontFace> face;
    if (FAILED(font->CreateFontFace(face.ReleaseAndGetAddressOf()))) {
        return kDefaultCapRatio;
    }
    DWRITE_FONT_METRICS metrics{};
    face->GetMetrics(&metrics);
    if (metrics.designUnitsPerEm == 0) {
        return kDefaultCapRatio;
    }
    return static_cast<float>(metrics.capHeight) / static_cast<float>(metrics.designUnitsPerEm);
}

// The value series of the drawn item, as levels 0 to 64. Percent series are 0 to 1 already; network series are scaled
// on the common scale of the item; disk bars are normalized already. A missing series is all zeros.
void ComputeLevels(const WidgetItemDraw& draw, Levels& primary, Levels& secondary)
{
    primary.fill(0);
    secondary.fill(0);
    const WidgetItemKind kind = draw.spec.kind;
    if (kind == WidgetItemKind::MirroredArea) {
        for (std::size_t i = 0; i < primary.size(); ++i) {
            if (draw.writeBars != nullptr) {
                primary[i] = Quantize((*draw.writeBars)[i]);
            }
            if (draw.readBars != nullptr) {
                secondary[i] = Quantize((*draw.readBars)[i]);
            }
        }
        return;
    }
    const WidgetSeries empty;
    const WidgetSeries& up = draw.series != nullptr ? *draw.series : empty;
    const WidgetSeries& down = draw.series2 != nullptr ? *draw.series2 : empty;
    if (kind == WidgetItemKind::FusedNetwork) {
        const float scale = FusedNetworkScale(up, down);
        if (!draw.spec.value.empty()) {
            primary = up.ScaledSamples(scale);
        }
        if (!draw.spec.secondValue.empty()) {
            secondary = down.ScaledSamples(scale);
        }
        return;
    }
    if (kind == WidgetItemKind::Area || kind == WidgetItemKind::Ring) {
        primary = draw.networkRates ? up.ScaledSamples(SingleNetworkScale(up)) : up.Samples();
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// DirectWriteTextMeasure
// ---------------------------------------------------------------------------

DirectWriteTextMeasure::DirectWriteTextMeasure(IDWriteFactory* dwrite) : dwrite_(dwrite)
{
    if (!dwrite_) {
        return;
    }
    family_ = ChooseFamily(dwrite_.Get());
    const DWRITE_FONT_FEATURE tnum{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
    if (SUCCEEDED(dwrite_->CreateTypography(typography_.ReleaseAndGetAddressOf()))) {
        typography_->AddFontFeature(tnum);
    }
    capSemibold_ = CapRatioOf(dwrite_.Get(), family_, kWeightSemibold);
    capMedium_ = CapRatioOf(dwrite_.Get(), family_, kWeightMedium);
}

float DirectWriteTextMeasure::Width(std::wstring_view text, float sizeDip, int weight) const
{
    const float size = QuantizeSize(sizeDip);
    for (const WidthEntry& entry : widths_) {
        if (entry.sizeDip == size && entry.weight == weight && std::wstring_view(entry.text) == text) {
            return entry.width;
        }
    }
    float width = 0.0f;
    const ComPtr<IDWriteTextLayout> layout = CreateLine(text, size, weight, false);
    DWRITE_TEXT_METRICS metrics{};
    if (layout && SUCCEEDED(layout->GetMetrics(&metrics))) {
        width = metrics.widthIncludingTrailingWhitespace;
    }
    if (widths_.size() >= kMaxCachedWidths) {
        widths_.clear();
    }
    widths_.push_back(WidthEntry{std::wstring(text), size, weight, width});
    return width;
}

ComPtr<IDWriteTextLayout> DirectWriteTextMeasure::Line(std::wstring_view text, float sizeDip, int weight,
                                                       bool tracked) const
{
    const float size = QuantizeSize(sizeDip);
    for (const LayoutEntry& entry : layouts_) {
        if (entry.sizeDip == size && entry.weight == weight && entry.tracked == tracked &&
            std::wstring_view(entry.text) == text) {
            return entry.layout;
        }
    }
    ComPtr<IDWriteTextLayout> layout = CreateLine(text, size, weight, tracked);
    if (layout) {
        if (layouts_.size() >= kMaxCachedLayouts) {
            layouts_.clear();
        }
        layouts_.push_back(LayoutEntry{std::wstring(text), size, weight, tracked, layout});
    }
    return layout;
}

ComPtr<IDWriteTextLayout> DirectWriteTextMeasure::CreateLine(std::wstring_view text, float sizeDip, int weight,
                                                             bool tracked) const
{
    ComPtr<IDWriteTextLayout> layout;
    if (!dwrite_ || text.empty()) {
        return layout;
    }
    IDWriteTextFormat* format = Format(sizeDip, weight);
    if (format == nullptr) {
        return layout;
    }
    const auto length = static_cast<UINT32>(text.size());
    if (FAILED(dwrite_->CreateTextLayout(text.data(), length, format, kLayoutLimit, kLayoutLimit,
                                         layout.ReleaseAndGetAddressOf()))) {
        layout.Reset();
        return layout;
    }
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    if (typography_) {
        layout->SetTypography(typography_.Get(), DWRITE_TEXT_RANGE{0, length});
    }
    if (tracked && length > 1) {
        ComPtr<IDWriteTextLayout1> layout1;
        if (SUCCEEDED(layout.As(&layout1))) {
            layout1->SetCharacterSpacing(0.0f, kLabelTracking, 0.0f, DWRITE_TEXT_RANGE{0, length - 1});
        }
    }
    return layout;
}

float DirectWriteTextMeasure::CapHeightRatio(int weight) const
{
    return weight == kWeightMedium ? capMedium_ : capSemibold_;
}

IDWriteTextFormat* DirectWriteTextMeasure::Format(float sizeDip, int weight) const
{
    for (const FormatEntry& entry : formats_) {
        if (entry.sizeDip == sizeDip && entry.weight == weight) {
            return entry.format.Get();
        }
    }
    if (formats_.size() >= kMaxCachedFormats) {
        formats_.clear();
    }
    FormatEntry entry;
    entry.sizeDip = sizeDip;
    entry.weight = weight;
    if (FAILED(dwrite_->CreateTextFormat(family_.c_str(), nullptr, static_cast<DWRITE_FONT_WEIGHT>(weight),
                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sizeDip, L"en-us",
                                         entry.format.ReleaseAndGetAddressOf()))) {
        return nullptr;
    }
    formats_.push_back(std::move(entry));
    return formats_.back().format.Get();
}

// ---------------------------------------------------------------------------
// WidgetRenderer
// ---------------------------------------------------------------------------

WidgetRenderer::WidgetRenderer(IDWriteFactory* dwrite, ID2D1Factory* d2d) : d2d_(d2d), text_(dwrite)
{
    if (!d2d_) {
        return;
    }
    d2d_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
                                                        D2D1_LINE_JOIN_MITER),
                            nullptr, 0, strokeStyle_.ReleaseAndGetAddressOf());
    for (std::size_t i = 0; i < glyphs_.size(); ++i) {
        BuildGlyph(static_cast<GlyphId>(i));
    }
    arrowUp_ = MakePathGeometry(d2d_.Get(), std::span<const GlyphCommand>(kArrowUp));
    arrowDown_ = MakePathGeometry(d2d_.Get(), std::span<const GlyphCommand>(kArrowDown));
}

void WidgetRenderer::BuildGlyph(GlyphId id)
{
    const std::span<const GlyphCommand> commands = GlyphPath(id);
    std::vector<GlyphRun>& runs = glyphs_[static_cast<std::size_t>(id)];
    std::size_t index = 0;
    while (index < commands.size()) {
        GlyphRun run;
        run.first = index;
        if (IsPrimitive(commands[index])) {
            run.primitive = true;
            run.count = 1;
            ++index;
        } else {
            while (index < commands.size() && !IsPrimitive(commands[index])) {
                ++index;
            }
            run.count = index - run.first;
            run.path = MakePathGeometry(d2d_.Get(), commands.subspan(run.first, run.count));
            if (!run.path) {
                continue;  // the glyph loses this run; the other runs still draw
            }
        }
        runs.push_back(std::move(run));
    }
}

bool WidgetRenderer::EnsureBrush(ID2D1RenderTarget* target)
{
    if (brush_ && brushTarget_.Get() == target) {
        return true;
    }
    brush_.Reset();
    brushTarget_ = target;
    return SUCCEEDED(target->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), D2D1::BrushProperties(),
                                                   brush_.ReleaseAndGetAddressOf()));
}

void WidgetRenderer::Draw(ID2D1RenderTarget* target, const TaskbarPalette& palette, const WidgetItemDraw& draw, float x,
                          float y)
{
    if (target == nullptr || !d2d_ || !text_.IsReady() || !EnsureBrush(target)) {
        return;
    }
    const float scale = draw.scale > 0.0f ? draw.scale : 1.0f;
    const bool unavailable = draw.state == WidgetItemState::Unavailable;

    WidgetFrame frame;
    frame.target = target;
    frame.brush = brush_.Get();
    frame.stroke = strokeStyle_.Get();
    frame.scale = scale;
    frame.ox = Snap(x, scale);
    frame.oy = Snap(y, scale);
    frame.ink = palette.ink;
    frame.label = palette.label;
    frame.dim = palette.dim;
    frame.labelDim = palette.labelDim;
    frame.track = TrackOf(palette);
    frame.accent = AccentOf(palette, draw.state, draw.alertColor);

    const ItemMeasure measure = MeasureItem(draw.spec, text_, draw.compact);
    Levels primary{};
    Levels secondary{};
    ComputeLevels(draw, primary, secondary);

    // Baselines, from the macOS formulas in bottom-up distances, converted to the top-down ones of the item.
    const float capSemibold = text_.CapHeightRatio(kWeightSemibold);
    const float capMedium = text_.CapHeightRatio(kWeightMedium);
    const float stackValueUp = Snap(kStackValueUp, scale);
    const float stackLabelUp = Snap(stackValueUp + capSemibold * kStackValueSize + kLabelGapUp, scale);
    const float glyphValueUp = Snap((kItemHeight - capMedium * kGlyphValueSize) / 2.0f, scale);
    const float fusedLowerUp = Snap(kFusedLowerUp, scale);
    const float fusedUpperUp = Snap(fusedLowerUp + capSemibold * kFusedValueSize + kFusedRowGapUp, scale);
    const float fusedArrowInset = (capSemibold * kFusedValueSize - kArrowSize) / 2.0f;
    const bool fused = draw.spec.kind == WidgetItemKind::FusedNetwork;
    const bool inkValue = draw.spec.kind == WidgetItemKind::Ring || draw.spec.kind == WidgetItemKind::Area;

    for (std::size_t i = 0; i < measure.partCount; ++i) {
        const WidgetPart& part = measure.parts[i];
        const WidgetRect& box = part.rect;
        switch (part.kind) {
        case WidgetPartKind::Label:
            DrawText(frame, draw.spec.label, kLabelSize, kWeightBold, true, unavailable ? frame.labelDim : frame.label,
                     box, kItemHeight - stackLabelUp, false);
            break;
        case WidgetPartKind::Value:
            if (fused) {
                const bool upload = part.row == 0;
                const std::wstring_view reading = upload ? draw.spec.value : draw.spec.secondValue;
                const bool noReading = reading.empty();
                const std::wstring_view text = unavailable || noReading ? std::wstring_view(kEnDash) : reading;
                const Rgba color = unavailable ? frame.dim : (noReading ? frame.accent : frame.ink);
                const float baseline = upload ? fusedUpperUp : fusedLowerUp;
                DrawText(frame, text, part.fontSizeDip, kWeightSemibold, false, color, box, kItemHeight - baseline,
                         part.clipped);
            } else if (draw.spec.kind == WidgetItemKind::Glyph) {
                // No reading shows the en dash in dim, as unavailable does (contracts.md).
                const bool noReading = draw.spec.value.empty();
                const std::wstring_view text = unavailable || noReading ? std::wstring_view(kEnDash) : draw.spec.value;
                const Rgba color = unavailable || noReading ? frame.dim : frame.accent;
                DrawText(frame, text, part.fontSizeDip, kWeightMedium, false, color, box, kItemHeight - glyphValueUp,
                         part.clipped);
            } else {
                // No reading shows the en dash in dim, as unavailable does (contracts.md).
                const bool noReading = draw.spec.value.empty();
                const std::wstring_view text = unavailable || noReading ? std::wstring_view(kEnDash) : draw.spec.value;
                const Rgba color = unavailable || noReading ? frame.dim : (inkValue ? frame.ink : frame.accent);
                DrawText(frame, text, part.fontSizeDip, kWeightSemibold, false, color, box, kItemHeight - stackValueUp,
                         part.clipped);
            }
            break;
        case WidgetPartKind::Arrow: {
            const float baseline = part.row == 0 ? fusedUpperUp : fusedLowerUp;
            const float arrowUp = Snap(baseline + fusedArrowInset, scale);
            DrawArrow(frame, part.row == 0, box.left, kItemHeight - arrowUp - kArrowSize,
                      unavailable ? frame.dim : frame.ink);
            break;
        }
        case WidgetPartKind::Glyph:
            DrawGlyph(frame, draw.glyph, box, unavailable ? frame.dim : frame.ink);
            break;
        case WidgetPartKind::Ring:
            DrawRing(frame, box, unavailable ? 0 : static_cast<int>(primary[kLastSample]));
            break;
        case WidgetPartKind::Chart:
            DrawTrack(frame, box);
            if (!unavailable) {
                DrawArea(frame, box, primary);
            }
            break;
        case WidgetPartKind::MirroredChart:
            DrawTrack(frame, box);
            if (!unavailable) {
                DrawMirrored(frame, box, primary, secondary);
            }
            break;
        }
    }
}

void WidgetRenderer::SetColor(const WidgetFrame& frame, const Rgba& color) const
{
    const D2D1_COLOR_F value = ToD2D(color);
    frame.brush->SetColor(&value);
}

void WidgetRenderer::DrawText(const WidgetFrame& frame, std::wstring_view text, float sizeDip, int weight, bool tracked,
                              const Rgba& color, const WidgetRect& column, float baselineDip, bool clipped) const
{
    if (text.empty()) {
        return;
    }
    const ComPtr<IDWriteTextLayout> layout = text_.Line(text, sizeDip, weight, tracked);
    if (!layout) {
        return;
    }
    DWRITE_TEXT_METRICS metrics{};
    DWRITE_LINE_METRICS line{};
    UINT32 lineCount = 0;
    if (FAILED(layout->GetMetrics(&metrics)) || FAILED(layout->GetLineMetrics(&line, 1, &lineCount)) || lineCount == 0) {
        return;
    }
    // Right-aligned to the column; a clipped value starts at the left edge and is cut at the column's right edge.
    const float left = clipped ? column.left : column.right - metrics.widthIncludingTrailingWhitespace;
    const float top = baselineDip - line.baseline;
    SetColor(frame, color);
    if (clipped) {
        frame.target->PushAxisAlignedClip(D2D1::RectF(frame.ox + column.left, frame.oy + column.top,
                                                      frame.ox + column.right, frame.oy + column.bottom),
                                          D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }
    frame.target->DrawTextLayout(D2D1::Point2F(frame.ox + left, frame.oy + top), layout.Get(), frame.brush,
                                 D2D1_DRAW_TEXT_OPTIONS_NONE);
    if (clipped) {
        frame.target->PopAxisAlignedClip();
    }
}

void WidgetRenderer::DrawTrack(const WidgetFrame& frame, const WidgetRect& box) const
{
    SetColor(frame, frame.track);
    frame.target->FillRoundedRectangle(BoxRounded(frame, box), frame.brush);
}

bool WidgetRenderer::PushBoxClip(const WidgetFrame& frame, const WidgetRect& box) const
{
    const D2D1_ROUNDED_RECT rounded = BoxRounded(frame, box);
    ID2D1RoundedRectangleGeometry* mask = nullptr;
    for (const ClipEntry& entry : clips_) {
        if (SameRect(entry.rect, rounded.rect)) {
            mask = entry.mask.Get();
            break;
        }
    }
    if (mask == nullptr) {
        // Called only with no layer pushed, so clearing the cache releases no mask that a layer still uses.
        if (clips_.size() >= kMaxCachedClips) {
            clips_.clear();
        }
        ComPtr<ID2D1RoundedRectangleGeometry> created;
        if (FAILED(d2d_->CreateRoundedRectangleGeometry(rounded, created.ReleaseAndGetAddressOf()))) {
            return false;
        }
        clips_.push_back(ClipEntry{rounded.rect, created});
        mask = created.Get();
    }
    D2D1_LAYER_PARAMETERS layer{};
    layer.contentBounds = D2D1::InfiniteRect();
    layer.geometricMask = mask;
    layer.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
    layer.maskTransform = D2D1::Matrix3x2F::Identity();
    layer.opacity = 1.0f;
    layer.opacityBrush = nullptr;
    layer.layerOptions = D2D1_LAYER_OPTIONS_NONE;
    frame.target->PushLayer(layer, nullptr);
    return true;
}

void WidgetRenderer::DrawArea(const WidgetFrame& frame, const WidgetRect& box, const Levels& levels) const
{
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(d2d_->CreatePathGeometry(path.ReleaseAndGetAddressOf())) ||
        FAILED(path->Open(sink.ReleaseAndGetAddressOf()))) {
        return;
    }
    // The polygon: from the bottom left, one point per sample (x snapped to a device pixel, height at least 1 DIP and then
    // snapped), then the bottom right, closed along the bottom.
    const float width = box.right - box.left;
    sink->BeginFigure(Abs(frame, box.left, box.bottom), D2D1_FIGURE_BEGIN_FILLED);
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const float x = Snap(box.left + width * static_cast<float>(i) / static_cast<float>(kIntervals), frame.scale);
        const float height =
            std::max(1.0f, Snap(static_cast<float>(levels[i]) / kLevelMax * kAreaHeight, frame.scale));
        sink->AddLine(Abs(frame, x, box.bottom - height));
    }
    sink->AddLine(Abs(frame, box.right, box.bottom));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) {
        return;
    }
    if (!PushBoxClip(frame, box)) {
        return;
    }
    SetColor(frame, frame.accent);
    frame.target->FillGeometry(path.Get(), frame.brush);
    frame.target->PopLayer();
}

void WidgetRenderer::DrawMirrorSide(const WidgetFrame& frame, const WidgetRect& box, const Levels& levels, float edge,
                                    float sign, const Rgba& color) const
{
    if (std::all_of(levels.begin(), levels.end(), [](std::uint8_t level) { return level == 0; })) {
        return;  // a series without samples draws nothing
    }
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(d2d_->CreatePathGeometry(path.ReleaseAndGetAddressOf())) ||
        FAILED(path->Open(sink.ReleaseAndGetAddressOf()))) {
        return;
    }
    const float width = box.right - box.left;
    const float scale = frame.scale;
    sink->BeginFigure(Abs(frame, box.left, edge), D2D1_FIGURE_BEGIN_FILLED);
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const float amount = levels[i] == 0 ? 0.0f
                                            : std::max(1.0f / scale, Snap(static_cast<float>(levels[i]) / kLevelMax *
                                                                              kMirroredHalf,
                                                                          scale));
        const float x = Snap(box.left + width * static_cast<float>(i) / static_cast<float>(kIntervals), scale);
        sink->AddLine(Abs(frame, x, edge + sign * amount));
    }
    sink->AddLine(Abs(frame, box.right, edge));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) {
        return;
    }
    SetColor(frame, color);
    frame.target->FillGeometry(path.Get(), frame.brush);
}

void WidgetRenderer::DrawMirrored(const WidgetFrame& frame, const WidgetRect& box, const Levels& above,
                                  const Levels& below) const
{
    // The axis sits at the middle of the box; series 1 grows up from its top edge, series 2 down from its bottom edge.
    const float axis = (box.top + box.bottom) / 2.0f;
    if (!PushBoxClip(frame, box)) {
        return;
    }
    DrawMirrorSide(frame, box, above, axis - kAxisThickness / 2.0f, -1.0f, frame.ink);
    DrawMirrorSide(frame, box, below, axis + kAxisThickness / 2.0f, 1.0f, frame.dim);
    SetColor(frame, frame.dim);
    frame.target->FillRectangle(D2D1::RectF(frame.ox + box.left, frame.oy + axis - kAxisThickness / 2.0f,
                                            frame.ox + box.right, frame.oy + axis + kAxisThickness / 2.0f),
                                frame.brush);
    frame.target->PopLayer();
}

void WidgetRenderer::DrawRing(const WidgetFrame& frame, const WidgetRect& box, int level) const
{
    const float cx = frame.ox + (box.left + box.right) / 2.0f;
    const float cy = frame.oy + (box.top + box.bottom) / 2.0f;
    const D2D1_ELLIPSE track = D2D1::Ellipse(D2D1::Point2F(cx, cy), kRingRadius, kRingRadius);
    SetColor(frame, frame.track);
    frame.target->DrawEllipse(track, frame.brush, kRingStroke, frame.stroke);
    if (level <= 0) {
        return;
    }
    SetColor(frame, frame.accent);
    if (level >= static_cast<int>(kLevelMax)) {
        frame.target->DrawEllipse(track, frame.brush, kRingStroke, frame.stroke);
        return;
    }
    // The arc starts at 12 o'clock and runs clockwise through 2 pi * level / 64.
    const float sweep = kTwoPi * static_cast<float>(level) / kLevelMax;
    const D2D1_POINT_2F start = D2D1::Point2F(cx, cy - kRingRadius);
    const D2D1_POINT_2F end = D2D1::Point2F(cx + kRingRadius * std::sin(sweep), cy - kRingRadius * std::cos(sweep));
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(d2d_->CreatePathGeometry(path.ReleaseAndGetAddressOf())) ||
        FAILED(path->Open(sink.ReleaseAndGetAddressOf()))) {
        return;
    }
    sink->BeginFigure(start, D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment(end, D2D1::SizeF(kRingRadius, kRingRadius), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                  sweep > kPi ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) {
        return;
    }
    frame.target->DrawGeometry(path.Get(), frame.brush, kRingStroke, frame.stroke);
}

void WidgetRenderer::DrawGlyph(const WidgetFrame& frame, GlyphId id, const WidgetRect& box, const Rgba& color) const
{
    const std::span<const GlyphCommand> commands = GlyphPath(id);
    SetColor(frame, color);
    // The glyph grid is in its own coordinates, y down; the box gives its origin.
    frame.target->SetTransform(D2D1::Matrix3x2F::Translation(frame.ox + box.left, frame.oy + box.top));
    for (const GlyphRun& run : glyphs_[static_cast<std::size_t>(id)]) {
        if (!run.primitive) {
            frame.target->DrawGeometry(run.path.Get(), frame.brush, kLineWidth, frame.stroke);
            continue;
        }
        const GlyphCommand& command = commands[run.first];
        const bool filled = command.paint == GlyphPaint::Fill;
        if (command.verb == GlyphVerb::Rect) {
            const D2D1_RECT_F rect =
                D2D1::RectF(command.x, command.y, command.x + command.width, command.y + command.height);
            if (filled) {
                frame.target->FillRectangle(rect, frame.brush);
            } else {
                frame.target->DrawRectangle(rect, frame.brush, kLineWidth, frame.stroke);
            }
        } else {
            const D2D1_ELLIPSE ellipse = D2D1::Ellipse(
                D2D1::Point2F(command.x + command.width / 2.0f, command.y + command.height / 2.0f), command.width / 2.0f,
                command.height / 2.0f);
            if (filled) {
                frame.target->FillEllipse(ellipse, frame.brush);
            } else {
                frame.target->DrawEllipse(ellipse, frame.brush, kLineWidth, frame.stroke);
            }
        }
    }
    frame.target->SetTransform(D2D1::Matrix3x2F::Identity());
}

void WidgetRenderer::DrawArrow(const WidgetFrame& frame, bool up, float left, float top, const Rgba& color) const
{
    ID2D1PathGeometry* arrow = up ? arrowUp_.Get() : arrowDown_.Get();
    if (arrow == nullptr) {
        return;  // the geometry was not made: nothing is drawn, as BuildGlyph loses a run it cannot make
    }
    SetColor(frame, color);
    frame.target->SetTransform(D2D1::Matrix3x2F::Translation(frame.ox + left, frame.oy + top));
    frame.target->DrawGeometry(arrow, frame.brush, kLineWidth, frame.stroke);
    frame.target->SetTransform(D2D1::Matrix3x2F::Identity());
}

}  // namespace vitalis
