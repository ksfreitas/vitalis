#include "TrayMenuWindow.h"

#include "TrayMenuAccessibility.h"
#include "Platform/ForegroundWindow.h"
#include "Platform/TrayMenuDraw.h"

#include <windowsx.h>

#include <dwmapi.h>
#include <dxgiformat.h>
#include <shellscalingapi.h>
#include <winreg.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shcore.lib")

namespace vitalis {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kWindowClassName[] = L"Vitalis.TrayMenu";
// DIPs are 1/96 inch. Used when the system reports no DPI.
constexpr UINT kBaseDpi = 96;
// DWMWINDOWATTRIBUTE.DWMWA_WINDOW_CORNER_PREFERENCE (Windows 11) and DWMWCP_ROUND, written as numbers as the panels do.
constexpr DWMWINDOWATTRIBUTE kDwmwaWindowCornerPreference = static_cast<DWMWINDOWATTRIBUTE>(33);
constexpr int kDwmwcpRound = 2;
// The fonts of the menu: the first installed family of each pair. Segoe UI Variable Text is the WinUI body font.
constexpr wchar_t kPrimaryTextFont[] = L"Segoe UI Variable Text";
constexpr wchar_t kFallbackTextFont[] = L"Segoe UI";
constexpr wchar_t kPrimaryIconFont[] = L"Segoe Fluent Icons";
constexpr wchar_t kFallbackIconFont[] = L"Segoe MDL2 Assets";
// The object id of WM_GETOBJECT that asks for the UI Automation root of the menu.
constexpr LONG kUiaRootId = static_cast<LONG>(UiaRootObjectId);

// The DPI of a monitor (effective DPI). 96 when the system does not report it.
UINT MonitorDpi(HMONITOR monitor)
{
    UINT dpiX = 0;
    UINT dpiY = 0;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0) {
        return kBaseDpi;
    }
    return dpiX;
}

// The app theme of this user (AppsUseLightTheme). A missing value reads as light, the Windows default.
bool AppsUseLightTheme()
{
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                        L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    std::optional<std::uint32_t> stored;
    if (status == ERROR_SUCCESS) {
        stored = static_cast<std::uint32_t>(value);
    }
    return LightAppThemeFromValue(stored);
}

// High contrast is on when SPI_GETHIGHCONTRAST reports HCF_HIGHCONTRASTON.
bool HighContrastOn()
{
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof(contrast);
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0)) {
        return false;
    }
    return (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

// The high contrast colors: the system menu colors, opaque, with the highlight for the pill and the ring.
TrayMenuPalette SystemPalette()
{
    const auto color = [](int index) {
        const COLORREF value = GetSysColor(index);
        return tokens::Rgba{GetRValue(value), GetGValue(value), GetBValue(value), 0xFF};
    };
    TrayMenuPalette palette;
    palette.card = color(COLOR_MENU);
    palette.border = color(COLOR_WINDOWFRAME);
    palette.pill = color(COLOR_HIGHLIGHT);
    palette.text = color(COLOR_MENUTEXT);
    palette.pillText = color(COLOR_HIGHLIGHTTEXT);
    palette.focus = color(COLOR_HIGHLIGHTTEXT);
    return palette;
}

TrayMenuRect ToMenuRect(const RECT& rect)
{
    return TrayMenuRect{rect.left, rect.top, rect.right, rect.bottom};
}

// The key of a virtual-key code that the menu handles; Other for the rest.
TrayMenuKey KeyOf(WPARAM key)
{
    switch (key) {
    case VK_UP:
        return TrayMenuKey::Up;
    case VK_DOWN:
        return TrayMenuKey::Down;
    case VK_HOME:
        return TrayMenuKey::Home;
    case VK_END:
        return TrayMenuKey::End;
    case VK_RETURN:
        return TrayMenuKey::Enter;
    case VK_SPACE:
        return TrayMenuKey::Space;
    case VK_ESCAPE:
        return TrayMenuKey::Escape;
    default:
        return TrayMenuKey::Other;
    }
}

// A render target size is at least one pixel.
UINT AtLeastOne(int value)
{
    return value < 1 ? 1u : static_cast<UINT>(value);
}

// The command ids of the entries, in display order: the model of the menu keeps them.
std::vector<std::uint32_t> CommandsOf(const std::vector<TrayMenuEntry>& entries)
{
    std::vector<std::uint32_t> commands;
    commands.reserve(entries.size());
    for (const TrayMenuEntry& entry : entries) {
        commands.push_back(entry.command);
    }
    return commands;
}

}  // namespace

