// Accessible model of the panels (T094, FR-036): the items, their names, their roles, their order and their
// rectangles. The UI Automation provider (Vitalis/Panels/PanelAccessibility) exposes only what this model builds.
// Non-ASCII text is written with \u escapes, because the projects do not compile sources as UTF-8.
#include "TestHarness.h"

#include "Platform/PanelA11yModel.h"
#include "Platform/PanelSizing.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using vitalis::A11yEventKind;
using vitalis::A11yFingerprint;
using vitalis::A11yItem;
using vitalis::A11yRect;
using vitalis::A11yRole;
using vitalis::ChartSummaryParts;
using vitalis::LatestValue;
using vitalis::PanelA11yBuilder;
using vitalis::PanelRect;

constexpr float kWidth = 340.0f;
constexpr float kHeight = 320.0f;

A11yRect Box(float left, float top, float right, float bottom)
{
    return A11yRect{left, top, right, bottom};
}

std::vector<std::wstring> RangeLabels()
{
    return {L"1 h", L"6 h", L"12 h", L"24 h", L"7 d"};
}

std::vector<A11yRect> RangeRects()
{
    std::vector<A11yRect> rects;
    for (int i = 0; i < 5; ++i) {
        const float left = 24.0f + static_cast<float>(i) * 60.0f;
        rects.push_back(Box(left, 104.0f, left + 56.0f, 128.0f));
    }
    return rects;
}

// A panel with a header, the five range buttons, a chart, two numbers and four process rows (two of them filled).
void BuildSamplePanel(PanelA11yBuilder& b)
{
    b.AddHeader(L"CPU", L"53%", L"Normal", Box(12, 12, 328, 46));
    b.AddRange(RangeLabels(), 2, RangeRects());
    b.AddChart(L"History", L"Time window: 12 h. Latest value: User 16%. Peak in period: 69%.", Box(24, 154, 316, 250));
    b.AddText(L"User", L"16%", L"", Box(24, 308, 316, 324));
    b.AddText(L"System", L"37%", L"", Box(24, 326, 316, 340));
    b.AddText(L"Browser", L"17.7%", L"", Box(24, 380, 316, 396));
    b.AddText(L"Shell", L"4.1%", L"", Box(24, 402, 316, 418));
    b.AddText(L"", L"", L"", Box(24, 424, 316, 440));
    b.AddText(L"", L"", L"", Box(24, 446, 316, 462));
}

}  // namespace

TEST(a11y_root_name_is_title_and_state_word)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddHeader(L"CPU", L"53%", L"Normal", Box(12, 12, 328, 46));
    CHECK(b.RootName() == L"CPU, Normal");
}

TEST(a11y_header_name_has_title_value_and_state_word)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddHeader(L"CPU", L"53%", L"Normal", Box(12, 12, 328, 46));
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].role == A11yRole::Text);
    CHECK(b.Items()[0].name == L"CPU, 53%, Normal");
}

TEST(a11y_header_appends_the_state_word_it_is_given)
{
    // The builder appends the word it is given; the mapping of each state to its word is the caller's (the panel
    // content), so this test checks that every word given reaches the name (FR-036: the state is a word, never only a color).
    const std::wstring words[] = {L"Normal", L"Aten\u00E7\u00E3o", L"Cr\u00EDtico", L"Indispon\u00EDvel"};
    for (const std::wstring& word : words) {
        PanelA11yBuilder b(kWidth, kHeight);
        b.AddHeader(L"GPU", L"71%", word, Box(12, 12, 328, 46));
        CHECK(b.RootName().find(word) != std::wstring::npos);
        CHECK(b.Items()[0].name.find(word) != std::wstring::npos);
    }
}

TEST(a11y_header_without_data_is_title_only)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddHeader(L"CPU", L"", L"", Box(12, 12, 328, 46));
    CHECK(b.RootName() == L"CPU");
    CHECK(b.Items()[0].name == L"CPU");
}

TEST(a11y_range_buttons_mark_only_the_selected_range)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddRange(RangeLabels(), 2, RangeRects());
    CHECK(b.Items().size() == 5);
    std::size_t selectedCount = 0;
    for (std::size_t i = 0; i < b.Items().size(); ++i) {
        const A11yItem& item = b.Items()[i];
        CHECK(item.role == A11yRole::RadioButton);
        CHECK(item.name == RangeLabels()[i]);
        CHECK(item.rangeIndex == i);
        CHECK(item.selected == (i == 2));
        if (item.selected) {
            ++selectedCount;
        }
    }
    CHECK(selectedCount == 1);
}

