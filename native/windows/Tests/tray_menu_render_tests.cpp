// Tests for the Direct2D drawing of the tray context menu (Platform/TrayMenuDraw, FR-025, adr/0008 amendment of 2026-12-06).
// The menu is drawn into a WIC bitmap render target, so no window is needed. The target is made and configured the way the
// window makes its HWND target (MakeMenuTarget below, which calls ConfigureTrayMenuTarget as the window does), at the DPI of
// the window's system: a target left at that DPI scales the layout a second time. The pixel checks read the card, the border,
// the pill and the focus ring at known positions. The look check writes PNG renders of the menu when the environment
// variable VITALIS_MENU_RENDER_DIR names a folder: 2 themes x 3 DPIs x 3 states, for review by eye against the reference.

#include "TestHarness.h"

#include "Platform/PanelSizing.h"
#include "Platform/Tokens.h"
#include "Platform/TrayMenuDraw.h"
#include "Platform/TrayMenuLayout.h"
#include "Platform/TrayMenuModel.h"

#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;
using vitalis::MenuIcon;
using vitalis::TrayMenuEntry;
using vitalis::TrayMenuKey;
using vitalis::TrayMenuLayout;
using vitalis::TrayMenuModel;
using vitalis::TrayMenuPainter;
using vitalis::TrayMenuPalette;

// Tolerance per channel: the pixels of an opaque fill are exact, the anti-aliased edges are not.
constexpr int kTolerance = 3;

std::vector<TrayMenuEntry> ThreeEntries()
{
    return {
        TrayMenuEntry{10, MenuIcon::Settings, L"Settings"},
        TrayMenuEntry{20, MenuIcon::About, L"About"},
        TrayMenuEntry{30, MenuIcon::Quit, L"Quit"},
    };
}

const std::vector<int> kShortLabels = {100, 100, 100};

// The factories of one test. COM is initialized for WIC on the test thread.
struct Environment {
    Environment()
    {
        // S_OK and S_FALSE both need the matching CoUninitialize. RPC_E_CHANGED_MODE means another test on this thread already
        // chose the apartment; that initialization stays, and this one is not undone. The factories work in either apartment.
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        initialized = SUCCEEDED(hr);
        ready = SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) &&
                SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.GetAddressOf()))) &&
                SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                              reinterpret_cast<IUnknown**>(dwrite.GetAddressOf())));
    }
    ~Environment()
    {
        dwrite.Reset();
        wic.Reset();
        d2d.Reset();
        if (initialized) {
            CoUninitialize();
        }
    }
    Environment(const Environment&) = delete;
    Environment& operator=(const Environment&) = delete;

    bool initialized = false;
    bool ready = false;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IDWriteFactory> dwrite;
};

// Premultiplied BGRA rows, top-down. The menu is opaque, so the premultiplied values are the straight ones.
struct Canvas {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> bgra;
};

struct Rgb {
    int r;
    int g;
    int b;
};

Rgb PixelAt(const Canvas& canvas, int x, int y)
{
    const std::size_t at = (static_cast<std::size_t>(y) * canvas.width + static_cast<std::size_t>(x)) * 4;
    return Rgb{canvas.bgra[at + 2], canvas.bgra[at + 1], canvas.bgra[at]};
}

bool Near(const Rgb& pixel, const vitalis::tokens::Rgba& color)
{
    return std::abs(pixel.r - color.r) <= kTolerance && std::abs(pixel.g - color.g) <= kTolerance &&
           std::abs(pixel.b - color.b) <= kTolerance;
}

// A render target of the menu, made the way the window makes its own. The window's HWND target is created without a DPI of
// its own, so it takes the system DPI: windowDpi stands for that DPI here, the DPI the layout was made for. The configuration
// is the one the window applies, ConfigureTrayMenuTarget.
ComPtr<ID2D1RenderTarget> MakeMenuTarget(const Environment& env, IWICBitmap* bitmap, unsigned windowDpi)
{
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    props.dpiX = static_cast<float>(windowDpi);
    props.dpiY = static_cast<float>(windowDpi);
    ComPtr<ID2D1RenderTarget> target;
    if (FAILED(env.d2d->CreateWicBitmapRenderTarget(bitmap, props, target.GetAddressOf()))) {
        return ComPtr<ID2D1RenderTarget>();
    }
    vitalis::ConfigureTrayMenuTarget(target.Get());
    return target;
}

