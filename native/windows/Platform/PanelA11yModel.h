#pragma once
// Accessible items of a panel (T094, FR-036) as plain data: the header, the range buttons, the chart summary, the
// numbers, the cards, the process rows and the list rows (the disk list), in reading order, with their names and their
// rectangles in DIP. The UI Automation provider in Vitalis/Panels/PanelAccessibility exposes these items, and the panel
// contents fill the builder from their data. No window and no Direct2D, so tests.exe checks the rules. Names are built
// from words the shell already has (the state word, the range labels, the chart summary), so no string here is a new
// user-visible text.

#include "PanelSizing.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace vitalis {

// The visible part of a panel (ADR 0016). The content is moved up by offsetDip, and only the first heightDip of the panel
// is seen. heightDip is capped to the panel height by ViewItems. The default is the whole panel at offset 0.
inline constexpr float kUnlimitedViewportDip = std::numeric_limits<float>::max();

struct A11yViewport {
    float offsetDip = 0.0f;
    float heightDip = kUnlimitedViewportDip;
};

// A rectangle in DIP, relative to the top-left corner of the panel content (right and bottom exclusive).
struct A11yRect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};

// The control types the provider reports: a text, a range button of the selector, the chart and a list row. ListItem is
// a selectable row of a list, such as the disk list.
enum class A11yRole { Text, RadioButton, Image, ListItem };

// The range index of AddRange that has no keyboard focus.
inline constexpr std::size_t kNoFocusedRange = static_cast<std::size_t>(-1);

struct A11yItem {
    A11yRole role = A11yRole::Text;
    std::wstring name;           // accessible name: label and value, with the state word when the row has one
    A11yRect rect;               // inside the panel
    bool selected = false;       // RadioButton: this is the selected range; ListItem: this is the selected row
    bool focusable = false;      // a keyboard focus stop: the range buttons, the chart, the list rows and the rows with a history
    bool focused = false;        // the keyboard focus is on this stop now (the panel holds the keyboard and the stop has it)
    std::size_t rangeIndex = 0;  // RadioButton: the range it selects (Invoke and Select)
    std::size_t rowIndex = 0;    // ListItem: the row it selects (Invoke, Select) and focuses.
    bool offscreen = false;      // ViewItems: the item has no visible part in the viewport. Items() leaves it false.
    // Help text (UIA HelpText and FullDescription): the chart hint of a row with a history. Not part of the name; empty for the
    // items that have none.
    std::wstring description;
};

// The parts of the chart summary, e.g. "Time window: 12 h. Latest value: User 16%. Peak in period: 69%.". The words are
// the string table's; the sentence layout is fixed here.
struct ChartSummaryParts {
    std::wstring windowLabel;  // "Time window"
    std::wstring windowText;   // the length of the window, the range label, e.g. "12 h"
    std::wstring latestLabel;  // "Latest value"
    std::wstring latestText;   // the live values from ComposeLatestValues, e.g. "User 16%, System 37%"; empty leaves the
                               // latest-value part out of the sentence
    std::wstring peakLabel;    // "Peak in period"
    std::wstring peakText;     // e.g. "69%", or the em dash when there is none
};

// The chart summary sentence (ChartView::Summary composes it with this function).
std::wstring ComposeChartSummary(const ChartSummaryParts& parts);

// One series of the latest-value part: its name and its live text, the text the header or the numbers show now.
struct LatestValue {
    std::wstring name;      // e.g. "User"
    std::wstring liveText;  // e.g. "16%"; empty when the series has no live value
};

// The latest values of a chart, e.g. "User 16%, System 37%": each series with a live text, in order. A series without one
// is left out. The history is not an input, so no stale bucket can reach the sentence. Empty when no series has one.
std::wstring ComposeLatestValues(const std::vector<LatestValue>& values);

// Collects the items of one panel. Items are added in reading order and keep it. Every rectangle is clamped to the
// panel (0 .. width, 0 .. height), and an item without a name is not added.
class PanelA11yBuilder {
public:
    PanelA11yBuilder(float widthDip, float heightDip);