TEST(a11y_range_buttons_and_chart_are_the_keyboard_focus_stops)
{
    // The chart is a focus stop too: Tab reaches it between the range buttons and the list rows, and UI Automation can focus it.
    PanelA11yBuilder b(kWidth, kHeight);
    BuildSamplePanel(b);
    for (const A11yItem& item : b.Items()) {
        CHECK(item.focusable == (item.role == A11yRole::RadioButton || item.role == A11yRole::Image));
    }
}

TEST(a11y_chart_summary_has_window_length_and_peak)
{
    ChartSummaryParts parts;
    parts.windowLabel = L"Time window";
    parts.windowText = L"12 h";
    parts.latestLabel = L"Latest value";
    parts.latestText = L"User 16%";
    parts.peakLabel = L"Peak in period";
    parts.peakText = L"69%";
    const std::wstring summary = vitalis::ComposeChartSummary(parts);
    CHECK(summary == L"Time window: 12 h. Latest value: User 16%. Peak in period: 69%.");
    CHECK(summary.find(L"12 h") != std::wstring::npos);
    CHECK(summary.find(L"69%") != std::wstring::npos);
}

TEST(a11y_chart_summary_uses_the_live_value)
{
    // The sentence states the live value the header shows (4%). The history gives only the peak; its last bucket is not an
    // input, so a stale value cannot reach the sentence.
    ChartSummaryParts parts;
    parts.windowLabel = L"Time window";
    parts.windowText = L"12 h";
    parts.latestLabel = L"Latest value";
    parts.latestText = vitalis::ComposeLatestValues({LatestValue{L"User", L"4%"}});
    parts.peakLabel = L"Peak in period";
    parts.peakText = L"9%";
    CHECK(vitalis::ComposeChartSummary(parts) == L"Time window: 12 h. Latest value: User 4%. Peak in period: 9%.");
}

TEST(a11y_chart_summary_omits_latest_value_without_live_value)
{
    // No live value: the sentence has no latest-value part, so no number is read out for it.
    ChartSummaryParts parts;
    parts.windowLabel = L"Time window";
    parts.windowText = L"1 h";
    parts.latestLabel = L"Latest value";
    parts.peakLabel = L"Peak in period";
    parts.peakText = L"\u2014";
    const std::wstring summary = vitalis::ComposeChartSummary(parts);
    CHECK(summary == L"Time window: 1 h. Peak in period: \u2014.");
    CHECK(summary.find(L"Latest value") == std::wstring::npos);
}

TEST(a11y_latest_values_name_each_series_with_its_live_text)
{
    CHECK(vitalis::ComposeLatestValues({LatestValue{L"User", L"16%"}, LatestValue{L"System", L"37%"}}) ==
          L"User 16%, System 37%");
    CHECK(vitalis::ComposeLatestValues({LatestValue{L"Charge", L"84%"}}) == L"Charge 84%");
}

TEST(a11y_latest_values_leave_out_series_without_live_text)
{
    CHECK(vitalis::ComposeLatestValues({LatestValue{L"User", L""}, LatestValue{L"System", L"37%"}}) == L"System 37%");
    CHECK(vitalis::ComposeLatestValues({LatestValue{L"User", L""}}).empty());
    CHECK(vitalis::ComposeLatestValues({}).empty());
}

TEST(a11y_chart_item_name_is_title_and_summary)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddChart(L"History", L"Time window: 12 h.", Box(24, 154, 316, 250));
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].role == A11yRole::Image);
    CHECK(b.Items()[0].name == L"History. Time window: 12 h.");
}

TEST(a11y_text_name_has_label_and_value)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddText(L"User", L"16%", L"", Box(24, 308, 316, 324));
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].role == A11yRole::Text);
    CHECK(b.Items()[0].name == L"User: 16%");
}

TEST(a11y_text_name_adds_state_word_when_given)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddText(L"Disk", L"40%", L"Normal", Box(24, 308, 316, 324));
    CHECK(b.Items()[0].name == L"Disk: 40%, Normal");
}

