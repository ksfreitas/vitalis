#include "CodedPanelContent.h"

#include "PanelWording.h"
#include "StringIds.h"

#include <cstdint>
#include <optional>

namespace vitalis {
namespace {

// Layout of the unavailable view in DIPs (the grid of ModulePanelContent): the header at 12, the reason card from 68.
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
    : ModulePanelContent(spec), titleId_(spec.titleId)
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
    // The unavailable view draws the header and the reason card only. The items are those two, in reading order: the title,
    // the hero with the state word, then the reason in words (the same string the card draws). No range, chart or process.
    PanelA11yBuilder builder(widthDip, heightDip);
    builder.AddHeader(panel::Text(titleId_), panel::Utf16(current_.hero.text), panel::StateWord(current_.hero.state),
                      A11yRect{kCardLeft, kTitleTop, kCardRight, kReasonCardTop});
    const float reasonTop = kReasonCardTop + panel::kPad;
    builder.AddText(panel::Text(panels::ReasonWordId(current_.hero.reason)), std::wstring(), std::wstring(),
                    A11yRect{kTextLeft, reasonTop, kTextRight, reasonTop + panel::kTitleHeight});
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

bool CodedPanelContent::Unavailable() const
{
    return panels::ViewFor(current_.hero.state) == panels::PanelView::Unavailable;
}

float CodedPanelContent::UnavailableHeight() const
{
    return kReasonCardBottom + panel::kPad;
}

void CodedPanelContent::DrawUnavailable(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme)
{
    IDWriteFactory* dwrite = Factory();
    const panel::TextStyles& styles = Styles();
    if (rt == nullptr || dwrite == nullptr || !styles.Valid()) {
        return;
    }

    // Header: the module name on the left, and the hero (the em dash from the core) with its state word on the right.
    const std::wstring heroText = panel::Utf16(current_.hero.text);
    const float heroWidth = panel::MeasureLine(dwrite, styles.hero.Get(), heroText);
    const float heroLeft = kCardRight - heroWidth;
    panel::DrawLine(rt, dwrite, styles.title.Get(), panel::Text(titleId_),
                    D2D1::RectF(kCardLeft, kTitleTop, heroLeft - panel::kGap, kTitleTop + panel::kTitleHeight), theme.kInk);
    // An unavailable hero has no limits, so its state line is the state word alone.
    panel::DrawHero(rt, dwrite, styles, theme, heroText, current_.hero.state, panel::StateWord(current_.hero.state),
                    kCardRight, kHeroTop);

    // Reason card: the reason of the core in words. A module without a reason gets the generic unavailable word.
    panel::DrawCard(rt, D2D1::RectF(kCardLeft, kReasonCardTop, kCardRight, kReasonCardBottom), theme);
    const float reasonTop = kReasonCardTop + panel::kPad;
    panel::DrawLine(rt, dwrite, styles.body.Get(), panel::Text(panels::ReasonWordId(current_.hero.reason)),
                    D2D1::RectF(kTextLeft, reasonTop, kTextRight, reasonTop + panel::kTitleHeight), theme.kInk);
}

}  // namespace vitalis
