// Glyph path tests: the six module glyphs ported from the macOS menu bar. They check the shape of the data and
// the Swift coordinates it was copied from. Pixels are checked later, by the renderer goldens.
#include "TestHarness.h"

#include "Platform/WidgetGlyphs.h"

#include <cmath>
#include <cstddef>
#include <iterator>
#include <span>

using vitalis::GlyphCommand;
using vitalis::GlyphId;
using vitalis::GlyphPath;
using vitalis::GlyphVerb;
using vitalis::kGlyphGridSize;

namespace {

constexpr GlyphId kAllGlyphs[] = {
    GlyphId::Cpu, GlyphId::Gpu, GlyphId::Memory, GlyphId::Disk, GlyphId::Network, GlyphId::Sensors,
};

bool InsideGrid(float value)
{
    return value >= 0.0f && value <= kGlyphGridSize;
}

bool PointInsideGrid(float x, float y)
{
    return InsideGrid(x) && InsideGrid(y);
}

// Every coordinate that a command names: a point, both corners of a rect or ellipse box, or the extent of an arc.
bool CommandInsideGrid(const GlyphCommand& command)
{
    if (command.verb == GlyphVerb::Close) {
        return true;  // Close names no coordinate.
    }
    if (command.verb == GlyphVerb::MoveTo || command.verb == GlyphVerb::LineTo) {
        return PointInsideGrid(command.x, command.y);
    }
    if (command.verb == GlyphVerb::Arc) {
        // The extent of a circle is its center plus or minus the radius on each axis.
        return PointInsideGrid(command.x - command.radius, command.y - command.radius) &&
               PointInsideGrid(command.x + command.radius, command.y + command.radius);
    }
    // Rect and Ellipse: the box from (x, y) to (x + width, y + height).
    return PointInsideGrid(command.x, command.y) &&
           PointInsideGrid(command.x + command.width, command.y + command.height);
}

// True when the first command of the glyph has this verb and this point (or box corner).
bool FirstCommandIs(GlyphId id, GlyphVerb verb, float x, float y)
{
    const auto commands = GlyphPath(id);
    return !commands.empty() && commands.front().verb == verb && commands.front().x == x &&
           commands.front().y == y;
}

// The first MoveTo of a path, or nullptr when there is none.
const GlyphCommand* FirstMoveTo(std::span<const GlyphCommand> commands)
{
    for (const GlyphCommand& command : commands) {
        if (command.verb == GlyphVerb::MoveTo) {
            return &command;
        }
    }
    return nullptr;
}

}  // namespace

TEST(widget_glyph_each_glyph_has_at_least_two_commands)
{
    for (const GlyphId id : kAllGlyphs) {
        CHECK(GlyphPath(id).size() >= 2u);
    }
}

TEST(widget_glyph_first_command_starts_a_subpath_or_a_primitive)
{
    for (const GlyphId id : kAllGlyphs) {
        const auto commands = GlyphPath(id);
        CHECK(!commands.empty());
        if (!commands.empty()) {
            const GlyphVerb verb = commands.front().verb;
            CHECK(verb == GlyphVerb::MoveTo || verb == GlyphVerb::Rect || verb == GlyphVerb::Ellipse ||
                  verb == GlyphVerb::Arc);
        }
    }
}

TEST(widget_glyph_coordinates_stay_inside_the_16_grid)
{
    for (const GlyphId id : kAllGlyphs) {
        for (const GlyphCommand& command : GlyphPath(id)) {
            CHECK(CommandInsideGrid(command));
        }
    }
}

TEST(widget_glyph_first_command_keeps_the_swift_y)
{
    // Hand-checked against the Swift literals, which are y-down and not converted. Under 18 - y the cpu rect
    // would start at y 14.5 and the network base would sit at y 3.5, so these checks catch a flipped port.
    CHECK(FirstCommandIs(GlyphId::Cpu, GlyphVerb::Rect, 3.5f, 3.5f));
    CHECK(FirstCommandIs(GlyphId::Gpu, GlyphVerb::Rect, 1.0f, 2.0f));
    CHECK(FirstCommandIs(GlyphId::Memory, GlyphVerb::Rect, 1.5f, 3.5f));
    CHECK(FirstCommandIs(GlyphId::Disk, GlyphVerb::Rect, 1.5f, 4.5f));
    CHECK(FirstCommandIs(GlyphId::Network, GlyphVerb::MoveTo, 5.5f, 14.5f));
    CHECK(FirstCommandIs(GlyphId::Sensors, GlyphVerb::MoveTo, 6.5f, 8.6f));
}

