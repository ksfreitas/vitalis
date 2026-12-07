<#
.SYNOPSIS
Measures the idle CPU cost of one Vitalis configuration, with supporting evidence for the optional readings.

.DESCRIPTION
Starts Vitalis.exe with "--exit-after", VITALIS_DATA_DIR pointing to a new temporary folder (optionally seeded
with a settings.json) and VITALIS_NO_LOGIN_ITEM=1. After -WarmUpSeconds it runs measure-idle.ps1 with
-CheckEcoQoS for -Minutes (the same measurement as resource-baseline.md), and around that window it records:
  - the Vitalis-FPS ETW session (logman query -ets) before, during and after the run;
  - the TCP connections and UDP endpoints owned by the Vitalis process, before and after the window;
  - the system-wide ICMP message counters (Messages Sent/sec and Messages Received/sec, sampled every second
    in a background job). These are not per process and are not a packet capture (SC-014 needs pktmon);
  - the foreground process at the start and at the end of the window (frame rate depends on it);
  - the CPU seconds of the Vitalis process over the measure-idle call (TotalProcessorTime delta).
After the run it waits for the exit by the --exit-after timer, checks the FPS session again, appends the
notes and vitalis.log to the run file, and deletes the temporary folder.

The run refuses to start while another Vitalis or VitalisSettings process runs. It reads the HKCU Run value and
%LOCALAPPDATA%\Vitalis before and after and never changes them.

.PARAMETER OutputPath
Markdown run file. The section of this run is appended.

.PARAMETER Label
Short name of the configuration, for example control, latency or fps. Written into the section heading.

.PARAMETER SettingsPath
Optional settings.json copied into the temporary data folder. Omit it for the default settings.

.PARAMETER Minutes
Measurement window in minutes (1 to 1440).

.PARAMETER WarmUpSeconds
Seconds after the start before the window opens (3 to 600).

.PARAMETER VitalisPath
Vitalis.exe to run. Default: dist\Vitalis\Vitalis.exe under the repository root (the Release package).

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\validate\run-optional-cost.ps1 -OutputPath specs\vitalis-system-monitor\validation\runs\SC-004-T112-control-2026-12-06.md -Label control -Minutes 2
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string]$OutputPath,

    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string]$Label,

    [string]$SettingsPath,

    [ValidateRange(1, 1440)]
    [int]$Minutes = 2,

    [ValidateRange(3, 600)]
    [int]$WarmUpSeconds = 20,

    [string]$VitalisPath
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
# Numbers in the run file use a dot as the decimal separator, whatever the Windows language.
[System.Threading.Thread]::CurrentThread.CurrentCulture = [System.Globalization.CultureInfo]::InvariantCulture

$repoRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
if ([string]::IsNullOrWhiteSpace($VitalisPath)) {
    $VitalisPath = Join-Path $repoRoot 'dist\Vitalis\Vitalis.exe'
}
$vitalisFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($VitalisPath)
$outputFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputPath)
$measureScript = Join-Path $repoRoot 'tools\windows\measure-idle.ps1'
$utf8 = New-Object System.Text.UTF8Encoding($false)

if (-not (Test-Path -LiteralPath $vitalisFull -PathType Leaf)) {
    throw "Vitalis.exe not found: $vitalisFull"
}
if (@(Get-Process -Name 'Vitalis', 'VitalisSettings' -ErrorAction SilentlyContinue).Count -gt 0) {
    throw 'A Vitalis or VitalisSettings process is already running. Close it first; this helper does not attach to an instance it did not start.'
}
# The run file's folder is created before the run, so a missing folder does not fail after the measurement.
[void][System.IO.Directory]::CreateDirectory((Split-Path -Parent $outputFull))

$settingsFull = $null
$settingsText = 'defaults (no settings.json)'
if (-not [string]::IsNullOrWhiteSpace($SettingsPath)) {
    $settingsFull = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($SettingsPath)
    if (-not (Test-Path -LiteralPath $settingsFull -PathType Leaf)) {
        throw "Settings file not found: $settingsFull"
    }
    $settingsText = (Get-FileHash -LiteralPath $settingsFull -Algorithm SHA256).Hash + ' (' + (Split-Path -Leaf $settingsFull) + ')'
}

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

