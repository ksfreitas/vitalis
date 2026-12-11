#include "DiskPanelContent.h"

#include "Platform/DiskRowsLayout.h"
#include "Platform/DiskSubtitleText.h"
#include "Platform/HistoryRowIds.h"
#include "Platform/RangeSelection.h"
#include "Platform/PanelDetailViews.h"
#include "Platform/PanelRules.h"
#include "PanelWording.h"
#include "StringIds.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string>
#include <vector>

namespace vitalis {
namespace {

// Layout in DIPs of the disk list card. The card padding is panel::kPad (12) and the text inside it starts at 24. The
// row rectangles (the selection pill around each row and the row pitch) are in Platform/DiskRowsLayout.h; the content
// of a row keeps this text column and these line positions.
constexpr float kTextLeft = 2.0f * panel::kPad;
constexpr float kTextRight = panel::kWidth - 2.0f * panel::kPad;
constexpr float kNameLineHeight = 16.0f;
constexpr float kNameWidth = 150.0f;        // the name; the note (free space or reason) takes the rest of the line
constexpr float kBarLineTop = 18.0f;        // the bar line, below the name line
constexpr float kBarTop = 5.0f;             // the bar inside the bar line: (16 - 6) / 2
constexpr float kBarWidth = 140.0f;
constexpr float kBarHeight = 6.0f;
constexpr float kValueLeft = 148.0f;        // the used percentage, right aligned in a 44 DIP box
constexpr float kValueWidth = 44.0f;
constexpr float kStateLeft = 200.0f;        // the state word, leading

// The disk chart shows MiB/s and the history carries bytes per second.
constexpr float kBytesPerMiB = 1048576.0f;

// The two series of the disk chart, in the order of DiskChartSeries: read above the axis, write below it.
constexpr unsigned kChartNameIds[] = {strings::IDS_PANEL_DISK_NUMBER_READ, strings::IDS_PANEL_DISK_NUMBER_WRITE};
// The numbers of the selected disk that hold the current rates of the two series (SelectedDiskView).
constexpr const char* kChartLiveKeys[] = {"read", "write"};

// The name of a disk: its label, or the word "Disk" when the label is empty.
std::wstring DiskName(const PanelDisk& disk)
{
    const std::wstring label = panel::Utf16(disk.label);
    return label.empty() ? panel::Text(strings::IDS_MODULE_DISK_NAME) : label;
}

// The note of a disk: its reason when it is unavailable, otherwise its free space.
std::wstring DiskNote(const PanelDisk& disk)
{
    if (disk.reason != 0) {
        return panel::Text(panels::ReasonWordId(disk.reason));
    }
    if (!disk.freeText.empty()) {
        return FillPlaceholder(panel::Text(strings::IDS_PANEL_DISK_FREE_AVAILABLE), panel::Utf16(disk.freeText));
    }
    return {};
}

// The panel data of the selected disk: its occupied percentage and state as the hero, its note as the subtitle and
// its rates, temperature and health as the numbers. The processes and the rest of the data are the core's. The core sends the limits of the hero
// for the first disk only (its thresholds), so another disk's hero has none and its state line is the word alone.
PanelData SelectedDiskView(const PanelData& raw, const PanelDisk& disk, bool isHeroDisk)
{
    PanelData view = raw;
    view.hero.value = disk.usedPct;
    view.hero.text = DiskUsedText(disk, CurrentNumberStyle());
    view.hero.state = disk.state;
    if (!isHeroDisk) {
        view.hero.warn.reset();
        view.hero.crit.reset();
    }

    view.subtitle.clear();
    const std::wstring note = DiskNote(disk);
    if (!note.empty()) {
        view.subtitle.push_back(PanelText{"note", ToUtf8(note)});
    }

    // The rates, the temperature (the disk's own temp_text) and the health row (DiskNumberEntries). The failing word is the
    // health text of a failing disk without a percentage.
    const std::string failing = ToUtf8(panel::Text(strings::IDS_PANEL_DISK_HEALTH_FAILING));
    view.numbers = DiskNumberEntries(disk, CurrentNumberStyle(), failing);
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

// The top of the content of the first disk row in a card whose top is cardTop: the card padding, the section title, the
// gap to the first pill and the pill's outset above the content (Platform/DiskRowsLayout.h).
float RowsTopOf(float cardTop)
{
    return disk_rows::RowsTop(cardTop, panel::kPad, panel::kTitleHeight, panel::kGap);
}

// The selection pill of the row that starts at top: the highlight of the selected row, and the control the focus ring
// surrounds. It is the row's content inflated by the pill padding (Platform/DiskRowsLayout.h).
disk_rows::Rect PillAt(float top)
{
    return disk_rows::RowPill(disk_rows::RowContent(top, kTextLeft, kTextRight));
}

D2D1_RECT_F ToD2D(const disk_rows::Rect& rect)
{
    return D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom);
}

// One row of the disk list: the name and the note on the first line, the bar with the state color, the used
// percentage and the state word on the second line. The selection pill and the highlight of the row are drawn by
// DiskPanelContent::DrawExtraCard, under the content.
void DrawDiskRow(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                 const tokens::ThemeColors& theme, const PanelDisk& disk, float top)
{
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
    panel::DrawLine(rt, dwrite, styles.readout.Get(), panel::Utf16(DiskUsedText(disk, CurrentNumberStyle())),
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
        {"temperature", strings::IDS_PANEL_NUMBER_TEMPERATURE},
        {"health", strings::IDS_PANEL_DISK_NUMBER_HEALTH},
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
    // The viewport holds three rows and the content every row. The offset is kept in range when the disk count changes.
    scroll::SetSizes(scroll_, disk_rows::ViewportHeight(raw_.disks.size()), disk_rows::ContentHeight(raw_.disks.size()));
    const std::size_t index = SelectedIndex();
    if (index == kNoDisk) {
        // No disk list: the core's own hero (the first disk) is shown and there is no series to ask for.
        ModulePanelContent::Update(raw_);
        SetChartSeries({});
        SetRowGroup(raw_.disks.size(), 0);
        return;
    }
    const PanelDisk& disk = raw_.disks[index];
    ModulePanelContent::Update(SelectedDiskView(raw_, disk, index == 0));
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
    // Top padding, the section title, the gap to the first pill, the pill's outset above its content, the list viewport
    // (one pitch per disk shown, three at most: the rest scroll) and the bottom padding.
    return disk_rows::CardHeight(raw_.disks.size(), panel::kPad, panel::kTitleHeight, panel::kGap);
}

void DiskPanelContent::DrawExtraCard(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                                     const tokens::ThemeColors& theme, const D2D1_RECT_F& card)
{
    panel::DrawSectionTitle(rt, dwrite, styles, theme, panel::Text(strings::IDS_PANEL_DISK_TITLE_LIST), kTextLeft,
                            card.top + panel::kPad);
    const float rowsTop = RowsTopOf(card.top);
    const std::size_t count = raw_.disks.size();
    const std::size_t selected = SelectedIndex();
    // The rows are moved up by the offset of the list and clipped to its viewport (ADR 0016). The clip is in the window's
    // coordinates, so it is pushed without a new transform: DrawPanelContent has set the window's offset already.
    rt->PushAxisAlignedClip(ToD2D(disk_rows::Viewport(rowsTop, count, card.left, card.right)), D2D1_ANTIALIAS_MODE_ALIASED);
    for (std::size_t i = 0; i < count; ++i) {
        if (disk_rows::ViewPill(rowsTop, count, i, kTextLeft, kTextRight, scroll_.offset).any) {
            const float top = disk_rows::RowTop(rowsTop, i) - scroll_.offset;
            if (i == selected) {
                panel::FillRect(rt, ToD2D(PillAt(top)), theme.kSurface, panel::kSmallRadius);
            }
            // The row with a chart (FR-015): its highlight under the content, and the chart icon at the right end of its bar line.
            const std::optional<std::size_t> id = DiskHistoryId(i);
            const bool active = id && HistoryRowActive(*id);
            if (active) {
                DrawHistoryHighlight(rt, theme, ToD2D(PillAt(top)));
            }
            DrawDiskRow(rt, dwrite, styles, theme, raw_.disks[i], top);
            if (active) {
                DrawHistoryIcon(rt, theme, HistoryIconBox(kTextRight - 8.0f, top + kBarLineTop));
            }
        }
    }
    rt->PopAxisAlignedClip();

    // The focus ring is drawn outside the pill of the focused row, on the card, like the period buttons. It is drawn outside
    // the clip, so the ring of a row at the edge of the list is not cut; only a row wholly in the list gets a ring.
    const std::size_t focused = FocusedRow();
    if (focused != kNoRow && focused < count &&
        disk_rows::ViewPill(rowsTop, count, focused, kTextLeft, kTextRight, scroll_.offset).whole) {
        panel::DrawOutsideFocusRing(rt, ToD2D(PillAt(disk_rows::RowTop(rowsTop, focused) - scroll_.offset)), theme,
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
    const float rowsTop = RowsTopOf(extraCard.top);
    const std::size_t count = raw_.disks.size();
    const std::size_t selected = SelectedIndex();
    const std::size_t focused = FocusedRow();  // the row with the keyboard focus, kNoRow when none has it (F-F03)
    for (std::size_t i = 0; i < count; ++i) {
        // A row scrolled out of the list is not exposed; a row partly in it is exposed with the part that is in view (ADR
        // 0016). The rectangles are in the content, the window moves them by its own offset.
        const disk_rows::PillView view = disk_rows::ViewPill(rowsTop, count, i, kTextLeft, kTextRight, scroll_.offset);
        if (!view.any) {
            continue;
        }
        const PanelDisk& disk = raw_.disks[i];
        std::wstring state = panel::StateWord(disk.state);
        const std::wstring note = DiskNote(disk);
        if (!note.empty()) {
            state += L", " + note;
        }
        // The accessible rectangle of a row is its selection pill, the same rectangle that is drawn and hit tested.
        const disk_rows::Rect& pill = view.visible;
        // A disk with a history has the chart hint as its help text: its chart opens on the row (FR-010).
        builder.AddRow(DiskName(disk), panel::Utf16(DiskUsedText(disk, CurrentNumberStyle())), state,
                       i == selected, i, A11yRect{pill.left, pill.top, pill.right, pill.bottom}, i == focused,
                       disk.historyUsed ? panel::Text(strings::IDS_PANEL_ROWGRAPH_A11Y_HINT) : std::wstring());
    }
}

bool DiskPanelContent::OnExtraClick(const D2D1_RECT_F& card, float x, float y)
{
    // The click selects the row whose pill contains the point in the list viewport; the gap between two pills selects nothing.
    const std::size_t index =
        disk_rows::RowAt(RowsTopOf(card.top), raw_.disks.size(), kTextLeft, kTextRight, x, y, scroll_.offset);
    if (index == disk_rows::kNoRow) {
        return false;
    }
    Select(index);
    return true;
}

bool DiskPanelContent::SelectRow(std::size_t index)
{
    if (index >= raw_.disks.size()) {
        return false;
    }
    const std::size_t before = SelectedIndex();
    Select(index);
    RevealRow(index);  // the selected row is shown in the list (ADR 0016)
    return SelectedIndex() != before;
}

void DiskPanelContent::AccessibleFocusRow(std::size_t index)
{
    ModulePanelContent::AccessibleFocusRow(index);
    RevealRow(index);
}

bool DiskPanelContent::OnKey(unsigned int virtualKey)
{
    // While the list holds the focus, Left and Right step the chart of the focused row and do not scroll (ADR 0020, item 6).
    const std::size_t listRow = FocusedRow();
    if ((virtualKey == kVkLeft || virtualKey == kVkRight) && listRow != kNoRow && DiskHistoryId(listRow)) {
        SetChartRangeStep(virtualKey == kVkLeft ? -1 : 1);
        return true;
    }
    const bool used = ModulePanelContent::OnKey(virtualKey);
    // Tab, Up and Down move the keyboard focus between the rows: the focused row is scrolled into the list (ADR 0016).
    const std::size_t focused = FocusedRow();
    if (focused != kNoRow) {
        RevealRow(focused);
    }
    return used;
}

bool DiskPanelContent::RowHitArea(D2D1_RECT_F* area) const
{
    if (area == nullptr) {
        return false;
    }
    // Without disks there is no list, and no row gives a hit: an empty area.
    if (raw_.disks.empty()) {
        *area = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);
        return true;
    }
    // A row scrolled out of the list gives no hit: the point must be inside the list's viewport (ADR 0016). The area is read when
    // the row rectangles are rebuilt, not on every pointer move.
    const D2D1_RECT_F card = ExtraCardRect();
    *area = ToD2D(disk_rows::Viewport(RowsTopOf(card.top), raw_.disks.size(), card.left, card.right));
    return true;
}

std::optional<std::size_t> DiskPanelContent::FocusedHistoryRow() const
{
    // The focus of a disk row with a chart is the focus of the disk list (FR-015); the other rows keep the content's focus stops.
    const std::size_t listRow = FocusedRow();
    if (listRow == kNoRow) {
        return ModulePanelContent::FocusedHistoryRow();
    }
    return DiskHistoryId(listRow);
}

std::optional<std::size_t> DiskPanelContent::DiskHistoryId(std::size_t index) const
{
    if (index >= raw_.disks.size() || !raw_.disks[index].historyUsed) {
        return std::nullopt;
    }
    // The disks with a history are the extra rows, numbered after the numbers and dynamic rows, in the order of the list: the id
    // is the one of the extra row this disk is among the extra rows with a history.
    std::size_t extraIndex = 0;
    for (std::size_t i = 0; i < index; ++i) {
        if (raw_.disks[i].historyUsed) {
            ++extraIndex;
        }
    }
    return ExtraRowId(HistoryCounts(), extraIndex);
}

void DiskPanelContent::AppendExtraHistoryRows(std::vector<RowHit>& rows, const HistoryRowCounts& before, bool withText,
                                              std::optional<std::size_t> onlyId) const
{
    if (raw_.disks.empty()) {
        return;
    }
    const std::size_t count = raw_.disks.size();
    const float rowsTop = RowsTopOf(ExtraCardRect().top);
    std::size_t extraIndex = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const PanelDisk& disk = raw_.disks[i];
        if (!disk.historyUsed) {
            continue;
        }
        // The whole pill, so the ids stay the same while the list scrolls. The hit test leaves out the rows scrolled out of the
        // list (RowHitArea).
        const disk_rows::Rect pill =
            disk_rows::RowPill(disk_rows::RowContent(disk_rows::RowTop(rowsTop, i) - scroll_.offset, kTextLeft, kTextRight));
        RowHit hit;
        hit.id = ExtraRowId(before, extraIndex++);
        hit.left = pill.left;
        hit.top = pill.top;
        hit.right = pill.right;
        hit.bottom = pill.bottom;
        if (RowTextWanted(withText, onlyId, hit.id)) {
            hit.title = DiskName(disk);
            hit.valueText = panel::Utf16(DiskUsedText(disk, CurrentNumberStyle()));
            hit.history = *disk.historyUsed;
        }
        rows.push_back(std::move(hit));
    }
}

bool DiskPanelContent::InnerScroll(InnerScrollInfo* info) const
{
    // Only a list with more rows than it shows scrolls; the rest is a fixed card.
    if (info == nullptr || raw_.disks.size() <= disk_rows::kVisibleRows) {
        return false;
    }
    const D2D1_RECT_F card = ExtraCardRect();
    info->rect = ToD2D(disk_rows::Viewport(RowsTopOf(card.top), raw_.disks.size(), card.left, card.right));
    info->contentHeight = scroll_.content;
    info->offset = scroll_.offset;
    return true;
}

void DiskPanelContent::SetInnerOffset(float offset)
{
    scroll_.offset = offset;
    scroll::Clamp(scroll_);
    InvalidateRowSlots();  // the rows of the list moved
}

void DiskPanelContent::RevealRow(std::size_t index)
{
    if (index >= raw_.disks.size()) {
        return;
    }
    // The pill of the row, in the list's own coordinates: the smallest move that shows all of it.
    const float top = disk_rows::ListRowTop(index);
    scroll::ScrollToRevealed(scroll_, top, top + disk_rows::PillHeight());
    InvalidateRowSlots();  // the list may have scrolled, so its rows moved
}

std::wstring DiskPanelContent::SubtitleFor(const PanelData& data, float maxWidth, const TextWidth& measure) const
{
    // Without the free total of the listed disks the subtitle is the selected disk's note (the base subtitle).
    if (!raw_.freeTotalBytes) {
        return ModulePanelContent::SubtitleFor(data, maxWidth, measure);
    }
    // With it, the total leads. The rest is the selected disk's reason when it is unavailable: its free space is in the total.
    std::wstring rest;
    const std::size_t index = SelectedIndex();
    if (index != kNoDisk && raw_.disks[index].reason != 0) {
        rest = DiskNote(raw_.disks[index]);
    }
    DiskSubtitleWords words;
    words.freeFormat = panel::Text(strings::IDS_PANEL_DISK_FREE_AVAILABLE);
    words.partialFormat = panel::Text(strings::IDS_PANEL_DISK_FREE_PARTIAL);
    return ComposeDiskSubtitle(raw_.freeTotalBytes, raw_.freeTotalPartial, rest, CurrentNumberStyle(), words, maxWidth,
                               measure);
}

}  // namespace vitalis
