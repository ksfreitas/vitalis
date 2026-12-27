#pragma once
// Taskbar widget host of the resident process (T025 and T059 to T068, parts A and B). App creates it only in taskbar mode and
// releases it when the display mode changes back to the tray. Start creates the Direct2D and DirectWrite factories, the widget
// window with its accessibility provider, the renderer, the appbar watcher and the UI Automation probe thread, and reads the
// palette and the layout. Stop releases all of them. In tray mode none of this exists (FR-002, SC-008).
//
// Threading: every method runs on the UI thread. The probe thread keeps its newest snapshot in a mailbox and posts a wake-up
// with no pointer; the UI thread then calls OnProbeWake, which takes the snapshot. Placement runs on events and on snapshots,
// and on each tick while the placer waits out a restore. The only timers are the animation timer and the watch timer of the
// widget window, and each exists only while it is needed (T072; ADR 0021, amendment of 2026-12-11). The tick settles the time
// rules of the widget state, takes the samples of every item (ApplyFrame) and draws the window only when it must change.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Platform/FullscreenRule.h"
#include "Platform/TaskbarGeometry.h"
#include "Platform/TaskbarPalette.h"
#include "Platform/TaskbarProbeModel.h"
#include "Platform/TaskbarRules.h"
#include "Platform/WidgetAnimation.h"
#include "Platform/WidgetLayout.h"
#include "Platform/WidgetRenderer.h"
#include "Platform/WidgetSeries.h"
#include "Platform/WidgetState.h"
#include "TaskbarProbe.h"
#include "TaskbarWatcher.h"
#include "TaskbarWidgetAccessibility.h"
#include "TaskbarWidgetWindow.h"
#include "vitalis_core.h"

namespace vitalis {

class Log;
struct Layout;

}  // namespace vitalis

namespace vitalis::host {

class CoreBridge;
class FrameView;

// The widget's events for the resident process. Callbacks run on the UI thread.
class ITaskbarHostDelegate {
public:
    // A left click on a widget item: the LayoutSlot.slot of the indicator and its item rectangle in screen pixels.
    virtual void OnWidgetSelect(std::uint16_t slot, const RECT& rectScreenPx) = 0;
    // A right click on the widget: the screen point of the click, where the context menu opens.
    virtual void OnWidgetContextMenu(POINT screenPoint) = 0;
    // Whether the single application icon is wanted (true) or not (false), by the widget state. Called only when the
    // wanted value changes. Wanted while the widget starts, is unavailable or has no room for an item.
    virtual void OnWidgetApplicationIconWanted(bool wanted) = 0;
    // The full-screen hide of the widget started or ended. App shows the per-indicator tray icons while it lasts.
    virtual void OnWidgetFullscreenChanged(bool hidden) = 0;

protected:
    virtual ~ITaskbarHostDelegate() = default;
};

// The history seam of the disk sources (contracts.md, "Disk mirrored data"): the core's HistoryQuery through the bridge of
// the last ApplyFrame. core is null before the first ApplyFrame and after Teardown; a query without a bridge gives nothing.
class CoreHistoryQuery final : public vitalis::IHistoryQuery {
public:
    std::optional<vitalis::HistoryResult> Query(const std::string& seriesCsv, std::uint32_t rangeS,
                                                std::uint32_t bars) override;

    CoreBridge* core = nullptr;
};

// One indicator of a widget item, as the last frame gave it. The stored reading and state are kept at each frame. The value,
// the tooltip and the key are built from the reading only when the widget measures or shows the item, and again only when the
// reading's text or state changed (TaskbarHost.cpp), so a steady indicator costs no string work.
struct WidgetItemRow {
    std::uint16_t slot = 0;               // LayoutSlot.slot of the indicator, the slot that the frame's readings name
    std::string nameKey;                  // the tooltip name key of the indicator (vitalis::NameKey)
    std::wstring name;                    // the tooltip name of the indicator, resolved for the language at the layout read
    bool read = false;                    // a reading has been stored
    VtReading reading{};                  // the last reading, kept to compare its text fields and its state
    vitalis::RuleItemState state = vitalis::RuleItemState::Unavailable;
    // True when value, tooltip and key were built from the stored reading. False after a change of its text or state.
    bool textsBuilt = false;
    std::wstring value;                   // the value drawn; empty when the reading is unavailable (the renderer draws the dash)
    std::wstring tooltip;                 // the tooltip text: name, value and state word, in the tray's format
    std::wstring key;                     // the name and the state word, without the value (AccessibleItem::key)
};

// One drawn indicator of the widget, in layout order. A fused network item (contracts.md) holds both network slots: slot is
// the one that comes first in the layout and slot2 the other one, or kNoSlot. Its rows are the upload (row 0) and the
// download (row 1); an item that is not fused has one row, and row 1 is unused. The owned text is label. spec carries the
// kind and the chart flag only: its label and value are views that TaskbarHost::SpecOf sets when the item is measured or
// drawn, because a view into label would dangle when the vector moves.
struct WidgetItem {
    static constexpr std::uint16_t kNoSlot = 0xFFFF;

