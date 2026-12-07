#include "DiskSubtitleText.h"

#include "PanelDetailViews.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace vitalis {
namespace {

// The units of FormatBinaryBytes, from bytes up, and the step between two of them.
const wchar_t* const kUnits[] = {L"B", L"KiB", L"MiB", L"GiB", L"TiB", L"PiB"};
constexpr std::size_t kUnitCount = sizeof(kUnits) / sizeof(kUnits[0]);
constexpr double kStep = 1024.0;

// The separator between the free space and the rest of the line (middle dot, U+00B7, with a space on each side), and the
// ellipsis of a cut (U+2026).
const wchar_t kSeparator[] = L" \u00B7 ";
const wchar_t kEllipsis[] = L"\u2026";

// Whole bytes have no decimal; the other units have one.
int DecimalsOf(std::size_t index)
{
    return index == 0 ? 0 : 1;
}

// The value rounded half away from zero to the given decimals, as the core rounds the number before it picks the unit.
double RoundTo(double value, int decimals)
{
    const double factor = std::pow(10.0, decimals);
    return std::round(value * factor) / factor;
}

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

std::wstring FormatBinaryBytes(std::uint64_t bytes, const NumberStyle& style)
{
    double scaled = static_cast<double>(bytes);
    std::size_t index = 0;
    // The largest unit whose rounded number stays below 1024, so 1023,999 KiB is shown as 1 MiB.
    while (index + 1 < kUnitCount && RoundTo(scaled, DecimalsOf(index)) >= kStep) {
        scaled /= kStep;
        ++index;
    }
    int decimals = DecimalsOf(index);
    // A whole number has no decimal: the tenths are a multiple of ten.
    if (decimals > 0 && std::llround(scaled * 10.0) % 10 == 0) {
        decimals = 0;
    }
    return FormatNumber(scaled, decimals, style) + L" " + kUnits[index];
}

std::wstring ComposeDiskSubtitle(std::optional<std::uint64_t> freeTotalBytes, bool partial, const std::wstring& rest,
                                 const NumberStyle& style, const DiskSubtitleWords& words, float maxWidth,
                                 const TextWidth& measure)
{
    if (!freeTotalBytes) {
        return rest;
    }
    const std::wstring free = FormatBinaryBytes(*freeTotalBytes, style);
    const std::wstring head = FillPlaceholder(partial ? words.partialFormat : words.freeFormat, free);
    if (rest.empty()) {
        return head;
    }
    const std::wstring whole = head + kSeparator + rest;
    if (measure(whole) <= maxWidth) {
        return whole;
    }

    // The rest gets the width that the free space and the separator leave. The longest cut that fits is kept.
    const float budget = maxWidth - measure(head + kSeparator);
    const auto fits = [&](std::size_t length) { return measure(CutWithEllipsis(rest, length)) <= budget; };
    if (!fits(0)) {
        return head;
    }
    std::size_t low = 0;
    std::size_t high = rest.size() - 1;  // a cut always leaves out at least one character
    while (low < high) {
        const std::size_t middle = (low + high + 1) / 2;
        if (fits(middle)) {
            low = middle;
        } else {
            high = middle - 1;
        }
    }
    return head + kSeparator + CutWithEllipsis(rest, low);
}

}  // namespace vitalis
