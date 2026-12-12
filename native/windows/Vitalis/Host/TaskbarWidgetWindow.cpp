#include "TaskbarWidgetWindow.h"

#include "TaskbarWidgetAccessibility.h"
#include "Platform/Log.h"

#include <windowsx.h>

#include <dxgiformat.h>

#include <cstdint>
#include <string_view>

#pragma comment(lib, "d2d1.lib")

namespace vitalis::host {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kWindowClassName[] = L"Vitalis.TaskbarWidget";
// DIPs are 1/96 inch. Used when the system reports no DPI for the window.
constexpr UINT kBaseDpi = 96;
// The alpha of the background. The surface is premultiplied, so the color stays 0; 1/255 takes the mouse and shows the
// taskbar through.
constexpr float kBackgroundAlpha = 1.0f / 255.0f;

void LogError(Log* log, std::string_view message)
{
    if (log != nullptr) {
        log->log(LogLevel::Error, message);
    }
}

// The DPI of the window, kBaseDpi when the system reports none.
UINT WindowDpi(HWND hwnd)
{
    const UINT dpi = GetDpiForWindow(hwnd);
    return dpi == 0 ? kBaseDpi : dpi;
}

// The screen point of a mouse message, which carries client pixels.
POINT ScreenPointOf(HWND hwnd, LPARAM lParam)
{
    POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    ClientToScreen(hwnd, &point);
    return point;
}

}  // namespace

TaskbarWidgetWindow::~TaskbarWidgetWindow()
{
    Destroy();
}

bool TaskbarWidgetWindow::Create(ITaskbarWidgetWindowDelegate& delegate, Log* log, ID2D1Factory* factory)
{
    if (hwnd_ != nullptr) {
        return true;
    }
    delegate_ = &delegate;
    log_ = log;
    if (factory == nullptr) {
        LogError(log_, "taskbar widget: no Direct2D factory");
        return false;
    }

    // The class is registered on first use, as the tray menu does.
    static const bool classRegistered = [] {
        WNDCLASSEXW cls{};
        cls.cbSize = sizeof(cls);
        cls.lpfnWndProc = &TaskbarWidgetWindow::WindowProc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = kWindowClassName;
        return RegisterClassExW(&cls) != 0;
    }();
    if (!classRegistered) {
        LogError(log_, "taskbar widget: RegisterClassExW failed");
        Destroy();
        return false;
    }

    // The host's factory, shared with the renderer; this window keeps a reference for its render targets.
    d2d_ = factory;

    memoryDc_ = CreateCompatibleDC(nullptr);
    if (memoryDc_ == nullptr) {
        LogError(log_, "taskbar widget: CreateCompatibleDC failed");
        Destroy();
        return false;
    }

    // Created topmost, with no owner, hidden. The surface is shown later with UpdateLayeredWindow.
    hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kWindowClassName, L"", WS_POPUP,
                            0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (hwnd_ == nullptr) {
        LogError(log_, "taskbar widget: CreateWindowExW failed");
        Destroy();
        return false;
    }
    return true;
}

