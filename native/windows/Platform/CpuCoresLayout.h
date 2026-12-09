#pragma once
// The CPU cores card of the CPU panel (design PopoverPanel rings and ModuleDetails cards): one ring per logical processor,
// the efficiency cores first, a legend of the core groups, and the accessible items of the card. Pure rules: no window and
// no Direct2D, so tests.exe checks them. Vitalis/Panels/CpuPanelContent draws the card and takes the card's words from the
// string table.
//
// Geometry (DIP, the text column of the card is 292 wide): the rings sit in rows of at most kCoresPerRow, balanced so that
// the rows differ by at most one ring (14 rings are 7 + 7, 16 are 8 + 8, 24 are 8 + 8 + 8, 9 are 5 + 4). A ring is as wide
// as its row allows, at most kCoreRingMaxDiameter. The card reserves the rows of the largest count seen since the panel
// opened, so its height never changes while the panel is open. Above kCoreClassicMaxCount rings the grid is dense: at most
// kCoreDenseRows rows, more rings in a row, and a smaller gap and ring, so the block stays compact on machines with many
// logical processors (see CoreRingGridFor).

#include "CoreJson.h"
#include "NumberFormat.h"
#include "PanelA11yModel.h"

#include <cstddef>
#include <string>
#include <vector>

namespace vitalis {

inline constexpr std::size_t kCoresPerRow = 8;             // rings in one row at most in the classic grid
inline constexpr float kCoreCardWidth = 292.0f;            // DIP, the text column of a card (24 .. 316)
inline constexpr float kCoreCardInset = 12.0f;             // DIP from the card edge to the text column
inline constexpr float kCoreRingGap = 8.0f;                // DIP between rings in a row and between rows (classic grid)
inline constexpr float kCoreRingMaxDiameter = 36.0f;       // DIP, the widest ring
inline constexpr float kCoreRingStroke = 4.0f;             // DIP, the width of the arc and of the track
// The dense grid, above kCoreClassicMaxCount rings: the most rings it keeps in four rows, the smallest ring and gap.
inline constexpr std::size_t kCoreClassicMaxCount = 32;    // rings up to this count use the classic grid
inline constexpr std::size_t kCoreDenseRows = 4;           // a dense grid has columns = ceil(count / kCoreDenseRows)
inline constexpr float kCoreRingMinDiameter = 8.0f;        // DIP, the smallest ring of a dense grid
inline constexpr float kCoreRingMinGap = 2.0f;             // DIP, the smallest gap of a dense grid
inline constexpr std::size_t kCoreDenseMinGapColumns = 16; // from this many rings in a row the gap is kCoreRingMinGap
inline constexpr float kCoreCardTopPad = 12.0f;            // DIP above the rings (the card padding)
inline constexpr float kCoreCardBottomPad = 10.0f;         // DIP below the legend, as the numbers card
inline constexpr float kCoreCardGap = 8.0f;                // DIP between the rings and the legend
inline constexpr float kCoreLegendPitch = 18.0f;           // DIP per legend line (16 high plus 2)
inline constexpr float kCoreLegendRowHeight = 16.0f;       // DIP, the height of one legend line's text

// The series slot of a class: performance cores take series-a and efficiency cores series-b (the first two series of the
// CPU chart, user and system), so the colors keep their order in the design.
inline constexpr int kCoreSlotPerformance = 0;
inline constexpr int kCoreSlotEfficiency = 1;

// The rows of a ring grid for one count: rows, the columns (the rings one row is sized for), the diameter, the gap between
// rings and the pitch of a ring.
struct CoreRingGrid {
    std::size_t rows = 0;
    std::size_t columns = 0;
    float diameter = 0.0f;  // outer diameter of a ring, DIP
    float gap = 0.0f;       // DIP between rings in a row and between rows: kCoreRingGap, smaller in a dense grid
    float pitch = 0.0f;     // diameter plus gap, DIP
};

// The grid of count rings. Up to kCoreClassicMaxCount: rows = ceil(count / kCoresPerRow), columns = ceil(count / rows) and
// gap = kCoreRingGap. Above it (dense): columns = min(ceil(count / kCoreDenseRows), the most columns that fit at the minimum
// diameter and gap, 29 for 292 DIP), rows = ceil(count / columns), and the gap eases from kCoreRingGap at kCoresPerRow
// columns down to kCoreRingMinGap at kCoreDenseMinGapColumns columns. In both, the diameter fills the text column with
// columns rings and gaps: min(kCoreRingMaxDiameter, (292 - (columns - 1) * gap) / columns), at least kCoreRingMinDiameter.
// A count of 0 gives an empty grid.
CoreRingGrid CoreRingGridFor(std::size_t count);

// The height of the rings block of a grid: its rows and the gaps between them. 0 for an empty grid.
float CoreRingsHeight(const CoreRingGrid& grid);

// The number of rings in row (0 based) of count rings in the grid: count / rows in each row, and one more in the first
// count % rows rows, so the rows differ by at most one ring.
std::size_t CoreRingsInRow(const CoreRingGrid& grid, std::size_t count, std::size_t row);

// The square that bounds ring index (0 based, in reading order) of count rings. Each row is centered between left and
// right; the first row starts at top. An index outside the rings gives an empty rectangle.
A11yRect CoreRingRect(const CoreRingGrid& grid, std::size_t count, std::size_t index, float left, float right, float top);

// The indices of the cores in reading order: the efficiency cores first, then the performance cores, each class in
// processor order. A machine with one class keeps processor order.
std::vector<std::size_t> CoreDisplayOrder(const std::vector<PanelCore>& cores);

// A point of the panel in DIP.
struct CorePoint {
    float x = 0.0f;
    float y = 0.0f;
};

// The end of an arc of a ring: usage in percent (0 to 100, clamped) measured clockwise from 12 o'clock, on the circle of
// the given radius centered at (centerX, centerY).
CorePoint CoreArcEnd(double usagePercent, float radius, float centerX, float centerY);

// The state of the cores card that the CPU panel keeps while it is open. A reading with rings replaces the rings and the
// group means; a gap reading (no rings) keeps the previous ones; a reading with cores_reason hides the card until the next
// reading with rings. The reserved count is the largest number of rings seen since the panel opened.
class CpuCoresState {
public:
    void Apply(const PanelData& data);