TEST(widget_glyph_cpu_first_pin_starts_at_6_5_1)
{
    // The cpu body is two rects, so the first MoveTo is the top pin at x 6.5: the Swift line from (6.5, 1) to (6.5, 3).
    const GlyphCommand* first = FirstMoveTo(GlyphPath(GlyphId::Cpu));
    CHECK(first != nullptr);
    if (first != nullptr) {
        CHECK(first->x == 6.5f && first->y == 1.0f);
    }
}

TEST(widget_glyph_network_up_arrow_tip_is_above_its_base)
{
    // The left arrow: its shaft runs from the base (5.5, 14.5) to the tip (5.5, 2.5). Smaller y is higher.
    const auto commands = GlyphPath(GlyphId::Network);
    CHECK(commands.size() >= 2u);
    if (commands.size() >= 2u) {
        CHECK(commands[0].verb == GlyphVerb::MoveTo && commands[0].x == 5.5f && commands[0].y == 14.5f);
        CHECK(commands[1].verb == GlyphVerb::LineTo && commands[1].x == 5.5f && commands[1].y == 2.5f);
        CHECK(commands[1].y < commands[0].y);
    }
}

TEST(widget_glyph_sensors_bulb_arc_joins_the_stem)
{
    // The bulb arc (radius 3.5) starts at the right stem's foot (9.5, 8.6) and ends at the left one (6.5, 8.6).
    const auto commands = GlyphPath(GlyphId::Sensors);
    const GlyphCommand* bulb = nullptr;
    for (const GlyphCommand& command : commands) {
        if (command.verb == GlyphVerb::Arc && command.radius == 3.5f) {
            bulb = &command;
        }
    }
    CHECK(bulb != nullptr);
    if (bulb != nullptr) {
        const float startX = bulb->x + bulb->radius * std::cos(bulb->startAngle);
        const float startY = bulb->y + bulb->radius * std::sin(bulb->startAngle);
        const float endX = bulb->x + bulb->radius * std::cos(bulb->endAngle);
        const float endY = bulb->y + bulb->radius * std::sin(bulb->endAngle);
        CHECK(std::fabs(startX - 9.5f) < 0.001f && std::fabs(startY - 8.6f) < 0.001f);
        CHECK(std::fabs(endX - 6.5f) < 0.001f && std::fabs(endY - 8.6f) < 0.001f);
    }
}

TEST(widget_glyph_unknown_id_gives_an_empty_path)
{
    CHECK(GlyphPath(static_cast<GlyphId>(200)).empty());
}

// The command count of each glyph, counted from the command tables of WidgetGlyphs.cpp: a Move or Line pair counts two,
// each Rect, Ellipse, Arc and Close counts one.
//   cpu: 2 rects and 8 pin pairs = 18; gpu: 10 primitives and 5 contact pairs = 20; memory: 4 primitives and 4 pairs = 12;
//   disk: 1 rect, 1 pair and 1 rect = 4; network: 2 + 3 + 2 + 3 = 10; sensors: 9.
TEST(widget_glyph_command_counts_match_the_source_tables)
{
    CHECK_EQ(GlyphPath(GlyphId::Cpu).size(), std::size_t{18});
    CHECK_EQ(GlyphPath(GlyphId::Gpu).size(), std::size_t{20});
    CHECK_EQ(GlyphPath(GlyphId::Memory).size(), std::size_t{12});
    CHECK_EQ(GlyphPath(GlyphId::Disk).size(), std::size_t{4});
    CHECK_EQ(GlyphPath(GlyphId::Network).size(), std::size_t{10});
    CHECK_EQ(GlyphPath(GlyphId::Sensors).size(), std::size_t{9});
}

// The verb sequence of the network glyph: the left arrow (shaft, then head) and the right arrow (shaft, then head).
TEST(widget_glyph_network_verb_sequence_is_pinned)
{
    const GlyphVerb expected[] = {
        GlyphVerb::MoveTo, GlyphVerb::LineTo, GlyphVerb::MoveTo, GlyphVerb::LineTo, GlyphVerb::LineTo,
        GlyphVerb::MoveTo, GlyphVerb::LineTo, GlyphVerb::MoveTo, GlyphVerb::LineTo, GlyphVerb::LineTo,
    };
    const auto commands = GlyphPath(GlyphId::Network);
    CHECK_EQ(commands.size(), std::size_t{10});
    if (commands.size() == std::size(expected)) {
        for (std::size_t i = 0; i < std::size(expected); ++i) {
            CHECK(commands[i].verb == expected[i]);
        }
    }
}
