#include "TaskbarHost.h"

#include "CoreBridge.h"
#include "MessageWindow.h"
#include "Platform/Log.h"
#include "Platform/Strings.h"
#include "Platform/TooltipText.h"
#include "Platform/WidgetStyles.h"
#include "StringIds.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>

#include <algorithm>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

namespace vitalis::host {
namespace {

// Registry locations of the palette inputs (architecture Decision 11).
constexpr wchar_t kPersonalizeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr wchar_t kDwmKey[] = L"Software\\Microsoft\\Windows\\DWM";
// The Explorer accent of the taskbar with accent prevalence (StartColorMenu; ADR 0021, amendment of 2026-12-11).
constexpr wchar_t kExplorerAccentKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent";

// The DPI of a monitor at 100 percent, used when the window has no DPI yet.
constexpr UINT kDefaultDpi = 96;
// Alpha of the widget window when it is shown: the window is opaque apart from its 1/255 background.
constexpr std::uint8_t kOpaque = 255;
// Index of a layout slot that does not exist.
constexpr std::size_t kNotFound = static_cast<std::size_t>(-1);
// Retries from the tick of Start and of the watcher re-arm (T024): at most this many, cleared by a success.
constexpr std::uint32_t kMaxRecoveryRetries = 3;
// The bars of a mirrored disk item without a disk source: no data, so the chart shows only its track.
const vitalis::DiskBars kNoBars{};
// The pose of the window without a run: no offset, fully shown.
const vitalis::AnimationSample kRestPose{0, 0, kOpaque, true};
// The taskbar must be fully visible and stable for this long before the widget fades in (owner's decision of 2026-12-11).
constexpr std::int64_t kWidgetShowSettleMs = 150;

std::int64_t NowMs()
{
    return static_cast<std::int64_t>(GetTickCount64());
}

bool IsVertical(vitalis::TaskbarEdge edge)
{
    return edge == vitalis::TaskbarEdge::Left || edge == vitalis::TaskbarEdge::Right;
}

vitalis::PixelRect ToPixelRect(const RECT& rect)
{
    return vitalis::PixelRect{rect.left, rect.top, rect.right, rect.bottom};
}

vitalis::PixelRect ToPixelRect(const vitalis::ProbeRect& rect)
{
    return vitalis::PixelRect{rect.x, rect.y, rect.x + rect.width, rect.y + rect.height};
}

vitalis::RectPx ToRectPx(const RECT& rect)
{
    return vitalis::RectPx{static_cast<int>(rect.left), static_cast<int>(rect.top), static_cast<int>(rect.right),
                           static_cast<int>(rect.bottom)};
}

// The monitor rectangle (rcMonitor, not the work area) of a monitor. An empty rectangle when there is no monitor.
vitalis::RectPx MonitorRectOf(HMONITOR monitor)
{
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (monitor == nullptr || !GetMonitorInfoW(monitor, &info)) {
        return vitalis::RectPx{};
    }
    return ToRectPx(info.rcMonitor);
}

// Reads a DWORD value of HKCU. False when the value is missing or is not a DWORD.
bool ReadCurrentUserDword(const wchar_t* subKey, const wchar_t* name, DWORD& value)
{
    DWORD size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, subKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS;
}

// The palette inputs of the system settings (architecture Decision 11). A missing value keeps the default of the input.
vitalis::TaskbarPaletteInput ReadPaletteInput()
{
    vitalis::TaskbarPaletteInput input;
    DWORD value = 0;
    if (ReadCurrentUserDword(kPersonalizeKey, L"SystemUsesLightTheme", value)) {
        input.systemUsesLightTheme = value != 0;
    }
    if (ReadCurrentUserDword(kPersonalizeKey, L"ColorPrevalence", value)) {
        input.accentOnTaskbar = value != 0;
    }
    // The accent of the taskbar with accent prevalence is StartColorMenu, stored as 0xAABBGGRR. The DWM AccentColor, in the same
    // order, is the fallback when StartColorMenu is missing or not a DWORD.
    if (ReadCurrentUserDword(kExplorerAccentKey, L"StartColorMenu", value) ||
        ReadCurrentUserDword(kDwmKey, L"AccentColor", value)) {
        input.accent = vitalis::AccentOfAbgr(value);
    }
    return input;
}

// UTF-8 text to UTF-16. Empty for empty or invalid input.
std::wstring ToWide(std::string_view text)
{
    if (text.empty()) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), length, out.data(), size);
    return out;
}

// The text of a NUL-terminated field of at most max bytes, as the tray reads the texts of a reading.
std::string_view FieldText(const char* text, std::size_t max)
{
    std::size_t length = 0;
    while (length < max && text[length] != '\0') {
        ++length;
    }
    return std::string_view(text, length);
}

// The drawing kind of a widget item for a style of the drawing table (WidgetStyles.h).
vitalis::WidgetItemKind KindOf(vitalis::StyleKind style)
{
    switch (style) {
    case vitalis::StyleKind::Text:
        return vitalis::WidgetItemKind::Text;
    case vitalis::StyleKind::Glyph:
        return vitalis::WidgetItemKind::Glyph;
    case vitalis::StyleKind::Ring:
        return vitalis::WidgetItemKind::Ring;
    case vitalis::StyleKind::AreaChart:
        return vitalis::WidgetItemKind::Area;
    case vitalis::StyleKind::MirroredChart:
        return vitalis::WidgetItemKind::MirroredArea;
    case vitalis::StyleKind::FusedNetwork:
        return vitalis::WidgetItemKind::FusedNetwork;
    }
    return vitalis::WidgetItemKind::Text;
}

// The glyph of a module code (contracts.md, "Glyph": cpu, gpu, memory, disk, network and sensors for tmp). Other modules get
// the cpu glyph.
vitalis::GlyphId GlyphOf(std::string_view module)
{
    if (module == "gpu") {
        return vitalis::GlyphId::Gpu;
    }
    if (module == "mem") {
        return vitalis::GlyphId::Memory;
    }
    if (module == "disk") {
        return vitalis::GlyphId::Disk;
    }
    if (module == "net") {
        return vitalis::GlyphId::Network;
    }
    if (module == "tmp") {
        return vitalis::GlyphId::Sensors;
    }
    return vitalis::GlyphId::Cpu;
}

// True for the two network indicators, whose values are rates (the unit letter follows the tray text).
bool IsRateIndicator(std::string_view indicator)
{
    return indicator == "net.up" || indicator == "net.down";
}

// The drawn state of a rule state: the renderer's state of a value.
vitalis::WidgetItemState WidgetStateOfRule(vitalis::RuleItemState state)
{
    switch (state) {
    case vitalis::RuleItemState::Normal:
        return vitalis::WidgetItemState::Normal;
    case vitalis::RuleItemState::Warning:
        return vitalis::WidgetItemState::Warning;
    case vitalis::RuleItemState::Critical:
        return vitalis::WidgetItemState::Critical;
    case vitalis::RuleItemState::Unavailable:
        return vitalis::WidgetItemState::Unavailable;
    }
    return vitalis::WidgetItemState::Unavailable;
}

// The string id of a text key of the widget. These are the keys and ids of the tray's texts (TrayHost's ResourceTrayText), so
// the tray and the widget read the same strings. Nothing for an unknown key, which gives an empty text as in the tray.
std::optional<unsigned> TextIdOf(std::string_view key)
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
    };
    for (const Pair& pair : kPairs) {
        if (pair.key == key) {
            return pair.id;
        }
    }
    return std::nullopt;
}

