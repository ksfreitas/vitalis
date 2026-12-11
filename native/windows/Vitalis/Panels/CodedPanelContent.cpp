#include "CodedPanelContent.h"

#include "PanelGeometry.h"
#include "PanelWording.h"
#include "Platform/PanelRules.h"
#include "StringIds.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace vitalis {
namespace {

// Layout of the unavailable view in DIPs (the grid of ModulePanelContent): the header at 12, the reason card from 68, and the
// dynamic cards below the reason card.
constexpr float kCardLeft = panel::kPad;
constexpr float kCardRight = panel::kWidth - panel::kPad;
constexpr float kTextLeft = 2.0f * panel::kPad;
constexpr float kTextRight = panel::kWidth - 2.0f * panel::kPad;
constexpr float kTitleTop = 12.0f;
constexpr float kHeroTop = 12.0f;
constexpr float kReasonCardTop = 68.0f;
// The reason card: 12 DIP padding, one text line of 18 DIP and 12 DIP padding.
constexpr float kReasonCardBottom = kReasonCardTop + panel::kPad + panel::kTitleHeight + panel::kPad;

}  // namespace

CodedPanelContent::CodedPanelContent(ModulePanelSpec spec)
    : ModulePanelContent(spec),
      titleId_(spec.titleId),
      dynamicCards_(spec.dynamicCards),
      unavailableScroll_(spec.dynamicCards.size())
{
}

float CodedPanelContent::Measure(float widthDip, ID2D1RenderTarget* rt, IDWriteFactory* dwrite)
{
    // The base always measures, so that its text styles exist for the unavailable view and when the module is available again.
    const float detailsHeight = ModulePanelContent::Measure(widthDip, rt, dwrite);
    if (!Unavailable()) {
        return detailsHeight;
    }
    return UnavailableHeight();
}

void CodedPanelContent::Draw(ID2D1RenderTarget* rt, const D2D1_RECT_F& rectDip, const tokens::ThemeColors& theme)
{
    if (!Unavailable()) {
        ModulePanelContent::Draw(rt, rectDip, theme);
        return;
    }
    DrawUnavailable(rt, theme);
}

void CodedPanelContent::OnMouseDown(float x, float y)
{
    if (!Unavailable()) {
        ModulePanelContent::OnMouseDown(x, y);
    }
}

void CodedPanelContent::OnClick(float x, float y)
{
    if (!Unavailable()) {
        ModulePanelContent::OnClick(x, y);
    }
}

bool CodedPanelContent::OnKey(unsigned int virtualKey)
{
    return !Unavailable() && ModulePanelContent::OnKey(virtualKey);
}

void CodedPanelContent::Update(const PanelData& data)
{
    current_ = data;
    ModulePanelContent::Update(data);
    // The scroll of each card of the unavailable view follows its rows, as the details view does (ADR 0016).
    for (std::size_t i = 0; i < dynamicCards_.size(); ++i) {
        const DynamicCardSpec& spec = dynamicCards_[i];
        const DynamicRows rows = DynamicRowsWithSummary(data.numbers, spec.prefix, spec.cap, spec.summaryRows);
        scroll::SetSizes(unavailableScroll_[i], panel::RowsHeightOf(rows.shown), panel::RowsHeightOf(rows.total));
    }
}

std::optional<PanelHistoryRequest> CodedPanelContent::HistoryDue(std::uint64_t monoMs)
{
    // An unavailable module has no chart, so it asks for no history: a disabled reading costs nothing.
    if (Unavailable()) {
        return std::nullopt;
    }
    return ModulePanelContent::HistoryDue(monoMs);
}

