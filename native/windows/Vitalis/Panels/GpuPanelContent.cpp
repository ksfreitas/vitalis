#include "GpuPanelContent.h"

#include "PanelWording.h"
#include "Platform/GpuPanelModel.h"
#include "Platform/NumberFormat.h"
#include "Platform/ProcessEmptyText.h"
#include "StringIds.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace vitalis {
namespace {

// Layout in DIPs (design GpuPanel, ModuleDetails). The card padding is panel::kPad and the gap is panel::kGap.
constexpr float kCardLeft = panel::kPad;
constexpr float kCardRight = panel::kWidth - panel::kPad;
constexpr float kTextLeft = 2.0f * panel::kPad;
constexpr float kTextRight = panel::kWidth - 2.0f * panel::kPad;

// The GPU table: a label column, then one column per GPU that shares the rest of the text width.
constexpr float kLabelWidth = 84.0f;
constexpr float kColumnsLeft = kTextLeft + kLabelWidth + panel::kGap;
constexpr float kColumnGap = panel::kGap;
constexpr float kSwatchSize = 8.0f;
constexpr float kSwatchRadius = 2.0f;
constexpr float kSwatchTop = 4.0f;
constexpr float kSwatchTextOffset = 12.0f;
constexpr float kTableHeaderHeight = 46.0f;  // slot label (18), kind (14) and device name (14)
constexpr float kTableHeaderGap = 6.0f;
constexpr float kTableUsagePitch = 24.0f;    // usage value (16), then the bar 18 DIP below the row top
constexpr float kTableBarTop = 18.0f;
constexpr float kTableBarHeight = 4.0f;
constexpr float kTableBarRadius = 2.0f;
constexpr std::size_t kTableTextRows = 6;    // memory used and total, temperature, clock, power, fan
constexpr float kTableHeight = panel::kPad + kTableHeaderHeight + kTableHeaderGap + kTableUsagePitch +
                               panel::kNumberRowPitch * static_cast<float>(kTableTextRows) + panel::kPad;

// The process card: name, a GPU badge and the value. Widths: name 180, badge 44, value 52, with 8 DIP gaps.
constexpr float kProcessNameRight = kTextLeft + 180.0f;
constexpr float kBadgeLeft = kProcessNameRight + panel::kGap;
constexpr float kBadgeRight = kBadgeLeft + 44.0f;
constexpr float kBadgeTop = 3.0f;
constexpr float kBadgeBottom = 19.0f;
constexpr float kBadgeTextTop = 4.0f;
constexpr float kProcessValueLeft = kBadgeRight + panel::kGap;

// The number of the process rows that hold a process (the reserved rows without one are empty).
std::size_t CountRowsWithData(const std::vector<std::optional<PanelProcess>>& rows)
{
    std::size_t count = 0;
    for (const std::optional<PanelProcess>& row : rows) {
        if (row) {
            ++count;
        }
    }
    return count;
}

// One text row of the GPU table: its label and the PanelGpu text it shows.
struct TableRow {
    unsigned labelId;
    std::string PanelGpu::*text;
};
constexpr TableRow kTableRows[kTableTextRows] = {
    {strings::IDS_PANEL_GPU_ROW_VRAM_USED, &PanelGpu::vramUsedText},
    {strings::IDS_PANEL_GPU_ROW_VRAM_TOTAL, &PanelGpu::vramTotalText},
    {strings::IDS_PANEL_GPU_ROW_TEMPERATURE, &PanelGpu::temperatureText},
    {strings::IDS_PANEL_GPU_ROW_CLOCK, &PanelGpu::clockText},
    {strings::IDS_PANEL_GPU_ROW_POWER, &PanelGpu::powerText},
    {strings::IDS_PANEL_GPU_ROW_FAN, &PanelGpu::fanText},
};

// The string id of a GPU slot label ("GPU0" to "GPU3"), which is also the series name and the process badge.
// A slot outside 0 to 3 gives the first label.
unsigned SlotLabelId(unsigned slot)
{
    switch (slot) {
    case 1:
        return strings::IDS_PANEL_GPU_SLOT1;
    case 2:
        return strings::IDS_PANEL_GPU_SLOT2;
    case 3:
        return strings::IDS_PANEL_GPU_SLOT3;
    default:
        return strings::IDS_PANEL_GPU_SLOT0;
    }
}

// The string id of the kind word of a GPU, or 0 for a kind the shell does not know (the word is then left out).
unsigned KindWordId(const std::string& kind)
{
    if (kind == "integrated") {
        return strings::IDS_PANEL_GPU_KIND_INTEGRATED;
    }
    if (kind == "discrete") {
        return strings::IDS_PANEL_GPU_KIND_DISCRETE;
    }
    return 0;
}

// The string id of the frame rate note of a kind, or 0 when there is no note.
unsigned FpsNoteWordId(FpsNote note)
{
    switch (note) {
    case FpsNote::NeedsPerfLogUsers:
        return strings::IDS_PANEL_GPU_FPS_NEEDS_PERF_LOG_USERS;
    case FpsNote::UnsupportedOs:
        return strings::IDS_PANEL_GPU_FPS_UNSUPPORTED_OS;
    case FpsNote::Unavailable:
        return strings::IDS_PANEL_GPU_FPS_UNAVAILABLE;
    case FpsNote::None:
        break;
    }
    return 0;
}

// The frame rate note is one caption line at the foot of the extra card. Below the GPU table it starts a gap after
// the table's text rows; alone in the card it starts at the top padding. The card ends one padding below the line.
float FpsNoteTop(bool hasTable)
{
    return hasTable ? kTableHeight - panel::kPad + panel::kGap : panel::kPad;
}

// The entry of a slot in the data, or nullptr when the data has none.
const PanelGpu* FindGpu(const PanelData& data, unsigned slot)
{
    for (const PanelGpu& gpu : data.gpus) {
        if (gpu.slot == slot) {
            return &gpu;
        }
    }
    return nullptr;
}

// UTF-8 of a wide string. Empty for empty input.
std::string ToUtf8(const std::wstring& text)
{
    if (text.empty()) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, out.data(), size, nullptr, nullptr);
    return out;
}

