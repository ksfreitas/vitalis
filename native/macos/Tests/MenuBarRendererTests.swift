import XCTest
import AppKit

/// Golden-image tests of the menu bar renderer (T129).
///
/// Each golden is a contact sheet: one row per indicator style, two items per row (a 2-digit and a
/// 3-digit value), on the menu bar color of the theme. Every item is drawn in the `tray-ink` of the
/// theme, as the renderer draws it; no image is a template. Rewrite the goldens with `UPDATE_GOLDEN=1` (through
/// `tools/tests/test-menubar-renderer.sh`), then look at them before committing.
final class MenuBarRendererTests: XCTestCase {
    // MARK: Fixtures

    private struct Row {
        let name: String
        let indicator: String
        let label: String
        let module: String
        let style: String
        let unit: ReadingUnit
        /// The two values of the row: tray text, long text, level and columns.
        let small: (tray: String, long: String, level: Float, columns: [Float])
        let large: (tray: String, long: String, level: Float, columns: [Float])
        /// True for the fused network item (upload and download in one).
        var fused = false
    }

    private static let percentSmall: (tray: String, long: String, level: Float, columns: [Float]) = ("53", "53%", 0.53, [0.2, 0.35, 0.3, 0.6, 0.53])
    private static let percentLarge: (tray: String, long: String, level: Float, columns: [Float]) = ("100", "100%", 1.0, [0.9, 1.0, 0.7, 1.0, 1.0])

    private static let rows: [Row] = {
        func percent(_ name: String, _ indicator: String, _ label: String, _ module: String, _ style: String) -> Row {
            Row(name: name, indicator: indicator, label: label, module: module, style: style, unit: .percent, small: percentSmall, large: percentLarge)
        }
        func net(_ name: String, _ indicator: String, _ label: String, _ style: String) -> Row {
            Row(
                name: name, indicator: indicator, label: label, module: "net", style: style, unit: .bytesPerSecond,
                small: ("25", "25 KiB/s", 0.14, [0.1, 0.4, 0.2, 1.0, 0.14]),
                large: ("181", "181 KiB/s", 1.0, [1.0, 0.5, 0.8, 0.2, 1.0])
            )
        }
        func temperature(_ name: String, _ style: String) -> Row {
            Row(
                name: name, indicator: "tmp", label: "TMP", module: "tmp", style: style, unit: .celsius,
                small: ("67", "67°", 0.59, [0.5, 0.52, 0.55, 0.6, 0.59]), large: ("100", "100°", 1.0, [0.9, 0.95, 1.0, 1.0, 1.0])
            )
        }
        var fusedNet = net("net-fused", "net.up", "UP", "chart")
        fusedNet.fused = true
        var fusedText = net("net-fused-text", "net.up", "UP", "text")
        fusedText.fused = true
        return [
            percent("cpu-chart", "cpu", "CPU", "cpu", "chart"),
            percent("cpu-ring", "cpu", "CPU", "cpu", "ring"),
            percent("cpu-glyph", "cpu", "CPU", "cpu", "glyph"),
            percent("cpu-text", "cpu", "CPU", "cpu", "text"),
            percent("gpu-chart", "gpu", "GPU", "gpu", "chart"),
            percent("gpu-ring", "gpu", "GPU", "gpu", "ring"),
            percent("gpu-glyph", "gpu", "GPU", "gpu", "glyph"),
            percent("mem-chart", "mem", "MEM", "mem", "chart"),
            percent("mem-ring", "mem", "MEM", "mem", "ring"),
            percent("mem-glyph", "mem", "MEM", "mem", "glyph"),
            percent("mem-text", "mem", "MEM", "mem", "text"),
            percent("disk-chart", "disk:0", "SSD", "disk", "chart"),
            percent("disk-ring", "disk:0", "SSD", "disk", "ring"),
            percent("disk-glyph", "disk:0", "SSD", "disk", "glyph"),
            percent("disk-text", "disk:0", "SSD", "disk", "text"),
            net("net-down-chart", "net.down", "DN", "chart"),
            net("net-down-text", "net.down", "DN", "text"),
            net("net-up-chart", "net.up", "UP", "chart"),
            net("net-up-text", "net.up", "UP", "text"),
            net("net-down-glyph", "net.down", "DN", "glyph"),
            fusedNet,
            fusedText,
            temperature("tmp-chart", "chart"),
            temperature("tmp-ring", "ring"),
            temperature("tmp-glyph", "glyph"),
            temperature("tmp-text", "text"),
        ]
    }()

    private func slot(_ row: Row, alertColor: Bool = true) -> LayoutSlot {
        LayoutSlot(slot: 0, indicator: row.indicator, label: row.label, style: row.style, module: row.module, gpuSlot: nil, alertColor: alertColor)
    }

    private func reading(_ row: Row, large: Bool, state: ReadingState) -> Reading? {
        let values = large ? row.large : row.small
        if state == .unavailable {
            return Reading(slot: 0, state: .unavailable, unit: row.unit, changed: true, unitLetter: nil, reasonCode: 2, value: .nan, level: 0, columns: [0, 0, 0, 0, 0], trayText: "", longText: "")
        }
        // A rate carries its unit letter, as the core sends it: the bar draws `25K`, the panels `25 KiB/s`.
        return Reading(slot: 0, state: state, unit: row.unit, changed: true, unitLetter: row.unit == .bytesPerSecond ? "K" : nil, reasonCode: 0, value: 0, level: values.level, columns: values.columns, trayText: values.tray, longText: values.long)
    }

    /// A repeatable series of `count` points in 0...1 (two waves).
    private static func wave(_ count: Int, _ base: Float, _ amplitude: Float, _ phase: Float) -> [Float] {
        (0..<count).map { min(max(base + amplitude * 0.5 * sin(Float($0) * 0.55 + phase) + amplitude * 0.3 * sin(Float($0) * 1.9 + phase * 2), 0), 1) }
    }

    private static let io = MenuBarDiskIO(
        read: wave(MenuBarItemSpec.chartSamples, 0.35, 0.9, 0.2),
        write: wave(MenuBarItemSpec.chartSamples, 0.2, 0.6, 2.4)
    )

    /// The words the shell injects for the network indicators.
    private func networkName(_ indicator: String) -> String? {
        switch indicator {
        case "net.down": return "DWN"
        case "net.up": return "UPL"
        default: return nil
        }
    }

    private func spec(_ row: Row, large: Bool, state: ReadingState, alertColor: Bool = true) -> MenuBarItemSpec {
        if row.fused { return fusedSpec(large: large, state: state, alertColor: alertColor, style: row.style) }
        return MenuBarItemSpec(
            slot: slot(row, alertColor: alertColor), reading: reading(row, large: large, state: state),
            io: Self.io, networkName: networkName(row.indicator), levels: Self.levels(ending: large ? row.large.level : row.small.level)
        )
    }

    /// The fused network item: the upload (`25K`, `181K`) and the download (`3K`, `999M`) with their own history.
    private func fusedSpec(large: Bool, state: ReadingState, alertColor: Bool = true, style: String = "chart") -> MenuBarItemSpec {
        func rate(_ slotNumber: Int, tray: String, letter: Character, columns: [Float]) -> Reading {
            if state == .unavailable {
                return Reading(slot: slotNumber, state: .unavailable, unit: .bytesPerSecond, changed: true, unitLetter: nil, reasonCode: 2, value: .nan, level: 0, columns: [0, 0, 0, 0, 0], trayText: "", longText: "")
            }
            return Reading(slot: slotNumber, state: state, unit: .bytesPerSecond, changed: true, unitLetter: letter, reasonCode: 0, value: 0, level: columns.last ?? 0, columns: columns, trayText: tray, longText: tray + " KiB/s")
        }
        func slot(_ number: Int, _ indicator: String, _ label: String) -> LayoutSlot {
            LayoutSlot(slot: number, indicator: indicator, label: label, style: style, module: "net", gpuSlot: nil, alertColor: alertColor)
        }
        let upload = rate(0, tray: large ? "181" : "25", letter: large ? "M" : "K", columns: [0, 0, 0, 0, 0])
        let download = rate(1, tray: large ? "999" : "3", letter: large ? "M" : "K", columns: [0, 0, 0, 0, 0])
        return MenuBarItemSpec(fused: FusedNetworkItem(upload: slot(0, "net.up", "UP"), uploadReading: upload, download: slot(1, "net.down", "DN"), downloadReading: download,
                                                       uploadSamples: Self.wave(MenuBarItemSpec.chartSamples, large ? 0.8 : 0.4, 0.4, 0.3), downloadSamples: Self.wave(MenuBarItemSpec.chartSamples, large ? 0.6 : 0.25, 0.3, 1.1)))
    }

    // MARK: Sheets

    private static let cellWidth = 130
    private static let rowHeight = 26

    /// Composes the sheet at `scale`.
    private func makeSheet(state: ReadingState, alertColor: Bool = true, dark: Bool, scale: Int) throws -> CGImage {
        let rows = Self.rows.map { row in
            [false, true].map { spec(row, large: $0, state: state, alertColor: alertColor) }
        }
        return try composeSheet(rows: rows, cellWidth: Self.cellWidth, dark: dark, scale: scale)
    }

    /// Draws one row of items per entry of `rows`, one cell each, on the menu bar color of the theme.
    private func composeSheet(rows: [[MenuBarItemSpec]], cellWidth: Int, dark: Bool, scale: Int) throws -> CGImage {
        let columns = rows.map(\.count).max() ?? 1
        let width = cellWidth * columns * scale
        let height = rows.count * Self.rowHeight * scale
        let space = try XCTUnwrap(CGColorSpace(name: CGColorSpace.sRGB))
        let context = try XCTUnwrap(CGContext(data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0, space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue))
        let theme = dark ? VitalisTokens.dark : VitalisTokens.light
        func color(_ rgba: VitalisTokens.Rgba) -> CGColor {
            CGColor(srgbRed: CGFloat(rgba.r) / 255, green: CGFloat(rgba.g) / 255, blue: CGFloat(rgba.b) / 255, alpha: CGFloat(rgba.a) / 255)
        }
        context.setFillColor(color(theme.taskbar))
        context.fill(CGRect(x: 0, y: 0, width: width, height: height))

        let renderer = MenuBarRenderer()
        for (rowIndex, items) in rows.enumerated() {
            for (column, item) in items.enumerated() {
                let image = renderer.image(for: item, dark: dark)
                // The items are drawn in the token ink already, so the sheet draws them as they are.
                XCTAssertFalse(image.isTemplate, "\(item.label): drawn in the ink of the theme, not as a template")
                let rep = try XCTUnwrap(image.representations.compactMap { $0 as? NSBitmapImageRep }.first { $0.pixelsHigh == Int(MenuBarDrawing.height) * scale })
                let cgImage = try XCTUnwrap(rep.cgImage)
                // Row 0 at the top. Items start 8 pt in, vertically centered in the row.
                let originX = (column * cellWidth + 8) * scale
                let originY = height - (rowIndex * Self.rowHeight + (Self.rowHeight - Int(MenuBarDrawing.height)) / 2 + Int(MenuBarDrawing.height)) * scale
                let rect = CGRect(x: originX, y: originY, width: cgImage.width, height: cgImage.height)
                context.draw(cgImage, in: rect)
            }
        }
        return try XCTUnwrap(context.makeImage())
    }

    // MARK: Golden comparison

    private static let goldenDirectory = URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("golden")
    private static let channelTolerance = 24
    /// The share of pixels that may differ by more than the channel tolerance (font rasterizer drift).
    private static let pixelShareTolerance = 0.002

    private func pngData(_ image: CGImage) throws -> Data {
        let rep = NSBitmapImageRep(cgImage: image)
        return try XCTUnwrap(rep.representation(using: .png, properties: [:]))
    }

    private func pixels(_ image: CGImage) throws -> [UInt8] {
        let space = try XCTUnwrap(CGColorSpace(name: CGColorSpace.sRGB))
        var bytes = [UInt8](repeating: 0, count: image.width * image.height * 4)
        let context = try XCTUnwrap(CGContext(data: &bytes, width: image.width, height: image.height, bitsPerComponent: 8, bytesPerRow: image.width * 4, space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue))
        context.draw(image, in: CGRect(x: 0, y: 0, width: image.width, height: image.height))
        return bytes
    }

    /// Attaches a table of measurements to the test report. The attachment is kept only when the test fails.
    private func attachReport(_ name: String, _ lines: [String]) {
        let attachment = XCTAttachment(string: lines.joined(separator: "\n"))
        attachment.name = name
        add(attachment)
    }

    private func assertGolden(_ image: CGImage, named name: String, scale: Int, rowNames: [String]? = nil, file: StaticString = #filePath, line: UInt = #line) throws {
        let url = Self.goldenDirectory.appendingPathComponent(name + ".png")
        let environment = ProcessInfo.processInfo.environment
        if environment["UPDATE_GOLDEN"] == "1" {
            // The goldens are rewritten on a developer machine only: a CI run that asks for it fails instead.
            guard environment["CI"] == nil else {
                XCTFail("UPDATE_GOLDEN is refused when CI is set: the golden \(name).png is not rewritten on CI.", file: file, line: line)
                return
            }
            try FileManager.default.createDirectory(at: Self.goldenDirectory, withIntermediateDirectories: true)
            try pngData(image).write(to: url)
            return
        }
        guard let data = try? Data(contentsOf: url), let source = CGImageSourceCreateWithData(data as CFData, nil),
              let golden = CGImageSourceCreateImageAtIndex(source, 0, nil)
        else {
            XCTFail("Missing golden \(name).png. Run tools/tests/test-menubar-renderer.sh with UPDATE_GOLDEN=1.", file: file, line: line)
            return
        }
        let actualDirectory = FileManager.default.temporaryDirectory.appendingPathComponent("vitalis-golden-actual")
        try? FileManager.default.createDirectory(at: actualDirectory, withIntermediateDirectories: true)
        try pngData(image).write(to: actualDirectory.appendingPathComponent(name + ".png"))

        guard golden.width == image.width, golden.height == image.height else {
            XCTFail("\(name): size \(image.width)x\(image.height) differs from the golden \(golden.width)x\(golden.height). Actual image: \(actualDirectory.path)", file: file, line: line)
            return
        }
        let actualPixels = try pixels(image)
        let goldenPixels = try pixels(golden)
        var differing = 0
        var firstRow: Int?
        for pixel in 0..<(image.width * image.height) {
            var worst = 0
            for channel in 0..<4 {
                worst = max(worst, abs(Int(actualPixels[pixel * 4 + channel]) - Int(goldenPixels[pixel * 4 + channel])))
            }
            if worst > Self.channelTolerance {
                differing += 1
                if firstRow == nil { firstRow = (pixel / image.width) / (Self.rowHeight * scale) }
            }
        }
        let allowed = Int(Double(image.width * image.height) * Self.pixelShareTolerance)
        if differing > allowed, let firstRow {
            XCTFail("\(name): \(differing) pixels differ (allowed \(allowed)); first mismatch in row \((rowNames ?? Self.rows.map(\.name))[min(firstRow, (rowNames ?? Self.rows.map(\.name)).count - 1)]). Actual image: \(actualDirectory.path)", file: file, line: line)
        }
    }

