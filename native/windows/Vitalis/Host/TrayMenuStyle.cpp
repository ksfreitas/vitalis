// Context menu of the notification-area icons. Declarations and the design notes are in TrayMenuStyle.h.
#include "TrayMenuStyle.h"

#include "Platform/Tokens.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace vitalis::host {

namespace {

using Microsoft::WRL::ComPtr;

// Undocumented uxtheme.dll exports, by ordinal. Windows 10 1809 and later export both, and the Windows shell
// uses them. SetPreferredAppMode takes a PreferredAppMode value; 1 is AllowDark.
constexpr WORD kOrdinalSetPreferredAppMode = 135;
constexpr WORD kOrdinalFlushMenuThemes = 136;
constexpr int kAllowDark = 1;

// Icon fonts: the first one installed is used.
constexpr wchar_t kPrimaryIconFont[] = L"Segoe Fluent Icons";
constexpr wchar_t kFallbackIconFont[] = L"Segoe MDL2 Assets";

constexpr wchar_t kPersonalizeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr wchar_t kAppsUseLightThemeValue[] = L"AppsUseLightTheme";

constexpr UINT kDefaultDpi = 96;  // USER_DEFAULT_SCREEN_DPI

// The app theme of this user. A missing value reads as light, the Windows default.
bool AppsUseLightTheme()
{
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, kPersonalizeKey, kAppsUseLightThemeValue,
                                        RRF_RT_REG_DWORD, nullptr, &value, &size);
    std::optional<std::uint32_t> stored;
    if (status == ERROR_SUCCESS) {
        stored = static_cast<std::uint32_t>(value);
    }
    return vitalis::LightAppThemeFromValue(stored);
}

// The small icon edge of the window's display: SM_CXSMICON at its DPI. The pure rule covers a system that reports none.
std::uint32_t MenuIconEdge(HWND window)
{
    UINT dpi = GetDpiForWindow(window);
    if (dpi == 0) {
        dpi = kDefaultDpi;
    }
    const int metric = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    if (metric > 0) {
        return static_cast<std::uint32_t>(metric);
    }
    return vitalis::MenuIconEdgePx(dpi);
}

// The icon font when it is installed, Segoe MDL2 Assets otherwise.
std::wstring ChooseIconFont(IDWriteFactory* dwrite)
{
    ComPtr<IDWriteFontCollection> fonts;
    if (dwrite == nullptr || FAILED(dwrite->GetSystemFontCollection(fonts.ReleaseAndGetAddressOf()))) {
        return kFallbackIconFont;
    }
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (SUCCEEDED(fonts->FindFamilyName(kPrimaryIconFont, &index, &exists)) && exists) {
        return kPrimaryIconFont;
    }
    return kFallbackIconFont;
}

// Initializes COM on this thread for WIC. The matching uninitialize runs only when this call took a reference,
// so a thread that already had COM keeps it.
class ComApartment {
public:
    ComApartment()
    {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        initialized_ = SUCCEEDED(hr);  // S_OK or S_FALSE; RPC_E_CHANGED_MODE is a failure and needs no release
    }
    ~ComApartment()
    {
        if (initialized_) {
            CoUninitialize();
        }
    }
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

private:
    bool initialized_ = false;
};

// Direct2D, DirectWrite and WIC objects for the menu glyphs. A menu is rare, so the objects are created when a menu
// is built and released with it; nothing stays resident between two openings.
class GlyphRenderer {
public:
    GlyphRenderer()
    {
        void* d2d = nullptr;
        if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, &d2d))) {
            d2d_.Attach(static_cast<ID2D1Factory*>(d2d));
        }
        IUnknown* dwrite = nullptr;
        if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwrite))) {
            dwrite_.Attach(static_cast<IDWriteFactory*>(dwrite));
        }
        (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(wic_.ReleaseAndGetAddressOf()));
        family_ = ChooseIconFont(dwrite_.Get());
    }

    GlyphRenderer(const GlyphRenderer&) = delete;
    GlyphRenderer& operator=(const GlyphRenderer&) = delete;

    bool IsReady() const { return d2d_ && dwrite_ && wic_; }

    // Renders one glyph, centered in an edge x edge square, into a 32-bit premultiplied top-down DIB section.
    // The caller owns the bitmap. Returns nullptr when the renderer is not ready or rendering fails.
    HBITMAP RenderBitmap(std::uint32_t codePoint, std::uint32_t edge, const vitalis::tokens::Rgba& color) const
    {
        // The three menu glyphs are in the BMP. A larger code point would need a surrogate pair, which is not used.
        if (!IsReady() || edge == 0 || codePoint > 0xFFFFu) {
            return nullptr;
        }
        const UINT size = edge;
        const auto edgeF = static_cast<float>(edge);

        ComPtr<IWICBitmap> bitmap;
        if (FAILED(wic_->CreateBitmap(size, size, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad,
                                      bitmap.ReleaseAndGetAddressOf()))) {
            return nullptr;
        }
        const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ComPtr<ID2D1RenderTarget> target;
        if (FAILED(d2d_->CreateWicBitmapRenderTarget(bitmap.Get(), properties, target.ReleaseAndGetAddressOf()))) {
            return nullptr;
        }

        // One glyph in a box of the icon size; the text is centered on both axes.
        ComPtr<IDWriteTextFormat> format;
        if (FAILED(dwrite_->CreateTextFormat(family_.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, edgeF, L"en-us",
                                             format.ReleaseAndGetAddressOf()))) {
            return nullptr;
        }
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        const wchar_t glyph[] = {static_cast<wchar_t>(codePoint)};
        ComPtr<IDWriteTextLayout> layout;
        if (FAILED(dwrite_->CreateTextLayout(glyph, 1, format.Get(), edgeF, edgeF, layout.ReleaseAndGetAddressOf()))) {
            return nullptr;
        }

        ComPtr<ID2D1SolidColorBrush> brush;
        const D2D1_COLOR_F ink = D2D1::ColorF(static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f,
                                              static_cast<float>(color.b) / 255.0f, static_cast<float>(color.a) / 255.0f);
        if (FAILED(target->CreateSolidColorBrush(ink, D2D1::BrushProperties(), brush.ReleaseAndGetAddressOf()))) {
            return nullptr;
        }
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target->BeginDraw();
        const D2D1_COLOR_F clear = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
        target->Clear(&clear);
        target->DrawTextLayout(D2D1::Point2F(0.0f, 0.0f), layout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
        if (FAILED(target->EndDraw())) {
            return nullptr;
        }

        // The DIB is top-down, the row order of the WIC bitmap, so the pixels copy without flipping.
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(size);
        info.bmiHeader.biHeight = -static_cast<LONG>(size);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        HDC screen = GetDC(nullptr);
        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        ReleaseDC(nullptr, screen);
        if (dib == nullptr) {
            return nullptr;
        }
        if (bits == nullptr || FAILED(bitmap->CopyPixels(nullptr, size * 4, size * size * 4, static_cast<BYTE*>(bits)))) {
            DeleteObject(dib);
            return nullptr;
        }
        return dib;
    }

private:
    ComPtr<ID2D1Factory> d2d_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IWICImagingFactory> wic_;
    std::wstring family_;
};

}  // namespace