// The header subtitle of the GPU panel, which the core does not send: the GPU count, then the GPU with the highest
// use. The base joins the entries with a middle dot.
std::vector<PanelText> SubtitleOf(const PanelData& data, std::size_t gpuCount)
{
    std::vector<PanelText> subtitle;
    if (gpuCount > 0) {
        const unsigned countId = gpuCount == 1 ? strings::IDS_PANEL_GPU_COUNT_ONE : strings::IDS_PANEL_GPU_COUNT_MANY;
        const std::wstring count = FormatInteger(static_cast<std::int64_t>(gpuCount), CurrentNumberStyle());
        subtitle.push_back(PanelText{"count", ToUtf8(count + L" " + panel::Text(countId))});
    }
    if (data.busiestSlot) {
        const std::wstring busiest =
            panel::Text(strings::IDS_PANEL_GPU_BUSIEST) + L": " + panel::Text(SlotLabelId(*data.busiestSlot));
        subtitle.push_back(PanelText{"busiest", ToUtf8(busiest)});
    }
    return subtitle;
}

// The layout of the GPU panel: the chart has one series per GPU (set on each update), the numbers card holds
// the FPS line, and the GPU table and the process card are drawn by GpuPanelContent.
ModulePanelSpec MakeGpuSpec()
{
    ModulePanelSpec spec;
    spec.module = "gpu";
    spec.titleId = strings::IDS_MODULE_GPU_NAME;
    spec.chart.kind = ChartKind::Lines;
    spec.chart.unit = AxisUnit::Percent;
    spec.chart.unitSuffix = L"%";
    spec.chart.decimals = 0;
    spec.numbers = {{"fps", strings::IDS_PANEL_GPU_FPS}};
    spec.hasProcesses = false;
    return spec;
}

}  // namespace

GpuPanelContent::GpuPanelContent()
    : ModulePanelContent(MakeGpuSpec())
{
}

