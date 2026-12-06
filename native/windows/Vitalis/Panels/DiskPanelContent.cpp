#include "DiskPanelContent.h"

#include "Platform/PanelDetailViews.h"
#include "StringIds.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string>
#include <vector>

namespace vitalis {
namespace {

// Layout in DIPs of the disk list card. The card padding is panel::kPad (12) and the text inside it starts at 24.
constexpr float kTextLeft = 2.0f * panel::kPad;
constexpr float kTextRight = panel::kWidth - 2.0f * panel::kPad;
constexpr float kCardPadBottom = 10.0f;     // the same bottom padding as the numbers card
constexpr float kRowPitch = 36.0f;          // one disk: the name line (16), a gap, the bar line (16) and a gap
constexpr float kNameLineHeight = 16.0f;
constexpr float kNameWidth = 150.0f;        // the name; the note (free space or reason) takes the rest of the line
constexpr float kBarLineTop = 18.0f;        // the bar line, below the name line
constexpr float kBarTop = 5.0f;             // the bar inside the bar line: (16 - 6) / 2
constexpr float kBarWidth = 140.0f;
constexpr float kBarHeight = 6.0f;
constexpr float kValueLeft = 148.0f;        // the used percentage, right aligned in a 44 DIP box
constexpr float kValueWidth = 44.0f;
constexpr float kStateLeft = 200.0f;        // the state word, leading
constexpr float kHighlightInset = 4.0f;     // the selected row is highlighted this far past the text
constexpr float kHighlightTop = 2.0f;

// The disk chart shows MiB/s and the history carries bytes per second.
constexpr float kBytesPerMiB = 1048576.0f;

// The two series of the disk chart, in the order of DiskChartSeries: read above the axis, write below it.
constexpr unsigned kChartNameIds[] = {strings::IDS_PANEL_DISK_NUMBER_READ, strings::IDS_PANEL_DISK_NUMBER_WRITE};
// The numbers of the selected disk that hold the current rates of the two series (SelectedDiskView).
constexpr const char* kChartLiveKeys[] = {"read", "write"};

// The reason word of an unavailable disk, by its reason code. Zero for a code the panel does not word.
unsigned ReasonWordId(const std::string& code)
{
    if (code == "disk_disconnected") {
        return strings::IDS_REASON_DISK_DISCONNECTED;
    }
    if (code == "driver_missing_field") {
        return strings::IDS_REASON_DRIVER_MISSING_FIELD;
    }
    return 0;
}

// The name of a disk: its label, or the word "Disk" when the label is empty.
std::wstring DiskName(const PanelDisk& disk)
{
    const std::wstring label = panel::Utf16(disk.label);
    return label.empty() ? panel::Text(strings::IDS_MODULE_DISK_NAME) : label;
}

// The note of a disk: its reason when it is unavailable, otherwise its free space.
std::wstring DiskNote(const PanelDisk& disk)
{
    if (!disk.reason.empty()) {
        return panel::Text(ReasonWordId(disk.reason));
    }
    if (!disk.freeText.empty()) {
        return FillPlaceholder(panel::Text(strings::IDS_PANEL_DISK_FREE_AVAILABLE), panel::Utf16(disk.freeText));
    }
    return {};
}

// The panel data of the selected disk: its occupied percentage and state as the hero, its note as the subtitle and
// its rates as the numbers. The processes and the rest of the data are the core's.
PanelData SelectedDiskView(const PanelData& raw, const PanelDisk& disk)
{
    PanelData view = raw;
    view.hero.value = disk.usedPct;
    view.hero.text = DiskUsedText(disk, panel::DecimalSeparator());
    view.hero.state = disk.state;

    view.subtitle.clear();
    const std::wstring note = DiskNote(disk);
    if (!note.empty()) {
        view.subtitle.push_back(PanelText{"note", ToUtf8(note)});
    }

    view.numbers.clear();
    if (!disk.readText.empty()) {
        view.numbers.push_back(PanelText{"read", disk.readText});
    }
    if (!disk.writeText.empty()) {
        view.numbers.push_back(PanelText{"write", disk.writeText});
    }
    return view;
}

// The chart series of one volume with their legend names.
std::vector<panel::ChartSeriesSpec> ChartSeriesOf(const std::string& volumeId)
{
    std::vector<panel::ChartSeriesSpec> out;
    const std::vector<MirroredSeries> series = DiskChartSeries(volumeId);
    for (std::size_t i = 0; i < series.size() && i < std::size(kChartNameIds); ++i) {
        out.push_back(panel::ChartSeriesSpec{series[i].key, kChartNameIds[i], series[i].colorSlot, kChartLiveKeys[i]});
    }
    return out;
}

// The rectangle of the row that starts at top: the highlight of the selected row, and the control the focus ring
// surrounds.
D2D1_RECT_F RowRect(float top)
{
    return D2D1::RectF(kTextLeft - kHighlightInset, top - kHighlightTop, kTextRight + kHighlightInset,
                       top + kRowPitch - kHighlightInset);
}

// One row of the disk list: the name and the note on the first line, the bar with the state color, the used
// percentage and the state word on the second line. The selected row has a highlight behind it.
void DrawDiskRow(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                 const tokens::ThemeColors& theme, const PanelDisk& disk, float top, bool selected)
{
    if (selected) {
        panel::FillRect(rt, RowRect(top), theme.kSurface, panel::kSmallRadius);
    }

    panel::DrawLine(rt, dwrite, styles.label.Get(), DiskName(disk),
                    D2D1::RectF(kTextLeft, top, kTextLeft + kNameWidth, top + kNameLineHeight), theme.kInk,
                    panel::Align::Left);
    panel::DrawLine(rt, dwrite, styles.caption.Get(), DiskNote(disk),
                    D2D1::RectF(kTextLeft + kNameWidth, top, kTextRight, top + kNameLineHeight), theme.kInkMuted,
                    panel::Align::Right);

    // The track, then the filled part in the state color for the used fraction (no fill when the value is missing).
    const float barTop = top + kBarLineTop + kBarTop;
    panel::FillRect(rt, D2D1::RectF(kTextLeft, barTop, kTextLeft + kBarWidth, barTop + kBarHeight),
                    theme.kSurfaceSunken, panel::kSmallRadius);
    if (disk.usedPct) {
        const float fraction = std::clamp(static_cast<float>(*disk.usedPct) / 100.0f, 0.0f, 1.0f);
        const float filled = kBarWidth * fraction;
        if (filled > 0.0f) {
            panel::FillRect(rt, D2D1::RectF(kTextLeft, barTop, kTextLeft + filled, barTop + kBarHeight),
                            panel::StateColor(theme, disk.state), panel::kSmallRadius);
        }
    }

    const float lineTop = top + kBarLineTop;
    panel::DrawLine(rt, dwrite, styles.readout.Get(), panel::Utf16(DiskUsedText(disk, panel::DecimalSeparator())),
                    D2D1::RectF(kTextLeft + kValueLeft, lineTop, kTextLeft + kValueLeft + kValueWidth,
                                lineTop + panel::kReadoutHeight),
                    theme.kInk, panel::Align::Right);
    panel::DrawLine(rt, dwrite, styles.caption.Get(), panel::StateWord(disk.state),
                    D2D1::RectF(kTextLeft + kStateLeft, lineTop, kTextRight, lineTop + panel::kCaptionHeight),
                    theme.kInk, panel::Align::Left);
}

// The layout of the disk panel: the chart mirrors the read and write rates of the selected volume.
ModulePanelSpec MakeDiskSpec()
{
    ModulePanelSpec spec;
    spec.module = "disk";
    spec.titleId = strings::IDS_MODULE_DISK_NAME;
    spec.chart.kind = ChartKind::MirroredBars;
    spec.chart.unit = AxisUnit::Other;
    spec.chart.unitSuffix = L" MiB/s";
    spec.chart.decimals = 1;
    spec.numbers = {
        {"read", strings::IDS_PANEL_DISK_NUMBER_READ},
        {"write", strings::IDS_PANEL_DISK_NUMBER_WRITE},
    };
    spec.percentProcessBars = false;  // the I/O rates are ranked against the largest shown value
    return spec;
}

}  // namespace

DiskPanelContent::DiskPanelContent()
    : ModulePanelContent(MakeDiskSpec())
{
}

void DiskPanelContent::Update(const PanelData& data)
{
    raw_ = data;
    Refresh();
}

void DiskPanelContent::SetHistory(const HistoryResult& result)
{
    HistoryResult scaled = result;
    ScaleHistory(scaled, 1.0f / kBytesPerMiB);
    ModulePanelContent::SetHistory(scaled);
}

void DiskPanelContent::Refresh()
{
    const std::size_t index = SelectedIndex();
    if (index == kNoDisk) {
        // No disk list: the core's own hero (the first disk) is shown and there is no series to ask for.
        ModulePanelContent::Update(raw_);
        SetChartSeries({});
        SetRowGroup(raw_.disks.size(), 0);
        return;
    }
    const PanelDisk& disk = raw_.disks[index];
    ModulePanelContent::Update(SelectedDiskView(raw_, disk));
    SetChartSeries(ChartSeriesOf(DiskVolumeId(disk)));
    SetRowGroup(raw_.disks.size(), index);
}

void DiskPanelContent::Select(std::size_t index)
{
    selectedId_ = raw_.disks[index].id;
    Refresh();
}

std::size_t DiskPanelContent::SelectedIndex() const
{
    return SelectedDiskIndex(raw_.disks, selectedId_);
}

float DiskPanelContent::ExtraCardHeight() const
{
    if (raw_.disks.empty()) {
        return 0.0f;
    }
    // Top padding, the section title, a gap, one row per disk and the bottom padding.
    return panel::kPad + panel::kTitleHeight + panel::kGap + kRowPitch * static_cast<float>(raw_.disks.size()) +
           kCardPadBottom;
}

void DiskPanelContent::DrawExtraCard(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                                     const tokens::ThemeColors& theme, const D2D1_RECT_F& card)
{
    panel::DrawSectionTitle(rt, dwrite, styles, theme, panel::Text(strings::IDS_PANEL_DISK_TITLE_LIST), kTextLeft,
                            card.top + panel::kPad);
    const float rowsTop = card.top + panel::kPad + panel::kTitleHeight + panel::kGap;
    const std::size_t selected = SelectedIndex();
    for (std::size_t i = 0; i < raw_.disks.size(); ++i) {
        DrawDiskRow(rt, dwrite, styles, theme, raw_.disks[i], rowsTop + static_cast<float>(i) * kRowPitch,
                    i == selected);
    }

    // The focus ring is drawn outside the row, on the card, like the period buttons.
    const std::size_t focused = FocusedRow();
    if (focused != kNoRow && focused < raw_.disks.size()) {
        panel::DrawOutsideFocusRing(rt, RowRect(rowsTop + static_cast<float>(focused) * kRowPitch), theme,
                                    panel::kSmallRadius);
    }
}

void DiskPanelContent::AppendAccessibleCards(PanelA11yBuilder& builder, const A11yRect& extraCard, float) const
{
    // One list item per monitored disk, and each row can be selected: its name, its used percentage, and its state
    // word with its note (free space or the reason it is unavailable). The rows keep the order of the disk list, and
    // the selected disk is the selected row.
    if (raw_.disks.empty()) {
        return;
    }
    const float rowsTop = extraCard.top + panel::kPad + panel::kTitleHeight + panel::kGap;
    const std::size_t selected = SelectedIndex();
    for (std::size_t i = 0; i < raw_.disks.size(); ++i) {
        const PanelDisk& disk = raw_.disks[i];
        std::wstring state = panel::StateWord(disk.state);
        const std::wstring note = DiskNote(disk);
        if (!note.empty()) {
            state += L", " + note;
        }
        const float top = rowsTop + static_cast<float>(i) * kRowPitch;
        builder.AddRow(DiskName(disk), panel::Utf16(DiskUsedText(disk, panel::DecimalSeparator())), state,
                       i == selected, i, A11yRect{kTextLeft, top, kTextRight, top + kRowPitch - kHighlightInset});
    }
}

bool DiskPanelContent::OnExtraClick(const D2D1_RECT_F& card, float x, float y)
{
    const float rowsTop = card.top + panel::kPad + panel::kTitleHeight + panel::kGap;
    if (x < kTextLeft - kHighlightInset || x > kTextRight + kHighlightInset) {
        return false;
    }
    for (std::size_t i = 0; i < raw_.disks.size(); ++i) {
        const float top = rowsTop + static_cast<float>(i) * kRowPitch;
        if (y >= top - kHighlightTop && y < top + kRowPitch - kHighlightInset) {
            Select(i);
            return true;
        }
    }
    return false;
}

bool DiskPanelContent::SelectRow(std::size_t index)
{
    if (index >= raw_.disks.size()) {
        return false;
    }
    const std::size_t before = SelectedIndex();
    Select(index);
    return SelectedIndex() != before;
}

}  // namespace vitalis
