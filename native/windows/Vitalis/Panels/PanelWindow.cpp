#include "PanelWindow.h"

#include "PanelAccessibility.h"
#include "PanelCommon.h"
#include "Platform/ForegroundWindow.h"
#include "Platform/PanelA11yModel.h"
#include "Platform/PanelScrollInput.h"
#include "Platform/PanelSizing.h"
#include "Platform/ScrollModel.h"
#include "Platform/Tokens.h"

#include <windowsx.h>

#include <dwmapi.h>
#include <shellscalingapi.h>
#include <winreg.h>

#include <dxgiformat.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shcore.lib")

namespace vitalis {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kWindowClassName[] = L"Vitalis.Panel";

// Width of every panel for the content, as a float. The width in DIPs and the sizing rule are in PanelSizing.h.
constexpr float kPanelWidthDipF = static_cast<float>(kPanelWidthDip);
// DIPs are 1/96 inch. Used when the system reports no DPI.
constexpr UINT kBaseDpi = 96;
// The height of one line of the body for the keys, the bar and the wheel (ADR 0016), in DIP.
constexpr float kScrollLineDip = 40.0f;
// Lines per wheel notch when SPI_GETWHEELSCROLLLINES cannot be read (the system default).
constexpr UINT kDefaultWheelLines = 3;
// The timer of a fade (ADR 0023), about one step per frame at 60 Hz. The window has no other timer.
constexpr UINT_PTR kFadeTimerId = 1;
constexpr UINT kFadeTimerIntervalMs = 16;

// Windows 11 22H2 is build 22621. The corner preference attribute needs it.
constexpr DWORD kWindows11_22H2Build = 22621;
// DWMWINDOWATTRIBUTE.DWMWA_WINDOW_CORNER_PREFERENCE (dwmapi.h, Windows 11), written as a number so the build
// does not depend on the SDK version, and DWMWCP_ROUND.
constexpr DWMWINDOWATTRIBUTE kDwmwaWindowCornerPreference = static_cast<DWMWINDOWATTRIBUTE>(33);
constexpr int kDwmwcpRound = 2;

// Windows build number from RtlGetVersion (not affected by the compatibility manifest). 0 when unknown.
DWORD WindowsBuild()
{
    using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    static const DWORD build = [] {
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (ntdll == nullptr) {
            return DWORD{0};
        }
        const auto rtlGetVersion = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (rtlGetVersion == nullptr) {
            return DWORD{0};
        }
        RTL_OSVERSIONINFOW info{};
        info.dwOSVersionInfoSize = sizeof(info);
        if (rtlGetVersion(&info) != 0) {
            return DWORD{0};
        }
        return info.dwBuildNumber;
    }();
    return build;
}

// True when the taskbar uses the light theme. The panel follows the taskbar, not the apps (design: Windows tray).
// A missing value reads as light, as the tray does.
bool TaskbarUsesLightTheme()
{
    DWORD value = 1;
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER,
                                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    return status != ERROR_SUCCESS || value != 0;
}

// DPI of a monitor (effective DPI). 96 when the system does not report it.
UINT MonitorDpi(HMONITOR monitor)
{
    UINT dpiX = 0;
    UINT dpiY = 0;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0) {
        return kBaseDpi;
    }
    return dpiX;
}

// The pixel rectangle of a RECT, for the pure sizing functions of PanelSizing.h.
PanelRect ToPanelRect(const RECT& rect)
{
    return PanelRect{rect.left, rect.top, rect.right, rect.bottom};
}

// A render target size is at least one pixel.
UINT AtLeastOne(LONG value)
{
    return value < 1 ? 1u : static_cast<UINT>(value);
}

// The scroll state of the content's inner list (ADR 0016): its viewport is the height of its rectangle.
scroll::ScrollState InnerStateOf(const InnerScrollInfo& info)
{
    return scroll::ScrollState{info.rect.bottom - info.rect.top, info.contentHeight, info.offset};
}

// True when two bar states set the same range, page and position: the only fields a call of a bar sets.
bool SameBarState(const SCROLLINFO& a, const SCROLLINFO& b)
{
    return a.nMin == b.nMin && a.nMax == b.nMax && a.nPage == b.nPage && a.nPos == b.nPos;
}

// Milliseconds of the monotonic clock, for the fade. GetTickCount64 advances in steps of about 16 ms, too coarse for it.
std::int64_t FadeClockMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

PanelWindow::PanelWindow(IPanelWindowDelegate& delegate, std::unique_ptr<IPanelContent> content, const RECT& anchorRect, bool animate)
    : delegate_(delegate), content_(std::move(content)), anchor_(anchorRect)
{
    static const bool classRegistered = [] {
        WNDCLASSEXW cls{};
        cls.cbSize = sizeof(cls);
        // CS_DROPSHADOW: the system draws the shadow of the frame (design: the system draws the frame).
        cls.style = CS_DROPSHADOW;
        cls.lpfnWndProc = &PanelWindow::WindowProc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = kWindowClassName;
        return RegisterClassExW(&cls) != 0;
    }();
    if (!classRegistered || !content_) {
        return;
    }

    light_ = TaskbarUsesLightTheme();

    ID2D1Factory* d2d = nullptr;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, reinterpret_cast<void**>(&d2d)))) {
        return;
    }
    d2d_.Attach(d2d);
    IUnknown* dwrite = nullptr;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwrite))) {
        ReleaseDeviceResources();
        return;
    }
    dwrite_.Attach(static_cast<IDWriteFactory*>(dwrite));

    // Hidden at creation, sized and shown below. The panel opens by a click, so it is always activated. WS_VSCROLL is the
    // native bar of the body (ADR 0016): it is shown only while the body is taller than the work area (ShowScrollBar).
    // WS_CLIPCHILDREN keeps the painting of the body off the child scroll bar of the disk list (UpdateInnerScrollBar).
    // WS_EX_LAYERED lets the fade set the window opacity (ADR 0023); it stays on for the life of the window.
    const DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED;
    hwnd_ = CreateWindowExW(exStyle, kWindowClassName, L"", WS_POPUP | WS_VSCROLL | WS_CLIPCHILDREN, 0, 0, 1, 1, nullptr,
                            nullptr, GetModuleHandleW(nullptr), this);
    if (hwnd_ == nullptr) {
        ReleaseDeviceResources();
        return;
    }

    ApplyWindowAttributes();
    // A layered window shows nothing until its opacity is set, so it is set before the window is shown.
    ArmFadeIn(animate);
    Relayout();
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    Activate();
    // Paints now, so the first frame is measured from the open request and not from a later message.
    UpdateWindow(hwnd_);
}

