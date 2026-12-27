// Tests for the fill-only UI icon geometry generated into Platform/UiIconData.h by tools/gen-assets.
#include "TestHarness.h"

#include "Platform/UiIconData.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <set>
#include <string_view>

namespace {

namespace uiicons = vitalis::uiicons;

// The names the settings window uses. The generated table must hold exactly these, each once.
constexpr std::string_view kExpectedNames[] = {
    "nav.general", "nav.indicators", "nav.disks", "nav.optional", "nav.about", "ui.drag", "ui.chevron",
    "ui.plus",     "ui.pin",         "ui.refresh", "ui.license",   "ui.ping",  "ui.frames", "ui.pixel",
    "ui.display", "ui.position", "ui.list",
};

// Room beyond the view box, in view box units, for rounding to three decimals.
constexpr float kEdgeTolerance = 0.001f;

// True when the point lies inside the view box, widened by the rounding tolerance.
bool InsideViewBox(float x, float y)
{
    const float size = uiicons::kViewBoxSize;
    return x >= -kEdgeTolerance && x <= size + kEdgeTolerance && y >= -kEdgeTolerance && y <= size + kEdgeTolerance;
}

}  // namespace

TEST(ui_icon_view_box_is_positive)
{
    CHECK(uiicons::kViewBoxSize > 0.0f);
    CHECK(uiicons::kViewBoxSize == 16.0f);
}

TEST(ui_icon_every_name_resolves_to_an_icon_that_starts_with_a_move)
{
    for (std::string_view name : kExpectedNames) {
        const uiicons::Icon* icon = uiicons::FindIconByName(name);
        CHECK(icon != nullptr);
        if (icon != nullptr) {
            CHECK(icon->commandCount > 0);
            if (icon->commandCount > 0) {
                CHECK(icon->commands[0].verb == uiicons::PathVerb::Move);
            }
        }
    }
}

TEST(ui_icon_unknown_name_resolves_to_nothing)
{
    CHECK(uiicons::FindIconByName("") == nullptr);
    CHECK(uiicons::FindIconByName("nav") == nullptr);
    CHECK(uiicons::FindIconByName("NAV.GENERAL") == nullptr);
}

TEST(ui_icon_table_holds_exactly_the_listed_names)
{
    std::set<std::string_view> table;
    for (const uiicons::Icon& icon : uiicons::kIcons) {
        table.insert(icon.name);
    }
    const std::set<std::string_view> expected(std::begin(kExpectedNames), std::end(kExpectedNames));

    CHECK(table == expected);
    CHECK_EQ(std::size(uiicons::kIcons), uiicons::kIconCount);
    CHECK_EQ(std::size(kExpectedNames), uiicons::kIconCount);
}

TEST(ui_icon_ids_are_unique_and_follow_the_table_order)
{
    std::set<std::uint8_t> ids;
    for (std::size_t index = 0; index < std::size(uiicons::kIcons); ++index) {
        const uiicons::Icon& icon = uiicons::kIcons[index];
        ids.insert(static_cast<std::uint8_t>(icon.id));
        CHECK(static_cast<std::size_t>(icon.id) == index);
        CHECK(&uiicons::IconById(icon.id) == &icon);
    }
    CHECK_EQ(ids.size(), std::size(uiicons::kIcons));
}

TEST(ui_icon_coordinates_stay_inside_the_view_box)
{
    for (const uiicons::Icon& icon : uiicons::kIcons) {
        for (std::size_t index = 0; index < icon.commandCount; ++index) {
            const uiicons::PathCommand& command = icon.commands[index];
            switch (command.verb) {
            case uiicons::PathVerb::Move:
            case uiicons::PathVerb::Line:
                CHECK(InsideViewBox(command.x1, command.y1));
                break;
            case uiicons::PathVerb::Cubic:
                CHECK(InsideViewBox(command.x1, command.y1));
                CHECK(InsideViewBox(command.x2, command.y2));
                CHECK(InsideViewBox(command.x3, command.y3));
                break;
            case uiicons::PathVerb::Close:
                break;
            }
        }
    }
}

TEST(ui_icon_every_contour_is_closed)
{
    for (const uiicons::Icon& icon : uiicons::kIcons) {
        bool open = false;
        for (std::size_t index = 0; index < icon.commandCount; ++index) {
            switch (icon.commands[index].verb) {
            case uiicons::PathVerb::Move:
                CHECK(!open);
                open = true;
                break;
            case uiicons::PathVerb::Close:
                CHECK(open);
                open = false;
                break;
            case uiicons::PathVerb::Line:
            case uiicons::PathVerb::Cubic:
                CHECK(open);
                break;
            }
        }
        CHECK(!open);
    }
}
