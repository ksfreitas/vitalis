import AppKit

// Core Graphics drawing of the menu bar items (T129).
//
// The shapes follow `design/vitalis-design-system/components/MenuBarItems`: a stacked label (8 pt,
// upper case) over a value (11 pt), or a 13 pt value followed by a 16 pt glyph on its right, plus the chart and the ring
// (both right of the stack). There are two charts and one width for both (`chartWidth`): the area of the recent
// history (one series) and the mirrored chart (two series around a central axis: the disk write above and its
// read below, or the network upload above and download below). The fused network item has no label line: an arrow
// and a value on each of two lines, then the mirrored chart. Every image is 18 pt tall. The menu bar draws one
// `CGImage` at the scale of its button (`makeCGImage`); `makeImage` keeps a 1x and a 2x representation, each drawn at
// its own pixel size, so the 2x is never a stretched 1x.
//
// Fixed width: the width of an item depends on its indicator, style and label, never on the value, the
// state or the availability. The value text sits in a column reserved for the widest text its unit
// can ordinarily show, right-aligned, so the digits stay where they are and the status item does not
// resize on every reading. The column is the same for every unit: the widest of `100%`, `100°` and the
// compact rate text (`999M`: at most 3 digits and a letter), so a network item has the text column of a
// percent item. The label is right-aligned in the same column, by its ink like the value, so both lines
// of the stack end at the same x (a network label ends with its arrow); the label is a little dimmer than the value
// (`Palette.label`). A value wider than its column (`1000%`) is
// drawn in a smaller font (`fitValue`), uniformly, down to 70% of the size; below that the text is
// clipped at the column's right edge.
//
// Visible gap: the 5 pt between the text column and the part on its right is measured between ink, not
// between boxes. The value is right-aligned by its ink (not by its advance) and the glyph and the ring
// are moved left by the transparent margin of their art, so the gap from the last ink of the text to the
// first ink of the chart, the ring or the icon is the same 5 pt.

enum MenuBarDrawing {
    /// `icon-menubar` of the design tokens.
    static let height = CGFloat(VitalisTokens.iconMenubar)
    /// The scales of the representations that `makeImage` carries (the goldens and the Settings preview). The menu bar draws
    /// one scale, the one of its button.
    static let scales = [1, 2]
    /// Space between the parts of one item (the 14 pt between items is the system's).
    private static let gap: CGFloat = 5
    /// The width and the height of the chart box. Every item that has a chart uses this one size and the
    /// `gap` before it, whichever chart it draws.
    static let chartWidth: CGFloat = 32
    static let chartHeight: CGFloat = 16

    // MARK: Colors

    /// The colors of one drawing, from the `tray-ink` tokens of an appearance. Alpha carries the contrast of the secondary parts.
    struct Palette {
        var ink: CGColor
        var track: CGColor
        /// The color of the fill that shows the level: the state color, or `ink`.
        var accent: CGColor
        /// `ink` at half alpha, for the unavailable look and the second series.
        var dim: CGColor
        /// The label line over a value: `ink` at 0.65 of its alpha, so it reads as secondary text.
        var label: CGColor
        /// The label line of an unavailable item, dimmer than the value of that look (`dim`).
        var labelDim: CGColor

        /// The share of the alpha of the value that the label keeps.
        static let labelShare: CGFloat = 0.65
        /// Alpha of the label of an unavailable item: `dim` (0.5) times `labelShare`, rounded up.
        static let labelDimAlpha: CGFloat = 0.35

        /// The palette of an item in an appearance: the `tray-ink` and `tray-track` tokens of the light or the dark theme, and the
        /// state color as the accent of a warning or a critical look.
        static func colored(look: MenuBarItemSpec.Look, dark: Bool) -> Palette {
            let theme = dark ? VitalisTokens.dark : VitalisTokens.light
            let ink = color(theme.trayInk)
            let accent: CGColor
            switch look {
            case .warning: accent = color(theme.statusWarn)
            case .critical: accent = color(theme.statusCrit)
            default: accent = ink
            }
            return Palette(
                ink: ink, track: color(theme.trayTrack), accent: accent, dim: ink.copy(alpha: 0.5) ?? ink,
                label: ink.copy(alpha: ink.alpha * labelShare) ?? ink,
                labelDim: ink.copy(alpha: ink.alpha * labelDimAlpha) ?? ink
            )
        }

        private static func color(_ rgba: VitalisTokens.Rgba) -> CGColor {
            CGColor(srgbRed: CGFloat(rgba.r) / 255, green: CGFloat(rgba.g) / 255, blue: CGFloat(rgba.b) / 255, alpha: CGFloat(rgba.a) / 255)
        }
    }

    // MARK: Image

    /// Draws the item into an image with a 1x and a 2x representation, for the goldens and the Settings preview. It always uses the
    /// `tray-ink` palette of `dark` and is not a template, so the system does not tint it. The menu bar draws `makeCGImage` instead.
    static func makeImage(spec: MenuBarItemSpec, dark: Bool) -> NSImage {
        let image = NSImage(size: NSSize(width: width(of: spec), height: height))
        for scale in scales {
            if let rep = makeRepresentation(spec: spec, dark: dark, scale: CGFloat(scale)) {
                image.addRepresentation(rep)
            }
        }
        image.isTemplate = false
        return image
    }

