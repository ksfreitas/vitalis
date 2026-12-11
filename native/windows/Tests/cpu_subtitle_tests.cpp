// Tests for the CPU header subtitle (Platform/CpuSubtitleText): the processor model alone when the panel passes no tail, the
// tail after the model when one is given (a temperature), the model cut with an ellipsis when the line is too wide, and the
// tail kept whole. The width callback is fake: seven DIP per character, so the cuts are exact.
#include "TestHarness.h"

#include "Platform/CpuSubtitleText.h"

#include <string>

namespace {

float SevenPerChar(const std::wstring& text)
{
    return 7.0f * static_cast<float>(text.size());
}

constexpr wchar_t kMiddleDot = static_cast<wchar_t>(0x00B7);
constexpr wchar_t kEllipsis = static_cast<wchar_t>(0x2026);
constexpr wchar_t kDegree = static_cast<wchar_t>(0x00B0);

// The model of the test processor (19 characters) and a tail of three characters: a temperature of 79 degrees.
const std::wstring kModel = L"AMD Ryzen 7 9800X3D";
const std::wstring kTail = std::wstring(L"79") + kDegree;

}  // namespace

// The CPU panel passes no tail, so the header is the processor model alone: the clock is a numbers row, not part of the header.
TEST(cpu_subtitle_is_the_model_alone_when_there_is_no_tail)
{
    CHECK_EQ(vitalis::ComposeCpuSubtitle(kModel, L"", 292.0f, SevenPerChar), kModel);
}

TEST(cpu_subtitle_keeps_the_tail_after_the_model)
{
    const std::wstring text = vitalis::ComposeCpuSubtitle(kModel, kTail, 292.0f, SevenPerChar);
    CHECK_EQ(text, kModel + L" " + kMiddleDot + L" " + kTail);
}

TEST(cpu_subtitle_is_only_the_tail_when_the_model_is_absent)
{
    CHECK_EQ(vitalis::ComposeCpuSubtitle(L"", kTail, 292.0f, SevenPerChar), kTail);
    CHECK_EQ(vitalis::ComposeCpuSubtitle(L"", L"", 292.0f, SevenPerChar), std::wstring());
}

TEST(cpu_subtitle_cuts_the_model_with_an_ellipsis_and_keeps_the_tail_whole)
{
    // The tail part (a space, the middle dot, a space and the three-character tail) is 6 characters (42 DIP). Within 120 DIP
    // the model gets 78 DIP: "AMD Ryzen" plus the ellipsis is 10 characters (70 DIP), and "AMD Ryzen 7" plus the ellipsis
    // (84 DIP) does not fit.
    const std::wstring text = vitalis::ComposeCpuSubtitle(kModel, kTail, 120.0f, SevenPerChar);
    CHECK_EQ(text, std::wstring(L"AMD Ryzen") + kEllipsis + L" " + kMiddleDot + L" " + kTail);
}

TEST(cpu_subtitle_cut_does_not_leave_a_space_before_the_ellipsis)
{
    // The model "AB CDEF" cut to "AB " would end in a space: the space is dropped, so the ellipsis follows "AB".
    const std::wstring text = vitalis::ComposeCpuSubtitle(L"AB CDEF", L"X", 56.0f, SevenPerChar);
    CHECK_EQ(text, std::wstring(L"AB") + kEllipsis + L" " + kMiddleDot + L" X");
}

TEST(cpu_subtitle_leaves_out_the_model_when_no_part_of_it_fits)
{
    // 48 DIP leaves 6 DIP after the tail part (42 DIP): not even the ellipsis (7 DIP) fits, so only the tail remains.
    CHECK_EQ(vitalis::ComposeCpuSubtitle(kModel, kTail, 48.0f, SevenPerChar), kTail);
}

TEST(cpu_subtitle_the_tail_is_never_cut_even_in_a_narrow_line)
{
    // The tail part takes 42 DIP of the 80, so the model gets 38 DIP: "AMD" and the ellipsis (28 DIP) fit, while "AMD R" and
    // the ellipsis (42 DIP) do not.
    const std::wstring text = vitalis::ComposeCpuSubtitle(kModel, kTail, 80.0f, SevenPerChar);
    CHECK_EQ(text, std::wstring(L"AMD") + kEllipsis + L" " + kMiddleDot + L" " + kTail);
}

TEST(cpu_subtitle_model_only_is_cut_to_the_width)
{
    // Without a tail the model has the whole width: 40 DIP takes "AMD" and the ellipsis, and no more.
    CHECK_EQ(vitalis::ComposeCpuSubtitle(L"AMD", L"", 292.0f, SevenPerChar), std::wstring(L"AMD"));
    CHECK_EQ(vitalis::ComposeCpuSubtitle(L"AMD Ryzen 7", L"", 40.0f, SevenPerChar), std::wstring(L"AMD") + kEllipsis);
}