    // MARK: Goldens

    func testGoldenNormalLight1x() throws {
        try assertGolden(makeSheet(state: .normal, dark: false, scale: 1), named: "normal-light@1x", scale: 1)
    }

    func testGoldenNormalLight2x() throws {
        try assertGolden(makeSheet(state: .normal, dark: false, scale: 2), named: "normal-light@2x", scale: 2)
    }

    func testGoldenNormalDark2x() throws {
        try assertGolden(makeSheet(state: .normal, dark: true, scale: 2), named: "normal-dark@2x", scale: 2)
    }

    func testGoldenWarning2x() throws {
        try assertGolden(makeSheet(state: .warning, dark: false, scale: 2), named: "warning-light@2x", scale: 2)
        try assertGolden(makeSheet(state: .warning, dark: true, scale: 2), named: "warning-dark@2x", scale: 2)
    }

    func testGoldenCritical2x() throws {
        try assertGolden(makeSheet(state: .critical, dark: false, scale: 2), named: "critical-light@2x", scale: 2)
        try assertGolden(makeSheet(state: .critical, dark: true, scale: 2), named: "critical-dark@2x", scale: 2)
    }

    func testGoldenCriticalWithAlertColorOff2x() throws {
        try assertGolden(makeSheet(state: .critical, alertColor: false, dark: false, scale: 2), named: "critical-alert-off-light@2x", scale: 2)
    }

    func testGoldenUnavailable2x() throws {
        try assertGolden(makeSheet(state: .unavailable, dark: false, scale: 2), named: "unavailable-light@2x", scale: 2)
        try assertGolden(makeSheet(state: .unavailable, dark: true, scale: 2), named: "unavailable-dark@2x", scale: 2)
    }

    // MARK: Graphics card glyph

    /// The graphics card glyph at the sizes of the menu bar and of the Settings list, 1x and 2x, light
    /// and dark: one row per size, three columns (16 pt grid at 1x, at 2x, and enlarged 4 times).
    func testGoldenGraphicsCardGlyphSizes() throws {
        for dark in [false, true] {
            try assertGolden(makeGlyphSheet(dark: dark), named: "gpu-glyph-sizes-\(dark ? "dark" : "light")", scale: 2)
        }
    }

    private func makeGlyphSheet(dark: Bool) throws -> CGImage {
        let sizes: [CGFloat] = [13, 14, 15, 16, 17, 18]
        let scale = 2
        let cell = 44
        let width = (sizes.count * cell + 8) * scale
        let height = (cell + 24 + 16 * 8 / 2) * scale
        let space = try XCTUnwrap(CGColorSpace(name: CGColorSpace.sRGB))
        let context = try XCTUnwrap(CGContext(data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0, space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue))
        let theme = dark ? VitalisTokens.dark : VitalisTokens.light
        func color(_ rgba: VitalisTokens.Rgba) -> CGColor {
            CGColor(srgbRed: CGFloat(rgba.r) / 255, green: CGFloat(rgba.g) / 255, blue: CGFloat(rgba.b) / 255, alpha: CGFloat(rgba.a) / 255)
        }
        context.setFillColor(color(theme.taskbar))
        context.fill(CGRect(x: 0, y: 0, width: width, height: height))
        context.scaleBy(x: CGFloat(scale), y: CGFloat(scale))
        // The sizes in a row, each drawn by the shared function scaled to its size.
        for (index, size) in sizes.enumerated() {
            context.saveGState()
            // The grid has y down, so the glyph is flipped, as the renderer does.
            context.translateBy(x: CGFloat(4 + index * cell + (cell - Int(size)) / 2), y: CGFloat(16 * 8 / 2 + 24) + size)
            context.scaleBy(x: size / 16, y: -size / 16)
            context.setStrokeColor(color(theme.trayInk))
            context.setFillColor(color(theme.trayInk))
            MenuBarDrawing.drawGraphicsCard(in: context)
            context.restoreGState()
        }
        // The same glyph enlarged 4 times, to check the pixel grid.
        context.saveGState()
        context.translateBy(x: 4, y: 4 + 64)
        context.scaleBy(x: 4, y: -4)
        context.setStrokeColor(color(theme.trayInk))
        context.setFillColor(color(theme.trayInk))
        MenuBarDrawing.drawGraphicsCard(in: context)
        context.restoreGState()
        return try XCTUnwrap(context.makeImage())
    }

    // MARK: Fixed width

    /// The styles of the shell, and the stored tokens of the core that draw as the chart.
    private static let valueStyles = ["chart", "read_write", "columns", "bars", "ring", "glyph", "text"]
    private static let moduleIndicators: [(module: String, indicator: String)] = [
        ("cpu", "cpu"), ("gpu", "gpu"), ("gpu", "gtp"), ("mem", "mem"), ("disk", "disk:0"), ("net", "net.down"), ("net", "net.up"), ("tmp", "tmp"),
    ]

    /// The long texts and the tray texts an indicator shows, from small to large.
    private func valueTexts(unit: ReadingUnit) -> [(tray: String, long: String, letter: Character?)] {
        switch unit {
        case .bytesPerSecond: return [("0", "0 B/s", "K"), ("25", "25 KiB/s", "K"), ("999", "999 MiB/s", "M"), ("1", "1,0 GiB/s", "G"), ("999", "999 GiB/s", "G")]
        case .celsius: return [("0", "0°", nil), ("9", "9°", nil), ("53", "53°", nil), ("100", "100°", nil)]
        default: return [("0", "0%", nil), ("9", "9%", nil), ("53", "53%", nil), ("100", "100%", nil)]
        }
    }

    func testTheWidthOfAnItemNeverDependsOnTheValueTheStateOrTheAvailability() {
        for (module, indicator) in Self.moduleIndicators {
            let unit: ReadingUnit = indicator.hasPrefix("net.") ? .bytesPerSecond : (indicator == "tmp" || indicator == "gtp" ? .celsius : .percent)
            for style in Self.valueStyles {
                let slot = LayoutSlot(slot: 0, indicator: indicator, label: "LBL", style: style, module: module, gpuSlot: nil, alertColor: true)
                var widths = Set<CGFloat>()
                var images = Set<CGFloat>()
                let renderer = MenuBarRenderer()
                func record(_ reading: Reading?) {
                    let spec = MenuBarItemSpec(slot: slot, reading: reading, networkName: indicator.hasPrefix("net.") ? "DWN" : nil)
                    widths.insert(MenuBarDrawing.measure(spec))
                    images.insert(renderer.image(for: spec, dark: false).size.width)
                }
                for (tray, long, letter) in valueTexts(unit: unit) {
                    for state in [ReadingState.normal, .warning, .critical, .noThresholds] {
                        record(Reading(slot: 0, state: state, unit: unit, changed: true, unitLetter: letter, reasonCode: 0, value: 0, level: 0.5, columns: [0.1, 0.2, 0.3, 0.4, 0.5], trayText: tray, longText: long))
                    }
                }
                record(Reading(slot: 0, state: .unavailable, unit: unit, changed: true, unitLetter: nil, reasonCode: 2, value: .nan, level: 0, columns: [0, 0, 0, 0, 0], trayText: "", longText: ""))
                record(nil)
                XCTAssertEqual(widths.count, 1, "\(indicator) \(style): widths \(widths.sorted())")
                XCTAssertEqual(images.count, 1, "\(indicator) \(style): image widths \(images.sorted())")
            }
        }
    }

    func testTheReservedWidthHoldsTheWidestOrdinaryValueOfEachUnit() {
        let widest: [MenuBarItemSpec.ValueUnit: [String]] = [
            .percent: ["100%", "0%", "99%", "999%"],
            .celsius: ["100°", "-99°", "0°", "999°"],
            .rate: ["999K", "999M", "999G", "999k", "999m", "999g", "999t", "25K", "0K", "1M", "1m", "—K"],
        ]
        for (unit, texts) in widest {
            for text in texts {
                XCTAssertLessThanOrEqual(MenuBarDrawing.valueWidth(text, side: false), MenuBarDrawing.reservedValueWidth(unit: unit, side: false), "\(text) in a stack")
                XCTAssertLessThanOrEqual(MenuBarDrawing.valueWidth(text, side: true), MenuBarDrawing.reservedValueWidth(unit: unit, side: true), "\(text) beside a glyph")
            }
        }
    }

    /// A network item has the text column of a percent item: the room is the widest of `100%`, `100°`
    /// and the compact rates, the same for every unit.
    func testTheValueRoomIsTheSameForEveryUnit() {
        for side in [false, true] {
            let widest = ["100%", "100°", "999K", "999M", "999G"].map { MenuBarDrawing.valueWidth($0, side: side) }.max() ?? 0
            for unit in MenuBarItemSpec.ValueUnit.allCases {
                XCTAssertEqual(MenuBarDrawing.reservedValueWidth(unit: unit, side: side), ceil(widest), "\(unit), side \(side)")
            }
            XCTAssertEqual(MenuBarDrawing.reservedValueWidth(unit: .rate, side: side), MenuBarDrawing.reservedValueWidth(unit: .percent, side: side), "side \(side)")
            // The long text of a rate does not fit that room: the bar uses the compact text.
            XCTAssertGreaterThan(MenuBarDrawing.valueWidth("25 KiB/s", side: side), MenuBarDrawing.reservedValueWidth(unit: .rate, side: side))
        }
    }

    func testTheBarDrawsTheCompactRateAndThePanelsKeepTheLongOne() {
        let slot = LayoutSlot(slot: 0, indicator: "net.down", label: "DN", style: "text", module: "net", gpuSlot: nil, alertColor: true)
        for (tray, letter, long) in [("0", Character("K"), "0 B/s"), ("25", "K", "25 KiB/s"), ("999", "M", "999 MiB/s"), ("1", "G", "1,0 GiB/s"),
                                     ("12", "m", "12 Mbit/s"), ("850", "k", "850 kbit/s")] {
            let reading = Reading(slot: 0, state: .normal, unit: .bytesPerSecond, changed: true, unitLetter: letter, reasonCode: 0, value: 0, level: 0.5, columns: [0, 0, 0, 0, 0], trayText: tray, longText: long)
            XCTAssertEqual(MenuBarItemSpec(slot: slot, reading: reading).value, tray + String(letter))
            XCTAssertEqual(reading.longText, long, "the reading keeps its long text for the panels")
        }
        XCTAssertEqual(MenuBarItemSpec(slot: slot, reading: nil).value, StatusItemTextBuilder.noValueTitle)
    }

    /// The text column of a network item is the one of a percent item, in every style that has one
    /// (the net `text` style puts an arrow before its value, so only the glyph and the stacks compare).
    func testANetworkItemHasTheTextColumnOfAPercentItem() throws {
        for style in ["chart", "ring", "glyph"] {
            let percent = fitSpec(indicator: "cpu", module: "cpu", style: style, unit: .percent, text: "53%")
            let rate = fitSpec(indicator: "net.down", module: "net", style: style, unit: .bytesPerSecond, text: "25K")
            let percentColumn = try XCTUnwrap(MenuBarDrawing.valueColumn(of: percent))
            let rateColumn = try XCTUnwrap(MenuBarDrawing.valueColumn(of: rate))
            XCTAssertEqual(rateColumn.width, percentColumn.width, accuracy: 0.001, style)
            XCTAssertEqual(rateColumn.x, percentColumn.x, accuracy: 0.001, style)
            // The label DWN (arrow included) is narrower than the room, so the item is as wide as the percent item.
            // The item is as wide as the percent item (a glyph item differs by the margin of its art only).
            let insets = style == "glyph" ? MenuBarDrawing.glyphInkInset(rate.glyph) - MenuBarDrawing.glyphInkInset(percent.glyph) : 0
            XCTAssertEqual(MenuBarDrawing.measure(rate) + insets, MenuBarDrawing.measure(percent), accuracy: 0.001, "\(style): the same item width")
        }
    }

    func testTheStackReservesTheLongerOfTheLabelAndTheValue() {
        let slot = LayoutSlot(slot: 0, indicator: "net.down", label: "DN", style: "chart", module: "net", gpuSlot: nil, alertColor: true)
        let short = MenuBarItemSpec(slot: slot, reading: nil)
        let named = MenuBarItemSpec(slot: slot, reading: nil, networkName: "DWN")
        XCTAssertEqual(named.label, "DWN")
        XCTAssertEqual(short.label, "DN")
        XCTAssertGreaterThanOrEqual(MenuBarDrawing.stackColumnWidth(named), MenuBarDrawing.labelWidth(named))
        XCTAssertGreaterThanOrEqual(MenuBarDrawing.stackColumnWidth(named), MenuBarDrawing.reservedValueWidth(unit: .rate, side: false))
    }

    func testTheRingShowsTheLabelOverTheValueBesideTheRing() {
        let slot = LayoutSlot(slot: 0, indicator: "cpu", label: "CPU", style: "ring", module: "cpu", gpuSlot: nil, alertColor: true)
        let ring = MenuBarItemSpec(slot: slot, reading: nil)
        let text = MenuBarItemSpec(slot: LayoutSlot(slot: 0, indicator: "cpu", label: "CPU", style: "text", module: "cpu", gpuSlot: nil, alertColor: true), reading: nil)
        XCTAssertEqual(MenuBarDrawing.measure(ring), MenuBarDrawing.measure(text) + 5 + 16 - MenuBarDrawing.ringInkInset, "the stacked text of the text style, gap and ring, less the margin of the ring art")
        // The text block comes first and the ring sits at the right, like the chart of the chart style.
        let ringColumn = MenuBarDrawing.valueColumn(of: ring)
        let textColumn = MenuBarDrawing.valueColumn(of: text)
        XCTAssertEqual(ringColumn?.x, 0, "the text block starts at the left edge")
        XCTAssertEqual(ringColumn?.width, textColumn?.width, "the same text column as the text style")
        XCTAssertEqual(ringColumn?.side, false)
    }