    /// The item as one `CGImage` at `scale`, the scale of the button it is shown on. Every item is drawn in the `tray-ink` palette of
    /// `dark`, and the pixel size is `width(of:)` by `height`, times `scale`. Nil when the context cannot be made.
    static func makeCGImage(spec: MenuBarItemSpec, dark: Bool, scale: CGFloat) -> CGImage? {
        let palette = Palette.colored(look: spec.look, dark: dark)
        let itemWidth = width(of: spec)
        guard let space = CGColorSpace(name: CGColorSpace.sRGB),
              let context = CGContext(
                data: nil, width: Int(itemWidth * scale), height: Int(height * scale), bitsPerComponent: 8, bytesPerRow: 0,
                space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
              )
        else { return nil }
        context.scaleBy(x: scale, y: scale)
        context.setShouldAntialias(true)
        // Gray-scale text smoothing: sub-pixel smoothing would put colored fringes on a transparent image.
        context.setShouldSmoothFonts(false)

        let graphics = NSGraphicsContext(cgContext: context, flipped: false)
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = graphics
        draw(spec: spec, palette: palette, in: context, scale: scale)
        NSGraphicsContext.restoreGraphicsState()
        return context.makeImage()
    }

    /// The width of the image of an item in points: the measured width, rounded up to a whole point and at least one point.
    static func width(of spec: MenuBarItemSpec) -> CGFloat {
        max(1, ceil(measure(spec)))
    }

    /// The representation of `makeImage` at `scale`: the `makeCGImage` of that scale, at the size of the image in points.
    private static func makeRepresentation(spec: MenuBarItemSpec, dark: Bool, scale: CGFloat) -> NSBitmapImageRep? {
        guard let cgImage = makeCGImage(spec: spec, dark: dark, scale: scale) else { return nil }
        let rep = NSBitmapImageRep(cgImage: cgImage)
        rep.size = NSSize(width: width(of: spec), height: height)
        return rep
    }

    // MARK: Parts

    private enum Part {
        case stack
        /// The two lines of the fused network item: an arrow and a value each.
        case fusedStack
        case glyph
        case ring
        case valueOnly
        case arrowValue
        case chart
        case mirroredChart
    }

    private static func parts(of spec: MenuBarItemSpec) -> [Part] {
        if spec.fused { return spec.style == .text ? [.fusedStack] : [.fusedStack, .mirroredChart] }
        switch spec.style {
        case .chart: return [.stack, spec.chart == .mirrored ? .mirroredChart : .chart]
        case .ring: return [.stack, .ring]
        case .glyph: return [.valueOnly, .glyph]
        case .text: return spec.direction == nil ? [.stack] : [.arrowValue]
        }
    }

    /// The arrow beside a label, the arrow beside a value and the arrow of a fused line, in points.
    private static let labelArrowSize: CGFloat = 5
    private static let valueArrowSize: CGFloat = 7
    private static let fusedArrowSize: CGFloat = 6
    /// The room of the arrow of a fused line, with the space after it: the value column starts after it.
    static let fusedArrowRoom: CGFloat = fusedArrowSize + 3
    /// The size of the values of the fused item: two lines of them fit the 18 pt height, which two lines of the
    /// 11 pt stack value do not. They end at the right edge of the standard value column.
    static let fusedValueSize: CGFloat = 10
    private static func width(of part: Part, spec: MenuBarItemSpec) -> CGFloat {
        switch part {
        case .stack: return stackColumnWidth(spec)
        case .fusedStack: return fusedArrowRoom + reservedValueWidth(unit: spec.unit, side: false)
        case .glyph: return 16
        case .ring: return 16
        case .valueOnly: return reservedValueWidth(unit: spec.unit, side: true)
        case .arrowValue: return valueArrowSize + 3 + reservedValueWidth(unit: spec.unit, side: true)
        case .chart, .mirroredChart: return chartWidth
        }
    }

    static func measure(_ spec: MenuBarItemSpec) -> CGFloat {
        guard let last = layout(of: spec).last else { return 0 }
        return last.x + last.width
    }

    /// The parts of an item with their left edge and width, in points from the left edge of the image.
    /// A part with a transparent margin on its left (`inkInset`) is moved left by it, so the gap
    /// between parts is a gap between ink.
    private static func layout(of spec: MenuBarItemSpec) -> [(part: Part, x: CGFloat, width: CGFloat)] {
        var cursor: CGFloat = 0
        var placed: [(part: Part, x: CGFloat, width: CGFloat)] = []
        for part in parts(of: spec) {
            let partWidth = width(of: part, spec: spec)
            let x = cursor - (placed.isEmpty ? 0 : inkInset(of: part, spec: spec))
            placed.append((part, x, partWidth))
            cursor = x + partWidth + gap
        }
        return placed
    }

    /// The visible gap between the last ink of a text column and the first ink of the part beside it.
    static let visibleGap = gap

    /// The transparent margin on the left of a part, in points: its first ink is that far from its box.
    private static func inkInset(of part: Part, spec: MenuBarItemSpec) -> CGFloat {
        switch part {
        case .glyph: return glyphInkInset(spec.glyph)
        case .ring: return ringInkInset
        default: return 0
        }
    }

    /// The ring is a 2 pt stroke of radius 6 around the center of its 16 pt box.
    static let ringInkInset: CGFloat = 1

    /// Alpha from which a pixel counts as ink when the art is measured.
    private static let inkAlpha = 64