// Draws the menu state into a WIC bitmap at dpi, the DPI of the layout. The draw call is the one the window makes, through
// ID2D1RenderTarget.
bool Render(const Environment& env, const TrayMenuLayout& layout, const TrayMenuPainter& painter, const TrayMenuPalette& palette,
            std::optional<std::size_t> highlighted, bool ring, unsigned dpi, Canvas& canvas)
{
    const UINT width = static_cast<UINT>(layout.width);
    const UINT height = static_cast<UINT>(layout.height);
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(env.wic->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bitmap.GetAddressOf()))) {
        return false;
    }
    ComPtr<ID2D1RenderTarget> target = MakeMenuTarget(env, bitmap.Get(), dpi);
    if (!target) {
        return false;
    }
    target->BeginDraw();
    painter.Draw(target.Get(), layout, palette, highlighted, ring);
    if (FAILED(target->EndDraw())) {
        return false;
    }
    canvas.width = width;
    canvas.height = height;
    const UINT stride = width * 4;
    canvas.bgra.assign(static_cast<std::size_t>(stride) * height, 0);
    return SUCCEEDED(bitmap->CopyPixels(nullptr, stride, static_cast<UINT>(canvas.bgra.size()), canvas.bgra.data()));
}

// Writes the canvas as an 8-bit PNG with straight alpha.
bool WritePng(const Environment& env, const std::filesystem::path& file, const Canvas& canvas)
{
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(env.wic->CreateStream(stream.GetAddressOf())) ||
        FAILED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) ||
        FAILED(env.wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf())) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), options.GetAddressOf())) ||
        FAILED(frame->Initialize(options.Get())) ||
        FAILED(frame->SetSize(canvas.width, canvas.height))) {
        return false;
    }
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&format))) {
        return false;
    }
    const UINT stride = canvas.width * 4;
    const std::vector<std::uint8_t>& pixels = canvas.bgra;
    return SUCCEEDED(frame->WritePixels(canvas.height, stride, static_cast<UINT>(pixels.size()),
                                        const_cast<BYTE*>(pixels.data()))) &&
           SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

// The text and glyph families of the menu, chosen as the window chooses them.
struct Families {
    std::wstring text;
    std::wstring icon;
};

Families ChooseFamilies(const Environment& env)
{
    return Families{vitalis::ChooseTrayMenuFont(env.dwrite.Get(), L"Segoe UI Variable Text", L"Segoe UI"),
                    vitalis::ChooseTrayMenuFont(env.dwrite.Get(), L"Segoe Fluent Icons", L"Segoe MDL2 Assets")};
}

// The ink of a canvas: the pixels inside the 1 px frame that differ from the card color, as a box whose right and bottom
// edges are exclusive. found is false when the canvas has no ink.
struct InkBox {
    bool found = false;
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

InkBox FindInk(const Canvas& canvas, const vitalis::tokens::Rgba& card)
{
    InkBox box;
    for (int y = 1; y < static_cast<int>(canvas.height) - 1; ++y) {
        for (int x = 1; x < static_cast<int>(canvas.width) - 1; ++x) {
            if (Near(PixelAt(canvas, x, y), card)) {
                continue;
            }
            if (!box.found) {
                box = InkBox{true, x, y, x + 1, y + 1};
            } else {
                box.left = std::min(box.left, x);
                box.top = std::min(box.top, y);
                box.right = std::max(box.right, x + 1);
                box.bottom = std::max(box.bottom, y + 1);
            }
        }
    }
    return box;
}

// A copy of the layout that draws one row only: the other rows lose their label and their glyph. The kept row draws its glyph
// when withGlyph is set and its label when withLabel is set, so the ink of that part can be measured alone.
TrayMenuLayout OnlyRow(const TrayMenuLayout& layout, std::size_t keep, bool withGlyph, bool withLabel)
{
    // The space glyph draws nothing.
    constexpr std::uint32_t kBlank = 0x20;
    TrayMenuLayout only = layout;
    for (std::size_t i = 0; i < only.items.size(); ++i) {
        vitalis::TrayMenuItemLayout& item = only.items[i];
        const bool shown = i == keep;
        if (!shown || !withLabel) {
            item.name.clear();
        }
        if (!shown || !withGlyph) {
            item.glyph = kBlank;
        }
    }
    return only;
}

}  // namespace

