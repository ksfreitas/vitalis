// Tests of the macOS style table of the taskbar widget (Platform/WidgetStyles.h): the names each module allows and its
// default as contracts.md lists them, the drawing that each name gets, and the rule for an unknown name. The Rust test
// taskbar_styles_consistency.rs checks the same table against catalog.rs.
#include "TestHarness.h"

#include "Platform/WidgetStyles.h"

#include <cstddef>
#include <cstdio>
#include <initializer_list>
#include <iterator>
#include <string>
#include <string_view>

using vitalis::DefaultStyle;
using vitalis::kModuleStyles;
using vitalis::ResolveStyle;
using vitalis::StyleKind;

namespace {

// The six style names of contracts.md (style_macos), in the order of the contract table.
constexpr std::string_view kAllStyleNames[] = {"chart", "bars", "ring", "glyph", "text", "read_write"};

// True when the module allows the macOS style name `styleName`, as the table of WidgetStyles.h lists it. The name is
// compared as written, so an alias such as bars is allowed only where the table lists it. An unknown module allows nothing.
bool IsStyleAllowed(std::string_view moduleCode, std::string_view styleName)
{
    const vitalis::ModuleStyles* row = vitalis::FindModuleStyles(moduleCode);
    if (row == nullptr) {
        return false;
    }
    for (std::string_view allowed : row->styles) {
        if (allowed.empty()) {
            // The names of the module end here.
            break;
        }
        if (allowed == styleName) {
            return true;
        }
    }
    return false;
}

// Checks that `moduleCode` allows exactly the names in `allowed` among the six names of kAllStyleNames.
void CheckAllowedExactly(std::string_view moduleCode, std::initializer_list<std::string_view> allowed)
{
    for (std::string_view name : kAllStyleNames) {
        bool expected = false;
        for (std::string_view entry : allowed) {
            if (entry == name) {
                expected = true;
            }
        }
        if (IsStyleAllowed(moduleCode, name) != expected) {
            // CHECK alone reports only the line of this helper, so the module and the name go to the output first.
            std::printf("module \"%s\", style \"%s\": contracts.md says %s\n", std::string(moduleCode).c_str(),
                        std::string(name).c_str(), expected ? "allowed" : "not allowed");
            CHECK(false);
        }
    }
}

}  // namespace

TEST(widget_styles_cpu_and_gpu_allow_chart_bars_ring_glyph_text)
{
    CheckAllowedExactly("cpu", {"chart", "bars", "ring", "glyph", "text"});
    CheckAllowedExactly("gpu", {"chart", "bars", "ring", "glyph", "text"});
}

TEST(widget_styles_mem_disk_net_and_tmp_allow_their_contract_names)
{
    CheckAllowedExactly("mem", {"chart", "ring", "glyph", "text"});
    CheckAllowedExactly("disk", {"read_write", "ring", "glyph", "text"});
    CheckAllowedExactly("net", {"chart", "text"});
    CheckAllowedExactly("tmp", {"chart", "ring", "glyph", "text"});
}

TEST(widget_styles_columns_is_not_a_macos_style_of_any_module)
{
    CHECK(!IsStyleAllowed("cpu", "columns"));
    CHECK(!IsStyleAllowed("gpu", "columns"));
    CHECK(!IsStyleAllowed("mem", "columns"));
    CHECK(!IsStyleAllowed("disk", "columns"));
    CHECK(!IsStyleAllowed("net", "columns"));
    CHECK(!IsStyleAllowed("tmp", "columns"));
}

TEST(widget_styles_defaults_match_contract)
{
    CHECK_EQ(DefaultStyle("cpu"), std::string_view("chart"));
    CHECK_EQ(DefaultStyle("gpu"), std::string_view("chart"));
    CHECK_EQ(DefaultStyle("mem"), std::string_view("chart"));
    CHECK_EQ(DefaultStyle("disk"), std::string_view("read_write"));
    CHECK_EQ(DefaultStyle("net"), std::string_view("chart"));
    CHECK_EQ(DefaultStyle("tmp"), std::string_view("glyph"));
}

TEST(widget_styles_each_default_is_one_of_its_allowed_names)
{
    for (std::string_view module : {"cpu", "gpu", "mem", "disk", "net", "tmp"}) {
        CHECK(IsStyleAllowed(module, DefaultStyle(module)));
    }
}

TEST(widget_styles_table_has_one_row_per_module)
{
    CHECK_EQ(std::size(kModuleStyles), std::size_t{6});
}

TEST(widget_styles_unknown_module_allows_nothing_and_has_no_default)
{
    CHECK(!IsStyleAllowed("bat", "text"));
    CHECK(!IsStyleAllowed("", "text"));
    CHECK(DefaultStyle("bat").empty());
    CHECK(DefaultStyle("").empty());
}

TEST(widget_styles_bars_and_columns_draw_as_the_area_chart)
{
    CHECK(ResolveStyle("cpu", "bars") == StyleKind::AreaChart);
    CHECK(ResolveStyle("gpu", "bars") == StyleKind::AreaChart);
    CHECK(ResolveStyle("cpu", "columns") == StyleKind::AreaChart);
}

TEST(widget_styles_chart_draws_as_the_area_chart)
{
    CHECK(ResolveStyle("cpu", "chart") == StyleKind::AreaChart);
    CHECK(ResolveStyle("mem", "chart") == StyleKind::AreaChart);
    CHECK(ResolveStyle("net", "chart") == StyleKind::AreaChart);
}

TEST(widget_styles_read_write_draws_as_the_mirrored_chart)
{
    CHECK(ResolveStyle("disk", "read_write") == StyleKind::MirroredChart);
}

TEST(widget_styles_glyph_ring_and_text_draw_as_their_own_kind)
{
    CHECK(ResolveStyle("tmp", "glyph") == StyleKind::Glyph);
    CHECK(ResolveStyle("cpu", "ring") == StyleKind::Ring);
    CHECK(ResolveStyle("net", "text") == StyleKind::Text);
}

TEST(widget_styles_unknown_name_draws_as_text)
{
    CHECK(ResolveStyle("cpu", "") == StyleKind::Text);
    CHECK(ResolveStyle("cpu", "nope") == StyleKind::Text);
    // A Windows style name is not a macOS name, so it draws as text.
    CHECK(ResolveStyle("cpu", "number") == StyleKind::Text);
}