// The text of a key in the language of the widget, or an empty text for an unknown key.
std::wstring TextOf(std::string_view key, LANGID language)
{
    const std::optional<unsigned> id = TextIdOf(key);
    if (!id) {
        return {};
    }
    return LoadStringForLanguage(*id, language);
}

// True when two readings of one slot have the same texts and state: the value, the tooltip and the state depend on these only.
bool SameReadingText(const VtReading& a, const VtReading& b)
{
    return a.state == b.state && a.unit_letter == b.unit_letter &&
           FieldText(a.tray_text, sizeof(a.tray_text)) == FieldText(b.tray_text, sizeof(b.tray_text)) &&
           FieldText(a.long_text, sizeof(a.long_text)) == FieldText(b.long_text, sizeof(b.long_text));
}

// The reading of a slot in the frame, or null when the frame has none for it.
const VtReading* FindReading(std::span<const VtReading> readings, std::uint16_t slot)
{
    for (const VtReading& reading : readings) {
        if (reading.slot == slot) {
            return &reading;
        }
    }
    return nullptr;
}

// The placed form of an item by its index in items_, or null when the item is not placed.
const vitalis::WidgetSlot* FindPlaced(const vitalis::PlacementResult& placement, std::size_t index)
{
    for (std::size_t k = 0; k < placement.count; ++k) {
        if (placement.slots[k].index == index) {
            return &placement.slots[k];
        }
    }
    return nullptr;
}

// True when two placements draw the same items at the same places.
bool SamePlacement(const vitalis::PlacementResult& a, const vitalis::PlacementResult& b)
{
    if (a.count != b.count) {
        return false;
    }
    for (std::size_t k = 0; k < a.count; ++k) {
        const vitalis::WidgetSlot& x = a.slots[k];
        const vitalis::WidgetSlot& y = b.slots[k];
        if (x.index != y.index || x.compact != y.compact || x.rect.left != y.rect.left || x.rect.top != y.rect.top ||
            x.rect.right != y.rect.right || x.rect.bottom != y.rect.bottom) {
            return false;
        }
    }
    return true;
}

// True when two accessibility lists give the same indicators, keys, names and rectangles, in the same order.
bool SameAccessibleItems(const std::vector<AccessibleItem>& a, const std::vector<AccessibleItem>& b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        const AccessibleItem& x = a[i];
        const AccessibleItem& y = b[i];
        if (x.slot != y.slot || x.name != y.name || x.key != y.key || x.rect.left != y.rect.left || x.rect.top != y.rect.top ||
            x.rect.right != y.rect.right || x.rect.bottom != y.rect.bottom) {
            return false;
        }
    }
    return true;
}

// True when two appbar reads give the same validity, edge, rectangle, auto-hide state and hidden state.
bool SameAppBar(const AppBarInfo& a, const AppBarInfo& b)
{
    return a.valid == b.valid && a.edge == b.edge && a.autoHide == b.autoHide && a.hidden == b.hidden &&
           EqualRect(&a.rect, &b.rect) != FALSE;
}

// Pushes the sample of one row into its chart series. Network rows push their rate in bytes per second; any other row pushes
// its level (percent or temperature, 0 to 1). The rules of SanitizeSample (TaskbarRules.h) apply: NaN and infinity give zero.
void PushSample(vitalis::WidgetSeries& series, const VtReading& reading, bool network)
{
    series.Push(vitalis::SanitizeSample(network ? reading.value : reading.level, network));
}

// The row of a layout slot: its slot, and the tooltip name key of its indicator.
WidgetItemRow RowOf(const vitalis::LayoutSlot& slot)
{
    WidgetItemRow row;
    row.slot = slot.slot;
    row.nameKey = vitalis::NameKey(slot);
    return row;
}

// The rule state of a drawn item: the state of its one row, or for a fused item the worse of its two rows (FusedState). A
// row without a reading does not make the item unavailable: the item is unavailable only when both of its rows are, and then
// the renderer dims it.
vitalis::RuleItemState ItemStateOf(const WidgetItem& item)
{
    if (item.spec.kind != vitalis::WidgetItemKind::FusedNetwork) {
        return item.rows[0].state;
    }
    return vitalis::FusedState(item.rows[0].state, item.rows[1].state);
}

// One item for one layout slot. The spec gets its label and values in SpecOf, when it is measured or drawn.
WidgetItem MakeItem(const vitalis::LayoutSlot& slot, vitalis::WidgetItemKind kind, bool chart)
{
    WidgetItem item;
    item.slot = slot.slot;
    item.module = slot.module;
    item.indicator = slot.indicator;
    item.label = ToWide(slot.label);
    item.spec.kind = kind;
    item.spec.chart = chart;
    item.glyph = GlyphOf(vitalis::ModuleOf(slot));
    item.alertColor = slot.alertColor;
    item.rows[0] = RowOf(slot);
    return item;
}

}  // namespace

std::optional<vitalis::HistoryResult> CoreHistoryQuery::Query(const std::string& seriesCsv, std::uint32_t rangeS,
                                                              std::uint32_t bars)
{
    if (core == nullptr) {
        return std::nullopt;
    }
    return core->HistoryQuery(seriesCsv, rangeS, bars);
}

TaskbarHost::TaskbarHost(HWND messageWindow, ITaskbarHostDelegate& delegate, Log* log)
    : messageWindow_(messageWindow), delegate_(delegate), log_(log)
{
    items_.reserve(vitalis::kMaxWidgetItems);
}

TaskbarHost::~TaskbarHost()
{
    Stop();
}

bool TaskbarHost::Start(CoreBridge& core)
{
    if (started_) {
        return true;
    }

    // One single-threaded Direct2D factory and one shared DirectWrite factory, made once for the widget (architecture Decision 12).
    // They are made before the window, which draws with the Direct2D factory (T002).
    const HRESULT dwriteResult = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                                     reinterpret_cast<IUnknown**>(dwrite_.ReleaseAndGetAddressOf()));
    const HRESULT d2dResult = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr,
                                                reinterpret_cast<void**>(d2d_.ReleaseAndGetAddressOf()));
    if (FAILED(dwriteResult) || FAILED(d2dResult)) {
        Teardown();
        if (log_ != nullptr) {
            log_->log(LogLevel::Error, "taskbar widget: the DirectWrite or Direct2D factory could not be created");
        }
        return false;
    }

    window_ = std::make_unique<TaskbarWidgetWindow>();
    if (!window_->Create(*this, log_, d2d_.Get())) {
        Teardown();
        if (log_ != nullptr) {
            log_->log(LogLevel::Error, "taskbar widget window could not be created");
        }
        return false;
    }

    // The UI Automation provider of the widget: it answers WM_GETOBJECT of the window and receives the invokes of its items.
    accessible_ = std::make_unique<TaskbarWidgetAccessibility>(window_->Hwnd(), *this);
    window_->SetAccessibility(accessible_.get());
    // The language of the widget texts: the same choice as the tray makes when it starts.
    language_ = SystemLanguage();
    ResolveTexts();
    renderer_ = std::make_unique<vitalis::WidgetRenderer>(dwrite_.Get(), d2d_.Get());

    UpdateDpi();
    ReadPalette();

    // The appbar and the WinEvent hooks. Without the watcher the taskbar rectangle is unknown, so the widget is unavailable.
    watcher_ = std::make_unique<TaskbarWatcher>(messageWindow_, TaskbarAppBarMessage(), *this, log_);
    if (!watcher_->Start()) {
        OnTaskbarRectMissing();
    }
    // The window is owned by the taskbar so it stays above it while the Start menu is open (ADR 0021).
    if (window_) {
        window_->AttachToTaskbar(FindWindowW(L"Shell_TrayWnd", nullptr));
    }

    // The UI Automation probe thread. Its first snapshot arrives as a wake-up message. Without the thread the probe fails, and
    // the state reaches unavailable after 3 s.
    probe_ = std::make_unique<TaskbarProbe>(messageWindow_, TaskbarProbeMessage(), log_);
    if (!probe_->Start()) {
        OnProbeFailed(NowMs());
    }

    if (const std::optional<vitalis::Layout> layout = core.Layout()) {
        RebuildItems(*layout);
    }
    // The frame's layout revision is not known here, so the first ApplyFrame reads the layout once more.
    layoutRead_ = false;

    started_ = true;
    startRetries_ = 0;
    UpdateApplicationIcon();
    // The foreground window at start gives no event, so the fullscreen rule is read once here (T076).
    EvaluateFullscreen(GetForegroundWindow());
    if (log_ != nullptr) {
        log_->log(LogLevel::Info, "taskbar host started");
    }
    return true;
}

