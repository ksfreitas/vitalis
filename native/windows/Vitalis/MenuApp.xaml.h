// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "MenuApp.xaml.g.h"
#include "pch.h"
#include "Host/TrayMenuRuntime.h"
#include "TrayMenuWindow.xaml.h"

#include <winrt/Vitalis.h>

#include <memory>

namespace winrt::Vitalis::implementation
{
    // The application of the tray menu thread. It owns the menu window: the framework keeps only a weak reference to it.
    struct App : AppT<App>
    {
        explicit App(std::shared_ptr<::vitalis::host::TrayMenuRuntime> runtime);

        void OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&);

    private:
        // Shows the menu for one request. Runs on the menu thread and reports the result to the main thread.
        void showRequest(const ::vitalis::host::TrayMenuRequest& request);

        std::shared_ptr<::vitalis::host::TrayMenuRuntime> runtime_;
        winrt::Vitalis::TrayMenuWindow window_{ nullptr };
        // The first open is reported as such in the log.
        bool shownBefore_ = false;
    };
}
