#pragma once
// RAII wrapper over the vitalis-core C ABI (include/vitalis_core.h) for the resident process (T074).
//
// Threading: single-threaded use. The C ABI allows one thread per handle, so a CoreBridge is used
// only by the thread that created it (the UI thread of the resident process), and its calls never
// overlap. The bridge is move-only; destroying it calls vt_destroy, which flushes history and state.
//
// Lifetimes: a FrameView and the readings it points to stay valid until the next Tick on the same
// bridge or until the bridge is destroyed. The JSON returned by Layout() and Capabilities() is
// parsed before the call returns, so the results own their data.

#include "Platform/CoreJson.h"
#include "Platform/HistoryResult.h"
#include "Platform/Log.h"
#include "Platform/ProcessRows.h"
#include "Platform/TaskbarGeometry.h"
#include "vitalis_core.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace vitalis::host {

// The role of a core handle (contracts.md, "C ABI"). Resident samples, owns history and state, and needs a sampler.
// Settings reads and writes settings and reads the capabilities; it takes no samples and writes no history.
enum class CoreRole { Resident, Settings };

struct CoreBridgeOptions {
    // Folder for settings.json, state.json and history.vtr (AppPaths::root()).
    std::filesystem::path dataDir;
    // Resident for the tray process. The elevated-mode helper reads start_at_login with Settings, so that it does not
    // sample the hardware, rewrite capabilities.json or open history while the resident may still run.
    CoreRole role = CoreRole::Resident;
};

// Clock values for vt_tick, sampled together.
struct TickClock {
    std::uint64_t monoMs = 0;       // GetTickCount64: counts from boot and never goes back
    std::int64_t wallMs = 0;        // Unix milliseconds from GetSystemTimeAsFileTime
    std::int32_t utcOffsetMin = 0;  // local time minus UTC in minutes, daylight saving included
};

// Samples the three clock values for Tick.
TickClock CurrentTickClock();

// The decimal and group separators of the user's locale, as the formatted texts use them.
struct LocaleSeparators {
    std::string decimal;
    std::string group;
};

// Where the resident process shows its indicators: the notification area (Tray) or the taskbar widget (Taskbar).
enum class DisplayMode { Tray, Taskbar };

// The settings that the resident process reads from settings.json (contracts.md, "settings.json").
struct SettingsSummary {
    // update_interval_s: 1 to 10 seconds.
    std::uint32_t updateIntervalS = 1;
    // start_at_login: the Run value must match it.
    bool startAtLogin = true;
    // crisp_icon: the 16 px pixel-master drawing of the tray icons (Windows only).
    bool crispIcon = false;
    // process_rows: the processes each panel's process card lists, 1 to 50 (default 4).
    std::size_t processRows = kDefaultProcessRows;
    // display_mode: "taskbar" gives Taskbar; any other value or a missing member gives Tray.
    DisplayMode displayMode = DisplayMode::Tray;
    // taskbar_position: "left" gives Left; any other value or a missing member gives Right.
    vitalis::WidgetSide taskbarPosition = vitalis::WidgetSide::Right;
};

// A view over the VtFrame that the core owns. See the lifetime rule in the header comment.
class FrameView {
public:
    explicit FrameView(const VtFrame& frame) : frame_(&frame) {}

    std::uint32_t revision() const { return frame_->revision; }
    // Changes when the layout must be read again with CoreBridge::Layout().
    std::uint32_t layoutRevision() const { return frame_->layout_revision; }
    std::uint32_t flags() const { return frame_->flags; }
    bool capabilitiesChanged() const { return (frame_->flags & VT_FRAME_CAPABILITIES_CHANGED) != 0; }
    bool stateDirty() const { return (frame_->flags & VT_FRAME_STATE_DIRTY) != 0; }
    std::span<const VtReading> readings() const { return std::span<const VtReading>(frame_->readings, frame_->count); }

private:
    const VtFrame* frame_;
};

// Owns a VtBuffer that the core wrote, and releases it exactly once when the guard is destroyed.
class BufferGuard {
public:
    BufferGuard() = default;
    ~BufferGuard() { Release(); }

