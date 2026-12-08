#pragma once
// Pure rules of the GPU panel (design GpuPanel; FR-003, FR-003a, FR-003b, FR-016, FR-019): the fixed series color of
// each GPU slot, the history keys of the GPU usage, the em dash of a missing field, the frame rate line and the kind of
// its note. No window and no Direct2D, so tests.exe checks the rules; the drawing lives in
// Vitalis/Panels/GpuPanelContent.cpp.

#include "CoreJson.h"
#include "ProcessRows.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace vitalis {

// GPU slots 0 to 3 (contracts.md, gpu_slot).
inline constexpr unsigned kGpuSlotCount = 4;

// Series color of a GPU slot, as an index of the series colors (0 = series-a ... 5 = series-f). The design fixes
// them: GPU 0 is series-d, GPU 1 is series-a, GPU 2 is series-c and GPU 3 is series-f. A slot outside 0 to 3 gives -1.
int GpuSeriesSlot(unsigned gpuSlot);

// History key of the usage of one GPU: "gpu.<n>.usage" (contracts.md, series).
std::string GpuUsageSeriesKey(unsigned gpuSlot);

// The usage keys of the slots, comma-separated, as vt_history_query takes them. Empty when there are no slots.
std::string GpuUsageSeriesCsv(const std::vector<unsigned>& slots);

// The GPU slots of the data that are 0 to 3, in the core's order. A slot that repeats is kept once.
std::vector<unsigned> GpuSlotsOf(const PanelData& data);

// UTF-8 em dash (U+2014): the text of a value the platform does not give.
inline constexpr const char* kMissingText = "\xE2\x80\x94";

// The text of a field, or the em dash when the core left the field out (an empty text).
std::string FieldOrDash(const std::string& text);

// The frame rate line: the text of the "fps" number, or nullopt when the line is hidden. The core leaves the number
// out while frame rate is off or unavailable, so the line is hidden in both cases.
std::optional<std::string> FpsLineText(const PanelData& data);

// The kind of the frame rate note: shown while frame rate is on and its reading is unavailable. None means no note.
// The two codes with their own text are needs_perf_log_users (3) and unsupported_os (4); every other code gives the
// generic note. The shell maps each kind to its words.
enum class FpsNote { None, NeedsPerfLogUsers, UnsupportedOs, Unavailable };

// The note kind of the reason code the core sends as fps_reason (contracts.md, unavailable reasons). Zero gives None.
FpsNote FpsNoteOf(std::uint8_t reason);

// Spacing of the process card in DIPs, from the shell's layout: padding, title line, gap and row pitch.
struct GpuProcessCardMetrics {
    float padding = 0.0f;
    float titleHeight = 0.0f;
    float gap = 0.0f;
    float rowPitch = 0.0f;
};

// The process rows: always rows entries (the process_rows setting; kDefaultProcessRows by default). The first entries are the
// processes, highest value first. Equal values are ordered by name, then by GPU slot (a row without a slot first), so the
// rows keep their order between ticks. An entry after the last process is empty and keeps its place in the card. A NaN
// value ranks as 0.
std::vector<std::optional<PanelProcess>> GpuProcessRows(const std::vector<PanelProcess>& processes,
                                                        std::size_t rows = kDefaultProcessRows);

// Height of the process card with rowSlots rows: padding, title line, padding and, when there are rows, a gap and the rows.
float GpuProcessCardHeight(std::size_t rowSlots, const GpuProcessCardMetrics& metrics);

}  // namespace vitalis
