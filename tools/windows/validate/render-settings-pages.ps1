<#
.SYNOPSIS
Renders the settings pages with the offscreen page renderer of VitalisSettings.exe and checks the PNG files.

.DESCRIPTION
Runs VitalisSettings.exe --render-page for each page (general, indicators, disks, optional, about and gallery) at 1040 x 760
and 640 x 640 DIP, in the dark and the light theme. The texts and the number style are fixed to the language of -Language
(pt-BR by default), so the pictures do not depend on this machine. Each render writes <page>-<width>x<height>-<theme>.png into
the output folder.

The renderer needs no display and no session: its window is placed off screen and XAML draws the window into memory, so the
run works while the PC is locked or its display is off (see the header of VitalisSettings/RenderPageMode.cpp).

Checks per render:
  - the process exits with code 0 within the timeout, and no process of that render is left running;
  - the file exists and is larger than 6 KB;
  - the file decodes as a PNG, its size is the requested DIP at the system DPI (the window was not clamped), and every pixel
    is opaque (the picture is composited over the base colour of the theme);
  - the picture has more than 30 distinct colours, so it is not a single flat colour.

Safety check: %LOCALAPPDATA%\Vitalis is compared before and after the run: whether it exists, and the path, size and last write
time of every entry in it. A change while no other Vitalis process runs fails the run, because the resident app writes there
by itself. The variable VITALIS_DATA_DIR is removed from the environment of each render, so the renders use their own temp
data folder and read default settings.

.PARAMETER ExePath
VitalisSettings.exe to run. Default: native\windows\build-renderpage\Debug\x64\VitalisSettings.exe under the repository root.

.PARAMETER OutputDir
Folder of the PNG files. Default: %TEMP%\vitalis-live\settings.

.PARAMETER Pages
Pages to render. Default: general, indicators, disks, optional, about and gallery.

.PARAMETER Language
Language of the texts and of the number style: pt-BR or en-US. Default: pt-BR.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\validate\render-settings-pages.ps1 -ExePath native\windows\build-renderpage\Debug\x64\VitalisSettings.exe
#>
[CmdletBinding()]
param(
    [string]$ExePath,

    [string]$OutputDir,

    [string[]]$Pages = @('general', 'indicators', 'disks', 'optional', 'about', 'gallery'),

    [ValidateSet('pt-BR', 'en-US')]
    [string]$Language = 'pt-BR'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# The renders: every page at both sizes, in both themes. The minimum colour count is the one of render-panels.ps1 (a blank
# picture has 3 or 4 colours); a settings page has far more, so 30 separates a real page from a flat one.
$knownPages = @('general', 'indicators', 'disks', 'optional', 'about', 'gallery')
$sizes = @(
    @{ Width = 1040; Height = 760 },
    @{ Width = 640; Height = 640 }
)
$themes = @('dark', 'light')
$minimumFileBytes = 6 * 1024
$minimumColours = 30
$renderTimeoutMs = 25000

$repoRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
if ([string]::IsNullOrWhiteSpace($ExePath)) {
    $ExePath = Join-Path $repoRoot 'native\windows\build-renderpage\Debug\x64\VitalisSettings.exe'
}
if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $OutputDir = Join-Path ([System.IO.Path]::GetTempPath()) 'vitalis-live\settings'
}
$exeFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($ExePath)
$outFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDir)

if (-not (Test-Path -LiteralPath $exeFull -PathType Leaf)) {
    throw "VitalisSettings.exe not found: $exeFull"
}
foreach ($page in $Pages) {
    if ($knownPages -notcontains $page) {
        throw "Unknown page: $page (use general, indicators, disks, optional, about or gallery)"
    }
}