TrayMenuWindow::TrayMenuWindow(std::vector<TrayMenuEntry> entries, std::wstring rootName, POINT anchor, HWND owner)
    : entries_(std::move(entries)), rootName_(std::move(rootName)), anchor_(anchor), owner_(owner), model_(CommandsOf(entries_))
{
}

TrayMenuWindow::~TrayMenuWindow()
{
    if (hwnd_ != nullptr) {
        DestroyWindow(hwnd_);
    }
}

UINT TrayMenuWindow::Run()
{
    if (!Create()) {
        return 0;
    }
    Show();

    // A modal loop, as TrackPopupMenu runs one: the menu owns the messages until it closes (hwnd_ is cleared on destruction).
    MSG msg{};
    while (hwnd_ != nullptr) {
        const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got == 0) {
            // WM_QUIT (a shutdown or the --exit-after timer) ends the menu; the caller's loop must see it too.
            PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        if (got < 0) {
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return command_;
}

bool TrayMenuWindow::Create()
{
    // The class is registered on first use. CS_DROPSHADOW draws the shadow of the frame, as the panels do.
    static const bool classRegistered = [] {
        WNDCLASSEXW cls{};
        cls.cbSize = sizeof(cls);
        cls.style = CS_DROPSHADOW;
        cls.lpfnWndProc = &TrayMenuWindow::WindowProc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = kWindowClassName;
        return RegisterClassExW(&cls) != 0;
    }();
    if (!classRegistered) {
        return false;
    }

    // The monitor of the anchor decides the DPI and the work area: the menu is measured at that DPI.
    const HMONITOR monitor = MonitorFromPoint(anchor_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) {
        return false;
    }
    const UINT dpi = MonitorDpi(monitor);

    ID2D1Factory* d2d = nullptr;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, reinterpret_cast<void**>(&d2d)))) {
        return false;
    }
    d2d_.Attach(d2d);
    IUnknown* dwrite = nullptr;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwrite))) {
        return false;
    }
    dwrite_.Attach(static_cast<IDWriteFactory*>(dwrite));

    light_ = AppsUseLightTheme();
    highContrast_ = HighContrastOn();
    painter_ = std::make_unique<TrayMenuPainter>(dwrite_.Get(), TrayMenuTextPx(dpi), TrayMenuIconPx(dpi),
                                                 ChooseTrayMenuFont(dwrite_.Get(), kPrimaryTextFont, kFallbackTextFont),
                                                 ChooseTrayMenuFont(dwrite_.Get(), kPrimaryIconFont, kFallbackIconFont));
    if (!painter_->IsReady()) {
        return false;
    }
    layout_ = LayoutTrayMenu(entries_, painter_->MeasureLabels(entries_), dpi);

    const TrayMenuRect placed = PlaceTrayMenu(TrayMenuSize{layout_.width, layout_.height}, anchor_.x, anchor_.y,
                                              ToMenuRect(info.rcMonitor), ToMenuRect(info.rcWork), dpi);
    // Created hidden at its final place; Show puts it on the screen. The foreground needs the window to exist first.
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kWindowClassName, L"", WS_POPUP, placed.left, placed.top,
                            layout_.width, layout_.height, owner_, nullptr, GetModuleHandleW(nullptr), this);
    if (hwnd_ == nullptr) {
        return false;
    }
    // DWM rounds the card corners on Windows 11; earlier systems ignore the attribute and keep square corners.
    const int corner = kDwmwcpRound;
    DwmSetWindowAttribute(hwnd_, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
    return true;
}