    /// The left margin of each glyph, measured once on a 4x rendering of the art itself (to a quarter
    /// point), so it follows the drawing and not a table.
    private static let glyphInkInsets: [MenuBarItemSpec.Glyph: CGFloat] = {
        var insets: [MenuBarItemSpec.Glyph: CGFloat] = [:]
        let scale = 4
        for glyph in MenuBarItemSpec.Glyph.allCases {
            insets[glyph] = 0
            guard let space = CGColorSpace(name: CGColorSpace.sRGB),
                  let context = CGContext(data: nil, width: 16 * scale, height: Int(height) * scale, bitsPerComponent: 8, bytesPerRow: 0, space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue),
                  let base = context.data
            else { continue }
            context.scaleBy(x: CGFloat(scale), y: CGFloat(scale))
            context.setShouldAntialias(true)
            drawGlyph(glyph, color: CGColor(srgbRed: 0, green: 0, blue: 0, alpha: 1), x: 0, in: context)
            let bytes = base.assumingMemoryBound(to: UInt8.self)
            let rowBytes = context.bytesPerRow
            var first = context.width
            for row in 0..<context.height {
                for column in 0..<first where Int(bytes[row * rowBytes + column * 4 + 3]) >= inkAlpha {
                    first = column
                    break
                }
            }
            insets[glyph] = first == context.width ? 0 : CGFloat(first) / CGFloat(scale)
        }
        return insets
    }()

    /// The transparent margin on the left of the art of `glyph` in its 16 pt box.
    static func glyphInkInset(_ glyph: MenuBarItemSpec.Glyph) -> CGFloat {
        glyphInkInsets[glyph] ?? 0
    }

    /// The column that holds the value text of an item: its left edge and width in points from the left
    /// edge of the image, and whether it is a side value (13 pt) or a stack value (11 pt).
    static func valueColumn(of spec: MenuBarItemSpec) -> (x: CGFloat, width: CGFloat, side: Bool)? {
        for placed in layout(of: spec) {
            switch placed.part {
            case .stack: return (placed.x, placed.width, false)
            case .fusedStack: return (placed.x + fusedArrowRoom, placed.width - fusedArrowRoom, false)
            case .valueOnly: return (placed.x, placed.width, true)
            case .arrowValue: return (placed.x + valueArrowSize + 3, placed.width - valueArrowSize - 3, true)
            default: continue
            }
        }
        return nil
    }

    /// The left edge and the width of the chart of an item, in points from the left edge of the image, and
    /// the gap between the end of its value column and the chart. Nil when the item has no chart.
    static func chartFrame(of spec: MenuBarItemSpec) -> (x: CGFloat, width: CGFloat, gap: CGFloat)? {
        guard let chart = layout(of: spec).first(where: { $0.part == .chart || $0.part == .mirroredChart }),
              let column = valueColumn(of: spec)
        else { return nil }
        return (chart.x, chart.width, chart.x - (column.x + column.width))
    }

    // MARK: Fonts and text

    private static let labelFont = NSFont.systemFont(ofSize: 8, weight: .bold)
    /// The size of the value in a stack and beside a glyph or an arrow, in points.
    static let stackValueSize: CGFloat = 11
    static let sideValueSize: CGFloat = 13
    /// A value never shrinks below this share of its size; beyond it the text is clipped.
    static let minimumValueScale: CGFloat = 0.7
    private static let stackValueFont = valueFont(size: stackValueSize, side: false)
    private static let sideValueFont = valueFont(size: sideValueSize, side: true)
    /// The font of the fused item's values. Made once: it is used on every draw of that item.
    private static let fusedValueFont = valueFont(size: fusedValueSize, side: false)

    private static func valueFont(size: CGFloat, side: Bool) -> NSFont {
        NSFont.monospacedDigitSystemFont(ofSize: size, weight: side ? .medium : .semibold)
    }

    private static func attributed(_ text: String, font: NSFont, color: CGColor?, kern: CGFloat = 0) -> NSAttributedString {
        var attributes: [NSAttributedString.Key: Any] = [.font: font, .kern: kern]
        if let color, let ns = NSColor(cgColor: color) { attributes[.foregroundColor] = ns }
        return NSAttributedString(string: text, attributes: attributes)
    }

    /// The measurements of the texts so far, by text and font: the advance width and the right edge of the ink. The renderer
    /// measures the same few texts on every draw, so each text is measured once. The cache is emptied when it holds
    /// `measureCacheLimit` entries, so it stays small. A font is identified by its name and size: the value fonts are monospaced
    /// system fonts, and the label line uses its own kerning.
    private static let measureCacheLimit = 128
    private struct MeasureKey: Hashable {
        var text: String
        var fontName: String
        var pointSize: CGFloat
        var kern: CGFloat
    }
    private struct Measurement {
        /// The advance width of the text.
        var width: CGFloat
        /// The right edge of the ink of the text, in points from its origin. Nil when the text has no ink.
        var inkMaxX: CGFloat?
    }
    private static var measureCache: [MeasureKey: Measurement] = [:]
    /// The texts measured, that is the requests that missed the cache, since the process started (for tests).
    private(set) static var measurementMisses = 0

    /// The measurement of `text` in `font` with `kern`, from the cache when it was measured before.
    private static func measurement(_ text: String, font: NSFont, kern: CGFloat = 0) -> Measurement {
        let key = MeasureKey(text: text, fontName: font.fontName, pointSize: font.pointSize, kern: kern)
        if let known = measureCache[key] { return known }
        measurementMisses += 1
        if measureCache.count >= measureCacheLimit { measureCache.removeAll(keepingCapacity: true) }
        let line = attributed(text, font: font, color: nil, kern: kern)
        let bounds = CTLineGetImageBounds(CTLineCreateWithAttributedString(line), nil)
        let measured = Measurement(width: line.size().width, inkMaxX: bounds.isNull || bounds.isEmpty ? nil : bounds.maxX)
        measureCache[key] = measured
        return measured
    }

    /// The advance width of `text` in `font` with `kern`, from the cache when it was measured before.
    private static func measuredWidth(_ text: String, font: NSFont, kern: CGFloat = 0) -> CGFloat {
        measurement(text, font: font, kern: kern).width
    }