    // The header: the title, the subtitle, the hero value and the state word in one text item, e.g. "CPU, 53%, Normal", or
    // "Processor, AMD Ryzen 7 9800X3D, 53%, Normal" with the subtitle. The root name of the panel is the title and the state
    // word, e.g. "CPU, Normal". Empty parts are left out.
    void AddHeader(const std::wstring& title, const std::wstring& hero, const std::wstring& state, const A11yRect& rect,
                   const std::wstring& subtitle = std::wstring());
    // The range buttons in order. selected is the index of the selected range; rects pair with labels by index. focused is the
    // range button that has the keyboard focus (kNoFocusedRange for none).
    void AddRange(const std::vector<std::wstring>& labels, std::size_t selected, const std::vector<A11yRect>& rects,
                  std::size_t focused = kNoFocusedRange);
    // The history chart: its name is the title and the summary, e.g. "History. Time window: 12 h. ...". The chart is a focus
    // stop; focused says that the keyboard focus is on it.
    void AddChart(const std::wstring& title, const std::wstring& summary, const A11yRect& rect, bool focused = false);
    // One value row, e.g. "User: 16%", with ", " and the state word when one is given. A row with neither a label nor a
    // value is not exposed (a process row without a process, for example).
    void AddText(const std::wstring& label, const std::wstring& value, const std::wstring& state, const A11yRect& rect);
    // One value row with a history chart: as AddText, and a keyboard focus stop. description is its help text (the chart hint),
    // kept out of the name; focused says that the keyboard focus is on this row.
    void AddHistoryText(const std::wstring& label, const std::wstring& value, const std::wstring& state, const A11yRect& rect,
                        const std::wstring& description, bool focused = false);
    // One selectable row of a list, such as a disk. Its name is built as the name of a text row, and it is a focus stop.
    // selected marks the selected row; rowIndex is the row it selects (Invoke, Select) and focuses; focused says that the
    // keyboard focus is on this row. description is the help text of a row with a history (empty for none).
    void AddRow(const std::wstring& label, const std::wstring& value, const std::wstring& state, bool selected,
                std::size_t rowIndex, const A11yRect& rect, bool focused = false,
                const std::wstring& description = std::wstring());

    // The items with their rectangles in content coordinates, as they were added.
    const std::vector<A11yItem>& Items() const { return items_; }
    const std::wstring& RootName() const { return rootName_; }

    // The visible part of the panel for ViewItems. The default is the whole panel at offset 0.
    void SetViewport(const A11yViewport& viewport) { viewport_ = viewport; }
    // The items as they are on screen: each rectangle is moved up by the offset of the viewport and clipped to its height
    // (0 .. the viewport height, at most the panel height). An item with no visible part is kept and marked offscreen.
    std::vector<A11yItem> ViewItems() const;

private:
    A11yRect Clamp(const A11yRect& rect) const;

    float width_ = 0.0f;
    float height_ = 0.0f;
    std::wstring rootName_;
    std::vector<A11yItem> items_;
    A11yViewport viewport_;
};

// The change fingerprint of the accessible items (T094). structure covers the number of items and their roles in reading
// order, and the viewport (its offset and its height), so a scroll is a structure change (ADR 0016). text covers the root
// name and, per item, its name and its selection; an item with a description (a row with a history) also covers its
// description. Keyboard focus is in neither, since the focus event covers it. Both are 64-bit FNV-1a hashes: the same in
// every run, and one pass over the names.
struct A11yFingerprint {
    std::uint64_t structure = 0;
    std::uint64_t text = 0;
    bool operator==(const A11yFingerprint& other) const = default;
};
A11yFingerprint FingerprintOf(const std::wstring& rootName, const std::vector<A11yItem>& items,
                              const A11yViewport& viewport = A11yViewport{});

// What a change of the accessible items raises: nothing, a structure-changed event or a text-changed event.
enum class A11yEventKind { None, Structure, Text };

// No event has been raised yet, so the first text change is not held back.
inline constexpr std::uint64_t kA11yNeverRaised = ~std::uint64_t{0};
// Text-only changes raise at most once in this many milliseconds (GetTickCount64 clock).
inline constexpr std::uint64_t kA11yTextIntervalMs = 5000;

// Decides the event for a change. previous is the fingerprint of the last raised state, not of the last state seen, so
// a text change held back by the interval is raised later. A change of the structure is raised at once. A change of the
// text alone is raised when no event was raised yet or the last one is at least kA11yTextIntervalMs old. An identical
// state raises nothing.
A11yEventKind ShouldRaiseA11yEvent(const A11yFingerprint& previous, const A11yFingerprint& current,
                                   std::uint64_t lastRaiseMs, std::uint64_t nowMs);

// The screen rectangle in pixels of a DIP rectangle: dip * dpi / 96, rounded to the nearest pixel, with the origin (the
// top-left corner of the panel window in pixels) added. A dpi of 0 counts as 96.
PanelRect A11yRectToPixels(const A11yRect& rect, unsigned dpi, const PanelRect& origin);

}  // namespace vitalis
