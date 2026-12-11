#pragma once
// Glyph paths of the taskbar widget (contracts.md, glyph item): the module glyphs cpu, gpu, memory, disk,
// network and sensors, ported from the macOS menu bar (native/macos/Vitalis/MenuBarRendererDrawing.swift,
// drawGraphicsCard and drawGlyph). Pure data: no Win32 types, no allocation, plain C++20.
//
// Coordinates are in each glyph's 16 x 16 grid, y down, with the origin at the top-left corner. The Swift code
// flips its context before it draws a glyph, so its literal coordinates are already y-down and are kept as
// written. The renderer places the grid 1 DIP below the top of the glyph item (contracts.md). Strokes are 1 DIP
// wide with butt caps and miter joins, as in the Swift code; the renderer applies them.

#include <cstdint>
#include <span>

namespace vitalis {

// Edge of a glyph grid, in grid units.
inline constexpr float kGlyphGridSize = 16.0f;

enum class GlyphId : std::uint8_t { Cpu, Gpu, Memory, Disk, Network, Sensors };

// One kind of step in a glyph. The path verbs build subpaths, which are always stroked. Rect and Ellipse are
// stroked or filled, as the paint of the command says.
enum class GlyphVerb : std::uint8_t {
    MoveTo,   // starts a subpath at (x, y)
    LineTo,   // straight segment from the current point to (x, y)
    Close,    // straight segment back to the first point of the subpath
    Arc,      // circle arc: center (x, y), radius, startAngle, endAngle, clockwise
    Ellipse,  // ellipse inside the box (x, y, width, height)
    Rect,     // rectangle (x, y, width, height)
};

enum class GlyphPaint : std::uint8_t { Stroke, Fill };

// One command of a glyph. A field that its verb does not use is 0, and clockwise is false.
struct GlyphCommand {
    GlyphVerb verb;
    GlyphPaint paint;
    float x;           // MoveTo, LineTo: the point. Rect, Ellipse: left edge. Arc: center x.
    float y;           // MoveTo, LineTo: the point. Rect, Ellipse: top edge. Arc: center y.
    float width;       // Rect, Ellipse.
    float height;      // Rect, Ellipse.
    float radius;      // Arc.
    float startAngle;  // Arc: angle in radians of the first point, measured from the +x axis toward +y.
    float endAngle;    // Arc: angle in radians of the last point, same convention.
    bool clockwise;    // Arc: the Swift flag. false means the angle grows from startAngle to endAngle.
};

// The commands of one glyph, in drawing order, as static data. An id outside GlyphId gives an empty span.
std::span<const GlyphCommand> GlyphPath(GlyphId id) noexcept;

}  // namespace vitalis
