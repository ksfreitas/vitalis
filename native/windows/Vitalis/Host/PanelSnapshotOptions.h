#pragma once
// Command line of the offscreen renderer, Vitalis.exe --render-panel and --render-row-graph (Host/PanelSnapshot.h). Pure: no
// Win32, so tests.exe checks the parsing (Tests/panel_snapshot_tests.cpp).
//
//   Vitalis.exe --render-panel <module> --out <file.png> [--dpi 96|120|144|192] [--theme dark|light]
//               [--fixture <name|file.json>] [--range 0..4] [--highlight-row <n>] [--locale pt-BR|en-US]
//               [--lang pt-BR|en-US]
//   Vitalis.exe --render-row-graph <module> --row <n> --out <file.png> [--dpi 96|120|144|192] [--theme dark|light]
//               [--fixture <name|file.json>] [--locale pt-BR|en-US] [--lang pt-BR|en-US]
//
// <module> is cpu, mem, gpu, disk, net or tmp. --fixture names a built-in fixture (Host/PanelSnapshotFixtures.h), or gives a
// .json file with a vt_panel_details document of that module; the default is the built-in fixture of the module. --range picks
// the history range button: 0 is 1 hour (the default), 1 is 6 hours, 2 is 12 hours, 3 is 24 hours and 4 is 7 days. --locale fixes
// the number style and --lang the string language, for renders that do not depend on the machine; without them the system's
// are used. Each flag is given at most once, and each takes one value.
//
// --highlight-row <n> is for --render-panel only. It shows row n of the panel as the active row, with its highlight and its
// chart icon drawn. n counts the rows with a history from 0, as --row does.
//
// --render-row-graph draws the floating row chart of one row of the panel instead of the panel. --row <n> is the index of the row
// among the rows of the panel that have a history (IPanelContent::HistoryRows: the numbers rows first). The chart is fed a
// synthetic history of 60 buckets over the range the panel shows, so the same options always give the same bytes. It takes no
// --range: the chart opens on the panel's range, as a floating chart does.
//
// Exit codes: 0 when the PNG is written; 1 when the panel or the row cannot be rendered (a row past the rows with a history
// counts) or the file cannot be written; 3 for a command line error (the elevated task helper uses 3 for its usage error too).

#include "PanelSnapshotFixtures.h"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vitalis::snapshot {

inline constexpr int kSnapshotExitOk = 0;
inline constexpr int kSnapshotExitFailed = 1;
inline constexpr int kSnapshotExitUsage = 3;

// The DPI values the renderer accepts: the scales the design is checked at.
inline constexpr std::array<unsigned, 4> kSnapshotDpis = {96, 120, 144, 192};

struct PanelSnapshotOptions {
    std::string module;                // cpu, mem, gpu, disk, net or tmp
    std::wstring outPath;              // the PNG file to write
    unsigned dpi = 96;                 // one of kSnapshotDpis
    bool light = false;                // the theme: light when set, dark otherwise
    std::wstring fixture;              // a built-in fixture name, or a file path when fixtureIsFile; empty: the module's own
    bool fixtureIsFile = false;
    std::optional<int> range;          // a history range button, 0 to 4; absent: the default range, 1 hour (the panel only)
    std::string locale;                // "", "pt-BR" or "en-US"
    std::string language;              // "", "pt-BR" or "en-US"
    bool rowGraph = false;             // --render-row-graph: one floating row chart instead of the panel
    std::optional<unsigned> row;       // --row: the index of the row among the rows with a history (the row graph only)
    std::optional<unsigned> highlightRow;  // --highlight-row: the index of the row with a history, shown active (the panel only)
};

struct PanelSnapshotRequest {
    bool present = false;                         // --render-panel or --render-row-graph is on the command line
    std::optional<PanelSnapshotOptions> options;  // set when the command line is valid
    std::string error;                            // the reason the command line is refused, for the log line
};

namespace detail {

inline bool IsLayoutModule(std::wstring_view module)
{
    return module == L"cpu" || module == L"mem" || module == L"gpu" || module == L"disk" || module == L"net" ||
           module == L"tmp";
}

// The text as ASCII. Characters outside ASCII give an empty string, which no name or code matches.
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

// True when text names a .json file, in any letter case.
inline bool HasJsonExtension(std::wstring_view text)
{
    constexpr std::wstring_view kExtension = L".json";
    if (text.size() < kExtension.size()) {
        return false;
    }
    const std::wstring_view tail = text.substr(text.size() - kExtension.size());
    for (std::size_t i = 0; i < kExtension.size(); ++i) {
        wchar_t c = tail[i];
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
        if (c != kExtension[i]) {
            return false;
        }
    }
    return true;
}

inline bool IsKnownFlag(std::wstring_view flag)
{
    return flag == L"--out" || flag == L"--dpi" || flag == L"--theme" || flag == L"--fixture" || flag == L"--range" ||
           flag == L"--locale" || flag == L"--lang" || flag == L"--row" || flag == L"--highlight-row";
}

inline PanelSnapshotRequest Refuse(std::string reason)
{
    PanelSnapshotRequest request;
    request.present = true;
    request.error = std::move(reason);
    return request;
}

}  // namespace detail

