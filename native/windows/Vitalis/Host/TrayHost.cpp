#include "TrayHost.h"

#include "../Resources/resource.h"
#include "MessageWindow.h"
#include "Platform/IconCache.h"
#include "Platform/Log.h"
#include "Platform/Strings.h"
#include "Platform/TrayModel.h"
#include "Platform/TrayMenuPlacement.h"
#include "Platform/TrayRenderer.h"
#include "StringIds.h"
#include "TrayMenuHost.h"

#include <windows.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace vitalis::host {
namespace {

// Tray text from the executable's string table, in the language chosen for this process.
class ResourceTrayText final : public ITrayText {
public:
    ResourceTrayText()
        : language_(SystemLanguage())
    {
    }

    std::wstring Text(std::string_view key) const override
    {
        const std::optional<unsigned> id = FindId(key);
        if (!id) {
            return {};
        }
        return LoadStringForLanguage(*id, language_);
    }

private:
    // The string-table key of each text the tray uses (resw-to-rc.ps1 names the ids IDS_<KEY>).
    static std::optional<unsigned> FindId(std::string_view key)
    {
        struct Pair {
            std::string_view key;
            unsigned id;
        };
        static constexpr Pair kPairs[] = {
            {"module.cpu.name", strings::IDS_MODULE_CPU_NAME},
            {"module.gpu.name", strings::IDS_MODULE_GPU_NAME},
            {"module.mem.name", strings::IDS_MODULE_MEM_NAME},
            {"module.disk.name", strings::IDS_MODULE_DISK_NAME},
            {"module.net.down.name", strings::IDS_MODULE_NET_DOWN_NAME},
            {"module.net.up.name", strings::IDS_MODULE_NET_UP_NAME},
            {"module.tmp.name", strings::IDS_MODULE_TMP_NAME},
            {"state.normal", strings::IDS_STATE_NORMAL},
            {"state.warning", strings::IDS_STATE_WARNING},
            {"state.critical", strings::IDS_STATE_CRITICAL},
            {"state.unavailable", strings::IDS_STATE_UNAVAILABLE},
            {"state.no_thresholds", strings::IDS_STATE_NO_THRESHOLDS},
            {"tooltip.format", strings::IDS_TOOLTIP_FORMAT},
            {"tooltip.app", strings::IDS_TOOLTIP_APP},
            {"menu.settings", strings::IDS_MENU_SETTINGS},
            {"menu.about", strings::IDS_MENU_ABOUT},
            {"menu.quit", strings::IDS_MENU_QUIT},
            {"app.name", strings::IDS_APP_NAME},
        };
        for (const Pair& pair : kPairs) {
            if (pair.key == key) {
                return pair.id;
            }
        }
        return std::nullopt;
    }

    LANGID language_;
};

// Dark or light taskbar from the user's theme value. A missing value reads as light, as telaviva-oled does.
class RegistryThemeSource final : public IThemeSource {
public:
    bool LightTaskbar() const override
    {
        DWORD value = 1;
        DWORD size = sizeof(value);
        const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER,
                                            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                            L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
        return status != ERROR_SUCCESS || value != 0;
    }
};

// Icon edge for the display the window is on.
class WindowIconMetrics final : public IIconMetrics {
public:
    explicit WindowIconMetrics(HWND window)
        : window_(window)
    {
    }

    std::uint32_t IconSizePx() const override
    {
        UINT dpi = GetDpiForWindow(window_);
        if (dpi == 0) {
            dpi = USER_DEFAULT_SCREEN_DPI;
        }
        return static_cast<std::uint32_t>(GetSystemMetricsForDpi(SM_CXSMICON, dpi));
    }

private:
    HWND window_;
};

// Renders icons through IconCache and TrayRenderer. The cache calls Create only on a miss, so the
// spec of the current request is kept in pending_ until then.
class RendererTrayIcons final : public ITrayIcons, private IIconFactory {
public:
    RendererTrayIcons()
        : cache_(*this)
    {
    }

    HICON Icon(const IconKey& key, const TrayIconSpec& spec) override
    {
        pending_ = spec;
        return cache_.Get(key);
    }

    void Clear() override
    {
        cache_.Clear();
    }

    HICON ApplicationIcon(std::uint32_t sizePx) override
    {
        // The executable's icon (IDI_APP) at the requested size. LR_SHARED keeps it in the system cache, so it is never destroyed here.
        const int size = static_cast<int>(sizePx);
        return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, size, size, LR_SHARED));
    }

private:
    HICON Create(const IconKey&) override
    {
        return renderer_.CreateIcon(pending_);
    }

    void Destroy(HICON icon) override
    {
        if (icon != nullptr) {
            DestroyIcon(icon);
        }
    }

    TrayRenderer renderer_;
    TrayIconSpec pending_;
    IconCache cache_;  // declared last, so it is destroyed first
};

