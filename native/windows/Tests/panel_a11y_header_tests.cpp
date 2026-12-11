// Tests for the header item of a module panel (Platform/PanelA11yModel): the subtitle is part of the accessible name of the
// header, between the title and the hero value, and the root name stays the title and the state word.
#include "TestHarness.h"

#include "Platform/PanelA11yModel.h"

#include <string>

namespace {

vitalis::A11yRect Box(float left, float top, float right, float bottom)
{
    return vitalis::A11yRect{left, top, right, bottom};
}

}  // namespace

// The CPU header subtitle is the processor name alone: the clock is a numbers row, so it is not in the accessible name.
TEST(panel_a11y_header_name_includes_the_subtitle_after_the_title)
{
    vitalis::PanelA11yBuilder builder(340.0f, 400.0f);
    builder.AddHeader(L"Processador", L"53%", L"Normal", Box(12, 12, 328, 46), L"AMD Ryzen 7 9800X3D");
    CHECK(!builder.Items().empty());
    if (builder.Items().empty()) {
        return;
    }
    CHECK_EQ(builder.Items()[0].name, std::wstring(L"Processador, AMD Ryzen 7 9800X3D, 53%, Normal"));
    CHECK_EQ(builder.RootName(), std::wstring(L"Processador, Normal"));
}

TEST(panel_a11y_header_without_subtitle_is_unchanged)
{
    vitalis::PanelA11yBuilder builder(340.0f, 400.0f);
    builder.AddHeader(L"CPU", L"53%", L"Normal", Box(12, 12, 328, 46));
    CHECK(!builder.Items().empty());
    if (builder.Items().empty()) {
        return;
    }
    CHECK_EQ(builder.Items()[0].name, std::wstring(L"CPU, 53%, Normal"));
}
