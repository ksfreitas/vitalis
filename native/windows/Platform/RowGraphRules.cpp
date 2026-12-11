#include "RowGraphRules.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace vitalis::rowgraph {
namespace {

// Brings a value into low..high. When the range is empty (the chart is larger than the screen) low wins.
float ClampTo(float value, float low, float high)
{
    return std::max(low, std::min(value, high));
}

// Brings a range index into 0..kRangeCount-1.
std::size_t ClampRange(std::size_t index)
{
    return index < kRangeCount ? index : kRangeCount - 1;
}

// The range last picked in a floating chart. A function-local static, so it exists before the first use.
std::optional<std::size_t>& PickedRange()
{
    static std::optional<std::size_t> picked;
    return picked;
}

}  // namespace

// Hover state machine

std::optional<RowId> RowGraphHover::ShownRow() const
{
    if (phase_ == HoverPhase::Closed) {
        return std::nullopt;
    }
    return row_;
}

std::optional<std::int64_t> RowGraphHover::Deadline() const
{
    if (phase_ == HoverPhase::Closing) {
        return deadlineMs_;
    }
    return std::nullopt;
}

bool RowGraphHover::ShownRowIsFocused() const
{
    return IsShown() && focusedRow_ == row_;
}

std::vector<Effect> RowGraphHover::Handle(Event event, std::int64_t nowMs)
{
    switch (event.kind) {
    case Event::Kind::PointerEntersRow:
        pointerRow_ = event.row;
        return Show(event.row);

    case Event::Kind::PointerLeavesRow:
        // A late leave of a row the pointer already left for another one changes nothing.
        if (pointerRow_ != event.row) {
            return {};
        }
        pointerRow_.reset();
        StartClosingIfIdle(nowMs);
        return {};

    case Event::Kind::PointerEntersChart:
        if (!IsShown()) {
            return {};
        }
        pointerOnChart_ = true;
        phase_ = HoverPhase::Open;
        return {};

    case Event::Kind::PointerLeavesChart:
        pointerOnChart_ = false;
        StartClosingIfIdle(nowMs);
        return {};

    case Event::Kind::RowFocused:
        focusedRow_ = event.row;
        return Show(event.row);

    case Event::Kind::RowBlurred:
        if (focusedRow_ != event.row) {
            return {};
        }
        focusedRow_.reset();
        // The row loses focus and the pointer is outside, so the chart closes (the state transitions of the contract).
        if (ShownRow() == event.row && pointerRow_ != event.row && !pointerOnChart_) {
            return CloseNow();
        }
        return {};

    case Event::Kind::Escape:
        // The focus stays where it is; the pointer must enter a row again to open a chart.
        return CloseNow();

    case Event::Kind::RowVanished:
        // The focus belongs to the vanished row: it is forgotten, so a later chart on that id does not stay open after the pointer
        // leaves. A chart on another row is not closed.
        if (focusedRow_ == event.row) {
            focusedRow_.reset();
        }
        if (ShownRow() != event.row) {
            return {};
        }
        return CloseNow();

    case Event::Kind::PanelClosed:
        focusedRow_.reset();
        return CloseNow();

    case Event::Kind::Tick:
        if (phase_ == HoverPhase::Closing && nowMs >= deadlineMs_) {
            return CloseNow();
        }
        return {};
    }
    return {};
}

std::vector<Effect> RowGraphHover::Show(RowId row)
{
    const bool wasShownOnRow = ShownRow() == row;
    phase_ = HoverPhase::Open;
    row_ = row;
    deadlineMs_ = 0;
    if (wasShownOnRow) {
        return {};
    }
    return {Effect::Open(row)};
}

void RowGraphHover::StartClosingIfIdle(std::int64_t nowMs)
{
    if (phase_ != HoverPhase::Open) {
        return;
    }
    if (pointerRow_ == row_ || pointerOnChart_ || focusedRow_ == row_) {
        return;
    }
    phase_ = HoverPhase::Closing;
    deadlineMs_ = nowMs + kCloseDelayMs;
}

std::vector<Effect> RowGraphHover::CloseNow()
{
    pointerRow_.reset();
    pointerOnChart_ = false;
    if (phase_ == HoverPhase::Closed) {
        return {};
    }
    phase_ = HoverPhase::Closed;
    row_ = 0;
    deadlineMs_ = 0;
    return {Effect::Close()};
}

// Placement

RectF Place(RectF row, RectF panel, RectF screen, float width, float height, float gap)
{
    const float leftX = panel.left - gap - width;
    const float rightX = panel.right + gap;
    const bool fitsLeft = leftX >= screen.left;
    const bool fitsRight = rightX + width <= screen.right;
    const float roomLeft = panel.left - gap - screen.left;
    const float roomRight = screen.right - (panel.right + gap);

    float x = 0.0f;
    if (fitsLeft) {
        x = leftX;
    } else if (fitsRight) {
        x = rightX;
    } else {
        // Neither side fits whole: the side with more room (a tie goes left), clamped inside the screen.
        x = ClampTo(roomLeft >= roomRight ? leftX : rightX, screen.left, screen.right - width);
    }

    // Centred on the row vertically, clamped inside the screen. The screen's top edge is the low edge (y grows down).
    const float y = ClampTo(row.MidY() - height / 2.0f, screen.top, screen.bottom - height);
    return RectF{x, y, x + width, y + height};
}

// Range

RowGraphRange::RowGraphRange(std::size_t panelRange)
    : current_(ClampRange(panelRange))
{
}

bool RowGraphRange::Step(int delta)
{
    if (delta < 0 && current_ > 0) {
        --current_;
        return true;
    }
    if (delta > 0 && current_ + 1 < kRangeCount) {
        ++current_;
        return true;
    }
    return false;
}

std::optional<std::size_t> LastPickedRange()
{
    return PickedRange();
}

void RememberPickedRange(std::size_t index)
{
    PickedRange() = ClampRange(index);
}

void ResetPickedRangeForTests()
{
    PickedRange().reset();
}

// Series

bool SameRowSeries(const RowHistory& a, const RowHistory& b)
{
    if (a.unit != b.unit || a.series.size() != b.series.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.series.size(); ++i) {
        if (a.series[i].key != b.series[i].key) {
            return false;
        }
    }
    return true;
}

// Keys

KeyAction ActionForKey(Key key, bool chartOpen, bool rowFocused)
{
    switch (key) {
    case Key::Left:
        return chartOpen && rowFocused ? KeyAction::StepRange(-1) : KeyAction::PassThrough();
    case Key::Right:
        return chartOpen && rowFocused ? KeyAction::StepRange(1) : KeyAction::PassThrough();
    case Key::Escape:
        return chartOpen ? KeyAction::CloseChart() : KeyAction::PassThrough();
    }
    return KeyAction::PassThrough();
}

}  // namespace vitalis::rowgraph