PanelWindow::~PanelWindow()
{
    Destroy();
}

void PanelWindow::Destroy()
{
    // The chart closes with the panel (FR-014): it is told before the window goes.
    ClosePanelRowGraph();
    if (hwnd_ != nullptr) {
        DestroyWindow(hwnd_);
    }
}

void PanelWindow::SetOpacity(std::uint8_t alpha)
{
    SetLayeredWindowAttributes(hwnd_, 0, alpha, LWA_ALPHA);
}

void PanelWindow::ArmFadeIn(bool animate)
{
    if (hwnd_ == nullptr || closing_) {
        return;
    }
    KillTimer(hwnd_, kFadeTimerId);
    // The abandoned run is forgotten, so a tick already queued changes nothing and a later fade out starts from full opacity.
    fade_ = PanelFade{};
    fadeArmed_ = animate;
    SetOpacity(animate ? 0 : 255);
}

void PanelWindow::StartFadeIn()
{
    if (hwnd_ == nullptr || closing_ || !fadeArmed_) {
        return;
    }
    fadeArmed_ = false;
    // The content is painted while the window is still invisible, so no step of the fade shows the old picture.
    UpdateWindow(hwnd_);
    const std::int64_t now = FadeClockMs();
    fade_.StartIn(now);
    BeginFade(true, now);
}

void PanelWindow::FadeOut()
{
    if (hwnd_ == nullptr || closing_) {
        return;
    }
    // A window that was never shown has nothing to fade.
    if (fadeArmed_) {
        Destroy();
        return;
    }
    closing_ = true;
    // The chart closes when the panel starts to close (FR-014), not when its picture goes.
    ClosePanelRowGraph();
    // Clicks reach what is under the fading picture.
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) | WS_EX_TRANSPARENT);
    const std::int64_t now = FadeClockMs();
    fade_.StartOut(now);
    BeginFade(false, now);
}

void PanelWindow::BeginFade(bool opening, std::int64_t nowMs)
{
    fadingIn_ = opening;
    fadeStartMs_ = nowMs;
    fadeSteps_ = 0;
    if (SetTimer(hwnd_, kFadeTimerId, kFadeTimerIntervalMs, nullptr) != 0) {
        return;
    }
    // No timer: the window does not stay invisible or half faded.
    if (opening) {
        SetOpacity(255);
    } else {
        Destroy();
    }
}

void PanelWindow::OnFadeTick()
{
    // A tick that was already queued when its fade ended or was replaced changes nothing.
    if (fadeArmed_ || !fade_.Active()) {
        return;
    }
    const std::int64_t now = FadeClockMs();
    SetOpacity(fade_.Alpha(now));
    ++fadeSteps_;
    if (fade_.Active()) {
        return;
    }
    KillTimer(hwnd_, kFadeTimerId);
    delegate_.OnPanelFadeFinished(fadingIn_, now - fadeStartMs_, fadeSteps_);
    if (!fadingIn_) {
        Destroy();
    }
}

void PanelWindow::Update(const PanelData& data)
{
    content_->Update(data);
    ++contentGeneration_;
    if (hwnd_ == nullptr) {
        return;
    }
    Relayout();
    // The rows may have moved the keyboard focus (a row went away): the change is reported to the chart (T010).
    SyncRowGraphFocus();
    // The chart of a shown row follows its row's history and place; the highlight follows the rows (no timer: this is the tick).
    RefreshRowGraph();
    SyncHighlight();
    InvalidateRect(hwnd_, nullptr, FALSE);
    NotifyAccessibility();
}

