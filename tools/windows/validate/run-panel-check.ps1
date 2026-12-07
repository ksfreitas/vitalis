<#
.SYNOPSIS
Runs one Vitalis session with a panel opened by the diagnostic flag, and records what the panel exposes.

.DESCRIPTION
Starts Vitalis.exe with "--debug-open-panel <module>" and "--exit-after", VITALIS_DATA_DIR pointing to a new
temporary folder and VITALIS_NO_LOGIN_ITEM=1. After -WarmUpSeconds it:
  1. dumps the UI Automation tree of the panel (walk-uia.ps1) to the run file;
  2. when -Minutes is 1 or more, runs measure-idle.ps1 with -CheckEcoQoS while the panel stays open (the
     panel stays open until --exit-after, so the whole window is a panel-open window; SC-005 panel-open half);
  3. dumps the panel tree again, to show that it is still open after the window.
Then it waits for Vitalis to exit by its own timer, appends the process facts and vitalis.log (which holds the
"panel: opened <module> in N ms" line, the open-to-first-paint time of SC-009, measured from the debug open
call) and deletes the temporary folder.

The run refuses to start while another Vitalis or VitalisSettings process runs. It never reads or writes the
HKCU Run value except to read it before and after, and it records whether %LOCALAPPDATA%\Vitalis exists before and after
the run (presence only; the folder contents are not compared).

.PARAMETER OutputPath
Markdown run file. The section of this run is appended, so several runs can share one file.

.PARAMETER Module
Panel to open: cpu, gpu, mem, disk, net or tmp (the --debug-open-panel codes).

.PARAMETER Minutes
Panel-open measurement window with EcoQoS in minutes (0 for no window, 1 to 1440 otherwise).

.PARAMETER WarmUpSeconds
Seconds after the start before the UI Automation dump and the window (3 to 120).

.PARAMETER VitalisPath
Vitalis.exe to run. Default: dist\Vitalis\Vitalis.exe under the repository root (the Release package).

.PARAMETER ScreenshotPath
Optional PNG file for the panel window. After the warm-up the window's UI Automation rectangle (screen pixels) is copied
from the screen into this file, and the dump records the rectangle and the path. Omit it for no screenshot.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\validate\run-panel-check.ps1 -OutputPath specs\vitalis-system-monitor\validation\runs\T096-gpu-panel-2026-12-06.md -Module gpu -Minutes 1
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string]$OutputPath,

    [ValidateSet('cpu', 'gpu', 'mem', 'disk', 'net', 'tmp')]
    [string]$Module = 'gpu',

    [ValidateRange(0, 1440)]
    [int]$Minutes = 1,

    [ValidateRange(3, 120)]
    [int]$WarmUpSeconds = 8,

    [string]$VitalisPath,

    [string]$ScreenshotPath
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
if ([string]::IsNullOrWhiteSpace($VitalisPath)) {
    $VitalisPath = Join-Path $repoRoot 'dist\Vitalis\Vitalis.exe'
}
$vitalisFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($VitalisPath)
$outputFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputPath)
$walkScript = Join-Path $PSScriptRoot 'walk-uia.ps1'
$measureScript = Join-Path $repoRoot 'tools\windows\measure-idle.ps1'
$utf8 = New-Object System.Text.UTF8Encoding($false)

if (-not (Test-Path -LiteralPath $vitalisFull -PathType Leaf)) {
    throw "Vitalis.exe not found: $vitalisFull"
}
if (@(Get-Process -Name 'Vitalis', 'VitalisSettings' -ErrorAction SilentlyContinue).Count -gt 0) {
    throw 'A Vitalis or VitalisSettings process is already running. Close it first; this helper does not attach to an instance it did not start.'
}
# The run file's folder is created before Vitalis starts, so a missing folder does not fail after the whole run.
[void][System.IO.Directory]::CreateDirectory((Split-Path -Parent $outputFull))

# Reads the HKCU Run value and the local app data folder, without changing either.
function Get-HostState {
    $run = Get-ItemProperty -Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -ErrorAction SilentlyContinue
    $runText = 'absent'
    if (($null -ne $run) -and ($run.PSObject.Properties.Name -contains 'Vitalis')) {
        $runText = 'PRESENT'
    }
    $appText = 'absent'
    if (Test-Path -LiteralPath (Join-Path $env:LOCALAPPDATA 'Vitalis')) {
        $appText = 'present'
    }
    return "HKCU Run value Vitalis: $runText; %LOCALAPPDATA%\Vitalis: $appText"
}

