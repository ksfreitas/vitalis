// Tests for the CPU header subtitle (Platform/CpuSubtitleText): "<model> \u00B7 <clock>", the temperature after the clock when
// there is one, the model cut with an ellipsis when the line is too wide, and the clock kept whole. The width callback is
// fake: seven DIP per character, so the cuts are exact.
#include "TestHarness.h"

#include "Platform/CpuSubtitleText.h"

#include <string>

namespace {

float SevenPerChar(const std::wstring& text)
{
    return 7.0f * static_cast<float>(text.size());
}

constexpr wchar_t kMiddleDot = L'\u00B7';
constexpr wchar_t kEllipsis = L'\u2026';

}  // namespace

TEST(cpu_subtitle_joins_model_and_clock_when_it_fits)
{
    const std::wstring text = vitalis::ComposeCpuSubtitle(L"AMD Ryzen 7 9800X3D", L"5,15 GHz", L"", 292.0f, SevenPerChar);
    CHECK_EQ(text, std::wstring(L"AMD Ryzen 7 9800X3D \u00B7 5,15 GHz"));
}

TEST(cpu_subtitle_keeps_the_temperature_after_the_clock)
{
    const std::wstring text = vitalis::ComposeCpuSubtitle(L"AMD Ryzen 7 9800X3D", L"5,15 GHz", L"79\u00B0", 292.0f,
                                                          SevenPerChar);
    CHECK_EQ(text, std::wstring(L"AMD Ryzen 7 9800X3D \u00B7 5,15 GHz \u00B7 79\u00B0"));
}

TEST(cpu_subtitle_is_only_the_clock_when_the_model_is_absent)
{
    CHECK_EQ(vitalis::ComposeCpuSubtitle(L"", L"5,15 GHz", L"", 292.0f, SevenPerChar), std::wstring(L"5,15 GHz"));
    CHECK_EQ(vitalis::ComposeCpuSubtitle(L"", L"5,15 GHz", L"79\u00B0", 292.0f, SevenPerChar),
             std::wstring(L"5,15 GHz \u00B7 79\u00B0"));
    CHECK_EQ(vitalis::ComposeCpuSubtitle(L"", L"", L"", 292.0f, SevenPerChar), std::wstring());
}

TEST(cpu_subtitle_cuts_the_model_with_an_ellipsis_and_keeps_the_clock_whole)
{
    // The clock part " \u00B7 5,15 GHz" is 11 characters (77 DIP). Within 120 DIP the model gets 43 DIP: "AMD R" plus the
    // ellipsis is 6 characters (42 DIP), and one more character does not fit.
    const std::wstring text = vitalis::ComposeCpuSubtitle(L"AMD Ryzen 7 9800X3D", L"5,15 GHz", L"", 120.0f, SevenPerChar);
    CHECK_EQ(text, std::wstring(L"AMD R") + kEllipsis + L" " + kMiddleDot + L" 5,15 GHz");
    CHECK(text.size() >= 8);
    CHECK(text.substr(text.size() - 8) == L"5,15 GHz");
}

TEST(cpu_subtitle_cut_does_not_leave_a_space_before_the_ellipsis)
{
    // The model "AB CDEF" cut to "AB " would end in a space: the space is dropped, so the ellipsis follows "AB".
    const std::wstring text = vitalis::ComposeCpuSubtitle(L"AB CDEF", L"X", L"", 56.0f, SevenPerChar);
    CHECK_EQ(text, std::wstring(L"AB") + kEllipsis + L" " + kMiddleDot + L" X");
}

TEST(cpu_subtitle_leaves_out_the_model_when_no_part_of_it_fits)
{
    // 80 DIP leaves 3 DIP after the clock part: not even the ellipsis fits, so only the clock remains.
    CHECK_EQ(vitalis::ComposeCpuSubtitle(L"AMD Ryzen 7 9800X3D", L"5,15 GHz", L"", 80.0f, SevenPerChar),
             std::wstring(L"5,15 GHz"));
}

TEST(cpu_subtitle_the_clock_is_never_cut_even_in_a_narrow_line)
{
    const std::wstring text = vitalis::ComposeCpuSubtitle(L"AMD Ryzen 7 9800X3D", L"5,15 GHz", L"79\u00B0", 150.0f,
                                                          SevenPerChar);
    CHECK(text.find(L"5,15 GHz") != std::wstring::npos);
    CHECK(text.find(L"79\u00B0") != std::wstring::npos);
    CHECK(text.find(kEllipsis) != std::wstring::npos);
}
