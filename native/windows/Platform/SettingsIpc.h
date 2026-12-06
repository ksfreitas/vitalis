#pragma once
// Signals between the resident process (Vitalis.exe) and the settings process (VitalisSettings.exe):
// the registered window messages, the page names of --page and the page index sent in wParam
// (contracts.md, "Resident <-> settings process"; architecture.md, Decision 8).
//
// The functions only post messages. None of them waits for an answer, so they are safe to call from
// the UI thread of either process. Nothing here needs a window of its own, and the module has no UI.
//
// Every function that finds or posts to a window takes an IIpcTransport. Production code uses the
// default SystemTransport() (user32); tests pass a fake, so no test sends a real message.

#include <windows.h>

#include <optional>
#include <string_view>

namespace vitalis::ipc {

// Class name of the resident message window (MessageWindow.cpp).
inline constexpr wchar_t kResidentWindowClass[] = L"Vitalis.Resident";

// The settings pages. The value is the page index that Vitalis.OpenSettings carries in wParam.
enum class SettingsPage : unsigned {
    General = 0,
    Indicators = 1,
    Disks = 2,
    Optional = 3,
    About = 4,
};

// Number of pages; the valid indexes are 0 to kSettingsPageCount - 1.
inline constexpr unsigned kSettingsPageCount = 5;

// The --page name of a page: "general", "indicators", "disks", "optional" or "about".
std::wstring_view SettingsPageName(SettingsPage page);

// The page of a --page name, exact and lower case. Nullopt for any other text; the caller picks the default.
std::optional<SettingsPage> SettingsPageFromName(std::wstring_view name);

// The page of a wParam index. Nullopt when the index is not 0 to kSettingsPageCount - 1.
std::optional<SettingsPage> SettingsPageFromIndex(WPARAM index);

// The wParam index of a page.
WPARAM SettingsPageIndex(SettingsPage page);

// Registered message ids, looked up once per process with RegisterWindowMessageW. The same name always
// gives the same id. A registration that fails gives 0, and the send functions below then do nothing.
UINT SettingsChangedMessage();      // "Vitalis.SettingsChanged": settings.json was written; reload.
UINT CapabilitiesChangedMessage();  // "Vitalis.CapabilitiesChanged": capabilities.json was rewritten.
UINT OpenSettingsMessage();         // "Vitalis.OpenSettings": open or focus Settings on the page in wParam.

// The window operations the functions need.
class IIpcTransport {
public:
    virtual ~IIpcTransport() = default;

    // The first top-level window of the class, or nullptr when there is none.
    virtual HWND FindWindowOfClass(const wchar_t* className) = 0;

    // PostMessage. Returns false when the message is not queued.
    virtual bool Post(HWND target, UINT message, WPARAM wParam, LPARAM lParam) = 0;
};

// The transport over user32 (FindWindowW and PostMessageW).
IIpcTransport& SystemTransport();

// The resident message window, or nullptr when no resident process runs in this session.
HWND FindResidentWindow(IIpcTransport& transport = SystemTransport());

// Posts Vitalis.SettingsChanged to the resident window. Returns true when a resident window exists and
// the message was queued; false, and nothing posted, when no resident process runs.
bool NotifySettingsChanged(IIpcTransport& transport = SystemTransport());

// Posts Vitalis.CapabilitiesChanged to every top-level window (HWND_BROADCAST), so the settings window
// receives it through its subclass. Returns false when the broadcast is not queued.
bool BroadcastCapabilitiesChanged(IIpcTransport& transport = SystemTransport());

// Asks the resident process to open Settings on a page. Returns true when a resident window exists and the
// message was queued; false, and nothing posted, when no resident process runs.
bool RequestOpenSettings(SettingsPage page, IIpcTransport& transport = SystemTransport());

// Posts Vitalis.OpenSettings with the page index to one window, for example the running settings window when
// VitalisSettings.exe starts a second time. Returns false when the post fails.
bool PostOpenSettings(HWND target, SettingsPage page, IIpcTransport& transport = SystemTransport());

}  // namespace vitalis::ipc
