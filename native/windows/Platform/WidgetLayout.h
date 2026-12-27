#pragma once
// Measure of the taskbar widget items (T040; specs/archived/taskbar-widget/contracts.md "Widget drawing" and the
// TaskbarWidget README). Pure geometry in DIPs: the text widths come through ITextMeasure, so the rules run in
// tests with a fake font and make no OS call. The placement of the items on the taskbar is the second part of
// this file (T058).
//
// Coordinates: every rect is relative to the item, with y 0 at its top. A normal item is 18 DIP high.
//   - Text parts (Label, Value) carry the horizontal extent of their column and the full band of the item. The
//     contract gives no vertical metrics for the two lines, so the renderer places their baselines.
//   - The rows of a fused item are told apart by WidgetPart::row (0 upload, 1 download).
//   - Compact form (vertical taskbar): the stack above the graphic, 18 + 16 DIP high; every part starts at x 0.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace vitalis {

// Kinds of widget item that the layout measures and the renderer draws: the text stack, the glyph with its value, the
// ring, the area chart, the mirrored chart and the fused network item. The shell maps each StyleKind of WidgetStyles.h
// to one of these kinds. A fused item without the mirrored chart is the text style (ItemSpec::chart false).
enum class WidgetItemKind { Text, Glyph, Ring, Area, MirroredArea, FusedNetwork };

// Advance width in DIP of text at sizeDip and a CSS weight (700 bold, 600 semibold, 500 medium). The one font
// service the measure needs; the shell implements it with DirectWrite.
class ITextMeasure {
public:
    virtual ~ITextMeasure() = default;
    virtual float Width(std::wstring_view text, float sizeDip, int weight) const = 0;
};

// What to measure. Labels and values come from the core: the label in upper case, the value as its text.
struct ItemSpec {
    WidgetItemKind kind = WidgetItemKind::Text;
    std::wstring_view label;        // stack label, upper case (Text, Ring, Area, MirroredArea)
    std::wstring_view value;        // value text; the upload value of a fused item
    std::wstring_view secondValue;  // download value of a fused item
    bool chart = true;              // fused item: false for the text style, which has no mirrored chart
};

struct WidgetRect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};

enum class WidgetPartKind { Label, Value, Arrow, Glyph, Ring, Chart, MirroredChart };

struct WidgetPart {
    WidgetPartKind kind = WidgetPartKind::Label;
    int row = 0;               // fused item: 0 upload, 1 download; 0 otherwise
    WidgetRect rect;
    float fontSizeDip = 0.0f;  // text parts: the size after the fit to the column (70 percent at the least)
    bool clipped = false;      // value still wider than its column at 70 percent: drawn clipped
};

// A fused item with its chart has the most parts: two arrows, two values and the chart.
inline constexpr std::size_t kMaxWidgetParts = 5;

struct ItemMeasure {
    float width = 0.0f;
    float height = 0.0f;
    std::size_t partCount = 0;
    std::array<WidgetPart, kMaxWidgetParts> parts{};
};

// Measures one item. compact selects the stack-above-graphic form of a vertical taskbar. It has no effect on text
// and glyph items, for which the contract gives no compact form.
ItemMeasure MeasureItem(const ItemSpec& spec, const ITextMeasure& measure, bool compact);

// ---- Placement (T058) ----
//
// Places the measured items on the taskbar (architecture.md, Decision 8). Frame: DIP, x from the taskbar's left edge
// and y from its top edge. The span runs along the taskbar axis from spanBegin to spanEnd.
// spanEnd is the tray side on the right; on the left (fromBegin) it is the Start button side.
// thickness is the taskbar size across that axis.
//   - Horizontal: items left to right, 14 DIP apart, centered across the thickness. By default the last one ends at
//     spanEnd (next to the tray); with fromBegin the first one starts at spanBegin (the left position).
//   - Vertical: items top to bottom, centered across the thickness. By default the last one ends at spanEnd; with
//     fromBegin the first one starts at spanBegin. An item wider than the thickness minus 2 x 4 DIP takes its compact
//     form; still too wide, it cannot be shown.
// Items come in the user's layout order. When the span is short, the last items are dropped first.

// Most items the widget holds. The storage is fixed: a placement makes no heap use.
inline constexpr std::size_t kMaxWidgetItems = 32;

// A dropped item returns only after the span has had room for it this long, in milliseconds (Decision 8).
inline constexpr std::int64_t kRestoreDelayMs = 1000;

// One measured item. The compact size is the same item in its compact form. Text and glyph items have no compact form,
// so their two sizes are equal.
struct PlacementItem {
    float width = 0.0f;
    float height = 0.0f;
    float compactWidth = 0.0f;
    float compactHeight = 0.0f;
};

// The input of one placement, in DIP.
struct PlacementInput {
    float spanBegin = 0.0f;
    float spanEnd = 0.0f;
    float thickness = 0.0f;
    bool vertical = false;
    std::array<PlacementItem, kMaxWidgetItems> items{};  // layout order: the first is the last to be dropped
    std::size_t itemCount = 0;                           // above kMaxWidgetItems, the rest is ignored
    // true for the left position: the items stack from spanBegin; else they end at spanEnd
    bool fromBegin = false;
};

// Where one shown item is drawn.
struct WidgetSlot {
    std::size_t index = 0;  // position in the layout order
    WidgetRect rect;        // in the taskbar frame
    bool compact = false;   // drawn in its compact form
};

struct PlacementResult {
    // slots[0 .. count) are the shown items in layout order. Zero means the widget is empty: the application icon shows.
    std::array<WidgetSlot, kMaxWidgetItems> slots{};
    std::size_t count = 0;
};

// A point in the taskbar frame, in DIP.
struct WidgetPoint {
    float x = 0.0f;
    float y = 0.0f;
};

// The shown item under a point: its layout index and its rectangle.
struct HitResult {
    std::size_t index = 0;
    WidgetRect rect;
};

// Places the items and keeps the shown count between calls, for the hysteresis. One placer per taskbar widget, used
// from one thread.
class WidgetPlacer {
public:
    // Places one snapshot at nowMs, a monotonic clock in milliseconds. Dropping is at once; restoring waits
    // kRestoreDelayMs of continuous room. The first call shows what fits at once, since nothing has been dropped yet.
    PlacementResult Place(const PlacementInput& input, std::int64_t nowMs);

    // The shown item under a point of the last Place, or none: outside every item and in the gaps between them.
    std::optional<HitResult> HitTest(WidgetPoint point) const;

    // True while a larger fit has been seen and its restore wait (kRestoreDelayMs) is still running. The shell calls
    // Place again on each tick while this is true, so the restore completes without a timer of its own.
    bool RestorePending() const;

private:
    PlacementResult last_;
    std::size_t shown_ = 0;
    bool started_ = false;
    bool pending_ = false;            // room for more items than are shown has been seen
    std::size_t pendingFit_ = 0;      // the count that room was seen for
    std::int64_t pendingSinceMs_ = 0;  // when that room was first seen
};

}  // namespace vitalis