    BufferGuard(BufferGuard&& other) noexcept : buffer_(std::exchange(other.buffer_, VtBuffer{nullptr, 0})) {}
    BufferGuard& operator=(BufferGuard&& other) noexcept
    {
        if (this != &other) {
            Release();
            buffer_ = std::exchange(other.buffer_, VtBuffer{nullptr, 0});
        }
        return *this;
    }

    BufferGuard(const BufferGuard&) = delete;
    BufferGuard& operator=(const BufferGuard&) = delete;

    // The out parameter for a core call. Pass it to one call on an empty guard.
    VtBuffer* Out() { return &buffer_; }

    // The bytes the core wrote, valid while this guard lives.
    std::string_view Text() const
    {
        if (buffer_.data == nullptr) {
            return {};
        }
        return std::string_view(reinterpret_cast<const char*>(buffer_.data), buffer_.len);
    }

private:
    void Release()
    {
        if (buffer_.data != nullptr) {
            vt_buffer_free(&buffer_);
            buffer_ = VtBuffer{nullptr, 0};
        }
    }

    VtBuffer buffer_{nullptr, 0};
};

class CoreBridge {
public:
    // Creates a resident core in options.dataDir. The number separators come from the user's
    // locale (GetLocaleInfoEx with LOCALE_NAME_USER_DEFAULT).
    // Returns nullopt when the ABI version does not match or vt_create fails; the reason goes to
    // log when one is given.
    static std::optional<CoreBridge> Create(const CoreBridgeOptions& options, Log* log = nullptr);

    // The separators of the user's locale (GetLocaleInfoEx with LOCALE_NAME_USER_DEFAULT). Used by Create
    // and on WM_SETTINGCHANGE "intl".
    static LocaleSeparators UserLocaleSeparators();

    CoreBridge(CoreBridge&& other) noexcept;
    CoreBridge& operator=(CoreBridge&& other) noexcept;
    CoreBridge(const CoreBridge&) = delete;
    CoreBridge& operator=(const CoreBridge&) = delete;
    ~CoreBridge();

    // Samples the core with CurrentTickClock(). Nullopt when the core refuses the tick.
    std::optional<FrameView> Tick();
    std::optional<FrameView> Tick(std::uint64_t monoMs, std::int64_t wallMs, std::int32_t utcOffsetMin);

    // VT_PAUSED flushes history and records a gap. Returns false on a failed call.
    bool SetActivity(VtActivity activity);
    // The open panel's module code, or nullopt when no panel is open.
    bool SetPanel(const std::optional<std::string>& module);
    // Separators used by the formatted texts; call it on WM_SETTINGCHANGE "intl".
    bool SetLocale(const std::string& decimalSep, const std::string& groupSep);

    // The tray layout (vt_layout). Nullopt when the call or the JSON fails.
    std::optional<vitalis::Layout> Layout();
    // The capabilities document (vt_capabilities). Nullopt when the call or the JSON fails.
    std::optional<vitalis::Capabilities> Capabilities();
    // The details of the open panel (vt_panel_details). Nullopt when no panel is open, the call fails or the JSON is rejected.
    std::optional<vitalis::PanelData> PanelDetails();
    // The history of series (vt_history_query). seriesCsv is a comma-separated list of series keys, rangeS the time
    // range in seconds and bars the number of buckets. Nullopt when the call or the binary response fails.
    std::optional<vitalis::HistoryResult> HistoryQuery(const std::string& seriesCsv, std::uint32_t rangeS, std::uint32_t bars);

    // True once per install (the first-run hint), then false. Also false when the call fails.
    bool TakeFirstRunHint();
    bool SettingsReload();
    // The settings document (vt_settings_get) reduced to SettingsSummary. Nullopt when the call or the JSON fails.
    std::optional<SettingsSummary> Settings();

    // Writes each pending core diagnostic line to log at Notice. Returns the number of lines written.
    std::size_t DiagnosticsDrain(Log& log);

    static std::uint32_t AbiVersion();
    static std::string CoreVersion();

private:
    CoreBridge(VtCore* core, Log* log) : core_(core), log_(log) {}
    void Destroy();

    VtCore* core_ = nullptr;
    Log* log_ = nullptr;
};

}  // namespace vitalis::host