# Returns the Perflib path (\object\counter) in the current UI language, or the English one when no name is found.
function Get-LocalCounterPath {
    param([string]$Object, [string]$Counter)
    $base = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Perflib'
    $english = @((Get-ItemProperty -Path "$base\009" -Name Counter).Counter)
    $localKey = '{0:X4}' -f (Get-UICulture).LCID
    $local = @()
    if (Test-Path -LiteralPath "$base\$localKey") {
        $local = @((Get-ItemProperty -Path "$base\$localKey" -Name Counter).Counter)
    }
    $objIndex = $null
    $ctrIndex = $null
    for ($i = 1; $i -lt $english.Count; $i += 2) {
        if ($null -eq $objIndex -and $english[$i] -eq $Object) { $objIndex = $english[$i - 1] }
        if ($null -eq $ctrIndex -and $english[$i] -eq $Counter) { $ctrIndex = $english[$i - 1] }
    }
    if ($null -eq $objIndex -or $null -eq $ctrIndex) {
        throw "Perflib has no counter $Object\$Counter."
    }
    $objName = $Object
    $ctrName = $Counter
    for ($i = 1; $i -lt $local.Count; $i += 2) {
        if ($local[$i - 1] -eq $objIndex) { $objName = $local[$i] }
        if ($local[$i - 1] -eq $ctrIndex) { $ctrName = $local[$i] }
    }
    return ('\' + $objName + '\' + $ctrName)
}

# Returns "present" or "absent" for the Vitalis-FPS ETW session. Only queries.
function Get-FpsSessionState {
    $text = (& logman.exe query -ets) -join "`n"
    if ($text -match 'Vitalis-FPS') { return 'present' }
    return 'absent'
}

# Returns the TCP connections and UDP endpoints owned by one process (read-only).
function Get-NetworkEndpoints {
    param([int]$ProcessId)
    $tcp = @(Get-NetTCPConnection -OwningProcess $ProcessId -ErrorAction SilentlyContinue)
    $udp = @(Get-NetUDPEndpoint -OwningProcess $ProcessId -ErrorAction SilentlyContinue)
    $detail = @()
    foreach ($c in $tcp) { $detail += ('TCP {0}:{1} -> {2}:{3} {4}' -f $c.LocalAddress, $c.LocalPort, $c.RemoteAddress, $c.RemotePort, $c.State) }
    foreach ($u in $udp) { $detail += ('UDP {0}:{1}' -f $u.LocalAddress, $u.LocalPort) }
    $text = 'TCP connections: ' + [string]$tcp.Count + '; UDP endpoints: ' + [string]$udp.Count
    if ($detail.Count -gt 0) { $text += ' (' + ($detail -join '; ') + ')' }
    return $text
}

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class VitalisForeground {
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint processId);
}
'@

# Returns the name and PID of the process that owns the foreground window (read-only).
function Get-ForegroundProcessName {
    $handle = [VitalisForeground]::GetForegroundWindow()
    [uint32]$foregroundPid = 0
    [void][VitalisForeground]::GetWindowThreadProcessId($handle, [ref]$foregroundPid)
    $p = Get-Process -Id ([int]$foregroundPid) -ErrorAction SilentlyContinue
    if ($null -eq $p) { return 'unknown' }
    return ('{0} (PID {1})' -f $p.ProcessName, [string]$foregroundPid)
}

$hostBefore = Get-HostState
$cpuName = ([string](Get-CimInstance -ClassName Win32_Processor | Select-Object -First 1).Name).Trim()
$gpuNames = (@(Get-CimInstance -ClassName Win32_VideoController | ForEach-Object { $_.Name }) -join '; ')
$os = Get-CimInstance -ClassName Win32_OperatingSystem
$vitalisHash = (Get-FileHash -LiteralPath $vitalisFull -Algorithm SHA256).Hash
$vitalisTime = (Get-Item -LiteralPath $vitalisFull).LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')

