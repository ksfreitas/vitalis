#pragma once
// UI-free model of the notification-area icons (FR-010, FR-013, FR-014, US-001, US-002).
//
// One icon per layout slot. The model decides which Shell_NotifyIcon calls a layout or a frame
// needs and renders the icons through the ITrayIcons seam. Every shell call goes through ITrayApi
// and every system value (theme, icon size, texts) through its own seam, so tests.exe drives the
// model with fakes.
//
// Identity: each indicator owns one GUID from the fixed table below. Windows keeps the placement
// and the pins of an icon by its GUID, so the table must never change: its GUIDs were generated
// once with [guid]::NewGuid() and are hardcoded. A new indicator gets a new GUID, never a reused one.

#include "CoreJson.h"
#include "IconCache.h"
#include "TrayRenderer.h"
#include "vitalis_core.h"

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vitalis {

// ---- Identity table

struct TrayGuidEntry {
    std::string_view key;  // "cpu", "gpu", "disk:0", "net.down", ..., "GPU0"..."GPU3"
    GUID guid;
};

// All entries in table order. The first entry is "cpu". Keys and GUIDs are unique.
std::span<const TrayGuidEntry> TrayGuidTable();

// The table key of an indicator. "gpu" with a GPU slot n gives "GPU<n>" (per-GPU mode); every other
// indicator keeps its catalog id.
std::string TrayGuidKey(std::string_view indicator, std::optional<uint8_t> gpuSlot);

// The fixed GUID of an indicator, or nullopt for an id that the table does not know.
std::optional<GUID> TrayGuidFor(std::string_view indicator, std::optional<uint8_t> gpuSlot);

// "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}" in upper case, for logs and tests.
std::wstring FormatGuid(const GUID& guid);

// The fixed GUID of the single application icon of AppIconOnly mode (taskbar mode, D-006). It is not an indicator, so it is
// not in the table, and it is fixed like the table: Windows keeps the placement of the icon by its GUID.
GUID ApplicationIconGuid();

// ---- Layout diff (pure)

struct TrayIdentityDiff {
    // Indexes into the previous identity sequence whose icons are removed.
    std::vector<std::size_t> removed;
    // True when every icon must be deleted and added again in the new order: an identity was added,
    // or the relative order of the identities that stay has changed (the shell orders icons by
    // insertion). When false, the removed icons are deleted and the rest stay as they are.
    bool readdAll = false;
};

// Compares two identity sequences without duplicates.
TrayIdentityDiff DiffTrayIdentities(const std::vector<GUID>& previous, const std::vector<GUID>& next);

// ---- Notification flags (pure)

// uFlags of NIM_ADD: NIF_MESSAGE, NIF_GUID, NIF_TIP and NIF_SHOWTIP, plus NIF_ICON when hasIcon. NIF_SHOWTIP makes the
// shell show szTip as the tooltip on hover, so the shell sends no NIN_POPUPOPEN for the icon.
UINT TrayAddFlags(bool hasIcon);
// uFlags of NIM_MODIFY: NIF_GUID and NIF_SHOWTIP, plus NIF_ICON when hasIcon and NIF_TIP when hasTip.
UINT TrayModifyFlags(bool hasIcon, bool hasTip);

// ---- Shell seam

class ITrayApi {
public:
    virtual ~ITrayApi() = default;
    // NIM_ADD with the flags of TrayAddFlags (NIF_SHOWTIP included, so the tooltip shows on hover). NIF_ICON is set
    // only when icon is not null.
    virtual bool Add(const GUID& id, HWND window, UINT callbackMessage, HICON icon, const std::wstring& tip) = 0;
    // NIM_MODIFY. An empty optional leaves that part of the icon unchanged.
    virtual bool Modify(const GUID& id, std::optional<HICON> icon, std::optional<std::wstring> tip) = 0;
    // NIM_DELETE.
    virtual void Delete(const GUID& id) = 0;
    // NIM_SETVERSION with NOTIFYICON_VERSION_4. Must follow every NIM_ADD.
    virtual bool SetVersion(const GUID& id) = 0;
    // Shell_NotifyIconGetRect: the screen rectangle of the icon. False when the shell cannot report it.
    virtual bool GetRect(const GUID& id, RECT& rect) = 0;
};

// The real Shell_NotifyIconW calls. Keeps the window of the last Add, which GetRect needs.
class ShellTrayApi final : public ITrayApi {
public:
    bool Add(const GUID& id, HWND window, UINT callbackMessage, HICON icon, const std::wstring& tip) override;
    bool Modify(const GUID& id, std::optional<HICON> icon, std::optional<std::wstring> tip) override;
    void Delete(const GUID& id) override;
    bool SetVersion(const GUID& id) override;
    bool GetRect(const GUID& id, RECT& rect) override;

private:
    HWND window_ = nullptr;
};

// ---- Other seams

// Tray and tooltip text by string-table key, e.g. "module.cpu.name", "state.warning" or
// "tooltip.format". Returns an empty string for a missing key.
class ITrayText {
public:
    virtual ~ITrayText() = default;
    virtual std::wstring Text(std::string_view key) const = 0;
};

// True when the taskbar uses the light theme (SystemUsesLightTheme).
class IThemeSource {
public:
    virtual ~IThemeSource() = default;
    virtual bool LightTaskbar() const = 0;
};

// Edge of the notification-area icon in pixels for the current display (GetSystemMetricsForDpi(SM_CXSMICON)).
class IIconMetrics {
public:
    virtual ~IIconMetrics() = default;
    virtual std::uint32_t IconSizePx() const = 0;
};

// Icon source. The host implements it with IconCache and TrayRenderer. The returned HICON stays
// valid until the next Icon call or Clear; the model passes it to the shell right away.
class ITrayIcons {
public:
    virtual ~ITrayIcons() = default;
    virtual HICON Icon(const IconKey& key, const TrayIconSpec& spec) = 0;
    virtual void Clear() = 0;
    // The application icon (IDI_APP) at sizePx. The handle is shared and owned by the resource loader: the model never destroys it.
    virtual HICON ApplicationIcon(std::uint32_t sizePx) = 0;
};

// ---- Model

// Result of a hit test on the icons: the layout slot and its screen rectangle.
struct TrayHit {
    std::uint16_t slot = 0;
    RECT rect{};
};

// What the notification area shows (taskbar mode, D-006). Indicators is the tray mode: one icon per layout slot.
// AppIconOnly shows the single application icon and no indicator icon. None shows nothing.
enum class TrayMode { Indicators, AppIconOnly, None };

class TrayModel {
public:
    struct Seams {
        ITrayApi& api;
        ITrayIcons& icons;
        const ITrayText& text;
        const IThemeSource& theme;
        const IIconMetrics& metrics;
    };

    // window and callbackMessage are passed to every NIM_ADD. Nothing is called in the constructor;
    // the theme and the icon size are read when the first layout is applied, and again on
    // ClearCacheAndRedraw.
    TrayModel(Seams seams, HWND window, UINT callbackMessage);

    TrayModel(const TrayModel&) = delete;
    TrayModel& operator=(const TrayModel&) = delete;

    // Applies a layout. Unknown indicators are skipped. An identical identity sequence and
    // attributes make no calls; removals delete only the removed icons; additions or a changed
    // order delete all icons and add them again in layout order. Re-added icons are modified on the
    // next frame. Outside Indicators mode no indicator icon is shown, so the layout is only stored.
    void ApplyLayout(const Layout& layout);

    // Applies one frame. Modify runs only for readings with changed == 1 and for icons that are
    // waiting for a redraw. Readings for slots that are not in the layout are ignored. An icon whose
    // Add was refused is added again.
    void ApplyFrame(std::span<const VtReading> readings);

    // "TaskbarCreated": Explorer restarted, so every icon is added again in layout order.
    void ReAddAll();

    // Theme or DPI changed: clears the icon cache, reads the theme and the icon size again, and
    // redraws every icon that has a reading.
    void ClearCacheAndRedraw();

    // The "crisp icon" setting of the General page: 16 px pixel-master drawing (digits, and the network icons).
    // A change redraws every icon that has a reading; icons added later take the value as well.
    void SetCrispIcon(bool crisp);

    // Sets what the notification area shows. Leaving Indicators deletes the indicator icons; entering it adds them back in
    // layout order, with their last readings. AppIconOnly adds the application icon, and None shows nothing.
    void SetMode(TrayMode mode);

    // The mode last set. Indicators until SetMode is called.
    TrayMode Mode() const;

    // Deletes every icon (quit), the application icon included.
    void RemoveAll();

    // The revision of the layout last applied, or nullopt before the first layout.
    std::optional<std::uint32_t> LayoutRevision() const;

    // The shown icon that contains the anchor point, or else the nearest one. Nullopt when no icon
    // reports a rectangle. Used for NIN_* notifications, which carry the anchor point in wParam.
    std::optional<TrayHit> FindSlot(POINT anchor);

    // The rectangle of the icon that a notification with this anchor point came from, used to tell a keyboard request from a
    // mouse one: the application icon in AppIconOnly mode, and otherwise the icon FindSlot picks. Nullopt when the shell
    // reports no rectangle.
    std::optional<RECT> IconRectAt(POINT anchor);

    // True when the point lies inside the rectangle of a shown icon. No nearest fallback: a point between icons is not on one.
    // Used for NIN_POPUPCLOSE, which carries no identity, to tell whether the pointer is still on an indicator.
    bool PointInIndicator(POINT point);

private:
    // One layout slot as applied to the shell.
    struct Entry {
        LayoutSlot slot;
        GUID guid{};
        bool shown = false;             // the shell accepted NIM_ADD
        bool pendingDraw = false;       // modify on the next frame, whatever changed says
        bool changed = false;           // the frame being applied carried a changed reading for this slot
        std::optional<VtReading> last;  // latest reading, for a redraw without a new frame
    };

    // Reads the theme and the icon size from their seams.
    void ReadSources();
    // Adds the application icon with the tooltip of the string table, and records whether the shell accepted it.
    void AddApplicationIcon();
    // Adds one icon with its last reading when there is one, and marks it for a redraw on the next frame.
    void AddEntry(Entry& entry);
    // Renders the entry's last reading and modifies its shell icon.
    void Redraw(Entry& entry);
    std::wstring TooltipFor(const Entry& entry, const VtReading& reading) const;

    Seams seams_;
    HWND window_;
    UINT callbackMessage_;
    std::vector<Entry> entries_;  // in layout order
    std::optional<std::uint32_t> revision_;
    bool sourcesRead_ = false;
    bool lightTaskbar_ = false;
    bool crispIcon_ = false;
    std::uint32_t iconSizePx_ = 16;
    TrayMode mode_ = TrayMode::Indicators;
    bool appIconShown_ = false;  // the shell accepted the application icon (AppIconOnly mode)
};

// Largest tooltip the shell accepts (NOTIFYICONDATA.szTip holds 128 characters with the terminator).
inline constexpr std::size_t kMaxTooltipChars = 127;

}  // namespace vitalis
