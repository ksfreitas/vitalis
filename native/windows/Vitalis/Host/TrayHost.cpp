#include "TrayHost.h"

#include "MessageWindow.h"
#include "Platform/IconCache.h"
#include "Platform/Strings.h"
#include "Platform/TrayModel.h"
#include "Platform/TrayRenderer.h"
#include "StringIds.h"

#include <windows.h>
#include <shellapi.h>
#include <windowsx.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace vitalis::host {
namespace {

// Menu command ids of the context menu.
constexpr UINT kCommandSettings = 1;
constexpr UINT kCommandAbout = 2;
constexpr UINT kCommandQuit = 3;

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
            {"module.bat.name", strings::IDS_MODULE_BAT_NAME},
            {"module.weather.name", strings::IDS_MODULE_WEATHER_NAME},
            {"state.normal", strings::IDS_STATE_NORMAL},
            {"state.warning", strings::IDS_STATE_WARNING},
            {"state.critical", strings::IDS_STATE_CRITICAL},
            {"state.unavailable", strings::IDS_STATE_UNAVAILABLE},
            {"state.no_thresholds", strings::IDS_STATE_NO_THRESHOLDS},
            {"tooltip.format", strings::IDS_TOOLTIP_FORMAT},
            {"menu.settings", strings::IDS_MENU_SETTINGS},
            {"menu.about", strings::IDS_MENU_ABOUT},
            {"menu.quit", strings::IDS_MENU_QUIT},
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

}  // namespace

// The objects the TrayModel refers to. Declared in dependency order: the model comes last.
struct TrayHost::Impl {
    explicit Impl(HWND window)
        : metrics(window),
          model(TrayModel::Seams{api, icons, text, theme, metrics}, window, kTrayCallbackMessage)
    {
    }

    ShellTrayApi api;
    ResourceTrayText text;
    RegistryThemeSource theme;
    WindowIconMetrics metrics;
    RendererTrayIcons icons;
    TrayModel model;
};

TrayHost::TrayHost(HWND window, ITrayHostDelegate& delegate)
    : impl_(std::make_unique<Impl>(window)), window_(window), delegate_(delegate)
{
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
    switch (LOWORD(lParam)) {
    case NIN_POPUPOPEN:
        if (const std::optional<TrayHit> hit = impl_->model.FindSlot(anchor)) {
            delegate_.OnPopupOpen(hit->slot, hit->rect);
        }
        break;
    case NIN_POPUPCLOSE:
        delegate_.OnPopupClose();
        break;
    case NIN_KEYSELECT:
        if (const std::optional<TrayHit> hit = impl_->model.FindSlot(anchor)) {
            delegate_.OnKeySelect(hit->slot, hit->rect);
        }
        break;
    case NIN_SELECT:
        if (const std::optional<TrayHit> hit = impl_->model.FindSlot(anchor)) {
            delegate_.OnSelect(hit->slot, hit->rect);
        }
        break;
    case WM_CONTEXTMENU:
        ShowContextMenu(anchor);
        break;
    default:
        break;
    }
}

void TrayHost::ShowContextMenu(POINT anchor)
{
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }
    // Settings and About stay disabled until the settings application exists (phase W4).
    AppendMenuW(menu, MF_STRING | MF_GRAYED, kCommandSettings, impl_->text.Text("menu.settings").c_str());
    AppendMenuW(menu, MF_STRING | MF_GRAYED, kCommandAbout, impl_->text.Text("menu.about").c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCommandQuit, impl_->text.Text("menu.quit").c_str());

    // The shell menu rules: the window must be foreground before TrackPopupMenu, and a WM_NULL
    // afterwards lets the menu close on the next click elsewhere.
    SetForegroundWindow(window_);
    const int command = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD, anchor.x, anchor.y, 0, window_, nullptr);
    PostMessageW(window_, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (command == static_cast<int>(kCommandQuit)) {
        PostQuitMessage(0);
    }
}

void TrayHost::OnTaskbarCreated()
{
    impl_->model.ReAddAll();
}

void TrayHost::OnThemeOrDpiChanged()
{
    impl_->model.ClearCacheAndRedraw();
}

std::optional<std::uint32_t> TrayHost::LayoutRevision() const
{
    return impl_->model.LayoutRevision();
}

}  // namespace vitalis::host