    /// The right edge of the ink of `text` in `font` with `kern`, in points from its origin, from the cache when it was measured
    /// before. `fallback` when the text has no ink.
    static func inkMaxX(_ text: String, font: NSFont, kern: CGFloat = 0, fallback: CGFloat) -> CGFloat {
        measurement(text, font: font, kern: kern).inkMaxX ?? fallback
    }

    /// The width of the column of a stacked item: the wider of the label line and the room reserved
    /// for the value.
    static func stackColumnWidth(_ spec: MenuBarItemSpec) -> CGFloat {
        max(labelWidth(spec), reservedValueWidth(unit: spec.unit, side: false))
    }

    // MARK: Reserved value width

    /// The texts that set the room of the value column: the widest ordinary reading of any unit. The room
    /// is the same for every unit, so a network item has the text column of a percent item. A rate is
    /// the compact tray text with its letter (`999M`: at most 3 digits and a letter, from the core's
    /// `net_tray`), in upper case and in lower case (`999k`, `999m`, `999g`, `999t`); its room is its digits
    /// and the unit slot (`valueTextWidth`). A text wider than the room (`1000%`) is drawn in a smaller font.
    private static func referenceTexts(_ unit: MenuBarItemSpec.ValueUnit) -> [String] {
        ["100%", "100°", "999K", "999M", "999G", "999k", "999m", "999g", "999t"]
    }

    /// Width of the room of the value column, in a stack (11 pt) or beside a glyph or the arrow (13 pt).
    /// The same for every unit. Measured once.
    static func reservedValueWidth(unit: MenuBarItemSpec.ValueUnit, side: Bool) -> CGFloat {
        (side ? sideReservedWidths : stackReservedWidths)[unit] ?? 0
    }

    private static let stackReservedWidths = reservedWidths(font: stackValueFont)
    private static let sideReservedWidths = reservedWidths(font: sideValueFont)

    private static func reservedWidths(font: NSFont) -> [MenuBarItemSpec.ValueUnit: CGFloat] {
        var widths: [MenuBarItemSpec.ValueUnit: CGFloat] = [:]
        for unit in MenuBarItemSpec.ValueUnit.allCases {
            let widest = referenceTexts(unit).map { valueTextWidth($0, font: font) }.max() ?? 0
            widths[unit] = ceil(widest)
        }
        return widths
    }

    /// Width of `text` in the font of a stack or of the side value, as a value column takes it (`valueTextWidth`).
    static func valueWidth(_ text: String, side: Bool) -> CGFloat {
        valueTextWidth(text, font: side ? sideValueFont : stackValueFont)
    }

    // MARK: Rate units in a fixed slot

    /// The unit letters of a compact rate: the kilo, mega, giga and tera prefixes, in lower case (bits) and upper case (bytes).
    private static let rateUnitLetters: Set<Character> = ["k", "m", "g", "t", "K", "M", "G"]

    /// Splits a compact rate text into its digits and its unit letter: `205k` gives `205` and `k`, and `—K` gives `—`
    /// and `K`. Nil for any other text, such as `100%`, `79°` or `12`.
    static func splitRateText(_ text: String) -> (number: String, letter: String)? {
        guard let letter = text.last, rateUnitLetters.contains(letter) else { return nil }
        let number = text.dropLast()
        guard let digit = number.last, (digit.isASCII && digit.isNumber) || digit == "—" else { return nil }
        return (String(number), String(letter))
    }

    /// A font for the unit slot cache: the name and the size identify the monospaced value fonts.
    private struct SlotKey: Hashable {
        var fontName: String
        var pointSize: CGFloat
    }
    private static var unitSlotCache: [SlotKey: CGFloat] = [:]

    /// The unit slot of a rate in `font`: the advance of the widest of `k m g t K M G`. The digits of a rate end where the
    /// slot starts, so the digits of the rates in a column end at the same x whatever their letter, and every letter fits
    /// in it. Measured once per font name and size.
    static func unitSlotWidth(font: NSFont) -> CGFloat {
        let key = SlotKey(fontName: font.fontName, pointSize: font.pointSize)
        if let known = unitSlotCache[key] { return known }
        let widest = rateUnitLetters.map { measuredWidth(String($0), font: font) }.max() ?? 0
        if unitSlotCache.count >= measureCacheLimit { unitSlotCache.removeAll(keepingCapacity: true) }
        unitSlotCache[key] = widest
        return widest
    }

    /// The width of `text` in `font` as a value column takes it: a rate is its digits and the unit slot after them, and any
    /// other text is its advance. The width of a rate does not depend on its letter, so the digits of the rates stacked in
    /// one column line up when they are drawn (`drawValue`).
    static func valueTextWidth(_ text: String, font: NSFont) -> CGFloat {
        guard let rate = splitRateText(text) else { return measuredWidth(text, font: font) }
        return measuredWidth(rate.number, font: font) + unitSlotWidth(font: font)
    }

    static func labelWidth(_ spec: MenuBarItemSpec) -> CGFloat {
        let text = labelTextWidth(spec)
        return spec.direction == nil ? text : text + 2 + labelArrowSize
    }

    /// The width of the letters of the label, without the arrow.
    private static func labelTextWidth(_ spec: MenuBarItemSpec) -> CGFloat {
        // The trailing kern of the last letter is not part of the visible width.
        measuredWidth(spec.label, font: labelFont, kern: 0.6) - 0.6
    }

    /// Draws `text` with its baseline at `baseline`, left edge at `x`.
    private static func drawText(_ text: NSAttributedString, x: CGFloat, baseline: CGFloat) {
        guard text.length > 0, let font = text.attribute(.font, at: 0, effectiveRange: nil) as? NSFont else { return }
        text.draw(at: NSPoint(x: x, y: baseline + font.descender))
    }

