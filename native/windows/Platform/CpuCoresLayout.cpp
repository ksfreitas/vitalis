#include "CpuCoresLayout.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace vitalis {
namespace {

// The em dash that stands for a value the core did not send, as the other shells write it.
constexpr wchar_t kEmDash = L'\u2014';

constexpr double kTwoPi = 6.283185307179586476925286766559;

// The most columns a dense grid fits: columns rings of the minimum diameter and gap take
// columns * (kCoreRingMinDiameter + kCoreRingMinGap) - kCoreRingMinGap DIP, so (292 + 2) / (8 + 2) = 29.4 gives 29.
std::size_t DenseMaxColumns()
{
    return static_cast<std::size_t>((kCoreCardWidth + kCoreRingMinGap) / (kCoreRingMinDiameter + kCoreRingMinGap));
}

// The gap of a dense grid with columns rings in a row: kCoreRingGap up to kCoresPerRow columns, a straight line down to
// kCoreRingMinGap at kCoreDenseMinGapColumns columns (8 - 0.75 * (columns - 8) from 9 to 15), and kCoreRingMinGap from there.
float DenseGapFor(std::size_t columns)
{
    if (columns <= kCoresPerRow) {
        return kCoreRingGap;
    }
    if (columns >= kCoreDenseMinGapColumns) {
        return kCoreRingMinGap;
    }
    const float t = static_cast<float>(columns - kCoresPerRow) /
                    static_cast<float>(kCoreDenseMinGapColumns - kCoresPerRow);
    return kCoreRingGap + (kCoreRingMinGap - kCoreRingGap) * t;
}

}  // namespace

CoreRingGrid CoreRingGridFor(std::size_t count)
{
    CoreRingGrid grid;
    if (count == 0) {
        return grid;
    }
    if (count <= kCoreClassicMaxCount) {
        // The classic grid: rows of at most kCoresPerRow rings, balanced, with the classic gap.
        grid.rows = (count + kCoresPerRow - 1) / kCoresPerRow;
        grid.columns = (count + grid.rows - 1) / grid.rows;
        grid.gap = kCoreRingGap;
    } else {
        // The dense grid: about kCoreDenseRows rows, with as many columns as the minimum geometry fits. Above
        // DenseMaxColumns() * kCoreDenseRows rings the rows are as many as the columns need.
        grid.columns = std::min((count + kCoreDenseRows - 1) / kCoreDenseRows, DenseMaxColumns());
        grid.rows = (count + grid.columns - 1) / grid.columns;
        grid.gap = DenseGapFor(grid.columns);
    }
    const float fitted = (kCoreCardWidth - static_cast<float>(grid.columns - 1) * grid.gap) /
                         static_cast<float>(grid.columns);
    grid.diameter = std::max(kCoreRingMinDiameter, std::min(kCoreRingMaxDiameter, fitted));
    grid.pitch = grid.diameter + grid.gap;
    return grid;
}

float CoreRingsHeight(const CoreRingGrid& grid)
{
    if (grid.rows == 0) {
        return 0.0f;
    }
    return static_cast<float>(grid.rows) * grid.diameter + static_cast<float>(grid.rows - 1) * grid.gap;
}

std::size_t CoreRingsInRow(const CoreRingGrid& grid, std::size_t count, std::size_t row)
{
    if (grid.rows == 0 || row >= grid.rows) {
        return 0;
    }
    // The count is shared evenly: every row holds count / rows rings, and the first count % rows rows hold one more.
    const std::size_t base = count / grid.rows;
    const std::size_t extra = count % grid.rows;
    return base + (row < extra ? std::size_t{1} : std::size_t{0});
}

A11yRect CoreRingRect(const CoreRingGrid& grid, std::size_t count, std::size_t index, float left, float right, float top)
{
    if (grid.rows == 0 || index >= count) {
        return A11yRect{};
    }
    // Rows of wide rings come first (see CoreRingsInRow), then rows of base rings.
    const std::size_t base = count / grid.rows;
    const std::size_t extra = count % grid.rows;
    const std::size_t wide = base + 1;
    std::size_t row = 0;
    std::size_t column = 0;
    if (index < extra * wide) {
        row = index / wide;
        column = index % wide;
    } else {
        row = extra + (index - extra * wide) / base;
        column = (index - extra * wide) % base;
    }
    const std::size_t inRow = CoreRingsInRow(grid, count, row);
    const float rowWidth = static_cast<float>(inRow) * grid.diameter + static_cast<float>(inRow - 1) * grid.gap;
    const float x = left + (right - left - rowWidth) / 2.0f + static_cast<float>(column) * grid.pitch;
    const float y = top + static_cast<float>(row) * grid.pitch;
    return A11yRect{x, y, x + grid.diameter, y + grid.diameter};
}

std::vector<std::size_t> CoreDisplayOrder(const std::vector<PanelCore>& cores)
{
    std::vector<std::size_t> order;
    order.reserve(cores.size());
    for (std::size_t i = 0; i < cores.size(); ++i) {
        if (cores[i].cls == CoreClass::Efficiency) {
            order.push_back(i);
        }
    }
    for (std::size_t i = 0; i < cores.size(); ++i) {
        if (cores[i].cls != CoreClass::Efficiency) {
            order.push_back(i);
        }
    }
    return order;
}

CorePoint CoreArcEnd(double usagePercent, float radius, float centerX, float centerY)
{
    const double fraction = std::isfinite(usagePercent) ? std::clamp(usagePercent, 0.0, 100.0) / 100.0 : 0.0;
    const double angle = kTwoPi * fraction;
    CorePoint point;
    point.x = centerX + radius * static_cast<float>(std::sin(angle));
    point.y = centerY - radius * static_cast<float>(std::cos(angle));
    return point;
}