TEST(a11y_range_button_with_an_empty_label_is_skipped_and_keeps_its_index)
{
    // The empty label gives no button; the third button keeps its own range index and its selected flag.
    PanelA11yBuilder b(kWidth, kHeight);
    const std::vector<std::wstring> labels = {L"1 h", L"", L"12 h"};
    const std::vector<A11yRect> rects = {Box(24, 104, 80, 128), Box(84, 104, 140, 128), Box(144, 104, 200, 128)};
    b.AddRange(labels, 2, rects);
    CHECK_EQ(b.Items().size(), std::size_t{2});
    if (b.Items().size() == 2) {
        CHECK(b.Items()[0].name == L"1 h");
        CHECK(b.Items()[1].name == L"12 h");
        CHECK_EQ(b.Items()[1].rangeIndex, std::size_t{2});
        CHECK(b.Items()[1].selected);
    }
}

TEST(a11y_empty_rows_are_not_exposed)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddText(L"", L"", L"", Box(24, 308, 316, 324));
    CHECK(b.Items().empty());
    b.AddText(L"Edge", L"", L"", Box(24, 308, 316, 324));
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].name == L"Edge");
}

TEST(a11y_process_card_exposes_only_filled_rows_of_four)
{
    // The process card reserves four rows; the rows without a process are added empty and are not exposed.
    PanelA11yBuilder b(kWidth, kHeight);
    const std::wstring names[4] = {L"explorer.exe", L"chrome.exe", L"", L""};
    const std::wstring values[4] = {L"17.7%", L"4.1%", L"", L""};
    for (std::size_t i = 0; i < 4; ++i) {
        const float top = 424.0f + static_cast<float>(i) * 22.0f;
        b.AddText(names[i], values[i], L"", Box(24, top, 316, top + 16.0f));
    }
    CHECK(b.Items().size() == 2);
    CHECK(b.Items()[0].name == L"explorer.exe: 17.7%");
    CHECK(b.Items()[1].name == L"chrome.exe: 4.1%");
}

TEST(a11y_items_follow_reading_order)
{
    PanelA11yBuilder b(kWidth, kHeight);
    BuildSamplePanel(b);
    const std::vector<A11yItem>& items = b.Items();
    // Header, five range buttons, chart, two numbers and the two filled process rows.
    CHECK(items.size() == 1 + 5 + 1 + 2 + 2);
    CHECK(items[0].role == A11yRole::Text);
    for (std::size_t i = 1; i <= 5; ++i) {
        CHECK(items[i].role == A11yRole::RadioButton);
    }
    CHECK(items[6].role == A11yRole::Image);
    CHECK(items[7].name == L"User: 16%");
    CHECK(items[8].name == L"System: 37%");
    CHECK(items[9].name == L"Browser: 17.7%");
    CHECK(items[10].name == L"Shell: 4.1%");
}

TEST(a11y_rects_are_clamped_inside_the_panel)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddHeader(L"CPU", L"53%", L"Normal", Box(-5, -5, 400, 46));
    b.AddText(L"CPU", L"1", L"", Box(24, 300, 400, 400));
    b.AddChart(L"History", L"x", Box(-20, 154, 316, 250));
    for (const A11yItem& item : b.Items()) {
        CHECK(item.rect.left >= 0.0f);
        CHECK(item.rect.top >= 0.0f);
        CHECK(item.rect.right <= kWidth);
        CHECK(item.rect.bottom <= kHeight);
        CHECK(item.rect.left <= item.rect.right);
        CHECK(item.rect.top <= item.rect.bottom);
    }
    CHECK(b.Items()[1].rect.right == kWidth);
    CHECK(b.Items()[1].rect.bottom == kHeight);
}

TEST(a11y_equal_data_gives_equal_items)
{
    PanelA11yBuilder first(kWidth, kHeight);
    PanelA11yBuilder second(kWidth, kHeight);
    BuildSamplePanel(first);
    BuildSamplePanel(second);
    CHECK(first.Items().size() == second.Items().size());
    CHECK(first.RootName() == second.RootName());
    for (std::size_t i = 0; i < first.Items().size() && i < second.Items().size(); ++i) {
        CHECK(first.Items()[i].name == second.Items()[i].name);
        CHECK(first.Items()[i].role == second.Items()[i].role);
    }
}

