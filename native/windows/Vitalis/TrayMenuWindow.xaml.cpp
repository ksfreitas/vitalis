// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "TrayMenuWindow.xaml.h"
#include "Host/LineIcon.h"
#include "Host/TrayMenuHost.h"
#include "Platform/ForegroundWindow.h"
#include "Platform/TrayMenuPlacement.h"
#include "Platform/TrayMenuRules.h"
#include "microsoft.ui.xaml.window.h"

#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <dwmapi.h>
#include <shellscalingapi.h>

#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

// The CppWinRT generated file of the runtime class: its activation factory is defined there.
#if __has_include("TrayMenuWindow.g.cpp")
#include "TrayMenuWindow.g.cpp"
#endif

namespace winrt::Vitalis::implementation
{
    namespace {
        // The DWM enums are referenced by value: the SDK headers gate them behind newer NTDDI versions.
        constexpr DWORD kDwmwaWindowCornerPreference = 33;
        constexpr DWORD kDwmwcpRound = 2;
        constexpr DWORD kDwmwaBorderColor = 34;
        constexpr DWORD kDwmwaColorNone = 0xFFFFFFFE;

        // The system theme decides the frame color.
        bool isDarkTheme()
        {
            try {
                winrt::Windows::UI::ViewManagement::UISettings settings;
                const auto background = settings.GetColorValue(winrt::Windows::UI::ViewManagement::UIColorType::Background);
                const double luminance = 0.299 * background.R + 0.587 * background.G + 0.114 * background.B;
                return luminance < 128.0;
            }
            catch (const winrt::hresult_error&) {
                return true;
            }
        }

        // High contrast replaces the transparent backdrop and the frame color with system colors.
        bool isHighContrast()
        {
            try {
                return winrt::Windows::UI::ViewManagement::AccessibilitySettings{}.HighContrast();
            }
            catch (const winrt::hresult_error&) {
                return false;
            }
        }

