#include "CpuSubtitleText.h"

#include <cstddef>

namespace vitalis {
namespace {

// The separator between the parts of the line (middle dot with a space on each side) and the ellipsis of a cut.
const std::wstring kSeparator = std::wstring(L" ") + static_cast<wchar_t>(0x00B7) + std::wstring(L" ");
const std::wstring kEllipsis = std::wstring(1, static_cast<wchar_t>(0x2026));

// The first length characters of text without trailing spaces, then the ellipsis.
std::wstring CutWithEllipsis(const std::wstring& text, std::size_t length)
{
    std::wstring head = text.substr(0, length);
    while (!head.empty() && head.back() == L' ') {
        head.pop_back();
    }
    return head + kEllipsis;
}

}  // namespace

std::wstring ComposeCpuSubtitle(const std::wstring& model, const std::wstring& tail, float maxWidth,
                                const TextWidth& measure)
{
    // The tail is the fixed part: it is never cut, and it follows the model after the separator.
    if (model.empty()) {
        return tail;
    }
    const std::wstring joined = tail.empty() ? std::wstring() : kSeparator + tail;
    if (measure(model + joined) <= maxWidth) {
        return model + joined;
    }

    // The model gets the width that the tail leaves. The longest cut that fits, with its ellipsis, is kept.
    const float budget = maxWidth - (joined.empty() ? 0.0f : measure(joined));
    const auto fits = [&](std::size_t length) { return measure(CutWithEllipsis(model, length)) <= budget; };
    if (!fits(0)) {
        return tail;
    }
    std::size_t low = 0;
    std::size_t high = model.size() - 1;  // a cut always leaves out at least one character
    while (low < high) {
        const std::size_t middle = (low + high + 1) / 2;
        if (fits(middle)) {
            low = middle;
        } else {
            high = middle - 1;
        }
    }
    return CutWithEllipsis(model, low) + joined;
}

}  // namespace vitalis
