// Glyph paths of the taskbar widget, ported from native/macos/Vitalis/MenuBarRendererDrawing.swift:
// drawGraphicsCard and the glyph switch of drawGlyph (lines 758 to 847). Every literal coordinate is the Swift
// value. The Swift code flips its context for a glyph, so y is already down and is not converted.
// Each Swift call maps to one command: a rect outline is a stroked Rect, a block is a filled Rect, a line is a
// MoveTo and LineTo pair, strokeEllipse and fillEllipse are Ellipse commands, and addArc is an Arc.

#include "WidgetGlyphs.h"

#include <cstddef>
#include <iterator>

namespace vitalis {

namespace {

constexpr float kPi = 3.14159265f;

// Sensors bulb: its center is 8.6 + sqrt(3.5^2 - 1.5^2) and its start angle is atan2(8.6 - center y, 1.5),
// about -1.127885 rad. The Swift code computes both at run time; the table stores the values.
constexpr float kBulbCenterY = 8.6f + 3.16227766f;
constexpr float kBulbStartAngle = -1.127885f;

constexpr GlyphCommand Move(float x, float y) noexcept
{
    return GlyphCommand{GlyphVerb::MoveTo, GlyphPaint::Stroke, x, y, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false};
}

constexpr GlyphCommand Line(float x, float y) noexcept
{
    return GlyphCommand{GlyphVerb::LineTo, GlyphPaint::Stroke, x, y, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false};
}

constexpr GlyphCommand Close() noexcept
{
    return GlyphCommand{GlyphVerb::Close, GlyphPaint::Stroke, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false};
}

constexpr GlyphCommand Rect(float x, float y, float width, float height, GlyphPaint paint) noexcept
{
    return GlyphCommand{GlyphVerb::Rect, paint, x, y, width, height, 0.0f, 0.0f, 0.0f, false};
}

constexpr GlyphCommand Ellipse(float x, float y, float width, float height, GlyphPaint paint) noexcept
{
    return GlyphCommand{GlyphVerb::Ellipse, paint, x, y, width, height, 0.0f, 0.0f, 0.0f, false};
}

constexpr GlyphCommand Arc(float centerX, float centerY, float radius, float startAngle, float endAngle,
                           bool clockwise) noexcept
{
    return GlyphCommand{GlyphVerb::Arc, GlyphPaint::Stroke, centerX, centerY, 0.0f, 0.0f, radius,
                        startAngle, endAngle, clockwise};
}

// cpu: a body outline and a filled chip, then the pins for x 6.5 and 9.5, each as top, bottom, left, right.
constexpr GlyphCommand kCpuCommands[] = {
    Rect(3.5f, 3.5f, 9.0f, 9.0f, GlyphPaint::Stroke),
    Rect(6.0f, 6.0f, 4.0f, 4.0f, GlyphPaint::Fill),
    Move(6.5f, 1.0f),  Line(6.5f, 3.0f),
    Move(6.5f, 13.0f), Line(6.5f, 15.0f),
    Move(1.0f, 6.5f),  Line(3.0f, 6.5f),
    Move(13.0f, 6.5f), Line(15.0f, 6.5f),
    Move(9.5f, 1.0f),  Line(9.5f, 3.0f),
    Move(9.5f, 13.0f), Line(9.5f, 15.0f),
    Move(1.0f, 9.5f),  Line(3.0f, 9.5f),
    Move(13.0f, 9.5f), Line(15.0f, 9.5f),
};

// gpu: a graphics card seen from its broad side (drawGraphicsCard): bracket, board outline, chip, fan, contacts.
constexpr GlyphCommand kGpuCommands[] = {
    Rect(1.0f, 2.0f, 1.0f, 12.0f, GlyphPaint::Fill),      // bracket plate
    Rect(0.0f, 13.0f, 2.0f, 1.0f, GlyphPaint::Fill),      // bracket foot
    Rect(3.5f, 3.5f, 11.0f, 9.0f, GlyphPaint::Stroke),    // board
    Rect(5.0f, 6.0f, 1.0f, 4.0f, GlyphPaint::Fill),       // chip
    Ellipse(7.5f, 5.5f, 5.0f, 5.0f, GlyphPaint::Stroke),  // fan ring
    Rect(9.0f, 7.0f, 2.0f, 2.0f, GlyphPaint::Fill),       // fan hub
    Rect(9.0f, 6.0f, 1.0f, 1.0f, GlyphPaint::Fill),       // fan blade
    Rect(11.0f, 7.0f, 1.0f, 1.0f, GlyphPaint::Fill),      // fan blade
    Rect(10.0f, 9.0f, 1.0f, 1.0f, GlyphPaint::Fill),      // fan blade
    Rect(8.0f, 8.0f, 1.0f, 1.0f, GlyphPaint::Fill),       // fan blade
    Move(5.5f, 13.0f),  Line(5.5f, 15.0f),                // PCIe contacts
    Move(7.5f, 13.0f),  Line(7.5f, 15.0f),
    Move(9.5f, 13.0f),  Line(9.5f, 15.0f),
    Move(11.5f, 13.0f), Line(11.5f, 15.0f),
    Move(13.5f, 13.0f), Line(13.5f, 15.0f),
};

// memory: a module outline, three filled cells, and four pins below.
constexpr GlyphCommand kMemoryCommands[] = {
    Rect(1.5f, 3.5f, 13.0f, 7.0f, GlyphPaint::Stroke),
    Rect(3.0f, 5.0f, 2.0f, 3.0f, GlyphPaint::Fill),
    Rect(7.0f, 5.0f, 2.0f, 3.0f, GlyphPaint::Fill),
    Rect(11.0f, 5.0f, 2.0f, 3.0f, GlyphPaint::Fill),
    Move(3.5f, 10.5f),  Line(3.5f, 13.5f),
    Move(6.5f, 10.5f),  Line(6.5f, 13.5f),
    Move(9.5f, 10.5f),  Line(9.5f, 13.5f),
    Move(12.5f, 10.5f), Line(12.5f, 13.5f),
};

// disk: a drive outline, a short line inside it, and a filled indicator.
constexpr GlyphCommand kDiskCommands[] = {
    Rect(1.5f, 4.5f, 13.0f, 7.0f, GlyphPaint::Stroke),
    Move(3.5f, 8.5f), Line(8.5f, 8.5f),
    Rect(11.0f, 8.0f, 2.0f, 1.0f, GlyphPaint::Fill),
};

// network: a left arrow with its tip at the top and a right arrow with its tip at the bottom.
constexpr GlyphCommand kNetworkCommands[] = {
    Move(5.5f, 14.5f), Line(5.5f, 2.5f),                  // left shaft
    Move(2.5f, 5.5f),  Line(5.5f, 2.5f), Line(8.5f, 5.5f), // left head
    Move(10.5f, 1.5f), Line(10.5f, 13.5f),                // right shaft
    Move(7.5f, 10.5f), Line(10.5f, 13.5f), Line(13.5f, 10.5f), // right head
};

// sensors: a thermometer tube with a round top, a round bulb (both stroked), a filled dot and a center line.
constexpr GlyphCommand kSensorsCommands[] = {
    Move(6.5f, 8.6f),
    Line(6.5f, 3.0f),
    Arc(8.0f, 3.0f, 1.5f, kPi, 2.0f * kPi, false),
    Line(9.5f, 8.6f),
    Arc(8.0f, kBulbCenterY, 3.5f, kBulbStartAngle, kPi - kBulbStartAngle, false),
    Close(),
    Ellipse(6.5f, 10.0f, 3.0f, 3.0f, GlyphPaint::Fill),
    Move(8.0f, 5.0f), Line(8.0f, 11.0f),
};

// Indexed by GlyphId; the order must match the enum.
constexpr std::span<const GlyphCommand> kGlyphs[] = {
    kCpuCommands, kGpuCommands, kMemoryCommands, kDiskCommands, kNetworkCommands, kSensorsCommands,
};

static_assert(std::size(kGlyphs) == static_cast<std::size_t>(GlyphId::Sensors) + 1,
              "kGlyphs must list every GlyphId in enum order");

}  // namespace

std::span<const GlyphCommand> GlyphPath(GlyphId id) noexcept
{
    const auto index = static_cast<std::size_t>(id);
    if (index >= std::size(kGlyphs)) {
        return {};
    }
    return kGlyphs[index];
}

}  // namespace vitalis
