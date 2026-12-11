#pragma once
// The floating row chart of a module panel (spec FR-010 to FR-016, ADR 0020): a hidden topmost tool window that the panel owns.
// The panel makes it on the first hover or focus of a row and destroys it with the panel. It draws the content of RowGraphContent
// beside the row, and it runs the hover machine and the 200 ms close timer of Platform/RowGraphRules. It never takes the keyboard:
// the panel keeps the focus and forwards the keys. Threading: every call comes from the UI thread that owns the panel.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "Platform/ChartReadout.h"
#include "Platform/CoreJson.h"
#include "Platform/HistoryResult.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace vitalis::panel {

struct RowGraphAnchor {
    std::size_t id = 0;            // index of the row among the rows with history of the panel
    RECT rowScreenPx{};            // the row rectangle in SCREEN pixels
    std::wstring title;            // row label, e.g. "Frequency"
    std::wstring valueText;        // current value text of the row, e.g. "3,20 GHz"
    RowHistory history;            // series keys, unit and roles from the panel JSON
};

class IRowGraphHost {
public:
    virtual ~IRowGraphHost() = default;
    virtual std::optional<HistoryResult> QueryRowHistory(const std::string& seriesCsv, std::uint32_t rangeSeconds,
                                                         std::uint32_t bars) = 0;
    virtual std::size_t PanelRangeIndex() const = 0;     // the panel's own history range (0-4) at this moment
    virtual ChartRateUnit RowRateUnit() const = 0;       // bit/s or binary rates for rows in bytes per second
    virtual unsigned Dpi() const = 0;                    // DPI of the owner panel window
};

class RowGraphWindow {
public:
    RowGraphWindow(HWND ownerPanel, IRowGraphHost& host);
    ~RowGraphWindow();
    RowGraphWindow(const RowGraphWindow&) = delete;
    RowGraphWindow& operator=(const RowGraphWindow&) = delete;
    void PointerEnteredRow(const RowGraphAnchor& anchor);
    void PointerLeftRow(std::size_t id);
    void RowFocused(const RowGraphAnchor& anchor);
    void RowBlurred(std::size_t id);
    bool Escape();                       // true when a visible chart was closed (the key is consumed)
    bool StepRange(int delta);           // Left/Right on a focused row; true when the chart range changed
    void PanelClosed();                  // hide and forget everything at once
    // Each panel tick. The chart closes when current is nullptr (the shown row no longer exists), when that row has no history
    // any more, or when it has other series than the chart opened with. Else the header value text is updated and, when 10 s
    // passed, the history is asked again.
    void Refresh(const RowGraphAnchor* current, std::uint64_t nowMs);
    bool IsOpen() const;                 // visible (open or closing)
    std::optional<std::size_t> ShownRow() const;   // id of the row whose chart is shown
    HWND Handle() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace vitalis::panel
