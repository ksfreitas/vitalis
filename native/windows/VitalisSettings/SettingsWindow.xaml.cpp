#include "pch.h"

#include "SettingsWindow.xaml.h"
#include "AboutPage.xaml.h"
#include "DisksPage.xaml.h"
#include "GeneralPage.xaml.h"
#include "IconGeometry.h"
#include "IndicatorsPage.xaml.h"
#include "OptionalPage.xaml.h"
#include "StringIds.h"
#include "Strings.h"
#include "Platform/SettingsLayout.h"
#include "Platform/WindowSizing.h"

#include <microsoft.ui.xaml.window.h>
#include <winrt/Microsoft.UI.h>
#include <winrt/Microsoft.UI.Interop.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <commctrl.h>

#include <algorithm>
#include <string_view>

// SetWindowSubclass and DefSubclassProc are in Common Controls 6 (the manifest of VitalisSettings.exe declares it).
#pragma comment(lib, "comctl32.lib")

#if __has_include("SettingsWindow.g.cpp")
#include "SettingsWindow.g.cpp"
#endif

namespace winrt::VitalisSettings::implementation
{
    namespace {
        // Id of this subclass on the window. The pair of id and procedure identifies it to RemoveWindowSubclass.
        constexpr UINT_PTR kSubclassId = 1;

        // Resource 1 of VitalisSettings.exe is the application icon (VitalisSettings.rc).
        constexpr WORD kAppIconResourceId = 1;

        HWND windowHandle(winrt::Microsoft::UI::Xaml::Window const& window)
        {
            HWND hwnd{};
            window.as<::IWindowNative>()->get_WindowHandle(&hwnd);
            return hwnd;
        }

        winrt::hstring localized(unsigned id)
        {
            return winrt::hstring{ vitalis::settings::Str(id) };
        }

        // The icon of a navigation item: the path of a UiIcon.nav.* key (a copy of the geometry, see IconGeometry.h), 16 view
        // box units, as a PathIcon, which NavigationViewItem.Icon takes.
        winrt::Microsoft::UI::Xaml::Controls::IconElement NavigationIcon(std::wstring_view key)
        {
            winrt::Microsoft::UI::Xaml::Controls::PathIcon icon;
            icon.Data(vitalis::settings::ui::IconGeometryOf(key));
            return icon;
        }
    }

    SettingsWindow::SettingsWindow()
    {
        InitializeComponent();

        const winrt::hstring title = localized(vitalis::strings::IDS_MENU_SETTINGS);
        Title(title);
        AppTitleBar().Title(title);
        // Each item shows its label as its content and as its tooltip, so the label is still named when the pane is compact.
        const auto labelItem = [](winrt::Microsoft::UI::Xaml::Controls::NavigationViewItem const& item, winrt::hstring const& label,
                                  std::wstring_view iconKey) {
            item.Content(winrt::box_value(label));
            winrt::Microsoft::UI::Xaml::Controls::ToolTipService::SetToolTip(item, winrt::box_value(label));
            item.Icon(NavigationIcon(iconKey));
        };
        labelItem(GeneralItem(), localized(vitalis::strings::IDS_SETTINGS_GENERAL_TITLE), L"UiIcon.nav.general");
        labelItem(IndicatorsItem(), localized(vitalis::strings::IDS_SETTINGS_INDICATORS_TITLE), L"UiIcon.nav.indicators");
        labelItem(DisksItem(), localized(vitalis::strings::IDS_SETTINGS_DISKS_TITLE), L"UiIcon.nav.disks");
        labelItem(OptionalItem(), localized(vitalis::strings::IDS_SETTINGS_OPTIONAL_TITLE), L"UiIcon.nav.optional");
        labelItem(AboutItem(), localized(vitalis::strings::IDS_SETTINGS_ABOUT_TITLE), L"UiIcon.nav.about");

        // The navigation shows icons only below kNavCompactBelowDip. The window reports each size change, so no timer is needed.
        SizeChanged([this](auto const&, winrt::Microsoft::UI::Xaml::WindowSizeChangedEventArgs const& args) {
            ApplyNavigationWidth(static_cast<int>(args.Size().Width));
        });

        // The title bar is part of the content, so the Mica backdrop shows through it, as in Windows Settings.
        ExtendsContentIntoTitleBar(true);
        SetTitleBar(AppTitleBar());
        // Mica is dropped in high contrast, where the system window color keeps text legible.
        bool highContrast = false;
        try {
            highContrast = winrt::Windows::UI::ViewManagement::AccessibilitySettings{}.HighContrast();
        }
        catch (const winrt::hresult_error&) {
            // Assume the normal theme when the setting cannot be read.
        }
        if (highContrast) {
            SystemBackdrop(nullptr);
        }
        else {
            SystemBackdrop(winrt::Microsoft::UI::Xaml::Media::MicaBackdrop{});
        }

        // Resizable and maximizable. The default presenter keeps the title bar and the buttons. The minimum size is set
        // on WM_GETMINMAXINFO in HandleMessage.
        auto appWindow = AppWindow();
        if (auto presenter = appWindow.Presenter().try_as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()) {
            presenter.IsResizable(true);
            presenter.IsMaximizable(true);
        }
        // AppWindow.SetIcon takes the IconId of the HICON, which keeps the title bar and the taskbar on the app icon.
        if (HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(kAppIconResourceId))) {
            appWindow.SetIcon(winrt::Microsoft::UI::GetIconIdFromIcon(icon));
        }

