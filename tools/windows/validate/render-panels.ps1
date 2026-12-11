<#
.SYNOPSIS
Renders every click panel fixture and every floating row chart case with the offscreen renderer and checks the PNG files.

.DESCRIPTION
The first section runs Vitalis.exe --render-panel for each built-in fixture (cpu, cpu-hybrid, mem, gpu, disk, net, net-elevated,
tmp) at 96 and 120 DPI, in the dark and the light theme, with --locale pt-BR --lang pt-BR so the text does not depend on this
machine. Each render writes <fixture>-<dpi>-<theme>.png into the output folder.

The second section runs Vitalis.exe --render-row-graph for the row cases of $rowCases (cpu-hybrid row 0, net row 0, mem row 0,
gpu row 0, disk row 0, disk row 3 and tmp row 0; the row index counts the rows with a history), at 96 and 120 DPI, in the dark
and the light theme, into the same output folder. Each render writes rowgraph-<fixture>-<row>-<dpi>-<theme>.png.

Nothing needs a display or a session: the renderer creates no window, no tray icon and no mutex, and it reads and writes no
data folder.

Checks per file (the colours are the design tokens of Platform/Tokens.h, kDark and kLight):
  - the file exists and is larger than 4 KB;
  - the width is 340 DIP at the DPI (340 pixels at 96 DPI, 425 pixels at 120 DPI), and the height is at least 100 pixels;
  - the picture is not blank: more than 40 distinct colours (a blank panel has 3 or 4; the smallest real panel, the
    temperature one, has about 60);
  - the card colour (kSurfaceRaised) covers at least 5 % of the picture;
  - the bottom border is drawn: in one of the last three rows, at least 90 % of the columns are nearer the border colour
    (kBorder) than the surface colour (kSurface), so the bottom edge is not clipped.
Then the CPU panel at 120 DPI dark is rendered a second time and its SHA-256 must equal the first (byte-identical renders).

Checks per row chart file: exit code 0; the file exists; the width is 300 DIP at the DPI (300 pixels at 96 DPI, 375 pixels at
120 DPI, one pixel allowed either way); the height is between 150 and 500 DIP; the picture has more than 40 distinct colours.
Then the first row chart (cpu-hybrid, row 0, 96 DPI dark) is rendered a second time and its SHA-256 must equal the first.

The run refuses to start while another Vitalis or VitalisSettings process runs. It records whether %LOCALAPPDATA%\Vitalis
exists before and after the renders (presence only; the folder contents are not compared) and checks that no Vitalis
process is left running after each render, panel or row chart.

.PARAMETER VitalisPath
Vitalis.exe to run. Default: native\windows\build\Release\x64\Vitalis.exe under the repository root (the Directory.Build.props
default build root). Point it at a build with /p:VitalisBuildRoot to test another tree.

.PARAMETER OutputDir
Folder of the PNG files. Default: %TEMP%\vitalis-live\panels.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\validate\render-panels.ps1 -VitalisPath native\windows\build\Debug\x64\Vitalis.exe
#>
[CmdletBinding()]
param(
    [string]$VitalisPath,

    [string]$OutputDir
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
if ([string]::IsNullOrWhiteSpace($VitalisPath)) {
    $VitalisPath = Join-Path $repoRoot 'native\windows\build\Release\x64\Vitalis.exe'
}
if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $OutputDir = Join-Path ([System.IO.Path]::GetTempPath()) 'vitalis-live\panels'
}
$vitalisFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($VitalisPath)
$outputFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDir)

if (-not (Test-Path -LiteralPath $vitalisFull -PathType Leaf)) {
    throw "Vitalis.exe not found: $vitalisFull"
}
if (@(Get-Process -Name 'Vitalis', 'VitalisSettings' -ErrorAction SilentlyContinue).Count -gt 0) {
    throw 'A Vitalis or VitalisSettings process is already running. Close it first; this script does not attach to an instance it did not start.'
}

