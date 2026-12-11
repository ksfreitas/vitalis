#include "RowGraphWindow.h"

#include "PanelCommon.h"
#include "RowGraphContent.h"
#include "Platform/RowGraphRules.h"

#include <windowsx.h>
#include <winreg.h>

#include <d2d1.h>
#include <dwrite.h>
#include <dxgiformat.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

namespace vitalis::panel {
namespace {

// DIPs are 1/96 inch. Used when the host reports no DPI.
constexpr unsigned kDefaultDpi = 96;
constexpr float kDefaultDpiF = 96.0f;

// The timer that closes the chart when the close delay (Platform/RowGraphRules) has run out. It is armed for the rest of the
// delay, within these limits, and it fires once: WM_TIMER kills it and arms it again while the delay still runs.
constexpr UINT_PTR kCloseTimerId = 1;
constexpr std::int64_t kCloseTimerMinMs = 50;
constexpr std::int64_t kCloseTimerMaxMs = 200;

constexpr wchar_t kChartClassName[] = L"Vitalis.RowGraph";
// Never takes the keyboard, floats above the panel and has no taskbar button.
constexpr DWORD kChartExStyle = static_cast<DWORD>(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST);

// The hover machine takes the clock as signed milliseconds, the history card as unsigned ones (GetTickCount64).
std::int64_t HoverNow()
{
    return static_cast<std::int64_t>(GetTickCount64());
}

std::uint64_t MonoNow()
{
    return static_cast<std::uint64_t>(GetTickCount64());
}

// A DIP or pixel value rounded to the nearest whole pixel.
int RoundToInt(float value)
{
    return static_cast<int>(std::lround(value));
}

// The rectangle of a RECT in the form of the pure rules of Platform/RowGraphRules.
rowgraph::RectF ToRectF(const RECT& rect)
{
    return rowgraph::RectF{static_cast<float>(rect.left), static_cast<float>(rect.top), static_cast<float>(rect.right),
                           static_cast<float>(rect.bottom)};
}

// A render target size is at least one pixel.
UINT AtLeastOne(LONG value)
{
    return value < 1 ? 1u : static_cast<UINT>(value);
}

// True when the taskbar uses the light theme. The chart follows the taskbar, as the panel does. A missing value reads as light.
bool TaskbarUsesLightTheme()
{
    DWORD value = 1;
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER,
                                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    return status != ERROR_SUCCESS || value != 0;
}

}  // namespace

// The chart window: a hidden topmost tool window owned by the panel, created when the first chart opens. It keeps the window, the
// render target, the DPI and the hover machine of Platform/RowGraphRules; the content of the chart (header, card, footer) is a
// RowGraphContent. Nothing runs while it is closed: no timer, no query and no paint.
struct RowGraphWindow::Impl {
    Impl(HWND owner, IRowGraphHost& host) : owner_(owner), host_(host) {}

    // Registers the window class once.
    static bool RegisterWindowClass()
    {
        static const bool registered = [] {
            WNDCLASSEXW cls{};
            cls.cbSize = sizeof(cls);
            // CS_DROPSHADOW: the system draws the shadow of the window, as it does for the panel.
            cls.style = CS_DROPSHADOW;
            cls.lpfnWndProc = &Impl::WindowProc;
            cls.hInstance = GetModuleHandleW(nullptr);
            cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            cls.lpszClassName = kChartClassName;
            return RegisterClassExW(&cls) != 0;
        }();
        return registered;
    }

    // The window procedure. The object is found through GWLP_USERDATA, which is set at WM_NCCREATE.
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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

