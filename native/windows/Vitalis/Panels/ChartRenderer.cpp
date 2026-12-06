#include "ChartRenderer.h"

#include <wrl/client.h>

#include <algorithm>
#include <cstddef>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

namespace vitalis {
namespace {

using Microsoft::WRL::ComPtr;

constexpr float kLineFillAlpha = 0.14f;   // opacity of the fill under each line (design: 0.14)
constexpr float kHairline = 1.0f;         // zero line, guide, crosshair and outlines
constexpr float kHoverDotRadius = 3.0f;   // marker on each line at the hovered bucket
constexpr float kDashes[] = {2.0f, 3.0f};  // dashed 50% guide of line charts

int ClampSlot(int slot)
{
    return std::clamp(slot, 0, kSeriesSlotCount - 1);
}

D2D1_COLOR_F ToColor(const tokens::Rgba& color, float alphaScale)
{
    return D2D1::ColorF(static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f,
                        static_cast<float>(color.b) / 255.0f, static_cast<float>(color.a) / 255.0f * alphaScale);
}

// series-a .. series-f of a theme, by slot.
const tokens::Rgba& SeriesColor(const tokens::ThemeColors& theme, int slot)
{
    switch (ClampSlot(slot)) {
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

struct Brushes {
    ComPtr<ID2D1SolidColorBrush> track;
    ComPtr<ID2D1SolidColorBrush> border;
    ComPtr<ID2D1SolidColorBrush> borderStrong;
    ComPtr<ID2D1SolidColorBrush> ink;
    ComPtr<ID2D1SolidColorBrush> surfaceRaised;
    ComPtr<ID2D1SolidColorBrush> series[kSeriesSlotCount];
    ComPtr<ID2D1SolidColorBrush> fill[kSeriesSlotCount];  // series color at kLineFillAlpha
};

struct Strokes {
    ComPtr<ID2D1StrokeStyle> round;
    ComPtr<ID2D1StrokeStyle> dashed;
};

bool MakeBrush(ID2D1RenderTarget* rt, const D2D1_COLOR_F& color, ComPtr<ID2D1SolidColorBrush>& brush)
{
    return SUCCEEDED(rt->CreateSolidColorBrush(color, D2D1::BrushProperties(), brush.ReleaseAndGetAddressOf()));
}

bool MakeBrushes(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme, Brushes& brushes)
{
    if (!MakeBrush(rt, ToColor(theme.kSurfaceSunken, 1.0f), brushes.track) ||
        !MakeBrush(rt, ToColor(theme.kBorder, 1.0f), brushes.border) ||
        !MakeBrush(rt, ToColor(theme.kBorderStrong, 1.0f), brushes.borderStrong) ||
        !MakeBrush(rt, ToColor(theme.kInk, 1.0f), brushes.ink) ||
        !MakeBrush(rt, ToColor(theme.kSurfaceRaised, 1.0f), brushes.surfaceRaised)) {
        return false;
    }
    for (int slot = 0; slot < kSeriesSlotCount; ++slot) {
        const tokens::Rgba& color = SeriesColor(theme, slot);
        if (!MakeBrush(rt, ToColor(color, 1.0f), brushes.series[slot]) ||
            !MakeBrush(rt, ToColor(color, kLineFillAlpha), brushes.fill[slot])) {
            return false;
        }
    }
    return true;
}

bool MakeStrokes(ID2D1Factory* factory, Strokes& strokes)
{
    const D2D1_STROKE_STYLE_PROPERTIES round = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    if (FAILED(factory->CreateStrokeStyle(round, nullptr, 0, strokes.round.ReleaseAndGetAddressOf()))) {
        return false;
    }
    const D2D1_STROKE_STYLE_PROPERTIES dashed = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_MITER, 10.0f,
        D2D1_DASH_STYLE_CUSTOM, 0.0f);
    return SUCCEEDED(factory->CreateStrokeStyle(dashed, kDashes, 2, strokes.dashed.ReleaseAndGetAddressOf()));
}

// Open polyline through the points. The filled variant closes it down to the plot bottom, for the
// fill under the line.
ComPtr<ID2D1PathGeometry> BuildPath(ID2D1Factory* factory, const std::vector<ChartPoint>& points, float bottom,
                                    bool filled)
{
    ComPtr<ID2D1PathGeometry> path;
    if (points.empty() || FAILED(factory->CreatePathGeometry(path.ReleaseAndGetAddressOf()))) {
        return nullptr;
    }
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(path->Open(sink.ReleaseAndGetAddressOf()))) {
        return nullptr;
    }
    const ChartPoint& first = points.front();
    sink->BeginFigure(D2D1::Point2F(first.x, first.y),
                      filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    for (std::size_t i = 1; i < points.size(); ++i) {
        sink->AddLine(D2D1::Point2F(points[i].x, points[i].y));
    }
    if (filled) {
        sink->AddLine(D2D1::Point2F(points.back().x, bottom));
        sink->AddLine(D2D1::Point2F(first.x, bottom));
    }
    sink->EndFigure(filled ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) {
        return nullptr;
    }
    return path;
}

}  // namespace

bool DrawChart(ID2D1RenderTarget* rt, const ChartGeometry& geometry, const tokens::ThemeColors& theme, int hoverIndex)
{
    if (rt == nullptr) {
        return false;
    }
    ComPtr<ID2D1Factory> factory;
    rt->GetFactory(factory.ReleaseAndGetAddressOf());
    Brushes brushes;
    Strokes strokes;
    if (factory.Get() == nullptr || !MakeBrushes(rt, theme, brushes) || !MakeStrokes(factory.Get(), strokes)) {
        return false;
    }

    const ChartRect& plot = geometry.input.plot;
    const bool hovering = hoverIndex >= 0 && static_cast<std::size_t>(hoverIndex) < geometry.sampleCount;
    const std::size_t hovered = hovering ? static_cast<std::size_t>(hoverIndex) : 0;
    const bool mirrored = geometry.input.kind == ChartKind::MirroredBars;
    const bool lines = geometry.input.kind == ChartKind::Lines;

    // Track: the whole plot, sunken, with the small corner radius.
    const float radius = static_cast<float>(tokens::kRadiusSm);
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(plot.left, plot.top, plot.right, plot.bottom), radius, radius),
                             brushes.track.Get());