void PanelWindow::SetContent(std::unique_ptr<IPanelContent> content)
{
    if (!content) {
        return;
    }
    // The rows of the old content are gone with it, so its chart closes first (FR-014).
    ClosePanelRowGraph();
    content_ = std::move(content);
    // The focus of the new content is reported from the start: the focus of the old content went with it.
    lastFocusedRow_.reset();
    ++contentGeneration_;
    if (hwnd_ != nullptr) {
        Relayout();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void PanelWindow::ResetScroll()
{
    if (scroll_.offset <= 0.0f) {
        return;
    }
    scroll_.offset = 0.0f;
    // The bars follow, the window repaints and the accessible structure is told (no-op without a window).
    OnScrollChanged();
}

// The floating row chart (FR-010 to FR-016, ADR 0020). The chart is a non-activating window that this panel owns, made when a row
// is first hovered or focused. The panel keeps no timer for it: the chart has its own 200 ms close delay, and the tick (Update)
// refreshes it.

panel::RowGraphWindow* PanelWindow::EnsureRowGraph()
{
    if (!rowGraph_ && hwnd_ != nullptr) {
        rowGraph_ = std::make_unique<panel::RowGraphWindow>(hwnd_, *this);
    }
    return rowGraph_.get();
}

bool PanelWindow::TrackHoveredRow(float x, float y)
{
    if (!content_) {
        return false;
    }
    // A move compares the ids only. The row with its texts is built once, when the hovered id changes, for the chart's anchor.
    const std::optional<std::size_t> row = content_->RowIdAt(x, y);
    if (row == hoveredRow_) {
        return false;
    }
    if (hoveredRow_ && rowGraph_) {
        rowGraph_->PointerLeftRow(*hoveredRow_);
    }
    hoveredRow_ = row;
    if (row) {
        if (const std::optional<RowHit> hit = content_->HistoryRow(*row)) {
            if (panel::RowGraphWindow* graph = EnsureRowGraph()) {
                graph->PointerEnteredRow(AnchorOf(*hit));
            }
        }
    }
    SyncHighlight();
    return true;
}

void PanelWindow::SyncHighlight()
{
    if (!content_) {
        return;
    }
    std::optional<std::size_t> row = hoveredRow_;
    // The row of a chart that is still shown keeps its highlight while the pointer is on the chart, as the row and its chart are one region.
    if (!row && rowGraph_) {
        row = rowGraph_->ShownRow();
    }
    content_->SetHighlightedHistoryRow(row);
}

void PanelWindow::SyncRowGraphFocus()
{
    if (!content_) {
        return;
    }
    const std::optional<std::size_t> before = lastFocusedRow_;
    const std::optional<std::size_t> after = content_->FocusedHistoryRow();
    lastFocusedRow_ = after;
    if (after == before) {
        return;
    }
    if (before && rowGraph_) {
        rowGraph_->RowBlurred(*before);
    }
    if (after) {
        panel::RowGraphWindow* graph = EnsureRowGraph();
        if (graph) {
            if (const std::optional<RowHit> hit = content_->HistoryRow(*after)) {
                graph->RowFocused(AnchorOf(*hit));
            }
        }
    }
}

void PanelWindow::FollowContentMove()
{
    if (lastPointer_) {
        // The pointer stayed still while the content moved under it: the row under the pointer is found again, as a move finds it.
        TrackHoveredRow(PixelsToDips(static_cast<int>(lastPointer_->x)),
                        PixelsToDips(static_cast<int>(lastPointer_->y)) + scroll_.offset);
    }
    RefreshRowGraph();
    SyncHighlight();
}

void PanelWindow::StepRowGraphRange()
{
    // The content reports a step once: it is taken even when no chart is open, so it never lingers.
    const int step = content_ ? content_->ConsumeChartRangeStep() : 0;
    if (step != 0 && rowGraph_) {
        rowGraph_->StepRange(step);
    }
}

void PanelWindow::RefreshRowGraph()
{
    if (!content_ || !rowGraph_ || !rowGraph_->IsOpen()) {
        return;
    }
    std::optional<panel::RowGraphAnchor> anchor;
    if (const std::optional<std::size_t> shown = rowGraph_->ShownRow()) {
        // Only the shown row is built, with its texts (HistoryRow), not the whole list.
        if (const std::optional<RowHit> hit = content_->HistoryRow(*shown)) {
            anchor = AnchorOf(*hit);
        }
    }
    rowGraph_->Refresh(anchor ? &*anchor : nullptr, GetTickCount64());
}

void PanelWindow::ClosePanelRowGraph()
{
    if (rowGraph_) {
        rowGraph_->PanelClosed();
    }
    hoveredRow_.reset();
}

bool PanelWindow::IsRowGraphWindow(LPARAM lParam) const
{
    const HWND other = reinterpret_cast<HWND>(lParam);
    return rowGraph_ && other != nullptr && other == rowGraph_->Handle();
}

panel::RowGraphAnchor PanelWindow::AnchorOf(const RowHit& hit) const
{
    panel::RowGraphAnchor anchor;
    anchor.id = hit.id;
    anchor.rowScreenPx = ScreenRectOf(hit);
    anchor.title = hit.title;
    anchor.valueText = hit.valueText;
    anchor.history = hit.history;
    return anchor;
}

RECT PanelWindow::ScreenRectOf(const RowHit& hit) const
{
    // The content is drawn at the body's offset, so the offset comes off y before the DIPs become client pixels (ADR 0016).
    POINT topLeft{DipsToPixelsRounded(hit.left), DipsToPixelsRounded(hit.top - scroll_.offset)};
    POINT bottomRight{DipsToPixelsRounded(hit.right), DipsToPixelsRounded(hit.bottom - scroll_.offset)};
    if (hwnd_ != nullptr) {
        ClientToScreen(hwnd_, &topLeft);
        ClientToScreen(hwnd_, &bottomRight);
    }
    return RECT{topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
}

std::optional<HistoryResult> PanelWindow::QueryRowHistory(const std::string& seriesCsv, std::uint32_t rangeSeconds,
                                                          std::uint32_t bars)
{
    return delegate_.OnPanelQueryHistory(seriesCsv, rangeSeconds, bars);
}

std::size_t PanelWindow::PanelRangeIndex() const
{
    if (!content_) {
        return std::size_t{0};
    }
    return content_->HistoryRangeIndex();
}

ChartRateUnit PanelWindow::RowRateUnit() const
{
    if (!content_) {
        return ChartRateUnit::Binary;
    }
    return content_->RowChartRateUnit();
}

std::optional<PanelHistoryRequest> PanelWindow::HistoryDue(std::uint64_t monoMs)
{
    return content_ ? content_->HistoryDue(monoMs) : std::nullopt;
}

void PanelWindow::SetHistory(const HistoryResult& result)
{
    if (content_) {
        content_->SetHistory(result);
    }
    ++contentGeneration_;
    if (hwnd_ != nullptr) {
        InvalidateRect(hwnd_, nullptr, FALSE);
        NotifyAccessibility();
    }
}

void PanelWindow::MoveTo(const RECT& anchorRect)
{
    anchor_ = anchorRect;
    ++contentGeneration_;  // the height and the clamping of the items follow the placement (Relayout)
    if (hwnd_ == nullptr) {
        return;
    }
    Relayout();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void PanelWindow::Activate()
{
    if (hwnd_ == nullptr) {
        return;
    }
    if (SetForegroundWindow(hwnd_) != FALSE) {
        return;
    }
    // Windows refused the foreground (another process owns it): try the attached input queue once more.
    const bool fallbackGranted = ForceForeground(hwnd_);
    if (!focusDenialReported_) {
        focusDenialReported_ = true;
        delegate_.OnPanelFocusDenied(fallbackGranted);
    }
}

float PanelWindow::PixelsToDips(int pixels) const
{
    return static_cast<float>(pixels) * static_cast<float>(kBaseDpi) / static_cast<float>(dpi_);
}

void PanelWindow::ApplyWindowAttributes()
{
    // DWM rounds the corners on Windows 11 22H2 and later; earlier systems keep square corners.
    // The transient backdrop (DWMWA_SYSTEMBACKDROP_TYPE) is not used: with an extended frame and a transparent
    // client, the Direct2D content of this window was not composited (measured on Windows 11 build 26300: the
    // panel was invisible while every Direct2D call succeeded). The panel fills its client area with the surface
    // color on every system instead.
    if (WindowsBuild() < kWindows11_22H2Build) {
        return;
    }
    const int corner = kDwmwcpRound;
    DwmSetWindowAttribute(hwnd_, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
}

void PanelWindow::UpdateDpi()
{
    RECT icon = anchor_;
    const HMONITOR monitor = MonitorFromRect(&icon, MONITOR_DEFAULTTONEAREST);
    const UINT dpi = MonitorDpi(monitor);
    if (dpi != dpi_) {
        // The render target carries the DPI, so it is created again for the new one.
        dpi_ = dpi;
        ReleaseTarget();
    }
}

void PanelWindow::Relayout()
{
    if (hwnd_ == nullptr) {
        return;
    }
    RECT icon = anchor_;
    if (IsRectEmpty(&icon)) {
        // No icon rectangle from the shell: anchor to the cursor.
        POINT cursor{};
        GetCursorPos(&cursor);
        icon = RECT{cursor.x, cursor.y, cursor.x + 1, cursor.y + 1};
    }
    UpdateDpi();

    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(MonitorFromRect(&icon, MONITOR_DEFAULTTONEAREST), &info)) {
        return;
    }

    EnsureTarget();  // the content may measure with the target; no target is accepted
    heightDip_ = content_->Measure(kPanelWidthDipF, target_.Get(), dwrite_.Get());

    // The window is at most as high as the work area allows (ADR 0016). A body taller than that scrolls: the window shows the
    // viewport of the body, and the native bar is shown and widens the window by its width.
    const float viewportDip = PanelViewportHeight(heightDip_, PixelsToDips(info.rcWork.bottom - info.rcWork.top),
                                                  static_cast<float>(kPanelMarginDip));
    const bool scrolling = heightDip_ > viewportDip;
    scroll::SetSizes(scroll_, viewportDip, heightDip_);
    // The bar is shown or hidden before the window is resized, so the client area is measured with the right bar.
    if (bodyBarShown_ != scrolling) {
        ShowScrollBar(hwnd_, SB_VERT, scrolling ? TRUE : FALSE);
        bodyBarShown_ = scrolling;
        bodyBarInfo_.reset();  // a change of visibility applies the values again
    }
    UpdateScrollBar();

    // Pixels of the icon's monitor (dpi_). The window, its placement and its render target all use this one size.
    const float barDip = scrolling ? ScrollBarWidthDip() : 0.0f;
    const PanelSize size = PanelSizeForDpi(viewportDip, dpi_, barDip);
    const PanelRect placed = PlacePanel(ToPanelRect(icon), size, ToPanelRect(info.rcWork),
                                        PanelTaskbarEdge(ToPanelRect(info.rcMonitor), ToPanelRect(info.rcWork)),
                                        PanelDipsToPixels(kPanelGapDip, dpi_), PanelDipsToPixels(kPanelMarginDip, dpi_));

    const RECT rect{placed.left, placed.top, placed.right, placed.bottom};
    if (!EqualRect(&rect, &placed_)) {
        // SWP_FRAMECHANGED makes the client area be measured again, so it follows the bar.
        SetWindowPos(hwnd_, HWND_TOPMOST, placed.left, placed.top, size.width, size.height,
                     SWP_NOACTIVATE | SWP_FRAMECHANGED);
        placed_ = rect;
    }
    if (target_) {
        // The client area is the window less the bar, so the content keeps its 340 DIP width (ADR 0016).
        RECT client{};
        GetClientRect(hwnd_, &client);
        target_->Resize(D2D1::SizeU(AtLeastOne(client.right - client.left), AtLeastOne(client.bottom - client.top)));
    }
    // The list of the content follows the new size and the new placement of the body (ADR 0016).
    UpdateInnerScrollBar();
}

void PanelWindow::UpdateScrollBar()
{
    if (hwnd_ == nullptr) {
        return;
    }
    // The bar works in pixels. Its last position is nMax - nPage + 1, so nMax is the last pixel of the body.
    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMin = 0;
    info.nMax = std::max(0, PanelHeightToPixels(scroll_.content, dpi_) - 1);
    info.nPage = static_cast<UINT>(std::max(0, PanelHeightToPixels(scroll_.viewport, dpi_)));
    info.nPos = DipsToPixelsRounded(scroll_.offset);
    if (bodyBarInfo_ && SameBarState(*bodyBarInfo_, info)) {
        return;  // the bar already has these values
    }
    SetScrollInfo(hwnd_, SB_VERT, &info, TRUE);
    bodyBarInfo_ = info;
}

void PanelWindow::OnScrollChanged()
{
    if (hwnd_ == nullptr) {
        return;
    }
    UpdateScrollBar();
    UpdateInnerScrollBar();  // the list's bar is placed in the body, so it moves with the body
    InvalidateRect(hwnd_, nullptr, FALSE);
    NotifyAccessibility();  // the offset is part of the accessible structure, so a client is told (ADR 0016)
    // The rows moved under the pointer: the row under it, its chart and the highlight follow them (T009).
    FollowContentMove();
}

void PanelWindow::UpdateInnerScrollBar()
{
    if (hwnd_ == nullptr || !content_) {
        return;
    }
    InnerScrollInfo info;
    if (!content_->InnerScroll(&info)) {
        if (innerBar_ != nullptr) {
            DestroyWindow(innerBar_);
            innerBar_ = nullptr;
            innerBarRect_.reset();
            innerBarInfo_.reset();
        }
        return;
    }
    if (innerBar_ == nullptr) {
        // No WS_TABSTOP: the bar takes no keyboard focus, so the focus stays with the panel.
        innerBar_ = CreateWindowExW(0, L"SCROLLBAR", nullptr, WS_CHILD | WS_VISIBLE | SBS_VERT, 0, 0, 0, 0, hwnd_,
                                    nullptr, GetModuleHandleW(nullptr), nullptr);
        if (innerBar_ == nullptr) {
            return;
        }
        innerBarRect_.reset();  // a new bar has no values applied yet
        innerBarInfo_.reset();
    }
    // The bar stands over the right edge of the list, from its top to its bottom. The list is in the content, and the
    // client area is the content moved up by the offset of the body (ADR 0016).
    const int barWidth = GetSystemMetricsForDpi(SM_CXVSCROLL, dpi_);
    const int right = DipsToPixelsRounded(info.rect.right);
    const int top = DipsToPixelsRounded(info.rect.top - scroll_.offset);
    const int bottom = DipsToPixelsRounded(info.rect.bottom - scroll_.offset);
    const int left = right - barWidth;
    const int height = std::max(0, bottom - top);
    const RECT placement{left, top, left + barWidth, top + height};
    if (!innerBarRect_ || !EqualRect(&*innerBarRect_, &placement)) {
        MoveWindow(innerBar_, left, top, barWidth, height, TRUE);
        innerBarRect_ = placement;
    }

    // The bar works in pixels, as the bar of the body does: nMax is the last pixel of the list, and nPage its viewport.
    const scroll::ScrollState inner = InnerStateOf(info);
    SCROLLINFO bar{};
    bar.cbSize = sizeof(bar);
    bar.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    bar.nMin = 0;
    bar.nMax = std::max(0, PanelHeightToPixels(inner.content, dpi_) - 1);
    bar.nPage = static_cast<UINT>(std::max(0, PanelHeightToPixels(inner.viewport, dpi_)));
    bar.nPos = DipsToPixelsRounded(inner.offset);
    if (innerBarInfo_ && SameBarState(*innerBarInfo_, bar)) {
        return;  // the list's bar already has these values
    }
    SetScrollInfo(innerBar_, SB_CTL, &bar, TRUE);
    innerBarInfo_ = bar;
}

bool PanelWindow::ScrollInnerByBar(int request)
{
    InnerScrollInfo info;
    if (!content_ || !content_->InnerScroll(&info)) {
        return false;
    }
    scroll::ScrollState inner = InnerStateOf(info);
    const float before = inner.offset;
    switch (request) {
    case SB_LINEUP:
        ApplyScrollKey(inner, ScrollKey::LineUp, kScrollLineDip);
        break;
    case SB_LINEDOWN:
        ApplyScrollKey(inner, ScrollKey::LineDown, kScrollLineDip);
        break;
    case SB_PAGEUP:
        ApplyScrollKey(inner, ScrollKey::PageUp, kScrollLineDip);
        break;
    case SB_PAGEDOWN:
        ApplyScrollKey(inner, ScrollKey::PageDown, kScrollLineDip);
        break;
    case SB_TOP:
        ApplyScrollKey(inner, ScrollKey::Home, kScrollLineDip);
        break;
    case SB_BOTTOM:
        ApplyScrollKey(inner, ScrollKey::End, kScrollLineDip);
        break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        // As for the body's bar: the 32-bit track position comes from GetScrollInfo, not from WPARAM.
        SCROLLINFO track{};
        track.cbSize = sizeof(track);
        track.fMask = SIF_TRACKPOS;
        if (innerBar_ == nullptr || !GetScrollInfo(innerBar_, SB_CTL, &track)) {
            return false;
        }
        inner.offset = PixelsToDips(track.nTrackPos);
        scroll::Clamp(inner);
        break;
    }
    default:
        return false;
    }
    if (inner.offset < before || before < inner.offset) {
        content_->SetInnerOffset(inner.offset);
        return true;
    }
    return false;
}

void PanelWindow::OnInnerScrolled()
{
    if (hwnd_ == nullptr) {
        return;
    }
    UpdateInnerScrollBar();
    InvalidateRect(hwnd_, nullptr, FALSE);
    NotifyAccessibility();  // the offset of the list is part of the accessible structure (ADR 0016)
    // The list moved under the pointer: the row under it, its chart and the highlight follow the rows (T009).
    FollowContentMove();
}

bool PanelWindow::RevealFocused()
{
    // The rectangles of the focus are in content coordinates, so the model is built without the viewport.
    const PanelA11yBuilder model = content_->AccessibleModel(kPanelWidthDipF, heightDip_);
    for (const A11yItem& item : model.Items()) {
        if (item.focused) {
            return scroll::ScrollToRevealed(scroll_, item.rect.top, item.rect.bottom);
        }
    }
    return false;
}

bool PanelWindow::ScrollByBar(int request)
{
    switch (request) {
    case SB_LINEUP:
        return ApplyScrollKey(scroll_, ScrollKey::LineUp, kScrollLineDip);
    case SB_LINEDOWN:
        return ApplyScrollKey(scroll_, ScrollKey::LineDown, kScrollLineDip);
    case SB_PAGEUP:
        return ApplyScrollKey(scroll_, ScrollKey::PageUp, kScrollLineDip);
    case SB_PAGEDOWN:
        return ApplyScrollKey(scroll_, ScrollKey::PageDown, kScrollLineDip);
    case SB_TOP:
        return ApplyScrollKey(scroll_, ScrollKey::Home, kScrollLineDip);
    case SB_BOTTOM:
        return ApplyScrollKey(scroll_, ScrollKey::End, kScrollLineDip);
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        // WPARAM carries only 16 bits of the position: the 32-bit track position comes from GetScrollInfo.
        SCROLLINFO info{};
        info.cbSize = sizeof(info);
        info.fMask = SIF_TRACKPOS;
        if (!GetScrollInfo(hwnd_, SB_VERT, &info)) {
            return false;
        }
        const float before = scroll_.offset;
        scroll_.offset = PixelsToDips(info.nTrackPos);
        scroll::Clamp(scroll_);
        return scroll_.offset < before || before < scroll_.offset;
    }
    default:
        return false;
    }
}

bool PanelWindow::ScrollToPercent(double percent)
{
    const float target = static_cast<float>(percent / 100.0) * scroll::MaxOffset(scroll_);
    return scroll::ScrollBy(scroll_, target - scroll_.offset);
}

float PanelWindow::ScrollBarWidthDip() const
{
    const int pixels = GetSystemMetricsForDpi(SM_CXVSCROLL, dpi_);
    return static_cast<float>(pixels) * static_cast<float>(kBaseDpi) / static_cast<float>(dpi_);
}

int PanelWindow::DipsToPixelsRounded(float dips) const
{
    return static_cast<int>(
        std::lround(static_cast<double>(dips) * static_cast<double>(dpi_) / static_cast<double>(kBaseDpi)));
}

bool PanelWindow::EnsureTarget()
{
    if (target_) {
        return true;
    }
    if (!d2d_ || hwnd_ == nullptr) {
        return false;
    }
    RECT client{};
    GetClientRect(hwnd_, &client);
    // Premultiplied alpha, so the backdrop shows through a transparent clear on Windows 11.
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(dpi_), static_cast<float>(dpi_));
    const D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(
        hwnd_, D2D1::SizeU(AtLeastOne(client.right - client.left), AtLeastOne(client.bottom - client.top)),
        D2D1_PRESENT_OPTIONS_NONE);
    if (FAILED(d2d_->CreateHwndRenderTarget(&props, &hwndProps, target_.ReleaseAndGetAddressOf()))) {
        target_.Reset();
        return false;
    }
    return true;
}

void PanelWindow::ReleaseTarget()
{
    // The cached brushes belong to this target, so they go with it (also when the device is lost, see Paint).
    panel::ReleaseDrawingCache();
    target_.Reset();
}

void PanelWindow::ReleaseDeviceResources()
{
    ReleaseTarget();
    dwrite_.Reset();
    d2d_.Reset();
}

void DrawPanelContent(ID2D1RenderTarget* rt, IPanelContent& content, float heightDip, const tokens::ThemeColors& theme,
                      float offsetDip, float viewportHeightDip)
{
    const D2D1_COLOR_F surface = panel::ToColor(theme.kSurface);
    rt->Clear(&surface);

    // The visible height is the viewport, or the whole content when the viewport is taller (ADR 0016). A scrolled body is
    // clipped to the visible height and moved up by the offset. The clip is set in surface coordinates, so it is pushed
    // before the translation.
    const float visibleDip = std::min(viewportHeightDip, heightDip);
    const bool scrolled = offsetDip > 0.0f || visibleDip < heightDip;
    if (scrolled) {
        rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, kPanelWidthDipF, visibleDip), D2D1_ANTIALIAS_MODE_ALIASED);
        rt->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -offsetDip));
    }
    content.Draw(rt, D2D1::RectF(0.0f, 0.0f, kPanelWidthDipF, heightDip), theme);
    if (scrolled) {
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->PopAxisAlignedClip();
    }

    // The 1 px border is inside the edge of the visible panel, so it is fully visible. It is drawn after the clip and the
    // translation are gone.
    const ComPtr<ID2D1SolidColorBrush> border = panel::MakeBrush(rt, theme.kBorder);
    if (border.Get() != nullptr) {
        rt->DrawRectangle(D2D1::RectF(0.5f, 0.5f, kPanelWidthDipF - 0.5f, visibleDip - 0.5f), border.Get(), 1.0f);
    }
}

