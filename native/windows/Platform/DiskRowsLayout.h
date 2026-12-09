#pragma once
// Geometry of the disk list card of the disk panel (design ModuleDetails, "Discos"), in DIP from the top-left corner of
// the panel content. A row is its content (the name, the bar, the used percentage and the state word) and its selection
// pill: the content inflated by kPillPadX on each side and by kPillPadY above and below, so the fill has air around the
// content. The content keeps its text column. Consecutive pills are kPillGap apart, and the row pitch makes room for
// that. The card shows kVisibleRows rows at a time; the other rows scroll inside it (ADR 0016). The list viewport starts
// at the top of the first pill, and the scroll offset is measured from that top. The functions are pure: no Direct2D
// and no Win32, so tests.exe checks them. The card metrics (the padding, the title and the gap) are passed in by the
// caller, who takes them from Vitalis/Panels/PanelCommon.h. The shell draws the pills, the focus ring and the accessible
// rectangles with these rectangles, and hit tests with RowAt.

#include <cstddef>

namespace vitalis::disk_rows {

// A rectangle in DIP. Right and bottom are exclusive, as in Direct2D.
struct Rect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};

inline constexpr std::size_t kNoRow = static_cast<std::size_t>(-1);  // no row

// Rows shown at once in the disk list. More rows scroll inside the card (ADR 0016).
inline constexpr std::size_t kVisibleRows = 3;

// Padding of the selection pill around the row content, in DIP: horizontal and vertical.
inline constexpr float kPillPadX = 8.0f;
inline constexpr float kPillPadY = 6.0f;
// Space between the pills of two consecutive rows, in DIP.
inline constexpr float kPillGap = 2.0f;
// Height of the row content in DIP: the name line (16), then the bar line (16) that starts 18 below the row top.
inline constexpr float kContentHeight = 34.0f;
// Extra bottom padding of the card in DIP, below the pitch of the last visible row. Zero: a row's pitch ends 8 DIP below
// its pill (the pill reaches 40 DIP below the row top and the pitch is 48), and that is the card's bottom margin.
inline constexpr float kCardPadBottom = 0.0f;

// Row pitch in DIP: the content, the padding above and below it, and the gap between two pills (34 + 12 + 2 = 48).
inline constexpr float RowPitch()
{
    return kContentHeight + 2.0f * kPillPadY + kPillGap;
}

// Top of the content of the first row. The gap is the space from the bottom of the section title to the top of the
// first pill (8 DIP). The pill reaches kPillPadY above its content, so the content starts kPillPadY below the pill top.
inline constexpr float RowsTop(float cardTop, float pad, float titleHeight, float gap)
{
    return cardTop + pad + titleHeight + gap + kPillPadY;
}

// Top of row index in the content, when the list is not scrolled.
inline constexpr float RowTop(float rowsTop, std::size_t index)
{
    return rowsTop + RowPitch() * static_cast<float>(index);
}

// Top of the list viewport: the top of the first pill, kPillPadY above the first content.
inline constexpr float ListTop(float rowsTop)
{
    return rowsTop - kPillPadY;
}

// Height of the list viewport for rows rows: one pitch for each row shown at once, so fewer when there are fewer rows.
inline constexpr float ViewportHeight(std::size_t rows)
{
    return RowPitch() * static_cast<float>(rows < kVisibleRows ? rows : kVisibleRows);
}

// Height of all the rows: the content that the list viewport scrolls over.
inline constexpr float ContentHeight(std::size_t rows)
{
    return RowPitch() * static_cast<float>(rows);
}

// Top of the pill of row index, measured from the top of the list (the scroll offset is measured the same way). The pill
// of row index is PillHeight() high.
inline constexpr float ListRowTop(std::size_t index)
{
    return RowPitch() * static_cast<float>(index);
}

// Height of a selection pill: the content and the padding above and below it.
inline constexpr float PillHeight()
{
    return kContentHeight + 2.0f * kPillPadY;
}

// Height of the card with rows rows: the top padding, the title, the gap to the first pill, the pill's outset above the
// first content (the same offset as RowsTop), the list viewport and the bottom padding. The viewport holds at most
// kVisibleRows rows, so the card is the same height for three rows or more: 92 DIP for one row, 140 for two and 188 for
// three or more.
inline constexpr float CardHeight(std::size_t rows, float pad, float titleHeight, float gap)
{
    return pad + titleHeight + gap + kPillPadY + ViewportHeight(rows) + kCardPadBottom;
}

// The content of a row that starts at top: the text column from left to right, kContentHeight high.
inline constexpr Rect RowContent(float top, float left, float right)
{
    return Rect{left, top, right, top + kContentHeight};
}

// The selection pill of a content rectangle: the content inflated by kPillPadX and kPillPadY.
inline constexpr Rect RowPill(const Rect& content)
{
    return Rect{content.left - kPillPadX, content.top - kPillPadY, content.right + kPillPadX,
                content.bottom + kPillPadY};
}

// The list viewport in the content, from left to right: from ListTop for ViewportHeight(rows).
inline constexpr Rect Viewport(float rowsTop, std::size_t rows, float left, float right)
{
    return Rect{left, ListTop(rowsTop), right, ListTop(rowsTop) + ViewportHeight(rows)};
}

// How a row shows in the list viewport when the list is scrolled by offset.
struct PillView {
    Rect visible;        // the part of the pill inside the viewport; empty when none is
    bool any = false;    // some part of the pill is inside the viewport
    bool whole = false;  // the whole pill is inside the viewport
};

// The view of row index in the list viewport, with the list scrolled by offset. A row past rows gives no view.
inline PillView ViewPill(float rowsTop, std::size_t rows, std::size_t index, float left, float right, float offset)
{
    PillView view;
    if (index >= rows) {
        return view;
    }
    const Rect list = Viewport(rowsTop, rows, left, right);
    const Rect pill = RowPill(RowContent(RowTop(rowsTop, index) - offset, left, right));
    if (pill.bottom <= list.top || pill.top >= list.bottom) {
        return view;
    }
    view.any = true;
    view.whole = pill.top >= list.top && pill.bottom <= list.bottom;
    view.visible = Rect{pill.left, pill.top < list.top ? list.top : pill.top, pill.right,
                        pill.bottom > list.bottom ? list.bottom : pill.bottom};
    return view;
}

// The row whose pill contains (x, y), with the list scrolled by offset. A point outside the list viewport selects nothing,
// so a row scrolled out of view is not hit. Within the viewport, the left and top edges of a pill are inside and the
// right and bottom edges outside. kNoRow when no pill contains the point, so the gap between two pills selects nothing.
inline std::size_t RowAt(float rowsTop, std::size_t rows, float left, float right, float x, float y, float offset = 0.0f)
{
    const Rect list = Viewport(rowsTop, rows, left, right);
    if (y < list.top || y >= list.bottom) {
        return kNoRow;
    }
    for (std::size_t i = 0; i < rows; ++i) {
        const Rect pill = RowPill(RowContent(RowTop(rowsTop, i) - offset, left, right));
        if (x >= pill.left && x < pill.right && y >= pill.top && y < pill.bottom) {
            return i;
        }
    }
    return kNoRow;
}

}  // namespace vitalis::disk_rows
