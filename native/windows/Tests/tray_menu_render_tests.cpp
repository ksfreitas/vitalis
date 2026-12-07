// Tests for the Direct2D drawing of the tray context menu (Platform/TrayMenuDraw, FR-025, adr/0008 amendment of 2026-12-06).
// The menu is drawn into a WIC bitmap render target, so no window is needed. The pixel checks read the card, the border,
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

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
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
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        initialized = SUCCEEDED(hr);
        ready = initialized && SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) &&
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

// Draws the menu state into a WIC bitmap. The draw call is the one the window makes, through ID2D1RenderTarget.
bool Render(const Environment& env, const TrayMenuLayout& layout, const TrayMenuPainter& painter, const TrayMenuPalette& palette,
            std::optional<std::size_t> highlighted, bool ring, Canvas& canvas)
{
    const UINT width = static_cast<UINT>(layout.width);
    const UINT height = static_cast<UINT>(layout.height);
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(env.wic->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bitmap.GetAddressOf()))) {
        return false;
    }
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1RenderTarget> target;
    if (FAILED(env.d2d->CreateWicBitmapRenderTarget(bitmap.Get(), props, target.GetAddressOf()))) {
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
            CHECK(Render(env, layout, painter, palette, std::nullopt, false, plain));
            CHECK(Near(PixelAt(plain, 2, layout.height / 2), palette.card));
            CHECK(Near(PixelAt(plain, 0, layout.height / 2), palette.border));
            CHECK(Near(PixelAt(plain, 0, layout.height / 2 + 1), palette.border));
            CHECK(Near(PixelAt(plain, pad + 1, rowMid0), palette.card));

            // The first item hovered: the pill fills its row inside the padding, and the label is drawn on it.
            Canvas hover;
            CHECK(Render(env, layout, painter, palette, std::optional<std::size_t>(0), false, hover));
            CHECK(Near(PixelAt(hover, pad + 1, rowMid0), palette.pill));
            CHECK(Near(PixelAt(hover, layout.width - pad - 2, rowMid0), palette.pill));
            CHECK(Near(PixelAt(hover, pad + 1, rowMid1), palette.card));
            int differing = 0;
            const vitalis::PanelRect label = layout.items[0].label;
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
            CHECK(Render(env, layout, painter, palette, std::optional<std::size_t>(1), true, ringed));
            CHECK(Near(PixelAt(ringed, pad, rowMid1), palette.focus));
            CHECK(Near(PixelAt(ringed, pad + 1, rowMid1), palette.focus));
            CHECK(Near(PixelAt(ringed, pad + 4, rowMid1), palette.pill));

            // The same item focused by the pointer: the pill, and no ring.
            Canvas pointed;
            CHECK(Render(env, layout, painter, palette, std::optional<std::size_t>(1), false, pointed));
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
    const char* folder = std::getenv("VITALIS_MENU_RENDER_DIR");
    const bool write = folder != nullptr && folder[0] != '\0';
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
                CHECK(Render(env, layout, painter, palette, model.Focused(), model.FocusFromKeyboard(), canvas));
                if (write) {
                    const std::filesystem::path file = std::filesystem::path(folder) /
                                                       (std::string(theme.name) + "_" + std::to_string(dpi) + "_" + stateName + ".png");
                    std::error_code ec;
                    std::filesystem::create_directories(std::filesystem::path(folder), ec);
                    CHECK(WritePng(env, file, canvas));
                }
            }
        }
    }
}