void TaskbarHost::Stop()
{
    if (started_) {
        started_ = false;
        if (log_ != nullptr) {
            log_->log(LogLevel::Info, "taskbar host stopped");
        }
    }
    // The watch timer stops while the window still exists; the follow of the taskbar ends with the widget.
    if (window_) {
        window_->StopWatchTimer();
    }
    watchTimerOn_ = false;
    followTaskbar_ = false;
    Teardown();
}

void TaskbarHost::Teardown()
{
    // A run in progress is dropped first: its timer belongs to the window, which goes below.
    CancelAnimation();
    // The window lets go of the accessibility object first, then the object disconnects its providers.
    if (window_) {
        window_->SetAccessibility(nullptr);
    }
    if (accessible_) {
        accessible_->Disconnect();
        accessible_.reset();
    }
    accessibleSent_.clear();
    accessibleNext_.clear();
    history_.core = nullptr;

    // The probe stops first, then the watcher removes the appbar and the hooks, then the window goes.
    probe_.reset();
    watcher_.reset();
    window_.reset();
    renderer_.reset();
    d2d_.Reset();
    dwrite_.Reset();

    placer_ = vitalis::WidgetPlacer{};
    placement_ = vitalis::PlacementResult{};
    gate_ = vitalis::SnapshotGate{};
    lastSnapshot_ = ProbeSnapshot{};
    hasSnapshot_ = false;
    placedBar_ = AppBarInfo{};
    placementValid_ = false;
    taskbarRectMissing_ = false;
    bar_ = AppBarInfo{};
    span_ = vitalis::FreeSpan{};
    taskbarHidden_ = false;
    fullscreenHidden_ = false;
    fullscreenRule_ = vitalis::FullscreenRule{};
    items_.clear();
    layoutRead_ = false;
    presented_ = false;
    presentedPlacement_ = vitalis::PlacementResult{};
    presentedWidth_ = 0;
    presentedHeight_ = 0;
    drawFailed_ = false;
    watcherRetries_ = 0;
    state_ = vitalis::WidgetState{};
}

void TaskbarHost::ApplyFrame(CoreBridge& core, const FrameView& frame)
{
    if (!started_) {
        // The window or a factory could not be made (T024): Start is tried again from the tick, at most kMaxRecoveryRetries
        // times. Start logs its own reason; each failed retry is logged here as well.
        if (startRetries_ < kMaxRecoveryRetries) {
            ++startRetries_;
            if (!Start(core) && log_ != nullptr) {
                log_->log(LogLevel::Error, "taskbar host: start retry failed");
            }
        }
        return;
    }
    // The disk history is asked through this bridge, which is the one that gave this frame.
    history_.core = &core;

    // Cheap recovery checks, with no timer (T024): a probe thread that died is started again (the probe bounds its restarts),
    // and a watcher that could not re-arm after TaskbarCreated tries again, at most kMaxRecoveryRetries times.
    if (probe_ && !probe_->Alive()) {
        probe_->RequestProbe();
    }
    if (watcher_ && watcher_->NeedsRestart() && watcherRetries_ < kMaxRecoveryRetries) {
        ++watcherRetries_;
        watcher_->OnTaskbarCreated();
        if (!watcher_->NeedsRestart()) {
            watcherRetries_ = 0;
        }
        RecomputePlacement();
    }

    // The layout is read when the frame's revision moved, or once after Start. A failed read is not made again before the
    // revision moves (T036).
    const std::uint32_t revision = frame.layoutRevision();
    if (!layoutRead_ || revision != layoutRevision_) {
        layoutRead_ = true;
        layoutRevision_ = revision;
        if (const std::optional<vitalis::Layout> layout = core.Layout()) {
            RebuildItems(*layout);
            // The items changed, so the placement made for the old items is replaced now (its indexes refer to items_).
            RecomputePlacement();
        }
    }
    // The time-based rules of the widget state (the 3 s probe failure and the 1 s restore) settle on every tick.
    state_.Tick(NowMs());
    // While the placer waits out a restore, the placement runs again on each tick, so the restore completes without a timer (T001).
    if (placer_.RestorePending()) {
        RecomputePlacement();
    }
    UpdateApplicationIcon();
    // The samples and texts of every item are taken on every tick, also while the widget is hidden.
    UpdateItems(frame);
    // The window is drawn again only when it must change: it is shown or hidden now, or an item changed while it is shown.
    // While an auto-hide run is active, its timer draws the window, and the content is drawn when the run ends. After a failed
    // draw the tick does not draw again: a change of the layout, the placement or the visibility draws (T036).
    const bool wants = WantsShown();
    if (!wants) {
        drawFailed_ = false;
    }
    if (window_ && !animation_.Active() && !drawFailed_ && (wants != window_->IsVisible() || (wants && AnyDirty()))) {
        Redraw();
    }
    // Once per tick the hidden state is read again, so a missed event cannot leave the widget in the wrong state for more than
    // a tick.
    if (watcher_) {
        const AppBarInfo bar = watcher_->ReadAppBar();
        if (bar.valid && bar.hidden != taskbarHidden_) {
            RecomputePlacement();
        }
    }
    UpdateWatchTimer();
}

bool TaskbarHost::IsStarted() const
{
    return started_;
}

bool TaskbarHost::StartFailed() const
{
    return vitalis::TaskbarStartFailed(started_, startRetries_, kMaxRecoveryRetries);
}

void TaskbarHost::SetPosition(vitalis::WidgetSide side)
{
    if (side == position_) {
        return;
    }
    position_ = side;
    // The placement made for the old side no longer stands, so the next one is computed again.
    placementValid_ = false;
    if (started_) {
        RecomputePlacement();
    }
}

void TaskbarHost::OnProbeFailed(std::int64_t nowMs)
{
    state_.OnProbeFailed(nowMs);
    UpdateApplicationIcon();
}

