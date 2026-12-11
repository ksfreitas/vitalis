#include "PanelA11yModel.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vitalis {
namespace {

// DIPs are 1/96 inch, as in PanelSizing.h.
constexpr unsigned kBaseDpi = 96;

// The non-empty parts joined with separator, in order.
std::wstring Join(const std::vector<std::wstring>& parts, const std::wstring& separator)
{
    std::wstring out;
    for (const std::wstring& part : parts) {
        if (part.empty()) {
            continue;
        }
        if (!out.empty()) {
            out += separator;
        }
        out += part;
    }
    return out;
}

// The label and the value joined with ": " when both are set, otherwise the one that is set. The name of a text row and
// of a list row is built from it.
std::wstring LabelledValue(const std::wstring& label, const std::wstring& value)
{
    return label.empty() ? value : (value.empty() ? label : label + L": " + value);
}

// A coordinate that is not a finite number counts as 0, so that no clamp sees a NaN.
float Finite(float value)
{
    return std::isfinite(value) ? value : 0.0f;
}

}  // namespace

std::wstring ComposeChartSummary(const ChartSummaryParts& parts)
{
    std::wstring sentence = parts.windowLabel + L": " + parts.windowText + L". ";
    if (!parts.latestText.empty()) {
        sentence += parts.latestLabel + L": " + parts.latestText + L". ";
    }
    return sentence + parts.peakLabel + L": " + parts.peakText + L".";
}

std::wstring ComposeLatestValues(const std::vector<LatestValue>& values)
{
    std::vector<std::wstring> entries;
    for (const LatestValue& value : values) {
        if (!value.liveText.empty()) {
            entries.push_back(Join({value.name, value.liveText}, L" "));
        }
    }
    return Join(entries, L", ");
}

namespace {

// 64-bit FNV-1a over 16-bit units. Every string is hashed with its length first, so that two lists of names with the
// same characters in another split do not hash the same.
class Fnv1a {
public:
    void Mix(std::uint64_t value)
    {
        hash_ ^= value;
        hash_ *= kPrime;
    }
    void MixText(const std::wstring& text)
    {
        Mix(text.size());
        for (const wchar_t unit : text) {
            Mix(static_cast<std::uint64_t>(unit));
        }
    }
    std::uint64_t Value() const { return hash_; }

private:
    static constexpr std::uint64_t kOffset = 14695981039346656037ull;
    static constexpr std::uint64_t kPrime = 1099511628211ull;
    std::uint64_t hash_ = kOffset;
};

}  // namespace

A11yFingerprint FingerprintOf(const std::wstring& rootName, const std::vector<A11yItem>& items, const A11yViewport& viewport)
{
    Fnv1a structure;
    structure.Mix(items.size());
    for (const A11yItem& item : items) {
        structure.Mix(static_cast<std::uint64_t>(item.role));
    }
    // The viewport is part of the structure: a scroll moves the rectangles that the clients read, so it raises the
    // structure event. The bit patterns of the floats are hashed, so a change of the value is always seen.
    structure.Mix(static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(viewport.offsetDip)));
    structure.Mix(static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(viewport.heightDip)));
    Fnv1a text;
    text.MixText(rootName);
    for (const A11yItem& item : items) {
        text.MixText(item.name);
        text.Mix(item.selected ? 2 : 1);
        // A row with a description (a row with a history chart) also covers its description, so that a change of the
        // help text is a change of the text. Keyboard focus is left out for every item: the focus event covers it.
        // The other items hash as they did before.
        if (!item.description.empty()) {
            text.MixText(item.description);
        }
    }
    A11yFingerprint fingerprint;
    fingerprint.structure = structure.Value();
    fingerprint.text = text.Value();
    return fingerprint;
}

A11yEventKind ShouldRaiseA11yEvent(const A11yFingerprint& previous, const A11yFingerprint& current,
                                   std::uint64_t lastRaiseMs, std::uint64_t nowMs)
{
    if (previous.structure != current.structure) {
        return A11yEventKind::Structure;
    }
    if (previous.text == current.text) {
        return A11yEventKind::None;
    }
    if (lastRaiseMs != kA11yNeverRaised && nowMs - lastRaiseMs < kA11yTextIntervalMs) {
        return A11yEventKind::None;
    }
    return A11yEventKind::Text;
}

PanelA11yBuilder::PanelA11yBuilder(float widthDip, float heightDip)
    : width_(std::max(0.0f, Finite(widthDip))), height_(std::max(0.0f, Finite(heightDip)))
{
}