    func testTheGlyphStyleDrawsTheValueFirstAndTheIconOnItsRight() throws {
        for (indicator, module, unit, text) in [("cpu", "cpu", ReadingUnit.percent, "53%"), ("net.down", "net", .bytesPerSecond, "25K")] {
            let spec = fitSpec(indicator: indicator, module: module, style: "glyph", unit: unit, text: text)
            let column = try XCTUnwrap(MenuBarDrawing.valueColumn(of: spec))
            XCTAssertEqual(column.x, 0, "\(indicator): the value column is the first part")
            XCTAssertTrue(column.side, indicator)
            let inset = MenuBarDrawing.glyphInkInset(spec.glyph)
            XCTAssertEqual(MenuBarDrawing.measure(spec), column.width + 5 + 16 - inset, accuracy: 0.001, "\(indicator): value column, gap and 16 pt icon, less the margin of the art")
            // The value is right-aligned in its column, so its digits sit next to the icon.
            let fit = try XCTUnwrap(MenuBarDrawing.valueFit(of: spec))
            XCTAssertEqual(fit.maxX, column.width, accuracy: 0.001, indicator)
            // The icon sits in the last 16 pt of the image: the pixels of the gap and of the icon are the only ink right of the column.
            let rep = try XCTUnwrap(MenuBarRenderer().image(for: spec, dark: false).representations.compactMap { $0 as? NSBitmapImageRep }.first { $0.pixelsHigh == 36 })
            let data = try pixels(try XCTUnwrap(rep.cgImage))
            // One pixel of room for the antialiasing before the first ink of the art.
            let iconStart = Int(((column.width + 5 - inset) * 2).rounded(.down)) - 1
            var iconInk = 0
            var gapInk = 0
            for row in 0..<rep.pixelsHigh {
                for col in 0..<rep.pixelsWide where data[(row * rep.pixelsWide + col) * 4 + 3] > 0 {
                    if col >= iconStart { iconInk += 1 } else if col > Int(column.width.rounded(.up)) * 2 + 1 { gapInk += 1 }
                }
            }
            XCTAssertGreaterThan(iconInk, 0, "\(indicator): the icon is drawn on the right")
            XCTAssertEqual(gapInk, 0, "\(indicator): the gap between the value and the icon is empty")
        }
    }

    // MARK: Rate units in a fixed slot

    /// A compact rate is split into its digits and its unit letter; any other text is not split.
    func testASplitRateTextHasItsDigitsAndItsUnitLetter() {
        for (text, number, letter) in [("205k", "205", "k"), ("1m", "1", "m"), ("25K", "25", "K"), ("—K", "—", "K"), ("999G", "999", "G"), ("999t", "999", "t")] {
            let split = MenuBarDrawing.splitRateText(text)
            XCTAssertEqual(split?.number, number, text)
            XCTAssertEqual(split?.letter, letter, text)
        }
        for text in ["100%", "79°", "12", "K", "5 K", "25 KiB/s", "5x", ""] {
            XCTAssertNil(MenuBarDrawing.splitRateText(text), text)
        }
    }

    /// The unit slot is the widest unit letter: every letter fits it, and the width of a rate does not depend on its letter.
    /// A text that is not a rate keeps its advance.
    func testTheWidthOfARateDoesNotDependOnItsUnitLetter() {
        let stack = NSFont.monospacedDigitSystemFont(ofSize: MenuBarDrawing.stackValueSize, weight: .semibold)
        let sideFont = NSFont.monospacedDigitSystemFont(ofSize: MenuBarDrawing.sideValueSize, weight: .medium)
        let letters = ["k", "m", "g", "t", "K", "M", "G"]
        for font in [stack, sideFont] {
            let slot = MenuBarDrawing.unitSlotWidth(font: font)
            for letter in letters {
                XCTAssertLessThanOrEqual(MenuBarDrawing.valueTextWidth(letter, font: font), slot + 0.001, "\(letter) fits the unit slot")
            }
            for digits in ["1", "25", "999"] {
                let widths = letters.map { MenuBarDrawing.valueTextWidth(digits + $0, font: font) }
                XCTAssertEqual(widths.min() ?? -1, widths.max() ?? -2, accuracy: 0.001, "\(digits): the width does not depend on the letter")
                XCTAssertEqual(widths.first ?? -1, MenuBarDrawing.valueTextWidth(digits, font: font) + slot, accuracy: 0.001, "\(digits): the digits and the slot")
            }
        }
        XCTAssertEqual(MenuBarDrawing.valueTextWidth("100%", font: stack), MenuBarDrawing.valueWidth("100%", side: false), accuracy: 0.001, "a percent keeps its advance")
        XCTAssertEqual(MenuBarDrawing.valueTextWidth("79°", font: sideFont), MenuBarDrawing.valueWidth("79°", side: true), accuracy: 0.001, "a temperature keeps its advance")
    }

    /// The digits of two rates in one column end at the same x whatever their unit letter: `205k` and `1m` (the upload over
    /// the download of a fused item) line up. The digits end where the unit slot starts; the letter is right-aligned by its
    /// ink (see the next test).
    func testTheDigitsOfRatesEndAtTheSameXWhateverTheirUnitLetter() throws {
        for style in ["chart", "ring", "glyph", "text"] {
            let short = fitSpec(indicator: "net.up", module: "net", style: style, unit: .bytesPerSecond, text: "205k")
            let long = fitSpec(indicator: "net.up", module: "net", style: style, unit: .bytesPerSecond, text: "1m")
            let shortColumn = try XCTUnwrap(MenuBarDrawing.valueColumn(of: short))
            let longColumn = try XCTUnwrap(MenuBarDrawing.valueColumn(of: long))
            let shortFit = try XCTUnwrap(MenuBarDrawing.valueFit(of: short))
            let longFit = try XCTUnwrap(MenuBarDrawing.valueFit(of: long))
            XCTAssertEqual(shortFit.fontSize, shortFit.baseSize, "\(style): 205k uses the full size")
            XCTAssertEqual(longFit.fontSize, longFit.baseSize, "\(style): 1m uses the full size")
            XCTAssertEqual(shortColumn.x + shortColumn.width, longColumn.x + longColumn.width, accuracy: 0.001, style)
            // The digits of each text run from its minX over the width of its digits, in the font of its column.
            let shortDigitsEnd = shortFit.minX + MenuBarDrawing.valueWidth("205", side: shortColumn.side)
            let longDigitsEnd = longFit.minX + MenuBarDrawing.valueWidth("1", side: longColumn.side)
            XCTAssertEqual(shortDigitsEnd, longDigitsEnd, accuracy: 0.001, "\(style): the digits end at the same x")
            // The digits end where the unit slot starts, so both texts have the same slot after their digits.
            let slot = shortColumn.x + shortColumn.width - shortDigitsEnd
            XCTAssertEqual(longColumn.x + longColumn.width - longDigitsEnd, slot, accuracy: 0.001, "\(style): the same slot")
            for letter in ["k", "m", "K", "M"] {
                XCTAssertLessThanOrEqual(MenuBarDrawing.valueWidth(letter, side: shortColumn.side), slot + 0.001, "\(style): \(letter) fits the slot")
            }
        }
    }

    /// The unit letter of a rate is right-aligned by its ink at the right edge of its column, as the whole text of any other
    /// value is: the last ink of `205k`, `1m`, `25K` and `999M` is the column edge in every style, so the visible gap to the
    /// art does not change with the letter. Measured on the 2x bitmap, to a pixel.
    func testTheUnitLetterOfARateEndsAtTheRightEdgeOfItsColumn() throws {
        for style in ["chart", "ring", "glyph", "text"] {
            for text in ["205k", "1m", "25K", "999M"] {
                let spec = fitSpec(indicator: "net.down", module: "net", style: style, unit: .bytesPerSecond, text: text)
                let column = try XCTUnwrap(MenuBarDrawing.valueColumn(of: spec))
                let bits = try bitmap(of: spec)
                // The chart and the ring have the label line above the value; the other styles have only the value line.
                let rows = style == "chart" || style == "ring" ? 16..<36 : 0..<36
                let columns = 0..<(Int(((column.x + column.width) * 2).rounded()) + 2)
                let ink = try XCTUnwrap(bits.inkExtent(columns: columns, rows: rows), "\(style) \(text): value ink")
                XCTAssertEqual(CGFloat(ink.last + 1), (column.x + column.width) * 2, accuracy: 1, "\(style) \(text): the letter ends at the column edge")
            }
        }
    }

    // MARK: Visible gaps and alignment (pixels)

    /// The 2x bitmap of an item: its alpha, row 0 at the top.
    private struct Bitmap {
        let width: Int
        let height: Int
        let alpha: [UInt8]
        /// Ink from this alpha on counts as drawn.
        static let inkThreshold: UInt8 = 40

        func ink(column: Int, rows: Range<Int>) -> Bool {
            rows.contains { alpha[$0 * width + column] >= Self.inkThreshold }
        }

        /// The strongest alpha in `columns` over `rows`.
        func maxAlpha(columns: Range<Int>, rows: Range<Int>) -> UInt8 {
            var strongest: UInt8 = 0
            for row in rows {
                for column in columns where column >= 0 && column < width { strongest = max(strongest, alpha[row * width + column]) }
            }
            return strongest
        }

        /// The first and last column with ink in `columns` over `rows`.
        func inkExtent(columns: Range<Int>, rows: Range<Int>) -> (first: Int, last: Int)? {
            let drawn = columns.filter { $0 >= 0 && $0 < width && ink(column: $0, rows: rows) }
            guard let first = drawn.first, let last = drawn.last else { return nil }
            return (first, last)
        }
    }

    private func bitmap(of spec: MenuBarItemSpec, dark: Bool = false) throws -> Bitmap {
        let image = MenuBarRenderer().image(for: spec, dark: dark)
        let rep = try XCTUnwrap(image.representations.compactMap { $0 as? NSBitmapImageRep }.first { $0.pixelsHigh == 36 })
        let data = try pixels(try XCTUnwrap(rep.cgImage))
        return Bitmap(width: rep.pixelsWide, height: rep.pixelsHigh, alpha: (0..<(rep.pixelsWide * rep.pixelsHigh)).map { data[$0 * 4 + 3] })
    }

    /// The visible gap in points between the last ink of the text column and the first ink of the part
    /// on its right (the chart, the bars, the columns, the ring or the icon), measured on the 2x bitmap.
    /// The text column ends at `column.x + column.width`; the part sits in the 5 pt gap after it, so the
    /// split is taken in the middle of the gap.
    private func visibleGap(of spec: MenuBarItemSpec) throws -> CGFloat {
        let column = try XCTUnwrap(MenuBarDrawing.valueColumn(of: spec))
        let bits = try bitmap(of: spec)
        let edge = Int(((column.x + column.width) * 2).rounded())
        let split = edge + 5
        let text = try XCTUnwrap(bits.inkExtent(columns: 0..<split, rows: 0..<bits.height), "text ink")
        let art = try XCTUnwrap(bits.inkExtent(columns: split..<bits.width, rows: 0..<bits.height), "art ink")
        return CGFloat(art.first - (text.last + 1)) / 2
    }

    /// Value text, then the art, for 1, 2 and 3 digits: the visible gap is the same constant in the glyph
    /// style and in the styles with a chart, bars, columns or ring, to a pixel of the 2x bitmap.
    func testTheVisibleGapBetweenTheTextAndTheArtIsTheSameInEveryStyle() throws {
        var report: [String] = []
        let cases: [(indicator: String, module: String, unit: ReadingUnit, texts: [String])] = [
            ("cpu", "cpu", .percent, ["5%", "53%", "100%"]),
            ("tmp", "tmp", .celsius, ["5°", "53°", "100°"]),
            ("net.down", "net", .bytesPerSecond, ["5K", "53K", "999M"]),
        ]
        for item in cases {
            for text in item.texts {
                var gaps: [String: CGFloat] = [:]
                for style in ["glyph", "chart", "ring"] {
                    gaps[style] = try visibleGap(of: fitSpec(indicator: item.indicator, module: item.module, style: style, unit: item.unit, text: text))
                }
                report.append("\(item.indicator) \(text): \(gaps.sorted { $0.key < $1.key }.map { "\($0.key) \($0.value)" }.joined(separator: ", "))")
                for (style, gap) in gaps {
                    XCTAssertEqual(gap, MenuBarDrawing.visibleGap, accuracy: 0.5, "\(item.indicator) \(text) \(style): visible gap")
                    XCTAssertEqual(gap, gaps["chart"] ?? 0, accuracy: 0.5, "\(item.indicator) \(text) \(style) against chart")
                }
            }
        }
        attachReport("VISIBLE-GAPS", report)
    }

    /// Every icon of the glyph style has the same visible gap to the value, whatever the margin of its art.
    func testTheVisibleGapIsTheSameForEveryGlyph() throws {
        var report: [String] = []
        for (module, indicator) in [("cpu", "cpu"), ("gpu", "gpu"), ("mem", "mem"), ("disk", "disk:0"), ("net", "net.down"), ("tmp", "tmp")] {
            let text = module == "tmp" ? "53°" : (module == "net" ? "25K" : "53%")
            let unit: ReadingUnit = module == "tmp" ? .celsius : (module == "net" ? .bytesPerSecond : .percent)
            let spec = fitSpec(indicator: indicator, module: module, style: "glyph", unit: unit, text: text)
            let gap = try visibleGap(of: spec)
            report.append("\(module): inset \(MenuBarDrawing.glyphInkInset(spec.glyph)), gap \(gap)")
            XCTAssertEqual(gap, MenuBarDrawing.visibleGap, accuracy: 0.5, "\(module): visible gap")
        }
        attachReport("GLYPH-GAPS", report)
    }

    /// The label and the value of a stack end at the same x: the visible right edge of the label (its
    /// last letter, or the arrow of a network label) is the visible right edge of the value (the digit,
    /// the percent sign or the rate letter), whatever the value, in every style that stacks them.
    func testTheLabelEndsWhereTheValueEndsInEveryStack() throws {
        let labels: [(label: String, indicator: String, module: String, unit: ReadingUnit, texts: [String])] = [
            ("CPU", "cpu", "cpu", .percent, ["5%", "53%", "100%"]),
            ("MEM", "mem", "mem", .percent, ["5%", "53%", "100%"]),
            ("SSD", "disk:0", "disk", .percent, ["5%", "53%", "100%"]),
            ("DWN", "net.down", "net", .bytesPerSecond, ["5K", "25K", "999M"]),
            ("UPL", "net.up", "net", .bytesPerSecond, ["5K", "25K", "999M"]),
        ]
        var report: [String] = []
        for item in labels {
            for style in ["chart", "ring", "text"] {
                // The text style of a network indicator has the arrow before the value and no label line.
                if style == "text", item.indicator.hasPrefix("net.") { continue }
                for text in item.texts {
                    let slot = LayoutSlot(slot: 0, indicator: item.indicator, label: item.label, style: style, module: item.module, gpuSlot: nil, alertColor: true)
                    let reading = Reading(slot: 0, state: .normal, unit: item.unit, changed: true, unitLetter: nil, reasonCode: 0, value: 0, level: 0.5, columns: [0.1, 0.2, 0.3, 0.4, 0.5], trayText: text, longText: text)
                    let spec = MenuBarItemSpec(slot: slot, reading: reading, io: Self.io, networkName: item.indicator.hasPrefix("net.") ? item.label : nil)
                    let bits = try bitmap(of: spec)
                    let column = try XCTUnwrap(MenuBarDrawing.valueColumn(of: spec))
                    let stack = 0..<Int(((column.x + column.width) * 2).rounded()) + 2
                    let label = try XCTUnwrap(bits.inkExtent(columns: stack, rows: 0..<16), "\(item.label) \(style) \(text): label ink")
                    let value = try XCTUnwrap(bits.inkExtent(columns: stack, rows: 16..<36), "\(item.label) \(style) \(text): value ink")
                    report.append("\(item.label) \(style) \(text): label ends \(CGFloat(label.last + 1) / 2), value ends \(CGFloat(value.last + 1) / 2)")
                    XCTAssertEqual(CGFloat(label.last + 1) / 2, CGFloat(value.last + 1) / 2, accuracy: 0.5, "\(item.label) \(style) \(text): the right edges of label and value")
                }
            }
        }
        attachReport("STACK-RIGHT-EDGES", report)
    }

