// Developer gallery of the settings controls (see GalleryWindow.h). It shows the cards, the expanders, a narrow card and the
// chip rows, so their sizes, the wrap under 476 DIP and the nested alignment can be checked on screen.
//
// NOT SHIPPED UI: every English text in this file is a developer-only literal. It appears only when VitalisSettings.exe
// is started with --gallery, never in the product flow, so it is exempt from the string tables (AGENTS.md).
#include "pch.h"

#include "GalleryWindow.h"
#include "SettingsControls.h"

#include "Platform/SettingsLayout.h"

#include <shellapi.h>

#include <string_view>
#include <vector>

namespace vitalis::settings::ui {

namespace {

// The window stays alive here until its Closed handler releases it on the dispatcher, before the framework shuts down.
xaml::Window galleryWindow{ nullptr };

xaml::Media::Brush ChipBrush()
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ L"ControlFillColorSecondaryBrush" }))
        .as<xaml::Media::Brush>();
}

// A Segoe Fluent glyph, drawn at the icon size of the card by the card factory.
xaml::UIElement Glyph()
{
    xc::FontIcon icon;
    icon.Glyph(L"\uE713");
    icon.FontSize(16);
    return icon;
}

// A chip with a short label, standing in for a tray icon row.
xaml::UIElement Chip(winrt::hstring const& label)
{
    xc::TextBlock text;
    text.Text(label);
    text.FontSize(12);
    return MakeChip(text, ChipBrush());
}

xc::ToggleSwitch Toggle(bool on)
{
    xc::ToggleSwitch toggle;
    toggle.IsOn(on);
    return toggle;
}

xc::ComboBox Combo(std::vector<winrt::hstring> const& options)
{
    xc::ComboBox combo;
    combo.MinWidth(160);
    for (winrt::hstring const& option : options) {
        combo.Items().Append(winrt::box_value(option));
    }
    combo.SelectedIndex(0);
    return combo;
}

xc::NumberBox Number(double value, winrt::hstring const& label)
{
    xc::NumberBox box;
    box.Header(winrt::box_value(label));
    box.Width(96);
    box.Minimum(0);
    box.Maximum(100);
    box.Value(value);
    box.SpinButtonPlacementMode(xc::NumberBoxSpinButtonPlacementMode::Compact);
    return box;
}

// The warning and critical thresholds as one pair: they wrap together, never apart.
xaml::UIElement ThresholdPair()
{
    xc::StackPanel pair;
    pair.Orientation(xc::Orientation::Horizontal);
    pair.Spacing(8);
    pair.Children().Append(Number(70, L"Warning"));
    pair.Children().Append(Number(90, L"Critical"));
    return pair;
}

xc::Button Button(winrt::hstring const& text)
{
    xc::Button button;
    button.Content(winrt::box_value(text));
    return button;
}

std::vector<xaml::UIElement> GalleryPage()
{
    std::vector<xaml::UIElement> page;
    page.push_back(MakePageTitle(L"Settings controls"));

    page.push_back(MakeSectionTitle(L"Cards"));
    {
        SettingsCardSpec card;
        card.headerIcon = Glyph();
        card.header = L"Card with an icon and no description";
        page.push_back(MakeSettingsCard(card));
    }
    {
        SettingsCardSpec card;
        card.header = L"Start with Windows";
        card.description = L"Opens the app in the tray when you sign in.";
        card.control = Toggle(true);
        page.push_back(MakeSettingsCard(card));
    }
    {
        SettingsCardSpec card;
        card.headerIcon = Glyph();
        card.header = L"Update interval";
        card.description = L"Longer intervals keep the app lighter.";
        card.control = Combo({ L"0.5 seconds", L"1 second", L"2 seconds", L"5 seconds" });
        page.push_back(MakeSettingsCard(card));
    }
    {
        SettingsCardSpec card;
        card.headerIcon = Chip(L"CPU");
        card.headerIconDip = kChipDip;
        card.header = L"Processor";
        card.description = L"Number, alert 70%, critical 90%";
        card.control = Toggle(true);
        page.push_back(MakeSettingsCard(card));
    }
    {
        SettingsCardSpec card;
        card.headerIcon = Glyph();
        card.header = L"Narrow test: a long header that needs two lines when the window is narrow";
        card.description = L"Below 476 DIP the control moves under the text, aligned right. The thresholds stay together.";
        card.control = ThresholdPair();
        page.push_back(MakeSettingsCard(card));
    }
    {
        SettingsCardSpec card;
        card.header = L"Clickable card";
        card.description = L"The fill changes on hover.";
        card.control = Button(L"Check");
        card.clickable = true;
        page.push_back(MakeSettingsCard(card));
    }

    page.push_back(MakeSectionTitle(L"Expanders"));
    {
        SettingsExpanderSpec expander;
        expander.headerIcon = Glyph();
        expander.header = L"Expander with three rows";
        expander.description = L"The rows are indented to the header text.";
        expander.headerControl = Toggle(true);
        expander.items.push_back(MakeSettingsRow(L"Style", L"Number, bar or columns", Combo({ L"Number", L"Bar", L"Columns" })));
        expander.items.push_back(MakeSettingsRow(L"Thresholds", L"Warning and critical", ThresholdPair()));
        expander.items.push_back(MakeSettingsRow(L"Colour the value in alert", L"The number changes colour at warning and critical.",
                                                 Toggle(true)));
        expander.expanded = true;
        page.push_back(MakeSettingsExpander(expander));
    }
    {
        SettingsExpanderSpec expander;
        expander.headerIcon = Chip(L"SSD");
        expander.headerIconDip = kChipDip;
        expander.header = L"Disk, SSD";
        expander.description = L"Bar, alert 80%, critical 95%";
        expander.headerControl = Toggle(true);
        expander.items.push_back(MakeSettingsRow(L"Style", L"Number, bar or columns", Combo({ L"Number", L"Bar", L"Columns" })));
        expander.items.push_back(MakeSettingsRow(L"Keep history while hidden", L"The chart stays complete when shown again.",
                                                 Toggle(true)));
        expander.expanded = true;
        page.push_back(MakeSettingsExpander(expander));
    }
    {
        SettingsExpanderSpec expander;
        expander.header = L"Expander without an icon";
        expander.description = L"The rows start at the card padding.";
        expander.items.push_back(MakeSettingsRow(L"A row", L"With a button", Button(L"Button")));
        page.push_back(MakeSettingsExpander(expander));
    }
    return page;
}

}  // namespace

bool GalleryRequested()
{
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) {
        return false;
    }
    bool requested = false;
    for (int i = 1; i < argc; ++i) {
        if (std::wstring_view{ argv[i] } == L"--gallery") {
            requested = true;
        }
    }
    LocalFree(argv);
    return requested;
}

xaml::UIElement GalleryContent()
{
    return MakeSettingsPage(GalleryPage());
}

void OpenGalleryWindow()
{
    xaml::Window window;
    window.Title(L"Vitalis settings gallery (developer)");
    window.SystemBackdrop(xaml::Media::MicaBackdrop{});
    window.Content(GalleryContent());

    // Closing the window leaves the message loop, as in App::OnLaunched: the window is released on the dispatcher first.
    const auto dispatcher = winrt::Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
    window.Closed([dispatcher](auto const&, auto const&) {
        dispatcher.TryEnqueue([] { galleryWindow = nullptr; });
        dispatcher.TryEnqueue([] { xaml::Application::Current().Exit(); });
    });
    galleryWindow = window;
    window.Activate();
}

}  // namespace vitalis::settings::ui