// The card, its 1 px border, the hovered pill and the keyboard focus ring are drawn at their places in the colors of the
// palette, at 96, 120 and 144 DPI, in both themes. The label is drawn inside the row.
TEST(tray_menu_renders_the_card_pill_and_focus_ring)
{
    const Environment env;
    CHECK(env.ready);
    if (!env.ready) {
        return;
    }
    const Families families = ChooseFamilies(env);
    const unsigned dpis[] = {96, 120, 144};
    const bool themes[] = {true, false};
    for (const bool light : themes) {
        const TrayMenuPalette palette = vitalis::TrayMenuPaletteFor(light);
        for (const unsigned dpi : dpis) {
            const TrayMenuLayout layout = vitalis::LayoutTrayMenu(ThreeEntries(), kShortLabels, dpi);
            const TrayMenuPainter painter(env.dwrite.Get(), layout.fontPx, layout.iconPx, families.text, families.icon);
            CHECK(painter.IsReady());
            const int pad = vitalis::PanelDipsToPixels(vitalis::kTrayMenuPaddingDip, dpi);
            const int rowMid0 = layout.items[0].row.top + (layout.items[0].row.bottom - layout.items[0].row.top) / 2;
            const int rowMid1 = layout.items[1].row.top + (layout.items[1].row.bottom - layout.items[1].row.top) / 2;

            // No hover: the card fills the padding, and the border is the first column and the first row.
            Canvas plain;
            CHECK(Render(env, layout, painter, palette, std::nullopt, false, dpi, plain));
            CHECK(Near(PixelAt(plain, 2, layout.height / 2), palette.card));
            CHECK(Near(PixelAt(plain, 0, layout.height / 2), palette.border));
            CHECK(Near(PixelAt(plain, 0, layout.height / 2 + 1), palette.border));
            CHECK(Near(PixelAt(plain, pad + 1, rowMid0), palette.card));

            // The first item hovered: the pill fills its row inside the padding, and the label is drawn on it.
            Canvas hover;
            CHECK(Render(env, layout, painter, palette, std::optional<std::size_t>(0), false, dpi, hover));
            CHECK(Near(PixelAt(hover, pad + 1, rowMid0), palette.pill));
            CHECK(Near(PixelAt(hover, layout.width - pad - 2, rowMid0), palette.pill));
            CHECK(Near(PixelAt(hover, pad + 1, rowMid1), palette.card));
            int differing = 0;
            const vitalis::TrayMenuRect label = layout.items[0].label;
            for (int y = label.top; y < label.bottom; ++y) {
                for (int x = label.left; x < label.right; ++x) {
                    const Rgb pixel = PixelAt(hover, x, y);
                    if (!Near(pixel, palette.pill)) {
                        ++differing;
                    }
                }
            }
            CHECK(differing > 0);

            // The second item focused from the keyboard: the 2 px ring in the focus color inside the pill's left edge.
            Canvas ringed;
            CHECK(Render(env, layout, painter, palette, std::optional<std::size_t>(1), true, dpi, ringed));
            CHECK(Near(PixelAt(ringed, pad, rowMid1), palette.focus));
            CHECK(Near(PixelAt(ringed, pad + 1, rowMid1), palette.focus));
            CHECK(Near(PixelAt(ringed, pad + 4, rowMid1), palette.pill));

            // The same item focused by the pointer: the pill, and no ring.
            Canvas pointed;
            CHECK(Render(env, layout, painter, palette, std::optional<std::size_t>(1), false, dpi, pointed));
            CHECK(Near(PixelAt(pointed, pad + 1, rowMid1), palette.pill));
        }
    }
}

