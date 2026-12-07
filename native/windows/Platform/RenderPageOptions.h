#pragma once
// Command line of the offscreen page renderer, VitalisSettings.exe --render-page (VitalisSettings/RenderPageMode.h). Pure: no
// Win32, so tests.exe checks the parsing (Tests/render_page_options_tests.cpp).
//
//   VitalisSettings.exe --render-page <general|indicators|disks|optional|about|gallery> --out <file.png>
//       [--width <DIP>] [--height <DIP>] [--theme dark|light] [--lang pt-BR|en-US] [--locale pt-BR|en-US]
//
// --width and --height are the window size in DIP, a whole number from 200 to 4000; the defaults are 1040 and 760. --theme
// defaults to dark. --lang fixes the language of the texts and --locale the number style, for renders that do not depend on
// the machine; without them the system's are used. Each flag is given at most once and takes one value.
//
// Exit codes: 0 when the PNG is written; 1 when the page cannot be rendered or the file cannot be written; 3 for a command
// line error.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vitalis::render {

inline constexpr int kRenderPageExitOk = 0;
inline constexpr int kRenderPageExitFailed = 1;
inline constexpr int kRenderPageExitUsage = 3;

// The default window size and the limits of a requested size, in DIP.
inline constexpr unsigned kRenderPageDefaultWidth = 1040;
inline constexpr unsigned kRenderPageDefaultHeight = 760;
inline constexpr unsigned kRenderPageMinDip = 200;
inline constexpr unsigned kRenderPageMaxDip = 4000;

// The pages the renderer draws: the five pages of the settings window, and the developer gallery.
enum class RenderPageName { General, Indicators, Disks, Optional, About, Gallery };

struct RenderPageOptions {
    RenderPageName page = RenderPageName::General;
    std::wstring outPath;                        // the PNG file to write
    unsigned width = kRenderPageDefaultWidth;    // DIP
    unsigned height = kRenderPageDefaultHeight;  // DIP
    bool light = false;                          // the theme: light when set, dark otherwise
    std::string language;                        // "", "pt-BR" or "en-US"
    std::string locale;                          // "", "pt-BR" or "en-US"
};

struct RenderPageRequest {
    bool present = false;                       // --render-page is one of the arguments
    std::optional<RenderPageOptions> options;   // set when every argument is valid
    std::string error;                          // the reason the command line is refused, for the log line
};

namespace detail {

inline RenderPageRequest Refuse(std::string reason)
{
    RenderPageRequest request;
    request.present = true;
    request.error = std::move(reason);
    return request;
}

// The text as ASCII. Characters outside ASCII give an empty string, which no name or flag matches.
inline std::string NarrowAscii(std::wstring_view text)
{
    std::string narrow;
    narrow.reserve(text.size());
    for (const wchar_t unit : text) {
        if (unit > 127) {
            return std::string();
        }
        narrow.push_back(static_cast<char>(unit));
    }
    return narrow;
}

inline std::optional<RenderPageName> PageNamed(std::wstring_view name)
{
    if (name == L"general") return RenderPageName::General;
    if (name == L"indicators") return RenderPageName::Indicators;
    if (name == L"disks") return RenderPageName::Disks;
    if (name == L"optional") return RenderPageName::Optional;
    if (name == L"about") return RenderPageName::About;
    if (name == L"gallery") return RenderPageName::Gallery;
    return std::nullopt;
}

inline bool IsKnownFlag(std::wstring_view flag)
{
    return flag == L"--out" || flag == L"--width" || flag == L"--height" || flag == L"--theme" || flag == L"--lang" ||
           flag == L"--locale";
}

// A decimal number of at most six digits, with no sign and no other text. Nullopt otherwise.
inline std::optional<unsigned> ParseDecimal(std::wstring_view text)
{
    if (text.empty() || text.size() > 6) {
        return std::nullopt;
    }
    unsigned value = 0;
    for (const wchar_t digit : text) {
        if (digit < L'0' || digit > L'9') {
            return std::nullopt;
        }
        value = value * 10 + static_cast<unsigned>(digit - L'0');
    }
    return value;
}

// A window size in DIP: a decimal number from kRenderPageMinDip to kRenderPageMaxDip. Nullopt otherwise.
inline std::optional<unsigned> ParseDip(std::wstring_view text)
{
    const std::optional<unsigned> value = ParseDecimal(text);
    if (!value || *value < kRenderPageMinDip || *value > kRenderPageMaxDip) {
        return std::nullopt;
    }
    return value;
}

}  // namespace detail

