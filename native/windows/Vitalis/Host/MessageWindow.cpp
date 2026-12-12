#include "MessageWindow.h"

#include "Platform/ElevatedMode.h"
#include "Platform/ElevatedTask.h"
#include "Platform/SettingsIpc.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>

#include <wchar.h>

#include <stdexcept>

namespace vitalis::host {
namespace {

constexpr wchar_t kWindowClassName[] = L"Vitalis.Resident";
constexpr wchar_t kWindowTitle[] = L"Vitalis";
constexpr wchar_t kMutexName[] = L"Local\\Vitalis.Resident";
// SDDL of the mutex (ADR 0010): SYSTEM and Administrators full access; interactive users read and execute only.
constexpr wchar_t kMutexSecurityDescriptor[] = L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGX;;;IU)";

constexpr wchar_t kTaskbarCreatedName[] = L"TaskbarCreated";
// Registered by the taskbar widget (TaskbarHost): the appbar callback and the probe wake-up of the probe thread.
constexpr wchar_t kTaskbarAppBarName[] = L"Vitalis.TaskbarAppBar";
constexpr wchar_t kTaskbarProbeName[] = L"Vitalis.TaskbarProbe";

// WM_SETTINGCHANGE parameter names this window reacts to.
constexpr wchar_t kImmersiveColorSet[] = L"ImmersiveColorSet";
constexpr wchar_t kIntlSettings[] = L"intl";

// Ids of the tick timer and of the --exit-after timer, which exists only in diagnostic runs.
constexpr UINT_PTR kTickTimerId = 1;
constexpr UINT_PTR kExitTimerId = 2;

// Coalescing tolerance (Decision 4): 10% of the interval, at most 250 ms.
constexpr UINT kTickToleranceCapMs = 250;

ULONG TickToleranceFor(UINT intervalMs)
{
    const UINT tenth = intervalMs / 10;
    return static_cast<ULONG>(tenth < kTickToleranceCapMs ? tenth : kTickToleranceCapMs);
}

// A registered message id of 0 means registration failed; it must never match.
bool IsRegistered(UINT message, UINT registered)
{
    return registered != 0 && message == registered;
}

}  // namespace

// The settings messages are registered once, in Platform/SettingsIpc, so both processes share the ids.
UINT SettingsChangedMessage()
{
    return vitalis::ipc::SettingsChangedMessage();
}

UINT CapabilitiesChangedMessage()
{
    return vitalis::ipc::CapabilitiesChangedMessage();
}

UINT OpenSettingsMessage()
{
    return vitalis::ipc::OpenSettingsMessage();
}

UINT TaskbarCreatedMessage()
{
    static const UINT message = RegisterWindowMessageW(kTaskbarCreatedName);
    return message;
}

UINT TaskbarAppBarMessage()
{
    static const UINT message = RegisterWindowMessageW(kTaskbarAppBarName);
    return message;
}

UINT TaskbarProbeMessage()
{
    static const UINT message = RegisterWindowMessageW(kTaskbarProbeName);
    return message;
}

MessageWindow::MessageWindow(IMessageWindowDelegate& delegate)
    : delegate_(delegate)
{
    WNDCLASSEXW cls{};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = &MessageWindow::WindowProc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = kWindowClassName;
    if (RegisterClassExW(&cls) == 0) {
        throw std::runtime_error{ "RegisterClassExW failed for the resident window" };
    }

    // Hidden, and kept out of Alt+Tab and the taskbar by the tool-window style.
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, kWindowClassName, kWindowTitle, WS_OVERLAPPED,
        0, 0, 0, 0, nullptr, nullptr, cls.hInstance, this);
    if (hwnd_ == nullptr) {
        UnregisterClassW(kWindowClassName, cls.hInstance);
        throw std::runtime_error{ "CreateWindowExW failed for the resident window" };
    }
}

MessageWindow::~MessageWindow()
{
    if (hwnd_ != nullptr) {
        DestroyWindow(hwnd_);
    }
    UnregisterClassW(kWindowClassName, GetModuleHandleW(nullptr));
}

bool MessageWindow::StartTick(UINT intervalMs)
{
    if (hwnd_ == nullptr || intervalMs == 0) {
        return false;
    }
    // Setting the same id again replaces the running timer.
    return SetCoalescableTimer(hwnd_, kTickTimerId, intervalMs, nullptr, TickToleranceFor(intervalMs)) != 0;
}

void MessageWindow::StopTick()
{
    if (hwnd_ != nullptr) {
        KillTimer(hwnd_, kTickTimerId);
    }
}

bool MessageWindow::StartExitTimer(UINT delayMs)
{
    if (hwnd_ == nullptr) {
        return false;
    }
    // SetTimer repeats; the WM_TIMER handler kills it after the first call, so it fires once.
    return SetTimer(hwnd_, kExitTimerId, delayMs, nullptr) != 0;
}

void MessageWindow::StopExitTimer()
{
    if (hwnd_ != nullptr) {
        KillTimer(hwnd_, kExitTimerId);
    }
}

