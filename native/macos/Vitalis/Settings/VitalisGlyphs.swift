import AppKit
import SwiftUI

// The glyphs of the settings window, drawn in code from the 16 px glyphs of the design package (MacSettings preview and
// WindowsSettings preview: gear, menubar, disk, sliders, info and drag) and from the app logo (`vitalis-app-macos.svg`).
// Code is the lightest way to ship them: no image file, no asset catalog, no decoding, and they scale without blur.
// The system icons of Apple apps are not used (design package, "Não faça").

/// A glyph of the 16 px grid.
enum VitalisGlyph: Equatable {
    case gear
    case menuBar
    case disk
    case sliders
    case info
    case drag

    /// The size of the grid the coordinates below belong to.
    static let grid: CGFloat = 16

    /// Draws the glyph into `context`. `scale` is the size of one grid unit; `knockout` paints the knobs of the sliders.
    func draw(in context: inout GraphicsContext, scale: CGFloat, ink: Color, knockout: Color) {
        let ink = GraphicsContext.Shading.color(ink)
        func rect(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat) -> CGRect {
            CGRect(x: x * scale, y: y * scale, width: w * scale, height: h * scale)
        }
        func line(_ a: CGPoint, _ b: CGPoint) -> Path {
            var path = Path()
            path.move(to: CGPoint(x: a.x * scale, y: a.y * scale))
            path.addLine(to: CGPoint(x: b.x * scale, y: b.y * scale))
            return path
        }
        func circle(_ cx: CGFloat, _ cy: CGFloat, _ r: CGFloat) -> Path {
            Path(ellipseIn: rect(cx - r, cy - r, 2 * r, 2 * r))
        }
        let hairline = StrokeStyle(lineWidth: scale)
        switch self {
        case .gear:
            context.stroke(circle(8, 8, 4), with: ink, style: hairline)
            context.stroke(circle(8, 8, 1.5), with: ink, style: hairline)
            let spokes: [(CGPoint, CGPoint)] = [
                (CGPoint(x: 8, y: 1), CGPoint(x: 8, y: 3.5)), (CGPoint(x: 8, y: 12.5), CGPoint(x: 8, y: 15)),
                (CGPoint(x: 1, y: 8), CGPoint(x: 3.5, y: 8)), (CGPoint(x: 12.5, y: 8), CGPoint(x: 15, y: 8)),
                (CGPoint(x: 3, y: 3), CGPoint(x: 4.8, y: 4.8)), (CGPoint(x: 11.2, y: 11.2), CGPoint(x: 13, y: 13)),
                (CGPoint(x: 13, y: 3), CGPoint(x: 11.2, y: 4.8)), (CGPoint(x: 4.8, y: 11.2), CGPoint(x: 3, y: 13)),
            ]
            for (a, b) in spokes { context.stroke(line(a, b), with: ink, style: StrokeStyle(lineWidth: 1.6 * scale)) }
        case .menuBar:
            context.stroke(Path(roundedRect: rect(1.5, 2.5, 13, 11), cornerRadius: 1.5 * scale), with: ink, style: hairline)
            context.stroke(line(CGPoint(x: 1.5, y: 5.5), CGPoint(x: 14.5, y: 5.5)), with: ink, style: hairline)
            context.fill(Path(rect(9, 3.5, 4, 1)), with: ink)
        case .disk:
            context.stroke(Path(rect(1.5, 4.5, 13, 7)), with: ink, style: hairline)
            context.stroke(line(CGPoint(x: 3.5, y: 8.5), CGPoint(x: 8.5, y: 8.5)), with: ink, style: hairline)
            context.fill(Path(rect(11, 8, 2, 1)), with: ink)
        case .sliders:
            context.stroke(line(CGPoint(x: 1.5, y: 4.5), CGPoint(x: 14.5, y: 4.5)), with: ink, style: hairline)
            context.stroke(line(CGPoint(x: 1.5, y: 11.5), CGPoint(x: 14.5, y: 11.5)), with: ink, style: hairline)
            for knob in [rect(4, 2.5, 3, 4), rect(9, 9.5, 3, 4)] {
                context.fill(Path(knob), with: .color(knockout))
                context.stroke(Path(knob), with: ink, style: hairline)
            }
        case .info:
            context.stroke(circle(8, 8, 6.5), with: ink, style: hairline)
            context.stroke(line(CGPoint(x: 8, y: 7), CGPoint(x: 8, y: 11.5)), with: ink, style: StrokeStyle(lineWidth: 1.4 * scale))
            context.fill(Path(rect(7.3, 4.2, 1.4, 1.4)), with: ink)
        case .drag:
            for x: CGFloat in [5, 9] {
                for y: CGFloat in [3, 7, 11] { context.fill(Path(rect(x, y, 2, 2)), with: ink) }
            }
        }
    }
}