$icmpSentPath = Get-LocalCounterPath -Object 'ICMP' -Counter 'Messages Sent/sec'
$icmpRecvPath = Get-LocalCounterPath -Object 'ICMP' -Counter 'Messages Received/sec'
$icmpSentLeaf = $icmpSentPath.Substring($icmpSentPath.LastIndexOf('\') + 1)
$icmpRecvLeaf = $icmpRecvPath.Substring($icmpRecvPath.LastIndexOf('\') + 1)

$dataDir = Join-Path ([System.IO.Path]::GetTempPath()) ('vitalis-t112-' + [guid]::NewGuid().ToString('N'))
$measureTemp = Join-Path ([System.IO.Path]::GetTempPath()) ('vitalis-t112-measure-' + [guid]::NewGuid().ToString('N') + '.md')
$exitAfter = $WarmUpSeconds + $Minutes * 60 + 40
$proc = $null
$icmpJob = $null
$killed = $false
$startedAt = Get-Date

try {
    [void][System.IO.Directory]::CreateDirectory($dataDir)
    if ($null -ne $settingsFull) {
        Copy-Item -LiteralPath $settingsFull -Destination (Join-Path $dataDir 'settings.json')
    }
    $env:VITALIS_DATA_DIR = $dataDir
    $env:VITALIS_NO_LOGIN_ITEM = '1'
    $startedAt = Get-Date
    $proc = Start-Process -FilePath $vitalisFull -ArgumentList ('--exit-after ' + [string]$exitAfter) -PassThru
    Start-Sleep -Seconds $WarmUpSeconds
    if ($proc.HasExited) {
        throw ('Vitalis exited during the warm-up, code ' + [string]$proc.ExitCode + '.')
    }
    $vitalisPid = $proc.Id

    $fpsBefore = Get-FpsSessionState
    $netBefore = Get-NetworkEndpoints -ProcessId $vitalisPid
    $fgBefore = Get-ForegroundProcessName
    $cpuBefore = (Get-Process -Id $vitalisPid).TotalProcessorTime.TotalSeconds

    $sampleCount = [int]($Minutes * 60 + 15)
    $icmpJob = Start-Job -ArgumentList $icmpSentPath, $icmpRecvPath, $icmpSentLeaf, $icmpRecvLeaf, $sampleCount -ScriptBlock {
        param($sentPath, $recvPath, $sentLeaf, $recvLeaf, $count)
        $sentTotal = 0.0
        $recvTotal = 0.0
        $samples = 0
        $set = Get-Counter -Counter @($sentPath, $recvPath) -SampleInterval 1 -MaxSamples $count
        foreach ($s in $set) {
            foreach ($cs in $s.CounterSamples) {
                if ($cs.Path.EndsWith($sentLeaf, [System.StringComparison]::OrdinalIgnoreCase)) { $sentTotal += $cs.CookedValue }
                if ($cs.Path.EndsWith($recvLeaf, [System.StringComparison]::OrdinalIgnoreCase)) { $recvTotal += $cs.CookedValue }
            }
            $samples++
        }
        return [pscustomobject]@{ Sent = $sentTotal; Received = $recvTotal; Samples = $samples }
    }

    $wallClock = [System.Diagnostics.Stopwatch]::StartNew()
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $measureScript -Minutes ([string]$Minutes) -IntervalSeconds '1' -CheckEcoQoS -OutputPath $measureTemp
    if ($LASTEXITCODE -ne 0) {
        throw ('measure-idle.ps1 failed with exit code ' + [string]$LASTEXITCODE + '.')
    }
    $wallSeconds = $wallClock.Elapsed.TotalSeconds
    $cpuAfter = (Get-Process -Id $vitalisPid).TotalProcessorTime.TotalSeconds
    $fpsDuring = Get-FpsSessionState
    $netAfter = Get-NetworkEndpoints -ProcessId $vitalisPid
    $fgAfter = Get-ForegroundProcessName

    $icmp = Receive-Job -Job $icmpJob -Wait -AutoRemoveJob -ErrorAction Stop
    $icmpJob = $null
    $measureText = [System.IO.File]::ReadAllText($measureTemp, [System.Text.Encoding]::UTF8)

    $waitMs = [int](($exitAfter + 30) * 1000 - ((Get-Date) - $startedAt).TotalMilliseconds)
    if ($waitMs -lt 1000) {
        $waitMs = 1000
    }
    if (-not $proc.WaitForExit($waitMs)) {
        $proc.Kill()
        [void]$proc.WaitForExit(10000)
        $killed = $true
    }
    $fpsAfterExit = Get-FpsSessionState
    if ($killed) {
        $exitText = 'did NOT exit by its timer; killed by the helper'
    }
    else {
        $exitText = 'exited by its --exit-after timer, code ' + [string]$proc.ExitCode
    }

    $logPath = Join-Path $dataDir 'vitalis.log'
    $logText = '(no vitalis.log)'
    if (Test-Path -LiteralPath $logPath -PathType Leaf) {
        $logText = [System.IO.File]::ReadAllText($logPath, [System.Text.Encoding]::UTF8)
    }
    $pauseText = 'no ("clock paused" not in the log)'
    if ($logText -match 'clock paused') {
        $pauseText = 'YES: "clock paused" is in the log, so the tick was stopped during the run'
    }
    $files = @(Get-ChildItem -LiteralPath $dataDir -File | Sort-Object Name | ForEach-Object { '{0} ({1} bytes)' -f $_.Name, $_.Length })
    $corrupt = @(Get-ChildItem -LiteralPath $dataDir -Filter '*.corrupt' -File -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
    $corruptText = 'none'
    if ($corrupt.Count -gt 0) { $corruptText = $corrupt -join ', ' }

    $cpuSeconds = $cpuAfter - $cpuBefore
    $percentOne = $cpuSeconds / $wallSeconds * 100

    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add('')
    $lines.Add("## Optional-reading cost: $Label, started " + $startedAt.ToString('yyyy-MM-dd HH:mm:ss') + ' (run-optional-cost.ps1)')
    $lines.Add('')
    $lines.Add('| Item | Value |')
    $lines.Add('|---|---|')
    $lines.Add('| Computer | ' + $env:COMPUTERNAME + ' |')
    $lines.Add('| OS | ' + $os.Caption + ' ' + $os.Version + ' (build ' + $os.BuildNumber + ') |')
    $lines.Add('| CPU | ' + $cpuName + ' |')
    $lines.Add('| GPU | ' + $gpuNames + ' |')
    $lines.Add('| Vitalis.exe | ' + $vitalisFull + ' |')
    $lines.Add('| Vitalis.exe SHA-256 | ' + $vitalisHash + ' (file time ' + $vitalisTime + ') |')
    $lines.Add('| Settings | ' + $settingsText + ' |')
    $lines.Add('| Window | ' + [string]$Minutes + ' min, sample every 1 s, EcoQoS checked (measure-idle.ps1); warm-up ' + [string]$WarmUpSeconds + ' s; --exit-after ' + [string]$exitAfter + ' s |')
    $lines.Add('| Process end | ' + $exitText + ' |')
    $lines.Add('| Host state before | ' + $hostBefore + ' |')
    $lines.Add('| Host state after | ' + (Get-HostState) + ' |')
    $lines.Add('| Data folder files at exit | ' + ($files -join '; ') + ' |')
    $lines.Add('| Corrupt files | ' + $corruptText + ' |')
    $lines.Add('| Pause in the log | ' + $pauseText + ' |')
    $lines.Add('| Data folder | removed after the run |')
    $lines.Add('')
    $lines.Add('Evidence around the window:')
    $lines.Add('')
    $lines.Add('| Evidence | Before window | During or after window | After exit |')
    $lines.Add('|---|---|---|---|')
    $lines.Add("| Vitalis-FPS ETW session (logman query -ets) | $fpsBefore | $fpsDuring | $fpsAfterExit |")
    $lines.Add("| TCP and UDP of the Vitalis PID | $netBefore | $netAfter | not read |")
    $lines.Add("| Foreground process | $fgBefore | $fgAfter | not read |")
    $lines.Add('| ICMP messages, system-wide (not per process; not a capture) | | sent ' + ('{0:N0}' -f $icmp.Sent) + ', received ' + ('{0:N0}' -f $icmp.Received) + ' over ' + [string]$icmp.Samples + ' one-second samples | |')
    $lines.Add('')
    $lines.Add('CPU of the Vitalis process over the measure-idle call: ' + ('{0:N2}' -f $cpuSeconds) + ' s of CPU time in ' + ('{0:N1}' -f $wallSeconds) + ' s of wall time (includes the start-up of measure-idle.ps1), that is ' + ('{0:N2}' -f $percentOne) + ' % of one logical CPU.')
    $lines.Add('')
    $lines.Add('Idle resource measurement (measure-idle.ps1 -CheckEcoQoS):')
    $lines.Add('')
    $lines.Add($measureText.TrimEnd())
    $lines.Add('')
    $lines.Add('vitalis.log, verbatim:')
    $lines.Add('')
    $lines.Add('```text')
    $lines.Add($logText.TrimEnd())
    $lines.Add('```')
    [System.IO.File]::AppendAllText($outputFull, (($lines -join [Environment]::NewLine) + [Environment]::NewLine), $utf8)
    Write-Host ('Section appended to ' + $outputFull + '. Process end: ' + $exitText + '. Pause in log: ' + $pauseText + '.')
}
finally {
    if ($null -ne $icmpJob) {
        Stop-Job -Job $icmpJob -ErrorAction SilentlyContinue
        Remove-Job -Job $icmpJob -Force -ErrorAction SilentlyContinue
    }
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
