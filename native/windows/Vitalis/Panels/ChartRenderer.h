#pragma once
// Direct2D drawer for the panel history charts (FR-018, FR-019, FR-036; architecture Decision 2).
//
// The geometry comes from Platform/ChartGeometry.h, which tests.exe checks. This file only paints:
//   - track: the whole plot in surface-sunken, with radius-sm corners;
//   - stacked and mirrored bars: square ends, because the design shows no rounded bar ends;
//     series colors by slot (series-a .. series-f);
//   - zero line of a mirrored chart: border-strong, 1 DIP; 50% guide of a line chart: border,
//     dashed, 1 DIP;
//   - lines: 1.5 DIP with round joins, and a 14% fill of the series color down to the plot bottom;
//   - hover: a 1 DIP crosshair at the hovered bucket in border-strong, the bars of that bucket
//     outlined in ink, and a dot in the series color on each line at that bucket.
// Axis labels, the range selector and the value readout are drawn by the panel layouts.
//
// Charts never animate. Each call paints the whole chart from the geometry, so the system reduced
// motion setting (SPI_GETCLIENTAREAANIMATION) has nothing to switch off.
//
// Coordinates are DIPs; the DPI of the render target decides the pixels.

#include "Platform/ChartGeometry.h"
#include "Platform/Tokens.h"

#include <d2d1.h>

namespace vitalis {

// Paints geometry into rt with the colors of theme. hoverIndex is a bucket index, or a negative
// value for no hover. Returns false when rt is null or a Direct2D resource cannot be created.
bool DrawChart(ID2D1RenderTarget* rt, const ChartGeometry& geometry, const tokens::ThemeColors& theme, int hoverIndex);

}  // namespace vitalis