// The look check: 2 themes x 3 DPIs x 3 states, written as PNG files when VITALIS_MENU_RENDER_DIR is set. The states come
// from the model, as the window drives them: no hover, the first item hovered by the pointer, and the second item focused
// by the keyboard (Down twice). Without the variable the renders are still made and checked, and nothing is written.
TEST(tray_menu_render_look_pngs)
{
    const Environment env;
    CHECK(env.ready);
    if (!env.ready) {
        return;
    }
    // The folder of the renders, from the environment; empty when the variable is not set.
    wchar_t folderBuffer[1024] = {};
    const DWORD folderLength = GetEnvironmentVariableW(L"VITALIS_MENU_RENDER_DIR", folderBuffer,
                                                       static_cast<DWORD>(std::size(folderBuffer)));
    // GetEnvironmentVariableW returns the length needed, with the terminator, when the buffer is too small: that is a failure, not a skip.
    const bool tooLong = folderLength >= std::size(folderBuffer);
    if (tooLong) {
        std::printf("VITALIS_MENU_RENDER_DIR is longer than %zu characters: no PNG is written\n", std::size(folderBuffer) - 1);
        CHECK(false);
    }
    const bool write = folderLength > 0 && !tooLong;
    const std::filesystem::path folder = write ? std::filesystem::path(std::wstring(folderBuffer, folderLength))
                                               : std::filesystem::path();
    const Families families = ChooseFamilies(env);
    const unsigned dpis[] = {96, 120, 144};
    const struct {
        const char* name;
        bool light;
    } themes[] = {{"light", true}, {"dark", false}};

    for (const auto& theme : themes) {
        const TrayMenuPalette palette = vitalis::TrayMenuPaletteFor(theme.light);
        for (const unsigned dpi : dpis) {
            const TrayMenuLayout layout = vitalis::LayoutTrayMenu(ThreeEntries(), kShortLabels, dpi);
            const TrayMenuPainter painter(env.dwrite.Get(), layout.fontPx, layout.iconPx, families.text, families.icon);
            CHECK(painter.IsReady());

            for (int state = 0; state < 3; ++state) {
                TrayMenuModel model({10, 20, 30});
                if (state == 1) {
                    model.PointerMove(std::optional<std::size_t>(0));
                } else if (state == 2) {
                    model.Key(TrayMenuKey::Down);
                    model.Key(TrayMenuKey::Down);
                }
                const char* stateName = state == 0 ? "none" : (state == 1 ? "hover1" : "focus2");
                Canvas canvas;
                CHECK(Render(env, layout, painter, palette, model.Focused(), model.FocusFromKeyboard(), dpi, canvas));
                // The left padding is card in every state, so the render is not blank and the card is where it belongs.
                CHECK(Near(PixelAt(canvas, 2, static_cast<int>(canvas.height) / 2), palette.card));
                if (write) {
                    const std::filesystem::path file =
                        folder / (std::string(theme.name) + "_" + std::to_string(dpi) + "_" + stateName + ".png");
                    std::error_code ec;
                    std::filesystem::create_directories(folder, ec);
                    CHECK(WritePng(env, file, canvas));
                }
            }
        }
    }
}

