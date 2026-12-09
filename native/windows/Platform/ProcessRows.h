#pragma once
// Rows of a module's process list (design ModuleDetails: the top processes, each with a small bar). Pure: this ranks
// the processes the core sent, keeps the first rows and computes the bar lengths. The drawing trims long names. The number
// of rows is the caller's: the process_rows setting (1 to 50, default 4) reaches every card through its count.

#include "CoreJson.h"

#include <cstddef>
#include <string>
#include <vector>

namespace vitalis {

// The rows of a process card when the settings give no count (process_rows defaults to 4).
inline constexpr std::size_t kDefaultProcessRows = 4;
// The range of process_rows: the core and the settings keep the count from 1 to 50.
inline constexpr std::size_t kMinProcessRows = 1;
inline constexpr std::size_t kMaxProcessRows = 50;

// The count for a value of the setting, kept between kMinProcessRows and kMaxProcessRows.
inline constexpr std::size_t ClampProcessRows(int rows)
{
    if (rows < static_cast<int>(kMinProcessRows)) {
        return kMinProcessRows;
    }
    if (rows > static_cast<int>(kMaxProcessRows)) {
        return kMaxProcessRows;
    }
    return static_cast<std::size_t>(rows);
}

struct ProcessRow {
    std::string name;       // as the core sends it
    std::string text;       // formatted value from the core
    float fraction = 0.0f;  // bar length, 0 to 1
};

// The first maxRows processes in rank order: the larger value first, equal values by name then text, a NaN value last.
// The order does not depend on the order of the input. maxRows is the number of rows the card has; the caller always
// passes it. percentScale: the bar is value / 100 (a share of 100 percent).
// Otherwise the bar is value / the largest value among the shown rows (sizes). A NaN or negative value gives a
// bar of 0; every fraction is clamped to 0..1; when no shown value is positive, every fraction is 0.
std::vector<ProcessRow> BuildProcessRows(const std::vector<PanelProcess>& processes, bool percentScale,
                                         std::size_t maxRows);

}  // namespace vitalis
