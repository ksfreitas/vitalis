// Settings window of VitalisSettings.exe: Mica backdrop, a NavigationView with one item per page, and the five
// pages as its content. The window is resizable and maximizable, with a minimum size, and is placed on the monitor of
// the tray icon (the cursor's monitor).
#pragma once
#include "SettingsWindow.g.h"
#include "pch.h"
#include <winrt/VitalisSettings.h>

#include "IRefreshablePage.h"
#include "Platform/SettingsIpc.h"

namespace winrt::VitalisSettings::implementation
{
    struct SettingsWindow : SettingsWindowT<SettingsWindow>
    {
        SettingsWindow();

        // Implementation-only: the page to show, from --page or a second start. Call before Activate.
        void SetPage(vitalis::ipc::SettingsPage page);

        // Implementation-only: sizes the window at its default size (Platform/WindowSizing.h), clamped to the work area,
        // and centers it on the work area of the monitor under the cursor. Call before Activate.
        void PlaceOnTrayMonitor();

    private:
        // Switches the navigation to icons only (LeftCompact) below kNavCompactBelowDip (Platform/SettingsLayout.h). Called on
        // each size change of the window; it sets the pane mode only when the mode changes.
        void ApplyNavigationWidth(int widthDip);
        void SelectPage(vitalis::ipc::SettingsPage page);
        winrt::Microsoft::UI::Xaml::Controls::NavigationViewItem ItemFor(vitalis::ipc::SettingsPage page);
        winrt::Windows::Foundation::IInspectable ContentFor(vitalis::ipc::SettingsPage page);
        vitalis::settings::IRefreshablePage* PageFor(vitalis::ipc::SettingsPage page);

        // Subclass procedure installed by the constructor (SetWindowSubclass). It handles the two registered messages and
        // the minimum size (WM_GETMINMAXINFO), and passes everything else on through DefSubclassProc.
        static LRESULT CALLBACK SubclassProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId,
                                             DWORD_PTR refData);
        LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

        winrt::VitalisSettings::GeneralPage general_{ nullptr };
        winrt::VitalisSettings::IndicatorsPage indicators_{ nullptr };
        winrt::VitalisSettings::DisksPage disks_{ nullptr };
        winrt::VitalisSettings::OptionalPage optional_{ nullptr };
        winrt::VitalisSettings::AboutPage about_{ nullptr };

        // The page that is shown. Vitalis.CapabilitiesChanged goes to this page.
        vitalis::ipc::SettingsPage current_ = vitalis::ipc::SettingsPage::General;
        HWND hwnd_ = nullptr;
        // True while the navigation shows only its icons (LeftCompact); the pane starts open, as Left.
        bool compactNav_ = false;
    };
}

namespace winrt::VitalisSettings::factory_implementation
{
    struct SettingsWindow : SettingsWindowT<SettingsWindow, implementation::SettingsWindow>
    {
    };
}