    LRESULT Dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        try {
            switch (message) {
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                BeginPaint(hwnd, &ps);
                Paint();
                EndPaint(hwnd, &ps);
                return 0;
            }
            case WM_ERASEBKGND:
                // Paint covers the whole client area.
                return 1;
            case WM_MOUSEACTIVATE:
                // The chart never takes the keyboard: the panel keeps it, and a click on the chart does not activate it.
                return MA_NOACTIVATE;
            case WM_MOUSEMOVE: {
                if (!trackingMouse_) {
                    // WM_MOUSELEAVE comes once per TrackMouseEvent, so it is requested again on every enter.
                    TRACKMOUSEEVENT track{};
                    track.cbSize = sizeof(track);
                    track.dwFlags = TME_LEAVE;
                    track.hwndTrack = hwnd;
                    TrackMouseEvent(&track);
                    trackingMouse_ = true;
                    Send(rowgraph::Event::PointerEntersChart(), nullptr);
                }
                if (content_.OnMouseMove(ToDip(GET_X_LPARAM(lParam)), ToDip(GET_Y_LPARAM(lParam)))) {
                    Invalidate();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                trackingMouse_ = false;
                if (content_.HasCard()) {
                    content_.OnMouseLeave();
                    Invalidate();
                }
                Send(rowgraph::Event::PointerLeavesChart(), nullptr);
                return 0;
            case WM_LBUTTONDOWN:
                if (content_.OnMouseDown(ToDip(GET_X_LPARAM(lParam)), ToDip(GET_Y_LPARAM(lParam)))) {
                    Invalidate();
                }
                return 0;
            case WM_LBUTTONUP:
                if (content_.HasCard()) {
                    content_.OnMouseUp(ToDip(GET_X_LPARAM(lParam)), ToDip(GET_Y_LPARAM(lParam)));
                    Invalidate();
                    // A range button that the click picked is asked again at once.
                    QueryDue(MonoNow());
                }
                return 0;
            case WM_TIMER:
                if (wParam == kCloseTimerId) {
                    KillCloseTimer();
                    Send(rowgraph::Event::Tick(), nullptr);
                }
                return 0;
            case WM_NCDESTROY:
                // The window is gone: its render target goes with it, and the cached brushes with the target.
                ReleaseDeviceResources();
                hwnd_ = nullptr;
                timerArmed_ = false;
                trackingMouse_ = false;
                regionWidth_ = 0;
                regionHeight_ = 0;
                break;
            default:
                break;
            }
        } catch (...) {
            // A window procedure must not throw; the failed step is dropped.
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    // Creates the hidden window and what it draws with, once. False when a step fails.
    bool EnsureWindow()
    {
        if (hwnd_ != nullptr) {
            return true;
        }
        if (!RegisterWindowClass()) {
            return false;
        }
        if (!d2d_) {
            ID2D1Factory* factory = nullptr;
            if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr,
                                         reinterpret_cast<void**>(&factory)))) {
                return false;
            }
            d2d_.Attach(factory);
        }
        if (!dwrite_) {
            IUnknown* dwrite = nullptr;
            if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwrite))) {
                ReleaseDeviceResources();
                return false;
            }
            dwrite_.Attach(static_cast<IDWriteFactory*>(dwrite));
        }
        if (!styles_.Valid()) {
            styles_ = MakeTextStyles(dwrite_.Get());
        }
        // Created hidden: the window is laid out and placed before ShowWindow, so the first frame does not flash.
        hwnd_ = CreateWindowExW(kChartExStyle, kChartClassName, L"", WS_POPUP, 0, 0, 1, 1, owner_, nullptr,
                                GetModuleHandleW(nullptr), this);
        if (hwnd_ == nullptr) {
            ReleaseDeviceResources();
            return false;
        }
        regionWidth_ = 0;
        regionHeight_ = 0;
        return true;
    }

    // The DPI of the owner panel. The render target carries it, so it is created again for a new one.
    void SyncDpi()
    {
        const unsigned requested = host_.Dpi();
        const unsigned value = requested == 0 ? kDefaultDpi : requested;
        if (value != dpi_) {
            dpi_ = value;
            ReleaseTarget();
        }
    }

    // A pixel value of the window in DIPs.
    float ToDip(int pixels) const
    {
        return static_cast<float>(pixels) * kDefaultDpiF / static_cast<float>(dpi_);
    }

    // Creates the HWND render target when it is missing. False when Direct2D refuses.
    bool EnsureTarget()
    {
        if (target_) {
            return true;
        }
        if (!d2d_ || hwnd_ == nullptr) {
            return false;
        }
        RECT client{};
        GetClientRect(hwnd_, &client);
        // Premultiplied alpha, as the panel window uses, so the same creation code serves both.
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

    // The cached brushes belong to this target, so they are dropped with it (see PanelCommon.h).
    void ReleaseTarget()
    {
        ReleaseDrawingCache();
        target_.Reset();
    }

    void ReleaseDeviceResources()
    {
        ReleaseTarget();
        styles_ = TextStyles();
        dwrite_.Reset();
        d2d_.Reset();
    }

    void Invalidate()
    {
        if (hwnd_ != nullptr) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    // Places the window beside the row (Platform/RowGraphRules::Place) and sizes it to the height of its content. It does not show
    // the window. Also resizes the render target and the window's round corners.
    void PlaceWindow()
    {
        if (hwnd_ == nullptr) {
            return;
        }
        SyncDpi();
        RECT ownerRect{};
        if (!GetWindowRect(owner_, &ownerRect)) {
            return;
        }
        RECT rowPx = rowRect_;
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(MonitorFromRect(&rowPx, MONITOR_DEFAULTTONEAREST), &info)) {
            return;
        }

        const float scale = static_cast<float>(dpi_) / kDefaultDpiF;
        const float widthPx = kChartWidthDip * scale;
        const float heightPx = content_.Layout(kChartWidthDip) * scale;
        const rowgraph::RectF placed = rowgraph::Place(ToRectF(rowPx), ToRectF(ownerRect), ToRectF(info.rcWork), widthPx,
                                                       heightPx, rowgraph::kGap * scale);
        const int width = RoundToInt(widthPx);
        const int height = RoundToInt(heightPx);
        SetWindowPos(hwnd_, HWND_TOPMOST, RoundToInt(placed.left), RoundToInt(placed.top), width, height, SWP_NOACTIVATE);
        if (width != regionWidth_ || height != regionHeight_) {
            SetRoundedRegion(width, height, scale);
        }
        if (target_) {
            RECT client{};
            GetClientRect(hwnd_, &client);
            target_->Resize(D2D1::SizeU(AtLeastOne(client.right - client.left), AtLeastOne(client.bottom - client.top)));
        }
    }

    // Clips the window to the rounded card of the macOS row chart (kChartCornerRadius). The system owns the region on success.
    void SetRoundedRegion(int width, int height, float scale)
    {
        const int diameter = RoundToInt(2.0f * kChartCornerRadius * scale);
        HRGN region = CreateRoundRectRgn(0, 0, width, height, diameter, diameter);
        if (region == nullptr) {
            return;
        }
        if (SetWindowRgn(hwnd_, region, TRUE) == 0) {
            DeleteObject(region);
            return;
        }
        regionWidth_ = width;
        regionHeight_ = height;
    }

    // Shows the placed window without activating it. It is painted before this returns, so no frame is shown empty.
    void ShowAt()
    {
        PlaceWindow();
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        UpdateWindow(hwnd_);
    }

    // Paints the chart: the content on the target, with the window's theme (the taskbar's).
    void Paint()
    {
        if (!EnsureTarget()) {
            return;
        }
        ID2D1HwndRenderTarget* rt = target_.Get();
        const tokens::ThemeColors& theme = light_ ? tokens::kLight : tokens::kDark;

        rt->BeginDraw();
        content_.Draw(rt, dwrite_.Get(), styles_, theme);
        if (rt->EndDraw() == D2DERR_RECREATE_TARGET) {
            // The device was lost: the next paint creates the target again, and the window is asked to paint now, since nothing
            // else would once this paint has validated it.
            ReleaseTarget();
            Invalidate();
        }
    }

    // Asks the history when the card says it is due (at first, after a range change, or every 10 s), and applies the reply.
    void QueryDue(std::uint64_t nowMs)
    {
        const std::optional<PanelHistoryRequest> request = content_.HistoryDue(nowMs);
        if (!request) {
            return;
        }
        const std::optional<HistoryResult> reply =
            host_.QueryRowHistory(request->seriesCsv, request->rangeS, request->bars);
        if (reply) {
            ApplyReply(*reply);
        }
    }

    // Hands a reply to the content, and places and repaints the window, as its footer may have changed its height.
    void ApplyReply(const HistoryResult& reply)
    {
        if (!content_.HasCard()) {
            return;
        }
        content_.ApplyReply(reply);
        PlaceWindow();
        Invalidate();
    }

    // Opens the chart on the row: builds the content, queries once, then places and shows the window.
    void OpenRow(const RowGraphAnchor& anchor)
    {
        light_ = TaskbarUsesLightTheme();
        content_.SetHeader(anchor.title, anchor.valueText);
        rowRect_ = anchor.rowScreenPx;
        SyncDpi();
        // The series of the row the chart opens on: Refresh closes the chart when the row behind its id takes other ones.
        openedSeries_ = anchor.history;
        content_.Open(anchor.history, host_.RowRateUnit(), host_.PanelRangeIndex());
        if (!EnsureWindow()) {
            // No window to show the chart in: the hover state closes again.
            Send(rowgraph::Event::PanelClosed(), nullptr);
            return;
        }
        // The first query runs before the window is shown, so the window is shown at the height of its reply.
        QueryDue(MonoNow());
        ShowAt();
    }

    // Hides the chart and drops its content. The window and its render target are kept for the next chart.
    void CloseNow()
    {
        content_.Close();
        trackingMouse_ = false;
        if (hwnd_ != nullptr) {
            ShowWindow(hwnd_, SW_HIDE);
        }
    }

    // Brings the header and the place of the open row up to date with the anchor of the panel.
    void FollowAnchor(const RowGraphAnchor& anchor)
    {
        const bool changed = content_.SetHeader(anchor.title, anchor.valueText);
        if (!EqualRect(&rowRect_, &anchor.rowScreenPx)) {
            // The row moved (the panel scrolled or was laid out again): the chart follows it.
            rowRect_ = anchor.rowScreenPx;
            PlaceWindow();
        }
        if (changed) {
            Invalidate();
        }
    }

    // Applies the effects of the hover machine. An Open effect needs the anchor of the row it names.
    void Apply(const std::vector<rowgraph::Effect>& effects, const RowGraphAnchor* anchor)
    {
        for (const rowgraph::Effect& effect : effects) {
            if (effect.kind == rowgraph::Effect::Kind::Open) {
                if (anchor != nullptr && anchor->id == effect.row) {
                    OpenRow(*anchor);
                }
            } else {
                CloseNow();
            }
        }
        SyncTimer();
    }

    // Feeds one event to the hover machine at the current time and applies what it asks for.
    void Send(const rowgraph::Event& event, const RowGraphAnchor* anchor)
    {
        Apply(hover_.Handle(event, HoverNow()), anchor);
    }

    // The pointer or the keyboard reached a row. A chart already shown on the same row is kept and follows the row.
    void EnterRow(const rowgraph::Event& event, const RowGraphAnchor& anchor)
    {
        const std::optional<rowgraph::RowId> shown = hover_.ShownRow();
        const bool sameRow = shown.has_value() && *shown == anchor.id;
        Send(event, &anchor);
        if (sameRow && hover_.IsShown()) {
            FollowAnchor(anchor);
        }
    }

    // The panel's tick: closes the chart when its row is gone, else follows the row and asks the history when it is due.
    void Refresh(const RowGraphAnchor* current, std::uint64_t nowMs)
    {
        if (!content_.HasCard() || !hover_.IsShown()) {
            return;
        }
        const std::optional<rowgraph::RowId> shown = hover_.ShownRow();
        if (current == nullptr || !shown || current->id != *shown || current->history.series.empty() ||
            !rowgraph::SameRowSeries(openedSeries_, current->history)) {
            // The row is gone, has no history any more, or has other series than the chart opened with (the ids are positions, so
            // another row can take the id). The chart closes; the focus of that row goes with it when it was on that row.
            if (shown) {
                Send(rowgraph::Event::RowVanished(*shown), nullptr);
            }
            return;
        }
        FollowAnchor(*current);
        QueryDue(nowMs);
    }

    // Left or Right on the focused row: one range step, remembered as the picked range, and the history asked at once. The key
    // steps only the chart of the row that has the keyboard focus (ActionForKey), so a focus on another row changes nothing.
    bool StepRange(int delta)
    {
        if (delta == 0) {
            return false;
        }
        const rowgraph::Key key = delta < 0 ? rowgraph::Key::Left : rowgraph::Key::Right;
        const rowgraph::KeyAction action = rowgraph::ActionForKey(key, hover_.IsShown(), hover_.ShownRowIsFocused());
        if (action.kind != rowgraph::KeyAction::Kind::StepRange || !content_.HasCard()) {
            return false;
        }
        if (!content_.StepRange(action.delta)) {
            return false;
        }
        Invalidate();
        QueryDue(MonoNow());
        return true;
    }

    // The panel closed: everything is forgotten at once.
    void PanelClosed()
    {
        content_.SetHeader(std::wstring(), std::wstring());
        Send(rowgraph::Event::PanelClosed(), nullptr);
        CloseNow();
    }

    // Arms the close timer while the hover machine waits for the close deadline, and kills it otherwise.
    void SyncTimer()
    {
        const std::optional<std::int64_t> deadline = hover_.Deadline();
        if (!deadline || hwnd_ == nullptr) {
            KillCloseTimer();
            return;
        }
        if (timerArmed_) {
            return;
        }
        const std::int64_t remaining = *deadline - HoverNow();
        const UINT delay = static_cast<UINT>(std::clamp(remaining, kCloseTimerMinMs, kCloseTimerMaxMs));
        timerArmed_ = SetTimer(hwnd_, kCloseTimerId, delay, nullptr) != 0;
    }

    void KillCloseTimer()
    {
        if (timerArmed_ && hwnd_ != nullptr) {
            KillTimer(hwnd_, kCloseTimerId);
        }
        timerArmed_ = false;
    }

    // Destroys the window and releases what it draws with. Called from the destructor of the owner.
    void Destroy()
    {
        content_.Close();
        if (hwnd_ != nullptr) {
            // WM_NCDESTROY clears hwnd_ and the device resources.
            DestroyWindow(hwnd_);
        }
        ReleaseDeviceResources();
    }

    HWND owner_;
    IRowGraphHost& host_;
    HWND hwnd_ = nullptr;
    ComPtr<ID2D1Factory> d2d_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<ID2D1HwndRenderTarget> target_;
    TextStyles styles_;
    unsigned dpi_ = kDefaultDpi;
    bool light_ = true;
    rowgraph::RowGraphHover hover_;
    RowGraphContent content_;
    RECT rowRect_{};
    // The series (keys, unit and roles) of the row the chart opened on, as the panel gave them at Open.
    RowHistory openedSeries_;
    bool timerArmed_ = false;
    bool trackingMouse_ = false;
    int regionWidth_ = 0;
    int regionHeight_ = 0;
};

