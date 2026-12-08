import CoreGraphics
import Foundation

/// The grid of rings on the cores card of the CPU panel (native/windows/Platform/CpuCoresLayout.cpp): one ring per
/// logical processor, in rows of at most eight, balanced so the rows differ by at most one ring (14 rings are
/// 7 + 7, 16 are 8 + 8, 9 are 5 + 4). A ring is as wide as its row allows, at most 36 pt.
struct CoreRingGrid: Equatable {
    var rows: Int
    /// The most rings in one row.
    var columns: Int
    /// Outer diameter of a ring.
    var diameter: CGFloat
    /// Diameter plus the gap.
    var pitch: CGFloat
}

enum CoreRingLayout {
    static let perRow = 8
    static let gap: CGFloat = 8
    static let maxDiameter: CGFloat = 36
    static let stroke: CGFloat = 4

    /// The grid of `count` rings in a text column `width` wide. A count of 0 gives an empty grid.
    static func grid(count: Int, width: CGFloat = PanelLayout.textWidth) -> CoreRingGrid {
        guard count > 0 else { return CoreRingGrid(rows: 0, columns: 0, diameter: 0, pitch: 0) }
        let rows = (count + perRow - 1) / perRow
        let columns = (count + rows - 1) / rows
        let fit = (width - CGFloat(columns - 1) * gap) / CGFloat(columns)
        let diameter = Swift.min(maxDiameter, fit.rounded(.down))
        return CoreRingGrid(rows: rows, columns: columns, diameter: diameter, pitch: diameter + gap)
    }

    /// The height of the rings block: its rows and the gaps between them.
    static func height(of grid: CoreRingGrid) -> CGFloat {
        guard grid.rows > 0 else { return 0 }
        return CGFloat(grid.rows) * grid.diameter + CGFloat(grid.rows - 1) * gap
    }

    /// The number of rings in `row` (0 based): count / rows in each row and one more in the first
    /// count % rows rows.
    static func ringsInRow(grid: CoreRingGrid, count: Int, row: Int) -> Int {
        guard grid.rows > 0, row >= 0, row < grid.rows else { return 0 }
        return count / grid.rows + (row < count % grid.rows ? 1 : 0)
    }

    /// The indices of the processors in reading order: the efficiency cores first, then the performance cores,
    /// each class in processor order.
    static func displayOrder(_ rings: [CoreRing]) -> [Int] {
        let efficiency = rings.indices.filter { rings[$0].isEfficiency }
        let performance = rings.indices.filter { !rings[$0].isEfficiency }
        return efficiency + performance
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