TEST(a11y_dip_rect_scales_with_dpi_from_window_origin)
{
    // 144 dpi is 1.5 pixels per DIP, and the window origin is added.
    const PanelRect pixels = vitalis::A11yRectToPixels(Box(0, 0, 340, 48), 144, PanelRect{100, 200, 0, 0});
    CHECK(pixels.left == 100);
    CHECK(pixels.top == 200);
    CHECK(pixels.right == 610);
    CHECK(pixels.bottom == 272);
}

TEST(a11y_dip_rect_at_96_dpi_is_unchanged)
{
    const PanelRect pixels = vitalis::A11yRectToPixels(Box(12, 68, 328, 300), 96, PanelRect{0, 0, 0, 0});
    CHECK(pixels.left == 12);
    CHECK(pixels.top == 68);
    CHECK(pixels.right == 328);
    CHECK(pixels.bottom == 300);
}

TEST(a11y_dip_rect_with_dpi_zero_counts_as_96)
{
    const PanelRect pixels = vitalis::A11yRectToPixels(Box(12, 68, 328, 300), 0, PanelRect{0, 0, 0, 0});
    CHECK(pixels.left == 12);
    CHECK(pixels.top == 68);
    CHECK(pixels.right == 328);
    CHECK(pixels.bottom == 300);
}

namespace {

std::vector<A11yItem> SampleItems()
{
    PanelA11yBuilder b(kWidth, kHeight);
    BuildSamplePanel(b);
    return b.Items();
}

A11yFingerprint Fingerprint(std::uint64_t structure, std::uint64_t text)
{
    return A11yFingerprint{structure, text};
}

}  // namespace

TEST(a11y_fingerprint_is_the_same_for_the_same_items)
{
    PanelA11yBuilder first(kWidth, kHeight);
    PanelA11yBuilder second(kWidth, kHeight);
    BuildSamplePanel(first);
    BuildSamplePanel(second);
    CHECK(vitalis::FingerprintOf(first.RootName(), first.Items()) ==
          vitalis::FingerprintOf(second.RootName(), second.Items()));
}

TEST(a11y_fingerprint_text_change_keeps_the_structure)
{
    const std::wstring root = L"CPU, Normal";
    std::vector<A11yItem> items = SampleItems();
    const A11yFingerprint before = vitalis::FingerprintOf(root, items);
    items[7].name = L"User: 17%";
    const A11yFingerprint after = vitalis::FingerprintOf(root, items);
    CHECK(after.structure == before.structure);
    CHECK(after.text != before.text);
}

TEST(a11y_fingerprint_count_or_role_change_changes_the_structure)
{
    const std::wstring root = L"CPU, Normal";
    const std::vector<A11yItem> items = SampleItems();
    const A11yFingerprint before = vitalis::FingerprintOf(root, items);
    std::vector<A11yItem> fewer = items;
    fewer.pop_back();
    CHECK(vitalis::FingerprintOf(root, fewer).structure != before.structure);
    std::vector<A11yItem> reroled = items;
    reroled[6].role = A11yRole::Text;  // the chart is an image
    CHECK(vitalis::FingerprintOf(root, reroled).structure != before.structure);
}

TEST(a11y_fingerprint_selection_change_is_text)
{
    const std::wstring root = L"CPU, Normal";
    std::vector<A11yItem> items = SampleItems();
    const A11yFingerprint before = vitalis::FingerprintOf(root, items);
    items[3].selected = false;  // range 2 was selected
    items[4].selected = true;   // range 3 is selected now
    const A11yFingerprint after = vitalis::FingerprintOf(root, items);
    CHECK(after.structure == before.structure);
    CHECK(after.text != before.text);
}

TEST(a11y_event_identical_state_raises_nothing)
{
    const A11yFingerprint state = Fingerprint(7, 42);
    CHECK(vitalis::ShouldRaiseA11yEvent(state, state, vitalis::kA11yNeverRaised, 10000) == A11yEventKind::None);
    CHECK(vitalis::ShouldRaiseA11yEvent(state, state, 1000, 1100) == A11yEventKind::None);
    CHECK(vitalis::ShouldRaiseA11yEvent(state, state, 1000, 9000) == A11yEventKind::None);
}

TEST(a11y_event_structure_change_is_raised_at_once)
{
    // The number or the roles of the items changed: raised even within the interval of the text events.
    CHECK(vitalis::ShouldRaiseA11yEvent(Fingerprint(7, 42), Fingerprint(8, 42), 1000, 1100) ==
          A11yEventKind::Structure);
    CHECK(vitalis::ShouldRaiseA11yEvent(Fingerprint(7, 42), Fingerprint(8, 43), 1000, 1100) ==
          A11yEventKind::Structure);
}