# The picture reader: loads a PNG once and counts the colours, the dominant colour and the alpha. Colours are ARGB.
if (-not ('RenderedPicture' -as [type])) {
    Add-Type -AssemblyName System.Drawing
    Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public sealed class PictureStats {
    public int Width;
    public int Height;
    public int Distinct;
    public int DominantCount;
    public int MinAlpha;
    public int Pixels;
}

public static class RenderedPicture {
    [DllImport("user32.dll")]
    public static extern uint GetDpiForSystem();

    [DllImport("user32.dll")]
    public static extern bool SetProcessDPIAware();

    // The system DPI as the renderer sees it. PowerShell is DPI-unaware, which would report 96 on any display, so the
    // process is made DPI-aware first (it only changes what this script reads, never the display).
    public static uint SystemDpi() {
        SetProcessDPIAware();
        return GetDpiForSystem();
    }

    public static PictureStats Measure(string path) {
        using (Bitmap source = new Bitmap(path))
        using (Bitmap bitmap = new Bitmap(source.Width, source.Height, PixelFormat.Format32bppArgb)) {
            using (Graphics graphics = Graphics.FromImage(bitmap)) {
                graphics.Clear(Color.Transparent);
                graphics.DrawImageUnscaled(source, 0, 0);
            }
            BitmapData data = bitmap.LockBits(new Rectangle(0, 0, bitmap.Width, bitmap.Height),
                ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            try {
                int width = bitmap.Width;
                int rows = bitmap.Height;
                int stride = data.Stride;
                byte[] bytes = new byte[stride * rows];
                Marshal.Copy(data.Scan0, bytes, 0, bytes.Length);
                Dictionary<int, int> counts = new Dictionary<int, int>();
                int minAlpha = 255;
                for (int y = 0; y < rows; y++) {
                    int row = y * stride;
                    for (int x = 0; x < width; x++) {
                        int i = row + x * 4;
                        int argb = bytes[i] | (bytes[i + 1] << 8) | (bytes[i + 2] << 16) | (bytes[i + 3] << 24);
                        int count;
                        counts.TryGetValue(argb, out count);
                        counts[argb] = count + 1;
                        if (bytes[i + 3] < minAlpha) {
                            minAlpha = bytes[i + 3];
                        }
                    }
                }
                int dominant = 0;
                foreach (int value in counts.Values) {
                    if (value > dominant) {
                        dominant = value;
                    }
                }
                return new PictureStats {
                    Width = width, Height = rows, Distinct = counts.Count, DominantCount = dominant,
                    MinAlpha = minAlpha, Pixels = width * rows
                };
            }
            finally {
                bitmap.UnlockBits(data);
            }
        }
    }
}
'@
}

# The state of %LOCALAPPDATA%\Vitalis as text: the folder itself and every entry with its size and last write time.
function Get-DataSnapshot {
    param([string]$Root)
    if (-not (Test-Path -LiteralPath $Root)) {
        return [pscustomobject]@{ Exists = $false; Text = '' }
    }
    $lines = New-Object System.Collections.Generic.List[string]
    $rootItem = Get-Item -LiteralPath $Root -Force
    $lines.Add(('{0}|{1}' -f $rootItem.FullName, $rootItem.LastWriteTimeUtc.Ticks))
    foreach ($item in Get-ChildItem -LiteralPath $Root -Recurse -Force) {
        $length = 0
        if (-not $item.PSIsContainer) {
            $length = $item.Length
        }
        $lines.Add(('{0}|{1}|{2}' -f $item.FullName, $length, $item.LastWriteTimeUtc.Ticks))
    }
    return [pscustomobject]@{ Exists = $true; Text = ($lines -join "`n") }
}

# Runs one render and waits for it. The process is killed when it does not end in time, so none is left behind.
function Invoke-RenderPage {
    param([string]$Exe, [string[]]$Arguments, [int]$TimeoutMs)
    $quoted = foreach ($argument in $Arguments) {
        if ($argument -match '\s') { '"' + $argument + '"' } else { $argument }
    }
    $startInfo = New-Object System.Diagnostics.ProcessStartInfo
    $startInfo.FileName = $Exe
    $startInfo.Arguments = ($quoted -join ' ')
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $startInfo.RedirectStandardError = $true
    [void]$startInfo.EnvironmentVariables.Remove('VITALIS_DATA_DIR')

    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    $process = [System.Diagnostics.Process]::Start($startInfo)
    $processId = $process.Id
    $errorTask = $process.StandardError.ReadToEndAsync()
    $exited = $process.WaitForExit($TimeoutMs)
    $timedOut = -not $exited
    if ($timedOut) {
        try { $process.Kill() } catch { }
        [void]$process.WaitForExit(5000)
    }
    $watch.Stop()

    $exitCode = -1
    if (-not $timedOut) {
        $exitCode = $process.ExitCode
    }
    $stderr = ''
    try { $stderr = $errorTask.GetAwaiter().GetResult() } catch { }
    $remaining = $null -ne (Get-Process -Id $processId -ErrorAction SilentlyContinue)

    return [pscustomobject]@{
        ExitCode = $exitCode
        TimedOut = $timedOut
        ElapsedMs = [int]$watch.ElapsedMilliseconds
        Stderr = $stderr.Trim()
        Remaining = $remaining
    }
}

# The checks of one PNG file. Each check is named; the render passes when all of them hold.
function Test-RenderedFile {
    param([string]$Path, [int]$WantWidth, [int]$WantHeight, [uint32]$SystemDpi)
    $checks = [ordered]@{}
    $checks['exists'] = Test-Path -LiteralPath $Path -PathType Leaf
    $bytes = 0
    if ($checks['exists']) {
        $bytes = (Get-Item -LiteralPath $Path).Length
    }
    $checks['larger than 6 KB'] = $bytes -gt $minimumFileBytes

    $stats = $null
    if ($checks['exists'] -and $bytes -gt 0) {
        try { $stats = [RenderedPicture]::Measure($Path) } catch { $stats = $null }
    }
    $expectedWidth = [int][Math]::Round($WantWidth * $SystemDpi / 96.0)
    $expectedHeight = [int][Math]::Round($WantHeight * $SystemDpi / 96.0)
    $checks['decodes as a PNG'] = $null -ne $stats
    $checks['size is the requested DIP'] = ($null -ne $stats) -and
        ([Math]::Abs($stats.Width - $expectedWidth) -le 1) -and ([Math]::Abs($stats.Height - $expectedHeight) -le 1)
    $checks['every pixel opaque'] = ($null -ne $stats) -and ($stats.MinAlpha -eq 255)
    $checks["more than $minimumColours colours"] = ($null -ne $stats) -and ($stats.Distinct -gt $minimumColours)

    $pass = $true
    foreach ($value in $checks.Values) {
        if (-not $value) { $pass = $false }
    }
    $dominantShare = 0.0
    $width = 0
    $height = 0
    $colours = 0
    if ($null -ne $stats) {
        $width = $stats.Width
        $height = $stats.Height
        $colours = $stats.Distinct
        if ($stats.Pixels -gt 0) {
            $dominantShare = [Math]::Round($stats.DominantCount / [double]$stats.Pixels, 3)
        }
    }
    return [pscustomobject]@{
        Pass = $pass
        Bytes = $bytes
        Width = $width
        Height = $height
        Colours = $colours
        DominantShare = $dominantShare
        Failed = @($checks.Keys | Where-Object { -not $checks[$_] })
    }
}

$systemDpi = [RenderedPicture]::SystemDpi()
$dataRoot = Join-Path $env:LOCALAPPDATA 'Vitalis'
$dataBefore = Get-DataSnapshot -Root $dataRoot
$otherVitalis = @(Get-Process -Name 'Vitalis' -ErrorAction SilentlyContinue).Count

New-Item -ItemType Directory -Force -Path $outFull | Out-Null
Write-Host "exe: $exeFull"
Write-Host "output: $outFull"
Write-Host "system DPI: $systemDpi; language: $Language"

$rows = New-Object System.Collections.Generic.List[object]
$failures = New-Object System.Collections.Generic.List[string]
foreach ($page in $Pages) {
    foreach ($size in $sizes) {
        foreach ($theme in $themes) {
            $name = '{0}-{1}x{2}-{3}' -f $page, $size.Width, $size.Height, $theme
            $file = Join-Path $outFull ($name + '.png')
            if (Test-Path -LiteralPath $file) {
                Remove-Item -LiteralPath $file -Force
            }
            $arguments = @(
                '--render-page', $page, '--out', $file,
                '--width', [string]$size.Width, '--height', [string]$size.Height,
                '--theme', $theme, '--lang', $Language, '--locale', $Language
            )
            $run = Invoke-RenderPage -Exe $exeFull -Arguments $arguments -TimeoutMs $renderTimeoutMs
            $picture = Test-RenderedFile -Path $file -WantWidth $size.Width -WantHeight $size.Height -SystemDpi $systemDpi

            $notes = New-Object System.Collections.Generic.List[string]
            if ($run.TimedOut) { $notes.Add('timed out') }
            elseif ($run.ExitCode -ne 0) { $notes.Add("exit code $($run.ExitCode)") }
            if ($run.Remaining) { $notes.Add('process left running') }
            foreach ($failed in $picture.Failed) { $notes.Add($failed) }

            $pass = $picture.Pass -and ($run.ExitCode -eq 0) -and (-not $run.TimedOut) -and (-not $run.Remaining)
            if (-not $pass) {
                $failures.Add($name)
            }
            $rows.Add([pscustomobject]@{
                Name = $name + '.png'
                Result = $(if ($pass) { 'PASS' } else { 'FAIL' })
                Pixels = "$($picture.Width)x$($picture.Height)"
                Bytes = $picture.Bytes
                Colours = $picture.Colours
                Dominant = $picture.DominantShare
                Seconds = [Math]::Round($run.ElapsedMs / 1000.0, 1)
                Notes = ($notes -join '; ')
                Path = $file
            })
            if ($run.Stderr) {
                Write-Host "  render-page: $($run.Stderr -replace "`r?`n", ' | ')"
            }
        }
    }
}

# A render that crashes never reaches its own cleanup, so its empty data folder (vitalis-render-<pid> in the temp folder)
# stays. Only the empty ones of processes that are gone are removed; a folder that holds files, or belongs to a running
# process, is left alone.
$leftoverRemoved = 0
foreach ($leftover in @(Get-ChildItem -LiteralPath ([System.IO.Path]::GetTempPath()) -Directory -Filter 'vitalis-render-*' -ErrorAction SilentlyContinue)) {
    $ownerId = 0
    if (-not [int]::TryParse(($leftover.Name -replace '^vitalis-render-', ''), [ref]$ownerId)) { continue }
    if ($null -ne (Get-Process -Id $ownerId -ErrorAction SilentlyContinue)) { continue }
    if (@(Get-ChildItem -LiteralPath $leftover.FullName -Recurse -Force -File).Count -gt 0) { continue }
    Remove-Item -LiteralPath $leftover.FullName -Recurse -Force
    $leftoverRemoved++
}
Write-Host "leftover empty render folders removed: $leftoverRemoved"

$dataAfter = Get-DataSnapshot -Root $dataRoot
$dataChanged = ($dataBefore.Exists -ne $dataAfter.Exists) -or ($dataBefore.Text -ne $dataAfter.Text)
$dataVerdict = 'unchanged'
if ($dataChanged) {
    if ($otherVitalis -eq 0) {
        $dataVerdict = 'CHANGED (FAIL: no other Vitalis process was running)'
        $failures.Add('data folder changed')
    } else {
        $dataVerdict = "changed while $otherVitalis other Vitalis process(es) ran (not attributable; not failed)"
    }
}

Write-Host ''
$rows | Format-Table -AutoSize Name, Result, Pixels, Bytes, Colours, Dominant, Seconds, Notes | Out-String -Width 220 | Write-Host
Write-Host "data folder %LOCALAPPDATA%\Vitalis: $dataVerdict"
Write-Host 'pictures:'
foreach ($row in $rows) {
    Write-Host "  $($row.Path)"
}
$passCount = @($rows | Where-Object { $_.Result -eq 'PASS' }).Count
if ($failures.Count -eq 0) {
    Write-Host "PASS: $passCount of $($rows.Count) renders"
    exit 0
}
Write-Host "FAIL: $($failures.Count) of $($rows.Count) renders failed: $($failures -join ', ')"
exit 1