# The pixel reader: loads a PNG once and counts what the checks need. Colours are 0xRRGGBB.
if (-not ('PanelPixels' -as [type])) {
    Add-Type -AssemblyName System.Drawing
    Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public static class PanelPixels
{
    // Returns width, height, distinct colours, card pixels, surface pixels and 1 when the bottom border is drawn, else 0.
    public static int[] Measure(string path, int card, int surface, int border, int tolerance)
    {
        using (Bitmap bitmap = new Bitmap(path))
        {
            int width = bitmap.Width;
            int height = bitmap.Height;
            BitmapData data = bitmap.LockBits(new Rectangle(0, 0, width, height), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            try
            {
                int stride = data.Stride;
                byte[] bytes = new byte[stride * height];
                Marshal.Copy(data.Scan0, bytes, 0, bytes.Length);
                HashSet<int> colours = new HashSet<int>();
                int cardPixels = 0;
                int surfacePixels = 0;
                for (int y = 0; y < height; y++)
                {
                    for (int x = 0; x < width; x++)
                    {
                        int i = y * stride + x * 4;
                        int rgb = (bytes[i + 2] << 16) | (bytes[i + 1] << 8) | bytes[i];
                        colours.Add(rgb);
                        if (Near(rgb, card, tolerance)) cardPixels++;
                        if (Near(rgb, surface, tolerance)) surfacePixels++;
                    }
                }
                bool bottomBorder = false;
                for (int y = height - 1; y >= height - 3 && y >= 0 && !bottomBorder; y--)
                {
                    int columns = 0;
                    int borderColumns = 0;
                    for (int x = 2; x < width - 2; x++)
                    {
                        int i = y * stride + x * 4;
                        int rgb = (bytes[i + 2] << 16) | (bytes[i + 1] << 8) | bytes[i];
                        columns++;
                        if (Distance(rgb, border) < Distance(rgb, surface)) borderColumns++;
                    }
                    bottomBorder = columns > 0 && borderColumns * 10 >= columns * 9;
                }
                return new int[] { width, height, colours.Count, cardPixels, surfacePixels, bottomBorder ? 1 : 0 };
            }
            finally
            {
                bitmap.UnlockBits(data);
            }
        }
    }

    private static bool Near(int a, int b, int tolerance)
    {
        return Math.Abs(((a >> 16) & 255) - ((b >> 16) & 255)) <= tolerance
            && Math.Abs(((a >> 8) & 255) - ((b >> 8) & 255)) <= tolerance
            && Math.Abs((a & 255) - (b & 255)) <= tolerance;
    }

    private static int Distance(int a, int b)
    {
        int dr = ((a >> 16) & 255) - ((b >> 16) & 255);
        int dg = ((a >> 8) & 255) - ((b >> 8) & 255);
        int db = (a & 255) - (b & 255);
        return dr * dr + dg * dg + db * db;
    }
}
'@
}

# The design tokens of Platform/Tokens.h, as 0xRRGGBB.
$themes = @(
    @{ Name = 'dark';  Surface = 0x17181b; Card = 0x222428; Border = 0x3b3f47 },
    @{ Name = 'light'; Surface = 0xf3f4f6; Card = 0xffffff; Border = 0xc6cad1 }
)

# The fixtures, with the module each one renders.
$fixtures = @(
    @{ Name = 'cpu';          Module = 'cpu' },
    @{ Name = 'cpu-hybrid';   Module = 'cpu' },
    @{ Name = 'mem';          Module = 'mem' },
    @{ Name = 'gpu';          Module = 'gpu' },
    @{ Name = 'disk';         Module = 'disk' },
    @{ Name = 'net';          Module = 'net' },
    @{ Name = 'net-elevated'; Module = 'net' },
    @{ Name = 'tmp';          Module = 'tmp' }
)
$dpis = @(96, 120)
# The row chart cases: the module, the fixture and the row index among the rows with a history (--row).
$rowCases = @(
    @{ Fixture = 'cpu-hybrid'; Module = 'cpu';  Row = 0 },
    @{ Fixture = 'net';        Module = 'net';  Row = 0 },
    @{ Fixture = 'mem';        Module = 'mem';  Row = 0 },
    @{ Fixture = 'gpu';        Module = 'gpu';  Row = 0 },
    @{ Fixture = 'disk';       Module = 'disk'; Row = 0 },
    @{ Fixture = 'disk';       Module = 'disk'; Row = 3 },
    @{ Fixture = 'tmp';        Module = 'tmp';  Row = 0 }
)
# A render that has not exited after this many milliseconds is stopped and counts as a failure.
$renderTimeoutMs = 60000

$localAppData = Join-Path $env:LOCALAPPDATA 'Vitalis'
$localAppDataBefore = Test-Path -LiteralPath $localAppData
$utf8 = New-Object System.Text.UTF8Encoding($false)
[void][System.IO.Directory]::CreateDirectory($outputFull)
$dataDir = Join-Path ([System.IO.Path]::GetTempPath()) ('vitalis-render-' + [guid]::NewGuid().ToString('N'))
[void][System.IO.Directory]::CreateDirectory($dataDir)

# One render: runs Vitalis.exe with the options and waits for it up to $renderTimeoutMs. Returns its exit code, its log
# line and whether it timed out. A render that is still running after the wait is stopped by this function. With -Row 0 or
# more, the floating row chart of that row is rendered (--render-row-graph); otherwise the panel (--render-panel).
function Invoke-Render {
    param([string]$Module, [string]$Fixture, [int]$Dpi, [string]$Theme, [string]$File, [int]$Row = -1)
    $logFile = Join-Path ([System.IO.Path]::GetTempPath()) ('vitalis-render-log-' + [guid]::NewGuid().ToString('N') + '.txt')
    if ($Row -ge 0) {
        $form = '--render-row-graph ' + $Module + ' --row ' + [string]$Row
    }
    else {
        $form = '--render-panel ' + $Module
    }
    $arguments = $form + ' --out "' + $File + '" --dpi ' + [string]$Dpi + ' --theme ' + $Theme +
        ' --fixture ' + $Fixture + ' --locale pt-BR --lang pt-BR'
    $env:VITALIS_NO_LOGIN_ITEM = '1'
    $env:VITALIS_DATA_DIR = $dataDir
    $proc = $null
    try {
        $proc = Start-Process -FilePath $vitalisFull -ArgumentList $arguments -PassThru -RedirectStandardError $logFile
        # Reading the handle keeps the exit code available after WaitForExit (PowerShell 5.1 otherwise returns it empty).
        $null = $proc.Handle
        $timedOut = -not $proc.WaitForExit($renderTimeoutMs)
        if ($timedOut) {
            $proc.Kill()
            [void]$proc.WaitForExit(10000)
        }
        $log = ''
        if (Test-Path -LiteralPath $logFile -PathType Leaf) {
            $log = ([System.IO.File]::ReadAllText($logFile, [System.Text.Encoding]::UTF8)).Trim()
        }
        return [pscustomobject]@{ ExitCode = $proc.ExitCode; Log = $log; TimedOut = $timedOut }
    }
    finally {
        if ($null -ne $proc -and -not $proc.HasExited) {
            $proc.Kill()
            [void]$proc.WaitForExit(10000)
        }
        Remove-Item Env:VITALIS_NO_LOGIN_ITEM -ErrorAction SilentlyContinue
        Remove-Item Env:VITALIS_DATA_DIR -ErrorAction SilentlyContinue
        if (Test-Path -LiteralPath $logFile) {
            Remove-Item -LiteralPath $logFile -Force
        }
    }
}

$rows = New-Object System.Collections.Generic.List[object]
$failures = New-Object System.Collections.Generic.List[string]
$produced = New-Object System.Collections.Generic.List[string]

try {
    foreach ($theme in $themes) {
        foreach ($dpi in $dpis) {
            foreach ($fixture in $fixtures) {
                $name = '{0}-{1}-{2}' -f $fixture.Name, $dpi, $theme.Name
                $file = Join-Path $outputFull ($name + '.png')
                if (Test-Path -LiteralPath $file) {
                    Remove-Item -LiteralPath $file -Force
                }
                $render = Invoke-Render -Module $fixture.Module -Fixture $fixture.Name -Dpi $dpi -Theme $theme.Name -File $file
                $leftover = @(Get-Process -Name 'Vitalis' -ErrorAction SilentlyContinue).Count
                $problems = New-Object System.Collections.Generic.List[string]
                if ($render.TimedOut) {
                    $problems.Add('render timed out')
                }
                elseif ($render.ExitCode -ne 0) {
                    $problems.Add('exit code ' + [string]$render.ExitCode)
                }
                if ($leftover -gt 0) { $problems.Add('Vitalis still running') }
                if (-not (Test-Path -LiteralPath $file -PathType Leaf)) {
                    $problems.Add('no file')
                }
                else {
                    $produced.Add($file)
                    $bytes = (Get-Item -LiteralPath $file).Length
                    if ($bytes -le 4096) { $problems.Add("file is $bytes bytes") }
                    $metrics = $null
                    try {
                        $metrics = [PanelPixels]::Measure($file, $theme.Card, $theme.Surface, $theme.Border, 2)
                    }
                    catch {
                        # A truncated or corrupt PNG cannot be decoded. The failure is recorded for this file and the run goes on.
                        $problems.Add('cannot be decoded as a PNG: ' + $_.Exception.Message)
                    }
                    if ($null -ne $metrics) {
                        $expectedWidth = [int][math]::Round(340 * $dpi / 96.0, [MidpointRounding]::AwayFromZero)
                        if ($metrics[0] -ne $expectedWidth) { $problems.Add("width $($metrics[0]), expected $expectedWidth") }
                        if ($metrics[1] -lt 100) { $problems.Add("height $($metrics[1]) is too small") }
                        if ($metrics[2] -le 40) { $problems.Add("only $($metrics[2]) distinct colours (blank?)") }
                        $cardShare = 100.0 * $metrics[3] / ([double]($metrics[0] * $metrics[1]))
                        if ($cardShare -lt 5.0) { $problems.Add(('card colour covers {0:N1} %' -f $cardShare)) }
                        if ($metrics[5] -ne 1) { $problems.Add('bottom border not found in the last three rows') }
                        $rows.Add([pscustomobject]@{
                            File = $name + '.png'
                            Bytes = $bytes
                            Size = "$($metrics[0]) x $($metrics[1])"
                            Colours = $metrics[2]
                            Card = ('{0:N1} %' -f $cardShare)
                            Border = $(if ($metrics[5] -eq 1) { 'yes' } else { 'NO' })
                            Result = $(if ($problems.Count -eq 0) { 'PASS' } else { 'FAIL: ' + ($problems -join '; ') })
                        })
                    }
                }
                if ($problems.Count -gt 0) {
                    $failures.Add($name + ': ' + ($problems -join '; '))
                }
                if ($render.Log -notmatch 'wrote ') {
                    $failures.Add($name + ': no "wrote" line in the log (' + $render.Log + ')')
                }
            }
        }
    }

    # Byte-identical renders: the same input twice gives the same bytes.
    $determinismDir = Join-Path $outputFull 'determinism'
    [void][System.IO.Directory]::CreateDirectory($determinismDir)
    $first = Join-Path $outputFull 'cpu-120-dark.png'
    $second = Join-Path $determinismDir 'cpu-120-dark-second.png'
    if (Test-Path -LiteralPath $second) {
        Remove-Item -LiteralPath $second -Force
    }
    $again = Invoke-Render -Module 'cpu' -Fixture 'cpu' -Dpi 120 -Theme 'dark' -File $second
    if ($again.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $second -PathType Leaf)) {
        $failures.Add('determinism: the second render failed')
        $hashText = 'not rendered'
    }
    elseif (-not (Test-Path -LiteralPath $first -PathType Leaf)) {
        $failures.Add('determinism: cpu-120-dark.png is missing, so the two renders cannot be compared')
        $hashText = 'first render missing'
    }
    else {
        $hashFirst = (Get-FileHash -LiteralPath $first -Algorithm SHA256).Hash
        $hashSecond = (Get-FileHash -LiteralPath $second -Algorithm SHA256).Hash
        $hashText = 'first ' + $hashFirst + ', second ' + $hashSecond
        if ($hashFirst -ne $hashSecond) {
            $failures.Add('determinism: the two renders of cpu-120-dark differ')
        }
    }

    # Second section: the floating row charts. Every case is rendered in both themes and at both DPIs, into the same folder.
    foreach ($theme in $themes) {
        foreach ($dpi in $dpis) {
            foreach ($rowCase in $rowCases) {
                $name = 'rowgraph-{0}-{1}-{2}-{3}' -f $rowCase.Fixture, [string]$rowCase.Row, [string]$dpi, $theme.Name
                $file = Join-Path $outputFull ($name + '.png')
                if (Test-Path -LiteralPath $file) {
                    Remove-Item -LiteralPath $file -Force
                }
                $render = Invoke-Render -Module $rowCase.Module -Fixture $rowCase.Fixture -Dpi $dpi -Theme $theme.Name -File $file -Row $rowCase.Row
                $leftover = @(Get-Process -Name 'Vitalis' -ErrorAction SilentlyContinue).Count
                $problems = New-Object System.Collections.Generic.List[string]
                if ($render.TimedOut) {
                    $problems.Add('render timed out')
                }
                elseif ($render.ExitCode -ne 0) {
                    $problems.Add('exit code ' + [string]$render.ExitCode)
                }
                if ($leftover -gt 0) { $problems.Add('Vitalis still running') }
                if (-not (Test-Path -LiteralPath $file -PathType Leaf)) {
                    $problems.Add('no file')
                }
                else {
                    $produced.Add($file)
                    $bytes = (Get-Item -LiteralPath $file).Length
                    $metrics = $null
                    try {
                        # The pixel reader gives the size and the colour count; its card and border results do not apply to a row chart.
                        $metrics = [PanelPixels]::Measure($file, $theme.Card, $theme.Surface, $theme.Border, 2)
                    }
                    catch {
                        # A truncated or corrupt PNG cannot be decoded. The failure is recorded for this file and the run goes on.
                        $problems.Add('cannot be decoded as a PNG: ' + $_.Exception.Message)
                    }
                    if ($null -ne $metrics) {
                        $expectedWidth = [int][math]::Round(300 * $dpi / 96.0, [MidpointRounding]::AwayFromZero)
                        if ([math]::Abs($metrics[0] - $expectedWidth) -gt 1) { $problems.Add("width $($metrics[0]), expected $expectedWidth (one pixel allowed)") }
                        $heightDip = $metrics[1] * 96.0 / $dpi
                        if ($heightDip -lt 150 -or $heightDip -gt 500) { $problems.Add(('height {0:N0} DIP, expected 150 to 500' -f $heightDip)) }
                        if ($metrics[2] -le 40) { $problems.Add("only $($metrics[2]) distinct colours (blank?)") }
                        $rows.Add([pscustomobject]@{
                            File = $name + '.png'
                            Bytes = $bytes
                            Size = "$($metrics[0]) x $($metrics[1])"
                            Colours = $metrics[2]
                            Card = '-'
                            Border = '-'
                            Result = $(if ($problems.Count -eq 0) { 'PASS' } else { 'FAIL: ' + ($problems -join '; ') })
                        })
                    }
                }
                if ($problems.Count -gt 0) {
                    $failures.Add($name + ': ' + ($problems -join '; '))
                }
            }
        }
    }

    # One row chart is rendered a second time: the two renders of the first row case must be byte-identical as well.
    $rowDeterminism = 'rowgraph-' + $rowCases[0].Fixture + '-' + [string]$rowCases[0].Row + '-96-dark'
    $rowFirst = Join-Path $outputFull ($rowDeterminism + '.png')
    $rowSecond = Join-Path $determinismDir ($rowDeterminism + '-second.png')
    if (Test-Path -LiteralPath $rowSecond) {
        Remove-Item -LiteralPath $rowSecond -Force
    }
    $againRow = Invoke-Render -Module $rowCases[0].Module -Fixture $rowCases[0].Fixture -Dpi 96 -Theme 'dark' -File $rowSecond -Row $rowCases[0].Row
    if ($againRow.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $rowSecond -PathType Leaf)) {
        $failures.Add('determinism: the second render of ' + $rowDeterminism + ' failed')
        $rowHashText = 'not rendered'
    }
    elseif (-not (Test-Path -LiteralPath $rowFirst -PathType Leaf)) {
        $failures.Add('determinism: ' + $rowDeterminism + '.png is missing, so the two renders cannot be compared')
        $rowHashText = 'first render missing'
    }
    else {
        $rowHashFirst = (Get-FileHash -LiteralPath $rowFirst -Algorithm SHA256).Hash
        $rowHashSecond = (Get-FileHash -LiteralPath $rowSecond -Algorithm SHA256).Hash
        $rowHashText = 'first ' + $rowHashFirst + ', second ' + $rowHashSecond
        if ($rowHashFirst -ne $rowHashSecond) {
            $failures.Add('determinism: the two renders of ' + $rowDeterminism + ' differ')
        }
    }
}
finally {
    if (Test-Path -LiteralPath $dataDir) {
        Remove-Item -LiteralPath $dataDir -Recurse -Force
    }
}

