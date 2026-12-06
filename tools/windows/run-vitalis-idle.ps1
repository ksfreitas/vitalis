<#
.SYNOPSIS
Runs one measured Vitalis session in its own data folder and removes that folder afterwards.

.DESCRIPTION
Starts Vitalis.exe with "--exit-after", VITALIS_DATA_DIR pointing to a new temporary folder and
VITALIS_NO_LOGIN_ITEM=1. After -WarmUpSeconds it runs measure-idle.ps1 for -Minutes. It then waits for
Vitalis to exit by its own timer (the process is killed only if it does not exit), appends run notes to
the measurement file (exit state, data folder files, SHA-256 of Vitalis.exe and of the settings file,
and the diagnostic log) and deletes the temporary folder.

It refuses to start while another Vitalis process runs, so it never measures an instance it did not
start. It never reads or writes %LOCALAPPDATA%\Vitalis or the HKCU Run value.

.PARAMETER OutputPath
Markdown file for the measurement block and the run notes. measure-idle.ps1 creates its folder.

.PARAMETER SettingsPath
Optional settings.json, copied into the temporary data folder. Omit it to run with the default settings.

.PARAMETER Minutes
Length of the measurement window in minutes (1 to 1440, default 2).

.PARAMETER IntervalSeconds
Seconds between samples (1 to 3600, default 1).

.PARAMETER WarmUpSeconds
Seconds after the start before the window opens, so start-up work is not counted (0 to 600, default 20).

.PARAMETER CheckEcoQoS
Also report EcoQoS at the start and at the end of the window (passed to measure-idle.ps1).

.PARAMETER VitalisPath
Vitalis.exe to run. Default: native\windows\build-mvp\Release\x64\Vitalis.exe under the repository root.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\run-vitalis-idle.ps1 -OutputPath specs\vitalis-system-monitor\validation\runs\SC-001-default-2026-12-06.md -Minutes 5 -CheckEcoQoS
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string]$OutputPath,

    [string]$SettingsPath,

    [ValidateRange(1, 1440)]
    [int]$Minutes = 2,

    [ValidateRange(1, 3600)]
    [int]$IntervalSeconds = 1,

    [ValidateRange(0, 600)]
    [int]$WarmUpSeconds = 20,

    [switch]$CheckEcoQoS,

    [string]$VitalisPath
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if ([string]::IsNullOrWhiteSpace($VitalisPath)) {
    $VitalisPath = Join-Path $repoRoot 'native\windows\build-mvp\Release\x64\Vitalis.exe'
}
$vitalisFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($VitalisPath)
$outputFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputPath)
$measureScript = Join-Path $PSScriptRoot 'measure-idle.ps1'
$utf8 = New-Object System.Text.UTF8Encoding($false)

if (-not (Test-Path -LiteralPath $vitalisFull -PathType Leaf)) {
    throw "Vitalis.exe not found: $vitalisFull. Build it first."
}
# A process that is still leaving after an earlier run gets up to 30 s to finish; one that stays is refused.
$clearBy = (Get-Date).AddSeconds(30)
while (@(Get-Process -Name 'Vitalis' -ErrorAction SilentlyContinue).Count -gt 0 -and (Get-Date) -lt $clearBy) {
    Start-Sleep -Milliseconds 500
}
if (@(Get-Process -Name 'Vitalis' -ErrorAction SilentlyContinue).Count -gt 0) {
    throw 'A Vitalis process is already running. Close it first; this helper does not attach to an instance it did not start.'
}

$settingsFull = $null
$settingsText = 'defaults (no settings.json)'
if (-not [string]::IsNullOrWhiteSpace($SettingsPath)) {
    $settingsFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($SettingsPath)
    if (-not (Test-Path -LiteralPath $settingsFull -PathType Leaf)) {
        throw "Settings file not found: $settingsFull"
    }
    $settingsText = (Get-FileHash -LiteralPath $settingsFull -Algorithm SHA256).Hash + ' (' + $settingsFull + ')'
}
$vitalisHash = (Get-FileHash -LiteralPath $vitalisFull -Algorithm SHA256).Hash