float GpuPanelContent::Measure(float widthDip, ID2D1RenderTarget* rt, IDWriteFactory* dwrite)
{
    if (dwrite != nullptr) {
        dwrite_ = dwrite;
        if (!cardStyles_.Valid()) {
            cardStyles_ = panel::MakeTextStyles(dwrite);
        }
    }
    // The base height ends with the bottom padding. The process card starts one gap below the last card above it.
    const float height = ModulePanelContent::Measure(widthDip, rt, dwrite) + panel::kGap + ProcessCardHeight();
    // The window asks again on every tick. The height only grows while the panel is open, so a tick never makes the
    // window jump. This content lives as long as the panel (App::OpenPanel, App::SwitchPanel), so the maximum resets
    // on close.
    maxHeightDip_ = std::max(maxHeightDip_, height);
    return maxHeightDip_;
}

void GpuPanelContent::Draw(ID2D1RenderTarget* rt, const D2D1_RECT_F& rectDip, const tokens::ThemeColors& theme)
{
    ModulePanelContent::Draw(rt, rectDip, theme);
    if (rt == nullptr || dwrite_ == nullptr || !cardStyles_.Valid()) {
        return;
    }
    const float top = ModulePanelContent::Measure(panel::kWidth, nullptr, nullptr) - panel::kPad + panel::kGap;
    DrawProcessCard(rt, theme, top);
}

void GpuPanelContent::Update(const PanelData& data)
{
    gpuData_ = data;
    gpuSlots_ = GpuSlotsOf(data);
    gpuRows_ = GpuProcessRows(data.processes);
    fpsNote_ = FpsNoteOf(data.fpsReason);

    std::vector<panel::ChartSeriesSpec> series;
    for (unsigned slot : gpuSlots_) {
        series.push_back(
            panel::ChartSeriesSpec{GpuUsageSeriesKey(slot), SlotLabelId(slot), GpuSeriesSlot(slot)});
    }
    SetChartSeries(series);

    PanelData shown = data;
    shown.subtitle = SubtitleOf(data, gpuSlots_.size());
    ModulePanelContent::Update(shown);
}

std::optional<PanelHistoryRequest> GpuPanelContent::HistoryDue(std::uint64_t monoMs)
{
    // Without a GPU there is no series to ask for.
    if (gpuSlots_.empty()) {
        return std::nullopt;
    }
    return ModulePanelContent::HistoryDue(monoMs);
}

float GpuPanelContent::ExtraCardHeight() const
{
    const bool hasTable = !gpuSlots_.empty();
    if (fpsNote_ == FpsNote::None) {
        return hasTable ? kTableHeight : 0.0f;
    }
    return FpsNoteTop(hasTable) + panel::kCaptionHeight + panel::kPad;
}

void GpuPanelContent::DrawExtraCard(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                                    const tokens::ThemeColors& theme, const D2D1_RECT_F& rect)
{
    DrawGpuTable(rt, dwrite, styles, theme, rect);
    if (fpsNote_ == FpsNote::None) {
        return;
    }
    const float top = rect.top + FpsNoteTop(!gpuSlots_.empty());
    panel::DrawLine(rt, dwrite, styles.caption.Get(), panel::Text(FpsNoteWordId(fpsNote_)),
                    D2D1::RectF(kTextLeft, top, kTextRight, top + panel::kCaptionHeight), theme.kInkMuted);
}