# Saves a PNG of the panel window (its UIA bounding rectangle, in screen pixels) and returns the rectangle text.
function Save-PanelShot {
    param([int]$ProcessId, [string]$Path)
    Add-Type -AssemblyName UIAutomationClient
    Add-Type -AssemblyName UIAutomationTypes
    Add-Type -AssemblyName System.Drawing
    $ae = [System.Windows.Automation.AutomationElement]
    $cond = New-Object System.Windows.Automation.PropertyCondition($ae::ProcessIdProperty, $ProcessId)
    $tops = $ae::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children, $cond)
    foreach ($w in $tops) {
        if ($w.Current.ClassName -ne 'Vitalis.Panel') { continue }
        $r = $w.Current.BoundingRectangle
        $bmp = New-Object System.Drawing.Bitmap ([int]$r.Width), ([int]$r.Height)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.CopyFromScreen([int]$r.X, [int]$r.Y, 0, 0, $bmp.Size)
        $bmp.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
        $g.Dispose()
        $bmp.Dispose()
        return ('{0},{1} {2}x{3}' -f [int]$r.X, [int]$r.Y, [int]$r.Width, [int]$r.Height)
    }
    return 'no Vitalis.Panel window'
}

$hostBefore = Get-HostState
$cpuName = ([string](Get-CimInstance -ClassName Win32_Processor | Select-Object -First 1).Name).Trim()
$gpuNames = (@(Get-CimInstance -ClassName Win32_VideoController | ForEach-Object { $_.Name }) -join '; ')
$os = Get-CimInstance -ClassName Win32_OperatingSystem
$dpi = (Get-ItemProperty -Path 'HKCU:\Control Panel\Desktop\WindowMetrics' -Name AppliedDPI -ErrorAction SilentlyContinue).AppliedDPI
$vitalisHash = (Get-FileHash -LiteralPath $vitalisFull -Algorithm SHA256).Hash
$vitalisTime = (Get-Item -LiteralPath $vitalisFull).LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')

$dataDir = Join-Path ([System.IO.Path]::GetTempPath()) ('vitalis-t096-' + [guid]::NewGuid().ToString('N'))
$windowSeconds = $Minutes * 60
$exitAfter = $WarmUpSeconds + $windowSeconds + 40
$measureTemp = Join-Path ([System.IO.Path]::GetTempPath()) ('vitalis-t096-measure-' + [guid]::NewGuid().ToString('N') + '.md')
$proc = $null
$killed = $false
$dumpBefore = @()
$dumpAfter = @()
$measureText = ''
$logText = '(no vitalis.log)'
$filesText = ''
$corruptText = 'none'
$exitText = ''