// The window configures its target to 96 DPI, so one DIP is one pixel. A target created at the system DPI, as the window's
// HWND target is by default, is not at 96 until ConfigureTrayMenuTarget runs.
TEST(tray_menu_target_is_configured_to_96_dpi)
{
    const Environment env;
    CHECK(env.ready);
    if (!env.ready) {
        return;
    }
    ComPtr<IWICBitmap> bitmap;
    CHECK(SUCCEEDED(env.wic->CreateBitmap(4, 4, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bitmap.GetAddressOf())));
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    props.dpiX = 120.0f;
    props.dpiY = 120.0f;
    ComPtr<ID2D1RenderTarget> target;
    CHECK(SUCCEEDED(env.d2d->CreateWicBitmapRenderTarget(bitmap.Get(), props, target.GetAddressOf())));
    float dpiX = 0.0f;
    float dpiY = 0.0f;
    target->GetDpi(&dpiX, &dpiY);
    CHECK_EQ(dpiX, 120.0f);
    vitalis::ConfigureTrayMenuTarget(target.Get());
    target->GetDpi(&dpiX, &dpiY);
    // The layout is in pixels at 96 DPI, so the target must read exactly 96 (not only the constant that names it).
    CHECK_EQ(dpiX, 96.0f);
    CHECK_EQ(dpiY, 96.0f);
}

// Each row's ink stays inside the row's rectangle at the window's DPI: the label and the glyph of one row, drawn alone, lie
// inside that row of TrayMenuLayout. A drawing scaled a second time puts a row past its rectangle.
TEST(tray_menu_row_ink_stays_inside_its_row_at_window_dpi)
{
    const Environment env;
    CHECK(env.ready);
    if (!env.ready) {
        return;
    }
    const Families families = ChooseFamilies(env);
    const TrayMenuPalette palette = vitalis::TrayMenuPaletteFor(true);
    const unsigned dpis[] = {96, 120, 144};
    for (const unsigned dpi : dpis) {
        const TrayMenuLayout layout = vitalis::LayoutTrayMenu(ThreeEntries(), kShortLabels, dpi);
        const TrayMenuPainter painter(env.dwrite.Get(), layout.fontPx, layout.iconPx, families.text, families.icon);
        CHECK(painter.IsReady());
        for (std::size_t row = 0; row < layout.items.size(); ++row) {
            Canvas canvas;
            CHECK(Render(env, OnlyRow(layout, row, true, true), painter, palette, std::nullopt, false, dpi, canvas));
            const InkBox ink = FindInk(canvas, palette.card);
            const vitalis::TrayMenuRect& rect = layout.items[row].row;
            const bool inside = ink.found && ink.left >= rect.left && ink.right <= rect.right && ink.top >= rect.top &&
                                ink.bottom <= rect.bottom;
            if (!inside) {
                std::printf("row %zu at %u DPI: ink %d,%d-%d,%d outside the row %d,%d-%d,%d\n", row, dpi, ink.left, ink.top,
                            ink.right, ink.bottom, rect.left, rect.top, rect.right, rect.bottom);
            }
            CHECK(inside);
        }
    }
}

// The bottom edge is not cut: the 1 px frame under the card is whole, and the last row's ink ends inside its row, above the
// padding at the bottom. A row drawn past the window's bottom edge loses its last pixels and breaks the frame.
TEST(tray_menu_bottom_frame_and_last_row_are_not_clipped_at_window_dpi)
{
    const Environment env;
    CHECK(env.ready);
    if (!env.ready) {
        return;
    }
    const Families families = ChooseFamilies(env);
    const TrayMenuPalette palette = vitalis::TrayMenuPaletteFor(true);
    const unsigned dpis[] = {96, 120, 144};
    for (const unsigned dpi : dpis) {
        const TrayMenuLayout layout = vitalis::LayoutTrayMenu(ThreeEntries(), kShortLabels, dpi);
        const TrayMenuPainter painter(env.dwrite.Get(), layout.fontPx, layout.iconPx, families.text, families.icon);
        CHECK(painter.IsReady());
        const std::size_t last = layout.items.size() - 1;

        // The whole menu: the frame row under the card is the border color from the left corner to the right one.
        Canvas whole;
        CHECK(Render(env, layout, painter, palette, std::nullopt, false, dpi, whole));
        const int bottomRow = layout.height - 1;
        int framePixels = 0;
        for (int x = 1; x < layout.width - 1; ++x) {
            if (Near(PixelAt(whole, x, bottomRow), palette.border)) {
                ++framePixels;
            }
        }
        CHECK_EQ(framePixels, layout.width - 2);

        // The last row alone: its ink stays inside its row rectangle, which ends above the bottom padding.
        Canvas lastRow;
        CHECK(Render(env, OnlyRow(layout, last, true, true), painter, palette, std::nullopt, false, dpi, lastRow));
        const InkBox ink = FindInk(lastRow, palette.card);
        const vitalis::TrayMenuRect& rect = layout.items[last].row;
        CHECK(ink.found && ink.bottom <= rect.bottom && ink.bottom < bottomRow);
    }
}