void GpuPanelContent::DrawGpuTable(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                                   const tokens::ThemeColors& theme, const D2D1_RECT_F& rect)
{
    if (!gpuData_ || gpuSlots_.empty()) {
        return;
    }
    const float count = static_cast<float>(gpuSlots_.size());
    const float columnWidth = (kTextRight - kColumnsLeft - kColumnGap * (count - 1.0f)) / count;
    const float headerTop = rect.top + panel::kPad;
    const float usageTop = headerTop + kTableHeaderHeight + kTableHeaderGap;
    // The labels and the values of a row share a baseline: the label is moved down by the difference of the two baselines.
    const float labelShift = panel::LineBaseline(dwrite, styles.readout.Get()) - panel::LineBaseline(dwrite, styles.label.Get());

    // Row labels, in the column of the table's left edge.
    panel::DrawLine(rt, dwrite, styles.label.Get(), panel::Text(strings::IDS_PANEL_GPU_ROW_USAGE),
                    D2D1::RectF(kTextLeft, usageTop + labelShift, kTextLeft + kLabelWidth,
                                usageTop + labelShift + panel::kReadoutHeight),
                    theme.kInkMuted);
    for (std::size_t row = 0; row < kTableTextRows; ++row) {
        const float y = usageTop + kTableUsagePitch + panel::kNumberRowPitch * static_cast<float>(row);
        panel::DrawLine(rt, dwrite, styles.label.Get(), panel::Text(kTableRows[row].labelId),
                        D2D1::RectF(kTextLeft, y + labelShift, kTextLeft + kLabelWidth, y + labelShift + panel::kReadoutHeight),
                        theme.kInkMuted);
    }

    // One column per GPU: the header (series swatch, slot label, kind and device name), the usage with its bar, and
    // the text rows. A field the core left out shows the em dash.
    for (std::size_t column = 0; column < gpuSlots_.size(); ++column) {
        const unsigned slot = gpuSlots_[column];
        const PanelGpu* gpu = FindGpu(*gpuData_, slot);
        if (gpu == nullptr) {
            continue;
        }
        const float left = kColumnsLeft + static_cast<float>(column) * (columnWidth + kColumnGap);
        const float right = left + columnWidth;
        const tokens::Rgba series = panel::SeriesColor(theme, GpuSeriesSlot(slot));

        panel::FillRect(rt, D2D1::RectF(left, headerTop + kSwatchTop, left + kSwatchSize, headerTop + kSwatchTop + kSwatchSize),
                        series, kSwatchRadius);
        panel::DrawLine(rt, dwrite, styles.title.Get(), panel::Text(SlotLabelId(slot)),
                        D2D1::RectF(left + kSwatchTextOffset, headerTop, right, headerTop + panel::kTitleHeight),
                        theme.kInk);
        panel::DrawLine(rt, dwrite, styles.caption.Get(), panel::Text(KindWordId(gpu->kind)),
                        D2D1::RectF(left, headerTop + panel::kTitleHeight, right,
                                    headerTop + panel::kTitleHeight + panel::kCaptionHeight),
                        theme.kInkMuted);
        panel::DrawLine(rt, dwrite, styles.captionMono.Get(), panel::Utf16(gpu->name),
                        D2D1::RectF(left, headerTop + panel::kTitleHeight + panel::kCaptionHeight, right,
                                    headerTop + panel::kTitleHeight + 2.0f * panel::kCaptionHeight),
                        theme.kInkMuted);

        panel::DrawLine(rt, dwrite, styles.readout.Get(), panel::Utf16(FieldOrDash(gpu->usageText)),
                        D2D1::RectF(left, usageTop, right, usageTop + panel::kReadoutHeight), theme.kInk,
                        panel::Align::Right);
        const float barTop = usageTop + kTableBarTop;
        panel::FillRect(rt, D2D1::RectF(left, barTop, right, barTop + kTableBarHeight), theme.kSurfaceSunken,
                        kTableBarRadius);
        if (gpu->usage) {
            const float fraction = std::clamp(static_cast<float>(*gpu->usage) / 100.0f, 0.0f, 1.0f);
            if (fraction > 0.0f) {
                panel::FillRect(rt, D2D1::RectF(left, barTop, left + columnWidth * fraction, barTop + kTableBarHeight),
                                series, kTableBarRadius);
            }
        }

        for (std::size_t row = 0; row < kTableTextRows; ++row) {
            const float y = usageTop + kTableUsagePitch + panel::kNumberRowPitch * static_cast<float>(row);
            panel::DrawLine(rt, dwrite, styles.readout.Get(),
                            panel::Utf16(FieldOrDash(gpu->*kTableRows[row].text)),
                            D2D1::RectF(left, y, right, y + panel::kReadoutHeight), theme.kInk, panel::Align::Right);
        }
    }
}

