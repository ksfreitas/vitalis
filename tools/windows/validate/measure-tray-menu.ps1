# Measures a screenshot of the tray context menu (Host/TrayMenuWindow) at a given DPI.
# The card is the largest connected region of its fill color (the surface token of the theme) that has the size of a menu
# with the given number of rows (other regions of the same color on the screen are skipped). The window is the fill plus
# its frame: in the captures of this machine DWM draws one frame pixel on the right and bottom and a frame pixel plus one
# blend row on the top and left, so the window box is the fill grown by 2 px at the top and left and 1 px at the bottom
# and right. The rows are found by their ink (the text and glyph pixels that differ from the card fill). The sizes come
# from TrayMenuLayout.h, converted as TrayMenuDipsToPixels does, so the numbers can be compared with the layout rows.
#
# Usage: measure-tray-menu.ps1 -Png <file> -Dpi 120 -Rows 3 -Theme dark
# Output: the card rectangle, the ink bands of the card and of the icon column, the row pitch between the icon bands,
# and whether the last row lies inside its row rectangle above the bottom edge.
param(
    [Parameter(Mandatory)][string]$Png,
    [int]$Dpi = 120,
    [int]$Rows = 3,
    [ValidateSet('dark', 'light')][string]$Theme = 'dark'
)

Add-Type -AssemblyName System.Drawing

$source = @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public class VitalisMenuScan
{
    // The fill box of the card (the frame is one pixel outside it on each side).
    public int FillLeft, FillTop, FillRight, FillBottom;
    public List<int[]> InkBands = new List<int[]>();
    public List<int[]> IconBands = new List<int[]>();

    static bool Near(int argb, int r, int g, int b, int tolerance)
    {
        return Math.Abs(((argb >> 16) & 0xff) - r) <= tolerance
            && Math.Abs(((argb >> 8) & 0xff) - g) <= tolerance
            && Math.Abs((argb & 0xff) - b) <= tolerance;
    }

    static int Distance(int argb, int r, int g, int b)
    {
        return Math.Abs(((argb >> 16) & 0xff) - r) + Math.Abs(((argb >> 8) & 0xff) - g) + Math.Abs((argb & 0xff) - b);
    }

    // Consecutive rows that hold ink, as [first, last] pairs in absolute coordinates.
    static List<int[]> Bands(bool[] has, int offset)
    {
        var bands = new List<int[]>();
        int start = -1;
        for (int i = 0; i <= has.Length; i++) {
            bool on = i < has.Length && has[i];
            if (on && start < 0) {
                start = i;
            } else if (!on && start >= 0) {
                bands.Add(new int[] { start + offset, i - 1 + offset });
                start = -1;
            }
        }
        return bands;
    }

    // expectedFillWidth and expectedFillHeight are the fill box of a menu of the expected size (the window less its frame),
    // within tolerance pixels. Only a region of that size can be the card, so the rest of the screen is not measured.
    public static VitalisMenuScan Measure(Bitmap bmp, int[] card, int pad, int itemPad, int iconPx, int inset,
                                          int expectedFillWidth, int expectedFillHeight, int tolerance)
    {
        var result = new VitalisMenuScan();
        int w = bmp.Width;
        int h = bmp.Height;
        BitmapData data = bmp.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        int[] px = new int[w * h];
        Marshal.Copy(data.Scan0, px, 0, px.Length);
        bmp.UnlockBits(data);

        // The largest 4-connected region of the card fill color.
        bool[] seen = new bool[w * h];
        int[] stack = new int[w * h];
        int bestSize = 0;
        int bestLeft = 0, bestTop = 0, bestRight = -1, bestBottom = -1;
        for (int start = 0; start < w * h; start++) {
            if (seen[start] || !Near(px[start], card[0], card[1], card[2], 2)) {
                continue;
            }
            int size = 0;
            int left = int.MaxValue, top = int.MaxValue, right = -1, bottom = -1;
            int sp = 0;
            stack[sp++] = start;
            seen[start] = true;
            while (sp > 0) {
                int p = stack[--sp];
                size++;
                int x = p % w;
                int y = p / w;
                left = Math.Min(left, x);
                right = Math.Max(right, x);
                top = Math.Min(top, y);
                bottom = Math.Max(bottom, y);
                if (x > 0) TryPush(p - 1, px, seen, stack, ref sp, card);
                if (x < w - 1) TryPush(p + 1, px, seen, stack, ref sp, card);
                if (y > 0) TryPush(p - w, px, seen, stack, ref sp, card);
                if (y < h - 1) TryPush(p + w, px, seen, stack, ref sp, card);
            }
            int fillWidth = right - left + 1;
            int fillHeight = bottom - top + 1;
            bool menuSized = Math.Abs(fillWidth - expectedFillWidth) <= tolerance && Math.Abs(fillHeight - expectedFillHeight) <= tolerance;
            if (menuSized && size > bestSize) {
                bestSize = size;
                bestLeft = left;
                bestTop = top;
                bestRight = right;
                bestBottom = bottom;
            }
        }
        if (bestSize == 0) {
            return result;
        }
        result.FillLeft = bestLeft;
        result.FillTop = bestTop;
        result.FillRight = bestRight;
        result.FillBottom = bestBottom;

        // The window starts one pixel left and above the fill (the frame). Ink is searched in the fill rows, and the
        // inset keeps out the rounded corners, where the desktop shows through.
        int windowLeft = bestLeft - 1;
        int inkLeft = windowLeft + inset;
        int inkRight = bestRight + 1 - inset;
        int rowsCount = bestBottom - bestTop + 1;
        bool[] rowInk = new bool[rowsCount];
        bool[] iconInk = new bool[rowsCount];
        int iconLeft = windowLeft + pad + itemPad;
        int iconRight = iconLeft + iconPx - 1;
        for (int y = bestTop; y <= bestBottom; y++) {
            for (int x = inkLeft; x <= inkRight; x++) {
                if (Distance(px[y * w + x], card[0], card[1], card[2]) > 60) {
                    rowInk[y - bestTop] = true;
                    if (x >= iconLeft && x <= iconRight) {
                        iconInk[y - bestTop] = true;
                    }
                }
            }
        }
        result.InkBands = Bands(rowInk, bestTop);
        result.IconBands = Bands(iconInk, bestTop);
        return result;
    }

    static void TryPush(int q, int[] px, bool[] seen, int[] stack, ref int count, int[] card)
    {
        if (!seen[q] && Near(px[q], card[0], card[1], card[2], 2)) {
            seen[q] = true;
            stack[count++] = q;
        }
    }
}
'@
Add-Type -TypeDefinition $source -ReferencedAssemblies System.Drawing

