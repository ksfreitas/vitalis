#include "SettingsIpc.h"

#include <array>

namespace vitalis::ipc {
namespace {

// Registered message names. Both processes register the same names, so they get the same ids.
constexpr wchar_t kSettingsChangedName[] = L"Vitalis.SettingsChanged";
constexpr wchar_t kCapabilitiesChangedName[] = L"Vitalis.CapabilitiesChanged";
constexpr wchar_t kOpenSettingsName[] = L"Vitalis.OpenSettings";

struct PageName {
    SettingsPage page;
    std::wstring_view name;
};

// The --page names, in page index order.
constexpr std::array<PageName, kSettingsPageCount> kPageNames{{
    {SettingsPage::General, L"general"},
    {SettingsPage::Indicators, L"indicators"},
    {SettingsPage::Disks, L"disks"},
    {SettingsPage::Optional, L"optional"},
    {SettingsPage::About, L"about"},
}};

// The transport over user32.
class SystemIpcTransport final : public IIpcTransport {
public:
    HWND FindWindowOfClass(const wchar_t* className) override
    {
        return FindWindowW(className, nullptr);
    }

    bool Post(HWND target, UINT message, WPARAM wParam, LPARAM lParam) override
    {
        return PostMessageW(target, message, wParam, lParam) != FALSE;
    }
};

}  // namespace

std::wstring_view SettingsPageName(SettingsPage page)
{
    for (const PageName& entry : kPageNames) {
        if (entry.page == page) {
            return entry.name;
        }
    }
    return L"general";
}

std::optional<SettingsPage> SettingsPageFromName(std::wstring_view name)
{
    for (const PageName& entry : kPageNames) {
        if (entry.name == name) {
            return entry.page;
        }
    }
    return std::nullopt;
}

std::optional<SettingsPage> SettingsPageFromIndex(WPARAM index)
{
    if (index >= kSettingsPageCount) {
        return std::nullopt;
    }
    return static_cast<SettingsPage>(static_cast<unsigned>(index));
}

WPARAM SettingsPageIndex(SettingsPage page)
{
    return static_cast<WPARAM>(static_cast<unsigned>(page));
}

UINT SettingsChangedMessage()
{
    static const UINT message = RegisterWindowMessageW(kSettingsChangedName);
    return message;
}

UINT CapabilitiesChangedMessage()
{
    static const UINT message = RegisterWindowMessageW(kCapabilitiesChangedName);
    return message;
}

UINT OpenSettingsMessage()
{
    static const UINT message = RegisterWindowMessageW(kOpenSettingsName);
    return message;
}

IIpcTransport& SystemTransport()
{
    static SystemIpcTransport transport;
    return transport;
}

HWND FindResidentWindow(IIpcTransport& transport)
{
    return transport.FindWindowOfClass(kResidentWindowClass);
}

bool NotifySettingsChanged(IIpcTransport& transport)
{
    const HWND resident = FindResidentWindow(transport);
    const UINT message = SettingsChangedMessage();
    if (resident == nullptr || message == 0) {
        return false;
    }
    return transport.Post(resident, message, 0, 0);
}

bool BroadcastCapabilitiesChanged(IIpcTransport& transport)
{
    const UINT message = CapabilitiesChangedMessage();
    if (message == 0) {
        return false;
    }
    // HWND_BROADCAST reaches every top-level window; the settings window receives it in its subclass.
    return transport.Post(HWND_BROADCAST, message, 0, 0);
}

bool RequestOpenSettings(SettingsPage page, IIpcTransport& transport)
{
    const HWND resident = FindResidentWindow(transport);
    if (resident == nullptr) {
        return false;
    }
    return PostOpenSettings(resident, page, transport);
}

bool PostOpenSettings(HWND target, SettingsPage page, IIpcTransport& transport)
{
    const UINT message = OpenSettingsMessage();
    if (target == nullptr || message == 0) {
        return false;
    }
    return transport.Post(target, message, SettingsPageIndex(page), 0);
}

}  // namespace vitalis::ipc