    /// The label is dimmer than the value: the strongest alpha of the label line is clearly below the
    /// strongest alpha of the value line, and still far from invisible, with the `tray-ink` and with the state colors, in the
    /// unavailable look too.
    func testTheLabelIsDimmerThanTheValue() throws {
        let slot = { (style: String, look: ReadingState) -> MenuBarItemSpec in
            let slot = LayoutSlot(slot: 0, indicator: "cpu", label: "CPU", style: style, module: "cpu", gpuSlot: nil, alertColor: true)
            let reading = Reading(slot: 0, state: look, unit: .percent, changed: true, unitLetter: nil, reasonCode: look == .unavailable ? 2 : 0, value: 0, level: 0.5, columns: [0.1, 0.2, 0.3, 0.4, 0.5], trayText: look == .unavailable ? "" : "88%", longText: "88%")
            return MenuBarItemSpec(slot: slot, reading: reading)
        }
        for (style, state) in [("chart", ReadingState.normal), ("ring", .normal), ("text", .normal), ("chart", .unavailable), ("chart", .warning)] {
            for dark in [false, true] {
                let spec = slot(style, state)
                let bits = try bitmap(of: spec, dark: dark)
                let column = try XCTUnwrap(MenuBarDrawing.valueColumn(of: spec))
                let stack = 0..<Int(((column.x + column.width) * 2).rounded()) + 2
                let label = Double(bits.maxAlpha(columns: stack, rows: 0..<16))
                let value = Double(bits.maxAlpha(columns: stack, rows: 16..<36))
                XCTAssertGreaterThan(value, 0, "\(style) \(state): value ink")
                if state == .unavailable {
                    // The unavailable value is the dim ink; the label is dimmer still.
                    XCTAssertLessThan(label, value, "\(style) \(state): the label is dimmer than the value")
                } else {
                    XCTAssertEqual(label / value, MenuBarDrawing.Palette.labelShare, accuracy: 0.1, "\(style) \(state) dark \(dark): label \(label), value \(value)")
                }
                // Not below legible: the label keeps a third of the full alpha at least.
                XCTAssertGreaterThanOrEqual(label, 0.3 * 255, "\(style) \(state) dark \(dark): the label stays legible")
            }
        }
    }

    // MARK: Fitting a value that is wider than its room

    /// The values wider than the room of their unit, and one that fits.
    private static let fitCases: [(unit: ReadingUnit, normal: String, wide: [String])] = [
        (.bytesPerSecond, "999M", ["1000M", "9999G"]),
        (.celsius, "999°", ["1000°"]),
        (.percent, "100%", ["1000%"]),
    ]

    private func fitSpec(indicator: String, module: String, style: String, unit: ReadingUnit, text: String, state: ReadingState = .normal) -> MenuBarItemSpec {
        let slot = LayoutSlot(slot: 0, indicator: indicator, label: "LBL", style: style, module: module, gpuSlot: nil, alertColor: true)
        let reading = Reading(slot: 0, state: state, unit: unit, changed: true, unitLetter: nil, reasonCode: 0, value: 0, level: 0.5, columns: [0.1, 0.2, 0.3, 0.4, 0.5], trayText: text, longText: text)
        return MenuBarItemSpec(slot: slot, reading: reading, networkName: indicator.hasPrefix("net.") ? "DWN" : nil, levels: Self.levels(ending: 0.5))
    }

    /// The history of an area chart: a repeatable wave of `chartSamples` points that ends on `last`.
    private static func levels(ending last: Float) -> [Float] {
        var levels = wave(MenuBarItemSpec.chartSamples, 0.45, 0.8, 0.5)
        levels[levels.count - 1] = last
        return levels
    }

    private static func indicators(for unit: ReadingUnit) -> [(module: String, indicator: String)] {
        moduleIndicators.filter { _, indicator in
            let isRate = indicator.hasPrefix("net.")
            let isCelsius = indicator == "tmp" || indicator == "gtp"
            switch unit {
            case .bytesPerSecond: return isRate
            case .celsius: return isCelsius
            default: return !isRate && !isCelsius
            }
        }
    }

    func testAValueWiderThanTheRoomKeepsTheWidthAndShrinksTheFontInsideTheItem() {
        for fitCase in Self.fitCases {
            for (module, indicator) in Self.indicators(for: fitCase.unit) {
                for style in Self.valueStyles {
                    let name = "\(indicator) \(style)"
                    let normal = fitSpec(indicator: indicator, module: module, style: style, unit: fitCase.unit, text: fitCase.normal)
                    let normalFit = try? XCTUnwrap(MenuBarDrawing.valueFit(of: normal), name)
                    XCTAssertEqual(normalFit?.fontSize, normalFit?.baseSize, "\(name): \(fitCase.normal) uses the full size")
                    XCTAssertEqual(normalFit?.clipped, false, name)
                    let renderer = MenuBarRenderer()
                    let normalImageWidth = renderer.image(for: normal, dark: false).size.width
                    for text in fitCase.wide {
                        for state in [ReadingState.normal, .critical] {
                            let wide = fitSpec(indicator: indicator, module: module, style: style, unit: fitCase.unit, text: text, state: state)
                            XCTAssertEqual(MenuBarDrawing.measure(wide), MenuBarDrawing.measure(normal), "\(name) \(text): item width")
                            XCTAssertEqual(renderer.image(for: wide, dark: false).size.width, normalImageWidth, "\(name) \(text): image width")
                            guard let fit = MenuBarDrawing.valueFit(of: wide), let column = MenuBarDrawing.valueColumn(of: wide) else {
                                XCTFail("\(name): no value column")
                                continue
                            }
                            XCTAssertLessThan(fit.fontSize, fit.baseSize, "\(name) \(text): the font shrinks")
                            XCTAssertGreaterThanOrEqual(fit.fontSize, fit.baseSize * 0.7 - 0.001, "\(name) \(text): not below the floor")
                            XCTAssertFalse(fit.clipped, "\(name) \(text): fits above the floor")
                            XCTAssertGreaterThanOrEqual(fit.minX, column.x - 0.001, "\(name) \(text): left of the column")
                            XCTAssertLessThanOrEqual(fit.maxX, column.x + column.width + 0.001, "\(name) \(text): right of the column")
                            XCTAssertLessThanOrEqual(fit.maxX, MenuBarDrawing.measure(wide) + 0.001, "\(name) \(text): inside the item")
                        }
                    }
                }
            }
        }
    }

    func testAValueBeyondTheFloorIsClippedAtTheRightEdgeOfItsColumn() {
        for style in ["text", "glyph", "chart"] {
            let spec = fitSpec(indicator: "net.down", module: "net", style: style, unit: .bytesPerSecond, text: "123456789M")
            guard let fit = MenuBarDrawing.valueFit(of: spec), let column = MenuBarDrawing.valueColumn(of: spec) else {
                XCTFail("no value column")
                continue
            }
            XCTAssertTrue(fit.clipped, style)
            XCTAssertEqual(fit.fontSize, fit.baseSize * 0.7, accuracy: 0.001, "\(style): the floor")
            XCTAssertEqual(fit.minX, column.x, accuracy: 0.001, style)
            XCTAssertEqual(fit.maxX, column.x + column.width, accuracy: 0.001, style)
            let normal = fitSpec(indicator: "net.down", module: "net", style: style, unit: .bytesPerSecond, text: "5K")
            XCTAssertEqual(MenuBarDrawing.measure(spec), MenuBarDrawing.measure(normal), style)
        }
    }

    /// The gaps on both sides of the value column stay empty: nothing of the text spills into the
    /// neighbor part, not even when the text is clipped.
    func testAWideValueNeverSpillsIntoTheGapsBesideItsColumn() throws {
        let wideTexts: [ReadingUnit: [String]] = [.bytesPerSecond: ["1000M", "123456789M"], .celsius: ["1000°"], .percent: ["1000%", "123456789%"]]
        for fitCase in Self.fitCases {
            for (module, indicator) in Self.indicators(for: fitCase.unit) {
                for style in Self.valueStyles {
                    for text in wideTexts[fitCase.unit] ?? [] {
                        let spec = fitSpec(indicator: indicator, module: module, style: style, unit: fitCase.unit, text: text)
                        let column = try XCTUnwrap(MenuBarDrawing.valueColumn(of: spec))
                        let image = MenuBarRenderer().image(for: spec, dark: false)
                        let rep = try XCTUnwrap(image.representations.compactMap { $0 as? NSBitmapImageRep }.first { $0.pixelsHigh == 36 })
                        let data = try pixels(try XCTUnwrap(rep.cgImage))
                        func alpha(inColumns range: Range<Int>) -> Int {
                            var maximum = 0
                            for row in 0..<rep.pixelsHigh {
                                for column in range where column >= 0 && column < rep.pixelsWide {
                                    maximum = max(maximum, Int(data[(row * rep.pixelsWide + column) * 4 + 3]))
                                }
                            }
                            return maximum
                        }
                        let left = Int(column.x) * 2
                        let right = Int((column.x + column.width).rounded(.up)) * 2
                        // The gap before the column is 5 pt (3 pt beside the arrow of the net text style). The
                        // 1 pt stroke of the label arrow of a stack reaches half a point into it.
                        let leftGap = spec.style == .text && spec.direction != nil ? 4 : 8
                        let leftMargin = spec.style == .text && spec.direction != nil ? 0 : 2
                        XCTAssertEqual(alpha(inColumns: max(0, left - leftGap)..<max(0, left - leftMargin)), 0, "\(indicator) \(style) \(text): left gap")
                        XCTAssertEqual(alpha(inColumns: (right + 2)..<(right + 8)), 0, "\(indicator) \(style) \(text): right gap")
                    }
                }
            }
        }
    }

    func testAFittedValueIsPartOfTheCacheKeyThroughItsText() {
        let renderer = MenuBarRenderer()
        let normal = fitSpec(indicator: "net.down", module: "net", style: "text", unit: .bytesPerSecond, text: "999M")
        let wide = fitSpec(indicator: "net.down", module: "net", style: "text", unit: .bytesPerSecond, text: "1000M")
        XCTAssertFalse(renderer.cgImage(for: normal, dark: false, scale: 2) === renderer.cgImage(for: wide, dark: false, scale: 2))
        XCTAssertTrue(renderer.cgImage(for: wide, dark: false, scale: 2) === renderer.cgImage(for: wide, dark: false, scale: 2))
    }

    // MARK: Fit sheets

    /// One row per item, three values per row: an ordinary reading, the widest ordinary one and one
    /// wider than the room.
    private static let fitRows: [(name: String, indicator: String, module: String, style: String, unit: ReadingUnit, label: String, values: [String])] = [
        ("net-down-text", "net.down", "net", "text", .bytesPerSecond, "DN", ["25K", "999M", "1000M"]),
        ("net-up-text", "net.up", "net", "text", .bytesPerSecond, "UP", ["25K", "999G", "9999G"]),
        ("net-down-chart", "net.down", "net", "chart", .bytesPerSecond, "DN", ["25K", "999M", "1000M"]),
        ("net-up-glyph", "net.up", "net", "glyph", .bytesPerSecond, "UP", ["25K", "999M", "1000M"]),
        ("cpu-text", "cpu", "cpu", "text", .percent, "CPU", ["53%", "100%", "1000%"]),
        ("cpu-chart", "cpu", "cpu", "chart", .percent, "CPU", ["53%", "100%", "1000%"]),
        ("cpu-glyph", "cpu", "cpu", "glyph", .percent, "CPU", ["53%", "100%", "1000%"]),
        ("cpu-ring", "cpu", "cpu", "ring", .percent, "CPU", ["53%", "100%", "1000%"]),
        ("mem-chart", "mem", "mem", "chart", .percent, "MEM", ["53%", "100%", "1000%"]),
        ("disk-chart", "disk:0", "disk", "chart", .percent, "SSD", ["53%", "100%", "1000%"]),
        ("tmp-glyph", "tmp", "tmp", "glyph", .celsius, "TMP", ["67°", "100°", "1000°"]),
        ("tmp-text", "tmp", "tmp", "text", .celsius, "TMP", ["67°", "100°", "1000°"]),
    ]

    private func makeFitSheet(dark: Bool, scale: Int) throws -> CGImage {
        let rows = Self.fitRows.map { row in
            row.values.map { text -> MenuBarItemSpec in
                let slot = LayoutSlot(slot: 0, indicator: row.indicator, label: row.label, style: row.style, module: row.module, gpuSlot: nil, alertColor: true)
                let reading = Reading(slot: 0, state: .normal, unit: row.unit, changed: true, unitLetter: nil, reasonCode: 0, value: 0, level: 0.6, columns: [0.2, 0.35, 0.3, 0.6, 0.6], trayText: text, longText: text)
                return MenuBarItemSpec(slot: slot, reading: reading, io: Self.io, networkName: networkName(row.indicator))
            }
        }
        return try composeSheet(rows: rows, cellWidth: Self.cellWidth, dark: dark, scale: scale)
    }

    func testGoldenFittedValues() throws {
        for dark in [false, true] {
            try assertGolden(makeFitSheet(dark: dark, scale: 2), named: "fitted-values-\(dark ? "dark" : "light")@2x", scale: 2, rowNames: Self.fitRows.map(\.name))
        }
    }

    // MARK: Network names

    func testTheNetworkLabelsComeFromTheMenuBarTable() {
        let bundle = Bundle(for: MenuBarRendererTests.self)
        for language in AppLanguage.allCases {
            let localization = Localization(language: language, bundle: bundle)
            XCTAssertEqual(localization.menuBarNetworkLabel("net.down"), "DWN", language.rawValue)
            XCTAssertEqual(localization.menuBarNetworkLabel("net.up"), "UPL", language.rawValue)
            XCTAssertNil(localization.menuBarNetworkLabel("cpu"), language.rawValue)
            XCTAssertNil(localization.menuBarNetworkLabel("net"), language.rawValue)
            XCTAssertEqual(localization.menuBarKeys, ["menubar.net.down", "menubar.net.up"], language.rawValue)
        }
    }