void TaskbarHost::OnFullscreen(bool fullscreen)
{
    if (fullscreen == fullscreenHidden_) {
        return;
    }
    fullscreenHidden_ = fullscreen;
    state_.OnFullscreen(fullscreen);
    UpdateApplicationIcon();
    if (fullscreen) {
        // The widget draws nothing while the rule hides it, so an auto-hide run in progress is dropped.
        CancelAnimation();
    } else {
        // The widget shows again at once, and every item is drawn again.
        MarkAllDirty();
    }
    Redraw();
    // Called once per real change (the guard above): App shows the per-indicator tray icons while the widget is hidden.
    delegate_.OnWidgetFullscreenChanged(fullscreen);
}

void TaskbarHost::OnTaskbarRectMissing()
{
    state_.OnTaskbarRectMissing();
    UpdateApplicationIcon();
}

void TaskbarHost::OnTaskbarCreated()
{
    state_.OnTaskbarCreated();
    UpdateApplicationIcon();
    if (!started_) {
        return;
    }
    // Explorer restarted: the appbar and the hooks register again, and a fresh snapshot follows at once. The retries of the
    // recovery checks start again with the new Explorer (T024).
    watcherRetries_ = 0;
    if (watcher_) {
        watcher_->OnTaskbarCreated();
    }
    // The window is owned by the taskbar so it stays above it while the Start menu is open (ADR 0021).
    if (window_) {
        window_->AttachToTaskbar(FindWindowW(L"Shell_TrayWnd", nullptr));
    }
    if (probe_) {
        probe_->RequestProbe();
    }
    RecomputePlacement();
}

void TaskbarHost::OnAppBarCallback(WPARAM wParam, LPARAM lParam)
{
    if (watcher_) {
        watcher_->OnAppBarMessage(wParam, lParam);
    }
}

void TaskbarHost::OnProbeWake()
{
    if (!probe_) {
        return;
    }
    // The newest snapshot is taken here; null when an earlier wake-up already took it or the probe is stopped. The host owns the
    // snapshot from this call on, and it is freed when it is dropped and when it has been used.
    const std::unique_ptr<ProbeSnapshot> snapshot = probe_->Take();
    if (!snapshot || !started_) {
        return;
    }
    const bool newer = gate_.Accept(snapshot->sequence);
    switch (vitalis::ProbeEffectOf(newer, snapshot->status, taskbarHidden_)) {
    case vitalis::ProbeEffect::Ignore:
        // An older snapshot, or a failure while the taskbar is hidden: the tree may be reduced then, and the last snapshot stays.
        return;
    case vitalis::ProbeEffect::CountFailure:
        state_.OnProbeFailed(NowMs());
        UpdateApplicationIcon();
        return;
    case vitalis::ProbeEffect::Accept:
        break;
    }

    // A snapshot with the same rectangles as the last accepted one, and an appbar read equal to the one of the last placement,
    // places the same items: the placement is kept and not computed again (T010). The first placement and every placement after
    // a layout change are computed.
    const bool sameRects = hasSnapshot_ && vitalis::SameProbeLayout(lastSnapshot_, *snapshot);
    lastSnapshot_ = *snapshot;
    hasSnapshot_ = true;
    // The probe result is applied without the application icon, which is decided once after the placement (T027).
    state_.OnProbeOk(NowMs());
    if (sameRects && placementValid_ && watcher_ && SameAppBar(watcher_->ReadAppBar(), placedBar_)) {
        UpdateApplicationIcon();
        return;
    }
    RecomputePlacement();
}

void TaskbarHost::OnColorsChanged()
{
    ReadPalette();
    // The palette is new, so every item is drawn again in the next draw.
    MarkAllDirty();
    Redraw();
}

void TaskbarHost::OnDisplayOrDpiChanged()
{
    if (!started_) {
        return;
    }
    // The cached appbar results are dropped, and the placement is computed again even when the appbar read is the same, because
    // the DPI changed too.
    if (watcher_) {
        watcher_->InvalidateAppBar();
    }
    placementValid_ = false;
    UpdateDpi();
    if (probe_) {
        probe_->RequestProbe();
    }
    RecomputePlacement();
}

void TaskbarHost::OnWidgetLeftUp(POINT screen)
{
    // A click on an item opens its panel: the item's first slot, with the item rectangle in screen pixels as the anchor.
    const std::optional<vitalis::HitResult> hit = HitAt(screen);
    if (!hit || hit->index >= items_.size()) {
        return;
    }
    delegate_.OnWidgetSelect(items_[hit->index].slot, ScreenRectOf(hit->rect));
}

void TaskbarHost::OnWidgetRightUp(POINT screen)
{
    // A right click opens the context menu at the click, as the tray's right click does.
    delegate_.OnWidgetContextMenu(screen);
}