void CpuCoresState::Apply(const PanelData& data)
{
    if (data.cores.empty()) {
        // A gap reading (the first after the panel opens) or an unavailable reading: the last rings and groups stay, and
        // so does a reason from an earlier reading. Only a reading with a reason can set it here.
        if (data.coresReason.has_value()) {
            reason_ = true;
        }
        return;
    }
    reason_ = data.coresReason.has_value();
    rings_ = data.cores;
    groups_ = data.coreGroups;
    haveRings_ = true;
    reserved_ = std::max(reserved_, rings_.size());
}

float CoreCardHeight(std::size_t reservedCount, std::size_t legendLines)
{
    if (reservedCount == 0) {
        return 0.0f;
    }
    const CoreRingGrid grid = CoreRingGridFor(reservedCount);
    return kCoreCardTopPad + CoreRingsHeight(grid) + kCoreCardGap +
           static_cast<float>(legendLines) * kCoreLegendPitch + kCoreCardBottomPad;
}

CoreCardLayout BuildCoreCardLayout(const CpuCoresState& state, const CoreCardStrings& strings, const NumberStyle& style,
                                   float cardLeft, float cardRight, float top)
{
    CoreCardLayout layout;
    layout.card = A11yRect{cardLeft, top, cardRight, top};
    if (!state.Visible()) {
        return layout;
    }

    const std::vector<PanelCore>& cores = state.Rings();
    const std::size_t count = cores.size();
    const bool twoClasses = state.HasEfficiency();
    const std::size_t legendLines = twoClasses ? 2 : 1;

    const float textLeft = cardLeft + kCoreCardInset;
    const float textRight = cardRight - kCoreCardInset;
    const float ringsTop = top + kCoreCardTopPad;

    layout.grid = CoreRingGridFor(count);
    const std::vector<std::size_t> order = CoreDisplayOrder(cores);
    for (std::size_t i = 0; i < order.size(); ++i) {
        const PanelCore& core = cores[order[i]];
        CoreRingSpot spot;
        spot.processor = order[i];
        spot.slot = core.cls == CoreClass::Efficiency ? kCoreSlotEfficiency : kCoreSlotPerformance;
        spot.usage = core.usage;
        spot.rect = CoreRingRect(layout.grid, count, i, textLeft, textRight, ringsTop);
        spot.center = CorePoint{(spot.rect.left + spot.rect.right) / 2.0f, (spot.rect.top + spot.rect.bottom) / 2.0f};
        spot.radius = (layout.grid.diameter - kCoreRingStroke) / 2.0f;
        spot.name = FillNumbered(strings.ring, {FormatInteger(static_cast<std::int64_t>(order[i]) + 1, style),
                                                CorePercentText(core.usage, style)});
        layout.rings.push_back(spot);
    }

    const float ringsBottom = ringsTop + CoreRingsHeight(layout.grid);
    const float legendTop = ringsBottom + kCoreCardGap;
    const PanelCoreGroups& groups = state.Groups();
    const auto legendLine = [&](const std::wstring& label, const std::optional<double>& mean, int slot,
                                std::size_t row) {
        CoreLegendLine line;
        line.label = label;
        line.value = mean ? CorePercentText(*mean, style) : std::wstring(1, kEmDash);
        line.slot = slot;
        const float rowTop = legendTop + static_cast<float>(row) * kCoreLegendPitch;
        line.rect = A11yRect{textLeft, rowTop, textRight, rowTop + kCoreLegendRowHeight};
        return line;
    };
    if (twoClasses) {
        layout.legend.push_back(legendLine(strings.efficiency, groups.efficiency, kCoreSlotEfficiency, 0));
        layout.legend.push_back(legendLine(strings.performance, groups.performance, kCoreSlotPerformance, 1));
    } else {
        layout.legend.push_back(legendLine(strings.single, groups.performance, kCoreSlotPerformance, 0));
    }

    // The height is the reserved one: the rows of the largest count seen, and the legend lines of this processor.
    layout.card.bottom = top + CoreCardHeight(state.ReservedCount(), legendLines);
    return layout;
}

void AppendCoreCardA11y(PanelA11yBuilder& builder, const CoreCardLayout& layout, const std::wstring& groupName)
{
    if (layout.card.bottom <= layout.card.top) {
        return;
    }
    builder.AddChart(groupName, std::wstring(), layout.card);
    for (const CoreRingSpot& ring : layout.rings) {
        builder.AddText(ring.name, std::wstring(), std::wstring(), ring.rect);
    }
    for (const CoreLegendLine& line : layout.legend) {
        builder.AddText(line.label, line.value, std::wstring(), line.rect);
    }
}

std::wstring CorePercentText(double value, const NumberStyle& style)
{
    if (!std::isfinite(value)) {
        return std::wstring(1, kEmDash);
    }
    return FormatNumber(value, 0, style) + L"%";
}

std::wstring FillNumbered(const std::wstring& format, const std::vector<std::wstring>& values)
{
    std::wstring out = format;
    for (std::size_t k = 0; k < values.size(); ++k) {
        const std::wstring token = L"{" + std::to_wstring(k) + L"}";
        const std::size_t at = out.find(token);
        if (at != std::wstring::npos) {
            out.replace(at, token.size(), values[k]);
        }
    }
    return out;
}

}  // namespace vitalis
