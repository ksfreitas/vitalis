// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "TrayMenuWindow.g.h"
#include "pch.h"

#include <functional>

namespace winrt::Vitalis::implementation
{
    // The texts of one show. They come from the string table of the process, so a language change applies on the next show.
    struct MenuLabels
    {
        winrt::hstring settings;
        winrt::hstring about;
        winrt::hstring quit;
        winrt::hstring title;
    };

    struct TrayMenuWindow : TrayMenuWindowT<TrayMenuWindow>
    {
        TrayMenuWindow();
        // Removes the foreground hook, if one is installed.
        ~TrayMenuWindow();

        // Implementation-only: called on the menu thread. onCommand receives the command id of the chosen item after the menu has hidden.
        void SetCommandHandler(std::function<void(UINT)> onCommand);
        // Implementation-only: anchor is in screen pixels. fromKeyboard moves focus to the first item.
        void ShowAt(POINT anchor, bool fromKeyboard, MenuLabels const& labels);

    private:
        // Sets the item texts, the automation names and the window title.
        void applyLabels(MenuLabels const& labels);
        // Sets the backdrop: acrylic, or the system page brush in high contrast. Remembers the state it applied.
        void applyBackdrop(bool highContrast);
        // Hides the menu and removes the foreground hook. Every path that hides the menu goes through it.
        void hideMenu();
        // Removes the foreground hook, if one is installed, and forgets the visible menu.
        void unhookForeground();
        // Callback of the foreground hook: hides the visible menu when the foreground window is not the menu.
        static void CALLBACK onForegroundChanged(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child, DWORD thread, DWORD time);

        HWND hwnd_{};
        std::function<void(UINT)> onCommand_;
        bool highContrast_ = false;
        // Set by ShowAt to the kind of invocation. The first show runs before the XAML tree is loaded, so a keyboard invocation
        // focuses the first row in the Loaded handler of the panel, which clears this flag.
        bool pendingKeyboardFocus_ = false;
        // Set while the menu is visible. Its ForceForeground fallback sends no deactivation, so the foreground hook dismisses it.
        HWINEVENTHOOK foregroundHook_{};
    };
}

namespace winrt::Vitalis::factory_implementation
{
    struct TrayMenuWindow : TrayMenuWindowT<TrayMenuWindow, implementation::TrayMenuWindow>
    {
    };
}
