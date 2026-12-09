#include "GpuPanelModel.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace vitalis {
namespace {

// Series index of each GPU slot: GPU 0 is series-d (3), GPU 1 series-a (0), GPU 2 series-c (2) and GPU 3 series-f (5).
constexpr int kGpuSeriesSlots[kGpuSlotCount] = {3, 0, 2, 5};

// The value that ranks a process. A NaN ranks as 0, so that the order stays a strict weak order.
double RankValue(const PanelProcess& process)
{
    return std::isnan(process.value) ? 0.0 : process.value;
}

// True when a ranks before b: the higher value first, then the name, then the GPU slot with no slot first.
bool RanksBefore(const PanelProcess& a, const PanelProcess& b)
{
    const double valueA = RankValue(a);
    const double valueB = RankValue(b);
    if (valueA != valueB) {
        return valueA > valueB;
    }
    if (a.name != b.name) {
        return a.name < b.name;
    }
    const int slotA = a.gpuSlot ? static_cast<int>(*a.gpuSlot) : -1;
    const int slotB = b.gpuSlot ? static_cast<int>(*b.gpuSlot) : -1;
    return slotA < slotB;
}

}  // namespace

int GpuSeriesSlot(unsigned gpuSlot)
{
    return gpuSlot < kGpuSlotCount ? kGpuSeriesSlots[gpuSlot] : -1;
}

std::string GpuUsageSeriesKey(unsigned gpuSlot)
{
    return "gpu." + std::to_string(gpuSlot) + ".usage";
}

std::string GpuUsageSeriesCsv(const std::vector<unsigned>& slots)
{
    std::string csv;
    for (unsigned slot : slots) {
        if (!csv.empty()) {
            csv += ',';
        }
        csv += GpuUsageSeriesKey(slot);
    }
    return csv;
}

std::vector<unsigned> GpuSlotsOf(const PanelData& data)
{
    std::vector<unsigned> slots;
    for (const PanelGpu& gpu : data.gpus) {
        const unsigned slot = gpu.slot;
        if (slot < kGpuSlotCount && std::find(slots.begin(), slots.end(), slot) == slots.end()) {
            slots.push_back(slot);
        }
    }
    return slots;
}

std::string FieldOrDash(const std::string& text)
{
    return text.empty() ? std::string(kMissingText) : text;
}

std::optional<std::string> FpsLineText(const PanelData& data)
{
    for (const PanelText& entry : data.numbers) {
        if (entry.key == "fps") {
            if (entry.text.empty()) {
                return std::nullopt;
            }
            return entry.text;
        }
    }
    return std::nullopt;
}

FpsNote FpsNoteOf(std::uint8_t reason)
{
    switch (reason) {
    case 0:
        return FpsNote::None;
    case 3:
        return FpsNote::NeedsPerfLogUsers;
    case 4:
        return FpsNote::UnsupportedOs;
    default:
        return FpsNote::Unavailable;
    }
}

std::vector<std::optional<PanelProcess>> GpuProcessRows(const std::vector<PanelProcess>& processes, std::size_t rowCount)
{
    std::vector<PanelProcess> ranked = processes;
    std::stable_sort(ranked.begin(), ranked.end(), RanksBefore);
    std::vector<std::optional<PanelProcess>> rows(rowCount);
    for (std::size_t i = 0; i < ranked.size() && i < rowCount; ++i) {
        rows[i] = ranked[i];
    }
    return rows;
}

float GpuProcessCardHeight(std::size_t rowSlots, const GpuProcessCardMetrics& metrics)
{
    float height = metrics.padding + metrics.titleHeight + metrics.padding;
    if (rowSlots > 0) {
        height += metrics.gap + metrics.rowPitch * static_cast<float>(rowSlots);
    }
    return height;
}

}  // namespace vitalis
