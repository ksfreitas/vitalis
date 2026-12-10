import SwiftUI

/// What the hover box of the chart says: the clock of the bucket and one line per series that has a value.
struct HoverReadoutContent: Equatable {
    var clock: String
    var lines: [String]

    /// The text VoiceOver reads for the bucket.
    var spoken: String {
        ([clock] + lines).joined(separator: ", ")
    }

    /// The readout on one line, for the row chart where it replaces the period peak: `15:30: 3,2 GHz`.
    var inline: String {
        let values = lines.joined(separator: PanelTexts.separator)
        if clock.isEmpty { return values }
        return values.isEmpty ? clock : clock + ": " + values
    }
}

enum HoverReadoutBuilder {
    /// The readout of bucket `index`. Series without data in the bucket (a gap) have no line, so a bucket that is
    /// a gap in every series shows its clock alone. Nil when the index is outside the chart.
    static func content(
        index: Int,
        series: [ChartSeriesData],
        names: [String],
        timing: (startWallMs: Int64, stepMs: UInt32)?,
        range: PanelRange,
        spec: PanelModuleSpec,
        separators: NumberSeparators,
        dayFirst: Bool,
        utcOffsetMinutes: (Int64) -> Int = HoverReadoutBuilder.localOffsetMinutes
    ) -> HoverReadoutContent? {
        content(
            index: index, series: series, names: names, timing: timing, range: range, dayFirst: dayFirst,
            format: { PanelFormat.chartValue($0, decimals: spec.decimals, suffix: spec.unitSuffix, separators: separators) },
            utcOffsetMinutes: utcOffsetMinutes
        )
    }

    /// The same readout with the value text supplied by `format`, for sources whose unit is not fixed (the row chart).
    static func content(
        index: Int,
        series: [ChartSeriesData],
        names: [String],
        timing: (startWallMs: Int64, stepMs: UInt32)?,
        range: PanelRange,
        dayFirst: Bool,
        format: (Float) -> String,
        utcOffsetMinutes: (Int64) -> Int = HoverReadoutBuilder.localOffsetMinutes
    ) -> HoverReadoutContent? {
        guard series.contains(where: { index >= 0 && index < $0.samples.count }) else { return nil }
        var clock = ""
        if let timing {
            let wall = timing.startWallMs + Int64(index) * Int64(timing.stepMs)
            clock = PanelFormat.bucketClock(wallMs: wall, utcOffsetMinutes: utcOffsetMinutes(wall), withDate: range.showsDate, dayFirst: dayFirst)
        }
        var lines: [String] = []
        for (position, item) in series.enumerated() where index < item.samples.count && !item.samples[index].isGap {
            let value = format(item.samples[index].avg)
            let name = position < names.count ? names[position] : ""
            lines.append(name.isEmpty ? value : name + " " + value)
        }
        return HoverReadoutContent(clock: clock, lines: lines)
    }

    /// The offset of the local time zone at `wallMs`, in minutes east of UTC.
    static func localOffsetMinutes(_ wallMs: Int64) -> Int {
        TimeZone.current.secondsFromGMT(for: Date(timeIntervalSince1970: TimeInterval(wallMs) / 1000)) / 60
    }

    /// True when the box goes to the right of the cursor: in the left half of the plot it sits right of the
    /// cursor, in the right half it sits left of it, so it stays inside the plot.
    static func placesOnRight(anchorX: CGFloat, plotWidth: CGFloat) -> Bool {
        anchorX < plotWidth / 2
    }
}

/// The hover box: surface-raised, a 1 pt border, the clock in caption and the values in readout.
struct HoverReadout: View {
    @Environment(\.colorScheme) private var scheme
    let content: HoverReadoutContent
    /// The center x of the hovered bucket inside the plot.
    let anchorX: CGFloat
    let plotWidth: CGFloat
    /// Height of the plot the box sits in (96 in the panel card, 80 in the row chart).
    var plotHeight: CGFloat = ChartMath.plotHeight

    private static let offset: CGFloat = 8
    private static let top: CGFloat = 4

    var body: some View {
        let theme = PanelTheme(scheme)
        let box = VStack(alignment: .leading, spacing: 0) {
            if !content.clock.isEmpty {
                Text(content.clock).font(PanelFont.caption).foregroundStyle(theme.inkMuted).lineLimit(1)
            }
            ForEach(Array(content.lines.enumerated()), id: \.offset) { _, line in
                Text(line).font(PanelFont.readout).foregroundStyle(theme.ink).lineLimit(1)
            }
        }
        .padding(6)
        .background(theme.surfaceRaised, in: RoundedRectangle(cornerRadius: PanelLayout.smallRadius))
        .overlay(RoundedRectangle(cornerRadius: PanelLayout.smallRadius).strokeBorder(theme.border, lineWidth: 1))
        .fixedSize()
        .allowsHitTesting(false)
        .accessibilityHidden(true)

        Group {
            if HoverReadoutBuilder.placesOnRight(anchorX: anchorX, plotWidth: plotWidth) {
                box.padding(.leading, anchorX + HoverReadout.offset)
            } else {
                box.padding(.trailing, plotWidth - anchorX + HoverReadout.offset)
            }
        }
        .padding(.top, HoverReadout.top)
        .frame(width: plotWidth, alignment: HoverReadoutBuilder.placesOnRight(anchorX: anchorX, plotWidth: plotWidth) ? .topLeading : .topTrailing)
        .frame(height: plotHeight, alignment: .top)
    }
}