    /// Rounds `value` to a whole device pixel.
    private static func snap(_ value: CGFloat, _ scale: CGFloat) -> CGFloat {
        (value * scale).rounded() / scale
    }

    // MARK: Drawing

    private static func draw(spec: MenuBarItemSpec, palette: Palette, in context: CGContext, scale: CGFloat) {
        let unavailable = spec.look == .unavailable
        let valueColor: CGColor
        if unavailable {
            valueColor = palette.dim
        } else if spec.isColored, usesAccentValue(spec) {
            valueColor = palette.accent
        } else {
            valueColor = palette.ink
        }
        for (part, x, partWidth) in layout(of: spec) {
            switch part {
            case .stack:
                drawStack(spec, palette: palette, valueColor: valueColor, x: x, width: partWidth, in: context, scale: scale)
            case .fusedStack:
                drawFusedStack(spec, palette: palette, x: x, width: partWidth, in: context, scale: scale)
            case .glyph:
                drawGlyph(spec.glyph, color: unavailable ? palette.dim : palette.ink, x: x, in: context)
            case .ring:
                drawRing(spec, palette: palette, x: x, in: context)
            case .valueOnly:
                drawCenteredValue(spec.value, color: valueColor, x: x, width: partWidth, in: context, scale: scale)
            case .arrowValue:
                let color = unavailable ? palette.dim : palette.ink
                drawArrow(up: spec.direction == .up, size: valueArrowSize, x: x, baseline: snap((height - valueArrowSize) / 2, scale), color: color, in: context)
                drawCenteredValue(spec.value, color: valueColor, x: x + valueArrowSize + 3, width: partWidth - valueArrowSize - 3, in: context, scale: scale)
            case .chart:
                drawChart(spec, palette: palette, x: x, in: context, scale: scale)
            case .mirroredChart:
                drawMirroredChart(spec, palette: palette, x: x, in: context, scale: scale)
            }
        }
    }

    /// The items without a fill that shows the level: the value text carries the state color. The mirrored
    /// chart shows rates, not the level, so the value of a disk carries it.
    private static func usesAccentValue(_ spec: MenuBarItemSpec) -> Bool {
        switch spec.style {
        case .glyph, .text: return true
        case .chart: return spec.chart == .mirrored && !spec.fused
        default: return false
        }
    }

    /// The ink right edge of an arrow of `size` drawn by `drawArrow`, in points from its `x`: the end of
    /// the head's 1 pt stroke has a butt cap on a 45 degree line, which reaches 0.5 / sqrt(2) beyond `size`.
    private static func arrowInkMaxX(size: CGFloat) -> CGFloat {
        size + 0.5 / 2.0.squareRoot()
    }

    /// The right edge of the ink of the label line (the letters, and the arrow of a network label after
    /// them), in points from the left edge of the label line.
    private static func labelInkMaxX(_ spec: MenuBarItemSpec) -> CGFloat {
        if spec.direction != nil { return labelTextWidth(spec) + 2 + arrowInkMaxX(size: labelArrowSize) }
        return inkMaxX(spec.label, font: labelFont, kern: 0.6, fallback: labelTextWidth(spec))
    }

    /// The label line over the value line, both right-aligned by their ink in the reserved column (the
    /// arrow of a network label follows the letters and ends the line).
    private static func drawStack(_ spec: MenuBarItemSpec, palette: Palette, valueColor: CGColor, x: CGFloat, width: CGFloat, in context: CGContext, scale: CGFloat) {
        let valueBaseline = snap(1.5, scale)
        let labelBaseline = snap(valueBaseline + stackValueFont.capHeight + 2, scale)
        drawValue(spec.value, side: false, color: valueColor, x: x, width: width, baseline: { _ in valueBaseline }, in: context)
        // The label ends where the value ends: its last ink (the last letter, or the arrow of a network
        // label) is on the right edge of the column. It is dimmer than the value.
        let labelColor = spec.look == .unavailable ? palette.labelDim : palette.label
        let labelX = x + width - labelInkMaxX(spec)
        drawText(attributed(spec.label, font: labelFont, color: labelColor, kern: 0.6), x: labelX, baseline: labelBaseline)
        if let direction = spec.direction {
            drawArrow(up: direction == .up, size: labelArrowSize, x: labelX + labelTextWidth(spec) + 2, baseline: snap(labelBaseline, scale), color: labelColor, in: context)
        }
    }

    /// The two lines of the fused network item: the upload on the first line and the download on the second,
    /// an arrow at the left of each and each value right-aligned by its ink at the end of the standard value
    /// column. A line of an unavailable item is dim, with a dash.
    private static func drawFusedStack(_ spec: MenuBarItemSpec, palette: Palette, x: CGFloat, width: CGFloat, in context: CGContext, scale: CGFloat) {
        let font = fusedValueFont
        let color = spec.look == .unavailable ? palette.dim : palette.ink
        let lowerBaseline = snap(1, scale)
        let upperBaseline = snap(lowerBaseline + font.capHeight + 1.5, scale)
        let column = x + fusedArrowRoom
        let columnWidth = width - fusedArrowRoom
        for (up, text, baseline) in [(true, spec.value, upperBaseline), (false, spec.secondValue, lowerBaseline)] {
            drawArrow(up: up, size: fusedArrowSize, x: x, baseline: snap(baseline + (font.capHeight - fusedArrowSize) / 2, scale), color: color, in: context)
            drawValue(text, side: false, color: color, x: column, width: columnWidth, baseline: { _ in baseline }, size: fusedValueSize, in: context)
        }
    }

