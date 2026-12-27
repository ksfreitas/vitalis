#pragma once
// The tray context menu of Vitalis.exe (ADR 0008, amendment): a WinUI 3 window that runs on a thread of its own. This header
// holds no WinRT type, so TrayHost includes it without the XAML headers. Nothing XAML exists until the first Show.

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

namespace vitalis {
class Log;
}

namespace vitalis::host {

// The command ids that the menu reports through onCommand: the items of TrayMenuWindow.xaml.
inline constexpr UINT kTrayMenuCommandSettings = 1;
inline constexpr UINT kTrayMenuCommandAbout = 2;
inline constexpr UINT kTrayMenuCommandQuit = 3;

// The texts of one show, from the string table of the process.
struct TrayMenuTexts {
    std::wstring settings;
    std::wstring about;
    std::wstring quit;
    std::wstring title;
};

class TrayMenuHost {
public:
    // onCommand runs on the calling thread (the main thread) when an item is chosen, after the menu has hidden. log, when given,
    // receives one line per show, per failure and per refused request.
    explicit TrayMenuHost(std::function<void(UINT)> onCommand, Log* log = nullptr);
    // Ends the menu thread, waiting at most 2 s, and destroys the notify window. Call on the main thread.
    ~TrayMenuHost();

    TrayMenuHost(const TrayMenuHost&) = delete;
    TrayMenuHost& operator=(const TrayMenuHost&) = delete;

    // Shows the menu at anchor (screen pixels). With fromKeyboard the focus goes to the first item. The first call starts the
    // menu thread; a call while the menu is still starting replaces the request that waits for it. When the XAML menu cannot be
    // shown, a system menu with the same items is shown on the calling thread, and Show returns after it closes. Otherwise Show
    // returns at once.
    void Show(POINT anchor, bool fromKeyboard, const TrayMenuTexts& texts);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace vitalis::host