    // True when the card is shown: rings are known and the latest reading has no reason.
    bool Visible() const { return haveRings_ && !reason_; }
    const std::vector<PanelCore>& Rings() const { return rings_; }
    const PanelCoreGroups& Groups() const { return groups_; }
    // The largest number of rings seen since the panel opened; the card reserves the rows of this count.
    std::size_t ReservedCount() const { return reserved_; }
    // True when the processor has efficiency cores (the group mean is known).
    bool HasEfficiency() const { return groups_.efficiency.has_value(); }

private:
    std::vector<PanelCore> rings_;
    PanelCoreGroups groups_;
    bool haveRings_ = false;
    bool reason_ = false;
    std::size_t reserved_ = 0;
};

// The words of the card, from the string table. ring is the format "Core {0}, {1}": the processor number and the usage.
struct CoreCardStrings {
    std::wstring group;        // accessible name of the card, e.g. "Processor cores"
    std::wstring efficiency;   // legend label of the efficiency cores
    std::wstring performance;  // legend label of the performance cores
    std::wstring single;       // legend label when the processor has one class, e.g. "Cores"
    std::wstring ring;         // accessible name of a ring
};

// One ring of the card, in reading order.
struct CoreRingSpot {
    std::size_t processor = 0;  // processor number, 0 based, in processor order
    int slot = kCoreSlotPerformance;
    double usage = 0.0;         // percent, 0 to 100
    std::wstring name;          // accessible name, e.g. "Core 9, 40%"
    A11yRect rect;              // the square that bounds the ring
    CorePoint center;           // the center of the ring
    float radius = 0.0f;        // radius of the centerline of the arc (the stroke is centered on it)
};

// One line of the legend: a swatch in the series color of slot, the label on the left and the value on the right.
struct CoreLegendLine {
    std::wstring label;
    std::wstring value;         // e.g. "58%", or the em dash when the mean is unknown
    int slot = kCoreSlotPerformance;
    A11yRect rect;              // the line, label and value
};

// The card: its rectangle, the grid, the rings and the legend. Empty (height 0, no rings, no legend) while it is hidden.
struct CoreCardLayout {
    A11yRect card;
    CoreRingGrid grid;
    std::vector<CoreRingSpot> rings;
    std::vector<CoreLegendLine> legend;
};

// The card height for a reserved count of rings and a number of legend lines: top padding, the rings of the reserved grid,
// a gap, the legend lines and the bottom padding. 0 when no ring is reserved.
float CoreCardHeight(std::size_t reservedCount, std::size_t legendLines);

// The layout of the card whose top is at top and whose edges are cardLeft and cardRight (the card's rectangle in the panel
// content). The rings are drawn from the state's current rings; the height is the reserved height.
CoreCardLayout BuildCoreCardLayout(const CpuCoresState& state, const CoreCardStrings& strings, const NumberStyle& style,
                                   float cardLeft, float cardRight, float top);

// Adds the accessible items of the card to builder: the card's name (an image item, as the chart), then one text per ring
// in reading order, then one text per legend line. Nothing is added when the card is hidden.
void AppendCoreCardA11y(PanelA11yBuilder& builder, const CoreCardLayout& layout, const std::wstring& groupName);

// The percent text of a legend value or a ring: the number with no decimals in the style, then "%". The em dash when the
// value is not finite.
std::wstring CorePercentText(double value, const NumberStyle& style);

// Replaces each token {k} of format (k = 0, 1, ...) with values[k], once each. A token without a value stays as it is.
std::wstring FillNumbered(const std::wstring& format, const std::vector<std::wstring>& values);

}  // namespace vitalis