    func testTheRendererWritesTheInjectedWordOnTheNetworkLabelsOnly() throws {
        let renderer = MenuBarRenderer(indicatorName: { "<\($0)>" })
        let button = NSStatusBarButton()
        let content = StatusItemContent(name: "n", title: "t", tooltip: "t", accessibilityLabel: "a")
        let down = Self.rows.first { $0.name == "net-down-chart" }!
        renderer.present(content: content, slot: slot(down), reading: nil, on: button)
        let scale = try XCTUnwrap(renderer.contentLayer(of: button)?.contentsScale)
        let injected = renderer.cgImage(for: MenuBarItemSpec(slot: slot(down), reading: nil, networkName: "<net.down>"),
                                        dark: MenuBarRenderer.isDark(button.effectiveAppearance), scale: scale)
        XCTAssertTrue(renderer.shownContents(of: button) === injected, "the renderer asked the closure for the indicator id")
        let cpu = Self.rows[0]
        XCTAssertEqual(MenuBarItemSpec(slot: slot(cpu), reading: nil, networkName: "DWN").label, "CPU", "only network indicators take the word")
    }

    // MARK: Properties of the images

    func testEveryImageIs18PtTallWithOneAndTwoTimesRepresentations() {
        let renderer = MenuBarRenderer()
        for row in Self.rows {
            for large in [false, true] {
                let image = renderer.image(for: spec(row, large: large, state: .normal), dark: false)
                XCTAssertEqual(image.size.height, 18, row.name)
                XCTAssertGreaterThan(image.size.width, 8, row.name)
                XCTAssertEqual(image.size.width, image.size.width.rounded(), "\(row.name): whole-point width")
                let reps = image.representations.compactMap { $0 as? NSBitmapImageRep }
                XCTAssertEqual(reps.map(\.pixelsHigh).sorted(), [18, 36], row.name)
                for rep in reps {
                    XCTAssertEqual(rep.pixelsWide, Int(image.size.width) * rep.pixelsHigh / 18, row.name)
                    XCTAssertEqual(rep.size, image.size, row.name)
                }
            }
        }
    }

    /// No image is a template in any state: every item is drawn in the token ink of its appearance, so the system does not tint it.
    func testNoImageIsATemplate() {
        let renderer = MenuBarRenderer()
        let cpu = Self.rows[0]
        XCTAssertFalse(renderer.image(for: spec(cpu, large: false, state: .normal), dark: false).isTemplate)
        XCTAssertFalse(renderer.image(for: spec(cpu, large: false, state: .warning), dark: false).isTemplate)
        XCTAssertFalse(renderer.image(for: spec(cpu, large: false, state: .critical), dark: true).isTemplate)
        XCTAssertFalse(renderer.image(for: spec(cpu, large: false, state: .critical, alertColor: false), dark: false).isTemplate, "alert color off")
        XCTAssertFalse(renderer.image(for: spec(cpu, large: false, state: .unavailable), dark: false).isTemplate)
        XCTAssertFalse(renderer.image(for: spec(cpu, large: false, state: .noThresholds), dark: false).isTemplate)
    }

    func testRatesHaveNoAlertLook() {
        let net = Self.rows.first { $0.name == "net-down-chart" }!
        XCTAssertEqual(spec(net, large: false, state: .noThresholds).look, .normal)
    }

    func testAnUnknownStyleDrawsAsText() {
        var row = Self.rows[0]
        row = Row(name: "x", indicator: row.indicator, label: row.label, module: row.module, style: "sparkles", unit: row.unit, small: row.small, large: row.large)
        XCTAssertEqual(spec(row, large: false, state: .normal).style, .text)
    }

    /// Every item draws in the ink of its appearance, so the appearance is in the key of every item, normal or colored.
    func testTheAppearanceIsInTheKeyOfEveryItem() {
        let renderer = MenuBarRenderer()
        let normal = spec(Self.cpuText, large: false, state: .normal)
        XCTAssertFalse(renderer.cgImage(for: normal, dark: false, scale: 2) === renderer.cgImage(for: normal, dark: true, scale: 2), "a normal item follows the appearance")
        let warning = spec(Self.cpuText, large: false, state: .warning)
        XCTAssertFalse(renderer.cgImage(for: warning, dark: false, scale: 2) === renderer.cgImage(for: warning, dark: true, scale: 2), "a colored image follows the appearance")
    }

    /// The image of one scale has the pixel size of the item at that scale.
    func testTheCGImageHasThePixelSizeOfTheItemAtItsScale() throws {
        let item = spec(Self.rows[0], large: false, state: .normal)
        let image = try XCTUnwrap(MenuBarDrawing.makeCGImage(spec: item, dark: false, scale: 2))
        XCTAssertEqual(image.width, Int(MenuBarDrawing.width(of: item) * 2))
        XCTAssertEqual(image.height, Int(MenuBarDrawing.height * 2))
    }

    /// The image at a scale of 1, a non-retina screen, has the pixel size of the item in points.
    func testTheCGImageHasThePixelSizeOfTheItemAtScaleOne() throws {
        let item = spec(Self.rows[0], large: false, state: .normal)
        let image = try XCTUnwrap(MenuBarDrawing.makeCGImage(spec: item, dark: false, scale: 1))
        XCTAssertEqual(image.width, Int(MenuBarDrawing.width(of: item) * 1))
        XCTAssertEqual(image.height, Int(MenuBarDrawing.height * 1))
    }

    /// Every item is drawn in the `tray-ink` of its appearance: a fully covered pixel of a normal text item is the ink of the theme,
    /// light on a dark bar and dark on a light bar.
    func testANormalItemIsDrawnInTheTrayInkOfItsAppearance() throws {
        let item = spec(Self.cpuText, large: false, state: .normal)
        for dark in [false, true] {
            let theme = dark ? VitalisTokens.dark : VitalisTokens.light
            let image = try XCTUnwrap(MenuBarDrawing.makeCGImage(spec: item, dark: dark, scale: 2))
            let data = try pixels(image)
            // The color space round trip may move a channel by a level, so the match allows two levels.
            let covered = stride(from: 0, to: data.count, by: 4).contains { (index: Int) -> Bool in
                let alpha = Int(data[index + 3])
                let dr = abs(Int(data[index]) - Int(theme.trayInk.r))
                let dg = abs(Int(data[index + 1]) - Int(theme.trayInk.g))
                let db = abs(Int(data[index + 2]) - Int(theme.trayInk.b))
                return alpha == 255 && dr <= 2 && dg <= 2 && db <= 2
            }
            XCTAssertTrue(covered, "dark \(dark): a covered pixel of the text is the tray ink of the theme")
        }
    }

    // MARK: Cache

    /// A text item: its spec has no history, so its image is kept. (The chart items have history and are not kept.)
    private static var cpuText: Row { rows.first { $0.name == "cpu-text" }! }

    func testTheCacheReturnsTheSameImageAndStaysBounded() {
        let renderer = MenuBarRenderer()
        let first = spec(Self.cpuText, large: false, state: .normal)
        let image = renderer.cgImage(for: first, dark: false, scale: 2)
        XCTAssertTrue(renderer.cgImage(for: first, dark: false, scale: 2) === image)

        for value in 0..<(MenuBarRenderer.cacheLimit * 2) {
            var other = first
            other.value = "\(value)%"
            _ = renderer.cgImage(for: other, dark: false, scale: 2)
            XCTAssertLessThanOrEqual(renderer.cachedImageCount, MenuBarRenderer.cacheLimit)
        }
        XCTAssertEqual(renderer.cachedImageCount, MenuBarRenderer.cacheLimit)
    }

    func testTheCacheKeepsTheMostRecentlyUsedImages() {
        let renderer = MenuBarRenderer()
        let kept = spec(Self.cpuText, large: false, state: .normal)
        let image = renderer.cgImage(for: kept, dark: false, scale: 2)
        for value in 0..<(MenuBarRenderer.cacheLimit - 1) {
            var other = kept
            other.value = "\(value)%"
            _ = renderer.cgImage(for: other, dark: false, scale: 2)
            _ = renderer.cgImage(for: kept, dark: false, scale: 2)
        }
        var extra = kept
        extra.value = "extra"
        _ = renderer.cgImage(for: extra, dark: false, scale: 2)
        XCTAssertTrue(renderer.cgImage(for: kept, dark: false, scale: 2) === image, "an image in use is not evicted")
    }

    /// A chart with history is drawn for each request and is not kept. A flat chart, a text and a ring are kept.
    func testAHistoryImageIsNotCachedWhileTextRingAndFlatChartsAre() {
        let renderer = MenuBarRenderer()
        let chart = spec(Self.rows[0], large: false, state: .normal)
        XCTAssertTrue(chart.hasHistory)
        _ = renderer.cgImage(for: chart, dark: false, scale: 2)
        _ = renderer.cgImage(for: chart, dark: false, scale: 2)
        XCTAssertEqual(renderer.cachedImageCount, 0, "a chart with history is not kept")
        XCTAssertEqual(renderer.drawCount, 2, "and it is drawn again for each request")

        let fused = fusedItem(up: "25", down: "3", upSamples: [0.5, 0.6], downSamples: [0.1])
        XCTAssertTrue(fused.hasHistory)
        _ = renderer.cgImage(for: fused, dark: false, scale: 2)
        XCTAssertEqual(renderer.cachedImageCount, 0, "a fused chart with history is not kept")

        let flat = MenuBarItemSpec(slot: slot(Self.rows[0]), reading: nil)
        XCTAssertFalse(flat.hasHistory)
        _ = renderer.cgImage(for: flat, dark: false, scale: 2)
        _ = renderer.cgImage(for: spec(Self.cpuText, large: false, state: .normal), dark: false, scale: 2)
        _ = renderer.cgImage(for: spec(Self.rows.first { $0.name == "cpu-ring" }!, large: false, state: .normal), dark: false, scale: 2)
        XCTAssertEqual(renderer.cachedImageCount, 3, "a flat chart, a text and a ring are kept")
    }

    /// The Settings preview is drawn for each request and kept nowhere: two requests give two images, and the cache stays empty.
    func testThePreviewImageIsMadeForEveryRequestAndNotCached() {
        let renderer = MenuBarRenderer()
        let item = spec(Self.cpuText, large: false, state: .normal)
        let first = renderer.image(for: item, dark: false)
        let second = renderer.image(for: item, dark: false)
        XCTAssertFalse(first === second, "each request makes its own image")
        XCTAssertEqual(renderer.cachedImageCount, 0, "the preview is not kept in the cache")
    }

    /// The ink of a text is measured once: the next request for the same text, font and kern is a cache hit.
    func testTheInkBoundsOfATextAreMeasuredOnce() {
        let font = NSFont.monospacedDigitSystemFont(ofSize: 11, weight: .semibold)
        let text = "ink \(UUID().uuidString)"
        let misses = MenuBarDrawing.measurementMisses
        let first = MenuBarDrawing.inkMaxX(text, font: font, fallback: -1)
        XCTAssertEqual(MenuBarDrawing.measurementMisses, misses + 1, "the first request measures the text")
        XCTAssertGreaterThan(first, 0, "the ink of the text is measured, not the fallback")
        let second = MenuBarDrawing.inkMaxX(text, font: font, fallback: -1)
        XCTAssertEqual(MenuBarDrawing.measurementMisses, misses + 1, "the second request is a cache hit")
        XCTAssertEqual(second, first)
    }