void TaskbarWidgetWindow::Destroy()
{
    accessibility_ = nullptr;
    if (hwnd_ != nullptr) {
        // WM_NCDESTROY clears hwnd_ and the link from the window to this object.
        DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
    ReleaseSurface();
    if (memoryDc_ != nullptr) {
        DeleteDC(memoryDc_);
        memoryDc_ = nullptr;
    }
    d2d_.Reset();
    delegate_ = nullptr;
    log_ = nullptr;
}

HWND TaskbarWidgetWindow::Hwnd() const
{
    return hwnd_;
}

bool TaskbarWidgetWindow::Resize(int widthPx, int heightPx)
{
    if (hwnd_ == nullptr || !d2d_ || memoryDc_ == nullptr) {
        return false;
    }
    const int width = widthPx < 1 ? 1 : widthPx;
    const int height = heightPx < 1 ? 1 : heightPx;
    const UINT dpi = WindowDpi(hwnd_);
    if (dib_ != nullptr && width == width_ && height == height_) {
        // Same surface: only the DPI of the target can change.
        if (dpi != dpi_) {
            dpi_ = dpi;
            if (target_) {
                const float value = static_cast<float>(dpi);
                target_->SetDpi(value, value);
            }
        }
        return target_ != nullptr || CreateTarget();
    }
    ReleaseSurface();

    // A 32-bit top-down section (negative height), the layout UpdateLayeredWindow reads with per-pixel alpha.
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;  // the pixels are reached through the DC and the render target; the window keeps no pointer
    dib_ = CreateDIBSection(memoryDc_, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (dib_ == nullptr) {
        LogError(log_, "taskbar widget: CreateDIBSection failed");
        return false;
    }
    previousBitmap_ = SelectObject(memoryDc_, dib_);
    width_ = width;
    height_ = height;
    dpi_ = dpi;
    if (!CreateTarget()) {
        LogError(log_, "taskbar widget: render target failed");
        return false;
    }
    return true;
}

ID2D1RenderTarget* TaskbarWidgetWindow::Target()
{
    if (!target_ && dib_ != nullptr) {
        CreateTarget();
    }
    return target_.Get();
}

bool TaskbarWidgetWindow::BeginDraw()
{
    if (!target_ && !CreateTarget()) {
        return false;
    }
    target_->BeginDraw();
    const D2D1_COLOR_F background = D2D1::ColorF(0.0f, 0.0f, 0.0f, kBackgroundAlpha);
    target_->Clear(&background);
    return true;
}

bool TaskbarWidgetWindow::EndDraw()
{
    if (!target_) {
        return false;
    }
    const HRESULT hr = target_->EndDraw();
    if (FAILED(hr)) {
        // A lost device (D2DERR_RECREATE_TARGET) or any other failure: the target is not reused. The next BeginDraw makes a
        // new one on the same surface.
        target_.Reset();
        return false;
    }
    return true;
}

bool TaskbarWidgetWindow::Present(POINT topLeftPx, std::uint8_t alpha)
{
    if (hwnd_ == nullptr || dib_ == nullptr) {
        return false;
    }
    POINT destination = topLeftPx;
    SIZE size{width_, height_};
    POINT source{0, 0};
    // Per-pixel alpha of the premultiplied surface, scaled by the constant alpha of the call: the fade.
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = alpha;
    blend.AlphaFormat = AC_SRC_ALPHA;
    HDC screen = GetDC(nullptr);
    const BOOL shown = UpdateLayeredWindow(hwnd_, screen, &destination, &size, memoryDc_, &source, 0, &blend, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
    return shown != FALSE;
}

void TaskbarWidgetWindow::SetVisible(bool visible)
{
    if (hwnd_ != nullptr) {
        ShowWindow(hwnd_, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
    }
}

bool TaskbarWidgetWindow::StartAnimationTimer()
{
    // The timer is bound to the window, so DestroyWindow removes it even when StopAnimationTimer was not called.
    return hwnd_ != nullptr && SetTimer(hwnd_, kWidgetAnimationTimerId, kWidgetAnimationPeriodMs, nullptr) != 0;
}

void TaskbarWidgetWindow::StopAnimationTimer()
{
    if (hwnd_ != nullptr) {
        KillTimer(hwnd_, kWidgetAnimationTimerId);
    }
}

bool TaskbarWidgetWindow::StartWatchTimer()
{
    // The timer is bound to the window, so DestroyWindow removes it even when StopWatchTimer was not called.
    return hwnd_ != nullptr && SetTimer(hwnd_, kWidgetWatchTimerId, kWidgetWatchPeriodMs, nullptr) != 0;
}

void TaskbarWidgetWindow::StopWatchTimer()
{
    if (hwnd_ != nullptr) {
        KillTimer(hwnd_, kWidgetWatchTimerId);
    }
}

void TaskbarWidgetWindow::AttachToTaskbar(HWND taskbar)
{
    if (hwnd_ == nullptr) {
        return;
    }
    // GWLP_HWNDPARENT sets the owner of a top-level window; it does not make the window a child.
    if (reinterpret_cast<HWND>(GetWindowLongPtrW(hwnd_, GWLP_HWNDPARENT)) == taskbar) {
        return;
    }
    SetWindowLongPtrW(hwnd_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(taskbar));
}

bool TaskbarWidgetWindow::IsVisible() const
{
    return hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE;
}

void TaskbarWidgetWindow::SetAccessibility(TaskbarWidgetAccessibility* accessibility)
{
    accessibility_ = accessibility;
}

void TaskbarWidgetWindow::ReleaseSurface()
{
    target_.Reset();
    if (dib_ != nullptr) {
        if (memoryDc_ != nullptr) {
            SelectObject(memoryDc_, previousBitmap_);
        }
        DeleteObject(dib_);
        dib_ = nullptr;
    }
    previousBitmap_ = nullptr;
    width_ = 0;
    height_ = 0;
}

bool TaskbarWidgetWindow::CreateTarget()
{
    if (!d2d_ || dib_ == nullptr) {
        return false;
    }
    // Premultiplied alpha, as the surface. The DPI of the window maps DIPs to device pixels.
    const float dpi = static_cast<float>(dpi_);
    const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
    ComPtr<ID2D1DCRenderTarget> target;
    if (FAILED(d2d_->CreateDCRenderTarget(&properties, target.ReleaseAndGetAddressOf()))) {
        return false;
    }
    const RECT bounds{0, 0, width_, height_};
    if (FAILED(target->BindDC(memoryDc_, &bounds))) {
        return false;
    }
    // WidgetRenderer.h expects an identity transform and grayscale text: the surface has per-pixel alpha, so ClearType
    // would write color fringes into it.
    const D2D1_MATRIX_3X2_F identity = D2D1::Matrix3x2F::Identity();
    target->SetTransform(&identity);
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target_ = target;
    return true;
}

LRESULT CALLBACK TaskbarWidgetWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<TaskbarWidgetWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr) {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    const LRESULT result = self->Dispatch(hwnd, message, wParam, lParam);
    if (message == WM_NCDESTROY) {
        // Nothing reaches the object once its window is gone.
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    }
    return result;
}

LRESULT TaskbarWidgetWindow::Dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    try {
        // An invoke that the UI Automation provider posted: it runs here, on the UI thread, with the slot in wParam.
        if (message == TaskbarWidgetInvokeMessage()) {
            if (accessibility_ != nullptr) {
                accessibility_->RunInvoke(static_cast<std::uint16_t>(wParam));
            }
            return 0;
        }
        switch (message) {
        case WM_MOUSEACTIVATE:
            // The widget never becomes the active window, so a click does not take the activation.
            return MA_NOACTIVATE;
        case WM_LBUTTONUP:
            if (delegate_ != nullptr) {
                delegate_->OnWidgetLeftUp(ScreenPointOf(hwnd, lParam));
            }
            return 0;
        case WM_RBUTTONUP:
            // Not passed to DefWindowProc: DefWindowProc would send a WM_CONTEXTMENU for the same click.
            if (delegate_ != nullptr) {
                delegate_->OnWidgetRightUp(ScreenPointOf(hwnd, lParam));
            }
            return 0;
        case WM_CONTEXTMENU: {
            // The point is in screen pixels. (-1, -1) comes from the keyboard: the cursor is the anchor then.
            POINT point{};
            if (lParam == static_cast<LPARAM>(-1)) {
                GetCursorPos(&point);
            } else {
                point = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            }
            if (delegate_ != nullptr) {
                delegate_->OnWidgetContextMenu(point);
            }
            return 0;
        }
        case WM_TIMER:
            // The animation timer ticks while an auto-hide run is active (T072); the watch timer ticks while the widget is on
            // screen under a shown auto-hide taskbar (ADR 0019, amendment of 2026-12-11).
            if (wParam == kWidgetAnimationTimerId && delegate_ != nullptr) {
                delegate_->OnWidgetTimer();
            } else if (wParam == kWidgetWatchTimerId && delegate_ != nullptr) {
                delegate_->OnWidgetWatchTimer();
            }
            return 0;
        case WM_GETOBJECT:
            if (accessibility_ != nullptr) {
                const LRESULT result = accessibility_->HandleGetObject(hwnd, wParam, lParam);
                if (result != 0) {
                    return result;
                }
            }
            break;
        case WM_NCDESTROY:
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

}  // namespace vitalis::host
