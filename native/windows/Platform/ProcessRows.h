#pragma once
// Rows of a module's process list (design ModuleDetails: the top processes, each with a small bar). Pure: this ranks
// the processes the core sent, keeps the first rows and computes the bar lengths. The drawing trims long names.

#include "CoreJson.h"

#include <cstddef>
#include <string>
#include <vector>

namespace vitalis {

struct ProcessRow {
    std::string name;       // as the core sends it
    std::string text;       // formatted value from the core
    float fraction = 0.0f;  // bar length, 0 to 1
};

// The first maxRows processes in rank order: the larger value first, equal values by name then text, a NaN value last.
// The order does not depend on the order of the input. percentScale: the bar is value / 100 (a share of 100 percent).
// Otherwise the bar is value / the largest value among the shown rows (sizes). A NaN or negative value gives a
// bar of 0; every fraction is clamped to 0..1; when no shown value is positive, every fraction is 0.
std::vector<ProcessRow> BuildProcessRows(const std::vector<PanelProcess>& processes, bool percentScale,
                                         std::size_t maxRows = 4);

}  // namespace vitalis