$dataDir = Join-Path ([System.IO.Path]::GetTempPath()) ('vitalis-t084-' + [guid]::NewGuid().ToString('N'))
$exitAfter = $WarmUpSeconds + $Minutes * 60 + 15
$proc = $null
$killed = $false
$exitCode = $null
$exitText = ''
$logText = '(no vitalis.log)'
$filesText = ''
$corruptText = 'none'

try {
    [void][System.IO.Directory]::CreateDirectory($dataDir)
    if ($null -ne $settingsFull) {
        Copy-Item -LiteralPath $settingsFull -Destination (Join-Path $dataDir 'settings.json')
    }
    $env:VITALIS_DATA_DIR = $dataDir
    $env:VITALIS_NO_LOGIN_ITEM = '1'

    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    $proc = Start-Process -FilePath $vitalisFull -ArgumentList ('--exit-after ' + [string]$exitAfter) -PassThru
    Start-Sleep -Seconds $WarmUpSeconds
    if ($proc.HasExited) {
        throw ('Vitalis exited during the warm-up, code ' + [string]$proc.ExitCode + '.')
    }

    $measureArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $measureScript,
        '-Minutes', [string]$Minutes, '-IntervalSeconds', [string]$IntervalSeconds, '-OutputPath', $outputFull)
    if ($CheckEcoQoS) {
        $measureArgs += '-CheckEcoQoS'
    }
    & powershell.exe @measureArgs
    if ($LASTEXITCODE -ne 0) {
        throw ('measure-idle.ps1 failed with exit code ' + [string]$LASTEXITCODE + '.')
    }

    $waitMs = [int](($exitAfter + 30) * 1000 - $clock.Elapsed.TotalMilliseconds)
    if ($waitMs -lt 1000) {
        $waitMs = 1000
    }
    if (-not $proc.WaitForExit($waitMs)) {
        $proc.Kill()
        [void]$proc.WaitForExit(10000)
        $killed = $true
    }
    $exitCode = $proc.ExitCode
    if ($killed) {
        $exitText = 'did NOT exit by its timer; killed by the helper'
    }
    else {
        $exitText = 'exited by its --exit-after timer, code ' + [string]$exitCode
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
    $lines.Add('## Run notes (run-vitalis-idle.ps1)')
    $lines.Add('')
    $lines.Add('| Item | Value |')
    $lines.Add('|---|---|')
    $lines.Add('| Vitalis.exe | ' + $vitalisFull + ' |')
    $lines.Add('| Vitalis.exe SHA-256 | ' + $vitalisHash + ' |')
    $lines.Add('| Settings | ' + $settingsText + ' |')
    $lines.Add('| Warm-up before the window | ' + [string]$WarmUpSeconds + ' s |')
    $lines.Add('| --exit-after | ' + [string]$exitAfter + ' s |')
    $lines.Add('| Process end | ' + $exitText + ' |')
    $lines.Add('| Data folder files at exit | ' + $filesText + ' |')
    $lines.Add('| Corrupt files | ' + $corruptText + ' |')
    $lines.Add('| Data folder | removed after the run |')
    $lines.Add('')
    $lines.Add('vitalis.log, verbatim:')
    $lines.Add('')
    $lines.Add('```text')
    $lines.Add($logText.TrimEnd())
    $lines.Add('```')
    [System.IO.File]::AppendAllText($outputFull, (($lines -join [Environment]::NewLine) + [Environment]::NewLine), $utf8)
    Write-Host ('Run notes appended to ' + $outputFull + '. Process end: ' + $exitText + '.')
}
finally {
    if ($null -ne $proc -and -not $proc.HasExited) {
        $proc.Kill()
        [void]$proc.WaitForExit(10000)
        Write-Warning 'Vitalis was still running after the run and was stopped by the helper.'
    }
    if (Test-Path -LiteralPath $dataDir) {
        Remove-Item -LiteralPath $dataDir -Recurse -Force
    }
    Remove-Item Env:VITALIS_DATA_DIR -ErrorAction SilentlyContinue
    Remove-Item Env:VITALIS_NO_LOGIN_ITEM -ErrorAction SilentlyContinue
}
exit 0
