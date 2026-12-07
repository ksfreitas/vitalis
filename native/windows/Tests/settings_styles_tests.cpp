// Tests of the styles of the settings window (VitalisSettings SettingsStyles.xaml) and of how the settings code applies them.
// The styles define the colours as theme resources, so a change of theme reaches the elements after they are built (a
// brush read in code keeps the theme of the moment it was read). The settings code copies a resource geometry with
// IconGeometryOf, because the resource itself cannot be set as Data on Windows App SDK 2.5.1. The files are read from
// native\windows, found by walking up from the test executable as ReswValues.h does. No window is created here.
#include "TestHarness.h"

#include <windows.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <regex>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace {

// The native\windows folder of the repository, or an empty path when the walk finds none.
fs::path WindowsFolder()
{
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    buffer.resize(length);
    for (fs::path dir = fs::path(buffer).parent_path(); !dir.empty(); dir = dir.parent_path()) {
        if (fs::is_directory(dir / "native" / "windows" / "VitalisSettings")) {
            return dir / "native" / "windows";
        }
        if (dir == dir.parent_path()) {
            break;
        }
    }
    return {};
}

// The text of a file under native\windows, or empty when it cannot be read or the folder is not found (the checks on an
// empty text fail, and no relative path is opened).
std::string ReadText(const std::string& relative)
{
    const fs::path folder = WindowsFolder();
    if (folder.empty()) {
        return {};
    }
    std::ifstream in(folder / relative, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// The C++ sources of the settings window: every .cpp in VitalisSettings, so a new file is scanned too. None of them reads a
// theme brush or a resource geometry itself. Empty when the folder is not found.
std::vector<std::string> SettingsSources()
{
    std::vector<std::string> files;
    const fs::path folder = WindowsFolder();
    if (folder.empty()) {
        return files;
    }
    std::error_code error;
    for (const fs::directory_entry& entry : fs::directory_iterator(folder / "VitalisSettings", error)) {
        if (entry.path().extension() == ".cpp") {
            files.push_back("VitalisSettings/" + entry.path().filename().string());
        }
    }
    return files;
}

}  // namespace

TEST(settings_styles_define_the_styles_the_code_applies)
{
    const std::string xaml = ReadText("VitalisSettings/SettingsStyles.xaml");
    CHECK(!xaml.empty());
    for (const char* key : { "SettingsCaptionStyle", "SettingsErrorTextStyle", "SettingsCardStyle", "SettingsCardHoverStyle",
                             "SettingsDividerStyle", "SettingsChipFillStyle", "SettingsIconFillStyle" }) {
        CHECK(xaml.find(std::string("x:Key=\"") + key + "\"") != std::string::npos);
    }
}

TEST(settings_style_colours_are_theme_resources)
{
    const std::string xaml = ReadText("VitalisSettings/SettingsStyles.xaml");
    // No literal colour anywhere in the styles: every brush setter names a theme resource. Transparent is no colour.
    CHECK(xaml.find("Value=\"#") == std::string::npos);
    static const std::regex brush(R"re(<Setter\s+Property="(Foreground|Background|BorderBrush|Fill)"\s+Value="([^"]*)")re");
    int setters = 0;
    for (std::sregex_iterator it(xaml.begin(), xaml.end(), brush), end; it != end; ++it) {
        const std::string value = (*it)[2].str();
        if (value == "Transparent") {
            continue;
        }
        ++setters;
        CHECK(value.rfind("{ThemeResource ", 0) == 0);
    }
    // Caption, error text, card, hover card, divider, chip fill and icon fill: nine brush setters.
    CHECK_EQ(setters, 9);
}

TEST(settings_code_reads_no_theme_brush_or_resource_geometry)
{
    const std::vector<std::string> files = SettingsSources();
    CHECK(!files.empty());
    // A cast to a brush or a geometry, in any namespace, as a call: as<...Media::Brush>() or as<...Media::Geometry>().
    static const std::regex brushOrGeometry(R"re(as\s*<[^>]*::Media::(Brush|Geometry)\s*>\s*\()re");
    for (const std::string& file : files) {
        const std::string text = ReadText(file);
        CHECK(!text.empty());
        CHECK(!std::regex_search(text, brushOrGeometry));
    }
}

TEST(settings_code_sets_path_data_only_from_icon_geometry_copies)
{
    for (const std::string& file : SettingsSources()) {
        const std::string text = ReadText(file);
        std::istringstream lines(text);
        std::string line;
        while (std::getline(lines, line)) {
            if (line.find(".Data(") != std::string::npos) {
                CHECK(line.find("IconGeometryOf(") != std::string::npos);
            }
        }
    }
}