A11yRect PanelA11yBuilder::Clamp(const A11yRect& rect) const
{
    A11yRect out;
    out.left = std::clamp(Finite(rect.left), 0.0f, width_);
    out.top = std::clamp(Finite(rect.top), 0.0f, height_);
    out.right = std::clamp(Finite(rect.right), out.left, width_);
    out.bottom = std::clamp(Finite(rect.bottom), out.top, height_);
    return out;
}

std::vector<A11yItem> PanelA11yBuilder::ViewItems() const
{
    // The visible height: the viewport height, never taller than the panel.
    const float visible = std::clamp(Finite(viewport_.heightDip), 0.0f, height_);
    const float offset = Finite(viewport_.offsetDip);
    std::vector<A11yItem> view = items_;
    for (A11yItem& item : view) {
        const float top = item.rect.top - offset;
        const float bottom = item.rect.bottom - offset;
        item.offscreen = bottom <= 0.0f || top >= visible;
        item.rect.top = std::clamp(top, 0.0f, visible);
        // item.rect.top is at most visible here, so the bounds of the clamp are in order.
        item.rect.bottom = std::clamp(bottom, item.rect.top, visible);
    }
    return view;
}

void PanelA11yBuilder::AddHeader(const std::wstring& title, const std::wstring& hero, const std::wstring& state,
                                 const A11yRect& rect, const std::wstring& subtitle)
{
    rootName_ = Join({title, state}, L", ");
    A11yItem item;
    item.role = A11yRole::Text;
    item.name = Join({title, subtitle, hero, state}, L", ");
    item.rect = Clamp(rect);
    if (!item.name.empty()) {
        items_.push_back(item);
    }
}

void PanelA11yBuilder::AddRange(const std::vector<std::wstring>& labels, std::size_t selected,
                                const std::vector<A11yRect>& rects, std::size_t focused)
{
    const std::size_t count = std::min(labels.size(), rects.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (labels[i].empty()) {
            continue;
        }
        A11yItem item;
        item.role = A11yRole::RadioButton;
        item.name = labels[i];
        item.rect = Clamp(rects[i]);
        item.selected = i == selected;
        item.focusable = true;
        item.focused = i == focused;
        item.rangeIndex = i;
        items_.push_back(item);
    }
}

void PanelA11yBuilder::AddChart(const std::wstring& title, const std::wstring& summary, const A11yRect& rect, bool focused)
{
    A11yItem item;
    item.role = A11yRole::Image;
    item.name = Join({title, summary}, L". ");
    item.rect = Clamp(rect);
    item.focusable = true;
    item.focused = focused;
    if (!item.name.empty()) {
        items_.push_back(item);
    }
}

void PanelA11yBuilder::AddText(const std::wstring& label, const std::wstring& value, const std::wstring& state,
                               const A11yRect& rect)
{
    if (label.empty() && value.empty()) {
        return;
    }
    A11yItem item;
    item.role = A11yRole::Text;
    item.name = Join({LabelledValue(label, value), state}, L", ");
    item.rect = Clamp(rect);
    items_.push_back(item);
}

void PanelA11yBuilder::AddHistoryText(const std::wstring& label, const std::wstring& value, const std::wstring& state,
                                      const A11yRect& rect, const std::wstring& description, bool focused)
{
    if (label.empty() && value.empty()) {
        return;
    }
    A11yItem item;
    item.role = A11yRole::Text;
    item.name = Join({LabelledValue(label, value), state}, L", ");
    item.rect = Clamp(rect);
    item.focusable = true;
    item.focused = focused;
    item.description = description;
    items_.push_back(item);
}

void PanelA11yBuilder::AddRow(const std::wstring& label, const std::wstring& value, const std::wstring& state,
                              bool selected, std::size_t rowIndex, const A11yRect& rect, bool focused,
                              const std::wstring& description)
{
    if (label.empty() && value.empty()) {
        return;
    }
    A11yItem item;
    item.role = A11yRole::ListItem;
    item.name = Join({LabelledValue(label, value), state}, L", ");
    item.rect = Clamp(rect);
    item.selected = selected;
    item.focusable = true;
    item.focused = focused;
    item.rowIndex = rowIndex;
    item.description = description;
    items_.push_back(item);
}

PanelRect A11yRectToPixels(const A11yRect& rect, unsigned dpi, const PanelRect& origin)
{
    const double scale = static_cast<double>(dpi == 0 ? kBaseDpi : dpi) / static_cast<double>(kBaseDpi);
    const auto toPixels = [scale](float dip) {
        return static_cast<int>(std::lround(static_cast<double>(Finite(dip)) * scale));
    };
    return PanelRect{origin.left + toPixels(rect.left), origin.top + toPixels(rect.top),
                     origin.left + toPixels(rect.right), origin.top + toPixels(rect.bottom)};
}

}  // namespace vitalis
