#pragma once
// Tray icon renderer for the Windows notification area (FR-010, FR-011, FR-013, FR-014, US-011).
//
// One indicator is a square: the label on top (34% of the height, semibold), then the value
// below as a number (64% of the height, 56% with three digits), a bar, or five columns. Everything
// is drawn at the exact pixel size requested; a bitmap is never stretched. Text uses grayscale
// antialiasing and whole-pixel baselines. Crisp mode draws one or two digits at 16 px with the
// 3 x 5 pixel master (PixelMaster). The renderer owns no windows: Direct2D, DirectWrite and WIC
// objects only. The one Win32 call besides COM setup is CreateIconIndirect in CreateIcon.
//
// Colors come from Tokens.h: tray-ink of the taskbar theme for the ink and the label,
// tray-track for the empty part of the bar and columns, and status-warn or status-crit for the
// value only, in states 1 and 2 with alert color on.

#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vitalis {

// One indicator to draw. Plain data; the renderer keeps nothing between calls.
struct TrayIconSpec {
    enum class Style { Number, Bar, Columns };

    std::wstring label;            // caps label, e.g. L"CPU", L"GPU0", L"\u2193K"
    std::wstring text;             // number style value, up to 3 chars, e.g. L"53", L"181", L"25K"
    std::uint8_t state = 0;        // 0 normal, 1 warning, 2 critical, 3 unavailable, 4 no thresholds
    Style style = Style::Number;
    float level = 0.0f;            // bar fill, 0 to 1
    float columns[5] = {};         // column heights, 0 to 1, oldest first
    bool lightTaskbar = false;     // taskbar theme: a light taskbar gets the dark ink
    bool alertColor = true;        // states 1 and 2 color the value (not the label)
    bool crisp = false;            // 16 px pixel-master digits for one or two digits
    std::uint32_t sizePx = 16;     // exact icon edge in pixels, 16 to 256
};

// Pixel layout of one icon. Font sizes are in pixels; positions are whole pixels from the top.
struct TrayLayout {
    float labelFontPx = 0.0f;      // 34% of the height
    float numberFontPx = 0.0f;     // 64% of the height, 56% with three digits
    int labelBaseline = 0;         // label glyphs sit on this row boundary
    int valueBaseline = 0;         // number, bar and column bottom: 6% above the edge, at least 1 px
    int inset = 0;                 // left and right gap of the bar track, in pixels
    int barThickness = 0;          // bar track and fill height: 4 px at 16 px, scaled
};

// Layout for an icon of sizePx with digitCount characters of value text. Crisp mode (16 px only)
// moves the label band up to the pixel master's number row, so the label stays above the digits.
TrayLayout ComputeTrayLayout(std::uint32_t sizePx, std::size_t digitCount, bool crisp);

class TrayRenderer {
public:
    static constexpr std::uint32_t kMinSizePx = 16;
    static constexpr std::uint32_t kMaxSizePx = 256;

    // Creates the Direct2D, DirectWrite and WIC factories once. Initializes COM on this thread.
    TrayRenderer();
    ~TrayRenderer() = default;

    TrayRenderer(const TrayRenderer&) = delete;
    TrayRenderer& operator=(const TrayRenderer&) = delete;

    // True when all three factories exist.
    bool IsReady() const { return d2d_ && dwrite_ && wic_; }

    // Renders spec into a sizePx x sizePx premultiplied BGRA buffer, stride sizePx * 4, row 0 at the top.
    // Returns false for an unsupported size or when rendering fails.
    bool Render(const TrayIconSpec& spec, std::vector<std::uint8_t>& bgraPremultiplied);

    // Renders spec into an icon with straight alpha. The caller destroys the icon with DestroyIcon.
    // Returns nullptr when rendering fails.
    HICON CreateIcon(const TrayIconSpec& spec);

private:
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic_;
    std::wstring fontFamily_;  // "Segoe UI Variable Text" when installed, else "Segoe UI"
};

}  // namespace vitalis
