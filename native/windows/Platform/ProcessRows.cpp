#include "ProcessRows.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace vitalis {
namespace {

// The ranking: the larger value first. A NaN value counts as the lowest value, so it ranks last. Equal values are
// ordered by name, then by text, so the order does not depend on the order of the core's list.
bool RanksBefore(const PanelProcess& a, const PanelProcess& b)
{
    const double lowest = -std::numeric_limits<double>::infinity();
    const double valueA = std::isnan(a.value) ? lowest : a.value;
    const double valueB = std::isnan(b.value) ? lowest : b.value;
    if (valueA != valueB) {
        return valueA > valueB;
    }
    if (a.name != b.name) {
        return a.name < b.name;
    }
    return a.text < b.text;
}

// Bar length before clamping. The comparison is false for NaN, so NaN, zero and negative values draw nothing.
double RawFraction(double value, double largest, bool percentScale)
{
    if (!(value > 0.0)) {
        return 0.0;
    }
    if (percentScale) {
        return value / 100.0;
    }
    // An infinite value is the largest one, and infinity divided by infinity is NaN, so it draws a full bar.
    if (std::isinf(value)) {
        return 1.0;
    }
    // value is positive and no larger than largest, so largest is positive as well.
    return value / largest;
}

// Clamps a bar length to 0 to 1. NaN is rejected by the first comparison.
float Clamp01(double fraction)
{
    if (!(fraction > 0.0)) {
        return 0.0f;
    }
    if (fraction >= 1.0) {
        return 1.0f;
    }
    return static_cast<float>(fraction);
}

}  // namespace

std::vector<ProcessRow> BuildProcessRows(const std::vector<PanelProcess>& processes, bool percentScale,
                                         std::size_t maxRows)
{
    std::vector<const PanelProcess*> ranked;
    ranked.reserve(processes.size());
    for (const PanelProcess& process : processes) {
        ranked.push_back(&process);
    }
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const PanelProcess* a, const PanelProcess* b) { return RanksBefore(*a, *b); });

    // Largest value among the shown rows. NaN, zero and negative values never raise it.
    const std::size_t count = std::min(ranked.size(), maxRows);
    double largest = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        if (ranked[i]->value > largest) {
            largest = ranked[i]->value;
        }
    }

    std::vector<ProcessRow> rows;
    rows.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        ProcessRow row;
        row.name = ranked[i]->name;
        row.text = ranked[i]->text;
        row.fraction = Clamp01(RawFraction(ranked[i]->value, largest, percentScale));
        rows.push_back(std::move(row));
    }
    return rows;
}

}  // namespace vitalis