void PanelWindow::Paint()
{
    if (!EnsureTarget()) {
        return;
    }
    ID2D1HwndRenderTarget* rt = target_.Get();
    const tokens::ThemeColors& theme = light_ ? tokens::kLight : tokens::kDark;

    rt->BeginDraw();
    DrawPanelContent(rt, *content_, heightDip_, theme, scroll_.offset, scroll_.viewport);

    if (rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        // The device was lost: the next paint creates the target again.
        ReleaseTarget();
    }
}

void PanelWindow::ServeAccessibility(PanelA11yRequest& request)
{
    // The provider stopped waiting (its call timed out), or the window is fading out (ADR 0023): nothing is written into the
    // request and the content is not touched.
    if (!content_ || hwnd_ == nullptr || closing_ || request.cancelled.load()) {
        return;
    }
    if (request.action != PanelA11yRequest::Action::Capture) {
        // An action changes the content (the range, the row, the focus), so the snapshot kept for the old state is stale (F-F15).
        ++contentGeneration_;
    }
    switch (request.action) {
    case PanelA11yRequest::Action::Capture: {
        // The snapshot is built again only when the content changed since the last one (F-F15). The window rectangle and the DPI
        // are read at every request: they are not part of the cache.
        // The items are the ones on screen: moved by the offset and clipped to the viewport (ADR 0016). Every scroll counts as
        // a change of the generation, so a cached snapshot is never taken from another offset.
        if (!a11y_ || !a11y_->CopyCached(contentGeneration_, request.capture)) {
            PanelA11yBuilder model = content_->AccessibleModel(kPanelWidthDipF, heightDip_);
            model.SetViewport(A11yViewport{scroll_.offset, scroll_.viewport});
            request.capture.items = model.ViewItems();
            request.capture.rootName = model.RootName();
            if (a11y_) {
                a11y_->StoreCached(contentGeneration_, request.capture);
            }
        }
        GetWindowRect(hwnd_, &request.capture.windowRect);
        request.capture.dpi = dpi_;
        request.capture.scrollState = scroll_;
        request.ok = true;
        return;
    }
    case PanelA11yRequest::Action::SelectRange:
        // The same change as a click on the range button, so the history is asked again as after a click.
        if (content_->AccessibleSelectRange(request.index)) {
            InvalidateRect(hwnd_, nullptr, FALSE);
            delegate_.OnPanelInteraction();
        }
        request.ok = true;
        NotifyAccessibility();  // the selected item changed: the client is told (F-F03)
        return;
    case PanelA11yRequest::Action::FocusRange:
        content_->AccessibleFocusRange(request.index);
        InvalidateRect(hwnd_, nullptr, FALSE);
        request.ok = true;
        NotifyAccessibility();  // the focus event names the range button
        return;
    case PanelA11yRequest::Action::FocusChart:
        content_->AccessibleFocusChart();
        InvalidateRect(hwnd_, nullptr, FALSE);
        request.ok = true;
        NotifyAccessibility();  // the focus event names the chart
        return;
    case PanelA11yRequest::Action::SelectRow:
        // The same change as a click on the list row, so the history is asked again as after a click.
        if (content_->AccessibleSelectRow(request.index)) {
            UpdateInnerScrollBar();  // the selected row is shown in the list (ADR 0016)
            InvalidateRect(hwnd_, nullptr, FALSE);
            delegate_.OnPanelInteraction();
        }
        request.ok = true;
        NotifyAccessibility();  // the selected row changed: the client is told (F-F03)
        return;
    case PanelA11yRequest::Action::FocusRow:
        content_->AccessibleFocusRow(request.index);
        // The focused row is shown: the list and then the body scroll to it, as a key on the row does (ADR 0016).
        if (RevealFocused()) {
            UpdateScrollBar();
        }
        UpdateInnerScrollBar();
        InvalidateRect(hwnd_, nullptr, FALSE);
        request.ok = true;
        NotifyAccessibility();  // the focus event names the list row
        return;
    case PanelA11yRequest::Action::Scroll:
        // The client scrolls the body by a page or a line, as a key or the bar does (ADR 0016, UI Automation).
        if (ApplyScrollKey(scroll_, static_cast<ScrollKey>(request.index), kScrollLineDip)) {
            OnScrollChanged();
        }
        request.ok = true;
        return;
    case PanelA11yRequest::Action::SetScrollPercent:
        // A negative percent leaves the position as it is (UIA_ScrollPatternNoScroll).
        if (request.percent >= 0.0 && ScrollToPercent(request.percent)) {
            OnScrollChanged();
        }
        request.ok = true;
        return;
    }
}