void TaskbarHost::OnWidgetContextMenu(POINT screen)
{
    POINT anchor = screen;
    // A request from the keyboard may carry (-1, -1): the center of the window is the anchor then.
    if (screen.x == -1 && screen.y == -1 && window_) {
        RECT rect{};
        if (GetWindowRect(window_->Hwnd(), &rect)) {
            anchor = POINT{(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
        }
    }
    delegate_.OnWidgetContextMenu(anchor);
}

void TaskbarHost::OnAccessibleInvoke(std::uint16_t slot)
{
    // The same path as a left click on the slot: the panel opens with the rectangle of the item as its anchor.
    if (!WantsShown() || !bar_.valid) {
        return;
    }
    for (std::size_t index = 0; index < items_.size(); ++index) {
        const WidgetItem& item = items_[index];
        if (item.slot != slot && item.slot2 != slot) {
            continue;
        }
        if (const vitalis::WidgetSlot* placed = FindPlaced(placement_, index)) {
            delegate_.OnWidgetSelect(slot, ScreenRectOf(placed->rect));
        }
        return;
    }
}

void TaskbarHost::OnWidgetTimer()
{
    if (!window_) {
        return;
    }
    if (!animation_.Active()) {
        // No run is left, so the timer has nothing to do.
        window_->StopAnimationTimer();
        return;
    }
    if (!presented_) {
        // The window has no content to fade: the run is dropped and the widget is drawn as its state says.
        CancelAnimation();
        Redraw();
        return;
    }
    pose_ = animation_.Sample(NowMs());
    if (pose_.done) {
        FinishAnimation();
        return;
    }
    if (!PresentPose(presentedTopLeft_)) {
        HideWidget();
    }
}

void TaskbarHost::OnWidgetWatchTimer()
{
    if (!started_ || !watcher_) {
        return;
    }
    const AppBarInfo bar = watcher_->ReadAppBar();
    // The taskbar left or came back and no event said so yet: the placement path runs the hide or the show.
    if (bar.valid && bar.hidden != taskbarHidden_) {
        RecomputePlacement();
    }
}

void TaskbarHost::OnTaskbarMoved()
{
    // The location or the z-order of Shell_TrayWnd changed: the widget follows its appbar. ComputePlacement reads the auto-hide
    // state. The widget window is owned by the taskbar, so it stays above it without a call here. The call that was made on every move
    // blocked the UI thread for 30 to 80 ms while Explorer slid the taskbar (cross-process owner), which delayed the hide.
    RecomputePlacement();
}

void TaskbarHost::OnForegroundChanged(HWND foreground)
{
    // The fullscreen rule reads the new foreground window. The widget is owned by the taskbar window, so it needs no raise
    // here: a raise put it over the context menu.
    EvaluateFullscreen(foreground);
}

void TaskbarHost::OnForegroundMoved(HWND foreground)
{
    EvaluateFullscreen(foreground);
}

void TaskbarHost::OnAppBarNotify(UINT notifyCode, LPARAM lParam)
{
    switch (notifyCode) {
    case ABN_POSCHANGED:
    case ABN_STATECHANGE:
        // The position or the auto-hide state of the taskbar changed. ComputePlacement reads both and runs the fade.
        RecomputePlacement();
        break;
    case ABN_FULLSCREENAPP:
        // Source 3 of the fullscreen rule: a full-screen app opened (lParam true) or closed. The widget state follows the rule.
        if (log_ != nullptr) {
            log_->log(LogLevel::Info, lParam != 0 ? "taskbar widget: appbar fullscreen on" : "taskbar widget: appbar fullscreen off");
        }
        fullscreenRule_.OnAppBarFullscreen(lParam != 0);
        OnFullscreen(fullscreenRule_.Hidden());
        break;
    default:
        break;
    }
}

void TaskbarHost::UpdateApplicationIcon()
{
    // The rule is ApplicationIconWanted (TaskbarRules.h): wanted while the widget starts, and in the phases that name it. In the
    // hidden phases it is wanted only when the state shows it, so the icon is never wanted while the widget is hidden for fullscreen.
    const bool wanted = vitalis::ApplicationIconWanted(state_.Phase(), state_.ShowsApplicationIcon());
    if (wanted == applicationIconWanted_) {
        return;
    }
    applicationIconWanted_ = wanted;
    delegate_.OnWidgetApplicationIconWanted(wanted);
}

void TaskbarHost::UpdateDpi()
{
    const UINT dpi = window_ ? GetDpiForWindow(window_->Hwnd()) : 0;
    dpi_ = dpi != 0 ? dpi : kDefaultDpi;
}

void TaskbarHost::ReadPalette()
{
    palette_ = vitalis::MakeTaskbarPalette(ReadPaletteInput());
}

void TaskbarHost::ResolveTexts()
{
    tooltipFormat_ = TextOf("tooltip.format", language_);
    for (std::size_t code = 0; code < stateWords_.size(); ++code) {
        stateWords_[code] = TextOf(vitalis::StateKey(static_cast<std::uint8_t>(code)), language_);
    }
}

void TaskbarHost::RebuildItems(const vitalis::Layout& layout)
{
    items_.clear();
    // net.up and net.down are one fused item at the place of the first of them, when both are in the layout (contracts.md).
    std::size_t upIndex = kNotFound;
    std::size_t downIndex = kNotFound;
    for (std::size_t i = 0; i < layout.slots.size(); ++i) {
        if (layout.slots[i].indicator == "net.up" && upIndex == kNotFound) {
            upIndex = i;
        } else if (layout.slots[i].indicator == "net.down" && downIndex == kNotFound) {
            downIndex = i;
        }
    }
    const bool fused = upIndex != kNotFound && downIndex != kNotFound;
    const std::size_t firstNet = fused ? std::min(upIndex, downIndex) : kNotFound;

    for (std::size_t i = 0; i < layout.slots.size() && items_.size() < vitalis::kMaxWidgetItems; ++i) {
        const vitalis::LayoutSlot& slot = layout.slots[i];
        if (fused && i == firstNet) {
            const std::size_t secondIndex = i == upIndex ? downIndex : upIndex;
            // The fused item has the mirrored chart unless the network style is text.
            const bool chart = vitalis::ResolveStyle(slot.module, slot.style) != vitalis::StyleKind::Text;
            WidgetItem item = MakeItem(slot, vitalis::WidgetItemKind::FusedNetwork, chart);
            item.slot2 = layout.slots[secondIndex].slot;
            // Row 0 is the upload and row 1 the download, whichever of the two comes first in the layout.
            item.rows[0] = RowOf(layout.slots[upIndex]);
            item.rows[1] = RowOf(layout.slots[downIndex]);
            // Both network charts hold rates, which the series scale on a common scale (T008): they keep their raw values.
            item.series.SetRawScaled(true);
            item.series2.SetRawScaled(true);
            items_.push_back(std::move(item));
            continue;
        }
        if (fused && (i == upIndex || i == downIndex)) {
            // The second network slot is drawn by the fused item.
            continue;
        }
        const vitalis::WidgetItemKind kind = KindOf(vitalis::ResolveStyle(slot.module, slot.style));
        WidgetItem item = MakeItem(slot, kind, true);
        if (IsRateIndicator(slot.indicator)) {
            item.series.SetRawScaled(true);
        }
        // A mirrored disk chart reads the history of its volume. A disk without a volume id has no source and is drawn without data.
        if (kind == vitalis::WidgetItemKind::MirroredArea && !slot.diskId.empty()) {
            item.disk = std::make_unique<vitalis::DiskMirrorSource>(history_, slot.diskId);
        }
        items_.push_back(std::move(item));
    }
    // The tooltip names of the indicators are resolved for the language here (T033); the language is fixed at Start.
    for (WidgetItem& item : items_) {
        for (WidgetItemRow& row : item.rows) {
            row.name = TextOf(row.nameKey, language_);
        }
    }
    // The placement made for the old items is no longer valid (T010).
    placementValid_ = false;
}

vitalis::ItemSpec TaskbarHost::SpecOf(const WidgetItem& item) const
{
    vitalis::ItemSpec spec = item.spec;
    spec.label = item.label;
    spec.value = item.rows[0].value;
    spec.secondValue = item.rows[1].value;
    return spec;
}

vitalis::WidgetItemDraw TaskbarHost::DrawOf(const WidgetItem& item, bool compact) const
{
    vitalis::WidgetItemDraw draw;
    draw.spec = SpecOf(item);
    draw.state = WidgetStateOfRule(ItemStateOf(item));
    draw.glyph = item.glyph;
    draw.alertColor = item.alertColor;
    draw.compact = compact;
    draw.networkRates = item.spec.kind == vitalis::WidgetItemKind::Area && IsRateIndicator(item.indicator);
    draw.series = &item.series;
    draw.series2 = &item.series2;
    if (item.spec.kind == vitalis::WidgetItemKind::MirroredArea) {
        draw.writeBars = item.disk ? &item.disk->WriteBars() : &kNoBars;
        draw.readBars = item.disk ? &item.disk->ReadBars() : &kNoBars;
    }
    draw.scale = static_cast<float>(dpi_) / static_cast<float>(kDefaultDpi);
    return draw;
}

void TaskbarHost::RecomputePlacement()
{
    ComputePlacement();
    // The application icon is decided once per placement, after the placement (T027).
    UpdateApplicationIcon();
    UpdateWatchTimer();
}

void TaskbarHost::ComputePlacement()
{
    if (!started_ || !watcher_ || !renderer_) {
        return;
    }
    const AppBarInfo bar = watcher_->ReadAppBar();
    // The read that this placement is made from (T010). It is kept also while the taskbar is hidden.
    placedBar_ = bar;
    placementValid_ = true;
    // Auto-hide comes first. While the taskbar is hidden, the placement of the last shown taskbar is kept: nothing is placed
    // from a hidden rectangle, and a missing rectangle does not make the widget unavailable.
    if (bar.valid) {
        UpdateAutoHide(bar);
    }
    if (taskbarHidden_) {
        // Each move of the hiding taskbar also advances the fade-out, as a late WM_TIMER would leave it on screen.
        if (animation_.Active()) {
            OnWidgetTimer();
        }
        return;
    }
    if (!bar.valid) {
        // The taskbar rectangle cannot be read: the widget is unavailable (architecture Decision 9).
        bar_ = AppBarInfo{};
        placement_ = vitalis::PlacementResult{};
        taskbarRectMissing_ = true;
        state_.OnTaskbarRectMissing();
        Redraw();
        return;
    }
    // The first valid read after a missing one: the probe is asked again (T026), and the fullscreen rule is read again (T004).
    const bool barBecameValid = !bar_.valid;
    const bool rectReadAgain = taskbarRectMissing_;
    taskbarRectMissing_ = false;
    bar_ = bar;
    if (rectReadAgain && probe_) {
        probe_->RequestProbe();
    }
    UpdateDpi();
    if (barBecameValid) {
        EvaluateFullscreen(GetForegroundWindow());
    }
    if (!hasSnapshot_) {
        placement_ = vitalis::PlacementResult{};
        Redraw();
        return;
    }

    // The side in effect for the last snapshot. A new side starts the placer again, so the items do not wait for the restore
    // delay after the move.
    const vitalis::WidgetSide side = vitalis::SideInEffect(position_, lastSnapshot_.centered);
    if (side != side_) {
        side_ = side;
        placer_ = vitalis::WidgetPlacer{};
    }

    const vitalis::PixelRect taskbar = ToPixelRect(bar.rect);
    vitalis::ProbeRects rects;
    rects.taskAreaEnd = ToPixelRect(lastSnapshot_.appAreaRect);
    rects.trayStart = ToPixelRect(lastSnapshot_.trayStartRect);
    rects.start = ToPixelRect(lastSnapshot_.startRect);
    rects.widgets = ToPixelRect(lastSnapshot_.widgetsRect);
    span_ = vitalis::ComputeFreeSpan(bar.edge, taskbar, rects, dpi_, side_);
    if (!span_.valid) {
        // The inputs give no room: no item fits, and the widget is empty.
        placement_ = vitalis::PlacementResult{};
        state_.OnItemsFit(0, NowMs());
        Redraw();
        return;
    }

    // The placer frames the items from the left (or top) end of the taskbar, in DIP; the span runs along the main axis. On the
    // Left side the items stack from the span's begin; on the Right side they end at its end, next to the tray.
    const bool vertical = IsVertical(bar.edge);
    const long mainOriginPx = vertical ? bar.rect.top : bar.rect.left;
    vitalis::PlacementInput input;
    input.spanBegin = vitalis::PxToDip(span_.begin - mainOriginPx, dpi_);
    input.spanEnd = vitalis::PxToDip(span_.end - mainOriginPx, dpi_);
    input.thickness = vitalis::PxToDip(vitalis::TaskbarThickness(bar.edge, taskbar), dpi_);
    input.vertical = vertical;
    input.fromBegin = side_ == vitalis::WidgetSide::Left;
    input.itemCount = std::min(items_.size(), vitalis::kMaxWidgetItems);
    // The measure needs the value text of every item, so the texts are built here, also for the items not placed.
    for (WidgetItem& item : items_) {
        BuildTexts(item);
    }
    for (std::size_t i = 0; i < input.itemCount; ++i) {
        const vitalis::ItemSpec spec = SpecOf(items_[i]);
        const vitalis::ItemMeasure full = vitalis::MeasureItem(spec, renderer_->TextMeasure(), false);
        const vitalis::ItemMeasure compact = vitalis::MeasureItem(spec, renderer_->TextMeasure(), true);
        input.items[i].width = full.width;
        input.items[i].height = full.height;
        input.items[i].compactWidth = compact.width;
        input.items[i].compactHeight = compact.height;
    }
    const std::int64_t now = NowMs();
    placement_ = placer_.Place(input, now);
    // The placer has waited its own restore delay, so the state takes the fit at once: the restore waits one second in total (T003).
    state_.OnItemsFitSettled(static_cast<std::uint32_t>(placement_.count), now);
    Redraw();
}

void TaskbarHost::UpdateItems(const FrameView& frame)
{
    const std::span<const VtReading> readings = frame.readings();
    const bool shown = WantsShown();
    for (std::size_t index = 0; index < items_.size(); ++index) {
        WidgetItem& item = items_[index];
        const bool fused = item.spec.kind == vitalis::WidgetItemKind::FusedNetwork;
        const std::size_t rowCount = fused ? 2 : 1;
        const bool network = fused || IsRateIndicator(item.indicator);
        // Only the charts keep samples: the ring, the area chart and a fused item with its chart. Text, glyph and mirrored
        // items draw from their texts or from the disk history.
        const bool keepsSamples = item.spec.kind == vitalis::WidgetItemKind::Ring ||
                                  item.spec.kind == vitalis::WidgetItemKind::Area || (fused && item.spec.chart);
        for (std::size_t row = 0; row < rowCount; ++row) {
            const VtReading* reading = FindReading(readings, item.rows[row].slot);
            if (reading == nullptr) {
                continue;
            }
            StoreRow(item, row, *reading);
            if (keepsSamples) {
                PushSample(row == 0 ? item.series : item.series2, *reading, network);
            }
        }
        // A push changes a chart only when its series reports it (WidgetSeries::TakeChanged): a percent chart when its quantized
        // levels change, a network chart when its raw values change.
        if (item.series.TakeChanged()) {
            item.dirty = true;
        }
        if (item.series2.TakeChanged()) {
            item.dirty = true;
        }
        // The disk history is asked once per 2 s bucket, and only while the mirrored item is placed and the widget is shown.
        if (item.disk && shown && FindPlaced(placement_, index) != nullptr && item.disk->Update(NowMs())) {
            item.dirty = true;
        }
    }
}

void TaskbarHost::StoreRow(WidgetItem& item, std::size_t row, const VtReading& reading)
{
    WidgetItemRow& part = item.rows[row];
    if (part.read && SameReadingText(part.reading, reading)) {
        return;
    }
    part.read = true;
    part.reading = reading;
    part.state = vitalis::ItemStateOfCore(reading.state);
    part.textsBuilt = false;
    item.dirty = true;
}

void TaskbarHost::BuildTexts(WidgetItem& item)
{
    const bool rate = IsRateIndicator(item.indicator);
    for (WidgetItemRow& part : item.rows) {
        if (!part.read || part.textsBuilt) {
            continue;
        }
        part.textsBuilt = true;
        const VtReading& reading = part.reading;
        // The long text is the value of a non-rate reading and the value of the tooltip (TrayModel::TooltipFor).
        const std::wstring longText = ToWide(FieldText(reading.long_text, sizeof(reading.long_text)));

        // The value (architecture Decision 12, contracts.md): an unavailable row is empty, so the renderer draws the dash; a rate is
        // its tray text with the unit letter; any other reading is its long text.
        part.value.clear();
        if (part.state != vitalis::RuleItemState::Unavailable) {
            if (rate) {
                part.value = ToWide(FieldText(reading.tray_text, sizeof(reading.tray_text)));
                if (reading.unit_letter != 0) {
                    part.value.push_back(static_cast<wchar_t>(reading.unit_letter));
                }
            } else {
                part.value = longText;
            }
        }

        // The state word of the reading code: cached for the codes 0 to 4; any other code reads its word from the string table
        // (an unknown code reads as unavailable).
        std::wstring otherStateWord;
        const std::wstring& stateWord =
            static_cast<std::size_t>(reading.state) < stateWords_.size()
                ? stateWords_[reading.state]
                : (otherStateWord = TextOf(vitalis::StateKey(reading.state), language_));

        // The key is the stable part of the name: the indicator name and the state word, without the value.
        part.key = part.name;
        part.key.push_back(L'\n');
        part.key += stateWord;

        // The tooltip: name, value and state word, in the tray's format (TrayModel::TooltipFor). Its value is the long text.
        part.tooltip.clear();
        if (!tooltipFormat_.empty()) {
            part.tooltip = vitalis::FillTooltip(tooltipFormat_, part.name, longText, stateWord);
        }
    }
}

bool TaskbarHost::WantsShown() const
{
    return state_.WidgetVisible() && placement_.count > 0 && bar_.valid && span_.valid;
}

bool TaskbarHost::AnyDirty() const
{
    return std::any_of(items_.begin(), items_.end(), [](const WidgetItem& item) { return item.dirty; });
}

void TaskbarHost::MarkAllDirty()
{
    for (WidgetItem& item : items_) {
        item.dirty = true;
    }
}

void TaskbarHost::Redraw()
{
    if (!window_ || !renderer_) {
        return;
    }
    if (!WantsShown()) {
        // A state that hides the widget ends a failed draw, so the next shown state draws again (T036).
        drawFailed_ = false;
        // An auto-hide run keeps the window on screen until it ends: its timer draws the frames of the fade. The run is also advanced
        // here, so a late WM_TIMER (the lowest-priority message) cannot leave the widget drawn over a hidden taskbar.
        if (animation_.Active() && taskbarHidden_) {
            OnWidgetTimer();
            return;
        }
        HideWidget();
        return;
    }
    // The texts of the placed items are built now, since the widget shows them (T033).
    for (std::size_t k = 0; k < placement_.count; ++k) {
        if (placement_.slots[k].index < items_.size()) {
            BuildTexts(items_[placement_.slots[k].index]);
        }
    }

    const bool vertical = IsVertical(bar_.edge);
    // The extent of the shown items along the taskbar, in DIP of the taskbar frame.
    float minMain = std::numeric_limits<float>::max();
    float maxMain = std::numeric_limits<float>::lowest();
    for (std::size_t i = 0; i < placement_.count; ++i) {
        const vitalis::WidgetRect& rect = placement_.slots[i].rect;
        minMain = std::min(minMain, vertical ? rect.top : rect.left);
        maxMain = std::max(maxMain, vertical ? rect.bottom : rect.right);
    }

    // The window covers the cross band of the taskbar and the main extent of the items, from the first item on.
    const long mainBeginPx = vitalis::DipToPx(minMain, dpi_);
    const long mainLengthPx = std::max(1L, vitalis::DipToPx(maxMain, dpi_) - mainBeginPx);
    const long crossLengthPx = std::max(1L, span_.crossEnd - span_.crossBegin);
    POINT topLeft{};
    int width = 0;
    int height = 0;
    if (vertical) {
        topLeft.x = span_.crossBegin;
        topLeft.y = bar_.rect.top + mainBeginPx;
        width = static_cast<int>(crossLengthPx);
        height = static_cast<int>(mainLengthPx);
    } else {
        topLeft.x = bar_.rect.left + mainBeginPx;
        topLeft.y = span_.crossBegin;
        width = static_cast<int>(mainLengthPx);
        height = static_cast<int>(crossLengthPx);
    }
    // The origin of the window in the taskbar frame, in DIP: an item rectangle minus this origin gives its window coordinates.
    drawOrigin_ = vertical ? vitalis::WidgetPoint{vitalis::PxToDip(span_.crossBegin - bar_.rect.left, dpi_), minMain}
                           : vitalis::WidgetPoint{minMain, vitalis::PxToDip(span_.crossBegin - bar_.rect.top, dpi_)};

    // Nothing is drawn when the window keeps its place and no item changed.
    const bool moved = !presented_ || topLeft.x != presentedTopLeft_.x || topLeft.y != presentedTopLeft_.y ||
                       width != presentedWidth_ || height != presentedHeight_ || drawOrigin_.x != presentedOrigin_.x ||
                       drawOrigin_.y != presentedOrigin_.y || !SamePlacement(placement_, presentedPlacement_);
    if (!moved && !AnyDirty() && window_->IsVisible()) {
        return;
    }

    if (!window_->Resize(width, height) || !window_->BeginDraw()) {
        drawFailed_ = true;
        HideWidget();
        return;
    }
    // The surface was cleared, so every placed item is drawn. The renderer takes DIP: the item rectangle minus drawOrigin_, and the
    // target maps DIP to pixels at the DPI of the window.
    ID2D1RenderTarget* target = window_->Target();
    for (std::size_t k = 0; k < placement_.count; ++k) {
        const vitalis::WidgetSlot& placed = placement_.slots[k];
        if (placed.index >= items_.size()) {
            continue;
        }
        renderer_->Draw(target, palette_, DrawOf(items_[placed.index], placed.compact), placed.rect.left - drawOrigin_.x,
                        placed.rect.top - drawOrigin_.y);
    }
    if (!window_->EndDraw() || !PresentPose(topLeft)) {
        drawFailed_ = true;
        HideWidget();
        return;
    }
    window_->SetVisible(true);
    if (accessible_) {
        accessible_->SetWidgetVisible(true);
    }
    drawFailed_ = false;
    presented_ = true;
    presentedPlacement_ = placement_;
    presentedTopLeft_ = topLeft;
    presentedWidth_ = width;
    presentedHeight_ = height;
    presentedOrigin_ = drawOrigin_;
    for (WidgetItem& item : items_) {
        item.dirty = false;
    }
    UpdateAccessibility(true);
}

void TaskbarHost::UpdateAutoHide(const AppBarInfo& bar)
{
    if (bar.hidden == taskbarHidden_) {
        return;
    }
    taskbarHidden_ = bar.hidden;
    // The application icon is decided once per placement, by RecomputePlacement, not here.
    state_.OnTaskbarHidden(taskbarHidden_);
    if (!window_) {
        return;
    }

    const std::int64_t now = NowMs();
    if (taskbarHidden_) {
        // Hide: the widget fades out over 100 ms, and it moves with the taskbar: each frame follows the taskbar's offset.
        const bool onScreen = presented_ && window_->IsVisible();
        if (!onScreen && !animation_.Active()) {
            // Nothing is on screen to fade out.
            HideWidget();
            return;
        }
        if (animation_.Active()) {
            animation_.Reverse(now);
        } else {
            animation_.Start(vitalis::AnimationDirection::Hide, now);
        }
        followTaskbar_ = true;
    } else {
        // While the taskbar is hidden its XAML tree is gone (observed on 2026-12-21, specs/archived/taskbar-widget/validation/
        // probe-events-2026-12-21.md), so every probe reading fails and is ignored, and the last snapshot is from before the hide
        // (or there is none, when the widget started while hidden). A fresh reading, with its settle readings, is asked for on
        // every show. It is asked before the WantsShown check below: without a snapshot no placement wants the widget.
        if (probe_) {
            probe_->RequestProbe();
        }
        // Shown again: the taskbar is fully on the monitor. The widget waits kWidgetShowSettleMs for it to stay there (a taskbar that
        // turns back leaves again and this run ends at once), then fades in. ComputePlacement runs next and draws the window with the
        // first frame of the run, which is transparent.
        if (!WantsShown()) {
            CancelAnimation();
            return;
        }
        // A hide run still fading ends at once: the widget comes back only after the taskbar stayed fully visible, never by turning
        // the fade around.
        if (animation_.Active()) {
            HideWidget();
        }
        animation_.Start(vitalis::AnimationDirection::Show, now, kWidgetShowSettleMs);
    }
    pose_ = animation_.Sample(now);
    if (!window_->StartAnimationTimer()) {
        // Without the timer the run cannot be drawn: the widget takes its end state at once.
        CancelAnimation();
        if (taskbarHidden_) {
            HideWidget();
        }
        return;
    }
    if (pose_.done) {
        FinishAnimation();
    }
}

bool TaskbarHost::PresentPose(POINT topLeft)
{
    if (!window_) {
        return false;
    }
    POINT at{topLeft.x + pose_.offsetX, topLeft.y + pose_.offsetY};
    // During a hide run the widget moves with the taskbar: the offset of the taskbar from its shown rectangle is added.
    RECT now{};
    if (followTaskbar_ && bar_.valid && watcher_ && watcher_->ReadTaskbarWindowRect(now)) {
        at.x += now.left - bar_.rect.left;
        at.y += now.top - bar_.rect.top;
    }
    return window_->Present(at, pose_.alpha);
}

void TaskbarHost::CancelAnimation()
{
    animation_ = vitalis::WidgetAnimation{};
    pose_ = kRestPose;
    followTaskbar_ = false;
    if (window_) {
        window_->StopAnimationTimer();
    }
}

void TaskbarHost::FinishAnimation()
{
    CancelAnimation();
    if (taskbarHidden_) {
        // A hide ends with nothing drawn.
        HideWidget();
    } else if (presented_ && !PresentPose(presentedTopLeft_)) {
        HideWidget();
    } else {
        // A show ends at rest: the window is presented at its rest position, then drawn again when the placement moved meanwhile.
        Redraw();
    }
    UpdateWatchTimer();
}

void TaskbarHost::UpdateWatchTimer()
{
    const bool want = started_ && window_ && placedBar_.valid && placedBar_.autoHide && !taskbarHidden_ && presented_;
    if (want == watchTimerOn_) {
        return;
    }
    if (want) {
        watchTimerOn_ = window_->StartWatchTimer();
    } else {
        if (window_) {
            window_->StopWatchTimer();
        }
        watchTimerOn_ = false;
    }
}

void TaskbarHost::EvaluateFullscreen(HWND foreground)
{
    if (!started_ || !watcher_) {
        return;
    }
    vitalis::ForegroundInfo info;
    if (foreground != nullptr) {
        constexpr int kClassNameChars = 256;
        wchar_t className[kClassNameChars]{};
        const int length = GetClassNameW(foreground, className, kClassNameChars);
        if (length > 0) {
            info.className.assign(className, static_cast<std::size_t>(length));
        }
        RECT rect{};
        const bool gotRect = GetWindowRect(foreground, &rect) != FALSE;
        if (gotRect) {
            info.rect = ToRectPx(rect);
        }
        // A maximized window has a caption and is not full screen; see FullscreenRule.h
        info.hasCaption = (GetWindowLongPtrW(foreground, GWL_STYLE) & WS_CAPTION) == WS_CAPTION;
        info.monitor = MonitorRectOf(MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST));
    }
    // The widget's monitor is the one of the taskbar. Without a taskbar rectangle the widget has no monitor, so no window
    // can be on it.
    vitalis::RectPx widgetMonitor{};
    if (bar_.valid) {
        widgetMonitor = MonitorRectOf(MonitorFromRect(&bar_.rect, MONITOR_DEFAULTTONEAREST));
    }
    const vitalis::NotificationState notification = watcher_->ReadNotificationState();
    const bool wasHidden = fullscreenRule_.Hidden();
    fullscreenRule_.OnForeground(info, widgetMonitor, notification);
    if (log_ != nullptr && wasHidden != fullscreenRule_.Hidden()) {
        // A change of the rule is rare, so the line costs nothing per tick. It names the evidence (T076). Window class names are
        // ASCII; any other character is written as '?'.
        std::string classText;
        classText.reserve(info.className.size());
        for (const wchar_t c : info.className) {
            classText.push_back(c < 0x80 ? static_cast<char>(c) : '?');
        }
        log_->log(LogLevel::Info, "taskbar widget: fullscreen rule " + std::string(fullscreenRule_.Hidden() ? "hides" : "shows") +
                                      ", foreground class " + classText +
                                      ", notification state " + std::to_string(static_cast<int>(notification)));
    }
    OnFullscreen(fullscreenRule_.Hidden());
}

void TaskbarHost::HideWidget()
{
    // A run in progress ends with the window: its timer stops and its pose returns to rest.
    CancelAnimation();
    if (window_ && window_->IsVisible()) {
        window_->SetVisible(false);
        if (accessible_) {
            accessible_->SetWidgetVisible(false);
        }
    }
    // The content may be stale when the window is shown again, so the next shown frame draws and presents everything.
    presented_ = false;
    UpdateAccessibility(false);
    UpdateWatchTimer();
}

void TaskbarHost::UpdateAccessibility(bool shown)
{
    if (!accessible_) {
        return;
    }
    // One entry per shown indicator: a fused item lists its two network indicators, both with the item's rectangle.
    accessibleNext_.clear();
    if (shown) {
        for (std::size_t k = 0; k < placement_.count; ++k) {
            const vitalis::WidgetSlot& placed = placement_.slots[k];
            if (placed.index >= items_.size()) {
                continue;
            }
            const WidgetItem& item = items_[placed.index];
            const RECT rect = ScreenRectOf(placed.rect);
            const std::size_t rowCount = item.spec.kind == vitalis::WidgetItemKind::FusedNetwork ? 2 : 1;
            for (std::size_t row = 0; row < rowCount; ++row) {
                AccessibleItem entry;
                entry.slot = item.rows[row].slot;
                entry.name = item.rows[row].tooltip;
                entry.key = item.rows[row].key;
                entry.rect = rect;
                accessibleNext_.push_back(std::move(entry));
            }
        }
    }
    // The object is given the list only when it changed: its events are raised for a change, not for a repeated redraw.
    if (SameAccessibleItems(accessibleNext_, accessibleSent_)) {
        return;
    }
    // The scratch list becomes the sent one without a copy; the object takes its own copy by value, once per change.
    accessibleSent_.swap(accessibleNext_);
    accessible_->Update(accessibleSent_);
}

RECT TaskbarHost::ScreenRectOf(const vitalis::WidgetRect& rect) const
{
    // The placer's frame starts at the taskbar's left and top edges, in DIP; the taskbar rectangle is in screen pixels.
    RECT out{};
    out.left = bar_.rect.left + vitalis::DipToPx(rect.left, dpi_);
    out.top = bar_.rect.top + vitalis::DipToPx(rect.top, dpi_);
    out.right = bar_.rect.left + vitalis::DipToPx(rect.right, dpi_);
    out.bottom = bar_.rect.top + vitalis::DipToPx(rect.bottom, dpi_);
    return out;
}

std::optional<vitalis::HitResult> TaskbarHost::HitAt(POINT screen) const
{
    if (!bar_.valid) {
        return std::nullopt;
    }
    // The placer frames the points from the taskbar's left and top edges, in DIP (WidgetLayout.h).
    const vitalis::WidgetPoint point{vitalis::PxToDip(screen.x - bar_.rect.left, dpi_),
                                     vitalis::PxToDip(screen.y - bar_.rect.top, dpi_)};
    return placer_.HitTest(point);
}

}  // namespace vitalis::host