RowGraphWindow::RowGraphWindow(HWND ownerPanel, IRowGraphHost& host)
    : impl_(std::make_unique<Impl>(ownerPanel, host))
{
}

RowGraphWindow::~RowGraphWindow()
{
    impl_->Destroy();
}

void RowGraphWindow::PointerEnteredRow(const RowGraphAnchor& anchor)
{
    impl_->EnterRow(rowgraph::Event::PointerEntersRow(anchor.id), anchor);
}

void RowGraphWindow::PointerLeftRow(std::size_t id)
{
    impl_->Send(rowgraph::Event::PointerLeavesRow(id), nullptr);
}

void RowGraphWindow::RowFocused(const RowGraphAnchor& anchor)
{
    impl_->EnterRow(rowgraph::Event::RowFocused(anchor.id), anchor);
}

void RowGraphWindow::RowBlurred(std::size_t id)
{
    impl_->Send(rowgraph::Event::RowBlurred(id), nullptr);
}

bool RowGraphWindow::Escape()
{
    // Esc is consumed only when ActionForKey closes a chart; with no chart open the panel gets the key (a second Esc closes it).
    const rowgraph::KeyAction action = rowgraph::ActionForKey(rowgraph::Key::Escape, impl_->hover_.IsShown(),
                                                              impl_->hover_.ShownRowIsFocused());
    if (action.kind != rowgraph::KeyAction::Kind::CloseChart) {
        return false;
    }
    impl_->Send(rowgraph::Event::Escape(), nullptr);
    return true;
}

bool RowGraphWindow::StepRange(int delta)
{
    return impl_->StepRange(delta);
}

void RowGraphWindow::PanelClosed()
{
    impl_->PanelClosed();
}

void RowGraphWindow::Refresh(const RowGraphAnchor* current, std::uint64_t nowMs)
{
    impl_->Refresh(current, nowMs);
}

bool RowGraphWindow::IsOpen() const
{
    return impl_->hover_.IsShown();
}

std::optional<std::size_t> RowGraphWindow::ShownRow() const
{
    return impl_->hover_.ShownRow();
}

HWND RowGraphWindow::Handle() const
{
    return impl_->hwnd_;
}

}  // namespace vitalis::panel
