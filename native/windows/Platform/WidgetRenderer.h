#pragma once
// Direct2D drawing of the taskbar widget items (T044 to T046; specs/archived/taskbar-widget/contracts.md "Widget drawing";
// architecture Decision 12). One item is drawn at a point of an ID2D1RenderTarget, in DIP, from the parts that
// MeasureItem (WidgetLayout.h) gives for its spec. The sizes, weights, colors and geometry follow contracts.md and the
// macOS menu bar (native/macos/Vitalis/MenuBarRendererDrawing.swift); the colors come from TaskbarPalette.
//
// The renderer keeps what it can reuse: the stroke style, the glyph and arrow geometries, the text formats, the text widths
// and the text layouts (bounded caches in DirectWriteTextMeasure), the rounded clip of each chart box (a small cache in
// WidgetRenderer) and one solid brush per target. The area, mirrored and ring shapes depend on the samples, so their path
// geometry is built per draw. The caller draws only the items that changed.
//
// Rules for the target: its transform is the identity, and the caller sets D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE, because
// the host draws into a layered window with per-pixel alpha. The renderer keeps the last target it drew into (its brush
// is made for that target), so that target stays alive until the next target is drawn into.

#include "DiskMirrorSource.h"
#include "TaskbarPalette.h"
#include "WidgetGlyphs.h"
#include "WidgetLayout.h"
#include "WidgetSeries.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vitalis {

// The state of an item. Warning and critical color the value when alertColor is on; unavailable draws the en dash in
// dim and the tracks only.
enum class WidgetItemState : std::uint8_t { Normal, Warning, Critical, Unavailable };

// The 30 bars of one disk series, 0 to 1, oldest first (DiskMirrorSource::ReadBars and WriteBars).
using DiskBars = std::array<float, DiskMirrorSource::kBarCount>;

// What to draw. The pointers are not owned and must outlive the call.
//   - Text, Glyph: spec and, for Glyph, glyph. No series.
//   - Ring: spec and series (percent values, 0 to 1); the ring shows the newest sample.
//   - Area: spec and series. networkRates false: 0 to 1 values; true: bytes per second on SingleNetworkScale.
//   - MirroredArea (disk): spec and writeBars (above the axis, ink) and readBars (below, dim).
//   - FusedNetwork: spec, series (upload, ink above) and series2 (download, dim below). An empty spec.value or
//     spec.secondValue is a side with no reading: it shows the en dash in the accent of state, and its series is zero.
//     The state is the worse of the two sides, as the caller computes it. spec.chart false is the text style.
struct WidgetItemDraw {
    ItemSpec spec;
    WidgetItemState state = WidgetItemState::Normal;
    GlyphId glyph = GlyphId::Cpu;              // Glyph items only
    bool alertColor = true;                    // warning and critical color the value (contracts.md)
    bool compact = false;                      // vertical taskbar: the compact form of MeasureItem
    bool networkRates = false;                 // Area items only: the series hold bytes per second
    const WidgetSeries* series = nullptr;
    const WidgetSeries* series2 = nullptr;
    const DiskBars* writeBars = nullptr;
    const DiskBars* readBars = nullptr;
    float scale = 1.0f;                        // device pixels per DIP (1.0 at 100%, 1.5 at 150%)
};

// The per-draw state of one Draw call. Defined in WidgetRenderer.cpp.
struct WidgetFrame;

// DirectWrite text service of the widget: the text measure of MeasureItem, and the source of the text lines that
// the renderer draws. Text formats are cached per size and weight. Every line uses tabular figures. Sizes are quantized
// to 0.1 DIP (the nearest tenth) before they are used, so a sweep of fitted sizes shares its formats, widths and lines.
// The widths and the laid-out lines are kept in small bounded caches, cleared when they fill up.
class DirectWriteTextMeasure final : public ITextMeasure {
public:
    // The factory must outlive the measure. Without a factory every width is zero and every line is null.
    explicit DirectWriteTextMeasure(IDWriteFactory* dwrite);

    // Advance width of the text, including trailing whitespace. Tracking is not included: WidgetLayout adds it. Cached by
    // text, size and weight.
    float Width(std::wstring_view text, float sizeDip, int weight) const override;

    // One laid-out line, or nullptr. A tracked line (the label) has 0.6 DIP between its letters, not after the last one.
    // Cached by text, size, weight and tracking: the caller may hold the layout and draw it again.
    Microsoft::WRL::ComPtr<IDWriteTextLayout> Line(std::wstring_view text, float sizeDip, int weight, bool tracked) const;

    // Cap height over em of the family at weight 600 or 500 (any other weight is read as 600); 0.7 when the font cannot be
    // read.
    float CapHeightRatio(int weight) const;

    bool IsReady() const { return dwrite_ != nullptr; }