void TrayMenuWindow::Show()
{
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    // Without foreground activation the menu does not close on the next click elsewhere, so the fallback runs when Windows
    // refuses the first request.
    if (SetForegroundWindow(hwnd_) == FALSE) {
        ForceForeground(hwnd_);
    }
    // The mouse is captured while the menu is open: a click anywhere else arrives here and closes the menu.
    SetCapture(hwnd_);
    UpdateWindow(hwnd_);
}

bool TrayMenuWindow::EnsureTarget()
{
    if (target_) {
        return true;
    }
    if (!d2d_ || hwnd_ == nullptr) {
        return false;
    }
    // Premultiplied alpha, as the panels use; the card is opaque, so the values are the straight ones.
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    const D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(
        hwnd_, D2D1::SizeU(AtLeastOne(layout_.width), AtLeastOne(layout_.height)), D2D1_PRESENT_OPTIONS_NONE);
    if (FAILED(d2d_->CreateHwndRenderTarget(&props, &hwndProps, target_.ReleaseAndGetAddressOf()))) {
        target_.Reset();
        return false;
    }
    // The HWND target takes the system DPI by default. The layout is in device pixels: see ConfigureTrayMenuTarget.
    ConfigureTrayMenuTarget(target_.Get());
    return true;
}

void TrayMenuWindow::ReleaseDeviceResources()
{
    // The Direct2D and DirectWrite objects go with the window (the menu is created on open, released on close).
    target_.Reset();
    painter_.reset();
    dwrite_.Reset();
    d2d_.Reset();
}

TrayMenuPalette TrayMenuWindow::Palette() const
{
    return highContrast_ ? SystemPalette() : TrayMenuPaletteFor(light_);
}

void TrayMenuWindow::Paint()
{
    if (!EnsureTarget() || !painter_) {
        return;
    }
    target_->BeginDraw();
    painter_->Draw(target_.Get(), layout_, Palette(), model_.Focused(), model_.FocusFromKeyboard());
    if (target_->EndDraw() == D2DERR_RECREATE_TARGET) {
        // The device was lost: the next paint creates the target again.
        target_.Reset();
    }
}

bool TrayMenuWindow::Inside(int x, int y) const
{
    return x >= 0 && y >= 0 && x < layout_.width && y < layout_.height;
}

void TrayMenuWindow::ApplyOutcome(const TrayMenuOutcome& outcome)
{
    switch (outcome.kind) {
    case TrayMenuOutcome::Kind::Redraw:
        if (hwnd_ != nullptr) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        NotifyFocus();
        break;
    case TrayMenuOutcome::Kind::Close:
        Close(0);
        break;
    case TrayMenuOutcome::Kind::Command:
        Close(outcome.command);
        break;
    case TrayMenuOutcome::Kind::None:
        break;
    }
}

void TrayMenuWindow::NotifyFocus()
{
    const std::optional<std::size_t> focused = model_.Focused();
    if (focused == raisedFocus_) {
        return;
    }
    raisedFocus_ = focused;
    // The focus change is raised only while a client listens (lightness): nothing is built otherwise.
    if (a11y_ && focused.has_value() && UiaClientsAreListening()) {
        a11y_->RaiseFocus(*focused);
    }
}

void TrayMenuWindow::Close(UINT command)
{
    // The first close wins. Destroying the window deactivates it, which sends WM_ACTIVATE again: that must not replace the
    // command with a dismissal.
    if (hwnd_ == nullptr || closing_) {
        return;
    }
    closing_ = true;
    command_ = command;
    // Destroying the window inside its own procedure is safe: WM_NCDESTROY clears hwnd_, which ends the modal loop.
    DestroyWindow(hwnd_);
}

