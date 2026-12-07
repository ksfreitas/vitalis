// Tests of the command line of the offscreen page renderer (Platform/RenderPageOptions.h, VitalisSettings.exe
// --render-page). The drawing of the pages is checked by tools/windows/validate/render-settings-pages.ps1, because
// tests.exe links Platform only and the pages live in VitalisSettings.

#include "TestHarness.h"

#include "Platform/RenderPageOptions.h"

#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

namespace {

using vitalis::render::ParseRenderPageArguments;
using vitalis::render::RenderPageName;
using vitalis::render::RenderPageOptions;
using vitalis::render::RenderPageRequest;

std::vector<std::wstring> Arguments(std::initializer_list<std::wstring> words)
{
    return std::vector<std::wstring>(words);
}

// The options of a command line that is expected to be valid.
RenderPageOptions ValidOptions(const std::vector<std::wstring>& arguments)
{
    const RenderPageRequest request = ParseRenderPageArguments(arguments);
    CHECK(request.present);
    CHECK(request.options.has_value());
    if (!request.options) {
        return RenderPageOptions{};
    }
    return *request.options;
}

// True when the command line is refused: a request with no options and a reason.
bool Refused(const std::vector<std::wstring>& arguments)
{
    const RenderPageRequest request = ParseRenderPageArguments(arguments);
    return request.present && !request.options.has_value() && !request.error.empty();
}

}  // namespace

// Without --render-page the command line is not a request, so the normal start goes on.
TEST(render_page_absent_is_not_a_request)
{
    const RenderPageRequest request = ParseRenderPageArguments(Arguments({L"--out", L"a.png", L"--width", L"640"}));
    CHECK(!request.present);
    CHECK(!request.options.has_value());
    CHECK(!ParseRenderPageArguments(Arguments({})).present);
}

TEST(render_page_minimal_form_takes_the_defaults)
{
    const RenderPageOptions options = ValidOptions(Arguments({L"--render-page", L"general", L"--out", L"a.png"}));
    CHECK(options.page == RenderPageName::General);
    CHECK_EQ(options.outPath, std::wstring(L"a.png"));
    CHECK_EQ(options.width, 1040u);
    CHECK_EQ(options.height, 760u);
    CHECK(!options.light);
    CHECK(options.language.empty());
    CHECK(options.locale.empty());
}

TEST(render_page_accepts_the_six_page_names)
{
    const struct {
        const wchar_t* name;
        RenderPageName page;
    } cases[] = {
        {L"general", RenderPageName::General},
        {L"indicators", RenderPageName::Indicators},
        {L"disks", RenderPageName::Disks},
        {L"optional", RenderPageName::Optional},
        {L"about", RenderPageName::About},
        {L"gallery", RenderPageName::Gallery},
    };
    for (const auto& c : cases) {
        const RenderPageOptions options = ValidOptions(Arguments({L"--render-page", c.name, L"--out", L"a.png"}));
        CHECK(options.page == c.page);
    }
    CHECK(Refused(Arguments({L"--render-page", L"settings", L"--out", L"a.png"})));
    CHECK(Refused(Arguments({L"--render-page", L"General", L"--out", L"a.png"})));
    CHECK(Refused(Arguments({L"--render-page", L"", L"--out", L"a.png"})));
    CHECK(Refused(Arguments({L"--render-page", L"gallery ", L"--out", L"a.png"})));
    CHECK(Refused(Arguments({L"--render-page", L"--out", L"a.png"})));
    CHECK(Refused(Arguments({L"--render-page"})));
}

