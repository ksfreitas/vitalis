// Tests for the Network panel's process card (Platform/NetProcessCard): the card is shown when the core sent the list and no
// reason hides it (ADR 0009: without elevation the core sends processes_reason and no list), the rows keep the core's order,
// each row carries its name, its download text and its upload text, and at most the reserved rows are taken.
#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/NetProcessCard.h"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

vitalis::PanelNetProcess Row(const std::string& name, const std::string& down, const std::string& up)
{
    vitalis::PanelNetProcess row;
    row.name = name;
    row.text = down + " + " + up;
    row.downText = down;
    row.upText = up;
    row.valueBytesPerS = 1.0;
    return row;
}

vitalis::PanelData NetData(bool listSent, std::optional<int> reason, std::vector<vitalis::PanelNetProcess> rows)
{
    vitalis::PanelData data;
    data.module = "net";
    data.processListSent = listSent;
    data.netProcessesReason = reason;
    data.netProcesses = std::move(rows);
    return data;
}

}  // namespace

// The card is shown when the list was sent, even empty (the empty line of the card says there is no process).
TEST(net_card_is_shown_when_the_list_is_sent)
{
    CHECK(vitalis::ShowNetProcessCard(NetData(true, std::nullopt, {})));
    CHECK(vitalis::ShowNetProcessCard(NetData(true, std::nullopt, {Row("Navegador", "2 MiB/s", "1 MiB/s")})));
}

// Without the key there is no card: nothing to show.
TEST(net_card_is_hidden_when_the_list_is_not_sent)
{
    CHECK(!vitalis::ShowNetProcessCard(NetData(false, std::nullopt, {})));
}

// processes_reason hides the card, whatever the reason (needs_elevation is 9; another reason hides it too).
TEST(net_card_is_hidden_when_a_reason_is_sent)
{
    CHECK(!vitalis::ShowNetProcessCard(NetData(false, 9, {})));
    CHECK(!vitalis::ShowNetProcessCard(NetData(true, 9, {})));
    CHECK(!vitalis::ShowNetProcessCard(NetData(true, 3, {Row("Steam", "1 MiB/s", "0 B/s")})));
}

// Without administrator rights the core never gives the list, so the card is never shown: not for the open-time data (an
// empty list with no reason, before the first core answer), and the card does not reserve the room of the list either.
TEST(net_process_card_hidden_without_elevation_even_with_a_list_and_no_reason)
{
    CHECK(!vitalis::ShowNetProcessCard(NetData(true, std::nullopt, {}), false));
}

// With administrator rights the list of the core shows the card, as before.
TEST(net_process_card_shown_with_elevation_and_a_list)
{
    CHECK(vitalis::ShowNetProcessCard(NetData(true, std::nullopt, {Row("Navegador", "2 MiB/s", "1 MiB/s")}), true));
}

// The one-argument call keeps the rule of the core: a list with no reason shows the card.
TEST(net_process_card_possible_defaults_to_true)
{
    CHECK(vitalis::ShowNetProcessCard(NetData(true, std::nullopt, {})));
}

// The rows are the list in the core's order, each with its name and the two directions in the order received, sent.
TEST(net_card_rows_keep_the_core_order_with_both_directions)
{
    const std::vector<vitalis::NetProcessLine> lines = vitalis::NetProcessLines(
        NetData(true, std::nullopt,
                {Row("Navegador", "2 MiB/s", "1 MiB/s"), Row("Steam", "1 MiB/s", "0 B/s"),
                 Row("OneDrive", "128 KiB/s", "128 KiB/s")}),
        4);
    CHECK_EQ(lines.size(), std::size_t{3});
    if (lines.size() != 3) {
        return;
    }
    CHECK_EQ(lines[0].name, std::wstring(L"Navegador"));
    CHECK_EQ(lines[0].received, std::wstring(L"2 MiB/s"));
    CHECK_EQ(lines[0].sent, std::wstring(L"1 MiB/s"));
    CHECK_EQ(lines[1].name, std::wstring(L"Steam"));
    CHECK_EQ(lines[1].sent, std::wstring(L"0 B/s"));
    CHECK_EQ(lines[2].name, std::wstring(L"OneDrive"));
    CHECK_EQ(lines[2].received, std::wstring(L"128 KiB/s"));
}

// A row without a direction text shows the em dash, so the column is never empty.
TEST(net_card_row_without_a_direction_shows_an_em_dash)
{
    vitalis::PanelNetProcess row;
    row.name = "Steam";
    row.text = "1 MiB/s";
    const std::vector<vitalis::NetProcessLine> lines = vitalis::NetProcessLines(NetData(true, std::nullopt, {row}), 4);
    CHECK_EQ(lines.size(), std::size_t{1});
    if (lines.size() != 1) {
        return;
    }
    CHECK_EQ(lines[0].received, std::wstring(L"\u2014"));
    CHECK_EQ(lines[0].sent, std::wstring(L"\u2014"));
}

// At most the reserved rows are taken: the fifth row of the core is not shown.
TEST(net_card_takes_at_most_the_reserved_rows)
{
    const std::vector<vitalis::NetProcessLine> lines = vitalis::NetProcessLines(
        NetData(true, std::nullopt,
                {Row("A", "1 KiB/s", "0 B/s"), Row("B", "1 KiB/s", "0 B/s"), Row("C", "1 KiB/s", "0 B/s"),
                 Row("D", "1 KiB/s", "0 B/s"), Row("E", "1 KiB/s", "0 B/s")}),
        4);
    CHECK_EQ(lines.size(), std::size_t{4});
    if (lines.size() == 4) {
        CHECK_EQ(lines[3].name, std::wstring(L"D"));
    }
}

// An empty list has no rows: the card then shows its empty line.
TEST(net_card_empty_list_has_no_rows)
{
    CHECK(vitalis::NetProcessLines(NetData(true, std::nullopt, {}), 4).empty());
}

// The rows are the process_rows setting: one row takes the first process only, ten rows take all three.
TEST(net_card_row_count_is_the_setting)
{
    const vitalis::PanelData data = NetData(true, std::nullopt,
                                            {Row("A", "1 KiB/s", "0 B/s"), Row("B", "1 KiB/s", "0 B/s"),
                                             Row("C", "1 KiB/s", "0 B/s")});
    const std::vector<vitalis::NetProcessLine> one = vitalis::NetProcessLines(data, 1);
    CHECK_EQ(one.size(), std::size_t{1});
    if (one.size() == 1) {
        CHECK_EQ(one[0].name, std::wstring(L"A"));
    }
    CHECK_EQ(vitalis::NetProcessLines(data, 10).size(), std::size_t{3});
}