void PanelWindow::NotifyAccessibility()
{
    // No client listening: nothing is read, nothing is built and nothing is raised (lightness, T094).
    if (!a11y_ || !UiaClientsAreListening()) {
        return;
    }
    // A request of this thread only (no call waits for it), so it lives on the stack.
    PanelA11yRequest request;
    request.action = PanelA11yRequest::Action::Capture;
    ServeAccessibility(request);
    if (request.ok) {
        a11y_->RaiseIfChanged(request.capture);
    }
}

LRESULT CALLBACK PanelWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }

    auto* self = reinterpret_cast<PanelWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == PanelA11yMessage()) {
        // A request of the UI Automation provider, from another thread (T094). The message holds one reference to it, and this
        // is the one place that releases it, also when the window is already gone (F-F05).
        auto* request = reinterpret_cast<PanelA11yRequest*>(lParam);
        if (self != nullptr) {
            try {
                self->ServeAccessibility(*request);
            } catch (...) {
                // Not served: the provider reports the element as gone.
            }
        }
        request->Release();
        return 0;
    }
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

LRESULT PanelWindow::Dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    try {
        // A window that is fading out is a picture only (ADR 0023): it takes no input, changes nothing it shows and is not
        // offered to UI Automation.
        if (closing_) {
            switch (message) {
            case WM_MOUSEMOVE:
            case WM_MOUSELEAVE:
            case WM_MOUSEWHEEL:
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_KEYDOWN:
            case WM_VSCROLL:
            case WM_DPICHANGED:
                return 0;
            case WM_ACTIVATE:
            case WM_SETFOCUS:
            case WM_KILLFOCUS:
            case WM_GETOBJECT:
                return DefWindowProcW(hwnd, message, wParam, lParam);
            default:
                break;
            }
        }
        // A message may change what the panel shows (a click, a key, a size), so the accessible snapshot kept before it is stale.
        // Counted for every message (correctness first), so a paint or a move counts too (F-F15).
        ++contentGeneration_;
        switch (message) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            Paint();
            EndPaint(hwnd, &ps);
            if (!firstPaintDone_) {
                firstPaintDone_ = true;
                delegate_.OnPanelFirstPaint();
            }
            return 0;
        }
        case WM_ERASEBKGND:
            // Paint covers the whole client area.
            return 1;
        case WM_MOUSEMOVE: {
            // The content is in its own coordinates: the pointer is moved by the offset of the body (ADR 0016).
            const float x = PixelsToDips(GET_X_LPARAM(lParam));
            const float y = PixelsToDips(GET_Y_LPARAM(lParam)) + scroll_.offset;
            // The client position is kept, so that a scroll under a pointer that does not move can find its row again (T009).
            lastPointer_ = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            // Repaint when the picture changed, and on the first move of an enter (the tracking state changes).
            const bool entering = !pointerInside_;
            const bool changed = content_->OnMouseMove(x, y);
            // A pointer move takes the keyboard focus ring away, so a row with a chart may lose its focus (its chart follows).
            SyncRowGraphFocus();
            // The row under the pointer: its chart follows it, and its highlight is drawn (FR-015).
            const bool rowChanged = TrackHoveredRow(x, y);
            if (changed || entering || rowChanged) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (changed) {
                // A pointer move takes the keyboard focus ring away, and the accessible focus follows it (F-F03).
                NotifyAccessibility();
            }
            if (entering) {
                // WM_MOUSELEAVE comes once per TrackMouseEvent, so it is requested again on every enter.
                pointerInside_ = true;
                TRACKMOUSEEVENT track{};
                track.cbSize = sizeof(track);
                track.dwFlags = TME_LEAVE;
                track.hwndTrack = hwnd;
                TrackMouseEvent(&track);
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            // The wheel moves the body by the lines of the system setting; WHEEL_PAGESCROLL makes a notch a page (ADR 0016).
            UINT lines = kDefaultWheelLines;
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            // The wheel reports the pointer in screen coordinates. It goes to the list first when the pointer is over the list
            // and the list can still move that way; otherwise it chains to the body (ADR 0016).
            POINT pointer{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &pointer);
            const float x = PixelsToDips(pointer.x);
            const float y = PixelsToDips(pointer.y) + scroll_.offset;  // content coordinates
            InnerScrollInfo info;
            const bool nested = content_->InnerScroll(&info);
            const bool overInner = nested && x >= info.rect.left && x < info.rect.right && y >= info.rect.top &&
                                   y < info.rect.bottom;
            scroll::ScrollState inner = nested ? InnerStateOf(info) : scroll::ScrollState{};
            if (ChooseWheelTarget(overInner, inner, delta) == WheelTarget::Inner) {
                if (ApplyWheel(inner, delta, lines, kScrollLineDip)) {
                    content_->SetInnerOffset(inner.offset);
                    OnInnerScrolled();
                }
            } else if (ApplyWheel(scroll_, delta, lines, kScrollLineDip)) {
                OnScrollChanged();
            }
            return 0;
        }
        case WM_VSCROLL:
            // The child bar of the list sends its requests with its own handle as lParam; the body's bar sends 0 (ADR 0016).
            if (innerBar_ != nullptr && reinterpret_cast<HWND>(lParam) == innerBar_) {
                if (ScrollInnerByBar(static_cast<int>(LOWORD(wParam)))) {
                    OnInnerScrolled();
                }
                return 0;
            }
            // The native bar: its arrows, its track and its thumb (ADR 0016).
            if (ScrollByBar(static_cast<int>(LOWORD(wParam)))) {
                OnScrollChanged();
            }
            return 0;
        case WM_MOUSELEAVE:
            pointerInside_ = false;
            lastPointer_.reset();  // no pointer position to follow until it comes back (T009)
            content_->OnMouseLeave();
            // The pointer left the panel: its row is left. The row and its chart are one hover region, so the chart's own
            // 200 ms delay decides when it closes (FR-014).
            if (hoveredRow_) {
                if (rowGraph_) {
                    rowGraph_->PointerLeftRow(*hoveredRow_);
                }
                hoveredRow_.reset();
            }
            SyncHighlight();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN: {
            content_->OnMouseDown(PixelsToDips(GET_X_LPARAM(lParam)),
                                  PixelsToDips(GET_Y_LPARAM(lParam)) + scroll_.offset);
            SyncRowGraphFocus();
            InvalidateRect(hwnd, nullptr, FALSE);
            NotifyAccessibility();  // a press takes the keyboard focus ring away (F-F03)
            return 0;
        }
        case WM_LBUTTONUP: {
            content_->OnClick(PixelsToDips(GET_X_LPARAM(lParam)), PixelsToDips(GET_Y_LPARAM(lParam)) + scroll_.offset);
            SyncRowGraphFocus();
            InvalidateRect(hwnd, nullptr, FALSE);
            delegate_.OnPanelInteraction();
            NotifyAccessibility();
            return 0;
        }
        case WM_KEYDOWN: {
            if (wParam == VK_ESCAPE) {
                // The first Esc closes an open row chart and keeps the panel; the second Esc closes the panel (ADR 0020, item 6).
                if (rowGraph_ && rowGraph_->Escape()) {
                    SyncHighlight();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                delegate_.OnPanelEscape();
                return 0;
            }
            const bool used = content_->OnKey(static_cast<unsigned int>(wParam));
            // Left and Right of a focused row step its chart. The key may also move the focus to another row, whose chart follows.
            StepRowGraphRange();
            if (used) {
                // The focus may have moved to an item outside the viewport: the item is scrolled into view (ADR 0016).
                if (RevealFocused()) {
                    UpdateScrollBar();
                }
                // The list may have scrolled to the focused row, and the body may have moved: the list's bar follows both.
                UpdateInnerScrollBar();
                // The focus is reported after the reveal, so the chart of a row that was below the fold opens at its place (T009).
                SyncRowGraphFocus();
                FollowContentMove();
                InvalidateRect(hwnd, nullptr, FALSE);
                delegate_.OnPanelInteraction();
                NotifyAccessibility();
                return 0;
            }
            // The content did not use the key: Up, Down, Page Up, Page Down, Home and End scroll the body.
            SyncRowGraphFocus();
            if (ApplyScrollKey(scroll_, KeyToScroll(static_cast<unsigned int>(wParam)), kScrollLineDip)) {
                OnScrollChanged();
            }
            return 0;
        }
        case WM_SETFOCUS:
            content_->OnKeyboardFocus(true);
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case WM_KILLFOCUS: {
            content_->OnKeyboardFocus(false);
            SyncRowGraphFocus();
            InvalidateRect(hwnd, nullptr, FALSE);
            NotifyAccessibility();  // the keyboard left the panel: the focus stops lose their focus (F-F03)
            break;
        }
        case WM_ACTIVATE:
            // The panel lost the keyboard to another window: a click outside it, the taskbar or a menu. The owner's rule
            // closes the panel then. The default processing runs first, so the window is still valid for the delegate.
            // A click on the native bar of the active window is a non-client click, and it is expected not to send
            // WA_INACTIVE, so the panel stays open (ADR 0016). This is a hands-on check, Not run; if it fails, the fix is
            // decided then (WM_NCACTIVATE or WM_MOUSEACTIVATE).
            if (LOWORD(wParam) == WA_INACTIVE) {
                // The chart window never activates, so it takes no keyboard from the panel. A deactivation whose new active window
                // is the chart is not a loss of the panel, so it is ignored (ADR 0020, item 4). Every other deactivation is unchanged.
                if (IsRowGraphWindow(lParam)) {
                    break;
                }
                DefWindowProcW(hwnd, message, wParam, lParam);
                ClosePanelRowGraph();
                delegate_.OnPanelDeactivated();
                return 0;
            }
            break;
        case WM_DPICHANGED:
            // The window moved to a monitor with another DPI. Windows proposes a rectangle; Relayout places the
            // window from the anchor instead, so the content keeps its place next to the icon.
            // wParam: LOWORD is the new X DPI (the same as Y for every monitor of this shell).
            dpi_ = LOWORD(wParam) == 0 ? kBaseDpi : static_cast<UINT>(LOWORD(wParam));
            ReleaseTarget();
            Relayout();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_GETOBJECT:
            // The UI Automation root of the panel (T094, FR-036). The provider is created for the first client only;
            // other object ids keep the default answer.
            if (static_cast<LONG>(lParam) == static_cast<LONG>(UiaRootObjectId)) {
                if (!a11y_) {
                    a11y_ = std::make_unique<PanelAccessibility>(hwnd);
                }
                return a11y_->Return(wParam, lParam);
            }
            break;
        case WM_TIMER:
            if (wParam == kFadeTimerId) {
                OnFadeTick();
                return 0;
            }
            break;
        case WM_DESTROY:
            // The chart closes with the panel (FR-014).
            ClosePanelRowGraph();
            // The window leaves UI Automation while it still exists, so the references of the clients are released (F-F14).
            if (a11y_) {
                a11y_->Disconnect();
            }
            break;
        case WM_NCDESTROY:
            ReleaseDeviceResources();
            hwnd_ = nullptr;
            innerBar_ = nullptr;  // the child bar is destroyed with the window
            bodyBarShown_.reset();  // the values cached for the bars are void once the window is gone
            bodyBarInfo_.reset();
            innerBarRect_.reset();
            innerBarInfo_.reset();
            a11y_.reset();
            break;
        default:
            break;
        }
    } catch (...) {
        // A window procedure must not throw; the failed notification is dropped.
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

}  // namespace vitalis