// The icons of two rows are one row pitch apart at the window's DPI: the glyphs of rows 0 and 1, drawn alone, have centers
// one row height apart, within 1 px.
TEST(tray_menu_icon_centers_are_one_row_pitch_apart_at_window_dpi)
{
    const Environment env;
    CHECK(env.ready);
    if (!env.ready) {
        return;
    }
    const Families families = ChooseFamilies(env);
    const TrayMenuPalette palette = vitalis::TrayMenuPaletteFor(true);
    const unsigned dpis[] = {96, 120, 144};
    for (const unsigned dpi : dpis) {
        const TrayMenuLayout layout = vitalis::LayoutTrayMenu(ThreeEntries(), kShortLabels, dpi);
        const TrayMenuPainter painter(env.dwrite.Get(), layout.fontPx, layout.iconPx, families.text, families.icon);
        CHECK(painter.IsReady());
        double centers[2] = {0.0, 0.0};
        for (std::size_t row = 0; row < 2; ++row) {
            Canvas canvas;
            CHECK(Render(env, OnlyRow(layout, row, true, false), painter, palette, std::nullopt, false, dpi, canvas));
            const InkBox ink = FindInk(canvas, palette.card);
            CHECK(ink.found);
            centers[row] = (ink.top + ink.bottom) / 2.0;
        }
        const double pitch = layout.items[1].row.top - layout.items[0].row.top;
        const double measured = centers[1] - centers[0];
        if (std::fabs(measured - pitch) > 1.0) {
            std::printf("icon centers at %u DPI: %.1f and %.1f, measured pitch %.1f, row pitch %.1f\n", dpi, centers[0],
                        centers[1], measured, pitch);
            std::printf("  text family %ls, icon family %ls\n", families.text.c_str(), families.icon.c_str());
        }
        CHECK(std::fabs(measured - pitch) <= 1.0);
    }
}

// MeasureLabels gives one width per entry: the width of the label text in the menu's font, and 0 for an empty label. The
// measured widths size the menu, so a label that measures 0 would give a menu too narrow for its text.
TEST(tray_menu_measure_labels_gives_one_width_per_entry)
{
    const Environment env;
    CHECK(env.ready);
    if (!env.ready) {
        return;
    }
    const Families families = ChooseFamilies(env);
    const TrayMenuLayout layout = vitalis::LayoutTrayMenu(ThreeEntries(), kShortLabels, 96);
    const TrayMenuPainter painter(env.dwrite.Get(), layout.fontPx, layout.iconPx, families.text, families.icon);
    CHECK(painter.IsReady());

    std::vector<TrayMenuEntry> entries = ThreeEntries();  // Settings, About, Quit
    entries[1].label.clear();
    const std::vector<int> widths = painter.MeasureLabels(entries);
    CHECK_EQ(widths.size(), entries.size());
    if (widths.size() != entries.size()) {
        return;
    }
    CHECK(widths[0] > 0);
    CHECK_EQ(widths[1], 0);
    CHECK(widths[2] > 0);
    // "Settings" has more letters than "Quit" in any font the system has, so its width is the larger.
    CHECK(widths[0] > widths[2]);

    const std::vector<TrayMenuEntry> none;
    CHECK(painter.MeasureLabels(none).empty());
}
