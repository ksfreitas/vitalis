// Tests for the process rows of a module's details (Platform/ProcessRows.{h,cpp}; design ModuleDetails).
//
// Pure rows: the rows are ranked by value, the larger first; equal values are ordered by name, then by text, so
// the order does not change between ticks. A NaN value ranks last. Each bar length comes from the value. A percent
// scale divides by 100; a size scale divides by the largest shown value. NaN and negative values draw no bar, and
// every bar is clamped to 0 to 1. The number of rows is the caller's count (the process_rows setting).

#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/ProcessRows.h"

#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using vitalis::BuildProcessRows;
using vitalis::ClampProcessRows;
using vitalis::kDefaultProcessRows;
using vitalis::PanelProcess;
using vitalis::ProcessRow;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kTolerance = 0.001;

PanelProcess Process(std::string name, double value, std::string text)
{
    PanelProcess process;
    process.name = std::move(name);
    process.value = value;
    process.text = std::move(text);
    return process;
}

bool Near(double actual, double expected)
{
    return std::fabs(actual - expected) <= kTolerance;
}

}  // namespace

// The default count is 4, and the setting's range is 1 to 50.
TEST(process_rows_default_count_is_four_and_range_is_one_to_fifty)
{
    CHECK_EQ(kDefaultProcessRows, std::size_t{4});
    CHECK_EQ(vitalis::kMinProcessRows, std::size_t{1});
    CHECK_EQ(vitalis::kMaxProcessRows, std::size_t{50});
}

// A setting value is kept between 1 and 50: 0 and negative values give 1, 51 gives 50.
TEST(process_rows_clamp_keeps_the_setting_in_range)
{
    CHECK_EQ(ClampProcessRows(0), std::size_t{1});
    CHECK_EQ(ClampProcessRows(-3), std::size_t{1});
    CHECK_EQ(ClampProcessRows(1), std::size_t{1});
    CHECK_EQ(ClampProcessRows(4), std::size_t{4});
    CHECK_EQ(ClampProcessRows(50), std::size_t{50});
    CHECK_EQ(ClampProcessRows(51), std::size_t{50});
}

// No processes give no rows, whatever the count.
TEST(process_rows_empty_list)
{
    const std::vector<ProcessRow> rows = BuildProcessRows({}, true, kDefaultProcessRows);
    CHECK(rows.empty());
}

// Only the first four processes are shown at the default count, in value order (these values are already ranked), with
// their text copied.
TEST(process_rows_keeps_first_four_in_order)
{
    const std::vector<PanelProcess> processes = {
        Process("Alpha", 6.0, "6%"),
        Process("Bravo", 5.0, "5%"),
        Process("Charlie", 4.0, "4%"),
        Process("Delta", 3.0, "3%"),
        Process("Echo", 2.0, "2%"),
        Process("Foxtrot", 1.0, "1%"),
    };
    const std::vector<ProcessRow> rows = BuildProcessRows(processes, true, kDefaultProcessRows);
    CHECK_EQ(rows.size(), std::size_t{4});
    if (rows.size() != 4) {
        return;
    }
    CHECK_EQ(rows[0].name, std::string("Alpha"));
    CHECK_EQ(rows[1].name, std::string("Bravo"));
    CHECK_EQ(rows[2].name, std::string("Charlie"));
    CHECK_EQ(rows[3].name, std::string("Delta"));
    CHECK_EQ(rows[0].text, std::string("6%"));
    CHECK_EQ(rows[3].text, std::string("3%"));
}

// The row count is the argument: 1, 4, 10 and 50 rows of a list of 60 processes, and a list shorter than the count gives
// only its own processes.
TEST(process_rows_honours_the_row_count)
{
    std::vector<PanelProcess> processes;
    for (int i = 0; i < 60; ++i) {
        processes.push_back(Process("P" + std::to_string(i), 60.0 - i, std::to_string(60 - i) + "%"));
    }
    for (std::size_t count : {std::size_t{1}, std::size_t{4}, std::size_t{10}, std::size_t{50}}) {
        const std::vector<ProcessRow> rows = BuildProcessRows(processes, true, count);
        CHECK_EQ(rows.size(), count);
    }

    const std::vector<PanelProcess> three = {
        Process("A", 3.0, "3%"),
        Process("B", 2.0, "2%"),
        Process("C", 1.0, "1%"),
    };
    CHECK_EQ(BuildProcessRows(three, true, 10).size(), std::size_t{3});
}

// The first row is the largest process whatever the count, and a single row keeps only it.
TEST(process_rows_one_row_keeps_the_largest)
{
    const std::vector<PanelProcess> processes = {
        Process("Low", 1.0, "1%"),
        Process("High", 9.0, "9%"),
        Process("Mid", 5.0, "5%"),
    };
    const std::vector<ProcessRow> rows = BuildProcessRows(processes, true, 1);
    CHECK_EQ(rows.size(), std::size_t{1});
    if (rows.size() != 1) {
        return;
    }
    CHECK_EQ(rows[0].name, std::string("High"));
}

