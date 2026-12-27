// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "MenuApp.xaml.h"
#include "Host/TrayMenuRuntime.h"
#include "TrayMenuWindow.xaml.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

namespace winrt::Vitalis::implementation
{
    App::App(std::shared_ptr<::vitalis::host::TrayMenuRuntime> runtime)
        : runtime_(std::move(runtime))
    {
        InitializeComponent();
    }

    void App::OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&)
    {
        // The menu is hidden until a request, so the thread starts with no window on screen. Explicit shutdown keeps the message
        // loop running; the main thread ends it through the stop callback.
        DispatcherShutdownMode(Microsoft::UI::Xaml::DispatcherShutdownMode::OnExplicitShutdown);

        // An exception that no handler takes is reported to the main thread and handled, so the resident app keeps running.
        UnhandledException([runtime = runtime_](auto const&, Microsoft::UI::Xaml::UnhandledExceptionEventArgs const& args)
            {
                ::vitalis::host::PostToTrayMenuHost(*runtime, ::vitalis::host::kTrayMenuMessageFailed,
                    static_cast<WPARAM>(static_cast<std::uint32_t>(args.Exception())), ::vitalis::host::kTrayMenuStageException);
                args.Handled(true);
            });

        // The dispatcher is published under the lock, together with the request that waited for it, so that no request is lost
        // and none is posted before the dispatcher can run it. A destructor that has begun makes the menu leave at once.
        bool stop = false;
        std::optional<::vitalis::host::TrayMenuRequest> pending;
        {
            std::lock_guard lock(runtime_->mutex);
            if (runtime_->stopping) {
                stop = true;
            }
            else {
                runtime_->dispatcher = Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
                runtime_->show = [this](const ::vitalis::host::TrayMenuRequest& request) { showRequest(request); };
                runtime_->stop = [this] {
                    window_ = nullptr;
                    Microsoft::UI::Xaml::Application::Current().Exit();
                };
                pending = std::move(runtime_->pending);
                runtime_->pending.reset();
            }
        }
        if (stop) {
            Microsoft::UI::Xaml::Application::Current().Exit();
            return;
        }

        // Without a window the menu thread is of no use: the main thread is told, and it shows the system menu.
        try {
            window_ = winrt::make<winrt::Vitalis::implementation::TrayMenuWindow>();
            auto* window = winrt::get_self<winrt::Vitalis::implementation::TrayMenuWindow>(window_);
            window->SetCommandHandler([runtime = runtime_](UINT command)
                {
                    ::vitalis::host::PostToTrayMenuHost(*runtime, ::vitalis::host::kTrayMenuMessageCommand, command, 0);
                });
        }
        catch (const winrt::hresult_error& error) {
            window_ = nullptr;
            ::vitalis::host::PostToTrayMenuHost(*runtime_, ::vitalis::host::kTrayMenuMessageFailed,
                static_cast<WPARAM>(static_cast<std::uint32_t>(error.code())), ::vitalis::host::kTrayMenuStageWindow);
            Microsoft::UI::Xaml::Application::Current().Exit();
            return;
        }
        catch (...) {
            window_ = nullptr;
            ::vitalis::host::PostToTrayMenuHost(*runtime_, ::vitalis::host::kTrayMenuMessageFailed,
                static_cast<WPARAM>(static_cast<std::uint32_t>(E_FAIL)), ::vitalis::host::kTrayMenuStageWindow);
            Microsoft::UI::Xaml::Application::Current().Exit();
            return;
        }

        if (pending) {
            showRequest(*pending);
        }
    }

    void App::showRequest(const ::vitalis::host::TrayMenuRequest& request)
    {
        if (!window_) {
            return;
        }
        try {
            MenuLabels labels{
                winrt::hstring{ request.texts.settings },
                winrt::hstring{ request.texts.about },
                winrt::hstring{ request.texts.quit },
                winrt::hstring{ request.texts.title },
            };
            auto* window = winrt::get_self<winrt::Vitalis::implementation::TrayMenuWindow>(window_);
            window->ShowAt(request.anchor, request.fromKeyboard, labels);
        }
        catch (const winrt::hresult_error& error) {
            ::vitalis::host::PostToTrayMenuHost(*runtime_, ::vitalis::host::kTrayMenuMessageFailed,
                static_cast<WPARAM>(static_cast<std::uint32_t>(error.code())), ::vitalis::host::kTrayMenuStageShow);
            return;
        }
        catch (...) {
            ::vitalis::host::PostToTrayMenuHost(*runtime_, ::vitalis::host::kTrayMenuMessageFailed,
                static_cast<WPARAM>(static_cast<std::uint32_t>(E_FAIL)), ::vitalis::host::kTrayMenuStageShow);
            return;
        }

        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - request.requested).count();
        const bool first = !shownBefore_;
        shownBefore_ = true;
        ::vitalis::host::PostToTrayMenuHost(*runtime_, ::vitalis::host::kTrayMenuMessageShown,
            static_cast<WPARAM>(elapsed), first ? 1 : 0);
    }
}
