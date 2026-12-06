#include "CodedPanelContent.h"

#include "PanelWording.h"
#include "StringIds.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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

// Turns the entries that carry a code and no text into words (the battery state, see CodeWordId).
// A code without a word stays an empty entry, so the layout skips it.
void FillWords(std::vector<PanelText>& entries)
{
    for (PanelText& entry : entries) {
        if (entry.code.empty() || !entry.text.empty()) {
            continue;
        }
        const unsigned id = panels::CodeWordId(entry.key, entry.code);
        if (id != 0) {
            entry.text = WideToUtf8(panel::Text(id));
        }
    }
}

}  // namespace

std::string WideToUtf8(const std::wstring& text)
{
    if (text.empty() || text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, text.data(), length, out.data(), size, nullptr, nullptr) <= 0) {
        return {};
    }
    return out;
}

CodedPanelContent::CodedPanelContent(ModulePanelSpec spec)
    : ModulePanelContent(spec), titleId_(spec.titleId)
{
}

float CodedPanelContent::Measure(float widthDip, ID2D1RenderTarget* rt, IDWriteFactory* dwrite)
{
    // The base always measures, so that its own text styles exist when the module becomes available again.
    const float detailsHeight = ModulePanelContent::Measure(widthDip, rt, dwrite);
    if (!Unavailable()) {
        return detailsHeight;
    }
    EnsureStyles(dwrite);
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
    FillWords(current_.subtitle);
    FillWords(current_.numbers);
    AddEntries(current_);
    ModulePanelContent::Update(current_);
}

std::optional<PanelHistoryRequest> CodedPanelContent::HistoryDue(std::uint64_t monoMs)
{
    // An unavailable module has no chart, so it asks for no history: a disabled reading costs nothing.
    if (Unavailable()) {
        return std::nullopt;
    }
    return ModulePanelContent::HistoryDue(monoMs);
}

void CodedPanelContent::AddEntries(PanelData&)
{
}

PanelText CodedPanelContent::TextEntry(std::string key, std::string text)
{
    PanelText entry;
    entry.key = std::move(key);
    entry.text = std::move(text);
    return entry;
}

bool CodedPanelContent::Unavailable() const
{
    return panels::ViewFor(current_.hero.state) == panels::PanelView::Unavailable;
}

void CodedPanelContent::EnsureStyles(IDWriteFactory* dwrite)
{
    if (dwrite == nullptr) {
        return;
    }
    dwrite_ = dwrite;
    if (!styles_.Valid()) {
        styles_ = panel::MakeTextStyles(dwrite);
    }
}

float CodedPanelContent::UnavailableHeight() const
{
    return kReasonCardBottom + panel::kPad;
}

void CodedPanelContent::DrawUnavailable(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme)
{
    if (rt == nullptr || dwrite_ == nullptr || !styles_.Valid()) {
        return;
    }

    // Header: the module name on the left, and the hero (the em dash from the core) with its state word on the right.
    const std::wstring heroText = panel::Utf16(current_.hero.text);
    const float heroWidth = panel::MeasureLine(dwrite_, styles_.hero.Get(), heroText);
    const float heroLeft = kCardRight - heroWidth;
    panel::DrawLine(rt, dwrite_, styles_.title.Get(), panel::Text(titleId_),
                    D2D1::RectF(kCardLeft, kTitleTop, heroLeft - panel::kGap, kTitleTop + panel::kTitleHeight),
                    theme.kInk);
    panel::DrawHero(rt, dwrite_, styles_, theme, heroText, current_.hero.state, kCardRight, kHeroTop);

    // Reason card: the reason of the core in words. A module without a reason gets the generic unavailable word.
    panel::DrawCard(rt, D2D1::RectF(kCardLeft, kReasonCardTop, kCardRight, kReasonCardBottom), theme);
    const float reasonTop = kReasonCardTop + panel::kPad;
    panel::DrawLine(rt, dwrite_, styles_.body.Get(), panel::Text(panels::ReasonWordId(current_.hero.reason)),
                    D2D1::RectF(kTextLeft, reasonTop, kTextRight, reasonTop + panel::kTitleHeight), theme.kInk);
}

}  // namespace vitalis