void TrayMenuWindow::ServeAccessibility(TrayMenuA11yRequest& request)
{
    // The provider stopped waiting (its call timed out): nothing is written into the request and the menu is not touched (F-F05).
    if (hwnd_ == nullptr || request.cancelled.load()) {
        return;
    }
    switch (request.action) {
    case TrayMenuA11yRequest::Action::Capture: {
        GetWindowRect(hwnd_, &request.capture.windowRect);
        const RECT window = request.capture.windowRect;
        request.capture.rootName = rootName_;
        request.capture.items.clear();
        request.capture.items.reserve(layout_.items.size());
        for (std::size_t i = 0; i < layout_.items.size(); ++i) {
            const TrayMenuItemLayout& item = layout_.items[i];
            TrayMenuA11yItem snapshot;
            snapshot.name = item.name;
            snapshot.rect = RECT{window.left + item.row.left, window.top + item.row.top, window.left + item.row.right,
                                 window.top + item.row.bottom};
            snapshot.focused = model_.Focused() == std::optional<std::size_t>(i);
            request.capture.items.push_back(std::move(snapshot));
        }
        request.ok = true;
        return;
    }
    case TrayMenuA11yRequest::Action::Invoke:
        // The same as a click on the item: the command runs after the menu has closed.
        if (request.index < entries_.size()) {
            request.ok = true;
            Close(entries_[request.index].command);
        }
        return;
    case TrayMenuA11yRequest::Action::Focus:
        if (request.index < entries_.size()) {
            request.ok = true;
            ApplyOutcome(model_.Focus(request.index));
        }
        return;
    }
}

LRESULT CALLBACK TrayMenuWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<TrayMenuWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == TrayMenuA11yMessage()) {
        // A request of the UI Automation provider, from another thread. The message holds one reference to it, and this is the
        // one place that releases it, also when the window is already gone (F-F05).
        auto* request = reinterpret_cast<TrayMenuA11yRequest*>(lParam);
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

LRESULT TrayMenuWindow::Dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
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
        case WM_MOUSEMOVE:
            // The pointer over a row takes the focus; a pointer outside every row (or outside the card, while captured)
            // clears the focus it took.
            ApplyOutcome(model_.PointerMove(TrayMenuHitTest(layout_, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam))));
            return 0;
        case WM_LBUTTONUP: {
            const std::optional<std::size_t> hit = TrayMenuHitTest(layout_, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            const TrayMenuOutcome outcome = model_.Click(hit);
            if (outcome.kind == TrayMenuOutcome::Kind::Command) {
                Close(outcome.command);
            }
            return 0;
        }
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_XBUTTONDOWN:
            // A press outside the card dismisses the menu. The press is not passed on, as a press that closes a menu is not.
            if (!Inside(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam))) {
                Close(0);
                return message == WM_XBUTTONDOWN ? TRUE : 0;
            }
            return 0;
        case WM_KEYDOWN: {
            const TrayMenuKey key = KeyOf(wParam);
            if (key != TrayMenuKey::Other) {
                ApplyOutcome(model_.Key(key));
            }
            return 0;
        }
        case WM_ACTIVATE:
            // Light dismiss: the menu closes when another window takes the activation. A menu that was never active
            // (Windows refused the foreground) stays open until Escape or a click.
            if (LOWORD(wParam) != WA_INACTIVE) {
                activated_ = true;
            } else if (activated_) {
                Close(0);
            }
            return 0;
        case WM_KILLFOCUS:
            if (activated_) {
                Close(0);
            }
            return 0;
        case WM_GETOBJECT:
            // The UI Automation root of the menu, for the first client only (lightness: nothing is built before).
            if (static_cast<LONG>(lParam) == kUiaRootId) {
                if (!a11y_) {
                    a11y_ = std::make_unique<TrayMenuAccessibility>(hwnd);
                }
                return a11y_->Return(wParam, lParam);
            }
            break;
        case WM_DESTROY:
            // The window leaves UI Automation while it still exists, so the references of the clients are released (F-F14).
            if (a11y_) {
                static_cast<void>(UiaReturnRawElementProvider(hwnd, 0, 0, nullptr));
            }
            break;
        case WM_NCDESTROY:
            ReleaseDeviceResources();
            a11y_.reset();
            hwnd_ = nullptr;
            break;
        default:
            break;
        }
    } catch (...) {
        // A window procedure must not throw; the failed message is dropped.
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

}  // namespace vitalis
