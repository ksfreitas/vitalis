// Application object of VitalisSettings.exe. It opens one settings window and exits when that window closes.
#pragma once
#include "App.xaml.g.h"
#include "pch.h"
#include <winrt/VitalisSettings.h>

#include "Platform/SettingsIpc.h"

namespace winrt::VitalisSettings::implementation
{
    struct App : AppT<App>
    {
        // The page comes from the --page option, which wWinMain parses before XAML starts.
        explicit App(vitalis::ipc::SettingsPage page);

        void OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&);

    private:
        vitalis::ipc::SettingsPage page_;
        // The window is held here, because the framework keeps only a weak reference to it.
        winrt::VitalisSettings::SettingsWindow window_{ nullptr };
    };
}
