#pragma once
// The subtitle of the CPU panel header (design ModuleDetails): the processor model, with an optional tail after it. The clock
// and the temperature are rows of the numbers card, so the CPU panel passes no tail. Pure: the width of a text comes from a
// callback, so tests.exe checks the cut without DirectWrite.

#include <functional>
#include <string>

namespace vitalis {

// The width in DIP of a text in the style of the line it measures (the subtitle style of the panel).
using TextWidth = std::function<float(const std::wstring&)>;

// Builds the subtitle. model is the processor name ("" when absent) and tail an optional text after the model ("" for none).
// The parts are joined with a space, a middle dot (U+00B7) and a space. When the whole line is wider than maxWidth, the model
// is cut and an ellipsis (U+2026) follows its last character; trailing spaces of the cut are dropped. The tail is never cut.
// When no part of the model fits with its ellipsis, the line is the tail alone.
std::wstring ComposeCpuSubtitle(const std::wstring& model, const std::wstring& tail, float maxWidth,
                                const TextWidth& measure);

}  // namespace vitalis