try {
    [void][System.IO.Directory]::CreateDirectory($dataDir)
    $env:VITALIS_DATA_DIR = $dataDir
    $env:VITALIS_NO_LOGIN_ITEM = '1'
    $startedAt = Get-Date
    $proc = Start-Process -FilePath $vitalisFull -ArgumentList ('--debug-open-panel ' + $Module + ' --exit-after ' + [string]$exitAfter) -PassThru
    Start-Sleep -Seconds $WarmUpSeconds
    if ($proc.HasExited) {
        throw ('Vitalis exited during the warm-up, code ' + [string]$proc.ExitCode + '.')
    }

    $dumpBefore = @(& $walkScript -ProcessId $proc.Id)
    if (-not [string]::IsNullOrWhiteSpace($ScreenshotPath)) {
        $shotFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($ScreenshotPath)
        $shotRect = Save-PanelShot -ProcessId $proc.Id -Path $shotFull
        $shotText = 'Screenshot of the panel window (screen pixels ' + $shotRect + '): ' + $shotFull
        $dumpBefore += $shotText
    }

    if ($Minutes -ge 1) {
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $measureScript -Minutes ([string]$Minutes) -IntervalSeconds '1' -CheckEcoQoS -OutputPath $measureTemp
        if ($LASTEXITCODE -ne 0) {
            throw ('measure-idle.ps1 failed with exit code ' + [string]$LASTEXITCODE + '.')
        }
        $measureText = [System.IO.File]::ReadAllText($measureTemp, [System.Text.Encoding]::UTF8)
        $dumpAfter = @(& $walkScript -ProcessId $proc.Id)
    }

    $waitMs = [int](($exitAfter + 30) * 1000 - ((Get-Date) - $startedAt).TotalMilliseconds)
    if ($waitMs -lt 1000) {
        $waitMs = 1000
    }
    if (-not $proc.WaitForExit($waitMs)) {
        $proc.Kill()
        [void]$proc.WaitForExit(10000)
        $killed = $true
    }
    if ($killed) {
        $exitText = 'did NOT exit by its timer; killed by the helper'
    }
    else {
        $exitText = 'exited by its --exit-after timer, code ' + [string]$proc.ExitCode
    }

    $logPath = Join-Path $dataDir 'vitalis.log'
    if (Test-Path -LiteralPath $logPath -PathType Leaf) {
        $logText = [System.IO.File]::ReadAllText($logPath, [System.Text.Encoding]::UTF8)
    }
    $files = @(Get-ChildItem -LiteralPath $dataDir -File | Sort-Object Name | ForEach-Object { '{0} ({1} bytes)' -f $_.Name, $_.Length })
    $filesText = $files -join '; '
    $corrupt = @(Get-ChildItem -LiteralPath $dataDir -Filter '*.corrupt' -File -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
    if ($corrupt.Count -gt 0) {
        $corruptText = $corrupt -join ', '
    }

    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add('')
    $lines.Add("## Panel session: module $Module, started " + $startedAt.ToString('yyyy-MM-dd HH:mm:ss') + ' (run-panel-check.ps1)')
    $lines.Add('')
    $lines.Add('| Item | Value |')
    $lines.Add('|---|---|')
    $lines.Add('| Computer | ' + $env:COMPUTERNAME + ' |')
    $lines.Add('| OS | ' + $os.Caption + ' ' + $os.Version + ' (build ' + $os.BuildNumber + ') |')
    $lines.Add('| CPU | ' + $cpuName + ' |')
    $lines.Add('| GPU | ' + $gpuNames + ' |')
    $lines.Add('| Display scale | ' + [string][math]::Round(([double]$dpi) / 96 * 100) + ' % (AppliedDPI ' + [string]$dpi + ') |')
    $lines.Add('| Vitalis.exe | ' + $vitalisFull + ' |')
    $lines.Add('| Vitalis.exe SHA-256 | ' + $vitalisHash + ' (file time ' + $vitalisTime + ') |')
    $lines.Add('| Options | --debug-open-panel ' + $Module + ', --exit-after ' + [string]$exitAfter + ' s; warm-up ' + [string]$WarmUpSeconds + ' s; ' + $(if ($Minutes -ge 1) { 'EcoQoS window ' + [string]$Minutes + ' min with the panel open' } else { 'no measurement window' }) + ' |')
    $lines.Add('| Process end | ' + $exitText + ' |')
    $lines.Add('| Host state before | ' + $hostBefore + ' |')
    $lines.Add('| Host state after | ' + (Get-HostState) + ' |')
    $lines.Add('| Data folder files at exit | ' + $filesText + ' |')
    $lines.Add('| Corrupt files | ' + $corruptText + ' |')
    $lines.Add('| Data folder | removed after the run |')
    $lines.Add('')
    $lines.Add('UI Automation tree after the warm-up (walk-uia.ps1):')
    $lines.Add('')
    $lines.Add('```text')
    foreach ($l in $dumpBefore) { $lines.Add([string]$l) }
    $lines.Add('```')
    if ($Minutes -ge 1) {
        $lines.Add('')
        $lines.Add('UI Automation tree after the EcoQoS window (panel still open?):')
        $lines.Add('')
        $lines.Add('```text')
        foreach ($l in $dumpAfter) { $lines.Add([string]$l) }
        $lines.Add('```')
        $lines.Add('')
        $lines.Add('Idle resource measurement with the panel open (measure-idle.ps1 -CheckEcoQoS):')
        $lines.Add('')
        $lines.Add($measureText.TrimEnd())
    }
    $lines.Add('')
    $lines.Add('vitalis.log, verbatim:')
    $lines.Add('')
    $lines.Add('```text')
    $lines.Add($logText.TrimEnd())
    $lines.Add('```')
    [System.IO.File]::AppendAllText($outputFull, (($lines -join [Environment]::NewLine) + [Environment]::NewLine), $utf8)
    Write-Host ('Section appended to ' + $outputFull + '. Process end: ' + $exitText + '.')
}
finally {
    if ($null -ne $proc -and -not $proc.HasExited) {
        $proc.Kill()
        [void]$proc.WaitForExit(10000)
        Write-Warning 'Vitalis was still running after the run and was stopped by the helper.'
    }
    if (Test-Path -LiteralPath $measureTemp) {
        Remove-Item -LiteralPath $measureTemp -Force
    }
    if (Test-Path -LiteralPath $dataDir) {
        Remove-Item -LiteralPath $dataDir -Recurse -Force
    }
    Remove-Item Env:VITALIS_DATA_DIR -ErrorAction SilentlyContinue
    Remove-Item Env:VITALIS_NO_LOGIN_ITEM -ErrorAction SilentlyContinue
}
exit 0
