#pragma once
// Tray icon renderer for the Windows notification area (FR-010, FR-011, FR-013, FR-014, US-011).
//
// One indicator is a square: the label on top (34% of the height, semibold), then the value
// below as a number (64% of the height, 56% with three digits), a bar, or five columns. Everything
// is drawn at the exact pixel size requested; a bitmap is never stretched. Text uses grayscale
// antialiasing and whole-pixel baselines.
//
// A network indicator (TrayIconSpec::arrow is Down or Up) has a label row with a solid arrow in
// front of DN or UP, and a number row with the value and its unit letter glued to it ("25K"). The
// arrow is geometry, never a glyph of the font. Crisp mode (16 px only) draws with the pixel master
// (PixelMaster): one or two digits for the other indicators, and the whole label and number of a
// network icon with the net tables of the pixel master. The renderer owns no windows: Direct2D,
// DirectWrite and WIC objects only. Besides COM setup, CreateIcon makes the icon with GetDC, ReleaseDC, CreateDIBSection,
// CreateBitmap, CreateIconIndirect and DeleteObject; no other Win32 call is made here.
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

// Direction of a network indicator. None for every other indicator. The arrow is drawn from this
// field, never from the label text.
enum class NetArrow { None, Down, Up };

// One indicator to draw. Plain data; the renderer keeps nothing between calls.
struct TrayIconSpec {
    enum class Style { Number, Bar, Columns };

    std::wstring label;               // caps label, e.g. L"CPU", L"GPU0", L"SSD", or L"DN" and L"UP" for the network
    std::wstring text;                // number style value, up to 3 digits, e.g. L"53", L"181"; a network value
                                      // keeps its unit letter, e.g. L"25K" or L"181K"
    std::uint8_t state = 0;           // 0 normal, 1 warning, 2 critical, 3 unavailable, 4 no thresholds
    Style style = Style::Number;
    NetArrow arrow = NetArrow::None;  // network direction: the arrow in front of the label
    float level = 0.0f;               // bar fill, 0 to 1
    float columns[5] = {};            // column heights, 0 to 1, oldest first
    bool lightTaskbar = false;        // taskbar theme: a light taskbar gets the dark ink
    bool alertColor = true;           // states 1 and 2 color the value (not the label)
    bool crisp = false;               // 16 px pixel-master drawing (digits, or a network icon); other sizes ignore it
    std::uint32_t sizePx = 16;        // exact icon edge in pixels, 16 to 256
};

// Pixel layout of one icon. Font sizes are in pixels; positions are whole pixels from the top.
struct TrayLayout {
    float labelFontPx = 0.0f;      // 34% of the height; a network label at least 6 px
    float numberFontPx = 0.0f;     // 64% of the height, 56% with three digits; a network value 58%, or 50% with four characters
    int labelBaseline = 0;         // label glyphs sit on this row boundary
    int valueBaseline = 0;         // number, bar and column bottom: 6% above the edge, at least 1 px
    int inset = 0;                 // left and right gap of the bar track, in pixels
    int barThickness = 0;          // bar track and fill height: 4 px at 16 px, scaled
};

// Layout for an icon of sizePx with digitCount characters of value text (a network value counts its unit
// letter). Crisp mode (16 px only) of the other indicators moves the label band up to the pixel master's number
// row, so the label stays above the digits. A network icon has the layout of its vector drawing in every mode.
TrayLayout ComputeTrayLayout(std::uint32_t sizePx, std::size_t digitCount, bool crisp, NetArrow arrow = NetArrow::None);

// Geometry of the network arrow at one size, in pixels. The arrow stands on the label baseline: height rows in
// all, a head of headHeight rows (counted from its tip) that is width columns wide at its base, and a stem of
// stemWidth columns centered in the head. gap is the space between the arrow and the label text after it.
struct NetArrowShape {
    int width = 0;
    int height = 0;
    int stemWidth = 0;
    int headHeight = 0;
    int gap = 0;
};

// The arrow at a size: height 30% of the size, width 26% (one pixel more when the stem's parity needs it),
// stem 18% of the width (at least 1 px), head 60% of the height and gap 5% (at least 1 px). Percentages are
// rounded half up to whole pixels.
NetArrowShape ComputeNetArrowShape(std::uint32_t sizePx);

// The pixel counts that a bar and a column draw at sizePx: the fill of a bar level (0 to 1) across the track, and the
// height of one column value (0 to 1) over the columns area. The icon cache key hashes these counts (TrayModel's
// DataHash), so two readings that draw the same pixels share one icon. Values outside 0 to 1 are clamped; NaN reads as 0.
int BarFillPixels(float level, std::uint32_t sizePx);
int ColumnHeightPixels(float value, std::uint32_t sizePx);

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

    // The text family the renderer draws with: Segoe UI Variable Text when it is installed, else Segoe UI.
    const std::wstring& FontFamily() const { return fontFamily_; }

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