// The request of the command line arguments (those after the program name). present is false unless --render-page is one of
// them. Then options is set when every argument is valid, and error holds the first problem otherwise.
inline RenderPageRequest ParseRenderPageArguments(const std::vector<std::wstring>& arguments)
{
    RenderPageRequest request;
    for (const std::wstring& argument : arguments) {
        if (argument == L"--render-page") {
            request.present = true;
        }
    }
    if (!request.present) {
        return request;
    }

    RenderPageOptions options;
    std::vector<std::wstring> given;  // the flags already read, to refuse a repeated one
    bool havePage = false;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::wstring& flag = arguments[i];
        if (flag == L"--render-page") {
            if (havePage) {
                return detail::Refuse("--render-page is given more than once");
            }
            if (i + 1 >= arguments.size() || !detail::PageNamed(arguments[i + 1])) {
                return detail::Refuse("--render-page needs a page: general, indicators, disks, optional, about or gallery");
            }
            options.page = *detail::PageNamed(arguments[++i]);
            havePage = true;
            continue;
        }
        if (!detail::IsKnownFlag(flag)) {
            return detail::Refuse("unknown argument for --render-page: " + detail::NarrowAscii(flag));
        }
        for (const std::wstring& seen : given) {
            if (seen == flag) {
                return detail::Refuse("flag given more than once: " + detail::NarrowAscii(flag));
            }
        }
        given.push_back(flag);
        if (i + 1 >= arguments.size() || arguments[i + 1].rfind(L"--", 0) == 0) {
            return detail::Refuse("flag needs a value: " + detail::NarrowAscii(flag));
        }
        const std::wstring& value = arguments[++i];

        if (flag == L"--out") {
            if (value.empty()) {
                return detail::Refuse("--out needs a file name");
            }
            options.outPath = value;
        } else if (flag == L"--width") {
            const std::optional<unsigned> width = detail::ParseDip(value);
            if (!width) {
                return detail::Refuse("--width must be a whole number of DIP from 200 to 4000");
            }
            options.width = *width;
        } else if (flag == L"--height") {
            const std::optional<unsigned> height = detail::ParseDip(value);
            if (!height) {
                return detail::Refuse("--height must be a whole number of DIP from 200 to 4000");
            }
            options.height = *height;
        } else if (flag == L"--theme") {
            if (value == L"dark") {
                options.light = false;
            } else if (value == L"light") {
                options.light = true;
            } else {
                return detail::Refuse("--theme must be dark or light");
            }
        } else if (flag == L"--lang") {
            if (value != L"pt-BR" && value != L"en-US") {
                return detail::Refuse("--lang must be pt-BR or en-US");
            }
            options.language = value == L"en-US" ? std::string("en-US") : std::string("pt-BR");
        } else if (flag == L"--locale") {
            if (value != L"pt-BR" && value != L"en-US") {
                return detail::Refuse("--locale must be pt-BR or en-US");
            }
            options.locale = value == L"en-US" ? std::string("en-US") : std::string("pt-BR");
        }
    }

    if (!havePage) {
        return detail::Refuse("--render-page needs a page: general, indicators, disks, optional, about or gallery");
    }
    if (options.outPath.empty()) {
        return detail::Refuse("--out <file.png> is required");
    }
    request.options = options;
    return request;
}

}  // namespace vitalis::render
