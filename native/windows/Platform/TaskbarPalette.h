#pragma once
// Colors of the taskbar widget (FR-009, US-005, D-004; architecture Decision 11). Pure: the caller reads the
// system theme, ColorPrevalence and the accent color and passes them in. Nothing is sampled from the pixels
// under the widget, and no Win32 call is made here.
//
// The base is the accent color when the accent is shown on the taskbar (ColorPrevalence), otherwise the taskbar
// token of the system theme. The ink is the dark tray-ink (light token set) or the white tray-ink (dark token
// set), whichever has the higher WCAG 2.x contrast ratio against the base. The status colors come from the token
// set of the chosen ink.

#include "Tokens.h"

namespace vitalis {

// Inputs of the palette, read by the caller from the system settings.
struct TaskbarPaletteInput {
    bool systemUsesLightTheme = false;            // SystemUsesLightTheme
    bool accentOnTaskbar = false;                 // ColorPrevalence: the accent color is shown on the taskbar
    tokens::Rgba accent{0x00, 0x63, 0xB1, 0xFF};  // StartColorMenu, or DWM AccentColor if missing; the alpha is not used
};

// Colors of the widget. Alpha 255 is opaque.
struct TaskbarPalette {
    tokens::Rgba ink{};       // tray-ink of the chosen token set
    tokens::Rgba label{};     // ink at 0.65 of its alpha
    tokens::Rgba dim{};       // ink at 0.5 of its alpha
    tokens::Rgba labelDim{};  // ink at 0.35 of its alpha
    tokens::Rgba warning{};   // status-warn of the chosen token set
    tokens::Rgba critical{};  // status-crit of the chosen token set
};

// The palette for the inputs.
TaskbarPalette MakeTaskbarPalette(const TaskbarPaletteInput& input);

// True when the dark ink has the higher WCAG 2.x contrast ratio against base; the white ink otherwise, and on a tie.
bool UseDarkInk(const tokens::Rgba& base);

// WCAG 2.x contrast ratio of two colors, from 1 (no contrast) to 21 (black on white). The alpha is not used.
double ContrastRatio(const tokens::Rgba& a, const tokens::Rgba& b);

}  // namespace vitalis