        general_ = winrt::make<winrt::VitalisSettings::implementation::GeneralPage>();
        indicators_ = winrt::make<winrt::VitalisSettings::implementation::IndicatorsPage>();
        disks_ = winrt::make<winrt::VitalisSettings::implementation::DisksPage>();
        optional_ = winrt::make<winrt::VitalisSettings::implementation::OptionalPage>();
        about_ = winrt::make<winrt::VitalisSettings::implementation::AboutPage>();

        Nav().SelectionChanged([this](auto const&, auto const& args)
            {
                const auto item = args.SelectedItem().try_as<winrt::Microsoft::UI::Xaml::Controls::NavigationViewItem>();
                if (!item)
                {
                    return;
                }
                for (const auto page : { vitalis::ipc::SettingsPage::General, vitalis::ipc::SettingsPage::Indicators,
                                         vitalis::ipc::SettingsPage::Disks, vitalis::ipc::SettingsPage::Optional,
                                         vitalis::ipc::SettingsPage::About })
                {
                    if (item == ItemFor(page))
                    {
                        current_ = page;
                        Nav().Content(ContentFor(page));
                        return;
                    }
                }
            });

        // Vitalis.CapabilitiesChanged is broadcast to top-level windows, so this window gets it through a subclass.
        winrt::Microsoft::UI::Xaml::Window window = *this;
        hwnd_ = windowHandle(window);
        if (hwnd_ != nullptr) {
            SetWindowSubclass(hwnd_, &SettingsWindow::SubclassProc, kSubclassId, reinterpret_cast<DWORD_PTR>(this));
        }

