#pragma once
// Geometry of the disk list card of the disk panel (design ModuleDetails, "Discos"), in DIP from the top-left corner of
// the panel content. A row is its content (the name, the bar, the used percentage and the state word) and its selection
// pill: the content inflated by kPillPadX on each side and by kPillPadY above and below, so the fill has air around the
// content. The content keeps its text column. Consecutive pills are kPillGap apart, and the row pitch makes room for
// that. The functions are pure: no Direct2D and no Win32, so tests.exe checks them. The card metrics (the padding, the
// title and the gap) are passed in by the caller, who takes them from Vitalis/Panels/PanelCommon.h. The shell draws the
// pills, the focus ring and the accessible rectangles with these rectangles, and hit tests with RowAt.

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

// Padding of the selection pill around the row content, in DIP: horizontal and vertical.
inline constexpr float kPillPadX = 8.0f;
inline constexpr float kPillPadY = 6.0f;
// Space between the pills of two consecutive rows, in DIP.
inline constexpr float kPillGap = 2.0f;
// Height of the row content in DIP: the name line (16), then the bar line (16) that starts 18 below the row top.
inline constexpr float kContentHeight = 34.0f;
// Extra bottom padding of the card in DIP, below the pitch of the last row. Zero: a row's pitch ends 8 DIP below its
// pill (the pill reaches 40 DIP below the row top and the pitch is 48), and that is the card's bottom margin.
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

// Top of row index.
inline constexpr float RowTop(float rowsTop, std::size_t index)
{
    return rowsTop + RowPitch() * static_cast<float>(index);
}

// Height of the card with rows rows: the top padding, the title, the gap to the first pill, the pill's outset above the
// first content (the same offset as RowsTop), the rows and the bottom padding.
inline constexpr float CardHeight(std::size_t rows, float pad, float titleHeight, float gap)
{
    return pad + titleHeight + gap + kPillPadY + RowPitch() * static_cast<float>(rows) +
           kCardPadBottom;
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

// The row whose pill contains (x, y), with the left and top edges inside and the right and bottom edges outside. kNoRow
// when no pill contains the point, so the gap between two pills selects nothing.
inline std::size_t RowAt(float rowsTop, std::size_t rows, float left, float right, float x, float y)
{
    for (std::size_t i = 0; i < rows; ++i) {
        const Rect pill = RowPill(RowContent(RowTop(rowsTop, i), left, right));
        if (x >= pill.left && x < pill.right && y >= pill.top && y < pill.bottom) {
            return i;
        }
    }
    return kNoRow;
}

}  // namespace vitalis::disk_rows