// The request of the command line arguments (those after the program name). present is false unless --render-panel or
// --render-row-graph is one of them; then options is set when every argument is valid, and error holds the first problem otherwise.
inline PanelSnapshotRequest ParsePanelSnapshotArguments(const std::vector<std::wstring>& arguments)
{
    PanelSnapshotRequest request;
    for (const std::wstring& argument : arguments) {
        if (argument == L"--render-panel" || argument == L"--render-row-graph") {
            request.present = true;
        }
    }
    if (!request.present) {
        return request;
    }

    PanelSnapshotOptions options;
    std::vector<std::wstring> given;  // the flags already read, to refuse a repeated one
    bool haveModule = false;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::wstring& flag = arguments[i];
        if (flag == L"--render-panel" || flag == L"--render-row-graph") {
            if (haveModule) {
                return detail::Refuse("give one of --render-panel and --render-row-graph, once");
            }
            if (i + 1 >= arguments.size() || !detail::IsLayoutModule(arguments[i + 1])) {
                return detail::Refuse(flag == L"--render-panel" ? "--render-panel needs a module: cpu, mem, gpu, disk, net or tmp"
                                                                : "--render-row-graph needs a module: cpu, mem, gpu, disk, net or tmp");
            }
            options.module = detail::NarrowAscii(arguments[++i]);
            options.rowGraph = flag == L"--render-row-graph";
            haveModule = true;
            continue;
        }
        if (!detail::IsKnownFlag(flag)) {
            return detail::Refuse("unknown argument for --render-panel or --render-row-graph: " + detail::NarrowAscii(flag));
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
            options.outPath = value;
        } else if (flag == L"--dpi") {
            const std::optional<unsigned> dpi = detail::ParseDecimal(value);
            bool supported = false;
            for (const unsigned choice : kSnapshotDpis) {
                supported = supported || (dpi && *dpi == choice);
            }
            if (!supported) {
                return detail::Refuse("--dpi must be 96, 120, 144 or 192");
            }
            options.dpi = *dpi;
        } else if (flag == L"--theme") {
            if (value == L"dark") {
                options.light = false;
            } else if (value == L"light") {
                options.light = true;
            } else {
                return detail::Refuse("--theme must be dark or light");
            }
        } else if (flag == L"--fixture") {
            if (detail::HasJsonExtension(value)) {
                options.fixtureIsFile = true;
            } else if (!FindBuiltInFixture(detail::NarrowAscii(value))) {
                return detail::Refuse("unknown fixture (use a built-in name or a .json file): " + detail::NarrowAscii(value));
            }
            options.fixture = value;
        } else if (flag == L"--range") {
            const std::optional<unsigned> range = detail::ParseDecimal(value);
            if (!range || *range > 4) {
                return detail::Refuse("--range must be 0 to 4");
            }
            options.range = static_cast<int>(*range);
        } else if (flag == L"--row") {
            const std::optional<unsigned> row = detail::ParseDecimal(value);
            if (!row) {
                return detail::Refuse("--row must be a row number: 0 or more, counted from 0 among the rows with a history");
            }
            options.row = *row;
        } else if (flag == L"--highlight-row") {
            const std::optional<unsigned> row = detail::ParseDecimal(value);
            if (!row) {
                return detail::Refuse(
                    "--highlight-row must be a row number: 0 or more, counted from 0 among the rows with a history");
            }
            options.highlightRow = *row;
        } else if (flag == L"--locale") {
            if (value != L"pt-BR" && value != L"en-US") {
                return detail::Refuse("--locale must be pt-BR or en-US");
            }
            options.locale = detail::NarrowAscii(value);
        } else if (flag == L"--lang") {
            if (value != L"pt-BR" && value != L"en-US") {
                return detail::Refuse("--lang must be pt-BR or en-US");
            }
            options.language = detail::NarrowAscii(value);
        }
    }

    if (!haveModule) {
        return detail::Refuse("--render-panel needs a module: cpu, mem, gpu, disk, net or tmp");
    }
    if (options.outPath.empty()) {
        return detail::Refuse("--out <file.png> is required");
    }
    if (options.highlightRow && options.rowGraph) {
        return detail::Refuse("--highlight-row is not for --render-row-graph: that mode takes --row");
    }
    if (options.rowGraph) {
        if (!options.row) {
            return detail::Refuse("--render-row-graph needs --row <n>: the index of the row among the rows with a history");
        }
        if (options.range) {
            return detail::Refuse("--range is not for --render-row-graph: the chart opens on the panel's range");
        }
    } else if (options.row) {
        return detail::Refuse("--row is only for --render-row-graph");
    }
    request.options = options;
    return request;
}

}  // namespace vitalis::snapshot