TEST(a11y_event_text_change_within_five_seconds_raises_nothing)
{
    CHECK(vitalis::ShouldRaiseA11yEvent(Fingerprint(7, 42), Fingerprint(7, 43), 1000, 1100) == A11yEventKind::None);
    CHECK(vitalis::ShouldRaiseA11yEvent(Fingerprint(7, 42), Fingerprint(7, 43), 1000, 5999) == A11yEventKind::None);
}

TEST(a11y_event_text_change_after_five_seconds_raises_text)
{
    CHECK(vitalis::ShouldRaiseA11yEvent(Fingerprint(7, 42), Fingerprint(7, 43), 1000, 6000) == A11yEventKind::Text);
}

TEST(a11y_event_first_text_change_is_not_held_back)
{
    CHECK(vitalis::ShouldRaiseA11yEvent(Fingerprint(7, 42), Fingerprint(7, 43), vitalis::kA11yNeverRaised, 0) ==
          A11yEventKind::Text);
}

TEST(a11y_list_row_name_and_flags)
{
    // A selectable row of a list: its name is built like a text item, it is a focus stop and it selects its row index.
    PanelA11yBuilder b(340, 600);
    b.AddRow(L"Disk C", L"42%", L"Normal", true, 1, Box(24, 100, 316, 120));
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].role == A11yRole::ListItem);
    CHECK(b.Items()[0].name == L"Disk C: 42%, Normal");
    CHECK(b.Items()[0].focusable);
    CHECK(b.Items()[0].selected);
    CHECK(b.Items()[0].rowIndex == 1);
    CHECK(b.Items()[0].rect.left == 24);
    CHECK(b.Items()[0].rect.top == 100);
    CHECK(b.Items()[0].rect.right == 316);
    CHECK(b.Items()[0].rect.bottom == 120);
}

TEST(a11y_list_row_not_selected)
{
    // A row that is not the selected one is still a focus stop; only the selected flag changes.
    PanelA11yBuilder b(340, 600);
    b.AddRow(L"Disk C", L"42%", L"Normal", false, 1, Box(24, 100, 316, 120));
    CHECK(b.Items().size() == 1);
    CHECK(!b.Items()[0].selected);
    CHECK(b.Items()[0].focusable);
}

TEST(a11y_list_row_empty_not_added)
{
    // A row with neither a label nor a value is not exposed, the same rule as a text item.
    PanelA11yBuilder b(340, 600);
    b.AddRow(L"", L"", L"", false, 0, Box(24, 100, 316, 120));
    CHECK(b.Items().empty());
}

TEST(a11y_list_row_rect_clamped)
{
    // The rectangle is clamped to the panel: right to 340 and bottom to 600.
    PanelA11yBuilder b(340, 600);
    b.AddRow(L"Disk C", L"42%", L"Normal", false, 0, Box(24, 100, 400, 700));
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].rect.left == 24);
    CHECK(b.Items()[0].rect.top == 100);
    CHECK(b.Items()[0].rect.right == 340);
    CHECK(b.Items()[0].rect.bottom == 600);
}

TEST(a11y_list_row_structure_differs_from_text)
{
    // The role is part of the structure: a text and a row with the same name have different structures.
    PanelA11yBuilder text(340, 600);
    text.AddText(L"Disk C", L"42%", L"Normal", Box(24, 100, 316, 120));
    PanelA11yBuilder row(340, 600);
    row.AddRow(L"Disk C", L"42%", L"Normal", false, 0, Box(24, 100, 316, 120));
    CHECK(text.Items().size() == 1);
    CHECK(row.Items().size() == 1);
    CHECK(vitalis::FingerprintOf(text.RootName(), text.Items()).structure !=
          vitalis::FingerprintOf(row.RootName(), row.Items()).structure);
}

TEST(a11y_focus_flag_is_off_by_default)
{
    PanelA11yBuilder b(kWidth, kHeight);
    BuildSamplePanel(b);
    for (const A11yItem& item : b.Items()) {
        CHECK(!item.focused);
    }
}

TEST(a11y_focused_range_is_the_only_focused_button)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddRange(RangeLabels(), 2, RangeRects(), 3);
    CHECK(b.Items().size() == 5);
    for (std::size_t i = 0; i < b.Items().size(); ++i) {
        CHECK(b.Items()[i].focused == (i == 3));
    }
}