float GpuPanelContent::ProcessCardHeight() const
{
    // Always the reserved rows, whatever the processes are, so the height does not move with them.
    return GpuProcessCardHeight(kGpuProcessRows, GpuProcessCardMetrics{panel::kPad, panel::kTitleHeight, panel::kGap,
                                                                        panel::kProcessRowPitch});
}

void GpuPanelContent::DrawProcessCard(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme, float top)
{
    panel::DrawCard(rt, D2D1::RectF(kCardLeft, top, kCardRight, top + ProcessCardHeight()), theme);
    panel::DrawSectionTitle(rt, dwrite_, cardStyles_, theme, panel::Text(strings::IDS_PANEL_TITLE_PROCESSES), kTextLeft,
                            top + panel::kPad);
    // Every reserved row keeps its place; a row without a process is empty. The name and the value share a baseline.
    const float rowsTop = top + panel::kPad + panel::kTitleHeight + panel::kGap;
    const float nameBaseline = panel::LineBaseline(dwrite_, cardStyles_.body.Get());
    const float valueBaseline = panel::LineBaseline(dwrite_, cardStyles_.readout.Get());
    const float commonBaseline = std::max(nameBaseline, valueBaseline);
    // A card without any process shows its line in the first row.
    if (CountRowsWithData(gpuRows_) == 0) {
        panel::DrawProcessEmptyLine(rt, dwrite_, cardStyles_, theme,
                                    panel::Text(panels::ProcessEmptyWordId(ProcessEmptyTextFor("gpu", 0))), kTextLeft,
                                    kTextRight, rowsTop);
    }
    for (std::size_t i = 0; i < gpuRows_.size(); ++i) {
        if (!gpuRows_[i]) {
            continue;
        }
        const PanelProcess& process = *gpuRows_[i];
        const float rowTop = rowsTop + static_cast<float>(i) * panel::kProcessRowPitch;
        const float nameTop = rowTop + commonBaseline - nameBaseline;
        const float valueTop = rowTop + commonBaseline - valueBaseline;
        panel::DrawLine(rt, dwrite_, cardStyles_.body.Get(), panel::Utf16(process.name),
                        D2D1::RectF(kTextLeft, nameTop, kProcessNameRight, nameTop + panel::kTitleHeight), theme.kInk);

        // The badge names the GPU of the process, in a box outlined in the GPU's series color.
        if (process.gpuSlot) {
            const unsigned slot = *process.gpuSlot;
            const D2D1_RECT_F badge =
                D2D1::RectF(kBadgeLeft, rowTop + kBadgeTop, kBadgeRight, rowTop + kBadgeBottom);
            const D2D1_RECT_F outline =
                D2D1::RectF(badge.left + 0.5f, badge.top + 0.5f, badge.right - 0.5f, badge.bottom - 0.5f);
            panel::StrokeRect(rt, outline, panel::SeriesColor(theme, GpuSeriesSlot(slot)), panel::kSmallRadius, 1.0f);
            panel::DrawLine(rt, dwrite_, cardStyles_.caption.Get(), panel::Text(SlotLabelId(slot)),
                            D2D1::RectF(kBadgeLeft, rowTop + kBadgeTextTop, kBadgeRight, rowTop + kBadgeBottom),
                            theme.kInkMuted, panel::Align::Center);
        }

        panel::DrawLine(rt, dwrite_, cardStyles_.readout.Get(), panel::Utf16(process.text),
                        D2D1::RectF(kProcessValueLeft, valueTop, kTextRight, valueTop + panel::kReadoutHeight),
                        theme.kInk, panel::Align::Right);
    }
}

std::wstring GpuPanelContent::SeriesLiveText(std::size_t index, const PanelData& data) const
{
    // The series are the GPUs in the order of gpuSlots_; each one's live text is the usage of its table column.
    if (index >= gpuSlots_.size()) {
        return {};
    }
    for (const PanelGpu& gpu : data.gpus) {
        if (static_cast<unsigned>(gpu.slot) == gpuSlots_[index]) {
            return panel::Utf16(gpu.usageText);
        }
    }
    return {};
}

