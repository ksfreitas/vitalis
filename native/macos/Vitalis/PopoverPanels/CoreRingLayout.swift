import CoreGraphics
import Foundation

/// The grid of rings on the cores card of the CPU panel (native/windows/Platform/CpuCoresLayout.cpp): one ring per
/// logical processor, in rows of at most nine, balanced so the rows differ by at most one ring (14 rings are
/// 7 + 7, 16 are 8 + 8, 10 are 5 + 5). A ring is as wide as its row allows, at most 22 pt. With more than two rows the
/// rings are compact (smaller, with a smaller gap) and the rings block is capped at `maxBlockHeight`: a taller block
/// scrolls inside the card, so a Mac with many cores does not make the popover scroll.
struct CoreRingGrid: Equatable {
    var rows: Int
    /// The most rings in one row.
    var columns: Int
    /// Outer diameter of a ring.
    var diameter: CGFloat
    /// The gap between rings and rows of this grid.
    var gap: CGFloat
    /// Diameter plus the gap.
    var pitch: CGFloat
}

enum CoreRingLayout {
    static let perRow = 9
    static let gap: CGFloat = 6
    static let maxDiameter: CGFloat = 22
    static let stroke: CGFloat = 3
    /// From this many rows on, the rings are compact.
    static let compactAfterRows = 2
    static let compactDiameter: CGFloat = 16
    static let compactGap: CGFloat = 4
    /// The rings block is never taller than this. A longer block scrolls inside the card, so a Mac with many cores
    /// does not make the popover scroll.
    static let maxBlockHeight: CGFloat = 56

    /// The grid of `count` rings in a text column `width` wide. A count of 0 gives an empty grid. With more than
    /// `compactAfterRows` rows the rings are compact: the diameter is capped at `compactDiameter` and the gap is
    /// `compactGap`.
    static func grid(count: Int, width: CGFloat = PanelLayout.textWidth) -> CoreRingGrid {
        guard count > 0 else { return CoreRingGrid(rows: 0, columns: 0, diameter: 0, gap: 0, pitch: 0) }
        let rows = (count + perRow - 1) / perRow
        let columns = (count + rows - 1) / rows
        let compact = rows > compactAfterRows
        let spacing = compact ? compactGap : gap
        let diameterCap = compact ? compactDiameter : maxDiameter
        let fit = (width - CGFloat(columns - 1) * spacing) / CGFloat(columns)
        let diameter = Swift.min(diameterCap, fit.rounded(.down))
        return CoreRingGrid(rows: rows, columns: columns, diameter: diameter, gap: spacing, pitch: diameter + spacing)
    }

    /// The height of the rings block: its rows and the gaps between them.
    static func height(of grid: CoreRingGrid) -> CGFloat {
        guard grid.rows > 0 else { return 0 }
        return CGFloat(grid.rows) * grid.diameter + CGFloat(grid.rows - 1) * grid.gap
    }

    /// The height the rings block takes in the card: its full height, or `maxBlockHeight` when it is taller.
    static func viewportHeight(of grid: CoreRingGrid) -> CGFloat { Swift.min(height(of: grid), maxBlockHeight) }

    /// Whether the rings block is taller than `maxBlockHeight`, so that it scrolls inside the card.
    static func scrolls(grid: CoreRingGrid) -> Bool { height(of: grid) > maxBlockHeight }

    /// The number of rings in `row` (0 based): count / rows in each row and one more in the first
    /// count % rows rows.
    static func ringsInRow(grid: CoreRingGrid, count: Int, row: Int) -> Int {
        guard grid.rows > 0, row >= 0, row < grid.rows else { return 0 }
        return count / grid.rows + (row < count % grid.rows ? 1 : 0)
    }

    /// The indices of the processors in reading order: the efficiency cores first, then the performance cores, then
    /// the super cores, each class in processor order.
    static func displayOrder(_ rings: [CoreRing]) -> [Int] {
        CoreKind.displayOrder.flatMap { kind in rings.indices.filter { rings[$0].kind == kind } }
    }

    /// The reading order split into the rows of the grid.
    static func rows(of order: [Int], grid: CoreRingGrid) -> [[Int]] {
        var result: [[Int]] = []
        var start = 0
        for row in 0..<grid.rows {
            let take = ringsInRow(grid: grid, count: order.count, row: row)
            result.append(Array(order[start..<(start + take)]))
            start += take
        }
        return result
    }
}