    /// How a value text is drawn in its column.
    struct ValueFit {
        /// The font that draws the text (the base font when the text fits).
        var font: NSFont
        /// The width of the text in `font`, as `valueTextWidth` measures it (a rate counts its unit slot).
        var textWidth: CGFloat
        /// True when the text is wider than the column even at the smallest size: it is then drawn from
        /// the left edge and clipped at the right edge.
        var clipped: Bool
        var fontSize: CGFloat { font.pointSize }
    }

    /// The one fit function of every value text. Returns the base font when `text` fits in `width`;
    /// otherwise the largest size, not below `minimumValueScale` of the base, at which it fits. The
    /// scale is uniform, so the glyph proportions hold. The width is `valueTextWidth`, so a rate fits with its unit slot.
    static func fitValue(_ text: String, side: Bool, width: CGFloat, size: CGFloat? = nil) -> ValueFit {
        // The fused size and the two base fonts are made once; any other size is made here.
        let base = size.map { $0 == fusedValueSize && !side ? fusedValueFont : valueFont(size: $0, side: side) } ?? (side ? sideValueFont : stackValueFont)
        func measured(_ font: NSFont) -> CGFloat { valueTextWidth(text, font: font) }
        let natural = measured(base)
        guard natural > width, natural > 0 else { return ValueFit(font: base, textWidth: natural, clipped: false) }
        let floorSize = base.pointSize * minimumValueScale
        var size = max(floorSize, base.pointSize * width / natural)
        var font = valueFont(size: size, side: side)
        var textWidth = measured(font)
        // The advance is not exactly linear in the size, so step down until the text fits.
        while textWidth > width, size > floorSize {
            size = max(floorSize, size * 0.98)
            font = valueFont(size: size, side: side)
            textWidth = measured(font)
        }
        return ValueFit(font: font, textWidth: textWidth, clipped: textWidth > width)
    }

    /// The font size and the horizontal bounds (in points from the left edge of the image) that the
    /// value of `spec` is drawn with. The drawing uses the same fit. For a rate, `minX` is the start of its digits
    /// (its width is the digits and the unit slot), and `maxX` is the right edge of the column, the ink edge of its unit letter.
    static func valueFit(of spec: MenuBarItemSpec) -> (fontSize: CGFloat, baseSize: CGFloat, minX: CGFloat, maxX: CGFloat, clipped: Bool)? {
        guard let column = valueColumn(of: spec) else { return nil }
        let fit = fitValue(spec.value, side: column.side, width: column.width)
        let baseSize = column.side ? sideValueSize : stackValueSize
        if fit.clipped { return (fit.fontSize, baseSize, column.x, column.x + column.width, true) }
        return (fit.fontSize, baseSize, column.x + column.width - fit.textWidth, column.x + column.width, false)
    }

    /// Draws `text` against the right edge of the column `x ..< x + width`, in the font that
    /// `fitValue` chose, with its baseline at `baseline(font)`. A rate is drawn in two parts: its digits end where
    /// the unit slot starts (the widest letter, `unitSlotWidth`), so the digits of rates stacked in one column line up
    /// whatever their letter, and its unit letter is right-aligned by its ink at the right edge of the column, as the
    /// whole text of any other value is. A text that does not fit even at the smallest size is drawn from the left
    /// edge and clipped, so it never overflows into the next part nor changes the width of the item.
    private static func drawValue(_ text: String, side: Bool, color: CGColor, x: CGFloat, width: CGFloat, baseline: (NSFont) -> CGFloat, size: CGFloat? = nil, in context: CGContext) {
        let fit = fitValue(text, side: side, width: width, size: size)
        let lineBaseline = baseline(fit.font)
        if fit.clipped {
            let attributedText = attributed(text, font: fit.font, color: color)
            context.saveGState()
            context.clip(to: CGRect(x: x, y: 0, width: width, height: height))
            drawText(attributedText, x: x, baseline: lineBaseline)
            context.restoreGState()
        } else if let rate = splitRateText(text) {
            // The digits end where the unit slot starts, so every rate has its digits at the same x. The letter is
            // right-aligned by its ink at the right edge of the column, so the ink of the rate ends there as it does for
            // any value; the gap between the digits and the letter varies with the width of the letter. Both parts share
            // the font, the color and the baseline.
            let slotStart = x + width - unitSlotWidth(font: fit.font)
            drawText(attributed(rate.number, font: fit.font, color: color), x: slotStart - measuredWidth(rate.number, font: fit.font), baseline: lineBaseline)
            let letterWidth = measuredWidth(rate.letter, font: fit.font)
            drawText(attributed(rate.letter, font: fit.font, color: color), x: x + width - inkMaxX(rate.letter, font: fit.font, fallback: letterWidth), baseline: lineBaseline)
        } else {
            // Right-aligned by ink, so the visible gap to the part on the right does not depend on the
            // side bearing of the last character (`%`, `°`, `K`, a digit).
            let attributedText = attributed(text, font: fit.font, color: color)
            drawText(attributedText, x: x + width - inkMaxX(text, font: fit.font, fallback: fit.textWidth), baseline: lineBaseline)
        }
    }

    /// Draws a one-line value centered on the 18 pt height, right-aligned in its column.
    private static func drawCenteredValue(_ text: String, color: CGColor, x: CGFloat, width: CGFloat, in context: CGContext, scale: CGFloat) {
        drawValue(text, side: true, color: color, x: x, width: width, baseline: { snap((height - $0.capHeight) / 2, scale) }, in: context)
    }