        void applyBorderColor(HWND hwnd)
        {
            COLORREF color = isDarkTheme() ? RGB(58, 58, 58) : RGB(200, 200, 200);
            // DWM takes a COLORREF, not a theme resource, so high contrast uses the system frame color.
            if (isHighContrast()) {
                color = GetSysColor(COLOR_WINDOWFRAME);
            }
            // Fall back to no border when the attribute is rejected, rather than keep the bright default.
            if (FAILED(DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &color, sizeof(color)))) {
                DWORD none = kDwmwaColorNone;
                DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &none, sizeof(none));
            }
        }

        // The DPI of a monitor as this process sees it (per-monitor v2). 96 when the query fails.
        UINT monitorDpi(HMONITOR monitor)
        {
            UINT dpiX = 0;
            UINT dpiY = 0;
            if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0) {
                return 96;
            }
            return dpiX;
        }

        vitalis::TrayMenuRect toMenuRect(const RECT& rect)
        {
            return vitalis::TrayMenuRect{ rect.left, rect.top, rect.right, rect.bottom };
        }

        // The menu that the foreground hook dismisses. Set while the hook is installed, cleared when it is removed.
        TrayMenuWindow* visibleMenu = nullptr;
    }

    TrayMenuWindow::TrayMenuWindow()
    {
        InitializeComponent();

        // Line icons of the three rows, drawn by the shared helper in Host/LineIcon.h.
        SettingsItemIcon().Child(vitalis::host::MakeLineIcon(L"gear", 16, 1.5));
        AboutItemIcon().Child(vitalis::host::MakeLineIcon(L"info", 16, 1.5));
        QuitItemIcon().Child(vitalis::host::MakeLineIcon(L"power", 16, 1.5));

        // Unpackaged WinUI gives the window its HWND only through IWindowNative.
        Microsoft::UI::Xaml::Window window = *this;
        window.as<::IWindowNative>()->get_WindowHandle(&hwnd_);

        auto appWindow = AppWindow();

        // The context-menu presenter owns the frame, with no title bar.
        auto presenter = Microsoft::UI::Windowing::OverlappedPresenter::CreateForContextMenu();
        presenter.IsAlwaysOnTop(true);
        appWindow.SetPresenter(presenter);

        // The menu is not a window to switch to, and it has no taskbar button.
        appWindow.IsShownInSwitchers(false);

        // Alt+F4 must not destroy the window, because the next show needs it: the close is cancelled and the menu hides.
        appWindow.Closing([this](auto const&, Microsoft::UI::Windowing::AppWindowClosingEventArgs const& args)
            {
                args.Cancel(true);
                hideMenu();
            });

        applyBackdrop(isHighContrast());

        // Round corners on Windows 11. Earlier builds ignore the attribute, so a failure is not actionable.
        DWORD corner = kDwmwcpRound;
        DwmSetWindowAttribute(hwnd_, kDwmwaWindowCornerPreference, &corner, sizeof(corner));

        SettingsItem().Click([this](auto const&, auto const&)
            {
                // Hidden first, so the action never runs while the menu is still on screen.
                hideMenu();
                if (onCommand_) {
                    onCommand_(vitalis::host::kTrayMenuCommandSettings);
                }
            });

        AboutItem().Click([this](auto const&, auto const&)
            {
                hideMenu();
                if (onCommand_) {
                    onCommand_(vitalis::host::kTrayMenuCommandAbout);
                }
            });

        QuitItem().Click([this](auto const&, auto const&)
            {
                hideMenu();
                if (onCommand_) {
                    onCommand_(vitalis::host::kTrayMenuCommandQuit);
                }
            });

        // A mouse open leaves no row focused: the panel takes the focus, so that Enter runs nothing. The panel is a tab stop
        // only while it holds the focus.
        MenuPanel().UseSystemFocusVisuals(false);
        MenuPanel().LostFocus([this](auto const&, Microsoft::UI::Xaml::RoutedEventArgs const& args)
            {
                if (args.OriginalSource() == MenuPanel()) {
                    MenuPanel().IsTabStop(false);
                }
            });

        // Up, Down, Home and End move between the rows in visual order; Tab is handled by the focus engine.
        MenuPanel().KeyDown([this](auto const&, Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& args)
            {
                vitalis::TrayMenuKey move{};
                switch (args.Key()) {
                case winrt::Windows::System::VirtualKey::Up:
                    move = vitalis::TrayMenuKey::Up;
                    break;
                case winrt::Windows::System::VirtualKey::Down:
                    move = vitalis::TrayMenuKey::Down;
                    break;
                case winrt::Windows::System::VirtualKey::Home:
                    move = vitalis::TrayMenuKey::Home;
                    break;
                case winrt::Windows::System::VirtualKey::End:
                    move = vitalis::TrayMenuKey::End;
                    break;
                default:
                    return;
                }
                const std::array<Microsoft::UI::Xaml::Controls::Button, 3> rows{ SettingsItem(), AboutItem(), QuitItem() };
                std::optional<std::size_t> focused;
                const auto source = args.OriginalSource().try_as<Microsoft::UI::Xaml::Controls::Button>();
                for (size_t i = 0; i < rows.size(); ++i) {
                    if (source && source == rows[i]) {
                        focused = i;
                        break;
                    }
                }
                const std::size_t target = vitalis::TrayMenuRowAfterKey(move, focused, rows.size());
                static_cast<void>(rows[target].Focus(Microsoft::UI::Xaml::FocusState::Keyboard));
                args.Handled(true);
            });

        // The first show runs before the XAML tree is loaded, so Focus in ShowAt does nothing then. The first row is focused here.
        MenuPanel().Loaded([this](auto const&, auto const&)
            {
                if (!pendingKeyboardFocus_) {
                    return;
                }
                pendingKeyboardFocus_ = false;
                static_cast<void>(SettingsItem().Focus(Microsoft::UI::Xaml::FocusState::Keyboard));
            });

        // Escape is an accelerator on the root, so it closes the menu wherever focus is inside it.
        Microsoft::UI::Xaml::Input::KeyboardAccelerator escape;
        escape.Key(winrt::Windows::System::VirtualKey::Escape);
        escape.Invoked([this](auto const&, Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args)
            {
                hideMenu();
                args.Handled(true);
            });
        MenuPanel().KeyboardAccelerators().Append(escape);

        // Light dismiss: hide as soon as another window takes activation.
        Activated([this](winrt::Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::WindowActivatedEventArgs const& args)
            {
                if (args.WindowActivationState() == Microsoft::UI::Xaml::WindowActivationState::Deactivated)
                {
                    hideMenu();
                }
            });
    }

    TrayMenuWindow::~TrayMenuWindow()
    {
        // The hook must not outlive the window it dismisses.
        unhookForeground();
    }

    void TrayMenuWindow::hideMenu()
    {
        unhookForeground();
        AppWindow().Hide();
    }

    void TrayMenuWindow::unhookForeground()
    {
        if (foregroundHook_ != nullptr) {
            UnhookWinEvent(foregroundHook_);
            foregroundHook_ = nullptr;
        }
        if (visibleMenu == this) {
            visibleMenu = nullptr;
        }
    }

    void CALLBACK TrayMenuWindow::onForegroundChanged(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD)
    {
        // Another window took the foreground, so the menu dismisses as it does on a deactivation.
        if (visibleMenu != nullptr && hwnd != visibleMenu->hwnd_) {
            visibleMenu->hideMenu();
        }
    }

    void TrayMenuWindow::SetCommandHandler(std::function<void(UINT)> onCommand)
    {
        onCommand_ = std::move(onCommand);
    }

    void TrayMenuWindow::applyLabels(MenuLabels const& labels)
    {
        SettingsText().Text(labels.settings);
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(SettingsItem(), labels.settings);

        AboutText().Text(labels.about);
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(AboutItem(), labels.about);

        QuitText().Text(labels.quit);
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(QuitItem(), labels.quit);

        AppWindow().Title(labels.title);
    }

    void TrayMenuWindow::applyBackdrop(bool highContrast)
    {
        highContrast_ = highContrast;
        if (highContrast) {
            SystemBackdrop(nullptr);
            // try_as: a missing resource leaves the default background rather than throwing.
            if (auto brush = Microsoft::UI::Xaml::Application::Current().Resources()
                .Lookup(winrt::box_value(winrt::hstring{ L"ApplicationPageBackgroundThemeBrush" }))
                .try_as<Microsoft::UI::Xaml::Media::Brush>()) {
                MenuPanel().Background(brush);
            }
        }
        else {
            // Clears the page brush that high contrast may have set, so the acrylic shows through the panel.
            MenuPanel().Background(nullptr);
            SystemBackdrop(Microsoft::UI::Xaml::Media::DesktopAcrylicBackdrop{});
        }
    }

    void TrayMenuWindow::ShowAt(POINT anchor, bool fromKeyboard, MenuLabels const& labels)
    {
        // The labels are applied on each show, so a language change applies without a restart.
        applyLabels(labels);

        // The theme and the high contrast setting can change between two shows: both are read again here.
        const bool highContrast = isHighContrast();
        if (highContrast != highContrast_) {
            applyBackdrop(highContrast);
        }
        applyBorderColor(hwnd_);

        // The menu takes the size of its content. DesiredSize is in DIP, so the pixel size follows the DPI of the monitor under the
        // anchor, which can differ from the monitor the window was on before.
        const float unbounded = std::numeric_limits<float>::infinity();
        MenuPanel().Measure(winrt::Windows::Foundation::Size{ unbounded, unbounded });
        const auto desired = MenuPanel().DesiredSize();

        const HMONITOR monitor = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{ sizeof(info) };
        if (!GetMonitorInfoW(monitor, &info)) {
            winrt::throw_last_error();
        }
        const UINT dpi = monitorDpi(monitor);
        const double scale = dpi / 96.0;
        const vitalis::TrayMenuSize size{
            static_cast<int>(std::lround(desired.Width * scale)),
            static_cast<int>(std::lround(desired.Height * scale)),
        };
        const vitalis::TrayMenuRect placed = vitalis::PlaceTrayMenu(size, anchor.x, anchor.y,
            toMenuRect(info.rcMonitor), toMenuRect(info.rcWork), dpi);

        auto appWindow = AppWindow();
        appWindow.MoveAndResize(winrt::Windows::Graphics::RectInt32{
            placed.left, placed.top, placed.right - placed.left, placed.bottom - placed.top });
        appWindow.Show();
        Activate();

        // Without foreground activation the menu does not dismiss on outside clicks.
        SetForegroundWindow(hwnd_);
        // Windows refuses SetForegroundWindow when another process owns the foreground; the fallback shares its input queue.
        if (GetForegroundWindow() != hwnd_) {
            vitalis::ForceForeground(hwnd_);
        }

        // Being always on top is not enough on the first show: another topmost window (for example a picture-in-picture video
        // in the corner) can stay above the menu. Each show raises the menu to the top of the topmost windows.
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

        // A keyboard invocation focuses the first row. A mouse invocation focuses the panel, so that no row keeps the focus of the
        // last use and Enter runs nothing. The flag keeps the keyboard request for the Loaded handler when the tree is not loaded yet.
        pendingKeyboardFocus_ = fromKeyboard;
        if (fromKeyboard) {
            static_cast<void>(SettingsItem().Focus(Microsoft::UI::Xaml::FocusState::Keyboard));
        }
        else {
            // The window is reused, so a row can still hold the focus of the last use.
            MenuPanel().IsTabStop(true);
            static_cast<void>(MenuPanel().Focus(Microsoft::UI::Xaml::FocusState::Programmatic));
        }

        // Dismissal on a foreground change, for the case where no deactivation arrives. Installed after the foreground
        // handling, so the menu's own activation is not taken for another window. At most one hook exists at a time.
        if (foregroundHook_ == nullptr) {
            foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                onForegroundChanged, 0, 0, WINEVENT_OUTOFCONTEXT);
            if (foregroundHook_ != nullptr) {
                visibleMenu = this;
            }
        }
    }
}