TEST(render_page_size_flags_take_whole_dip_from_200_to_4000)
{
    const RenderPageOptions small =
        ValidOptions(Arguments({L"--render-page", L"about", L"--out", L"a.png", L"--width", L"640", L"--height", L"640"}));
    CHECK_EQ(small.width, 640u);
    CHECK_EQ(small.height, 640u);

    const RenderPageOptions bounds =
        ValidOptions(Arguments({L"--render-page", L"about", L"--out", L"a.png", L"--width", L"200", L"--height", L"4000"}));
    CHECK_EQ(bounds.width, 200u);
    CHECK_EQ(bounds.height, 4000u);

    const std::vector<std::wstring> bad = {L"199", L"4001", L"0", L"-640", L"640.0", L"6x40", L"", L"99999999", L"+640", L" 640"};
    for (const std::wstring& value : bad) {
        CHECK(Refused(Arguments({L"--render-page", L"about", L"--out", L"a.png", L"--width", value})));
        CHECK(Refused(Arguments({L"--render-page", L"about", L"--out", L"a.png", L"--height", value})));
    }
}

TEST(render_page_theme_flag_is_dark_or_light)
{
    CHECK(!ValidOptions(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--theme", L"dark"})).light);
    CHECK(ValidOptions(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--theme", L"light"})).light);
    const std::vector<std::wstring> bad = {L"Dark", L"light ", L"", L"black"};
    for (const std::wstring& value : bad) {
        CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--theme", value})));
    }
}

TEST(render_page_lang_and_locale_flags)
{
    const RenderPageOptions a =
        ValidOptions(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--lang", L"pt-BR", L"--locale", L"en-US"}));
    CHECK_EQ(a.language, std::string("pt-BR"));
    CHECK_EQ(a.locale, std::string("en-US"));

    const RenderPageOptions b =
        ValidOptions(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--lang", L"en-US", L"--locale", L"pt-BR"}));
    CHECK_EQ(b.language, std::string("en-US"));
    CHECK_EQ(b.locale, std::string("pt-BR"));

    const std::vector<std::wstring> bad = {L"pt", L"en", L"PT-BR", L"fr-FR", L"", L"pt_BR"};
    for (const std::wstring& value : bad) {
        CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--lang", value})));
        CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--locale", value})));
    }
}

TEST(render_page_requires_out_with_a_value)
{
    CHECK(Refused(Arguments({L"--render-page", L"general"})));
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--width", L"640"})));
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--out"})));
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"--width", L"640"})));
}

TEST(render_page_refuses_repeated_flags)
{
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--render-page", L"about", L"--out", L"a.png"})));
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--out", L"b.png"})));
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--width", L"640", L"--width", L"800"})));
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--height", L"640", L"--height", L"800"})));
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--theme", L"dark", L"--theme", L"light"})));
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--lang", L"pt-BR", L"--lang", L"en-US"})));
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--locale", L"pt-BR", L"--locale", L"en-US"})));
}

TEST(render_page_refuses_unknown_arguments)
{
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--page", L"about"})));
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--scale", L"2"})));
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"stray"})));
    CHECK(Refused(Arguments({L"--render-page", L"general", L"--out", L"a.png", L"--exit-after", L"5"})));
}

TEST(render_page_full_form_keeps_every_value)
{
    const RenderPageOptions options = ValidOptions(Arguments({L"--out", L"C:\\Temp\\vitalis live\\about.png", L"--width", L"640",
                                                              L"--lang", L"en-US", L"--height", L"880", L"--theme", L"light",
                                                              L"--locale", L"pt-BR", L"--render-page", L"about"}));
    CHECK(options.page == RenderPageName::About);
    CHECK_EQ(options.outPath, std::wstring(L"C:\\Temp\\vitalis live\\about.png"));
    CHECK_EQ(options.width, 640u);
    CHECK_EQ(options.height, 880u);
    CHECK(options.light);
    CHECK_EQ(options.language, std::string("en-US"));
    CHECK_EQ(options.locale, std::string("pt-BR"));
}

TEST(render_page_refusal_gives_a_reason)
{
    const RenderPageRequest request = ParseRenderPageArguments(Arguments({L"--render-page", L"settings", L"--out", L"a.png"}));
    CHECK(request.present);
    CHECK(!request.options.has_value());
    CHECK(!request.error.empty());
}