# Round-half-up conversion of DIPs to pixels, as TrayMenuDipsToPixels does.
function Get-Px([int]$Dips) { [int][Math]::Floor(($Dips * $Dpi + 48) / 96) }

$pad = Get-Px 4
$itemPad = Get-Px 12
$iconPx = Get-Px 16
$rowHeight = Get-Px 36
$inset = Get-Px 12

if ($Theme -eq 'dark') { $card = [int[]]@(0x17, 0x18, 0x1b) } else { $card = [int[]]@(0xff, 0xff, 0xff) }

$loaded = [System.Drawing.Bitmap]::FromFile((Resolve-Path -LiteralPath $Png).Path)
$bmp = New-Object System.Drawing.Bitmap $loaded.Width, $loaded.Height, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$graphics = [System.Drawing.Graphics]::FromImage($bmp)
$graphics.DrawImage($loaded, 0, 0, $loaded.Width, $loaded.Height)
$graphics.Dispose()
$loaded.Dispose()

# The window is at least 220 DIP wide (the widest label of the default entries fits inside that) and Rows rows high. Its fill
# is 3 px smaller on each axis than the window (see the header), so only a fill of that size is taken as the card.
$expectedFillWidth = (Get-Px 220) - 3
$expectedFillHeight = 2 * $pad + $Rows * $rowHeight - 3
$scan = [VitalisMenuScan]::Measure($bmp, $card, $pad, $itemPad, $iconPx, $inset, $expectedFillWidth, $expectedFillHeight, 12)
$bmp.Dispose()

if ($scan.FillRight -le 0) {
    throw "No card fill found in $Png (theme $Theme, DPI $Dpi)."
}

# The window box: the fill plus the frame and the DWM blend row (see the header).
$windowLeft = $scan.FillLeft - 2
$windowTop = $scan.FillTop - 2
$windowRight = $scan.FillRight + 1
$windowBottom = $scan.FillBottom + 1
$cardWidth = $windowRight - $windowLeft + 1
$cardHeight = $windowBottom - $windowTop + 1
$expectedHeight = 2 * $pad + $Rows * $rowHeight

$iconCenters = @($scan.IconBands | ForEach-Object { ($_[0] + $_[1]) / 2.0 })
$pitches = @()
for ($i = 1; $i -lt $iconCenters.Count; $i++) { $pitches += $iconCenters[$i] - $iconCenters[$i - 1] }

# The last row lies inside its row rectangle when its ink stays between the top and the bottom of that row, and the
# bottom edge of the fill is below the row (the padding under the last row is free of ink).
$lastRowTop = $windowTop + $pad + ($Rows - 1) * $rowHeight
$lastRowBottom = $lastRowTop + $rowHeight
$lastInside = $false
if ($scan.InkBands.Count -gt 0) {
    $lastBand = $scan.InkBands[$scan.InkBands.Count - 1]
    $lastInside = ($lastBand[0] -ge $lastRowTop) -and ($lastBand[1] -lt $lastRowBottom) -and ($lastBand[1] -lt $scan.FillBottom)
}

[pscustomobject]@{
    Png = $Png
    Dpi = $Dpi
    Theme = $Theme
    FillBox = "$($scan.FillLeft),$($scan.FillTop) - $($scan.FillRight),$($scan.FillBottom)"
    CardWidth = $cardWidth
    CardHeight = $cardHeight
    ExpectedCardHeight = $expectedHeight
    InkBands = (($scan.InkBands | ForEach-Object { '{0}-{1}' -f $_[0], $_[1] }) -join ', ')
    IconCenters = (($iconCenters | ForEach-Object { '{0:N1}' -f $_ }) -join ', ')
    RowPitch = (($pitches | ForEach-Object { '{0:N1}' -f $_ }) -join ', ')
    ExpectedRowPitch = $rowHeight
    LastRowInside = $lastInside
} | Format-List