MenuStyle::MenuStyle(Log* log)
    : log_(log)
{
}

void MenuStyle::Prepare()
{
    if (prepared_) {
        return;
    }
    prepared_ = true;
    if (!resolved_) {
        Resolve();
    }
    if (setPreferredAppMode_ != nullptr) {
        setPreferredAppMode_(kAllowDark);
    }
    if (flushMenuThemes_ != nullptr) {
        flushMenuThemes_();
    }
}

void MenuStyle::Refresh()
{
    if (prepared_ && flushMenuThemes_ != nullptr) {
        flushMenuThemes_();
    }
}

void MenuStyle::Resolve()
{
    resolved_ = true;
    // uxtheme.dll is a system library and stays loaded for the life of the process, so the handle is not released.
    const HMODULE uxtheme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (uxtheme != nullptr) {
        setPreferredAppMode_ = reinterpret_cast<SetPreferredAppModeFn>(
            GetProcAddress(uxtheme, MAKEINTRESOURCEA(kOrdinalSetPreferredAppMode)));
        flushMenuThemes_ = reinterpret_cast<FlushMenuThemesFn>(
            GetProcAddress(uxtheme, MAKEINTRESOURCEA(kOrdinalFlushMenuThemes)));
    }
    if ((setPreferredAppMode_ == nullptr || flushMenuThemes_ == nullptr) && log_ != nullptr) {
        log_->log(LogLevel::Debug, "menu theme exports not found; the context menu keeps the classic look");
    }
}

ContextMenu::ContextMenu(HMENU menu)
    : menu_(menu)
{
}

ContextMenu::~ContextMenu()
{
    Release();
}

ContextMenu::ContextMenu(ContextMenu&& other) noexcept
    : menu_(std::exchange(other.menu_, nullptr)), bitmaps_(std::move(other.bitmaps_))
{
    other.bitmaps_.clear();
}

ContextMenu& ContextMenu::operator=(ContextMenu&& other) noexcept
{
    if (this != &other) {
        Release();
        menu_ = std::exchange(other.menu_, nullptr);
        bitmaps_ = std::move(other.bitmaps_);
        other.bitmaps_.clear();
    }
    return *this;
}

void ContextMenu::AddBitmap(HBITMAP bitmap)
{
    if (bitmap != nullptr) {
        bitmaps_.push_back(bitmap);
    }
}

void ContextMenu::Release()
{
    if (menu_ != nullptr) {
        DestroyMenu(menu_);
        menu_ = nullptr;
    }
    for (HBITMAP bitmap : bitmaps_) {
        DeleteObject(bitmap);
    }
    bitmaps_.clear();
}

ContextMenu BuildContextMenu(HWND window, const std::vector<MenuItemSpec>& items)
{
    ContextMenu menu(CreatePopupMenu());
    if (menu.Handle() == nullptr) {
        return menu;
    }
    const std::uint32_t edge = MenuIconEdge(window);
    const vitalis::tokens::Rgba color = vitalis::MenuGlyphColor(AppsUseLightTheme());
    {
        // The COM objects of the renderer live only while the item bitmaps are drawn.
        ComApartment apartment;
        const GlyphRenderer glyphs;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const MenuItemSpec& item = items[i];
            HBITMAP bitmap = glyphs.RenderBitmap(vitalis::MenuIconCodePoint(item.icon), edge, color);
            menu.AddBitmap(bitmap);

            // MIIM_STRING copies the text, so the buffer only has to live for this call.
            std::wstring text = item.text;
            MENUITEMINFOW info{};
            info.cbSize = sizeof(info);
            info.fMask = MIIM_ID | MIIM_STRING | MIIM_BITMAP;
            info.wID = item.id;
            info.dwTypeData = text.data();
            info.hbmpItem = bitmap;  // nullptr leaves the item text-only
            if (!InsertMenuItemW(menu.Handle(), static_cast<UINT>(i), TRUE, &info)) {
                return ContextMenu();
            }
        }
    }
    return menu;
}

}  // namespace vitalis::host
