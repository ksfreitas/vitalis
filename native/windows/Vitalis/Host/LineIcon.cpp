// Line icons of the tray menu rows, ported from telaviva-oled (Host/LineIcon.cpp). Only the three icons of the menu are kept.
#include "pch.h"
#include "Host/LineIcon.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Markup.h>

#include <locale>
#include <sstream>
#include <string>
#include <string_view>

namespace vitalis::host {

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

struct IconData
{
    std::wstring_view name;
    std::wstring_view data;
};

// Path data of each icon, in the XAML path mini-language on a 24 x 24 grid. The names are the keys that
// callers pass to MakeLineIcon.
constexpr IconData icons[] = {
    { L"gear", LR"(M9,12 A3,3 0 1 1 15,12 A3,3 0 1 1 9,12 Z M12 2.5l1.6 2.6 3-.7.7 3 2.6 1.6-1.4 2.8 1.4 2.8-2.6 1.6-.7 3-3-.7L12 21.5l-1.6-2.6-3 .7-.7-3-2.6-1.6 1.4-2.8-1.4-2.8 2.6-1.6.7-3 3 .7z)" },
    { L"info", LR"(M3,12 A9,9 0 1 1 21,12 A9,9 0 1 1 3,12 Z M12 11v6M12 7.5h.01)" },
    { L"power", LR"(M12 3v8 M6.6 6.8a7.5 7.5 0 1 0 10.8 0)" },
};

// Returns the path data of the named icon, or an empty view when the name is unknown.
std::wstring_view findIcon(std::wstring_view name)
{
    for (auto const& icon : icons)
    {
        if (icon.name == name)
        {
            return icon.data;
        }
    }
    return {};
}

// Escapes text for use inside a double-quoted XML attribute value.
std::wstring escapeAttribute(std::wstring_view text)
{
    std::wstring escaped;
    escaped.reserve(text.size());
    for (wchar_t character : text)
    {
        if (character == L'&')
        {
            escaped += L"&amp;";
        }
        else if (character == L'<')
        {
            escaped += L"&lt;";
        }
        else if (character == L'>')
        {
            escaped += L"&gt;";
        }
        else if (character == L'"')
        {
            escaped += L"&quot;";
        }
        else
        {
            escaped += character;
        }
    }
    return escaped;
}

}  // namespace

xaml::FrameworkElement MakeLineIcon(std::wstring_view name, double size, double strokeWidth)
{
    auto data = findIcon(name);
    if (data.empty())
    {
        // An unknown or empty name gives a blank box of the same size, so the row keeps its icon column.
        xc::Border blank;
        blank.Width(size);
        blank.Height(size);
        xaml::Automation::AutomationProperties::SetAccessibilityView(
            blank, xaml::Automation::Peers::AccessibilityView::Raw);
        return blank;
    }

    // Numbers are written with the classic locale, so the decimal separator is always a dot.
    std::wostringstream markup;
    markup.imbue(std::locale::classic());
    markup << LR"(<Viewbox xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" Width=")" << size
        << LR"(" Height=")" << size
        << LR"(" Stretch="Uniform" HorizontalAlignment="Center" VerticalAlignment="Center" IsHitTestVisible="False">)"
        << LR"(<Canvas Width="24" Height="24"><Path Data=")" << escapeAttribute(data)
        << LR"(" Stroke="{ThemeResource TextFillColorPrimaryBrush}" StrokeThickness=")" << strokeWidth
        << LR"(" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round" />)"
        << LR"(</Canvas></Viewbox>)";

    auto loaded = xaml::Markup::XamlReader::Load(winrt::hstring{ markup.str() });
    auto icon = loaded.as<xaml::FrameworkElement>();
    xaml::Automation::AutomationProperties::SetAccessibilityView(icon, xaml::Automation::Peers::AccessibilityView::Raw);
    return icon;
}

}  // namespace vitalis::host
