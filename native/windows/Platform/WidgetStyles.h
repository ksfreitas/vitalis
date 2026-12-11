#pragma once
// The macOS style names of the taskbar widget, per module: the names each module allows and its default, the drawing that
// each name gets on Windows, and the rule for an unknown name. Header only and pure (no window, no Direct2D, no Generated
// string ids: the Platform library has no Generated folder on its include path).
//
// The table mirrors macos_styles and macos_default_style of crates/vitalis-core/src/catalog.rs, and the table of contracts.md
// "Layout style member on Windows". taskbar_styles_consistency.rs parses the table: each module is one line of the form
// {"code", {"style", ...}, "default"}, and no other line of this file starts with a brace and a quote.

#include <cstddef>
#include <string_view>

namespace vitalis {

// The drawing of one widget item on Windows. ResolveStyle picks the kind from a macOS style name. FusedNetwork is not a style
// name: the layout draws it for the network module when both net.up and net.down are visible.
enum class StyleKind {
    Text,
    Glyph,
    Ring,
    AreaChart,
    MirroredChart,
    FusedNetwork,
};

// The most names one module allows: cpu and gpu allow chart, bars, ring, glyph and text.
inline constexpr std::size_t kMaxModuleStyles = 5;

// One row of the table: the module code, the allowed names in order (the entries after the last name are empty), and the
// default, which is one of the allowed names.
struct ModuleStyles {
    std::string_view code;
    std::string_view styles[kMaxModuleStyles];
    std::string_view defaultStyle;
};

// The table, one row per module in the order of catalog.rs.
inline constexpr ModuleStyles kModuleStyles[] = {
    {"cpu", {"chart", "bars", "ring", "glyph", "text"}, "chart"},
    {"gpu", {"chart", "bars", "ring", "glyph", "text"}, "chart"},
    {"mem", {"chart", "ring", "glyph", "text"}, "chart"},
    {"disk", {"read_write", "ring", "glyph", "text"}, "read_write"},
    {"net", {"chart", "text"}, "chart"},
    {"tmp", {"chart", "ring", "glyph", "text"}, "glyph"},
};

// The row of a module code, or nullptr for an unknown code.
inline const ModuleStyles* FindModuleStyles(std::string_view moduleCode)
{
    for (const ModuleStyles& row : kModuleStyles) {
        if (row.code == moduleCode) {
            return &row;
        }
    }
    return nullptr;
}

// The default style of a module, one of its allowed names. An unknown module code gives an empty view.
inline std::string_view DefaultStyle(std::string_view moduleCode)
{
    const ModuleStyles* row = FindModuleStyles(moduleCode);
    return row != nullptr ? row->defaultStyle : std::string_view{};
}

// The drawing of a macOS style name on Windows, as the macOS widget draws it: `chart`, and its aliases `bars` and `columns`,
// draw as the area chart; `read_write` draws as the mirrored chart; `ring` and `glyph` are their own kinds; `text` and every
// other name draw as text. The mapping is the same for every module, so moduleCode is not read.
inline StyleKind ResolveStyle(std::string_view /*moduleCode*/, std::string_view styleName)
{
    if (styleName == "chart" || styleName == "bars" || styleName == "columns") {
        return StyleKind::AreaChart;
    }
    if (styleName == "read_write") {
        return StyleKind::MirroredChart;
    }
    if (styleName == "ring") {
        return StyleKind::Ring;
    }
    if (styleName == "glyph") {
        return StyleKind::Glyph;
    }
    return StyleKind::Text;
}

}  // namespace vitalis