    /// An item that already shows a spec is neither drawn nor assigned again. A changed spec is drawn and assigned once.
    func testAnIdenticalSpecIsNotDrawnOrAssignedAgain() {
        let (renderer, button, content) = presenterFixtures()
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        let drawn = renderer.drawCount
        let assigned = renderer.assignmentCount
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        XCTAssertEqual(renderer.drawCount, drawn, "the same spec is not drawn again")
        XCTAssertEqual(renderer.assignmentCount, assigned, "and the button keeps its image")
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: true, state: .normal), on: button)
        XCTAssertEqual(renderer.drawCount, drawn + 1, "a changed spec is drawn once")
        XCTAssertEqual(renderer.assignmentCount, assigned + 1, "and assigned once")
    }

    /// An image with the pixels of the one shown is drawn but not assigned. The area chart draws its samples and not the level, so
    /// a new level is a new key with the same pixels.
    func testAnIdenticalFrameIsDrawnButNotAssignedAgain() {
        let (renderer, button, content) = presenterFixtures()
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        let shown = renderer.shownContents(of: button)
        let drawn = renderer.drawCount
        let assigned = renderer.assignmentCount
        let shifted = Reading(slot: 0, state: .normal, unit: row.unit, changed: true, unitLetter: nil, reasonCode: 0, value: 0, level: 0.9,
                              columns: [0.2, 0.35, 0.3, 0.6, 0.53], trayText: "53", longText: "53%")
        renderer.present(content: content, slot: slot(row), reading: shifted, on: button)
        XCTAssertEqual(renderer.drawCount, drawn + 1, "the chart is drawn on every tick")
        XCTAssertEqual(renderer.assignmentCount, assigned, "an image with the pixels shown is not assigned again")
        XCTAssertTrue(renderer.shownContents(of: button) === shown, "and the layer keeps the image it shows")

        renderer.present(content: content, slot: slot(row), reading: reading(row, large: true, state: .normal), on: button)
        XCTAssertEqual(renderer.assignmentCount, assigned + 1, "a changed frame is assigned")
        XCTAssertFalse(renderer.shownContents(of: button) === shown)
    }

    // MARK: Presenter

    private func presenterFixtures() -> (renderer: MenuBarRenderer, button: NSStatusBarButton, content: StatusItemContent) {
        let content = StatusItemContent(name: "Processor", title: "CPU 53", tooltip: "tooltip", accessibilityLabel: "Processor, 53%, Normal")
        return (MenuBarRenderer(), NSStatusBarButton(), content)
    }

    /// Puts a button in a window of its own, as the menu bar holds it. Skips the test when AppKit has no screen to make the window on.
    private func windowHolding(_ button: NSStatusBarButton) throws -> NSWindow {
        guard !NSScreen.screens.isEmpty else { throw XCTSkip("AppKit has no screen here, so no window can hold the button") }
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 200, height: 100), styleMask: [.borderless], backing: .buffered, defer: false)
        // The test owns the window through ARC. Closing it must not release it a second time, which crashes in the autorelease pool.
        window.isReleasedWhenClosed = false
        window.contentView?.addSubview(button)
        return window
    }

    /// Skips the test when the effective appearance of the button did not change after its appearance was set. Then no observer can be
    /// exercised here, and the checklist covers the change by hand.
    private func skipUnlessTheAppearanceChanged(of button: NSStatusBarButton, wasDark: Bool) throws {
        guard MenuBarRenderer.isDark(button.effectiveAppearance) != wasDark else {
            throw XCTSkip("effectiveAppearance KVO does not fire headless; checked by hand in macos-checklist.md")
        }
    }

    func testPresentPutsAnImageOnTheButtonAndLeavesTheTextToTheController() {
        let (renderer, button, content) = presenterFixtures()
        button.title = "CPU 53"
        button.setAccessibilityLabel("kept")
        button.toolTip = "kept too"
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        XCTAssertNil(button.image, "the layer carries the image, not the button")
        XCTAssertEqual(button.title, "")
        XCTAssertEqual(button.imagePosition, .imageOnly)
        XCTAssertEqual(button.accessibilityLabel(), "kept", "the renderer never touches the accessibility label")
        XCTAssertEqual(button.toolTip, "kept too")
        XCTAssertNotNil(renderer.shownContents(of: button), "the item is drawn in the token ink, not as a template")
    }

    func testPresentingTheSameContentKeepsTheSameImage() {
        let (renderer, button, content) = presenterFixtures()
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        let first = renderer.shownContents(of: button)
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        XCTAssertTrue(renderer.shownContents(of: button) === first)
    }

    func testAPendingItemShowsTheDash() {
        let (renderer, button, content) = presenterFixtures()
        renderer.present(content: content, slot: slot(Self.rows[0]), reading: nil, on: button)
        XCTAssertNotNil(renderer.shownContents(of: button))
        XCTAssertEqual(MenuBarItemSpec(slot: slot(Self.rows[0]), reading: nil).value, StatusItemTextBuilder.noValueTitle)
    }

    func testAppearanceChangeDrawsTheColoredItemAgain() {
        let (renderer, button, content) = presenterFixtures()
        button.appearance = NSAppearance(named: .aqua)
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .critical), on: button)
        let light = renderer.shownContents(of: button)
        XCTAssertNotNil(light)
        button.appearance = NSAppearance(named: .darkAqua)
        renderer.redrawAll()
        XCTAssertNotNil(renderer.shownContents(of: button))
        XCTAssertFalse(renderer.shownContents(of: button) === light, "a colored item follows the appearance")
    }

    /// A normal item is drawn again after the appearance changes from aqua to dark aqua: its ink is the ink of the appearance too.
    func testAppearanceChangeDrawsTheNormalItemAgain() {
        let (renderer, button, content) = presenterFixtures()
        button.appearance = NSAppearance(named: .aqua)
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        let light = renderer.shownContents(of: button)
        XCTAssertNotNil(light)
        button.appearance = NSAppearance(named: .darkAqua)
        renderer.redrawAll()
        XCTAssertNotNil(renderer.shownContents(of: button))
        XCTAssertFalse(renderer.shownContents(of: button) === light, "a normal item follows the appearance")
        XCTAssertTrue(renderer.observesAppearance(of: button), "a normal item observes the appearance")
    }

    /// The appearance change reaches a colored item through its observer, with the button in a window and without `redrawAll()`.
    func testAppearanceChangeInAWindowDrawsTheColoredItemAgainWithoutRedrawAll() throws {
        let (renderer, button, content) = presenterFixtures()
        let window = try windowHolding(button)
        defer { window.close() }
        button.appearance = NSAppearance(named: .aqua)
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .critical), on: button)
        let light = renderer.shownContents(of: button)
        XCTAssertNotNil(light)
        let wasDark = MenuBarRenderer.isDark(button.effectiveAppearance)
        button.appearance = NSAppearance(named: .darkAqua)
        try skipUnlessTheAppearanceChanged(of: button, wasDark: wasDark)
        RunLoop.current.run(until: Date().addingTimeInterval(0.2))
        XCTAssertFalse(renderer.shownContents(of: button) === light, "a colored item follows the appearance through its observer")
    }

    /// The same for a normal item: its ink is the ink of its appearance too, and the observer draws it again without `redrawAll()`.
    func testAppearanceChangeInAWindowDrawsTheNormalItemAgainWithoutRedrawAll() throws {
        let (renderer, button, content) = presenterFixtures()
        let window = try windowHolding(button)
        defer { window.close() }
        button.appearance = NSAppearance(named: .aqua)
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        let light = renderer.shownContents(of: button)
        XCTAssertNotNil(light)
        let wasDark = MenuBarRenderer.isDark(button.effectiveAppearance)
        button.appearance = NSAppearance(named: .darkAqua)
        try skipUnlessTheAppearanceChanged(of: button, wasDark: wasDark)
        RunLoop.current.run(until: Date().addingTimeInterval(0.2))
        XCTAssertFalse(renderer.shownContents(of: button) === light, "a normal item follows the appearance through its observer")
        XCTAssertTrue(renderer.observesAppearance(of: button), "a normal item observes the appearance")
    }

    /// Every item observes the appearance, because every item draws the ink of its appearance: the observer stays for a normal
    /// item and for a colored one alike.
    func testEveryItemObservesTheAppearance() {
        let (renderer, button, content) = presenterFixtures()
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        XCTAssertTrue(renderer.observesAppearance(of: button), "a normal item observes the appearance")
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .critical), on: button)
        XCTAssertTrue(renderer.observesAppearance(of: button), "a colored item observes the appearance")
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .warning), on: button)
        XCTAssertTrue(renderer.observesAppearance(of: button), "and keeps observing while it stays colored")
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        XCTAssertTrue(renderer.observesAppearance(of: button), "and keeps observing when it is normal again")
    }

    func testTheDiskReadAndWriteSamplesComeFromTheProvider() {
        let (renderer, button, content) = presenterFixtures()
        let row = Self.rows.first { $0.name == "disk-chart" }!
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        let withoutData = renderer.shownContents(of: button)
        renderer.diskIO = { _ in Self.io }
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        XCTAssertFalse(renderer.shownContents(of: button) === withoutData)
    }

    // MARK: Layer presentation

    /// After a presentation the button shows no image: the item is the content of a sublayer of the button.
    func testThePresentedItemIsTheContentOfASublayerOfTheButton() {
        let (renderer, button, content) = presenterFixtures()
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        XCTAssertNil(button.image, "the layer carries the image, not the button")
        XCTAssertTrue(renderer.contentLayer(of: button)?.superlayer === button.layer, "the item is a sublayer of the button")
        XCTAssertNotNil(renderer.shownContents(of: button))
    }

    /// Presenting the same spec again assigns nothing: the layer keeps the image it shows.
    func testPresentingTheSameSpecAssignsNothing() {
        let (renderer, button, content) = presenterFixtures()
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        let assigned = renderer.assignmentCount
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        XCTAssertEqual(renderer.assignmentCount, assigned, "an unchanged spec assigns no content")
    }

    /// The layer is as wide as the item shows and as tall as the art, centered vertically in the button, also after the button
    /// is resized (the frame observer lays it out again).
    func testTheLayerIsAsWideAsTheItemAndCenteredInTheButton() throws {
        let (renderer, button, content) = presenterFixtures()
        button.frame = NSRect(x: 0, y: 0, width: 40, height: 22)
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        let layer = try XCTUnwrap(renderer.contentLayer(of: button))
        let width = try XCTUnwrap(renderer.shownWidth(of: button))
        XCTAssertEqual(layer.frame.width, width, accuracy: 0.001, "as wide as the item")
        XCTAssertEqual(layer.frame.height, MenuBarDrawing.height, accuracy: 0.001, "as tall as the art")
        XCTAssertEqual(layer.frame.midY, button.bounds.midY, accuracy: 0.5, "vertically centered in the button")

        button.setFrameSize(NSSize(width: 40, height: 30))
        XCTAssertEqual(layer.frame.midY, button.bounds.midY, accuracy: 0.5, "centered again after the button is resized")
    }

    /// The content layer has no implicit animation: its contents, bounds, position, frame and contents scale change at once.
    func testTheContentLayerHasNoImplicitAnimation() throws {
        let (renderer, button, content) = presenterFixtures()
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        let layer = try XCTUnwrap(renderer.contentLayer(of: button))
        for key in ["contents", "bounds", "position", "frame", "contentsScale"] {
            XCTAssertTrue(layer.actions?[key] is NSNull, "\(key) has no animation")
        }
        // The dictionary is the table the layer reads, so the effect is checked through the lookup a change makes.
        XCTAssertTrue(layer.action(forKey: "contents") == nil || layer.action(forKey: "contents") is NSNull, "a change of the contents has no action")
        XCTAssertTrue(layer.action(forKey: "position") == nil || layer.action(forKey: "position") is NSNull, "a change of the position has no action")
    }

    /// A backing-scale change is delivered by the notification, and the renderer then looks every item up again. A headless test cannot
    /// change the scale of a window, so the item keeps its scale here: the notification keeps the image and assigns nothing. The scale
    /// change itself is a hands-on checklist item.
    func testABackingScaleChangeKeepsAnUnchangedItemWithoutAssigningIt() throws {
        let (renderer, button, content) = presenterFixtures()
        let window = try windowHolding(button)
        defer { window.close() }
        // A text item: its spec has no history, so a lookup of the same scale is a cache hit and draws nothing.
        let row = Self.cpuText
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        let shown = renderer.shownContents(of: button)
        let drawn = renderer.drawCount
        let assigned = renderer.assignmentCount

        NotificationCenter.default.post(name: NSWindow.didChangeBackingPropertiesNotification, object: nil)
        RunLoop.current.run(until: Date().addingTimeInterval(0.2))
        renderer.redrawAll()

        XCTAssertEqual(renderer.drawCount, drawn, "the cached image of the same scale is not drawn again")
        XCTAssertEqual(renderer.assignmentCount, assigned, "and the layer keeps its image")
        XCTAssertTrue(renderer.shownContents(of: button) === shown)
    }

    /// An item presented while its button has no window waits for the window: once the button gets one, the observation ends and the
    /// item takes the scale of that window. The image changes only when the two scales differ, so an assignment is expected only then.
    func testAnItemPresentedWithoutAWindowTakesTheScaleOfTheWindowWhenTheButtonGetsOne() throws {
        let (renderer, button, content) = presenterFixtures()
        let row = Self.cpuText
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        let layer = try XCTUnwrap(renderer.contentLayer(of: button))
        let fallbackScale = layer.contentsScale
        let assigned = renderer.assignmentCount
        XCTAssertNil(button.window)
        XCTAssertTrue(renderer.observesWindow(of: button), "without a window the item waits for one")

        let window = try windowHolding(button)
        defer { window.close() }
        XCTAssertFalse(renderer.observesWindow(of: button), "the observation ends once the button has a window")
        XCTAssertEqual(layer.contentsScale, window.backingScaleFactor, accuracy: 0.001, "the layer has the scale of the window")
        if fallbackScale != window.backingScaleFactor {
            XCTAssertGreaterThan(renderer.assignmentCount, assigned, "an image at the other scale is assigned")
        }
    }

    /// The length of an item is its shown width plus the inset of its button; the layer sits half the inset from the left edge.
    func testTheItemLengthIsTheShownWidthPlusTheInset() throws {
        let (renderer, button, content) = presenterFixtures()
        XCTAssertNil(renderer.itemLength(of: button), "nothing is shown, so there is no length")
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
    /// With another display that can show a copy, a changed item asks AppKit for a display of the button. The same spec asks nothing.
    func testAChangedItemRequestsADisplayForTheCopyOnAnotherDisplay() {
        let (renderer, button, content) = presenterFixtures()
        renderer.showsOnOtherDisplays = { true }
        let row = Self.rows[0]
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        XCTAssertEqual(renderer.replicaRefreshCount, 1, "the first presentation requests a display of the button")
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        XCTAssertEqual(renderer.replicaRefreshCount, 1, "an unchanged spec requests no display")
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .critical), on: button)
        XCTAssertEqual(renderer.replicaRefreshCount, 2, "a changed item requests a display of the button")
    }

    /// With a single display no copy exists on another display, so the layer alone shows a change and no display is requested.
    func testNoDisplayIsRequestedWithASingleDisplay() {
        let (renderer, button, content) = presenterFixtures()
        renderer.showsOnOtherDisplays = { false }
        let row = Self.rows[0]
        let assigned = renderer.assignmentCount
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .normal), on: button)
        renderer.present(content: content, slot: slot(row), reading: reading(row, large: false, state: .critical), on: button)
        XCTAssertEqual(renderer.replicaRefreshCount, 0, "a single display requests no display of the button")
        XCTAssertEqual(renderer.assignmentCount, assigned + 2, "both changes are still assigned to the layer")
    }

        let width = try XCTUnwrap(renderer.shownWidth(of: button))
        let length = try XCTUnwrap(renderer.itemLength(of: button))
        XCTAssertGreaterThanOrEqual(length, width)
        let layer = try XCTUnwrap(renderer.contentLayer(of: button))
        XCTAssertEqual(length, width + 2 * layer.frame.minX, accuracy: 0.001, "the inset is split evenly on both sides")
    }

    // MARK: Charts (one component, one width)

    private func diskChart(write: [Float]?, read: [Float]?, state: ReadingState = .normal, reading: Bool = true) -> MenuBarItemSpec {
        let slot = LayoutSlot(slot: 0, indicator: "disk:0", label: "SSD", style: "chart", module: "disk", gpuSlot: nil, alertColor: true)
        let value = Reading(slot: 0, state: state, unit: .percent, changed: true, unitLetter: nil, reasonCode: state == .unavailable ? 2 : 0, value: 0, level: 0.88, columns: [0.8, 0.84, 0.86, 0.9, 0.88], trayText: "88", longText: "88%")
        let io = write.flatMap { write in read.map { MenuBarDiskIO(read: $0, write: write) } }
        return MenuBarItemSpec(slot: slot, reading: reading ? value : nil, io: io)
    }

    /// A fused network item with the given tray texts and unit letters.
    private func fusedItem(up: String?, down: String?, letter: Character = "K", upSamples: [Float]? = nil, downSamples: [Float]? = nil, style: String = "chart") -> MenuBarItemSpec {
        func slot(_ number: Int, _ indicator: String) -> LayoutSlot {
            LayoutSlot(slot: number, indicator: indicator, label: "X", style: style, module: "net", gpuSlot: nil, alertColor: true)
        }
        func reading(_ number: Int, _ tray: String?) -> Reading? {
            guard let tray else { return nil }
            return Reading(slot: number, state: .noThresholds, unit: .bytesPerSecond, changed: true, unitLetter: letter, reasonCode: 0, value: 0, level: 0.5, columns: [0, 0, 0, 0, 0], trayText: tray, longText: tray)
        }
        let n = MenuBarItemSpec.chartSamples
        return MenuBarItemSpec(fused: FusedNetworkItem(upload: slot(0, "net.up"), uploadReading: reading(0, up), download: slot(1, "net.down"), downloadReading: reading(1, down),
                                                       uploadSamples: upSamples ?? Self.wave(n, 0.4, 0.8, 0.3), downloadSamples: downSamples ?? Self.wave(n, 0.3, 0.7, 1.7)))
    }

    /// The pixel columns of the chart of an item and the row ranges above, on and below its axis (2x bitmap, row 0 at the top).
    private func chartRegions(of spec: MenuBarItemSpec) throws -> (columns: Range<Int>, above: Range<Int>, axis: Range<Int>, below: Range<Int>) {
        let frame = try XCTUnwrap(MenuBarDrawing.chartFrame(of: spec))
        // The box runs from 1 pt to 17 pt; the axis is the 1 pt band around 9 pt. A pixel of margin keeps the rounded corners out.
        return (Int(frame.x * 2) + 2..<Int((frame.x + frame.width) * 2) - 2, 4..<16, 17..<19, 21..<32)
    }

    /// Alpha of the track alone and of the lightest ink: above one the other, a pixel shows a series.
    private static let trackAlpha = 100

    func testTheMirroredChartDrawsTheWriteAboveAndTheReadBelowTheAxis() throws {
        let high = [Float](repeating: 0.9, count: MenuBarItemSpec.chartSamples)
        let none = [Float](repeating: 0, count: MenuBarItemSpec.chartSamples)
        let writeOnly = diskChart(write: high, read: none)
        let readOnly = diskChart(write: none, read: high)
        let both = diskChart(write: high, read: high)
        let writeRegions = try chartRegions(of: writeOnly)

        let writeBits = try bitmap(of: writeOnly)
        XCTAssertGreaterThan(Int(writeBits.maxAlpha(columns: writeRegions.columns, rows: writeRegions.above)), 200, "the write is ink above the axis")
        XCTAssertLessThan(Int(writeBits.maxAlpha(columns: writeRegions.columns, rows: writeRegions.below)), Self.trackAlpha, "nothing below the axis for a write alone")

        let readBits = try bitmap(of: readOnly)
        XCTAssertLessThan(Int(readBits.maxAlpha(columns: writeRegions.columns, rows: writeRegions.above)), Self.trackAlpha, "nothing above the axis for a read alone")
        XCTAssertGreaterThan(Int(readBits.maxAlpha(columns: writeRegions.columns, rows: writeRegions.below)), Self.trackAlpha, "the read is ink below the axis")

        // Distinct ink: the second series is dimmer than the first, so they read apart in one ink.
        let bothBits = try bitmap(of: both)
        let above = Int(bothBits.maxAlpha(columns: writeRegions.columns, rows: writeRegions.above))
        let below = Int(bothBits.maxAlpha(columns: writeRegions.columns, rows: writeRegions.below))
        XCTAssertGreaterThan(above, below + 40, "above \(above), below \(below)")
        XCTAssertGreaterThan(below, Self.trackAlpha)
    }

    func testTheFusedChartDrawsTheUploadAboveAndTheDownloadBelowTheAxis() throws {
        let high = [Float](repeating: 0.9, count: MenuBarItemSpec.chartSamples)
        let none = [Float](repeating: 0, count: MenuBarItemSpec.chartSamples)
        let upload = fusedItem(up: "25", down: "0", upSamples: high, downSamples: none)
        let download = fusedItem(up: "0", down: "25", upSamples: none, downSamples: high)
        let regions = try chartRegions(of: upload)
        let uploadBits = try bitmap(of: upload)
        XCTAssertGreaterThan(Int(uploadBits.maxAlpha(columns: regions.columns, rows: regions.above)), 200)
        XCTAssertLessThan(Int(uploadBits.maxAlpha(columns: regions.columns, rows: regions.below)), Self.trackAlpha)
        let downloadBits = try bitmap(of: download)
        XCTAssertLessThan(Int(downloadBits.maxAlpha(columns: regions.columns, rows: regions.above)), Self.trackAlpha)
        XCTAssertGreaterThan(Int(downloadBits.maxAlpha(columns: regions.columns, rows: regions.below)), Self.trackAlpha)
    }

    /// The style `text` of the fused network item is the two lines alone: no chart, and no room reserved for one.
    func testTheFusedItemInTextStyleDrawsNoChartAndIsNarrower() throws {
        let chart = fusedItem(up: "181", down: "999", letter: "M", style: "chart")
        let text = fusedItem(up: "181", down: "999", letter: "M", style: "text")
        XCTAssertEqual(text.style, .text)
        XCTAssertTrue(text.fused)
        XCTAssertTrue(text.above.isEmpty && text.below.isEmpty, "a text item carries no chart series")
        XCTAssertNil(MenuBarDrawing.chartFrame(of: text), "no chart frame in text style")
        XCTAssertNotNil(MenuBarDrawing.chartFrame(of: chart))
        let narrower = MenuBarDrawing.measure(chart) - MenuBarDrawing.measure(text)
        XCTAssertEqual(narrower, MenuBarDrawing.chartWidth + 5, accuracy: 0.01, "the chart and its gap are gone")
        // The fixed width of the text-only layout: the arrow room and the standard value column.
        let column = try XCTUnwrap(MenuBarDrawing.valueColumn(of: text))
        XCTAssertEqual(MenuBarDrawing.measure(text), column.x + column.width, accuracy: 0.01)

        // No ink at the right of the text: every column after the value column is empty.
        let bits = try bitmap(of: text)
        let edge = Int(((column.x + column.width) * 2).rounded())
        XCTAssertLessThanOrEqual(bits.width, edge + 2, "the image ends with the text")
        let chartBits = try bitmap(of: chart)
        let chartFrame = try XCTUnwrap(MenuBarDrawing.chartFrame(of: chart))
        XCTAssertGreaterThan(Int(chartBits.maxAlpha(columns: Int(chartFrame.x * 2)..<chartBits.width, rows: 0..<chartBits.height)), Self.trackAlpha, "the chart style does draw ink at the right")
        XCTAssertEqual(Int(bits.maxAlpha(columns: edge..<max(edge, bits.width), rows: 0..<bits.height)), 0)
        XCTAssertNotEqual(bits.width, chartBits.width)
    }

    /// Any style but `text` keeps the chart on the fused item (the core offers `chart` and `text` for the network only).
    func testTheFusedItemFollowsTheStyleOfTheFirstSlot() {
        XCTAssertNotNil(MenuBarDrawing.chartFrame(of: fusedItem(up: "1", down: "1", style: "chart")))
        XCTAssertNotNil(MenuBarDrawing.chartFrame(of: fusedItem(up: "1", down: "1", style: "columns")), "an old stored token is the chart")
        XCTAssertNil(MenuBarDrawing.chartFrame(of: fusedItem(up: "1", down: "1", style: "text")))
        XCTAssertNotEqual(fusedItem(up: "1", down: "1", style: "text"), fusedItem(up: "1", down: "1", style: "chart"), "the style is part of the cache key")
    }

    /// The SSD item in `text` style draws no chart either, whatever disk samples it was given.
    func testTheDiskItemInTextStyleDrawsNoChart() throws {
        let slot = LayoutSlot(slot: 0, indicator: "disk:0", label: "SSD", style: "text", module: "disk", gpuSlot: nil, alertColor: true)
        let reading = Reading(slot: 0, state: .normal, unit: .percent, changed: true, unitLetter: nil, reasonCode: 0, value: 0, level: 0.88, columns: [0.8, 0.84, 0.86, 0.9, 0.88], trayText: "88", longText: "88%")
        let text = MenuBarItemSpec(slot: slot, reading: reading, io: Self.io)
        XCTAssertEqual(text.chart, .area)
        XCTAssertTrue(text.above.isEmpty && text.below.isEmpty)
        XCTAssertNil(MenuBarDrawing.chartFrame(of: text))
        let chart = diskChart(write: [0.5], read: [0.5])
        XCTAssertLessThan(MenuBarDrawing.measure(text), MenuBarDrawing.measure(chart))
        let bits = try bitmap(of: text)
        let column = try XCTUnwrap(MenuBarDrawing.valueColumn(of: text))
        let edge = Int(((column.x + column.width) * 2).rounded())
        XCTAssertEqual(Int(bits.maxAlpha(columns: edge..<max(edge, bits.width), rows: 0..<bits.height)), 0, "nothing at the right of the text")
    }

    func testTheMirroredChartIsFlatWithoutHistoryAndEmptyWhenUnavailable() throws {
        let flatSpecs = [
            diskChart(write: nil, read: nil),
            diskChart(write: [0, 0, 0], read: [0, 0, 0]),
            fusedItem(up: "0", down: "0", upSamples: [], downSamples: []),
        ]
        for spec in flatSpecs {
            let regions = try chartRegions(of: spec)
            let bits = try bitmap(of: spec)
            XCTAssertLessThan(Int(bits.maxAlpha(columns: regions.columns, rows: regions.above)), Self.trackAlpha, "flat: nothing above")
            XCTAssertLessThan(Int(bits.maxAlpha(columns: regions.columns, rows: regions.below)), Self.trackAlpha, "flat: nothing below")
            XCTAssertGreaterThan(Int(bits.maxAlpha(columns: regions.columns, rows: regions.axis)), Self.trackAlpha, "flat: the axis is drawn")
        }
        for spec in [diskChart(write: nil, read: nil, state: .unavailable), diskChart(write: [0.9], read: [0.9], reading: false), fusedItem(up: nil, down: nil)] {
            let regions = try chartRegions(of: spec)
            let bits = try bitmap(of: spec)
            XCTAssertEqual(spec.look, .unavailable)
            for rows in [regions.above, regions.axis, regions.below] {
                XCTAssertLessThan(Int(bits.maxAlpha(columns: regions.columns, rows: rows)), Self.trackAlpha, "unavailable: the track only")
            }
        }
    }

    /// The label and the value of an SSD item stay as they were: the chart replaced the old read and write columns only.
    func testTheDiskItemKeepsItsLabelAndUsedPercentage() throws {
        let spec = diskChart(write: [0.5, 0.2], read: [0.1, 0.9])
        XCTAssertEqual(spec.label, "SSD")
        XCTAssertEqual(spec.value, "88%")
        let plain = MenuBarItemSpec(slot: LayoutSlot(slot: 0, indicator: "cpu", label: "SSD", style: "chart", module: "cpu", gpuSlot: nil, alertColor: true), reading: nil)
        XCTAssertEqual(MenuBarDrawing.measure(spec), MenuBarDrawing.measure(plain), "the same width as the single chart item with that label")
        XCTAssertEqual(spec.chart, .mirrored)
        XCTAssertEqual(plain.chart, .area)
        // The write is above, the read below; both are the last samples, newest last, padded with zeros on the left.
        XCTAssertEqual(spec.above.suffix(2), [32, 13])
        XCTAssertEqual(spec.below.suffix(2), [6, 58])
        XCTAssertEqual(spec.above.count, MenuBarItemSpec.chartSamples)
        XCTAssertEqual(spec.below.count, MenuBarItemSpec.chartSamples)
    }

    /// A stored `bars`, `columns` or `read_write` draws as the chart: the same pixels as `chart`. The chart has history, so its
    /// image is not kept and the comparison is of the pixels, not of the image object.
    func testTheStoredBarChartStylesDrawAsTheChart() throws {
        for (indicator, module, io) in [("cpu", "cpu", false), ("mem", "mem", false), ("disk:0", "disk", true)] {
            func item(_ style: String) -> MenuBarItemSpec {
                let slot = LayoutSlot(slot: 0, indicator: indicator, label: "LBL", style: style, module: module, gpuSlot: nil, alertColor: true)
                let reading = Reading(slot: 0, state: .normal, unit: .percent, changed: true, unitLetter: nil, reasonCode: 0, value: 0, level: 0.5, columns: [0.1, 0.2, 0.3, 0.4, 0.5], trayText: "53", longText: "53%")
                return MenuBarItemSpec(slot: slot, reading: reading, io: io ? Self.io : nil)
            }
            let chart = item("chart")
            XCTAssertEqual(chart.style, .chart)
            let chartPixels = try bitmap(of: chart).alpha
            for stored in ["bars", "columns", "read_write"] {
                let alias = item(stored)
                XCTAssertEqual(alias, chart, "\(indicator) \(stored)")
                let aliasPixels = try bitmap(of: alias).alpha
                XCTAssertEqual(aliasPixels, chartPixels, "\(indicator) \(stored): the same pixels")
            }
        }
    }

    /// Every style of every indicator: the items that have a chart have the one chart width and the one gap before it.
    func testEveryChartHasTheSameWidthAndTheSameGap() throws {
        let styles = ["chart", "bars", "columns", "read_write", "ring", "glyph", "text"]
        var charts = 0
        var specs: [(name: String, spec: MenuBarItemSpec, hasChart: Bool)] = []
        for (module, indicator) in Self.moduleIndicators {
            let unit: ReadingUnit = indicator.hasPrefix("net.") ? .bytesPerSecond : (indicator == "tmp" || indicator == "gtp" ? .celsius : .percent)
            for style in styles {
                for text in [unit == .bytesPerSecond ? "25K" : "53%", unit == .bytesPerSecond ? "999M" : "100%"] {
                    specs.append(("\(indicator) \(style) \(text)", fitSpec(indicator: indicator, module: module, style: style, unit: unit, text: text), MenuBarItemSpec.Style(stored: style) == .chart))
                }
                specs.append(("\(indicator) \(style) pending", MenuBarItemSpec(slot: LayoutSlot(slot: 0, indicator: indicator, label: "LBL", style: style, module: module, gpuSlot: nil, alertColor: true), reading: nil), MenuBarItemSpec.Style(stored: style) == .chart))
            }
        }
        for (up, down) in [("0", "0"), ("9", "53"), ("100", "999")] {
            specs.append(("fused \(up) \(down)", fusedItem(up: up, down: down), true))
        }
        specs.append(("fused unavailable", fusedItem(up: nil, down: nil), true))
        specs.append(("ssd with history", diskChart(write: [0.3, 0.5], read: [0.1, 0.2]), true))
        for (name, spec, hasChart) in specs {
            guard let frame = MenuBarDrawing.chartFrame(of: spec) else {
                XCTAssertFalse(hasChart, "\(name): a chart item has a chart frame")
                continue
            }
            XCTAssertTrue(hasChart, name)
            charts += 1
            XCTAssertEqual(frame.width, MenuBarDrawing.chartWidth, name)
            XCTAssertEqual(frame.gap, MenuBarDrawing.visibleGap, name)
            XCTAssertEqual(frame.x + frame.width, MenuBarDrawing.measure(spec), accuracy: 0.001, "\(name): the chart ends the item")
        }
        XCTAssertGreaterThan(charts, 40)
        XCTAssertEqual(MenuBarDrawing.chartWidth, 32, "the width of the chart style before the change")
    }

    // MARK: The fused network item

    private func fusedValueTexts() -> [(up: String?, down: String?)] {
        [("0", "0"), ("9", "9"), ("53", "53"), ("100", "100"), ("25", "3"), (nil, nil)]
    }

    func testTheFusedItemIsTheLabelessStackPlusTheChart() throws {
        let expected = MenuBarDrawing.fusedArrowRoom + MenuBarDrawing.reservedValueWidth(unit: .rate, side: false) + MenuBarDrawing.visibleGap + MenuBarDrawing.chartWidth
        let renderer = MenuBarRenderer()
        var widths = Set<CGFloat>()
        for (up, down) in fusedValueTexts() {
            for letter in ["K", "M", "G"] as [Character] {
                let spec = fusedItem(up: up, down: down, letter: letter)
                XCTAssertEqual(MenuBarDrawing.measure(spec), expected, accuracy: 0.001, "\(up ?? "nil") \(down ?? "nil") \(letter)")
                widths.insert(renderer.image(for: spec, dark: false).size.width)
            }
        }
        XCTAssertEqual(widths, [ceil(expected)], "the image width never depends on the values or on the availability")
        // No label line: the fused item has no label.
        XCTAssertEqual(fusedItem(up: "1", down: "1").label, "")
        // The stack of a single network item is a different width (it has a label and no arrows beside the values).
        let single = MenuBarItemSpec(slot: LayoutSlot(slot: 0, indicator: "net.up", label: "UP", style: "chart", module: "net", gpuSlot: nil, alertColor: true), reading: nil, networkName: "UPL")
        XCTAssertEqual(MenuBarDrawing.measure(fusedItem(up: "1", down: "1")) - MenuBarDrawing.measure(single), MenuBarDrawing.fusedArrowRoom, accuracy: 0.001)
    }

    func testTheFusedValuesAreRightAlignedInTheStandardValueColumn() throws {
        let cpu = fitSpec(indicator: "cpu", module: "cpu", style: "chart", unit: .percent, text: "53%")
        let standard = try XCTUnwrap(MenuBarDrawing.valueColumn(of: cpu))
        for (up, down) in fusedValueTexts() where up != nil {
            let spec = fusedItem(up: up, down: down)
            let column = try XCTUnwrap(MenuBarDrawing.valueColumn(of: spec))
            XCTAssertEqual(column.width, standard.width, accuracy: 0.001, "the standard value column")
            XCTAssertFalse(column.side)
            let bits = try bitmap(of: spec)
            let edge = Int(((column.x + column.width) * 2).rounded())
            let before = 0..<Int((column.x * 2).rounded())
            for (name, rows) in [("upload", 1..<17), ("download", 19..<35)] {
                let inkInColumn = try XCTUnwrap(bits.inkExtent(columns: Int(column.x * 2)..<(edge + 2), rows: rows), "\(name) value ink")
                XCTAssertEqual(CGFloat(inkInColumn.last + 1) / 2, column.x + column.width, accuracy: 0.5, "\(name) \(up ?? "")/\(down ?? ""): right edge of the value")
                XCTAssertNotNil(bits.inkExtent(columns: before, rows: rows), "\(name): the arrow is at the left of the value")
            }
        }
    }

    func testTheFusedItemShowsTheUploadFirstAndTheDownloadSecond() throws {
        let spec = fusedItem(up: "181", down: "3")
        XCTAssertEqual(spec.value, "181K")
        XCTAssertEqual(spec.secondValue, "3K")
        XCTAssertEqual(spec.above.count, MenuBarItemSpec.chartSamples)
        // A long upload takes more of the first line than a short download takes of the second.
        let bits = try bitmap(of: spec)
        let column = try XCTUnwrap(MenuBarDrawing.valueColumn(of: spec))
        let first = try XCTUnwrap(bits.inkExtent(columns: Int(column.x * 2)..<Int((column.x + column.width) * 2) + 2, rows: 1..<17))
        let second = try XCTUnwrap(bits.inkExtent(columns: Int(column.x * 2)..<Int((column.x + column.width) * 2) + 2, rows: 19..<35))
        XCTAssertLessThan(first.first, second.first, "181K is wider than 3K")
    }

    func testAnUnavailableFusedItemShowsDashesAndTheLookOfTheWorseOfTwo() {
        let none = fusedItem(up: nil, down: nil)
        XCTAssertEqual(none.look, .unavailable)
        XCTAssertEqual(none.value, StatusItemTextBuilder.noValueTitle)
        XCTAssertEqual(none.secondValue, StatusItemTextBuilder.noValueTitle)
        XCTAssertEqual(fusedItem(up: "5", down: nil).look, .normal, "one reading is enough to draw")
        XCTAssertEqual(fusedItem(up: "5", down: "5").look, .normal, "the rates have no thresholds, so no alert color")
    }

    func testTheFusedItemFollowsTheWorseLookOfItsTwoReadings() {
        func slot(_ number: Int, _ indicator: String, alert: Bool = true) -> LayoutSlot {
            LayoutSlot(slot: number, indicator: indicator, label: "X", style: "chart", module: "net", gpuSlot: nil, alertColor: alert)
        }
        func reading(_ number: Int, _ state: ReadingState) -> Reading {
            Reading(slot: number, state: state, unit: .bytesPerSecond, changed: true, unitLetter: "K", reasonCode: 0, value: 0, level: 0.5, columns: [0, 0, 0, 0, 0.5], trayText: "9", longText: "9")
        }
        let warn = MenuBarItemSpec(fused: FusedNetworkItem(upload: slot(0, "net.up"), uploadReading: reading(0, .normal), download: slot(1, "net.down"), downloadReading: reading(1, .warning)))
        let crit = MenuBarItemSpec(fused: FusedNetworkItem(upload: slot(0, "net.up"), uploadReading: reading(0, .critical), download: slot(1, "net.down"), downloadReading: reading(1, .warning)))
        let off = MenuBarItemSpec(fused: FusedNetworkItem(upload: slot(0, "net.up", alert: false), uploadReading: reading(0, .critical), download: slot(1, "net.down", alert: false), downloadReading: reading(1, .critical)))
        XCTAssertEqual(warn.look, .warning)
        XCTAssertEqual(crit.look, .critical)
        XCTAssertEqual(off.look, .normal, "the alert color is off")
    }

    func testPresentingTheFusedItemPutsOneImageOnTheButton() {
        let renderer = MenuBarRenderer()
        let button = NSStatusBarButton()
        let spec = fusedItem(up: "25", down: "3")
        let item = FusedNetworkItem(upload: LayoutSlot(slot: 0, indicator: "net.up", label: "UP", style: "chart", module: "net", gpuSlot: nil, alertColor: true),
                                    uploadReading: nil,
                                    download: LayoutSlot(slot: 1, indicator: "net.down", label: "DN", style: "text", module: "net", gpuSlot: nil, alertColor: true),
                                    downloadReading: nil)
        let content = StatusItemContent(name: "Rede", title: "t", tooltip: "t", accessibilityLabel: "a")
        renderer.present(fused: item, content: content, on: button)
        XCTAssertNil(button.image, "the layer carries the image, not the button")
        XCTAssertNotNil(renderer.shownContents(of: button))
        XCTAssertEqual(renderer.shownWidth(of: button), MenuBarDrawing.width(of: spec))
        XCTAssertEqual(button.imagePosition, .imageOnly)
        XCTAssertEqual(button.title, "")
    }

    /// One resolution for every chart of the menu bar: six times the five samples of the first version, at the same width.
    func testEveryChartUsesTheOneSampleCountAtTheSameWidth() throws {
        XCTAssertEqual(MenuBarItemSpec.chartSamples, 30, "the one resolution")
        XCTAssertEqual(MenuBarItemSpec.chartSamples, 6 * 5, "six times the five samples of the first version")
        XCTAssertEqual(DiskIOProvider.bars, UInt32(MenuBarItemSpec.chartSamples), "the disk chart asks the core for one bar per point")
        XCTAssertEqual(NetworkRateHistory().capacity, MenuBarItemSpec.chartSamples, "the shell keeps one rate per point")
        XCTAssertEqual(SampleRing().capacity, MenuBarItemSpec.chartSamples)
        XCTAssertEqual(MenuBarDrawing.chartWidth, 32, "the width of the chart did not change")
        let n = MenuBarItemSpec.chartSamples
        // The area chart of every module that draws one, with and without the history of the shell.
        for (module, indicator) in [("cpu", "cpu"), ("gpu", "gpu"), ("mem", "mem"), ("tmp", "tmp"), ("net", "net.down"), ("net", "net.up")] {
            for levels in [[Float](), [0.5], Self.levels(ending: 0.4), [Float](repeating: 0.5, count: 100)] {
                let slot = LayoutSlot(slot: 0, indicator: indicator, label: "X", style: "chart", module: module, gpuSlot: nil, alertColor: true)
                let reading = Reading(slot: 0, state: .normal, unit: .percent, changed: true, unitLetter: nil, reasonCode: 0, value: 0, level: 0.5, columns: [0.1, 0.2, 0.3, 0.4, 0.5], trayText: "50", longText: "50%")
                let spec = MenuBarItemSpec(slot: slot, reading: reading, levels: levels)
                XCTAssertEqual(spec.columns.count, n, "\(indicator) with \(levels.count) levels draws \(n) points")
                XCTAssertEqual(MenuBarDrawing.chartFrame(of: spec)?.width, MenuBarDrawing.chartWidth)
            }
        }
        // Each series of the mirrored charts.
        for count in [1, 12, 36, 100] {
            let samples = [Float](repeating: 0.5, count: count)
            let disk = diskChart(write: samples, read: samples)
            XCTAssertEqual(disk.above.count, n, "a disk with \(count) samples draws \(n) points")
            XCTAssertEqual(disk.below.count, n)
            let fused = fusedItem(up: "1", down: "1", upSamples: samples, downSamples: samples)
            XCTAssertEqual(fused.above.count, n)
            XCTAssertEqual(fused.below.count, n)
        }
        XCTAssertEqual(diskChart(write: nil, read: nil).above.count, 0, "no history: no points, the chart is flat")
        // Fixed width: the same item width for any number of samples, and for no history.
        let widths = Set([[], [0.5], [Float](repeating: 0.5, count: 100)].map { MenuBarDrawing.measure(diskChart(write: $0, read: $0)) })
        XCTAssertEqual(widths.count, 1)
    }

    /// The ring that keeps the history never grows: it holds the last `capacity` values, oldest first, and costs one slot each.
    func testTheSampleRingIsBoundedAndKeepsTheNewestValues() {
        var ring = SampleRing()
        XCTAssertTrue(ring.isEmpty)
        for value in 0..<100 { ring.push(Float(value)) }
        XCTAssertEqual(ring.count, MenuBarItemSpec.chartSamples)
        XCTAssertEqual(ring.values.first, Float(100 - MenuBarItemSpec.chartSamples))
        XCTAssertEqual(ring.values.last, 99)
        ring.push(.nan)
        ring.push(-4)
        XCTAssertEqual(ring.values.suffix(2), [0, 0], "a value that is not a usable number counts as zero")
        var levels = ChartLevels()
        let reading = Reading(slot: 0, state: .normal, unit: .percent, changed: true, unitLetter: nil, reasonCode: 0, value: 0, level: 0.9, columns: [0.1, 0.2, 0.3, 0.4, 0.5], trayText: "9", longText: "9%")
        levels.add(reading)
        XCTAssertEqual(levels.values, [0.1, 0.2, 0.3, 0.4, 0.5], "the first reading seeds the ring with its five samples")
        levels.add(reading)
        XCTAssertEqual(levels.values.last, 0.9, "a later reading adds its level")
    }

    /// The finer chart is made of distinct pixels: a series that alternates high and low every point shows one peak per high
    /// point at 2x (the 2x bitmap has 64 columns for the 30 points of the disk).
    func testTheFinerChartShowsEachPoint() throws {
        let samples = (0..<MenuBarItemSpec.chartSamples).map { $0 % 2 == 0 ? Float(0.9) : 0.1 }
        let spec = diskChart(write: samples, read: [Float](repeating: 0, count: MenuBarItemSpec.chartSamples))
        let bits = try bitmap(of: spec)
        let regions = try chartRegions(of: spec)
        // The ink in each pixel column of the area above the axis.
        let mass = regions.columns.map { column in (3..<17).reduce(0) { $0 + Int(bits.alpha[$1 * bits.width + column]) } }
        var peaks = 0
        for index in 1..<(mass.count - 1) where mass[index] > mass[index - 1] + 20 && mass[index] >= mass[index + 1] {
            peaks += 1
        }
        XCTAssertGreaterThanOrEqual(peaks, 11, "one peak for each of the 15 high points, less the ones the pixel grid merges: \(peaks)")
    }

    // MARK: Chart goldens

    private static let chartRows: [(name: String, specs: [(MenuBarRendererTests) -> MenuBarItemSpec])] = [
        ("cpu-chart", [
            { $0.fitSpec(indicator: "cpu", module: "cpu", style: "chart", unit: .percent, text: "53%") },
            { $0.fitSpec(indicator: "cpu", module: "cpu", style: "chart", unit: .percent, text: "100%") },
            { $0.fitSpec(indicator: "cpu", module: "cpu", style: "chart", unit: .percent, text: "53%", state: .unavailable) },
        ]),
        ("ssd-chart", [
            { $0.diskChart(write: MenuBarRendererTests.io.write, read: MenuBarRendererTests.io.read) },
            { $0.diskChart(write: nil, read: nil) },
            { $0.diskChart(write: nil, read: nil, state: .unavailable) },
        ]),
        ("net-fused", [
            { $0.fusedItem(up: "25", down: "3") },
            { $0.fusedItem(up: "181", down: "999", letter: "M", upSamples: MenuBarRendererTests.wave(MenuBarItemSpec.chartSamples, 0.8, 0.9, 0.9), downSamples: MenuBarRendererTests.wave(MenuBarItemSpec.chartSamples, 0.6, 0.9, 2.2)) },
            { $0.fusedItem(up: "0", down: "0", upSamples: [], downSamples: []) },
            { $0.fusedItem(up: nil, down: nil) },
        ]),
        ("net-single-chart", [
            { $0.fitSpec(indicator: "net.down", module: "net", style: "chart", unit: .bytesPerSecond, text: "25K") },
            { $0.fitSpec(indicator: "net.up", module: "net", style: "chart", unit: .bytesPerSecond, text: "999M") },
        ]),
    ]

    func testGoldenChartItems() throws {
        for dark in [false, true] {
            let rows = Self.chartRows.map { row in row.specs.map { $0(self) } }
            let sheet = try composeSheet(rows: rows, cellWidth: 110, dark: dark, scale: 2)
            try assertGolden(sheet, named: "chart-items-\(dark ? "dark" : "light")@2x", scale: 2, rowNames: Self.chartRows.map(\.name))
        }
    }
}
