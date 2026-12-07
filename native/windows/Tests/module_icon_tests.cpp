// Tests for the module icon geometry generated into Platform/ModuleIconData.h by tools/gen-assets.
#include "TestHarness.h"

#include "Platform/ModuleIconData.h"

#include <cstddef>
#include <string_view>

namespace {

namespace icons = vitalis::icons;

// Lookup keys the shells use: the metric catalog module codes, then the GPU field keys.
constexpr std::string_view kModuleKeys[] = {"cpu", "gpu", "mem", "disk", "net", "tmp", "clock", "power", "fan"};

// Extra room beyond the edge of the view box, in view box units, for rounding.
constexpr float kEdgeTolerance = 0.001f;

// True when the point lies inside the view box, widened by margin on every side.
bool InsideViewBox(float x, float y, float margin)
{
    const float low = -margin;
    const float high = icons::kViewBoxSize + margin;
    return x >= low && x <= high && y >= low && y <= high;
}

}  // namespace

TEST(module_icon_every_key_resolves_to_an_icon_with_paths)
{
    for (std::string_view key : kModuleKeys) {
        const icons::Icon* icon = icons::FindIconByKey(key);
        CHECK(icon != nullptr);
        if (icon != nullptr) {
            CHECK(icon->pathCount > 0);
        }
    }
}

TEST(module_icon_unknown_key_resolves_to_nothing)
{
    CHECK(icons::FindIconByKey("") == nullptr);
    CHECK(icons::FindIconByKey("CPU") == nullptr);
    CHECK(icons::FindIconByKey("unknown") == nullptr);
}

// Every lookup key the shells use and the design icon it resolves to, so a swapped entry fails here.
TEST(module_icon_keys_map_to_the_design_icons)
{
    struct KeyIcon {
        std::string_view key;
        std::string_view name;
    };
    const KeyIcon expected[] = {
        {"cpu", "cpu"},       {"gpu", "gpu"},         {"mem", "memory"},  {"disk", "disk"},  {"net", "network"},
        {"tmp", "sensors"},   {"clock", "clock"},     {"power", "power"}, {"fan", "fan"},
    };
    for (const KeyIcon& entry : expected) {
        const icons::Icon* icon = icons::FindIconByKey(entry.key);
        CHECK(icon != nullptr && icon->name == entry.name);
    }
    CHECK(icons::IconById(icons::IconId::Cpu).name == "cpu");
}

TEST(module_icon_weather_is_not_present)
{
    CHECK(icons::FindIconByKey("weather") == nullptr);
    CHECK(icons::FindIconByKey("clima") == nullptr);
    for (const icons::Icon& icon : icons::kIcons) {
        CHECK(icon.name != std::string_view("weather"));
    }
}

TEST(module_icon_bat_is_not_present)
{
    // The 'bat' indicator is gone from the Windows shell, so its key resolves to no icon and no icon carries its name.
    CHECK(icons::FindIconByKey("bat") == nullptr);
    for (const icons::Icon& icon : icons::kIcons) {
        CHECK(icon.name != std::string_view("battery"));
    }
}

TEST(module_icon_every_path_starts_with_a_move)
{
    for (const icons::Icon& icon : icons::kIcons) {
        for (std::size_t p = 0; p < icon.pathCount; ++p) {
            const icons::IconPath& path = icon.paths[p];
            CHECK(path.commandCount > 0);
            if (path.commandCount > 0) {
                CHECK(path.commands[0].verb == icons::PathVerb::Move);
            }
        }
    }
}

TEST(module_icon_stroke_paths_have_a_width_and_fills_have_none)
{
    for (const icons::Icon& icon : icons::kIcons) {
        for (std::size_t p = 0; p < icon.pathCount; ++p) {
            const icons::PathStyle& style = icon.paths[p].style;
            if (style.paint == icons::PaintKind::Stroke) {
                CHECK(style.strokeWidth > 0.0f);
            } else {
                CHECK(style.strokeWidth == 0.0f);
            }
        }
    }
}

TEST(module_icon_coordinates_stay_inside_the_view_box)
{
    int outside = 0;
    for (const icons::Icon& icon : icons::kIcons) {
        for (std::size_t p = 0; p < icon.pathCount; ++p) {
            const icons::IconPath& path = icon.paths[p];
            // A stroke reaches half its width past the path; a fill does not.
            const float margin = (path.style.paint == icons::PaintKind::Stroke)
                                     ? path.style.strokeWidth / 2.0f + kEdgeTolerance
                                     : kEdgeTolerance;
            for (std::size_t c = 0; c < path.commandCount; ++c) {
                const icons::PathCommand& command = path.commands[c];
                if (command.verb == icons::PathVerb::Move || command.verb == icons::PathVerb::Line) {
                    if (!InsideViewBox(command.x1, command.y1, margin)) {
                        ++outside;
                    }
                } else if (command.verb == icons::PathVerb::Cubic) {
                    if (!InsideViewBox(command.x1, command.y1, margin) ||
                        !InsideViewBox(command.x2, command.y2, margin) ||
                        !InsideViewBox(command.x3, command.y3, margin)) {
                        ++outside;
                    }
                }
            }
        }
    }
    CHECK_EQ(outside, 0);
}