TEST(a11y_focused_range_out_of_range_marks_nothing)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddRange(RangeLabels(), 2, RangeRects(), 9);
    CHECK(b.Items().size() == 5);
    for (const A11yItem& item : b.Items()) {
        CHECK(!item.focused);
    }
}

TEST(a11y_focused_chart_is_marked_and_focusable)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddChart(L"History", L"Time window: 12 h.", Box(24, 154, 316, 250), true);
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].focused);
    CHECK(b.Items()[0].focusable);
}

TEST(a11y_unfocused_chart_is_focusable_but_not_focused)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddChart(L"History", L"Time window: 12 h.", Box(24, 154, 316, 250));
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].focusable);
    CHECK(!b.Items()[0].focused);
}

TEST(a11y_focused_row_is_marked)
{
    PanelA11yBuilder b(340, 600);
    b.AddRow(L"Disk C", L"42%", L"Normal", false, 1, Box(24, 100, 316, 120), true);
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].focused);
    CHECK(b.Items()[0].focusable);
}

TEST(a11y_focus_move_is_not_a_structure_or_text_change)
{
    // The focus is announced by its own event, so a move of the focus alone leaves the fingerprint as it was.
    const std::wstring root = L"CPU, Normal";
    const std::vector<A11yItem> before = SampleItems();
    std::vector<A11yItem> after = before;
    after[3].focused = true;
    CHECK(vitalis::FingerprintOf(root, after) == vitalis::FingerprintOf(root, before));
}

// The viewport (ADR 0016): the rectangles are built in content coordinates, and ViewItems moves and clips them to the
// visible part of the panel. The defaults (offset 0, the whole panel) keep the items as they are.

TEST(a11y_view_translates_rects_by_the_offset)
{
    PanelA11yBuilder b(kWidth, 400.0f);
    b.AddText(L"User", L"16%", L"", Box(24, 100, 316, 120));
    b.SetViewport(vitalis::A11yViewport{40.0f, 200.0f});
    const std::vector<A11yItem> view = b.ViewItems();
    CHECK(view.size() == 1);
    CHECK(view[0].rect.left == 24.0f);
    CHECK(view[0].rect.top == 60.0f);
    CHECK(view[0].rect.right == 316.0f);
    CHECK(view[0].rect.bottom == 80.0f);
    CHECK(!view[0].offscreen);
    // Items() keeps the content coordinates.
    CHECK(b.Items()[0].rect.top == 100.0f);
    CHECK(b.Items()[0].rect.bottom == 120.0f);
}

TEST(a11y_view_clips_rects_to_the_viewport)
{
    PanelA11yBuilder b(kWidth, 400.0f);
    b.AddText(L"Bottom", L"1", L"", Box(24, 150, 316, 250));
    b.AddText(L"Top", L"2", L"", Box(24, 20, 316, 60));
    b.SetViewport(vitalis::A11yViewport{0.0f, 200.0f});
    const std::vector<A11yItem> bottom = b.ViewItems();
    CHECK(bottom[0].rect.top == 150.0f);
    CHECK(bottom[0].rect.bottom == 200.0f);
    CHECK(!bottom[0].offscreen);

    b.SetViewport(vitalis::A11yViewport{40.0f, 200.0f});
    const std::vector<A11yItem> clipped = b.ViewItems();
    // The top item runs from -20 to 20 on screen: the part above the panel is cut off.
    CHECK(clipped[1].rect.top == 0.0f);
    CHECK(clipped[1].rect.bottom == 20.0f);
    CHECK(!clipped[1].offscreen);
}

TEST(a11y_view_marks_items_without_a_visible_part_offscreen)
{
    PanelA11yBuilder b(kWidth, 400.0f);
    b.AddText(L"Below", L"1", L"", Box(24, 300, 316, 320));
    b.AddText(L"Above", L"2", L"", Box(24, 0, 316, 30));
    b.AddText(L"Shown", L"3", L"", Box(24, 100, 316, 120));
    b.SetViewport(vitalis::A11yViewport{40.0f, 200.0f});
    const std::vector<A11yItem> view = b.ViewItems();
    CHECK(view.size() == 3);
    CHECK(view[0].offscreen);  // on screen at 260 .. 280, below the 200 DIP viewport
    CHECK(view[1].offscreen);  // on screen at -40 .. -10, above the panel
    CHECK(!view[2].offscreen);
    CHECK(view[2].rect.top == 60.0f);
}