    // Segoe UI Variable Text when it is installed, Segoe UI otherwise.
    const std::wstring& FontFamily() const { return family_; }

private:
    struct FormatEntry {
        float sizeDip = 0.0f;
        int weight = 0;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
    };
    struct WidthEntry {
        std::wstring text;
        float sizeDip = 0.0f;
        int weight = 0;
        float width = 0.0f;
    };
    struct LayoutEntry {
        std::wstring text;
        float sizeDip = 0.0f;
        int weight = 0;
        bool tracked = false;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    };

    // The cached format of a size and weight; created on the first use. The pointer lives until the next cache reset. The size
    // is already quantized.
    IDWriteTextFormat* Format(float sizeDip, int weight) const;
    // A laid-out line, not cached. The size is already quantized.
    Microsoft::WRL::ComPtr<IDWriteTextLayout> CreateLine(std::wstring_view text, float sizeDip, int weight, bool tracked) const;

    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<IDWriteTypography> typography_;  // tabular figures, shared by every line
    std::wstring family_;
    float capSemibold_ = 0.7f;
    float capMedium_ = 0.7f;
    mutable std::vector<FormatEntry> formats_;
    mutable std::vector<WidthEntry> widths_;
    mutable std::vector<LayoutEntry> layouts_;
};

// Draws the taskbar widget items. Plain drawing: no window, no thread, no timer.
class WidgetRenderer {
public:
    // Both factories must outlive the renderer.
    WidgetRenderer(IDWriteFactory* dwrite, ID2D1Factory* d2d);
    ~WidgetRenderer() = default;

    WidgetRenderer(const WidgetRenderer&) = delete;
    WidgetRenderer& operator=(const WidgetRenderer&) = delete;

    // Draws one item with its top-left corner at (x, y), in DIP. Nothing is drawn when a resource cannot be created.
    void Draw(ID2D1RenderTarget* target, const TaskbarPalette& palette, const WidgetItemDraw& draw, float x, float y);

    // The text measure of MeasureItem: the same DirectWrite service that the drawing uses.
    ITextMeasure& TextMeasure() { return text_; }

    // The text family of the drawing: Segoe UI Variable Text when it is installed, Segoe UI otherwise.
    const std::wstring& FontFamily() const { return text_.FontFamily(); }

private:
    // The stroked part of one glyph, in order: a run of path verbs (one geometry) or one Rect or Ellipse command.
    struct GlyphRun {
        std::size_t first = 0;  // index of the first command of the run in GlyphPath(id)
        std::size_t count = 0;  // commands of the run
        bool primitive = false; // a Rect or an Ellipse, drawn with the primitive of its paint
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> path;  // set for a run of path verbs, stroked
    };

    static constexpr std::size_t kGlyphCount = 6;

    bool EnsureBrush(ID2D1RenderTarget* target);
    void BuildGlyph(GlyphId id);

    void SetColor(const WidgetFrame& frame, const tokens::Rgba& color) const;

    // One text line: its baseline at baselineDip (item coordinates). Right-aligned to the right edge of column, or from its
    // left edge and clipped to column when clipped is set.
    void DrawText(const WidgetFrame& frame, std::wstring_view text, float sizeDip, int weight, bool tracked,
                  const tokens::Rgba& color, const WidgetRect& column, float baselineDip, bool clipped) const;

    void DrawTrack(const WidgetFrame& frame, const WidgetRect& box) const;
    void DrawArea(const WidgetFrame& frame, const WidgetRect& box, const WidgetSeries::Levels& levels) const;
    void DrawMirrored(const WidgetFrame& frame, const WidgetRect& box, const WidgetSeries::Levels& above,
                      const WidgetSeries::Levels& below) const;
    void DrawMirrorSide(const WidgetFrame& frame, const WidgetRect& box, const WidgetSeries::Levels& levels, float edge,
                        float sign, const tokens::Rgba& color) const;
    void DrawRing(const WidgetFrame& frame, const WidgetRect& box, int level) const;
    void DrawGlyph(const WidgetFrame& frame, GlyphId id, const WidgetRect& box, const tokens::Rgba& color) const;
    void DrawArrow(const WidgetFrame& frame, bool up, float left, float top, const tokens::Rgba& color) const;

    // Clips the following draws to the rounded box of a chart. The mask is kept in a small cache keyed by the box rectangle in
    // target coordinates, so it is built again only when the box moves. The layer must be popped before the next call, which
    // may clear the cache.
    bool PushBoxClip(const WidgetFrame& frame, const WidgetRect& box) const;

    // A rounded clip mask and the rectangle it was built for (target coordinates).
    struct ClipEntry {
        D2D1_RECT_F rect{};
        Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> mask;
    };

    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    DirectWriteTextMeasure text_;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> strokeStyle_;  // flat caps, miter joins
    std::array<std::vector<GlyphRun>, kGlyphCount> glyphs_;  // by GlyphId
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> arrowUp_;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> arrowDown_;
    Microsoft::WRL::ComPtr<ID2D1RenderTarget> brushTarget_;  // the target the brush was made for
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    mutable std::vector<ClipEntry> clips_;  // the rounded clip masks of the chart boxes, by rectangle
};

}  // namespace vitalis