/// A glyph at a size, in one color.
struct GlyphView: View {
    let glyph: VitalisGlyph
    var size: CGFloat = 14
    var ink: Color = .white
    var knockout: Color = .clear

    var body: some View {
        Canvas { context, canvas in
            var context = context
            glyph.draw(in: &context, scale: canvas.width / VitalisGlyph.grid, ink: ink, knockout: knockout)
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}

/// The icon of a sidebar row: a rounded square of a color with a white glyph on it.
struct SidebarTile: View {
    let glyph: VitalisGlyph
    let color: Color
    var side: CGFloat = 22

    var body: some View {
        RoundedRectangle(cornerRadius: side * 6 / 22, style: .continuous)
            .fill(color)
            .frame(width: side, height: side)
            .overlay { GlyphView(glyph: glyph, size: side * 14 / 22, ink: .white, knockout: color) }
            .accessibilityHidden(true)
    }
}

/// The colors of the sidebar tiles (macOS system palette for the gray, blue and orange; the Vitalis teal for the menu bar).
enum SettingsTileColor {
    static let gray = Color(.sRGB, red: 0x8e / 255, green: 0x8e / 255, blue: 0x93 / 255)
    static let teal = Color(.sRGB, red: 0x12 / 255, green: 0xa9 / 255, blue: 0xb8 / 255)
    static let blue = Color(.sRGB, red: 0x0a / 255, green: 0x84 / 255, blue: 0xff / 255)
    static let orange = Color(.sRGB, red: 0xff / 255, green: 0x9f / 255, blue: 0x0a / 255)
}

/// The Vitalis app icon (`vitalis-app-macos.svg`): a dark rounded plate with the gradient ring and the pulse line, drawn in
/// code on the 1024 px grid of the file.
struct VitalisAppIcon: View {
    var side: CGFloat = 96

    var body: some View {
        Canvas { context, canvas in
            let k = canvas.width / 1024
            let plate = Path(roundedRect: CGRect(x: 100 * k, y: 100 * k, width: 824 * k, height: 824 * k), cornerRadius: 185 * k, style: .continuous)
            context.fill(plate, with: .linearGradient(
                Gradient(colors: [Color(.sRGB, red: 0x2a / 255, green: 0x2e / 255, blue: 0x35 / 255), Color(.sRGB, red: 0x16 / 255, green: 0x18 / 255, blue: 0x1c / 255)]),
                startPoint: CGPoint(x: 0, y: 100 * k), endPoint: CGPoint(x: 0, y: 924 * k)))
            // The mark: a circle of radius 29 and a pulse line, in a 64 unit box scaled by 8.75 and placed at 232.
            let unit = 8.75 * k
            func point(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: 232 * k + x * unit, y: 232 * k + y * unit) }
            let ring = Path(ellipseIn: CGRect(x: point(3, 3).x, y: point(3, 3).y, width: 58 * unit, height: 58 * unit))
            context.fill(ring, with: .linearGradient(
                Gradient(colors: [Color(.sRGB, red: 0x2f / 255, green: 0xe0 / 255, blue: 0xb0 / 255), Color(.sRGB, red: 0x12 / 255, green: 0xa9 / 255, blue: 0xb8 / 255),
                                  Color(.sRGB, red: 0x25 / 255, green: 0x63 / 255, blue: 0xd9 / 255)]),
                startPoint: point(3, 3), endPoint: point(61, 61)))
            var pulse = Path()
            pulse.move(to: point(11, 34))
            for (dx, dy) in [(9, 0), (4, -9), (6, 19), (6, -26), (4, 16), (12, 0)] as [(CGFloat, CGFloat)] {
                pulse.addLine(to: CGPoint(x: pulse.currentPoint!.x + dx * unit, y: pulse.currentPoint!.y + dy * unit))
            }
            context.stroke(pulse, with: .color(.white), style: StrokeStyle(lineWidth: 5 * unit, lineCap: .round, lineJoin: .round))
        }
        .frame(width: side, height: side)
        .accessibilityHidden(true)
    }

    /// The icon as a picture, for the Dock. Drawn when the Dock icon is turned on, then kept by the application.
    @MainActor
    static func image(side: CGFloat) -> NSImage? {
        let renderer = ImageRenderer(content: VitalisAppIcon(side: side))
        renderer.scale = 2
        return renderer.nsImage
    }
}