// The shell seam of the model with logging. Every NIM_ADD result is written at Info, and the first icon
// that the shell accepted is remembered for the balloon, since NIM_MODIFY needs an icon that the shell knows.
class LoggingTrayApi final : public ITrayApi {
public:
    explicit LoggingTrayApi(Log* log)
        : log_(log)
    {
    }

    bool Add(const GUID& id, HWND window, UINT callbackMessage, HICON icon, const std::wstring& tip) override
    {
        const bool added = shell_.Add(id, window, callbackMessage, icon, tip);
        if (added && !first_) {
            first_ = id;
        }
        if (log_ != nullptr) {
            // The GUID identifies the slot; it holds no personal data.
            std::string line = added ? "tray icon added " : "tray icon refused ";
            for (const wchar_t c : FormatGuid(id)) {
                line += static_cast<char>(c);
            }
            log_->log(LogLevel::Info, line);
        }
        return added;
    }

    bool Modify(const GUID& id, std::optional<HICON> icon, std::optional<std::wstring> tip) override
    {
        return shell_.Modify(id, icon, std::move(tip));
    }

    void Delete(const GUID& id) override
    {
        shell_.Delete(id);
        // The shell no longer knows a deleted icon, so the balloon must not name it. The next icon the shell accepts takes its place.
        if (first_ && IsEqualGUID(*first_, id)) {
            first_.reset();
        }
    }

    bool SetVersion(const GUID& id) override
    {
        return shell_.SetVersion(id);
    }

    bool GetRect(const GUID& id, RECT& rect) override
    {
        return shell_.GetRect(id, rect);
    }

    const std::optional<GUID>& First() const
    {
        return first_;
    }

private:
    ShellTrayApi shell_;
    Log* log_;
    std::optional<GUID> first_;
};

// Copies text into a fixed-size shell field, truncated and NUL-terminated.
template <std::size_t N>
void CopyField(wchar_t (&field)[N], const std::wstring& text)
{
    const std::size_t count = std::min(text.size(), N - 1);
    std::copy_n(text.data(), count, field);
    field[count] = L'\0';
}

// The rectangle of a tray icon, in the form the placement rules take it.
vitalis::TrayMenuRect ToMenuRect(const RECT& rect)
{
    return vitalis::TrayMenuRect{rect.left, rect.top, rect.right, rect.bottom};
}

}  // namespace

// The objects the TrayModel refers to. Declared in dependency order: the model comes last.
struct TrayHost::Impl {
    Impl(HWND window, Log* logSink)
        : log(logSink),
          api(logSink),
          metrics(window),
          model(TrayModel::Seams{api, icons, text, theme, metrics}, window, kTrayCallbackMessage)
    {
    }

    // The log of the process, kept for the menu request line. Null when the host runs without a log.
    Log* log;
    LoggingTrayApi api;
    ResourceTrayText text;
    RegistryThemeSource theme;
    WindowIconMetrics metrics;
    RendererTrayIcons icons;
    TrayModel model;
    // The context menu. Its window runs on a thread of its own, started by the first request (TrayMenuHost).
    std::unique_ptr<TrayMenuHost> menu;
};

TrayHost::TrayHost(HWND window, ITrayHostDelegate& delegate, Log* log)
    : impl_(std::make_unique<Impl>(window, log)), window_(window), delegate_(delegate)
{
    // The menu's commands come back to the main thread through its message window, so they arrive here from the message loop.
    impl_->menu = std::make_unique<TrayMenuHost>([this](UINT command) { runMenuCommand(command); }, log);
}

bool TrayHost::HasIcons() const
{
    return impl_->api.First().has_value();
}

bool TrayHost::ShowBalloon(const std::wstring& title, const std::wstring& body)
{
    const std::optional<GUID>& first = impl_->api.First();
    if (!first) {
        return false;
    }
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = window_;
    data.uFlags = NIF_INFO | NIF_GUID;
    data.guidItem = *first;
    CopyField(data.szInfoTitle, title);
    CopyField(data.szInfo, body);
    data.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    return Shell_NotifyIconW(NIM_MODIFY, &data) != FALSE;
}

TrayHost::~TrayHost()
{
    impl_->model.RemoveAll();
}

void TrayHost::ApplyLayout(const vitalis::Layout& layout)
{
    impl_->model.ApplyLayout(layout);
}

void TrayHost::ApplyFrame(CoreBridge& core, const FrameView& frame)
{
    const std::optional<std::uint32_t> applied = impl_->model.LayoutRevision();
    if (!applied || *applied != frame.layoutRevision()) {
        if (std::optional<vitalis::Layout> layout = core.Layout()) {
            impl_->model.ApplyLayout(*layout);
        }
    }
    impl_->model.ApplyFrame(frame.readings());
}

