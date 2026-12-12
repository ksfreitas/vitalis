// Tests of the pure rules of one row of the Indicators page (Platform/IndicatorsRowModel.h): the summary line in both
// languages, the style and network unit choices, the reorder of the rows and its patch, the availability of an indicator
// from capabilities.json, the field path of a validation error and the reset patch. The summary texts are read from
// Strings/<locale>/Settings.Indicators.resw, as the shell reads them, so the check covers the real wording.
// Non-ASCII text is written with \u escapes: the test sources are not compiled as UTF-8.
#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/IndicatorsRowModel.h"
#include "Platform/WidgetStyles.h"

#include <windows.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;
namespace settings = vitalis::settings;

namespace {

using Entries = std::map<std::string, std::string>;

// The directory that holds native\windows\Strings, found by walking up from the test executable. Empty when there is none.
fs::path RepositoryRoot()
{
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    buffer.resize(length);
    for (fs::path dir = fs::path(buffer).parent_path(); !dir.empty(); dir = dir.parent_path()) {
        if (fs::is_directory(dir / "native" / "windows" / "Strings")) {
            return dir;
        }
        if (dir == dir.parent_path()) {
            break;
        }
    }
    return {};
}

// The values of one locale's Settings.Indicators.resw, keyed by resource name. Empty when the file cannot be read, so the
// checks that need a text fail instead of passing.
Entries ReadIndicatorStrings(const char* locale)
{
    Entries entries;
    const fs::path file = RepositoryRoot() / "native" / "windows" / "Strings" / locale / "Settings.Indicators.resw";
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    const std::string xml = text.str();
    static const std::regex entry(R"re(<data\s+name="([^"]*)"[^>]*>\s*<value>([\s\S]*?)</value>)re");
    for (std::sregex_iterator it(xml.begin(), xml.end(), entry), end; it != end; ++it) {
        entries.emplace((*it)[1].str(), (*it)[2].str());
    }
    return entries;
}

std::wstring ToWide(const std::string& utf8)
{
    if (utf8.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), length);
    return out;
}

std::wstring Text(const Entries& entries, const char* key)
{
    const auto found = entries.find(key);
    return found == entries.end() ? std::wstring() : ToWide(found->second);
}

// The row texts of one locale, as the shell fills them from its resources.
settings::RowTexts TextsOf(const Entries& entries)
{
    settings::RowTexts texts;
    texts.hidden = Text(entries, "settings.indicators.hidden");
    texts.unavailable = Text(entries, "settings.indicators.unavailable");
    texts.needsElevation = Text(entries, "settings.indicators.unavailable.needs_elevation");
    texts.thresholds = Text(entries, "settings.indicators.summary.thresholds");
    texts.rate = Text(entries, "settings.indicators.summary.rate");
    texts.styleNames[0] = Text(entries, "settings.indicators.style.number");
    texts.styleNames[1] = Text(entries, "settings.indicators.style.bar");
    texts.styleNames[2] = Text(entries, "settings.indicators.style.columns");
    texts.macosStyleNames[0] = Text(entries, "settings.indicators.style.chart");
    texts.macosStyleNames[1] = Text(entries, "settings.indicators.style.ring");
    texts.macosStyleNames[2] = Text(entries, "settings.indicators.style.glyph");
    texts.macosStyleNames[3] = Text(entries, "settings.indicators.style.text");
    texts.macosStyleNames[4] = Text(entries, "settings.indicators.style.read_write");
    texts.rateUnitNames[0] = Text(entries, "settings.indicators.unit.auto");
    texts.rateUnitNames[1] = Text(entries, "settings.indicators.unit.kib");
    texts.rateUnitNames[2] = Text(entries, "settings.indicators.unit.mib");
    texts.rateUnitNames[3] = Text(entries, "settings.indicators.unit.bit");
    return texts;
}

settings::RowSummaryInput Thresholds(std::string style, bool visible, std::wstring warn, std::wstring crit)
{
    settings::RowSummaryInput input;
    input.style = std::move(style);
    input.visible = visible;
    input.unavailable = false;
    input.thresholds = true;
    input.warn = std::move(warn);
    input.crit = std::move(crit);
    return input;
}

settings::RowSummaryInput Rate(bool visible, settings::RateUnit unit)
{
    settings::RowSummaryInput input;
    input.style = "number";
    input.visible = visible;
    input.unavailable = false;
    input.thresholds = false;
    input.rateUnit = unit;
    return input;
}

}  // namespace

TEST(indicators_row_summary_thresholds_both_languages)
{
    const Entries pt = ReadIndicatorStrings("pt-BR");
    const Entries en = ReadIndicatorStrings("en-US");
    CHECK(!pt.empty());
    CHECK(!en.empty());

    // Number, bar and columns with percent limits, and a temperature with degrees Celsius.
    CHECK_EQ(settings::RowSummary(Thresholds("number", true, L"70%", L"90%"), TextsOf(pt)),
             std::wstring(L"N\u00FAmero \u00B7 aten\u00E7\u00E3o em 70% \u00B7 cr\u00EDtico em 90%"));
    CHECK_EQ(settings::RowSummary(Thresholds("bar", true, L"80%", L"95%"), TextsOf(pt)),
             std::wstring(L"Barra \u00B7 aten\u00E7\u00E3o em 80% \u00B7 cr\u00EDtico em 95%"));
    CHECK_EQ(settings::RowSummary(Thresholds("columns", true, L"70%", L"90%"), TextsOf(pt)),
             std::wstring(L"Colunas \u00B7 aten\u00E7\u00E3o em 70% \u00B7 cr\u00EDtico em 90%"));
    CHECK_EQ(settings::RowSummary(Thresholds("number", true, L"80\u00B0C", L"90\u00B0C"), TextsOf(pt)),
             std::wstring(L"N\u00FAmero \u00B7 aten\u00E7\u00E3o em 80\u00B0C \u00B7 cr\u00EDtico em 90\u00B0C"));

    CHECK_EQ(settings::RowSummary(Thresholds("number", true, L"70%", L"90%"), TextsOf(en)),
             std::wstring(L"Number \u00B7 warning at 70% \u00B7 critical at 90%"));
    CHECK_EQ(settings::RowSummary(Thresholds("bar", true, L"80%", L"95%"), TextsOf(en)),
             std::wstring(L"Bar \u00B7 warning at 80% \u00B7 critical at 95%"));
    CHECK_EQ(settings::RowSummary(Thresholds("columns", true, L"70%", L"90%"), TextsOf(en)),
             std::wstring(L"Columns \u00B7 warning at 70% \u00B7 critical at 90%"));
    CHECK_EQ(settings::RowSummary(Thresholds("number", true, L"80\u00B0C", L"90\u00B0C"), TextsOf(en)),
             std::wstring(L"Number \u00B7 warning at 80\u00B0C \u00B7 critical at 90\u00B0C"));
}

TEST(indicators_row_summary_hidden_and_unavailable_both_languages)
{
    const Entries pt = ReadIndicatorStrings("pt-BR");
    const Entries en = ReadIndicatorStrings("en-US");

    // A hidden row reads hidden, whatever its style and limits.
    CHECK_EQ(settings::RowSummary(Thresholds("number", false, L"70%", L"90%"), TextsOf(pt)), std::wstring(L"Oculto na bandeja"));
    CHECK_EQ(settings::RowSummary(Thresholds("number", false, L"70%", L"90%"), TextsOf(en)), std::wstring(L"Hidden in the tray"));
    CHECK_EQ(settings::RowSummary(Rate(false, settings::RateUnit::Mib), TextsOf(pt)), std::wstring(L"Oculto na bandeja"));
    CHECK_EQ(settings::RowSummary(Rate(false, settings::RateUnit::Mib), TextsOf(en)), std::wstring(L"Hidden in the tray"));

    // An explicitly unavailable row says so before anything else, hidden or not.
    settings::RowSummaryInput dimmed = Thresholds("number", true, L"70%", L"90%");
    dimmed.unavailable = true;
    CHECK_EQ(settings::RowSummary(dimmed, TextsOf(pt)), std::wstring(L"Indispon\u00EDvel neste computador"));
    CHECK_EQ(settings::RowSummary(dimmed, TextsOf(en)), std::wstring(L"Not available on this computer"));
    dimmed.visible = false;
    CHECK_EQ(settings::RowSummary(dimmed, TextsOf(pt)), std::wstring(L"Indispon\u00EDvel neste computador"));
    CHECK_EQ(settings::RowSummary(dimmed, TextsOf(en)), std::wstring(L"Not available on this computer"));

    // An unknown state is not unavailable: the row reads as usual, with its values.
    settings::RowSummaryInput unknown = Thresholds("number", true, L"70%", L"90%");
    CHECK_EQ(settings::RowSummary(unknown, TextsOf(pt)), std::wstring(L"N\u00FAmero \u00B7 aten\u00E7\u00E3o em 70% \u00B7 cr\u00EDtico em 90%"));
    CHECK_EQ(settings::RowSummary(unknown, TextsOf(en)), std::wstring(L"Number \u00B7 warning at 70% \u00B7 critical at 90%"));
}

TEST(indicators_row_summary_rate_units_both_languages)
{
    const Entries pt = ReadIndicatorStrings("pt-BR");
    const Entries en = ReadIndicatorStrings("en-US");

    // Rates have no thresholds: the line names the style and the unit choice.
    CHECK_EQ(settings::RowSummary(Rate(true, settings::RateUnit::Auto), TextsOf(pt)),
             std::wstring(L"N\u00FAmero \u00B7 Autom\u00E1tica"));
    CHECK_EQ(settings::RowSummary(Rate(true, settings::RateUnit::Kib), TextsOf(pt)), std::wstring(L"N\u00FAmero \u00B7 KiB/s"));
    CHECK_EQ(settings::RowSummary(Rate(true, settings::RateUnit::Mib), TextsOf(pt)), std::wstring(L"N\u00FAmero \u00B7 MiB/s"));
    CHECK_EQ(settings::RowSummary(Rate(true, settings::RateUnit::Auto), TextsOf(en)), std::wstring(L"Number \u00B7 Automatic"));
    CHECK_EQ(settings::RowSummary(Rate(true, settings::RateUnit::Kib), TextsOf(en)), std::wstring(L"Number \u00B7 KiB/s"));
    CHECK_EQ(settings::RowSummary(Rate(true, settings::RateUnit::Mib), TextsOf(en)), std::wstring(L"Number \u00B7 MiB/s"));
    CHECK_EQ(settings::RowSummary(Rate(true, settings::RateUnit::Bit), TextsOf(pt)), std::wstring(L"N\u00FAmero \u00B7 bit/s"));
    CHECK_EQ(settings::RowSummary(Rate(true, settings::RateUnit::Bit), TextsOf(en)), std::wstring(L"Number \u00B7 bit/s"));
}

TEST(indicators_row_summary_without_thresholds_is_the_style_only)
{
    const Entries pt = ReadIndicatorStrings("pt-BR");
    const Entries en = ReadIndicatorStrings("en-US");

    // A threshold row whose limits the file does not hold shows its style and nothing else.
    settings::RowSummaryInput input = Thresholds("bar", true, L"", L"");
    input.warn.reset();
    input.crit.reset();
    CHECK_EQ(settings::RowSummary(input, TextsOf(pt)), std::wstring(L"Barra"));
    CHECK_EQ(settings::RowSummary(input, TextsOf(en)), std::wstring(L"Bar"));
}

TEST(indicators_row_style_choices)
{
    CHECK_EQ(settings::kStyleValues[0], std::string_view("number"));
    CHECK_EQ(settings::kStyleValues[1], std::string_view("bar"));
    CHECK_EQ(settings::kStyleValues[2], std::string_view("columns"));
    CHECK_EQ(settings::StyleIndexOf("number").value_or(99), std::size_t{0});
    CHECK_EQ(settings::StyleIndexOf("bar").value_or(99), std::size_t{1});
    CHECK_EQ(settings::StyleIndexOf("columns").value_or(99), std::size_t{2});
    CHECK(!settings::StyleIndexOf("spark").has_value());
    CHECK(!settings::StyleIndexOf("").has_value());
}

TEST(indicators_row_style_values_in_tray_mode_are_the_windows_names)
{
    // Tray mode offers number, bar and columns for every indicator, as before the taskbar mode.
    const std::vector<std::string_view> tray{ "number", "bar", "columns" };
    CHECK(settings::StyleValuesOf("cpu", false) == tray);
    CHECK(settings::StyleValuesOf("net", false) == tray);
    CHECK(settings::StyleValuesOf("disk", false) == tray);
    CHECK(settings::StyleValuesOf("tmp", false) == tray);
}

TEST(indicators_row_style_values_in_taskbar_mode_are_the_macos_list)
{
    // Taskbar mode offers the canonical macOS names of the module, in the order of WidgetStyles.h. The aliases bars and columns
    // are left out: they stand for chart, which the list already holds.
    CHECK(settings::StyleValuesOf("cpu", true) == (std::vector<std::string_view>{ "chart", "ring", "glyph", "text" }));
    CHECK(settings::StyleValuesOf("gpu", true) == (std::vector<std::string_view>{ "chart", "ring", "glyph", "text" }));
    CHECK(settings::StyleValuesOf("mem", true) == (std::vector<std::string_view>{ "chart", "ring", "glyph", "text" }));
    CHECK(settings::StyleValuesOf("disk", true) == (std::vector<std::string_view>{ "read_write", "ring", "glyph", "text" }));
    CHECK(settings::StyleValuesOf("net", true) == (std::vector<std::string_view>{ "chart", "text" }));
    CHECK(settings::StyleValuesOf("tmp", true) == (std::vector<std::string_view>{ "chart", "ring", "glyph", "text" }));
    // A module the table does not know offers nothing in taskbar mode.
    CHECK(settings::StyleValuesOf("unknown", true).empty());
}

TEST(indicators_row_taskbar_values_mirror_widget_styles)
{
    // The lists are read from the table of WidgetStyles.h, so the page and the widget offer the same names and default.
    for (const vitalis::ModuleStyles& row : vitalis::kModuleStyles) {
        std::vector<std::string_view> expected;
        for (const std::string_view style : row.styles) {
            if (style.empty()) {
                break;
            }
            if (style == "bars") {
                // An alias of chart: the list holds the canonical names only.
                continue;
            }
            expected.push_back(style);
        }
        CHECK(settings::StyleValuesOf(row.code, true) == expected);
        CHECK(settings::ShownStyleOf(row.code, true, "no_such_style") == row.defaultStyle);
    }
}

TEST(indicators_row_style_field_follows_the_display_mode)
{
    // Tray mode reads and writes style_windows; taskbar mode reads and writes style_macos.
    CHECK_EQ(settings::StyleFieldOf(false), std::string_view("style_windows"));
    CHECK_EQ(settings::StyleFieldOf(true), std::string_view("style_macos"));
}

TEST(indicators_row_shown_style_and_index_per_mode)
{
    // A stored value the mode offers is shown as it is.
    CHECK_EQ(settings::ShownStyleOf("cpu", false, "bar"), std::string_view("bar"));
    // A stored alias of the taskbar mode shows the canonical style it draws as: bars and columns are the area chart.
    CHECK_EQ(settings::ShownStyleOf("cpu", true, "bars"), std::string_view("chart"));
    CHECK_EQ(settings::ShownStyleOf("cpu", true, "columns"), std::string_view("chart"));
    CHECK_EQ(settings::ShownStyleOf("disk", true, "read_write"), std::string_view("read_write"));
    // A value the mode does not offer, or no value, shows the default of the mode: number in tray mode, the module default in
    // taskbar mode.
    CHECK_EQ(settings::ShownStyleOf("cpu", false, "chart"), std::string_view("number"));
    CHECK_EQ(settings::ShownStyleOf("cpu", false, ""), std::string_view("number"));
    CHECK_EQ(settings::ShownStyleOf("cpu", true, "number"), std::string_view("chart"));
    CHECK_EQ(settings::ShownStyleOf("disk", true, "chart"), std::string_view("read_write"));
    CHECK_EQ(settings::ShownStyleOf("tmp", true, ""), std::string_view("glyph"));
    CHECK_EQ(settings::ShownStyleOf("tmp", true, "spark"), std::string_view("glyph"));
    // The ComboBox position of a shown style, in the list of its mode.
    CHECK_EQ(settings::StyleIndexIn("cpu", true, "text").value_or(99), std::size_t{ 3 });
    CHECK_EQ(settings::StyleIndexIn("tmp", true, "glyph").value_or(99), std::size_t{ 2 });
    CHECK_EQ(settings::StyleIndexIn("cpu", false, "columns").value_or(99), std::size_t{ 2 });
    // The position of an alias is the position of the chart it draws as: bars is the chart of cpu and of net, at 0.
    CHECK_EQ(settings::StyleIndexIn("cpu", true, "bars").value_or(99), std::size_t{ 0 });
    CHECK_EQ(settings::StyleIndexIn("net", true, "bars").value_or(99), std::size_t{ 0 });
    CHECK(!settings::StyleIndexIn("net", true, "ring").has_value());
    CHECK(!settings::StyleIndexIn("cpu", false, "chart").has_value());
}

TEST(indicators_row_style_names_both_languages)
{
    const Entries pt = ReadIndicatorStrings("pt-BR");
    const Entries en = ReadIndicatorStrings("en-US");
    const settings::RowTexts ptTexts = TextsOf(pt);
    const settings::RowTexts enTexts = TextsOf(en);

    // The tray names are the Number, Bar and Columns of the tray ComboBox.
    CHECK_EQ(settings::StyleChoiceName("bar", false, ptTexts), std::wstring(L"Barra"));
    CHECK_EQ(settings::StyleChoiceName("bar", false, enTexts), std::wstring(L"Bar"));

    // The taskbar names: the area chart and its aliases bars and columns, the ring, the icon, the text and the mirrored chart.
    CHECK_EQ(settings::StyleChoiceName("chart", true, ptTexts), Text(pt, "settings.indicators.style.chart"));
    CHECK_EQ(settings::StyleChoiceName("bars", true, ptTexts), Text(pt, "settings.indicators.style.chart"));
    CHECK_EQ(settings::StyleChoiceName("columns", true, ptTexts), Text(pt, "settings.indicators.style.chart"));
    CHECK_EQ(settings::StyleChoiceName("ring", true, ptTexts), Text(pt, "settings.indicators.style.ring"));
    CHECK_EQ(settings::StyleChoiceName("glyph", true, ptTexts), Text(pt, "settings.indicators.style.glyph"));
    CHECK_EQ(settings::StyleChoiceName("text", true, ptTexts), Text(pt, "settings.indicators.style.text"));
    CHECK_EQ(settings::StyleChoiceName("read_write", true, ptTexts), Text(pt, "settings.indicators.style.read_write"));
    CHECK_EQ(settings::StyleChoiceName("chart", true, enTexts), std::wstring(L"Label and chart"));
    CHECK_EQ(settings::StyleChoiceName("bars", true, enTexts), std::wstring(L"Label and chart"));
    CHECK_EQ(settings::StyleChoiceName("columns", true, enTexts), std::wstring(L"Label and chart"));
    CHECK_EQ(settings::StyleChoiceName("ring", true, enTexts), std::wstring(L"Ring and value"));
    CHECK_EQ(settings::StyleChoiceName("glyph", true, enTexts), std::wstring(L"Icon and value"));
    CHECK_EQ(settings::StyleChoiceName("text", true, enTexts), std::wstring(L"Text only"));
    CHECK_EQ(settings::StyleChoiceName("read_write", true, enTexts), std::wstring(L"Read and write"));
}

TEST(indicators_row_summary_names_the_style_of_the_mode)
{
    const Entries pt = ReadIndicatorStrings("pt-BR");
    const Entries en = ReadIndicatorStrings("en-US");

    // In taskbar mode the summary names the macOS style: the alias bars reads as the area chart.
    settings::RowSummaryInput chart = Thresholds("bars", true, L"70%", L"90%");
    chart.taskbar = true;
    CHECK_EQ(settings::RowSummary(chart, TextsOf(pt)),
             settings::FormatText(Text(pt, "settings.indicators.summary.thresholds"), { Text(pt, "settings.indicators.style.chart"), L"70%", L"90%" }));
    CHECK_EQ(settings::RowSummary(chart, TextsOf(en)),
             settings::FormatText(Text(en, "settings.indicators.summary.thresholds"), { L"Label and chart", L"70%", L"90%" }));

    settings::RowSummaryInput disk = Thresholds("read_write", true, L"80%", L"95%");
    disk.taskbar = true;
    CHECK_EQ(settings::RowSummary(disk, TextsOf(en)),
             settings::FormatText(Text(en, "settings.indicators.summary.thresholds"), { L"Read and write", L"80%", L"95%" }));

    // In tray mode the same row keeps the tray name of its style.
    settings::RowSummaryInput tray = Thresholds("bar", true, L"70%", L"90%");
    CHECK_EQ(settings::RowSummary(tray, TextsOf(en)), settings::FormatText(Text(en, "settings.indicators.summary.thresholds"), { L"Bar", L"70%", L"90%" }));
}

TEST(indicators_row_rate_unit_choices_and_values)
{
    // The ComboBox items are Automatic, KiB/s, MiB/s and bit/s, in that order.
    CHECK_EQ(std::size(settings::kRateUnitChoices), std::size_t{4});
    CHECK(settings::kRateUnitChoices[0] == settings::RateUnit::Auto);
    CHECK(settings::kRateUnitChoices[1] == settings::RateUnit::Kib);
    CHECK(settings::kRateUnitChoices[2] == settings::RateUnit::Mib);
    CHECK(settings::kRateUnitChoices[3] == settings::RateUnit::Bit);

    // The stored values of the contract: auto, kib, mib and bit, and nothing else.
    CHECK_EQ(settings::RateUnitValue(settings::RateUnit::Auto), std::string_view("auto"));
    CHECK_EQ(settings::RateUnitValue(settings::RateUnit::Kib), std::string_view("kib"));
    CHECK_EQ(settings::RateUnitValue(settings::RateUnit::Mib), std::string_view("mib"));
    CHECK_EQ(settings::RateUnitValue(settings::RateUnit::Bit), std::string_view("bit"));
    for (const settings::RateUnit unit : settings::kRateUnitChoices) {
        const auto back = settings::RateUnitOf(settings::RateUnitValue(unit));
        CHECK(back.has_value());
        CHECK(back.value_or(settings::RateUnit::Mib) == unit);
    }
    CHECK(settings::RateUnitOf("bit").value_or(settings::RateUnit::Auto) == settings::RateUnit::Bit);
    CHECK(!settings::RateUnitOf("gib").has_value());
    CHECK(!settings::RateUnitOf("KIB").has_value());
    CHECK(!settings::RateUnitOf("BIT").has_value());
    CHECK(!settings::RateUnitOf("").has_value());
}

TEST(indicators_row_reorder_moves_and_clamps_at_the_ends)
{
    using settings::MoveTo;
    using settings::MovedOrder;
    const std::vector<std::size_t> none;

    CHECK(MovedOrder(3, 1, MoveTo::Up) == (std::vector<std::size_t>{1, 0, 2}));
    CHECK(MovedOrder(3, 1, MoveTo::Down) == (std::vector<std::size_t>{0, 2, 1}));
    CHECK(MovedOrder(3, 2, MoveTo::Start) == (std::vector<std::size_t>{2, 0, 1}));
    CHECK(MovedOrder(3, 0, MoveTo::End) == (std::vector<std::size_t>{1, 2, 0}));

    // Clamp: a row at the end it moves toward does not move, and nothing changes.
    CHECK(MovedOrder(3, 0, MoveTo::Up) == none);
    CHECK(MovedOrder(3, 2, MoveTo::Down) == none);
    CHECK(MovedOrder(3, 0, MoveTo::Start) == none);
    CHECK(MovedOrder(3, 2, MoveTo::End) == none);
    // A single row, an empty list and an index outside the list do not move either.
    CHECK(MovedOrder(1, 0, MoveTo::Up) == none);
    CHECK(MovedOrder(1, 0, MoveTo::Down) == none);
    CHECK(MovedOrder(0, 0, MoveTo::End) == none);
    CHECK(MovedOrder(3, 5, MoveTo::Up) == none);
}

TEST(indicators_row_reorder_to_any_position)
{
    // A drag ends at any position: the row leaves its place and is put at the target of the shorter list.
    CHECK(settings::MovedOrderTo(3, 0, 2) == (std::vector<std::size_t>{1, 2, 0}));
    CHECK(settings::MovedOrderTo(3, 2, 0) == (std::vector<std::size_t>{2, 0, 1}));
    CHECK(settings::MovedOrderTo(4, 1, 2) == (std::vector<std::size_t>{0, 2, 1, 3}));
    // The same place, or a place outside the list, changes nothing.
    CHECK(settings::MovedOrderTo(3, 1, 1) == std::vector<std::size_t>{});
    CHECK(settings::MovedOrderTo(3, 1, 3) == std::vector<std::size_t>{});
    CHECK(settings::MovedOrderTo(3, 3, 0) == std::vector<std::size_t>{});
}

TEST(indicators_row_reorder_gives_the_order_and_the_patch)
{
    const std::vector<std::string> ids{ "cpu", "gpu", "mem" };
    // Moving mem up gives cpu, mem, gpu.
    const std::vector<std::size_t> order = settings::MovedOrder(ids.size(), 2, settings::MoveTo::Up);
    CHECK(settings::InOrder(ids, order) == (std::vector<std::string>{ "cpu", "mem", "gpu" }));

    // The patch carries the entries in that order (each entry is its JSON text).
    // The entries are the JSON text of each row, in the same original order as ids.
    const std::vector<std::string> entries{ R"({"id":"cpu"})", R"({"id":"gpu"})", R"({"id":"mem"})" };
    CHECK_EQ(settings::IndicatorsPatchOf(settings::InOrder(entries, order)),
             std::string(R"({"indicators":[{"id":"cpu"},{"id":"mem"},{"id":"gpu"}]})"));

    // No move: the order is kept as it was.
    CHECK(settings::InOrder(ids, std::vector<std::size_t>{}) == ids);
}

TEST(indicators_groups_tray_mode_keeps_every_id_alone)
{
    // Tray mode shows every indicator as its own item, the network pair included.
    const std::vector<std::string> ids{ "cpu", "net.down", "net.up", "mem" };
    CHECK(settings::IndicatorGroups(ids, false) == (std::vector<std::vector<std::size_t>>{ { 0 }, { 1 }, { 2 }, { 3 } }));
}

TEST(indicators_groups_taskbar_mode_fuses_the_network_pair)
{
    // Taskbar mode draws net.down and net.up as one fused item: its group holds both indexes.
    const std::vector<std::string> ids{ "cpu", "net.down", "net.up", "mem" };
    CHECK(settings::IndicatorGroups(ids, true) == (std::vector<std::vector<std::size_t>>{ { 0 }, { 1, 2 }, { 3 } }));
}

TEST(indicators_groups_fused_item_sits_at_its_first_member)
{
    // net.up comes first here: the group sits at index 1 and lists its members ascending.
    const std::vector<std::string> ids{ "cpu", "net.up", "mem", "net.down" };
    CHECK(settings::IndicatorGroups(ids, true) == (std::vector<std::vector<std::size_t>>{ { 0 }, { 1, 3 }, { 2 } }));
}

TEST(indicators_groups_network_id_without_the_other_stays_alone)
{
    // One network id is a singleton group in taskbar mode, whichever of the two it is.
    CHECK(settings::IndicatorGroups(std::vector<std::string>{ "net.up" }, true) == (std::vector<std::vector<std::size_t>>{ { 0 } }));
    const std::vector<std::string> ids{ "cpu", "net.down", "mem" };
    CHECK(settings::IndicatorGroups(ids, true) == (std::vector<std::vector<std::size_t>>{ { 0 }, { 1 }, { 2 } }));
}

TEST(indicators_groups_group_of_index)
{
    const std::vector<std::string> ids{ "cpu", "net.down", "net.up", "mem" };
    const std::vector<std::vector<std::size_t>> groups = settings::IndicatorGroups(ids, true);
    CHECK_EQ(settings::GroupOfIndex(groups, 0), std::size_t{ 0 });
    CHECK_EQ(settings::GroupOfIndex(groups, 1), std::size_t{ 1 });
    CHECK_EQ(settings::GroupOfIndex(groups, 2), std::size_t{ 1 });
    CHECK_EQ(settings::GroupOfIndex(groups, 3), std::size_t{ 2 });
    // An index that no group holds gives the number of groups.
    CHECK_EQ(settings::GroupOfIndex(groups, 9), groups.size());
}

TEST(indicators_groups_stored_order_from_group_order)
{
    const std::vector<std::string> ids{ "cpu", "net.down", "net.up", "mem" };
    const std::vector<std::vector<std::size_t>> groups = settings::IndicatorGroups(ids, true);
    CHECK(settings::StoredOrderFromGroups(groups, { 1, 0, 2 }) == (std::vector<std::size_t>{ 1, 2, 0, 3 }));
    CHECK(settings::StoredOrderFromGroups(groups, { 0, 1, 2 }) == (std::vector<std::size_t>{ 0, 1, 2, 3 }));
    // An empty order, one of another length, or one that repeats or leaves out a group gives nothing.
    CHECK(settings::StoredOrderFromGroups(groups, {}) == (std::vector<std::size_t>{}));
    CHECK(settings::StoredOrderFromGroups(groups, { 0, 1 }) == (std::vector<std::size_t>{}));
    CHECK(settings::StoredOrderFromGroups(groups, { 0, 1, 2, 3 }) == (std::vector<std::size_t>{}));
    CHECK(settings::StoredOrderFromGroups(groups, { 1, 1, 2 }) == (std::vector<std::size_t>{}));
    CHECK(settings::StoredOrderFromGroups(groups, { 0, 1, 3 }) == (std::vector<std::size_t>{}));
}

TEST(indicators_groups_moved_order_keeps_the_fused_item_together)
{
    using settings::MoveTo;
    const std::vector<std::string> ids{ "cpu", "net.down", "net.up", "mem" };
    const std::vector<std::vector<std::size_t>> groups = settings::IndicatorGroups(ids, true);
    // The fused item is group 1 of the three groups, with the stored indexes 1 and 2.
    const std::size_t count = groups.size();
    const std::size_t network = settings::GroupOfIndex(groups, 1);
    CHECK_EQ(network, std::size_t{ 1 });
    CHECK(settings::StoredOrderFromGroups(groups, settings::MovedOrder(count, network, MoveTo::Up)) == (std::vector<std::size_t>{ 1, 2, 0, 3 }));
    CHECK(settings::StoredOrderFromGroups(groups, settings::MovedOrder(count, network, MoveTo::Down)) == (std::vector<std::size_t>{ 0, 3, 1, 2 }));
    CHECK(settings::StoredOrderFromGroups(groups, settings::MovedOrder(count, network, MoveTo::Start)) == (std::vector<std::size_t>{ 1, 2, 0, 3 }));
    CHECK(settings::StoredOrderFromGroups(groups, settings::MovedOrder(count, network, MoveTo::End)) == (std::vector<std::size_t>{ 0, 3, 1, 2 }));
}

TEST(indicators_groups_moved_fused_item_down_with_net_up_first)
{
    // net.up comes first: the fused item sits at index 1 with the members 1 and 3. Moving it down swaps it with mem.
    const std::vector<std::string> ids{ "cpu", "net.up", "mem", "net.down" };
    const std::vector<std::vector<std::size_t>> groups = settings::IndicatorGroups(ids, true);
    CHECK(groups == (std::vector<std::vector<std::size_t>>{ { 0 }, { 1, 3 }, { 2 } }));
    const std::vector<std::size_t> groupOrder = settings::MovedOrder(groups.size(), 1, settings::MoveTo::Down);
    CHECK(groupOrder == (std::vector<std::size_t>{ 0, 2, 1 }));
    CHECK(settings::StoredOrderFromGroups(groups, groupOrder) == (std::vector<std::size_t>{ 0, 2, 1, 3 }));
}

TEST(indicators_row_reset_patch_text)
{
    // contracts.md: a reset of the section is a null member (Reset a section).
    CHECK_EQ(settings::ResetIndicatorsPatch(), std::string(R"({"indicators":null})"));
}

TEST(indicators_row_unavailable_from_capabilities_json)
{
    // Only an explicit available:false dims a row (the reason is kept for the caller).
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(
        R"json({"schema": 1, "written_at_ms": 5, "modules": {"gpu": {"available": false, "reason": "no_hardware"}, "cpu": {"available": true}, "tmp": {"available": false, "reason": "no_sensor"}}, "gpus": [], "volumes": [], "fps": {"available": false}})json");
    CHECK(caps.has_value());

    const settings::ModuleState gpu = settings::ModuleStateOf("gpu", caps);
    CHECK(gpu.unavailable());
    CHECK_EQ(gpu.reason, std::string("no_hardware"));

    const settings::ModuleState tmp = settings::ModuleStateOf("tmp", caps);
    CHECK(tmp.unavailable());
    CHECK_EQ(tmp.reason, std::string("no_sensor"));
}

TEST(indicators_row_module_state_absent_document_is_unknown)
{
    // No capabilities.json yet (the resident has not written it): the state is unknown, not unavailable.
    const settings::ModuleState gpu = settings::ModuleStateOf("gpu", std::nullopt);
    CHECK(gpu.status == settings::ModuleStatus::Unknown);
    CHECK(!gpu.unavailable());
    CHECK(gpu.reason.empty());
}

TEST(indicators_row_module_state_empty_or_malformed_document_is_unknown)
{
    // A document that cannot be parsed reaches the rule as nullopt, the same as a missing one.
    const char* const documents[] = { "", "{", "not json", R"json({"schema": 1})json", R"json({"schema": 1, "written_at_ms": 5, "modules": {"gpu": {}}, "gpus": [], "volumes": [], "fps": {"available": false}})json" };
    for (const char* text : documents) {
        const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(text);
        CHECK(!caps.has_value());
        const settings::ModuleState gpu = settings::ModuleStateOf("gpu", caps);
        CHECK(gpu.status == settings::ModuleStatus::Unknown);
        CHECK(!gpu.unavailable());
    }
}

TEST(indicators_row_module_state_document_without_module_is_unknown)
{
    // A valid document that does not mention the module says nothing about it.
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(
        R"json({"schema": 1, "written_at_ms": 5, "modules": {"cpu": {"available": true}}, "gpus": [], "volumes": [], "fps": {"available": false}})json");
    CHECK(caps.has_value());
    const settings::ModuleState gpu = settings::ModuleStateOf("gpu", caps);
    CHECK(gpu.status == settings::ModuleStatus::Unknown);
    CHECK(!gpu.unavailable());
}

TEST(indicators_row_module_state_available_true_is_available)
{
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(
        R"json({"schema": 1, "written_at_ms": 5, "modules": {"cpu": {"available": true}}, "gpus": [], "volumes": [], "fps": {"available": false}})json");
    CHECK(caps.has_value());
    const settings::ModuleState cpu = settings::ModuleStateOf("cpu", caps);
    CHECK(cpu.status == settings::ModuleStatus::Available);
    CHECK(!cpu.unavailable());
    CHECK(cpu.reason.empty());
}

TEST(indicators_row_module_state_explicit_unavailable_dims_the_row)
{
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(
        R"json({"schema": 1, "written_at_ms": 5, "modules": {"gpu": {"available": false, "reason": "no_hardware"}}, "gpus": [], "volumes": [], "fps": {"available": false}})json");
    CHECK(caps.has_value());
    const settings::ModuleState gpu = settings::ModuleStateOf("gpu", caps);
    CHECK(gpu.status == settings::ModuleStatus::Unavailable);
    CHECK(gpu.unavailable());
    CHECK_EQ(gpu.reason, std::string("no_hardware"));
}

TEST(indicators_row_tmp_row_is_not_dimmed_when_the_thermal_probe_succeeds)
{
    // When probe.thermal succeeds (the Tier B processor temperature works), the core writes tmp as available, so the Settings
    // tmp row is not dimmed (FR-016). The sensors object of the same document is read alongside it.
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(
        R"json({"schema": 1, "written_at_ms": 5, "modules": {"tmp": {"available": true}}, "gpus": [], "volumes": [], "fps": {"available": false}, "sensors": {"cpu_temperature": "ok"}})json");
    CHECK(caps.has_value());
    const settings::ModuleState tmp = settings::ModuleStateOf("tmp", caps);
    CHECK(tmp.status == settings::ModuleStatus::Available);
    CHECK(!tmp.unavailable());
    CHECK(tmp.reason.empty());
}

TEST(indicators_row_summary_needs_elevation_both_languages)
{
    const Entries pt = ReadIndicatorStrings("pt-BR");
    const Entries en = ReadIndicatorStrings("en-US");
    CHECK(!pt.empty());
    CHECK(!en.empty());

    // A row unavailable for needs_elevation says what to turn on, in both languages.
    settings::RowSummaryInput dimmed = Thresholds("number", true, L"70%", L"90%");
    dimmed.unavailable = true;
    dimmed.unavailableReason = "needs_elevation";
    CHECK_EQ(settings::RowSummary(dimmed, TextsOf(pt)), std::wstring(L"Requer o modo elevado"));
    CHECK_EQ(settings::RowSummary(dimmed, TextsOf(en)), std::wstring(L"Requires the elevated mode"));

    // Any other unavailable reason keeps the generic text.
    dimmed.unavailableReason = "no_sensor";
    CHECK_EQ(settings::RowSummary(dimmed, TextsOf(pt)), Text(pt, "settings.indicators.unavailable"));
    CHECK_EQ(settings::RowSummary(dimmed, TextsOf(en)), std::wstring(L"Not available on this computer"));

    // Without the elevated-mode text the generic text stays, so a row is never blank.
    settings::RowTexts withoutElevation = TextsOf(pt);
    withoutElevation.needsElevation.clear();
    dimmed.unavailableReason = "needs_elevation";
    CHECK_EQ(settings::RowSummary(dimmed, withoutElevation), Text(pt, "settings.indicators.unavailable"));
}

TEST(indicators_row_tmp_needs_elevation_is_unavailable_with_its_reason)
{
    // Without elevation the processor temperature is unavailable with needs_elevation: the row is dimmed and keeps the reason.
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(
        R"json({"schema": 1, "written_at_ms": 5, "modules": {"tmp": {"available": false, "reason": "needs_elevation"}}, "gpus": [], "volumes": [], "fps": {"available": false}})json");
    CHECK(caps.has_value());
    const settings::ModuleState tmp = settings::ModuleStateOf("tmp", caps);
    CHECK(tmp.unavailable());
    CHECK_EQ(tmp.reason, std::string("needs_elevation"));
}

TEST(indicators_row_field_path_of_validation_error)
{
    // The core names the first invalid field as indicators[n].member (contracts.md, validation errors).
    const auto warn = settings::ParseIndicatorField("indicators[2].warn");
    CHECK(warn.has_value());
    if (warn) {
        CHECK_EQ(warn->index, std::size_t{2});
        CHECK_EQ(warn->member, std::string("warn"));
    }
    const auto ten = settings::ParseIndicatorField("indicators[10].crit");
    CHECK(ten.has_value());
    if (ten) {
        CHECK_EQ(ten->index, std::size_t{10});
        CHECK_EQ(ten->member, std::string("crit"));
    }
    CHECK(!settings::ParseIndicatorField("disks[0].label").has_value());
    CHECK(!settings::ParseIndicatorField("indicators[x].warn").has_value());
    CHECK(!settings::ParseIndicatorField("indicators[2]").has_value());
    CHECK(!settings::ParseIndicatorField("").has_value());
    // The index limit is 1000000: that index is read, the next one is not.
    CHECK(settings::ParseIndicatorField("indicators[1000000].warn").has_value());
    CHECK(!settings::ParseIndicatorField("indicators[1000001].warn").has_value());
    // A member name must follow the dot.
    CHECK(!settings::ParseIndicatorField("indicators[2].").has_value());
}

// Regression guard for E_INVALIDARG (0x80070057): Windows App SDK 2.5.1 refuses a geometry taken from the application resources
// as the Data of a Path (found 2026-12-07). The page may set Data only with a copy from IconGeometryOf. The XAML runtime
// cannot be run in tests.exe, so this checks the source of the page.
TEST(indicators_row_page_sets_path_data_only_from_copies)
{
    const fs::path file = RepositoryRoot() / "native" / "windows" / "VitalisSettings" / "IndicatorsPage.xaml.cpp";
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    const std::string source = text.str();
    CHECK(!source.empty());

    std::size_t calls = 0;
    std::size_t copies = 0;
    // Only a call on an object (".Data(") counts, so a longer name ending in Data( does not; each call must take the copy.
    for (std::size_t at = source.find(".Data("); at != std::string::npos; at = source.find(".Data(", at + 1)) {
        ++calls;
        if (source.compare(at + 1, std::string("Data(ui::IconGeometryOf(").size(), "Data(ui::IconGeometryOf(") == 0) {
            ++copies;
        }
    }
    CHECK_EQ(calls, copies);
    CHECK_EQ(copies, std::size_t{ 2 });
}

TEST(indicators_row_format_text_replaces_placeholders)
{
    CHECK_EQ(settings::FormatText(L"{0} \u00B7 {1}", { L"a", L"b" }), std::wstring(L"a \u00B7 b"));
    // A placeholder without a value stays as it is.
    CHECK_EQ(settings::FormatText(L"{0} {1}", { L"a" }), std::wstring(L"a {1}"));
    CHECK_EQ(settings::FormatText(L"no placeholder", {}), std::wstring(L"no placeholder"));
}
