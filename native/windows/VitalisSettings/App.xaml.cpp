#include "pch.h"

#include "App.xaml.h"
#include "GalleryWindow.h"
#include "RenderPageMode.h"
#include "SettingsWindow.xaml.h"

namespace winrt::VitalisSettings::implementation
{
    App::App(vitalis::ipc::SettingsPage page) : page_{ page }
    {
        InitializeComponent();
    }

    void App::OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&)
    {
        // --render-page renders one page to a PNG and leaves, with no window on screen (RenderPageMode.h).
        if (vitalis::settings::render::RenderPageActive())
        {
            vitalis::settings::render::StartRenderPage();
            return;
        }

        // --gallery opens the developer gallery of the settings controls instead of the settings window (GalleryWindow.h).
        if (vitalis::settings::ui::GalleryRequested())
        {
            vitalis::settings::ui::OpenGalleryWindow();
            return;
        }

        window_ = winrt::make<winrt::VitalisSettings::implementation::SettingsWindow>();
        auto* window = winrt::get_self<winrt::VitalisSettings::implementation::SettingsWindow>(window_);
        window->SetPage(page_);
        window->PlaceOnTrayMonitor();

        // Closing the window leaves the message loop, so wWinMain returns 0 and the process exits with code 0.
        // The Closed event fires while the window is being torn down, so both steps are queued on the dispatcher:
        // first the window and its pages are released while the XAML framework still runs, then the loop is left.
        // Releasing the pages during framework shutdown crashes Microsoft.UI.Xaml.dll (as TelaViva's settings window
        // also releases its window on the queue).
        const auto dispatcher = Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
        window_.Closed([this, dispatcher](auto const&, auto const&)
            {
                dispatcher.TryEnqueue([this]
                    {
                        window_ = nullptr;
                    });
                dispatcher.TryEnqueue([]
                    {
                        Microsoft::UI::Xaml::Application::Current().Exit();
                    });
            });
        window_.Activate();
    }
}