PanelA11yBuilder CodedPanelContent::AccessibleModel(float widthDip, float heightDip) const
{
    if (!Unavailable()) {
        return ModulePanelContent::AccessibleModel(widthDip, heightDip);
    }
    // The unavailable view draws the header, the reason card and the cards below it. The items are those, in reading order:
    // the title, the hero with the state word, the reason in words (the same string the card draws), then the rows of the
    // cards. No range, chart or process.
    PanelA11yBuilder builder(widthDip, heightDip);
    builder.AddHeader(panel::Text(titleId_), panel::Utf16(current_.hero.text), panel::StateWord(current_.hero.state),
                      A11yRect{kCardLeft, kTitleTop, kCardRight, kReasonCardTop});
    const float reasonTop = kReasonCardTop + panel::kPad;
    builder.AddText(panel::Text(panels::ReasonWordId(current_.hero.reason)), std::wstring(), L"",
                    A11yRect{kTextLeft, reasonTop, kTextRight, reasonTop + panel::kTitleHeight});
    // The rows of each card, at their places. The title of a card goes in front of each row's name, as the day totals and the
    // GPU table do; an untitled card has no prefix. A row scrolled out of its card is not exposed (ADR 0016).
    for (const UnavailableCard& card : UnavailableCards()) {
        const DynamicCardSpec& spec = dynamicCards_[card.index];
        const std::wstring prefix = spec.titleId != 0 ? panel::Text(spec.titleId) + L", " : std::wstring();
        const float viewTop = card.rowsTop;
        const float viewBottom = viewTop + panel::RowsHeightOf(card.rows.shown);
        const std::vector<panel::NumberRow> rows = BuildDynamicCardRows(card.rows.entries, spec.label, spec.detail);
        for (std::size_t row = 0; row < rows.size(); ++row) {
            const float top = viewTop + panel::RowsHeightOf(row) - unavailableScroll_[card.index].offset;
            const float shownTop = top > viewTop ? top : viewTop;
            const float bottom = top + panel::kReadoutHeight;
            const float shownBottom = bottom < viewBottom ? bottom : viewBottom;
            if (shownBottom <= shownTop) {
                continue;
            }
            builder.AddText(prefix + rows[row].label, rows[row].value, L"",
                            A11yRect{kTextLeft, shownTop, kTextRight, shownBottom});
        }
    }
    return builder;
}

bool CodedPanelContent::AccessibleSelectRange(std::size_t index)
{
    return !Unavailable() && ModulePanelContent::AccessibleSelectRange(index);
}

void CodedPanelContent::AccessibleFocusRange(std::size_t index)
{
    if (!Unavailable()) {
        ModulePanelContent::AccessibleFocusRange(index);
    }
}

bool CodedPanelContent::AccessibleSelectRow(std::size_t index)
{
    return !Unavailable() && ModulePanelContent::AccessibleSelectRow(index);
}

void CodedPanelContent::AccessibleFocusRow(std::size_t index)
{
    if (!Unavailable()) {
        ModulePanelContent::AccessibleFocusRow(index);
    }
}

void CodedPanelContent::AccessibleFocusChart()
{
    if (!Unavailable()) {
        ModulePanelContent::AccessibleFocusChart();
    }
}

bool CodedPanelContent::InnerScroll(InnerScrollInfo* info) const
{
    if (!Unavailable()) {
        return ModulePanelContent::InnerScroll(info);
    }
    if (info == nullptr) {
        return false;
    }
    // The first card of the unavailable view whose rows scroll is the inner list (ADR 0016).
    for (const UnavailableCard& card : UnavailableCards()) {
        if (!card.rows.scrolls) {
            continue;
        }
        info->rect =
            D2D1::RectF(kCardLeft, card.rowsTop, kCardRight, card.rowsTop + panel::RowsHeightOf(card.rows.shown));
        info->contentHeight = panel::RowsHeightOf(card.rows.total);
        info->offset = unavailableScroll_[card.index].offset;
        return true;
    }
    return false;
}

void CodedPanelContent::SetInnerOffset(float offset)
{
    if (!Unavailable()) {
        ModulePanelContent::SetInnerOffset(offset);
        return;
    }
    for (const UnavailableCard& card : UnavailableCards()) {
        if (card.rows.scrolls) {
            scroll::ScrollState& state = unavailableScroll_[card.index];
            state.offset = offset;
            scroll::Clamp(state);
            return;
        }
    }
}

bool CodedPanelContent::Unavailable() const
{
    return panels::ViewFor(current_.hero.state) == panels::PanelView::Unavailable;
}

bool CodedPanelContent::DynamicRowsInLayout() const
{
    // An unavailable module has no chart (HistoryDue asks for none), so its cards take no pointer and no focus.
    return !Unavailable();
}