TEST(a11y_view_default_keeps_the_items)
{
    // The panel is taller than every row of the sample, so no row is outside it and none is offscreen.
    PanelA11yBuilder b(kWidth, 600.0f);
    BuildSamplePanel(b);
    const std::vector<A11yItem> view = b.ViewItems();
    CHECK(view.size() == b.Items().size());
    for (std::size_t i = 0; i < view.size() && i < b.Items().size(); ++i) {
        const A11yItem& content = b.Items()[i];
        CHECK(view[i].name == content.name);
        CHECK(view[i].rect.left == content.rect.left);
        CHECK(view[i].rect.top == content.rect.top);
        CHECK(view[i].rect.right == content.rect.right);
        CHECK(view[i].rect.bottom == content.rect.bottom);
        CHECK(!view[i].offscreen);
    }
    CHECK(vitalis::FingerprintOf(b.RootName(), view) == vitalis::FingerprintOf(b.RootName(), b.Items()));
}

TEST(a11y_view_height_is_capped_to_the_panel)
{
    // A viewport taller than the panel shows the whole panel: nothing is clipped at the bottom.
    PanelA11yBuilder b(kWidth, 400.0f);
    b.AddText(L"Last", L"1", L"", Box(24, 380, 316, 400));
    b.SetViewport(vitalis::A11yViewport{0.0f, 900.0f});
    const std::vector<A11yItem> view = b.ViewItems();
    CHECK(view[0].rect.bottom == 400.0f);
    CHECK(!view[0].offscreen);
}

TEST(a11y_fingerprint_changes_with_the_offset)
{
    // A scroll raises the structure event, and the text is the same.
    const std::wstring root = L"CPU, Normal";
    const std::vector<A11yItem> items = SampleItems();
    const A11yFingerprint at0 = vitalis::FingerprintOf(root, items, vitalis::A11yViewport{0.0f, 200.0f});
    const A11yFingerprint at40 = vitalis::FingerprintOf(root, items, vitalis::A11yViewport{40.0f, 200.0f});
    CHECK(at40.structure != at0.structure);
    CHECK(at40.text == at0.text);
}

TEST(a11y_fingerprint_changes_with_the_viewport_height)
{
    const std::wstring root = L"CPU, Normal";
    const std::vector<A11yItem> items = SampleItems();
    const A11yFingerprint tall = vitalis::FingerprintOf(root, items, vitalis::A11yViewport{0.0f, 200.0f});
    const A11yFingerprint shorter = vitalis::FingerprintOf(root, items, vitalis::A11yViewport{0.0f, 150.0f});
    CHECK(shorter.structure != tall.structure);
    CHECK(shorter.text == tall.text);
}

TEST(a11y_fingerprint_default_viewport_is_the_default_argument)
{
    const std::wstring root = L"CPU, Normal";
    const std::vector<A11yItem> items = SampleItems();
    CHECK(vitalis::FingerprintOf(root, items) == vitalis::FingerprintOf(root, items, vitalis::A11yViewport{}));
}

// A row with a history (its chart hint is the description): the description is kept out of the name, and the row is a focus stop.

TEST(a11y_history_text_keeps_its_name_and_takes_the_description)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddHistoryText(L"User", L"16%", L"", Box(24, 308, 316, 324), L"Shows the history chart");
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].role == A11yRole::Text);
    CHECK(b.Items()[0].name == L"User: 16%");
    CHECK(b.Items()[0].description == L"Shows the history chart");
    CHECK(b.Items()[0].focusable);
    CHECK(!b.Items()[0].focused);
}

TEST(a11y_history_text_focused_is_marked)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddHistoryText(L"User", L"16%", L"", Box(24, 308, 316, 324), L"Shows the history chart", true);
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].focused);
    CHECK(b.Items()[0].focusable);
}

TEST(a11y_history_text_without_label_and_value_is_not_exposed)
{
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddHistoryText(L"", L"", L"", Box(24, 308, 316, 324), L"Shows the history chart");
    CHECK(b.Items().empty());
}