// Percent scale: the bar is value / 100. Negative and NaN values draw nothing, and 150 is clamped to a
// full bar. The rows come in value order: 150, 17.7, -1, NaN.
TEST(process_rows_percent_scale)
{
    const std::vector<PanelProcess> processes = {
        Process("Compiler", 150.0, "150%"),
        Process("Browser", 17.7, "17.7%"),
        Process("Idle", -1.0, "-1%"),
        Process("Missing", kNaN, "--"),
    };
    const std::vector<ProcessRow> rows = BuildProcessRows(processes, true, kDefaultProcessRows);
    CHECK_EQ(rows.size(), std::size_t{4});
    if (rows.size() != 4) {
        return;
    }
    CHECK(Near(static_cast<double>(rows[0].fraction), 1.0));
    CHECK(Near(static_cast<double>(rows[1].fraction), 0.177));
    CHECK(Near(static_cast<double>(rows[2].fraction), 0.0));
    CHECK(Near(static_cast<double>(rows[3].fraction), 0.0));
}

// The larger value comes first, whatever the order of the input.
TEST(process_rows_rank_by_value_first)
{
    const std::vector<PanelProcess> processes = {
        Process("Low", 1.0, "1%"),
        Process("High", 9.0, "9%"),
        Process("Mid", 5.0, "5%"),
    };
    const std::vector<ProcessRow> rows = BuildProcessRows(processes, true, kDefaultProcessRows);
    CHECK_EQ(rows.size(), std::size_t{3});
    if (rows.size() != 3) {
        return;
    }
    CHECK_EQ(rows[0].name, std::string("High"));
    CHECK_EQ(rows[1].name, std::string("Mid"));
    CHECK_EQ(rows[2].name, std::string("Low"));
}

// Equal values keep one order whatever the order of the core's list: the name decides, then the text.
TEST(process_rows_equal_values_order_by_name)
{
    const std::vector<PanelProcess> forward = {
        Process("Zeta", 2.0, "2%"),
        Process("Alpha", 2.0, "2%"),
        Process("Mid", 5.0, "5%"),
        Process("Beta", 2.0, "2%"),
    };
    const std::vector<PanelProcess> backward = {
        Process("Beta", 2.0, "2%"),
        Process("Mid", 5.0, "5%"),
        Process("Alpha", 2.0, "2%"),
        Process("Zeta", 2.0, "2%"),
    };
    const std::vector<ProcessRow> first = BuildProcessRows(forward, true, kDefaultProcessRows);
    const std::vector<ProcessRow> second = BuildProcessRows(backward, true, kDefaultProcessRows);
    CHECK_EQ(first.size(), std::size_t{4});
    CHECK_EQ(second.size(), std::size_t{4});
    if (first.size() != 4 || second.size() != 4) {
        return;
    }
    CHECK_EQ(first[0].name, std::string("Mid"));
    CHECK_EQ(first[1].name, std::string("Alpha"));
    CHECK_EQ(first[2].name, std::string("Beta"));
    CHECK_EQ(first[3].name, std::string("Zeta"));
    for (std::size_t i = 0; i < first.size() && i < second.size(); ++i) {
        CHECK_EQ(first[i].name, second[i].name);
    }
}

// Same name and same value: the text decides, so the order does not depend on the core's list either.
TEST(process_rows_same_name_and_value_order_by_text)
{
    const std::vector<PanelProcess> forward = {
        Process("Chrome", 2.0, "2%"),
        Process("Chrome", 2.0, "1%"),
    };
    const std::vector<PanelProcess> backward = {
        Process("Chrome", 2.0, "1%"),
        Process("Chrome", 2.0, "2%"),
    };
    const std::vector<ProcessRow> first = BuildProcessRows(forward, true, kDefaultProcessRows);
    const std::vector<ProcessRow> second = BuildProcessRows(backward, true, kDefaultProcessRows);
    CHECK_EQ(first.size(), std::size_t{2});
    CHECK_EQ(second.size(), std::size_t{2});
    if (first.size() != 2 || second.size() != 2) {
        return;
    }
    CHECK_EQ(first[0].text, std::string("1%"));
    CHECK_EQ(first[1].text, std::string("2%"));
    CHECK_EQ(second[0].text, std::string("1%"));
    CHECK_EQ(second[1].text, std::string("2%"));
}

