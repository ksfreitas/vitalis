#pragma once
// The subtitle of the CPU panel header (design ModuleDetails): "<model> \u00B7 <clock>", with the temperature after the clock
// when the core sends one. Pure: the width of a text comes from a callback, so tests.exe checks the cut without DirectWrite.

#include <functional>
#include <string>

namespace vitalis {

// The width in DIP of a text in the style of the line it measures (the subtitle style of the panel).
using TextWidth = std::function<float(const std::wstring&)>;

// Builds the subtitle. model is the processor name ("" when absent), clock the clock text, and tail an optional text after
// the clock ("" for none). The parts are joined with " \u00B7 " (U+00B7 between spaces). When the whole line is wider than
// maxWidth, the model is cut and an ellipsis (U+2026) follows its last character; trailing spaces of the cut are dropped.
// The clock and the tail are never cut. When no part of the model fits with its ellipsis, the line is the clock and the
// tail alone.
std::wstring ComposeCpuSubtitle(const std::wstring& model, const std::wstring& clock, const std::wstring& tail,
                                float maxWidth, const TextWidth& measure);

}  // namespace vitalis
