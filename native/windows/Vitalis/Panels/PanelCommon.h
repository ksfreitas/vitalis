#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
// Shared drawing and layout helpers of the module panels (design PopoverPanel, ModuleDetails, HoverDetail).
// Direct2D and DirectWrite, with the design tokens of Platform/Tokens.h. Coordinates are DIPs from the top-left
// corner of the panel content (the content rectangle is always 340 wide and starts at 0,0).

#include "Platform/PanelRules.h"
#include "Platform/Tokens.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

namespace vitalis::panel {

// Layout constants (DIPs). space-3 = 12, space-2 = 8, radius-md = 8, radius-sm = 4.
inline constexpr float kWidth = 340.0f;
inline constexpr float kPad = 12.0f;
inline constexpr float kGap = 8.0f;
inline constexpr float kCardRadius = 8.0f;
inline constexpr float kSmallRadius = 4.0f;
inline constexpr float kHeroHeight = 32.0f;
inline constexpr float kTitleHeight = 18.0f;
inline constexpr float kCaptionHeight = 14.0f;
inline constexpr float kReadoutHeight = 16.0f;
inline constexpr float kNumberRowPitch = 18.0f;       // one numbers row: 16 + 2
inline constexpr float kProcessRowPitch = 22.0f;
// Columns of a process row (the list is 292 DIP wide). The value column fits the longest rate the core formats, "1.023,9
// MiB/s" (13 characters in Cascadia Mono at 12 px), with a margin.
inline constexpr float kProcessNameWidth = 132.0f;
inline constexpr float kProcessColumnGap = 8.0f;
inline constexpr float kProcessBarWidth = 48.0f;
inline constexpr float kProcessBarHeight = 6.0f;
inline constexpr float kProcessValueWidth = 96.0f;
// Room of the state line under the hero: the header width (316 DIP) less the state dot (8 DIP) and its gap (4 DIP).
inline constexpr float kStateLineRoom = 304.0f;

using Microsoft::WRL::ComPtr;

// Font families of the design and the locale of the text formats. DirectWrite substitutes the system font when a family is
// missing.
inline constexpr wchar_t kSansFamily[] = L"Segoe UI Variable Text";
inline constexpr wchar_t kMonoFamily[] = L"Cascadia Mono";
inline constexpr wchar_t kStyleLocale[] = L"en-us";

// Text formats of the design type styles. Each format has no word wrap and is trimmed with an ellipsis.
// A member is null when DirectWrite fails; Valid() is true when all are created.
struct TextStyles {
    ComPtr<IDWriteTextFormat> title;        // 13 px, weight 600, sans
    ComPtr<IDWriteTextFormat> body;         // 13 px, weight 400, sans
    ComPtr<IDWriteTextFormat> caption;      // 11 px, weight 400, sans
    ComPtr<IDWriteTextFormat> captionMono;  // 11 px, weight 400, mono
    ComPtr<IDWriteTextFormat> readout;      // 12 px, weight 400, mono
    ComPtr<IDWriteTextFormat> label;        // 12 px, weight 400, sans
    ComPtr<IDWriteTextFormat> hero;         // 28 px, weight 600, sans
    bool Valid() const;
};
TextStyles MakeTextStyles(IDWriteFactory* dwrite);

// Horizontal alignment of one line of text.
enum class Align { Left, Center, Right };

D2D1_COLOR_F ToColor(const tokens::Rgba& color);
// Solid brush of a color for rt, kept by the drawing cache: the same color gives the same brush until ReleaseDrawingCache.
// Null when rt is null or the brush cannot be created.
ComPtr<ID2D1SolidColorBrush> MakeBrush(ID2D1RenderTarget* rt, const tokens::Rgba& color);
ComPtr<ID2D1SolidColorBrush> MakeBrush(ID2D1RenderTarget* rt, const D2D1_COLOR_F& color);
// Stroke style of the chart drawer, kept by the drawing cache: round caps and joins, or the dashed flat guide. Null when
// rt is null or the style cannot be created. The pointer stays valid until ReleaseDrawingCache.
ID2D1StrokeStyle* ChartStrokeStyle(ID2D1RenderTarget* rt, bool dashed);
// Drops the brushes, stroke styles and tabular typography kept between paints. A brush belongs to the render target that
// made it, so the panel window calls this whenever it releases its target (also on D2DERR_RECREATE_TARGET).
void ReleaseDrawingCache();
// Series color by slot: 0 .. 5 are series-a .. series-f; other values give series-a.
tokens::Rgba SeriesColor(const tokens::ThemeColors& theme, int slot);

// Rectangle fill and outline; radius 0 gives square corners. StrokeRect centers the outline on the edge.
void FillRect(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, const tokens::Rgba& color, float radius = 0.0f);
void StrokeRect(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, const tokens::Rgba& color, float radius, float width);
void FillDot(ID2D1RenderTarget* rt, float cx, float cy, float radius, const tokens::Rgba& color);
// Ring gauge inside box (a square, DIP). The track is a full circle in track; the arc is percent (0 to 100, clamped; a
// value that is not a number draws no arc) from 12 o'clock clockwise in arc. stroke is the width of both, centered on the
// circle, with flat ends (design PopoverPanel).
void DrawRing(ID2D1RenderTarget* rt, const D2D1_RECT_F& box, float stroke, double percent, const tokens::Rgba& track,
              const tokens::Rgba& arc);
// surface-raised card, radius-md.
void DrawCard(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, const tokens::ThemeColors& theme);
// Keyboard focus ring: 2 DIP stroke in focus, drawn inside rect (inset by 1 DIP).
void DrawFocusRing(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, const tokens::ThemeColors& theme, float radius);
// Keyboard focus ring outside the control: its inner edge touches the control and its outer edge is 2 DIP out. The
// ring uses the corner radius of the control plus kFocusRingOffset (PanelGeometry.h), so the corners are concentric.
void DrawOutsideFocusRing(ID2D1RenderTarget* rt, const D2D1_RECT_F& control, const tokens::ThemeColors& theme,
                          float radius);

// One line of text. The text top is rect.top; rect.left and rect.right bound it; no wrap; tabular figures for
// every text; trimmed with an ellipsis when it does not fit. Silently does nothing when a factory call fails.
void DrawLine(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, IDWriteTextFormat* format, const std::wstring& text,
              const D2D1_RECT_F& rect, const tokens::Rgba& color, Align align = Align::Left);
// Width in DIPs of one line of text in format (no wrap, tabular figures).
float MeasureLine(IDWriteFactory* dwrite, IDWriteTextFormat* format, const std::wstring& text);
// The distance in DIPs from the top of a one-line text in format to its baseline. Lines of two formats are aligned on a
// baseline by moving each top by its own distance, so the text of a label and of its value share one baseline.
float LineBaseline(IDWriteFactory* dwrite, IDWriteTextFormat* format);

// Section title (title style, ink) with its top at top.
void DrawSectionTitle(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                      const tokens::ThemeColors& theme, const std::wstring& text, float left, float top);

// Hero value: metric-hero, right aligned to right, top at top (32 high), in the color of its state role (HeroValueRole and
// HeroValueColorField, Platform/PanelRules.h). Below it, at top + 34, the state line: a state dot
// (8 px diameter, color from StateColor), a 4 px gap, and stateLine (caption, ink-muted; the word and the limit, from
// ComposeStateLine), right aligned.
void DrawHero(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles, const tokens::ThemeColors& theme,
              const std::wstring& text, std::uint8_t state, const std::wstring& stateLine, float right, float top);

// Subtitle line (captionMono, ink-muted), trimmed to maxWidth.
void DrawSubtitle(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                  const tokens::ThemeColors& theme, const std::wstring& text, float left, float top, float maxWidth);

// Numbers grid: one row per item (panel::NumberRow, Platform/PanelRules.h), row i at top + i * kNumberRowPitch. The label
// (label style, ink-muted) starts at left, and the detail (the same style, ink-muted) follows it on the same baseline, cut
// where the value starts. The value (readout style, ink) is right aligned to right. The label is trimmed before the value.
void DrawNumbersGrid(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                     const tokens::ThemeColors& theme, const std::vector<NumberRow>& rows, float left, float right,
                     float top);

// Process list: row i at top + i * kProcessRowPitch. Columns from left: name (body, ink, kProcessNameWidth), gap,
// bar (kProcessBarWidth x kProcessBarHeight, track surface-sunken with radius-sm, fill series-a with length
// fraction * width, fraction clamped to 0..1), gap, value (readout, ink, right aligned, kProcessValueWidth).
// The value column ends at right, so right - left must equal kProcessNameWidth + gap + bar + gap + value. The rows are
// panel::ProcessRowView (Platform/PanelRules.h).
void DrawProcessList(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                     const tokens::ThemeColors& theme, const std::vector<ProcessRowView>& rows, float left, float right,
                     float top);
// The line of an empty process card: one muted line (body style) in the first row, at rowTop, with the name's baseline.
// text is left out when it is empty.
void DrawProcessEmptyLine(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                          const tokens::ThemeColors& theme, const std::wstring& text, float left, float right,
                          float rowTop);

// String-table text in the system UI language (pt-BR fallback), by id. Empty when missing.
std::wstring Text(unsigned id);
// UTF-8 to UTF-16. Empty for empty or invalid input.
std::wstring Utf16(const std::string& text);
// State word and color (VtState: 0 normal, 1 warning, 2 critical, 3 unavailable, 4 no thresholds).
// Words: state.normal, state.warning, state.critical, state.unavailable, state.no_thresholds (strings::IDS_STATE_*), chosen
// by panel::StateWordId (Platform/PanelWordIds.h) and read from the string table.
// Colors: status-ok, status-warn, status-crit; unavailable and no thresholds use ink-muted. Unknown states: unavailable.
// The color role of a state is panel::StateRoleOf (Platform/PanelRules.h); this maps the role to the theme's color.
std::wstring StateWord(std::uint8_t state);
tokens::Rgba StateColor(const tokens::ThemeColors& theme, std::uint8_t state);

// Locale and system settings.
bool DayFirstDates();                  // user locale date order is day first (LOCALE_IDATE is 1 or 2)
std::int32_t LocalUtcOffsetMinutes();  // local time minus UTC now, in minutes (FileTimeToLocalFileTime)

}  // namespace vitalis::panel