// A NaN value ranks after every number.
TEST(process_rows_nan_ranks_last)
{
    const std::vector<PanelProcess> processes = {
        Process("Missing", kNaN, "--"),
        Process("Small", 0.5, "0.5%"),
    };
    const std::vector<ProcessRow> rows = BuildProcessRows(processes, true, kDefaultProcessRows);
    CHECK_EQ(rows.size(), std::size_t{2});
    if (rows.size() != 2) {
        return;
    }
    CHECK_EQ(rows[0].name, std::string("Small"));
    CHECK_EQ(rows[1].name, std::string("Missing"));
}

// Size scale: the bar is value / the largest shown value, so the largest row is a full bar.
TEST(process_rows_size_scale)
{
    const std::vector<PanelProcess> processes = {
        Process("Editor", 22.5, "22.5 GB"),
        Process("Shell", 4.4, "4.4 GB"),
        Process("Service", 4.0, "4.0 GB"),
        Process("Tool", 2.5, "2.5 GB"),
    };
    const std::vector<ProcessRow> rows = BuildProcessRows(processes, false, kDefaultProcessRows);
    CHECK_EQ(rows.size(), std::size_t{4});
    if (rows.size() != 4) {
        return;
    }
    CHECK(Near(static_cast<double>(rows[0].fraction), 1.0));
    CHECK(Near(static_cast<double>(rows[1].fraction), 0.1956));
    CHECK(Near(static_cast<double>(rows[2].fraction), 0.1778));
    CHECK(Near(static_cast<double>(rows[3].fraction), 0.1111));
}

// Size scale with no positive value: every bar is 0 and the division never runs.
TEST(process_rows_all_zero_sizes)
{
    const std::vector<PanelProcess> processes = {
        Process("Empty", 0.0, "0 B"),
        Process("Also empty", 0.0, "0 B"),
    };
    const std::vector<ProcessRow> rows = BuildProcessRows(processes, false, kDefaultProcessRows);
    CHECK_EQ(rows.size(), std::size_t{2});
    if (rows.size() != 2) {
        return;
    }
    CHECK(Near(static_cast<double>(rows[0].fraction), 0.0));
    CHECK(Near(static_cast<double>(rows[1].fraction), 0.0));
}

// A positive infinite value on a size scale is the largest one: it draws a full bar, and the finite value beside it
// draws none (its fraction is zero against an infinite largest value).
TEST(process_rows_infinite_size_takes_the_full_bar)
{
    const std::vector<PanelProcess> processes = {
        Process("Huge", std::numeric_limits<double>::infinity(), "inf"),
        Process("Four", 4.0, "4.0 GB"),
    };
    const std::vector<ProcessRow> rows = BuildProcessRows(processes, false, kDefaultProcessRows);
    CHECK_EQ(rows.size(), std::size_t{2});
    if (rows.size() != 2) {
        return;
    }
    CHECK_EQ(rows[0].name, std::string("Huge"));
    CHECK(Near(static_cast<double>(rows[0].fraction), 1.0));
    CHECK(Near(static_cast<double>(rows[1].fraction), 0.0));
}

// maxRows limits the rows: two of four processes give two rows.
TEST(process_rows_max_rows)
{
    const std::vector<PanelProcess> processes = {
        Process("Alpha", 4.0, "4%"),
        Process("Bravo", 3.0, "3%"),
        Process("Charlie", 2.0, "2%"),
        Process("Delta", 1.0, "1%"),
    };
    const std::vector<ProcessRow> rows = BuildProcessRows(processes, true, 2);
    CHECK_EQ(rows.size(), std::size_t{2});
}

// A process without a rate: the core sends "value": null with the em dash text. It is parsed with a zero value and keeps its
// text, the ranking puts it after the rated rows, and its bar is empty.
TEST(process_rows_null_value_from_the_core_keeps_the_dash_and_draws_no_bar)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "cpu", "hero": {"text": "53%"}, "processes": [
          {"name": "Browser", "value": 17.7, "text": "17,7%"},
          {"name": "Service", "value": null, "text": ")json" + std::string("\xE2\x80\x94") + R"json("}]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->processes.size(), std::size_t{2});
    if (data->processes.size() != 2) {
        return;
    }
    // The em dash (U+2014) in UTF-8; the JSON null value gives 0.
    CHECK_EQ(data->processes[1].text, std::string("\xE2\x80\x94"));
    CHECK(data->processes[1].value == 0.0);

    const std::vector<ProcessRow> rows = BuildProcessRows(data->processes, true, kDefaultProcessRows);
    CHECK_EQ(rows.size(), std::size_t{2});
    if (rows.size() != 2) {
        return;
    }
    CHECK_EQ(rows[0].name, std::string("Browser"));
    CHECK_EQ(rows[1].name, std::string("Service"));
    CHECK_EQ(rows[1].text, std::string("\xE2\x80\x94"));
    CHECK(Near(static_cast<double>(rows[1].fraction), 0.0));
}