LRESULT CALLBACK MessageWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }

    auto* self = reinterpret_cast<MessageWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr) {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    const LRESULT result = self->Dispatch(hwnd, message, wParam, lParam);
    if (message == WM_NCDESTROY) {
        // Nothing may reach the object after its window is gone.
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    }
    return result;
}

LRESULT MessageWindow::Dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    try {
        if (message == kTrayCallbackMessage) {
            delegate_.OnTrayCallback(wParam, lParam);
            return 0;
        }
        if (message == WM_TIMER) {
            if (wParam == kTickTimerId) {
                delegate_.OnTick();
            } else if (wParam == kExitTimerId) {
                KillTimer(hwnd, kExitTimerId);
                delegate_.OnExitTimer();
            }
            return 0;
        }

        switch (message) {
        case WM_POWERBROADCAST:
        case WM_WTSSESSION_CHANGE:
            if (const auto result = delegate_.OnPowerOrSession(message, wParam, lParam)) {
                return *result;
            }
            break;
        case WM_DPICHANGED:
            if (lParam != 0) {
                delegate_.OnDpiChanged(static_cast<UINT>(LOWORD(wParam)),
                    *reinterpret_cast<const RECT*>(lParam));
            }
            return 0;
        case WM_SETTINGCHANGE: {
            const auto* name = reinterpret_cast<const wchar_t*>(lParam);
            if (name != nullptr && wcscmp(name, kImmersiveColorSet) == 0) {
                delegate_.OnThemeChanged();
            } else if (name != nullptr && wcscmp(name, kIntlSettings) == 0) {
                delegate_.OnLocaleChanged();
            }
            break;
        }
        case WM_DISPLAYCHANGE:
            delegate_.OnDisplayChanged();
            return 0;
        case WM_DWMCOLORIZATIONCOLORCHANGED:
            delegate_.OnDwmColorizationChanged();
            return 0;
        default:
            break;
        }

        // Registered messages are not constant, so they cannot be case labels.
        if (IsRegistered(message, TaskbarCreatedMessage())) {
            delegate_.OnTaskbarCreated();
            return 0;
        }
        if (IsRegistered(message, SettingsChangedMessage())) {
            delegate_.OnSettingsChanged();
            return 0;
        }
        if (IsRegistered(message, CapabilitiesChangedMessage())) {
            delegate_.OnCapabilitiesChanged();
            return 0;
        }
        if (IsRegistered(message, OpenSettingsMessage())) {
            delegate_.OnOpenSettings(wParam);
            return 0;
        }
        if (IsRegistered(message, elevated::ResidentQuitMessage())) {
            delegate_.OnQuitRequested();
            return 0;
        }
        if (IsRegistered(message, TaskbarAppBarMessage())) {
            delegate_.OnAppBarCallback(wParam, lParam);
            return 0;
        }
        if (IsRegistered(message, TaskbarProbeMessage())) {
            // The probe wake-up carries no data; the delegate takes the snapshot from the probe itself.
            delegate_.OnTaskbarProbe();
            return 0;
        }
    } catch (...) {
        // A window procedure must not throw; the failed notification is dropped.
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool MessageWindow::AllowFromLowerIntegrity(UINT message)
{
    if (hwnd_ == nullptr || message == 0) {
        return false;
    }
    return ChangeWindowMessageFilterEx(hwnd_, message, MSGFLT_ALLOW, nullptr) != FALSE;
}

SingleInstance::SingleInstance()
{
    // The owner is the default one; the DACL lets the same user's non-elevated processes open the mutex with read and
    // execute rights only, so their CreateMutexW is refused (ERROR_ACCESS_DENIED) and reads as "already running".
    // Without the descriptor the default DACL is used, as before.
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = FALSE;
    const bool haveDescriptor =
        ConvertStringSecurityDescriptorToSecurityDescriptorW(kMutexSecurityDescriptor, SDDL_REVISION_1, &descriptor,
                                                             nullptr) != FALSE;
    if (haveDescriptor) {
        attributes.lpSecurityDescriptor = descriptor;
    }
    mutex_ = CreateMutexW(haveDescriptor ? &attributes : nullptr, FALSE, kMutexName);
    // Read the error code before any other call can overwrite it; LocalFree may do so.
    const DWORD lastError = GetLastError();
    if (descriptor != nullptr) {
        LocalFree(descriptor);
    }
    // No guard at all is treated as the first instance, as before (see FirstInstanceFromMutex).
    first_ = vitalis::elevated::FirstInstanceFromMutex(mutex_ != nullptr, lastError);
}

SingleInstance::~SingleInstance()
{
    if (mutex_ != nullptr) {
        CloseHandle(mutex_);
    }
}

void SingleInstance::NotifyFirstInstance()
{
    if (HWND first = FindWindowW(kWindowClassName, nullptr)) {
        PostMessageW(first, OpenSettingsMessage(), 0, 0);
    }
}

}  // namespace vitalis::host