void GpuPanelContent::AppendAccessibleCards(PanelA11yBuilder& builder, const A11yRect& extraCard, float cardsBottom) const
{
    // The GPU table: per GPU, its header (slot, device name and kind), its usage and its text rows. Each name has the
    // GPU in front, so that the rows of different GPUs stay apart.
    if (gpuData_ && !gpuSlots_.empty()) {
        const float count = static_cast<float>(gpuSlots_.size());
        const float columnWidth = (kTextRight - kColumnsLeft - kColumnGap * (count - 1.0f)) / count;
        const float headerTop = extraCard.top + panel::kPad;
        const float usageTop = headerTop + kTableHeaderHeight + kTableHeaderGap;
        for (std::size_t column = 0; column < gpuSlots_.size(); ++column) {
            const unsigned slot = gpuSlots_[column];
            const PanelGpu* gpu = FindGpu(*gpuData_, slot);
            if (gpu == nullptr) {
                continue;
            }
            const float left = kColumnsLeft + static_cast<float>(column) * (columnWidth + kColumnGap);
            const float right = left + columnWidth;
            const std::wstring slotLabel = panel::Text(SlotLabelId(slot));

            std::wstring header = panel::Utf16(gpu->name);
            const std::wstring kind = panel::Text(KindWordId(gpu->kind));
            if (!kind.empty()) {
                header += header.empty() ? kind : L", " + kind;
            }
            builder.AddText(slotLabel, header, L"",
                            A11yRect{left, headerTop, right, headerTop + kTableHeaderHeight});
            builder.AddText(slotLabel + L", " + panel::Text(strings::IDS_PANEL_GPU_ROW_USAGE),
                            panel::Utf16(FieldOrDash(gpu->usageText)), L"",
                            A11yRect{left, usageTop, right, usageTop + panel::kReadoutHeight});
            for (std::size_t row = 0; row < kTableTextRows; ++row) {
                const float y = usageTop + kTableUsagePitch + panel::kNumberRowPitch * static_cast<float>(row);
                builder.AddText(slotLabel + L", " + panel::Text(kTableRows[row].labelId),
                                panel::Utf16(FieldOrDash(gpu->*kTableRows[row].text)), L"",
                                A11yRect{left, y, right, y + panel::kReadoutHeight});
            }
        }
    }

    // The note that says why the frame rate line is missing, under the table.
    if (fpsNote_ != FpsNote::None) {
        const float top = extraCard.top + FpsNoteTop(!gpuSlots_.empty());
        builder.AddText(panel::Text(FpsNoteWordId(fpsNote_)), L"", L"",
                        A11yRect{kTextLeft, top, kTextRight, top + panel::kCaptionHeight});
    }

    // The process card: the processes that have a process, with the GPU they use. The card starts one gap below the
    // cards above it, and its rows start below its title, as DrawProcessCard lays them out.
    const float rowsTop = cardsBottom + panel::kGap + panel::kPad + panel::kTitleHeight + panel::kGap;
    for (std::size_t i = 0; i < gpuRows_.size(); ++i) {
        if (!gpuRows_[i]) {
            continue;
        }
        const PanelProcess& process = *gpuRows_[i];
        std::wstring label = panel::Utf16(process.name);
        if (process.gpuSlot) {
            label += L", " + panel::Text(SlotLabelId(*process.gpuSlot));
        }
        const float top = rowsTop + static_cast<float>(i) * panel::kProcessRowPitch;
        builder.AddText(label, panel::Utf16(process.text), L"",
                        A11yRect{kTextLeft, top, kTextRight, top + panel::kProcessRowPitch});
    }
    // A card without any process exposes its line in the first row, the same sentence the card shows.
    if (CountRowsWithData(gpuRows_) == 0) {
        builder.AddText(panel::Text(panels::ProcessEmptyWordId(ProcessEmptyTextFor("gpu", 0))), std::wstring(),
                        std::wstring(), A11yRect{kTextLeft, rowsTop, kTextRight, rowsTop + panel::kProcessRowPitch});
    }
}

}  // namespace vitalis
