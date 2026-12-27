// The tray context menu of Vitalis.exe (ADR 0008, amendment). The main thread keeps the message loop and the notify window;
// the menu thread runs the XAML application. Nothing XAML exists until the first Show, which starts the thread.
#include "pch.h"
#include "Host/TrayMenuHost.h"
#include "Host/TrayMenuRuntime.h"
#include "MenuApp.xaml.h"

#include "Platform/Log.h"
#include "Platform/TrayMenuRules.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

namespace vitalis::host {

namespace {

constexpr wchar_t kNotifyClassName[] = L"Vitalis.TrayMenuHost";

// How long the destructor waits for the menu thread to leave the XAML application before it detaches the thread.
constexpr std::chrono::milliseconds kStopGrace{2000};

// Writes one line when a log is given. Log::log never throws.
void Write(Log* log, LogLevel level, const std::string& line)
{
    if (log != nullptr) {
        log->log(level, line);
    }
}

std::string HResultText(std::uint32_t code)
{
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08X", static_cast<unsigned>(code));
    return text;
}

// The notify window of the main thread. lpCreateParams is the handler of the messages, kept in GWLP_USERDATA.
LRESULT CALLBACK NotifyProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return DefWindowProcW(window, message, wParam, lParam);
    }
    if (message == kTrayMenuMessageCommand || message == kTrayMenuMessageShown || message == kTrayMenuMessageFailed) {
        auto* handler = reinterpret_cast<std::function<void(UINT, WPARAM, LPARAM)>*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (handler != nullptr && *handler) {
            (*handler)(message, wParam, lParam);
        }
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

// The stage named by the lParam of kTrayMenuMessageFailed.
const char* FailureStage(LPARAM stage)
{
    switch (stage) {
    case kTrayMenuStageStart:
        return "failed to start ";
    case kTrayMenuStageShow:
        return "failed to show ";
    case kTrayMenuStageWindow:
        return "failed to create the window ";
    default:
        return "XAML exception ";
    }
}

// The menu thread: runs the XAML application until the main thread asks it to exit, or until it fails. It never throws.
void RunMenuThread(std::shared_ptr<TrayMenuRuntime> runtime)
{
    try {
        // The Windows App SDK runtime is loaded here, on the first open of the menu, and not at process start: the
        // auto-initializer that would do it is off (Vitalis.vcxproj). It stays loaded until the process exits.
        if (LoadLibraryExW(L"Microsoft.WindowsAppRuntime.dll", nullptr, 0) == nullptr) {
            const DWORD lastError = GetLastError();
            PostToTrayMenuHost(*runtime, kTrayMenuMessageFailed,
                               static_cast<WPARAM>(static_cast<std::uint32_t>(HRESULT_FROM_WIN32(lastError))), kTrayMenuStageStart);
        }
        else {
            winrt::init_apartment(winrt::apartment_type::single_threaded);
            winrt::Microsoft::UI::Xaml::Application::Start([runtime](auto&&) {
                winrt::make<winrt::Vitalis::implementation::App>(runtime);
            });
        }
    }
    catch (const winrt::hresult_error& error) {
        PostToTrayMenuHost(*runtime, kTrayMenuMessageFailed, static_cast<WPARAM>(static_cast<std::uint32_t>(error.code())),
                           kTrayMenuStageStart);
    }
    catch (...) {
        PostToTrayMenuHost(*runtime, kTrayMenuMessageFailed, static_cast<WPARAM>(static_cast<std::uint32_t>(E_FAIL)),
                           kTrayMenuStageStart);
    }
    {
        std::lock_guard lock(runtime->mutex);
        runtime->dispatcher = nullptr;
        runtime->threadEnded = true;
    }
    // The menu-thread callbacks are cleared on the thread that set them.
    runtime->show = nullptr;
    runtime->stop = nullptr;
    runtime->ended.notify_all();
}

// The menu of the system, on the main thread, with the same three items. It is the way to Settings, About and Quit when the
// XAML menu cannot be shown (ADR 0008, amendment). The chosen command is posted to owner, as the XAML menu posts it.
void ShowSystemMenu(HWND owner, const TrayMenuRequest& request, Log* log)
{
    const HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        Write(log, LogLevel::Error, "tray menu: the system menu could not be created");
        return;
    }
    AppendMenuW(menu, MF_STRING, kTrayMenuCommandSettings, request.texts.settings.c_str());
    AppendMenuW(menu, MF_STRING, kTrayMenuCommandAbout, request.texts.about.c_str());
    AppendMenuW(menu, MF_STRING, kTrayMenuCommandQuit, request.texts.quit.c_str());
    Write(log, LogLevel::Notice, "tray menu: shown as a system menu");
    // The owner takes the foreground, so that a click outside closes the menu. The null message after it lets the next
    // click work.
    SetForegroundWindow(owner);
    const BOOL command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, request.anchor.x, request.anchor.y,
                                          owner, nullptr);
    PostMessageW(owner, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (command != 0) {
        PostMessageW(owner, kTrayMenuMessageCommand, static_cast<WPARAM>(command), 0);
    }
}

}  // namespace