$localAppDataAfter = Test-Path -LiteralPath $localAppData
if ($localAppDataAfter -ne $localAppDataBefore) {
    $failures.Add('%LOCALAPPDATA%\Vitalis was created or removed by the renders')
}

$lines = New-Object System.Collections.Generic.List[string]
$lines.Add('Vitalis.exe: ' + $vitalisFull + ' (SHA-256 ' + (Get-FileHash -LiteralPath $vitalisFull -Algorithm SHA256).Hash + ')')
$lines.Add('Output folder: ' + $outputFull)
$lines.Add('Determinism (cpu-120-dark rendered twice): ' + $hashText)
$lines.Add('Determinism (' + $rowDeterminism + ' rendered twice): ' + $rowHashText)
$lines.Add('%LOCALAPPDATA%\Vitalis before and after: ' + $(if ($localAppDataBefore) { 'present' } else { 'absent' }) + ' / ' + $(if ($localAppDataAfter) { 'present' } else { 'absent' }))
$lines.Add('')
foreach ($row in $rows) {
    $lines.Add(('{0,-30} {1,8} bytes  {2,-11} colours {3,5}  card {4,7}  border {5,-3}  {6}' -f $row.File, $row.Bytes, $row.Size, $row.Colours, $row.Card, $row.Border, $row.Result))
}
$lines.Add('')
$lines.Add('Files written: ' + [string]$produced.Count + ' of ' + [string]($themes.Count * $dpis.Count * ($fixtures.Count + $rowCases.Count)))
if ($failures.Count -gt 0) {
    $lines.Add('FAILED checks:')
    foreach ($failure in $failures) { $lines.Add('  - ' + $failure) }
}
else {
    $lines.Add('All checks passed.')
}
foreach ($line in $lines) { Write-Host $line }

if ($failures.Count -gt 0) {
    exit 1
}
exit 0