TEST(a11y_plain_text_has_no_description_and_no_focus)
{
    // A row without a history is as it was: no description and no focus stop.
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddText(L"User", L"16%", L"", Box(24, 308, 316, 324));
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].description.empty());
    CHECK(!b.Items()[0].focusable);
    CHECK(!b.Items()[0].focused);
}

TEST(a11y_list_row_description_keeps_the_name)
{
    PanelA11yBuilder b(340, 600);
    b.AddRow(L"Disk C", L"42%", L"Normal", false, 1, Box(24, 100, 316, 120), false, L"Shows the history chart");
    CHECK(b.Items().size() == 1);
    CHECK(b.Items()[0].name == L"Disk C: 42%, Normal");
    CHECK(b.Items()[0].description == L"Shows the history chart");
    CHECK(b.Items()[0].focusable);
}

TEST(a11y_fingerprint_changes_with_the_description_of_a_history_row)
{
    // The description is text, not structure: a different description or none at all changes the text only.
    const std::wstring root = L"CPU, Normal";
    PanelA11yBuilder hinted(kWidth, kHeight);
    hinted.AddHistoryText(L"User", L"16%", L"", Box(24, 308, 316, 324), L"Shows the history chart");
    PanelA11yBuilder otherHint(kWidth, kHeight);
    otherHint.AddHistoryText(L"User", L"16%", L"", Box(24, 308, 316, 324), L"Another hint");
    PanelA11yBuilder unhinted(kWidth, kHeight);
    unhinted.AddText(L"User", L"16%", L"", Box(24, 308, 316, 324));
    const A11yFingerprint hintedFp = vitalis::FingerprintOf(root, hinted.Items());
    const A11yFingerprint otherFp = vitalis::FingerprintOf(root, otherHint.Items());
    const A11yFingerprint unhintedFp = vitalis::FingerprintOf(root, unhinted.Items());
    CHECK(hintedFp.text != otherFp.text);
    CHECK(hintedFp.text != unhintedFp.text);
    CHECK(hintedFp.structure == unhintedFp.structure);
}

TEST(a11y_fingerprint_ignores_the_focus_of_a_history_row)
{
    // The focus has its own event: a row that gets or loses the focus leaves both parts of the fingerprint as they were.
    const std::wstring root = L"CPU, Normal";
    PanelA11yBuilder b(kWidth, kHeight);
    b.AddHistoryText(L"User", L"16%", L"", Box(24, 308, 316, 324), L"Shows the history chart");
    const A11yFingerprint before = vitalis::FingerprintOf(root, b.Items());
    std::vector<A11yItem> focused = b.Items();
    focused[0].focused = true;
    const A11yFingerprint after = vitalis::FingerprintOf(root, focused);
    CHECK(after.structure == before.structure);
    CHECK(after.text == before.text);
}

TEST(a11y_fingerprint_is_unchanged_when_focus_moves_between_described_rows)
{
    // Focus moves from the first history row to the second: the focus event announces it, not the fingerprint.
    const std::wstring root = L"CPU, Normal";
    PanelA11yBuilder first(kWidth, kHeight);
    first.AddHistoryText(L"User", L"16%", L"", Box(24, 308, 316, 324), L"Shows the history chart", true);
    first.AddHistoryText(L"System", L"37%", L"", Box(24, 326, 316, 340), L"Shows the history chart", false);
    PanelA11yBuilder second(kWidth, kHeight);
    second.AddHistoryText(L"User", L"16%", L"", Box(24, 308, 316, 324), L"Shows the history chart", false);
    second.AddHistoryText(L"System", L"37%", L"", Box(24, 326, 316, 340), L"Shows the history chart", true);
    CHECK(vitalis::FingerprintOf(root, first.Items()) == vitalis::FingerprintOf(root, second.Items()));
}

TEST(a11y_fingerprint_ignores_the_focus_of_a_row_without_description)
{
    // The same rule for every item: a list row without a history is not changed by its focus either.
    const std::wstring root = L"CPU, Normal";
    PanelA11yBuilder plain(340, 600);
    plain.AddRow(L"Disk C", L"42%", L"Normal", false, 1, Box(24, 100, 316, 120));
    PanelA11yBuilder focused(340, 600);
    focused.AddRow(L"Disk C", L"42%", L"Normal", false, 1, Box(24, 100, 316, 120), true);
    CHECK(vitalis::FingerprintOf(root, focused.Items()) == vitalis::FingerprintOf(root, plain.Items()));
}