    /// A square arrow made of a 1 pt shaft and a head, drawn with lines, not with a font glyph.
    private static func drawArrow(up: Bool, size: CGFloat, x: CGFloat, baseline: CGFloat, color: CGColor, in context: CGContext) {
        context.saveGState()
        context.setStrokeColor(color)
        context.setLineWidth(1)
        context.setLineCap(.butt)
        context.setLineJoin(.miter)
        let mid = x + size / 2
        let path = CGMutablePath()
        if up {
            path.move(to: CGPoint(x: mid, y: baseline))
            path.addLine(to: CGPoint(x: mid, y: baseline + size))
            path.move(to: CGPoint(x: x, y: baseline + size / 2))
            path.addLine(to: CGPoint(x: mid, y: baseline + size))
            path.addLine(to: CGPoint(x: x + size, y: baseline + size / 2))
        } else {
            path.move(to: CGPoint(x: mid, y: baseline + size))
            path.addLine(to: CGPoint(x: mid, y: baseline))
            path.move(to: CGPoint(x: x, y: baseline + size / 2))
            path.addLine(to: CGPoint(x: mid, y: baseline))
            path.addLine(to: CGPoint(x: x + size, y: baseline + size / 2))
        }
        context.addPath(path)
        context.strokePath()
        context.restoreGState()
    }

    private static func drawRing(_ spec: MenuBarItemSpec, palette: Palette, x: CGFloat, in context: CGContext) {
        let center = CGPoint(x: x + 8, y: height / 2)
        context.saveGState()
        context.setLineWidth(2)
        context.setLineCap(.butt)
        context.setStrokeColor(palette.track)
        context.addArc(center: center, radius: 6, startAngle: 0, endAngle: .pi * 2, clockwise: false)
        context.strokePath()
        let fraction = CGFloat(spec.level) / 64
        if spec.look != .unavailable, fraction > 0 {
            context.setStrokeColor(palette.accent)
            // From 12 o'clock, clockwise.
            context.addArc(center: center, radius: 6, startAngle: .pi / 2, endAngle: .pi / 2 - .pi * 2 * fraction, clockwise: true)
            context.strokePath()
        }
        context.restoreGState()
    }

    /// The box of the chart at `x`: the same size for every chart.
    private static func chartBox(x: CGFloat) -> CGRect {
        CGRect(x: x, y: 1, width: chartWidth, height: chartHeight)
    }

    private static func drawChart(_ spec: MenuBarItemSpec, palette: Palette, x: CGFloat, in context: CGContext, scale: CGFloat) {
        let box = chartBox(x: x)
        let rounded = CGPath(roundedRect: box, cornerWidth: 2, cornerHeight: 2, transform: nil)
        context.saveGState()
        context.addPath(rounded)
        context.setFillColor(palette.track)
        context.fillPath()
        if spec.look != .unavailable {
            context.addPath(rounded)
            context.clip()
            let path = CGMutablePath()
            path.move(to: CGPoint(x: box.minX, y: box.minY))
            // Every point sits on a whole device pixel (x and height), like the mirrored chart, so the fine samples stay sharp.
            let intervals = CGFloat(max(1, spec.columns.count - 1))
            for (index, column) in spec.columns.enumerated() {
                let top = box.minY + max(1, snap(CGFloat(column) / 64 * (box.height - 2), scale))
                path.addLine(to: CGPoint(x: snap(box.minX + box.width * CGFloat(index) / intervals, scale), y: top))
            }
            path.addLine(to: CGPoint(x: box.maxX, y: box.minY))
            path.closeSubpath()
            context.addPath(path)
            context.setFillColor(palette.accent)
            context.fillPath()
        }
        context.restoreGState()
    }

    /// The height of one half of the mirrored chart, from the axis to the end of the box less a margin.
    private static let mirroredHalf: CGFloat = 7
    /// The thickness of the central axis.
    private static let axisThickness: CGFloat = 1

    /// The mirrored chart: the track box, a central axis and two areas of the recent history, the first
    /// series above the axis in ink and the second below it in the dim ink (so they differ by their side of the axis
    /// and by their tone). A series without samples, or with all zeros, is flat: the axis alone. An unavailable item
    /// shows the track only.
    private static func drawMirroredChart(_ spec: MenuBarItemSpec, palette: Palette, x: CGFloat, in context: CGContext, scale: CGFloat) {
        let box = chartBox(x: x)
        let rounded = CGPath(roundedRect: box, cornerWidth: 2, cornerHeight: 2, transform: nil)
        context.saveGState()
        context.addPath(rounded)
        context.setFillColor(palette.track)
        context.fillPath()
        guard spec.look != .unavailable else {
            context.restoreGState()
            return
        }
        context.addPath(rounded)
        context.clip()
        let axis = box.midY
        let top = axis + axisThickness / 2
        let bottom = axis - axisThickness / 2
        // Every point sits on a whole device pixel (x and height), so the fine samples keep sharp edges at 1x and 2x.
        func fill(_ samples: [UInt8], upward: Bool, color: CGColor) {
            guard samples.contains(where: { $0 > 0 }) else { return }
            let edge = upward ? top : bottom
            let sign: CGFloat = upward ? 1 : -1
            let path = CGMutablePath()
            path.move(to: CGPoint(x: box.minX, y: edge))
            let intervals = max(1, samples.count - 1)
            for (index, sample) in samples.enumerated() {
                let amount = sample == 0 ? 0 : max(1 / scale, snap(CGFloat(sample) / 64 * mirroredHalf, scale))
                let px = snap(box.minX + box.width * CGFloat(index) / CGFloat(intervals), scale)
                path.addLine(to: CGPoint(x: px, y: edge + sign * amount))
            }
            path.addLine(to: CGPoint(x: box.maxX, y: edge))
            path.closeSubpath()
            context.addPath(path)
            context.setFillColor(color)
            context.fillPath()
        }
        fill(spec.above, upward: true, color: palette.ink)
        fill(spec.below, upward: false, color: palette.dim)
        context.setFillColor(palette.dim)
        context.fill(CGRect(x: box.minX, y: bottom, width: box.width, height: axisThickness))
        context.restoreGState()
    }