    std::uint16_t slot = 0;
    std::uint16_t slot2 = kNoSlot;
    std::string module;
    std::string indicator;
    std::wstring label;
    vitalis::ItemSpec spec;
    vitalis::WidgetSeries series;   // the upload of a fused item, or the one rate or level of a single item
    vitalis::WidgetSeries series2;  // the download of a fused item
    vitalis::GlyphId glyph = vitalis::GlyphId::Cpu;  // the glyph of a glyph item (contracts.md, module to glyph)
    bool alertColor = true;                          // alert_color of the slot: warning and critical color the value
    WidgetItemRow rows[2];
    // The disk history of a mirrored disk item with a volume id. Null for any other item, and for a disk without a volume id,
    // which is drawn without data.
    std::unique_ptr<vitalis::DiskMirrorSource> disk;
    // The item must be drawn again: its texts or state, its samples or its disk bars changed since the last draw.
    bool dirty = true;
};

class TaskbarHost : public ITaskbarWidgetWindowDelegate,
                    public ITaskbarWatcherDelegate,
                    public ITaskbarWidgetAccessibilityDelegate {
public:
    // messageWindow receives the appbar callback, the probe wake-ups and the widget's messages (forwarded by App).
    // delegate receives the item clicks and the application icon requests. log, when given, receives the diagnostics.
    TaskbarHost(HWND messageWindow, ITaskbarHostDelegate& delegate, Log* log);
    // Calls Stop.
    ~TaskbarHost();

    TaskbarHost(const TaskbarHost&) = delete;
    TaskbarHost& operator=(const TaskbarHost&) = delete;

    // Creates the Direct2D and DirectWrite factories, the widget window with its accessibility provider, the renderer, the
    // appbar watcher and the probe thread; reads the palette and the layout; and marks the host as started, logging it once.
    // Calling it on a started host changes nothing and returns true. Returns false when a factory or the window cannot be
    // made: nothing is left behind, and ApplyFrame tries again from the tick. A watcher or a probe that cannot start does not
    // fail Start: the widget state then reports the missing taskbar rectangle or the probe failure, and the application icon
    // shows.
    bool Start(CoreBridge& core);
    // Releases everything Start created, in order, and logs the stop once when it was started.
    void Stop();
    // Draws one frame of the core: reads the layout again when its revision moved, runs the time rules of the widget state,
    // takes the samples of every item, and redraws the window when it must change (its shown state, or an item that changed).
    // Does nothing else until Start has succeeded; while the host is not started it retries Start, at most three times (T024).
    void ApplyFrame(CoreBridge& core, const FrameView& frame);
    // True between Start and Stop.
    bool IsStarted() const;
    // True when Start failed and its retries from the tick are used up: no widget appears until a new host is made.
    bool StartFailed() const;
    // The stored position of the widget, Left or Right (taskbar_position). Before Start it is only kept; on a started host a
    // change computes the placement again.
    void SetPosition(vitalis::WidgetSide side);

    // Inputs of the widget state. Each one feeds WidgetState and then calls the delegate when the wanted application icon
    // changes. ApplyFrame feeds the time on every tick.
    void OnProbeFailed(std::int64_t nowMs);
    void OnFullscreen(bool fullscreen);
    void OnTaskbarRectMissing();
    // Explorer restarted: the watcher registers again and a fresh snapshot is requested.
    void OnTaskbarCreated();

    // Forwarders from App, on the UI thread.
    // The appbar callback message (Vitalis.TaskbarAppBar): the watcher handles its ABN_* notifications.
    void OnAppBarCallback(WPARAM wParam, LPARAM lParam);
    // The probe's wake-up message arrived. The host takes the newest snapshot from the probe (TaskbarProbe::Take) and applies
    // it; nothing is taken when an earlier wake-up already took it. The host owns the snapshot and frees it.
    void OnProbeWake();
    // The theme or the accent color changed: the palette is read again and every item is drawn again.
    void OnColorsChanged();
    // The display or the DPI changed: the appbar read is dropped, the DPI of the widget is read again, a fresh snapshot is
    // requested and the placement is recomputed.
    void OnDisplayOrDpiChanged();

private:
    // ITaskbarWidgetWindowDelegate. A left release opens the panel of the item, a right release or a context menu request
    // opens the context menu at the point. The animation timer runs one step of the auto-hide fade; the watch timer checks the
    // hidden state of the taskbar.
    void OnWidgetLeftUp(POINT screen) override;
    void OnWidgetRightUp(POINT screen) override;
    void OnWidgetContextMenu(POINT screen) override;
    void OnWidgetTimer() override;
    void OnWidgetWatchTimer() override;
    // ITaskbarWatcherDelegate.
    void OnTaskbarMoved() override;
    void OnForegroundChanged(HWND foreground) override;
    void OnForegroundMoved(HWND foreground) override;
    void OnAppBarNotify(UINT notifyCode, LPARAM lParam) override;
    // ITaskbarWidgetAccessibilityDelegate. An invoke acts as a left click on the slot.
    void OnAccessibleInvoke(std::uint16_t slot) override;

    // Compares the wanted application icon with the last value given to the delegate, and calls the delegate on a change.
    void UpdateApplicationIcon();
    // Reads the DPI of the widget's monitor.
    void UpdateDpi();
    // Reads the palette inputs from the registry and stores the palette.
    void ReadPalette();
    // Resolves the tooltip format and the state words in language_, once at Start (T033).
    void ResolveTexts();
    // Builds items_ from the core layout: one item per slot in layout order, with the two network slots fused (contracts.md).
    void RebuildItems(const vitalis::Layout& layout);
    // The spec of an item with its label and value views, for measuring and drawing.
    vitalis::ItemSpec SpecOf(const WidgetItem& item) const;
    // What the renderer draws for an item at its placed form (compact when the placement says so).
    vitalis::WidgetItemDraw DrawOf(const WidgetItem& item, bool compact) const;
    // Runs ComputePlacement, then decides the application icon once (T027).
    void RecomputePlacement();
    // Reads the appbar, takes the free span from the last snapshot, places the items and feeds the state. Runs on every
    // snapshot that changes the placement, every taskbar move and every tick while the placer restores, and then calls
    // Redraw. While the taskbar is hidden by auto-hide, the placement of the last shown taskbar is kept.
    void ComputePlacement();
    // Auto-hide (ADR 0021, amendment of 2026-12-11): when the hidden state of the taskbar changed, feeds the widget state and
    // starts or reverses the fade run, with its timer: a fade-out of 100 ms, or a fade-in of 100 ms after the taskbar stayed
    // fully visible for kWidgetShowSettleMs. A hide run moves the widget with the taskbar (followTaskbar_).
    void UpdateAutoHide(const AppBarInfo& bar);
    // Presents the window's existing content at topLeft, moved by the offset of the current pose and, during a hide run, by the
    // offset of the taskbar from its shown rectangle. Draws nothing new. False when the present fails.
    bool PresentPose(POINT topLeft);
    // Stops the run and resets the pose to rest, and stops the animation timer of the window.
    void CancelAnimation();
    // Ends a run that reached its end: a hide ends hidden, a show ends at rest.
    void FinishAnimation();
    // Starts the watch timer while the widget is on screen and the taskbar is shown under auto-hide, and stops it otherwise.
    void UpdateWatchTimer();
    // Feeds the fullscreen rule with the foreground window and the widget's monitor, then the widget state.
    void EvaluateFullscreen(HWND foreground);
    // Takes the samples of every item from the frame, and marks the items that changed. Also asks the disk history for the
    // mirrored items that are shown, once per bucket.
    void UpdateItems(const FrameView& frame);
    // Stores one reading of a row: its state and reading, when its text or state changed. The texts are built by BuildTexts.
    void StoreRow(WidgetItem& item, std::size_t row, const VtReading& reading);
    // Builds the value, the tooltip and the key of the rows of an item whose reading is stored and whose texts are not built.
    void BuildTexts(WidgetItem& item);
    // True when the window should show the items: the widget is shown, and something is placed on a valid taskbar.
    bool WantsShown() const;
    // True when some item must be drawn again.
    bool AnyDirty() const;
    // Marks every item for drawing.
    void MarkAllDirty();
    // Shows the window with the placed items, or hides it. Draws only when the window moved or an item changed.
    void Redraw();
    // Hides the window (when it is shown), ends an auto-hide run in progress, and makes the next shown frame draw and present
    // everything again.
    void HideWidget();
    // Gives the accessibility object the list of the shown indicators, when the list changed since the last call.
    void UpdateAccessibility(bool shown);
    // The item rectangle of the taskbar frame in screen pixels.
    RECT ScreenRectOf(const vitalis::WidgetRect& rect) const;
    // The shown item under a screen point, through the placer's frame (the taskbar's left and top edges, in DIP).
    std::optional<vitalis::HitResult> HitAt(POINT screen) const;
    // Releases the accessibility object, the watcher, the probe, the window, the renderer and the factories, in that order, and
    // resets the placement.
    void Teardown();

    HWND messageWindow_;
    ITaskbarHostDelegate& delegate_;
    Log* log_;
    bool started_ = false;
    vitalis::WidgetState state_;
    // The value last given to the delegate. True at start: the application icon shows while the widget is starting.
    bool applicationIconWanted_ = true;
    // The language of the widget texts, read at Start as the tray reads its own.
    LANGID language_ = 0;
    // The texts of language_ that the widget builds its tooltips from, resolved at Start (T033): the tooltip format, and the
    // state words of the reading codes 0 to 4.
    std::wstring tooltipFormat_;
    std::array<std::wstring, 5> stateWords_;
    // Recovery retries from the tick (T024): Start while the host is not started, and the watcher re-arm after TaskbarCreated.
    // Each is at most three in a row; a success clears it.
    std::uint32_t startRetries_ = 0;
    std::uint32_t watcherRetries_ = 0;

    // The objects of the widget. The declaration order makes the destructor release the probe first, then the watcher, the
    // accessibility object, the window, the renderer and the factories.
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    std::unique_ptr<vitalis::WidgetRenderer> renderer_;
    std::unique_ptr<TaskbarWidgetWindow> window_;
    std::unique_ptr<TaskbarWidgetAccessibility> accessible_;
    std::unique_ptr<TaskbarWatcher> watcher_;
    std::unique_ptr<TaskbarProbe> probe_;

    vitalis::WidgetPlacer placer_;
    vitalis::PlacementResult placement_;
    // The stored position (SetPosition) and the side of the last placement. A change of side starts the placer again.
    vitalis::WidgetSide position_ = vitalis::WidgetSide::Right;
    vitalis::WidgetSide side_ = vitalis::WidgetSide::Right;
    vitalis::SnapshotGate gate_;
    // The last accepted snapshot with status ok, and whether there is one.
    ProbeSnapshot lastSnapshot_;
    bool hasSnapshot_ = false;
    // The appbar read of the last placement, and whether a placement stands for the current items and DPI (T010). A snapshot
    // with the same rectangles and the same appbar read places the same items, so the placement is not computed again.
    AppBarInfo placedBar_;
    bool placementValid_ = false;
    // True after the taskbar rectangle could not be read, until it can again: then the probe is requested (T026).
    bool taskbarRectMissing_ = false;
    // The last valid appbar read, the free span that it gave, and the origin of the window in the taskbar frame (DIP).
    AppBarInfo bar_;
    vitalis::FreeSpan span_;
    vitalis::WidgetPoint drawOrigin_;
    // Auto-hide (T072): taskbarHidden_ is the hidden state last read from the appbar, and animation_ with pose_ is the fade
    // run of the widget. pose_ is the alpha the window is drawn with (its offsets are always 0; rest when no run is active).
    bool taskbarHidden_ = false;
    vitalis::WidgetAnimation animation_;
    vitalis::AnimationSample pose_{0, 0, 255, true};
    // True during a hide run: each frame is drawn at the taskbar's current offset from its shown position, so the widget moves
    // with it.
    bool followTaskbar_ = false;
    // True while the watch timer of the window runs (UpdateWatchTimer).
    bool watchTimerOn_ = false;
    // Fullscreen (T076): the rule of architecture Decision 10 and the state it last gave the widget state.
    vitalis::FullscreenRule fullscreenRule_;
    bool fullscreenHidden_ = false;
    vitalis::TaskbarPalette palette_;
    // The history seam of the disk sources. Declared before items_, which holds the sources that refer to it.
    CoreHistoryQuery history_;
    // The items in layout order. Reserved for kMaxWidgetItems in the constructor.
    std::vector<WidgetItem> items_;
    // The frame's layout revision of the last layout read, and whether a read has been made since Start (layoutRead_). A failed
    // read is not made again until the revision moves (T036).
    std::uint32_t layoutRevision_ = 0;
    bool layoutRead_ = false;
    // The DPI of the widget's monitor.
    UINT dpi_ = 96;
    // What the window shows: the placement, the geometry and the origin of the last Present. presented_ is false while the
    // window is hidden, so the next shown frame draws everything again.
    bool presented_ = false;
    vitalis::PlacementResult presentedPlacement_;
    POINT presentedTopLeft_{};
    int presentedWidth_ = 0;
    int presentedHeight_ = 0;
    vitalis::WidgetPoint presentedOrigin_;
    // True after a draw or a present failed. The tick does not draw again until the layout, the placement or the visibility
    // changes: the events that change them draw (T036).
    bool drawFailed_ = false;
    // The list given to the accessibility object last, and the scratch list of the next one. Compared, so an unchanged list
    // is not given again.
    std::vector<AccessibleItem> accessibleSent_;
    std::vector<AccessibleItem> accessibleNext_;
};

}  // namespace vitalis::host
