#pragma once
// State shared by the main thread (TrayMenuHost) and the menu thread (MenuApp). Only TrayMenuHost.cpp and MenuApp (MenuApp.xaml.h
// and MenuApp.xaml.cpp) include it: the main thread touches the XAML dispatcher through it, and never any other WinRT object.

#include "pch.h"
#include "Host/TrayMenuHost.h"

#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>

namespace vitalis::host {

// Messages that the menu thread posts to the notify window of TrayMenuHost; the main thread handles them in NotifyProc.
inline constexpr UINT kTrayMenuMessageCommand = WM_APP + 0x40;  // wParam: the command id of the chosen item
inline constexpr UINT kTrayMenuMessageShown = WM_APP + 0x41;    // wParam: milliseconds from Show, lParam: 1 on the first open
inline constexpr UINT kTrayMenuMessageFailed = WM_APP + 0x42;   // wParam: HRESULT, lParam: the stage that failed, as below

// The lParam of kTrayMenuMessageFailed: the stage that failed.
inline constexpr LPARAM kTrayMenuStageStart = 0;      // the runtime or the application did not start
inline constexpr LPARAM kTrayMenuStageShow = 1;       // one request could not be shown
inline constexpr LPARAM kTrayMenuStageException = 2;  // a XAML exception that no handler took
inline constexpr LPARAM kTrayMenuStageWindow = 3;     // the menu window could not be created

// One Show call: where to show the menu, its texts, and the time of the call (the measure of "shown in N ms").
struct TrayMenuRequest {
    POINT anchor{};
    bool fromKeyboard = false;
    TrayMenuTexts texts;
    std::chrono::steady_clock::time_point requested;
};

// The state of one menu. The mutex guards the fields marked as guarded; show and stop are used on the menu thread only.
struct TrayMenuRuntime {
    std::mutex mutex;
    // Guarded. The queue of the menu thread; null until the menu thread has started its application.
    winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher{ nullptr };
    // Guarded. A request made before the dispatcher existed; the menu takes it when it starts.
    std::optional<TrayMenuRequest> pending;
    // Guarded. Set when the TrayMenuHost destructor begins: a menu that starts later leaves at once.
    bool stopping = false;
    // Guarded. Set by the menu thread when it has left the application, or when it never started.
    bool threadEnded = false;
    std::condition_variable ended;
    // Guarded. The notify window on the main thread; posting does nothing when it is null.
    HWND notify = nullptr;
    // Menu thread only. Shows a request; set by MenuApp::OnLaunched and cleared when the thread ends.
    std::function<void(const TrayMenuRequest&)> show;
    // Menu thread only. Releases the window and leaves the XAML message loop; set by MenuApp::OnLaunched.
    std::function<void()> stop;
};

// Posts a message to the notify window of the main thread. Does nothing when the window is gone. Callable from any thread.
void PostToTrayMenuHost(TrayMenuRuntime& runtime, UINT message, WPARAM wParam, LPARAM lParam);

}  // namespace vitalis::host
