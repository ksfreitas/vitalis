import SwiftUI

/// The Temperature panel: the hottest zone as the hero, the history of the maximum, one number per zone and, when the
/// machine has fans or can read its power, a card with the speeds and a card with the power. It has no process list.
struct TemperaturePanelView: View {
    @ObservedObject var model: PanelModel
    let texts: PanelTexts

    /// Zones shown before the list scrolls. Fourteen rows (the die sensors of an Apple M5 Pro) fit the popover's
    /// maximum height with the history card; more scroll.
    static let maxVisibleZones = 14

    /// Fans shown before their card scrolls. A Mac has two or three; the cap only keeps an odd machine inside the
    /// popover's maximum height.
    static let maxVisibleFans = 4

    /// Power rows shown before their card scrolls: the components, the total and the system power. A Mac exposes
    /// a few components; the cap only keeps an odd machine inside the popover's maximum height.
    static let maxVisiblePower = 8

    /// The popover height, in points, that the header, the history card and the three cards must fit. It is the upper
    /// bound of `PopoverLayout.heightRange`, the cap of every panel: `rowBudget` is derived from it and the tests check
    /// the panel against it.
    static let heightCap: CGFloat = PopoverLayout.heightRange.upperBound

    /// The height of one zone row.
    static let zoneRowHeight: CGFloat = 18

    /// The height that is not a row of the three cards, at the cap: the header, the history card, the padding and
    /// the slack of one row that the fans card always had. The popover header may grow by about one more row,
    /// which that slack leaves room for. At a cap of 640 pt it leaves the fifteen rows that the zones card has
    /// alone (fourteen) plus the one row of slack.
    static let fixedHeight: CGFloat = 370

    /// Rows of the three cards that fit the cap with the history card above them, counted in zone rows. A card
    /// that is shown also costs three rows: its title, its padding and the gap above it.
    static let rowBudget = Int((heightCap - fixedHeight) / zoneRowHeight)

    /// How many rows each card shows before it scrolls, given how many rows each has. Zones lose rows first, down
    /// to five, then the power card down to three, then the fans card down to two, and the zones again down to
    /// three, until the three cards fit. A card with no rows takes nothing. With fourteen zones and no other card
    /// all fourteen show, and with fourteen zones and two fans ten show, as before the power card existed.
    static func layout(zoneRows: Int, fanRows: Int, powerRows: Int) -> (zones: Int, fans: Int, power: Int) {
        var zones = min(zoneRows, maxVisibleZones)
        var fans = min(fanRows, maxVisibleFans)
        var power = min(powerRows, maxVisiblePower)
        let budget = rowBudget - (fans > 0 ? 3 : 0) - (power > 0 ? 3 : 0)
        func over() -> Bool { zones + fans + power > budget }
        while over() && zones > min(zoneRows, 5) { zones -= 1 }
        while over() && power > min(powerRows, 3) { power -= 1 }
        while over() && fans > min(fanRows, 2) { fans -= 1 }
        while over() && zones > min(zoneRows, 3) { zones -= 1 }
        return (zones, fans, power)
    }

    /// Zone rows shown before the zones card scrolls, given the number of fan rows and of power rows, for a
    /// machine with at least fourteen zones (the worst case).
    static func visibleZones(fanRows: Int, powerRows: Int = 0) -> Int {
        layout(zoneRows: maxVisibleZones, fanRows: fanRows, powerRows: powerRows).zones
    }

    var body: some View {
        let header = texts.header(module: model.module, details: model.details, disk: nil)
        PanelScaffold {
            PanelHeaderView(header: header)
            if let details = model.details, !details.isUnavailable {
                HistoryCard(model: model, texts: texts)
                let rows = texts.numberRows(module: "tmp", details: details, disk: nil)
                let fans = texts.fanRows(details: details)
                let power = texts.powerRows(details: details)
                let visible = Self.layout(zoneRows: rows.count, fanRows: fans.count, powerRows: power.count)
                if !rows.isEmpty { NumbersCard(title: nil, rows: rows, maxVisibleRows: visible.zones) }
                // The fans have their own card below the zones, and none when the core sends no fan.
                if !fans.isEmpty { NumbersCard(title: texts.fansTitle, rows: fans, maxVisibleRows: visible.fans) }
                // The power has its own card below the fans, and none when the core sends no power.
                if !power.isEmpty { NumbersCard(title: texts.powerTitle, rows: power, maxVisibleRows: visible.power) }
            }
        }
    }
}