void TrayHost::OnTrayCallback(WPARAM wParam, LPARAM lParam)
{
    // With NOTIFYICON_VERSION_4 the anchor point is in wParam, and the event is in LOWORD(lParam).
    // The shell sends no icon id for a GUID icon, so the anchor selects the icon (TrayModel::FindSlot).
    const POINT anchor{GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)};
    const UINT event = LOWORD(lParam);
    switch (event) {
    case NIN_POPUPOPEN:
        // Hover opens no panel (owner decision, 2026-12-06). The icons show the system tooltip (NIF_SHOWTIP), so the shell
        // normally sends no NIN_POPUPOPEN; when it does, the delegate only logs it.
        if (const std::optional<TrayHit> hit = impl_->model.FindSlot(anchor)) {
            delegate_.OnPopupOpen(hit->slot, hit->rect, anchor);
        } else {
            delegate_.OnPopupOpen(std::nullopt, RECT{}, anchor);
        }
        break;
    case NIN_POPUPCLOSE:
        delegate_.OnPopupClose(anchor);
        break;
    case NIN_KEYSELECT:
    case NIN_SELECT:
        if (impl_->model.Mode() == TrayMode::AppIconOnly) {
            // The application icon is the only icon shown: a click or tap on it opens the context menu, as the right click does.
            // A keyboard selection (NIN_KEYSELECT) opens it with the focus in the menu.
            ShowContextMenu(anchor, event == NIN_KEYSELECT);
        } else if (const std::optional<TrayHit> hit = impl_->model.FindSlot(anchor)) {
            // A click or tap, or Enter or Space on a focused icon: the delegate opens the panel or toggles it.
            delegate_.OnSelect(hit->slot, hit->rect, anchor);
        }
        break;
    case WM_CONTEXTMENU: {
        // A right click has the cursor on the icon. A request from the keyboard (Shift+F10, the menu key) does not.
        bool fromKeyboard = false;
        const std::optional<RECT> icon = impl_->model.IconRectAt(anchor);
        if (icon) {
            POINT cursor{};
            if (GetCursorPos(&cursor)) {
                fromKeyboard = vitalis::TrayMenuFromKeyboard(cursor.x, cursor.y, ToMenuRect(*icon));
            }
        }
        if (impl_->log != nullptr) {
            std::string line = fromKeyboard ? "tray menu: requested by keyboard" : "tray menu: requested by mouse";
            line += icon.has_value() ? ", icon rectangle known" : ", icon rectangle unknown";
            impl_->log->log(LogLevel::Info, line);
        }
        ShowContextMenu(anchor, fromKeyboard);
        break;
    }
    default:
        break;
    }
}

void TrayHost::ShowContextMenu(POINT anchor, bool fromKeyboard)
{
    // The menu is shown on its own thread (TrayMenuHost). Its command comes back through runMenuCommand, on the main thread.
    impl_->menu->Show(anchor, fromKeyboard, TrayMenuTexts{
        impl_->text.Text("menu.settings"),
        impl_->text.Text("menu.about"),
        impl_->text.Text("menu.quit"),
        impl_->text.Text("app.name"),
    });
}

void TrayHost::runMenuCommand(UINT command)
{
    // The Settings and About items start the settings process; nothing here waits for it.
    if (command == kTrayMenuCommandSettings) {
        delegate_.OnSettingsMenu(vitalis::ipc::SettingsPage::General);
    } else if (command == kTrayMenuCommandAbout) {
        delegate_.OnSettingsMenu(vitalis::ipc::SettingsPage::About);
    } else if (command == kTrayMenuCommandQuit) {
        // Posted first, so a failed settings stop cannot keep the resident running (handled after this returns).
        PostQuitMessage(0);
        delegate_.OnQuitMenu();
    }
}

void TrayHost::ShowDebugMenu()
{
    // Diagnostic (--debug-open-menu): the menu opens above the taskbar of the primary monitor, its right edge at the
    // horizontal center of the work area.
    RECT work{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        return;
    }
    ShowContextMenu(POINT{(work.left + work.right) / 2, work.bottom}, false);
}

void TrayHost::OpenContextMenu(POINT anchor)
{
    // The taskbar widget's right click is a mouse request.
    ShowContextMenu(anchor, false);
}

void TrayHost::OnTaskbarCreated()
{
    impl_->model.ReAddAll();
}

void TrayHost::OnThemeOrDpiChanged()
{
    impl_->model.ClearCacheAndRedraw();
}

void TrayHost::SetCrispIcon(bool crisp)
{
    impl_->model.SetCrispIcon(crisp);
}

void TrayHost::SetMode(vitalis::TrayMode mode)
{
    impl_->model.SetMode(mode);
}

std::optional<std::uint32_t> TrayHost::LayoutRevision() const
{
    return impl_->model.LayoutRevision();
}

}  // namespace vitalis::host