float CodedPanelContent::UnavailableHeight() const
{
    float bottom = kReasonCardBottom;
    for (const UnavailableCard& card : UnavailableCards()) {
        bottom = card.top + card.height;
    }
    return bottom + panel::kPad;
}

std::vector<CodedPanelContent::UnavailableCard> CodedPanelContent::UnavailableCards() const
{
    // The cards are placed one below another under the reason card, each a gap below the one above. A card with no rows is not
    // shown and takes no room.
    std::vector<UnavailableCard> cards;
    float bottom = kReasonCardBottom;
    for (std::size_t i = 0; i < dynamicCards_.size(); ++i) {
        const DynamicCardSpec& spec = dynamicCards_[i];
        if (!spec.shownWhenUnavailable) {
            continue;
        }
        UnavailableCard card;
        card.rows = DynamicRowsWithSummary(current_.numbers, spec.prefix, spec.cap, spec.summaryRows);
        if (card.rows.total == 0) {
            continue;
        }
        card.index = i;
        card.top = bottom + panel::kGap;
        card.rowsTop = panel::RowsTopOf(card.top, spec.titleId != 0);
        card.height = panel::DynamicCardHeight(card.rows.shown, spec.titleId != 0);
        bottom = card.top + card.height;
        cards.push_back(std::move(card));
    }
    return cards;
}

void CodedPanelContent::DrawUnavailable(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme)
{
    IDWriteFactory* dwrite = Factory();
    const panel::TextStyles& styles = Styles();
    if (rt == nullptr || dwrite == nullptr || !styles.Valid()) {
        return;
    }

    // Header: the module name on the left, and the hero (the em dash from the core) on the right.
    const std::wstring heroText = panel::Utf16(current_.hero.text);
    const float heroWidth = panel::MeasureLine(dwrite, styles.hero.Get(), heroText);
    const float heroLeft = kCardRight - heroWidth;
    panel::DrawLine(rt, dwrite, styles.title.Get(), panel::Text(titleId_),
                    D2D1::RectF(kCardLeft, kTitleTop, heroLeft - panel::kGap, kTitleTop + panel::kTitleHeight), theme.kInk);
    panel::DrawHero(rt, dwrite, styles, theme, heroText, current_.hero.state, kCardRight, kHeroTop);

    // Reason card: the reason of the core in words. A module without a reason gets the generic unavailable word.
    panel::DrawCard(rt, D2D1::RectF(kCardLeft, kReasonCardTop, kCardRight, kReasonCardBottom), theme);
    const float reasonTop = kReasonCardTop + panel::kPad;
    panel::DrawLine(rt, dwrite, styles.body.Get(), panel::Text(panels::ReasonWordId(current_.hero.reason)),
                    D2D1::RectF(kTextLeft, reasonTop, kTextRight, reasonTop + panel::kTitleHeight), theme.kInk);

    // The cards below the reason (the fans and the power): each card, its title when it has one, and its rows, clipped to the
    // rows the card shows and moved by its scroll (ADR 0016).
    for (const UnavailableCard& card : UnavailableCards()) {
        const DynamicCardSpec& spec = dynamicCards_[card.index];
        panel::DrawCard(rt, D2D1::RectF(kCardLeft, card.top, kCardRight, card.top + card.height), theme);
        if (spec.titleId != 0) {
            panel::DrawSectionTitle(rt, dwrite, styles, theme, panel::Text(spec.titleId), kTextLeft, card.top + panel::kPad);
        }
        const D2D1_RECT_F viewport =
            D2D1::RectF(kCardLeft, card.rowsTop, kCardRight, card.rowsTop + panel::RowsHeightOf(card.rows.shown));
        rt->PushAxisAlignedClip(viewport, D2D1_ANTIALIAS_MODE_ALIASED);
        panel::DrawNumbersGrid(rt, dwrite, styles, theme, BuildDynamicCardRows(card.rows.entries, spec.label, spec.detail),
                               kTextLeft, kTextRight, card.rowsTop - unavailableScroll_[card.index].offset);
        rt->PopAxisAlignedClip();
    }
}

}  // namespace vitalis