    // 50% guide of a line chart sits under the lines.
    if (lines && geometry.hasReference) {
        rt->DrawLine(D2D1::Point2F(plot.left, geometry.referenceY), D2D1::Point2F(plot.right, geometry.referenceY),
                     brushes.border.Get(), kHairline, strokes.dashed.Get());
    }

    // Bars: square ends, in stack or mirror order.
    for (const BarGeometry& bar : geometry.bars) {
        const D2D1_RECT_F rect = D2D1::RectF(bar.rect.left, bar.rect.top, bar.rect.right, bar.rect.bottom);
        rt->FillRectangle(rect, brushes.series[ClampSlot(bar.colorSlot)].Get());
    }

    // Lines: a light fill under each run, then the 1.5 DIP stroke. A lone point is a dot.
    for (const LineGeometry& line : geometry.lines) {
        const int slot = ClampSlot(line.colorSlot);
        if (line.points.size() == 1) {
            const ChartPoint& point = line.points.front();
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(point.x, point.y), kLineWidthDip, kLineWidthDip),
                            brushes.series[slot].Get());
            continue;
        }
        const ComPtr<ID2D1PathGeometry> area = BuildPath(factory.Get(), line.points, plot.bottom, true);
        if (area.Get() != nullptr) {
            rt->FillGeometry(area.Get(), brushes.fill[slot].Get());
        }
        const ComPtr<ID2D1PathGeometry> path = BuildPath(factory.Get(), line.points, plot.bottom, false);
        if (path.Get() != nullptr) {
            rt->DrawGeometry(path.Get(), brushes.series[slot].Get(), kLineWidthDip, strokes.round.Get());
        }
    }

    // Zero line of a mirrored chart is drawn over the bars.
    if (mirrored && geometry.hasReference) {
        rt->DrawLine(D2D1::Point2F(plot.left, geometry.referenceY), D2D1::Point2F(plot.right, geometry.referenceY),
                     brushes.borderStrong.Get(), kHairline);
    }

    if (!hovering) {
        return true;
    }

    // Hover: the bars of the hovered bucket are outlined, a crosshair marks its center, and each line
    // gets a dot at its point.
    for (const BarGeometry& bar : geometry.bars) {
        if (bar.sample == hovered) {
            const D2D1_RECT_F rect = D2D1::RectF(bar.rect.left, bar.rect.top, bar.rect.right, bar.rect.bottom);
            rt->DrawRectangle(rect, brushes.ink.Get(), kHairline);
        }
    }
    const float centerX = plot.left + (static_cast<float>(hovered) + 0.5f) * geometry.slotWidth;
    rt->DrawLine(D2D1::Point2F(centerX, plot.top), D2D1::Point2F(centerX, plot.bottom), brushes.borderStrong.Get(),
                 kHairline);
    for (const LineGeometry& line : geometry.lines) {
        if (hovered < line.firstSample || hovered >= line.firstSample + line.points.size()) {
            continue;
        }
        const ChartPoint& point = line.points[hovered - line.firstSample];
        const D2D1_ELLIPSE dot = D2D1::Ellipse(D2D1::Point2F(point.x, point.y), kHoverDotRadius, kHoverDotRadius);
        rt->FillEllipse(dot, brushes.series[ClampSlot(line.colorSlot)].Get());
        rt->DrawEllipse(dot, brushes.surfaceRaised.Get(), kHairline);
    }
    return true;
}

}  // namespace vitalis