    // MARK: Glyphs

    /// The graphics card glyph, the one drawing of it (the design package has no card: its gpu.svg
    /// reads as a camera). A card seen from its broad side, in the 16 x 16 grid with y down and 1 pt
    /// strokes on half-pixel coordinates: the metal bracket on the left edge, the board outline, a
    /// small chip and a fan (a ring around a four-blade pinwheel), and the row of PCIe contacts on the
    /// bottom edge. Every edge falls on the pixel grid at 1x and 2x. Draws with the stroke and fill
    /// color of `context`.
    static func drawGraphicsCard(in context: CGContext) {
        context.setLineWidth(1)
        context.setLineCap(.butt)
        context.setLineJoin(.miter)
        // Bracket: a plate with a foot.
        context.fill(CGRect(x: 1, y: 2, width: 1, height: 12))
        context.fill(CGRect(x: 0, y: 13, width: 2, height: 1))
        // Board.
        context.stroke(CGRect(x: 3.5, y: 3.5, width: 11, height: 9))
        // Chip.
        context.fill(CGRect(x: 5, y: 6, width: 1, height: 4))
        // Fan: a ring of radius 2.5 on an integer center, so its extremes fall on pixel edges, around a
        // 2 x 2 hub with four one-pixel blades in a pinwheel.
        context.strokeEllipse(in: CGRect(x: 7.5, y: 5.5, width: 5, height: 5))
        context.fill(CGRect(x: 9, y: 7, width: 2, height: 2))
        context.fill(CGRect(x: 9, y: 6, width: 1, height: 1))
        context.fill(CGRect(x: 11, y: 7, width: 1, height: 1))
        context.fill(CGRect(x: 10, y: 9, width: 1, height: 1))
        context.fill(CGRect(x: 8, y: 8, width: 1, height: 1))
        // PCIe contacts.
        for pin in [CGFloat(5.5), 7.5, 9.5, 11.5, 13.5] {
            context.move(to: CGPoint(x: pin, y: 13))
            context.addLine(to: CGPoint(x: pin, y: 15))
        }
        context.strokePath()
    }

    /// The glyphs of the design package, in its 16 x 16 grid with 1 pt strokes on half-pixel
    /// coordinates. The grid has y down, so the context is flipped for the glyph.
    private static func drawGlyph(_ glyph: MenuBarItemSpec.Glyph, color: CGColor, x: CGFloat, in context: CGContext) {
        context.saveGState()
        context.translateBy(x: x, y: 1 + 16)
        context.scaleBy(x: 1, y: -1)
        context.setStrokeColor(color)
        context.setFillColor(color)
        context.setLineWidth(1)
        context.setLineCap(.butt)
        context.setLineJoin(.miter)

        func line(_ points: [(CGFloat, CGFloat)]) {
            context.move(to: CGPoint(x: points[0].0, y: points[0].1))
            for point in points.dropFirst() { context.addLine(to: CGPoint(x: point.0, y: point.1)) }
            context.strokePath()
        }
        func outline(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat) {
            context.stroke(CGRect(x: x, y: y, width: w, height: h))
        }
        func block(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat) {
            context.fill(CGRect(x: x, y: y, width: w, height: h))
        }

        switch glyph {
        case .cpu:
            outline(3.5, 3.5, 9, 9)
            block(6, 6, 4, 4)
            for pin in [CGFloat(6.5), 9.5] {
                line([(pin, 1), (pin, 3)])
                line([(pin, 13), (pin, 15)])
                line([(1, pin), (3, pin)])
                line([(13, pin), (15, pin)])
            }
        case .gpu:
            drawGraphicsCard(in: context)
        case .memory:
            outline(1.5, 3.5, 13, 7)
            for left in [CGFloat(3), 7, 11] { block(left, 5, 2, 3) }
            for pin in [CGFloat(3.5), 6.5, 9.5, 12.5] { line([(pin, 10.5), (pin, 13.5)]) }
        case .disk:
            outline(1.5, 4.5, 13, 7)
            line([(3.5, 8.5), (8.5, 8.5)])
            block(11, 8, 2, 1)
        case .network:
            line([(5.5, 14.5), (5.5, 2.5)])
            line([(2.5, 5.5), (5.5, 2.5), (8.5, 5.5)])
            line([(10.5, 1.5), (10.5, 13.5)])
            line([(7.5, 10.5), (10.5, 13.5), (13.5, 10.5)])
        case .sensors:
            // The tube: a stem with a round top, and a round bulb.
            let bulb = CGPoint(x: 8, y: 8.6 + (3.5 * 3.5 - 1.5 * 1.5).squareRoot())
            let bulbAngle = atan2(8.6 - bulb.y, 1.5)
            context.move(to: CGPoint(x: 6.5, y: 8.6))
            context.addLine(to: CGPoint(x: 6.5, y: 3))
            context.addArc(center: CGPoint(x: 8, y: 3), radius: 1.5, startAngle: .pi, endAngle: .pi * 2, clockwise: false)
            context.addLine(to: CGPoint(x: 9.5, y: 8.6))
            context.addArc(center: bulb, radius: 3.5, startAngle: bulbAngle, endAngle: .pi - bulbAngle, clockwise: false)
            context.closePath()
            context.strokePath()
            context.fillEllipse(in: CGRect(x: 6.5, y: 10, width: 3, height: 3))
            line([(8, 5), (8, 11)])
        }
        context.restoreGState()
    }
}