void PostToTrayMenuHost(TrayMenuRuntime& runtime, UINT message, WPARAM wParam, LPARAM lParam)
{
    std::lock_guard lock(runtime.mutex);
    if (runtime.notify != nullptr) {
        PostMessageW(runtime.notify, message, wParam, lParam);
    }
}

struct TrayMenuHost::Impl {
    Impl(std::function<void(UINT)> handler, Log* logger)
        : onCommand(std::move(handler)), log(logger)
    {
    }

    std::function<void(UINT)> onCommand;
    Log* log;
    std::shared_ptr<TrayMenuRuntime> runtime = std::make_shared<TrayMenuRuntime>();
    // The handler of the notify window's messages. It runs on the main thread, from the message loop.
    std::function<void(UINT, WPARAM, LPARAM)> onMessage;
    HWND notify = nullptr;
    std::thread thread;
    bool started = false;      // the menu thread exists
    bool unavailable = false;  // the XAML menu cannot be shown any more; every later show takes the system menu
    std::optional<TrayMenuRequest> unshown;  // the last request the XAML menu has not confirmed. Main thread only.
};

TrayMenuHost::TrayMenuHost(std::function<void(UINT)> onCommand, Log* log)
    : impl_(std::make_unique<Impl>(std::move(onCommand), log))
{
    Impl* impl = impl_.get();
    impl->onMessage = [impl](UINT message, WPARAM wParam, LPARAM lParam) {
        switch (message) {
        case kTrayMenuMessageCommand:
            try {
                if (impl->onCommand) {
                    impl->onCommand(static_cast<UINT>(wParam));
                }
            }
            catch (...) {
                Write(impl->log, LogLevel::Error, "tray menu: the command failed");
            }
            break;
        case kTrayMenuMessageShown: {
            const bool first = lParam == 1;
            Write(impl->log, LogLevel::Info,
                  std::string(first ? "tray menu: first open shown in " : "tray menu: shown in ") + std::to_string(wParam) + " ms");
            // The XAML menu has the request, so it is not shown again as a system menu.
            impl->unshown.reset();
            break;
        }
        case kTrayMenuMessageFailed: {
            Write(impl->log, LogLevel::Error,
                  std::string("tray menu: ") + FailureStage(lParam) + HResultText(static_cast<std::uint32_t>(wParam)));
            // Without the thread or the window the XAML menu cannot be shown any more.
            if (lParam == kTrayMenuStageStart || lParam == kTrayMenuStageWindow) {
                impl->unavailable = true;
            }
            // The request that the XAML menu did not confirm is shown as a system menu, unless a XAML exception lost it.
            if (lParam != kTrayMenuStageException && impl->unshown) {
                const TrayMenuRequest copy = *impl->unshown;
                impl->unshown.reset();
                ShowSystemMenu(impl->notify, copy, impl->log);
            }
            break;
        }
        default:
            break;
        }
    };

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = NotifyProc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = kNotifyClassName;
    // The class lives as long as the process, so a second TrayMenuHost reuses it.
    if (RegisterClassExW(&windowClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        Write(impl->log, LogLevel::Error, "tray menu: the message window class could not be registered");
        return;
    }
    // A hidden top-level window, not a message-only one: the system menu needs an owner that can take the foreground.
    impl->notify = CreateWindowExW(WS_EX_TOOLWINDOW, kNotifyClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                   GetModuleHandleW(nullptr), &impl->onMessage);
    if (impl->notify == nullptr) {
        Write(impl->log, LogLevel::Error, "tray menu: the message window could not be created");
        return;
    }
    std::lock_guard lock(impl->runtime->mutex);
    impl->runtime->notify = impl->notify;
}

TrayMenuHost::~TrayMenuHost()
{
    Impl& impl = *impl_;
    if (impl.started) {
        const std::shared_ptr<TrayMenuRuntime> runtime = impl.runtime;
        winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher{ nullptr };
        {
            std::lock_guard lock(runtime->mutex);
            runtime->stopping = true;
            runtime->pending.reset();
            dispatcher = runtime->dispatcher;
        }
        // The menu releases its window and leaves its message loop on its own thread. A menu that is still starting leaves
        // when it is published (MenuApp::OnLaunched sees stopping).
        if (dispatcher) {
            dispatcher.TryEnqueue([runtime] {
                if (runtime->stop) {
                    runtime->stop();
                }
            });
        }
        std::unique_lock lock(runtime->mutex);
        const bool ended = runtime->ended.wait_for(lock, kStopGrace, [&runtime] { return runtime->threadEnded; });
        lock.unlock();
        if (impl.thread.joinable()) {
            if (ended) {
                impl.thread.join();
            } else {
                // The thread is still starting or stuck: it keeps its own reference to the runtime and the process ends with it.
                impl.thread.detach();
            }
        }
    }
    {
        std::lock_guard lock(impl.runtime->mutex);
        impl.runtime->notify = nullptr;
    }
    if (impl.notify != nullptr) {
        DestroyWindow(impl.notify);
        impl.notify = nullptr;
    }
}

void TrayMenuHost::Show(POINT anchor, bool fromKeyboard, const TrayMenuTexts& texts)
{
    // The time of the call: the menu reports how long it took to show, measured from here.
    const auto requested = std::chrono::steady_clock::now();
    Impl& impl = *impl_;
    if (impl.notify == nullptr) {
        Write(impl.log, LogLevel::Error, "tray menu: not shown, the message window does not exist");
        return;
    }
    const TrayMenuRequest request{ anchor, fromKeyboard, texts, requested };
    if (!impl.unavailable && !impl.started) {
        try {
            impl.thread = std::thread(RunMenuThread, impl.runtime);
            impl.started = true;
        }
        catch (const std::system_error& error) {
            impl.unavailable = true;
            Write(impl.log, LogLevel::Error,
                  "tray menu: failed to start, the thread could not be created " + HResultText(static_cast<std::uint32_t>(error.code().value())));
        }
    }

    std::unique_lock lock(impl.runtime->mutex);
    if (impl.started && impl.runtime->threadEnded) {
        impl.unavailable = true;
    }
    const TrayMenuRoute route = TrayMenuShowRoute(impl.unavailable, static_cast<bool>(impl.runtime->dispatcher));
    if (route == TrayMenuRoute::Fallback) {
        lock.unlock();
        ShowSystemMenu(impl.notify, request, impl.log);
        return;
    }
    impl.unshown = request;
    if (route == TrayMenuRoute::Wait) {
        // The menu is still starting: the request waits for the dispatcher, and a later Show replaces it.
        impl.runtime->pending = request;
        return;
    }
    const winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher = impl.runtime->dispatcher;
    const std::shared_ptr<TrayMenuRuntime> runtime = impl.runtime;
    lock.unlock();

    const bool queued = dispatcher.TryEnqueue([runtime, request] {
        if (runtime->show) {
            runtime->show(request);
        }
    });
    if (!queued) {
        Write(impl.log, LogLevel::Error, "tray menu: not shown, the request could not be queued");
        // The XAML menu does not take the request, so the system menu shows it.
        impl.unshown.reset();
        ShowSystemMenu(impl.notify, request, impl.log);
    }
}

}  // namespace vitalis::host