        Nav().SelectedItem(GeneralItem());
    }

    void SettingsWindow::SetPage(vitalis::ipc::SettingsPage page)
    {
        SelectPage(page);
    }

    void SettingsWindow::PlaceOnTrayMonitor()
    {
        // The settings window opens from the tray menu, so the cursor is over the monitor of the tray icon.
        // Without a cursor position, the primary monitor is used.
        POINT cursor{};
        if (!GetCursorPos(&cursor)) {
            cursor = POINT{ 0, 0 };
        }
        MONITORINFO info{ sizeof(info) };
        if (!GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &info)) {
            return;
        }
        const RECT& work = info.rcWork;

        // Move onto the monitor first, so that GetDpiForWindow reports the scale of that monitor.
        auto appWindow = AppWindow();
        appWindow.Move(winrt::Windows::Graphics::PointInt32{ work.left, work.top });
        UINT dpi = hwnd_ != nullptr ? GetDpiForWindow(hwnd_) : 0;
        if (dpi == 0) {
            dpi = 96;
        }

        const int workWidth = work.right - work.left;
        const int workHeight = work.bottom - work.top;
        const vitalis::PixelSize size = vitalis::SettingsDefaultSize(dpi, vitalis::PixelSize{ workWidth, workHeight });
        const int left = work.left + (workWidth - size.width) / 2;
        const int top = work.top + (workHeight - size.height) / 2;
        appWindow.MoveAndResize(winrt::Windows::Graphics::RectInt32{ left, top, size.width, size.height });
    }

    void SettingsWindow::ApplyNavigationWidth(int widthDip)
    {
        const bool compact = vitalis::ShouldUseCompactNav(widthDip);
        if (compact == compactNav_) {
            return;
        }
        compactNav_ = compact;
        Nav().PaneDisplayMode(compact ? winrt::Microsoft::UI::Xaml::Controls::NavigationViewPaneDisplayMode::LeftCompact
                                      : winrt::Microsoft::UI::Xaml::Controls::NavigationViewPaneDisplayMode::Left);
    }

    void SettingsWindow::SelectPage(vitalis::ipc::SettingsPage page)
    {
        const auto target = ItemFor(page);
        const auto selected = Nav().SelectedItem().try_as<winrt::Microsoft::UI::Xaml::Controls::NavigationViewItem>();
        if (selected == target)
        {
            return;
        }
        Nav().SelectedItem(target);
    }

    winrt::Microsoft::UI::Xaml::Controls::NavigationViewItem SettingsWindow::ItemFor(vitalis::ipc::SettingsPage page)
    {
        switch (page)
        {
        case vitalis::ipc::SettingsPage::General: return GeneralItem();
        case vitalis::ipc::SettingsPage::Indicators: return IndicatorsItem();
        case vitalis::ipc::SettingsPage::Disks: return DisksItem();
        case vitalis::ipc::SettingsPage::Optional: return OptionalItem();
        case vitalis::ipc::SettingsPage::About: return AboutItem();
        }
        return nullptr;
    }

    winrt::Windows::Foundation::IInspectable SettingsWindow::ContentFor(vitalis::ipc::SettingsPage page)
    {
        switch (page)
        {
        case vitalis::ipc::SettingsPage::General: return general_;
        case vitalis::ipc::SettingsPage::Indicators: return indicators_;
        case vitalis::ipc::SettingsPage::Disks: return disks_;
        case vitalis::ipc::SettingsPage::Optional: return optional_;
        case vitalis::ipc::SettingsPage::About: return about_;
        }
        return nullptr;
    }

    vitalis::settings::IRefreshablePage* SettingsWindow::PageFor(vitalis::ipc::SettingsPage page)
    {
        switch (page)
        {
        case vitalis::ipc::SettingsPage::General: return winrt::get_self<implementation::GeneralPage>(general_);
        case vitalis::ipc::SettingsPage::Indicators: return winrt::get_self<implementation::IndicatorsPage>(indicators_);
        case vitalis::ipc::SettingsPage::Disks: return winrt::get_self<implementation::DisksPage>(disks_);
        case vitalis::ipc::SettingsPage::Optional: return winrt::get_self<implementation::OptionalPage>(optional_);
        case vitalis::ipc::SettingsPage::About: return winrt::get_self<implementation::AboutPage>(about_);
        }
        return nullptr;
    }

    LRESULT CALLBACK SettingsWindow::SubclassProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                                  UINT_PTR /*subclassId*/, DWORD_PTR refData)
    {
        // refData is the SettingsWindow object installed by the constructor; the subclass is removed before it is destroyed.
        return reinterpret_cast<SettingsWindow*>(refData)->HandleMessage(hwnd, message, wParam, lParam);
    }

    LRESULT SettingsWindow::HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        // A registration that failed gives 0, which must never match a real message. Registered messages are not
        // constants, so they are compared with if, not switch.
        const UINT capabilitiesChanged = vitalis::ipc::CapabilitiesChangedMessage();
        const UINT openSettings = vitalis::ipc::OpenSettingsMessage();
        if (capabilitiesChanged != 0 && message == capabilitiesChanged) {
            if (vitalis::settings::IRefreshablePage* page = PageFor(current_)) {
                page->OnCapabilitiesChanged();
            }
            return 0;
        }
        if (openSettings != 0 && message == openSettings) {
            // A second VitalisSettings.exe start passes the page index in wParam.
            if (const auto page = vitalis::ipc::SettingsPageFromIndex(wParam)) {
                SelectPage(*page);
            }
            return 0;
        }
        if (message == WM_GETMINMAXINFO) {
            // The minimum is scaled to the DPI of this window at this moment, and it is held inside the work area of the
            // window's monitor, so a small monitor never gets a window that cannot be fitted. Only ptMinTrackSize is set;
            // DefSubclassProc below keeps the system values of the other fields. Without a work area, the system minimum stays.
            MONITORINFO monitor{ sizeof(monitor) };
            if (auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
                info != nullptr && GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) {
                const RECT& work = monitor.rcWork;
                const vitalis::PixelSize minimum = vitalis::SettingsMinimumSize(
                    GetDpiForWindow(hwnd), vitalis::PixelSize{ work.right - work.left, work.bottom - work.top });
                info->ptMinTrackSize = POINT{ minimum.width, minimum.height };
            }
        }
        if (message == WM_ACTIVATE && LOWORD(wParam) != WA_INACTIVE) {
            // The shown page may need to read what changed while the window was in the background.
            if (vitalis::settings::IRefreshablePage* page = PageFor(current_)) {
                page->OnWindowActivated();
            }
        }
        if (message == WM_NCDESTROY) {
            // Nothing may reach this object after its window is gone, so the subclass is removed first.
            RemoveWindowSubclass(hwnd, &SettingsWindow::SubclassProc, kSubclassId);
            hwnd_ = nullptr;
        }
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }
}
