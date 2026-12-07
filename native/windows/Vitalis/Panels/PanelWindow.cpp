#include "PanelWindow.h"

#include "PanelAccessibility.h"
#include "PanelCommon.h"
#include "Platform/ForegroundWindow.h"
#include "Platform/PanelA11yModel.h"
#include "Platform/PanelSizing.h"
#include "Platform/Tokens.h"

#include <windowsx.h>

#include <dwmapi.h>
#include <shellscalingapi.h>
#include <winreg.h>

#include <dxgiformat.h>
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

}  // namespace

PanelWindow::PanelWindow(IPanelWindowDelegate& delegate, std::unique_ptr<IPanelContent> content, const RECT& anchorRect)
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

    // Hidden at creation, sized and shown below. The panel opens by a click, so it is always activated.
    const DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    hwnd_ = CreateWindowExW(exStyle, kWindowClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                            GetModuleHandleW(nullptr), this);
    if (hwnd_ == nullptr) {
        ReleaseDeviceResources();
        return;
    }

    ApplyWindowAttributes();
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
    if (hwnd_ != nullptr) {
        DestroyWindow(hwnd_);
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
    InvalidateRect(hwnd_, nullptr, FALSE);
    NotifyAccessibility();
}

void PanelWindow::SetContent(std::unique_ptr<IPanelContent> content)
{
    if (!content) {
        return;
    }
    content_ = std::move(content);
    ++contentGeneration_;
    if (hwnd_ != nullptr) {
        Relayout();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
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

    // Pixels of the icon's monitor (dpi_). The window, its placement and its render target all use this one size.
    const PanelSize size = PanelSizeForDpi(heightDip_, dpi_);
    const PanelRect placed = PlacePanel(ToPanelRect(icon), size, ToPanelRect(info.rcWork),
                                        PanelTaskbarEdge(ToPanelRect(info.rcMonitor), ToPanelRect(info.rcWork)),
                                        PanelDipsToPixels(kPanelGapDip, dpi_), PanelDipsToPixels(kPanelMarginDip, dpi_));

    const RECT rect{placed.left, placed.top, placed.right, placed.bottom};
    if (!EqualRect(&rect, &placed_)) {
        SetWindowPos(hwnd_, HWND_TOPMOST, placed.left, placed.top, size.width, size.height, SWP_NOACTIVATE);
        placed_ = rect;
    }
    if (target_) {
        target_->Resize(D2D1::SizeU(AtLeastOne(size.width), AtLeastOne(size.height)));
    }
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

void DrawPanelContent(ID2D1RenderTarget* rt, IPanelContent& content, float heightDip, const tokens::ThemeColors& theme)
{
    const D2D1_COLOR_F surface = panel::ToColor(theme.kSurface);
    rt->Clear(&surface);
    content.Draw(rt, D2D1::RectF(0.0f, 0.0f, kPanelWidthDipF, heightDip), theme);

    // The 1 px border is inside the edge, so it is fully visible.
    const ComPtr<ID2D1SolidColorBrush> border = panel::MakeBrush(rt, theme.kBorder);
    if (border.Get() != nullptr) {
        rt->DrawRectangle(D2D1::RectF(0.5f, 0.5f, kPanelWidthDipF - 0.5f, heightDip - 0.5f), border.Get(), 1.0f);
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
    DrawPanelContent(rt, *content_, heightDip_, theme);

    if (rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        // The device was lost: the next paint creates the target again.
        ReleaseTarget();
    }
}

void PanelWindow::ServeAccessibility(PanelA11yRequest& request)
{
    // The provider stopped waiting (its call timed out): nothing is written into the request and the content is not touched.
    if (!content_ || hwnd_ == nullptr || request.cancelled.load()) {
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
        if (!a11y_ || !a11y_->CopyCached(contentGeneration_, request.capture)) {
            const PanelA11yBuilder model = content_->AccessibleModel(kPanelWidthDipF, heightDip_);
            request.capture.items = model.Items();
            request.capture.rootName = model.RootName();
            if (a11y_) {
                a11y_->StoreCached(contentGeneration_, request.capture);
            }
        }
        GetWindowRect(hwnd_, &request.capture.windowRect);
        request.capture.dpi = dpi_;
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
            InvalidateRect(hwnd_, nullptr, FALSE);
            delegate_.OnPanelInteraction();
        }
        request.ok = true;
        NotifyAccessibility();  // the selected row changed: the client is told (F-F03)
        return;
    case PanelA11yRequest::Action::FocusRow:
        content_->AccessibleFocusRow(request.index);
        InvalidateRect(hwnd_, nullptr, FALSE);
        request.ok = true;
        NotifyAccessibility();  // the focus event names the list row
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
            const float x = PixelsToDips(GET_X_LPARAM(lParam));
            const float y = PixelsToDips(GET_Y_LPARAM(lParam));
            // Repaint when the picture changed, and on the first move of an enter (the tracking state changes).
            const bool entering = !pointerInside_;
            const bool changed = content_->OnMouseMove(x, y);
            if (changed || entering) {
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
        case WM_MOUSELEAVE:
            pointerInside_ = false;
            content_->OnMouseLeave();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN:
            content_->OnMouseDown(PixelsToDips(GET_X_LPARAM(lParam)), PixelsToDips(GET_Y_LPARAM(lParam)));
            InvalidateRect(hwnd, nullptr, FALSE);
            NotifyAccessibility();  // a press takes the keyboard focus ring away (F-F03)
            return 0;
        case WM_LBUTTONUP:
            content_->OnClick(PixelsToDips(GET_X_LPARAM(lParam)), PixelsToDips(GET_Y_LPARAM(lParam)));
            InvalidateRect(hwnd, nullptr, FALSE);
            delegate_.OnPanelInteraction();
            NotifyAccessibility();
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                delegate_.OnPanelEscape();
                return 0;
            }
            if (content_->OnKey(static_cast<unsigned int>(wParam))) {
                InvalidateRect(hwnd, nullptr, FALSE);
                delegate_.OnPanelInteraction();
                NotifyAccessibility();
            }
            return 0;
        case WM_SETFOCUS:
            content_->OnKeyboardFocus(true);
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case WM_KILLFOCUS:
            content_->OnKeyboardFocus(false);
            InvalidateRect(hwnd, nullptr, FALSE);
            NotifyAccessibility();  // the keyboard left the panel: the focus stops lose their focus (F-F03)
            break;
        case WM_ACTIVATE:
            // The panel lost the keyboard to another window: a click outside it, the taskbar or a menu. The owner's rule
            // closes the panel then. The default processing runs first, so the window is still valid for the delegate.
            if (LOWORD(wParam) == WA_INACTIVE) {
                DefWindowProcW(hwnd, message, wParam, lParam);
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
        case WM_DESTROY:
            // The window leaves UI Automation while it still exists, so the references of the clients are released (F-F14).
            if (a11y_) {
                a11y_->Disconnect();
            }
            break;
        case WM_NCDESTROY:
            ReleaseDeviceResources();
            hwnd_ = nullptr;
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
