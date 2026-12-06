<#
.SYNOPSIS
Measures the idle cost of a running process and of Explorer over a fixed window.

.DESCRIPTION
Attaches to processes that are already running; it never starts one and it changes nothing.
Every -IntervalSeconds it reads the target's TotalProcessorTime, PrivateMemorySize64, WorkingSet64,
HandleCount and thread count, and Explorer's TotalProcessorTime. "% of one logical CPU" is the
TotalProcessorTime delta divided by the wall time between samples, so one fully busy thread reads 100.
"% of whole machine" divides that by the logical processor count.

The output is a Markdown block with min, average, P50, P95, max, first, last and change for each metric.
It goes to the console and, with -OutputPath, to a UTF-8 file without a byte order mark.

-CheckEcoQoS reads the target's execution-speed throttling (EcoQoS) with GetProcessInformation and
the ProcessPowerThrottling class, at the start and at the end of the window (SC-005).

-CountThreadWakeups adds the target's thread context switches per second, summed over all of its
threads. It is a proxy for wakeups (SC-006): a thread that wakes for any reason, timer or not, adds
at least one switch, so the switch count is an upper bound on timer wakeups. The counter names are
read from the Perflib registry, so the switch works on pt-BR and English Windows. A thread that exits
during the window lowers the sum; such an interval is counted as zero.

Owner-only procedure for SC-006 with the session locked. This script cannot lock the session itself:
  1. Start Vitalis and make sure no panel and no settings window is open.
  2. In a console, start the run:
       powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\measure-idle.ps1 -Minutes 10 -IntervalSeconds 5 -CountThreadWakeups -OutputPath <file.md>
  3. Within a few seconds, lock the session (Win+L). The counters keep working while the session is
     locked, because the process runs in the user session.
  4. Leave the session locked until the window ends, then unlock and read the output file.
  5. Record the result in specs\vitalis-system-monitor\validation\resource-baseline.md. Pass when the
     average of the switch rate is at most 1/60 per second (one switch per minute of window), which
     implies at most one timer wakeup per minute. Otherwise the result is Inconclusive and needs an
     ETW trace.
For the screens-off case, turn the display off instead of locking, and repeat the steps.

.PARAMETER Minutes
Length of the measurement window in minutes, from 1 to 1440 (default 10).

.PARAMETER IntervalSeconds
Seconds between samples, from 1 to 3600 (default 5).

.PARAMETER ProcessName
Process to measure, without ".exe" (default Vitalis). The first matching process is measured.

.PARAMETER OutputPath
Optional file that receives the Markdown block as well as the console.

.PARAMETER CheckEcoQoS
Also report the target's EcoQoS state at the start and at the end of the window.

.PARAMETER CountThreadWakeups
Also report the target's thread context switches per second (the wakeup proxy for SC-006).

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\measure-idle.ps1 -Minutes 10 -IntervalSeconds 1 -CheckEcoQoS -OutputPath specs\vitalis-system-monitor\validation\SC-001.md

.NOTES
Windows PowerShell 5.1. Read-only: it changes no process, setting or counter.
#>
[CmdletBinding()]
param(
    [ValidateRange(1, 1440)]
    [int]$Minutes = 10,

    [ValidateRange(1, 3600)]
    [int]$IntervalSeconds = 5,

    [ValidateNotNullOrEmpty()]
    [string]$ProcessName = 'Vitalis',

    [string]$OutputPath,

    [switch]$CheckEcoQoS,

    [switch]$CountThreadWakeups
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$targetName = [System.IO.Path]::GetFileNameWithoutExtension($ProcessName)
$logicalProcessors = [Environment]::ProcessorCount
$windowSeconds = $Minutes * 60
$sampleCount = [int][math]::Floor($windowSeconds / $IntervalSeconds)

# Returns the first process with the given name, or $null. Warns when several match.
function Get-SingleProcess {
    param([string]$Name)
    $found = @(Get-Process -Name $Name -ErrorAction SilentlyContinue)
    if ($found.Count -eq 0) {
        return $null
    }
    if ($found.Count -gt 1) {
        Write-Warning ("{0} processes named '{1}' are running; measuring PID {2}." -f $found.Count, $Name, $found[0].Id)
    }
    return $found[0]
}

# Reads the memory, handle and thread figures and the cumulative CPU time of one process.
# Returns $null when the process has exited.
function Read-ProcessSample {
    param([int]$ProcessId)
    $p = Get-Process -Id $ProcessId -ErrorAction SilentlyContinue
    if ($null -eq $p) {
        return $null
    }
    return [pscustomobject]@{
        CpuSeconds    = $p.TotalProcessorTime.TotalSeconds
        PrivateMiB    = $p.PrivateMemorySize64 / 1MB
        WorkingSetMiB = $p.WorkingSet64 / 1MB
        Handles       = [double]$p.HandleCount
        Threads       = [double]$p.Threads.Count
    }
}

# Returns only the cumulative CPU time of one process, or $null when it has exited.
function Read-CpuSeconds {
    param([int]$ProcessId)
    $p = Get-Process -Id $ProcessId -ErrorAction SilentlyContinue
    if ($null -eq $p) {
        return $null
    }
    return $p.TotalProcessorTime.TotalSeconds
}

# Returns the Perflib name of an English counter name in the current UI language (the English name when none is found).
function Get-LocalCounterName {
    param([string]$EnglishName)
    $base = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Perflib'
    # The Counter value is a list of alternating index and name entries; the index is at an even position.
    $english = @((Get-ItemProperty -Path "$base\009" -Name Counter).Counter)
    $localKey = '{0:X4}' -f (Get-UICulture).LCID
    $local = @()
    if (Test-Path -LiteralPath "$base\$localKey") {
        $local = @((Get-ItemProperty -Path "$base\$localKey" -Name Counter).Counter)
    }
    $index = $null
    for ($i = 1; $i -lt $english.Count; $i += 2) {
        if ($english[$i] -eq $EnglishName) {
            $index = $english[$i - 1]
            break
        }
    }
    if ($null -eq $index) {
        throw "Perflib has no counter named '$EnglishName'."
    }
    for ($i = 1; $i -lt $local.Count; $i += 2) {
        if ($local[$i - 1] -eq $index) {
            return $local[$i]
        }
    }
    return $EnglishName
}

# Returns the sum of the cumulative context switch counts of every thread that belongs to the process,
# with the sample time. Returns $null when the counters cannot be read (for example, no such process).
function Read-SwitchTotal {
    param(
        [int]$ProcessId,
        [string[]]$Paths,
        [string]$OwnerCounter,
        [string]$SwitchCounter
    )
    try {
        $set = Get-Counter -Counter $Paths -ErrorAction Stop
    }
    catch {
        return $null
    }
    # Each thread instance has one owner sample and one switch sample. The two paths end with the counter
    # name, so the text before it identifies the thread instance in both groups.
    $owner = @{}
    foreach ($sample in $set.CounterSamples) {
        if ($sample.Path.EndsWith($OwnerCounter, [System.StringComparison]::OrdinalIgnoreCase)) {
            $key = $sample.Path.Substring(0, $sample.Path.Length - $OwnerCounter.Length)
            $owner[$key] = [int64]$sample.RawValue
        }
    }
    $total = [int64]0
    foreach ($sample in $set.CounterSamples) {
        if ($sample.Path.EndsWith($SwitchCounter, [System.StringComparison]::OrdinalIgnoreCase)) {
            $key = $sample.Path.Substring(0, $sample.Path.Length - $SwitchCounter.Length)
            if ($owner.ContainsKey($key) -and $owner[$key] -eq $ProcessId) {
                $total += [int64]$sample.RawValue
            }
        }
    }
    return [pscustomobject]@{ Total = $total; Time = $set.Timestamp }
}

# Compiles the P/Invoke wrappers once per session. They are used only for the EcoQoS check.
function Initialize-NativeMethods {
    if ($null -ne ('VitalisMeasure.NativeMethods' -as [type])) {
        return
    }
    $source = @'
using System;
using System.Runtime.InteropServices;

namespace VitalisMeasure
{
    // Mirrors PROCESS_POWER_THROTTLING_STATE from processthreadsapi.h.
    [StructLayout(LayoutKind.Sequential)]
    public struct ProcessPowerThrottlingState
    {
        public uint Version;
        public uint ControlMask;
        public uint StateMask;
    }

    public static class NativeMethods
    {
        // PROCESS_INFORMATION_CLASS value of ProcessPowerThrottling.
        public const int ProcessPowerThrottling = 4;
        // PROCESS_POWER_THROTTLING_CURRENT_VERSION.
        public const uint CurrentVersion = 1;
        // PROCESS_POWER_THROTTLING_EXECUTION_SPEED: the EcoQoS bit.
        public const uint ExecutionSpeed = 0x1;
        // PROCESS_QUERY_LIMITED_INFORMATION, enough for GetProcessInformation.
        public const uint QueryLimitedInformation = 0x1000;

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern IntPtr OpenProcess(uint desiredAccess, bool inheritHandle, uint processId);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool CloseHandle(IntPtr handle);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool GetProcessInformation(IntPtr process, int informationClass, ref ProcessPowerThrottlingState information, uint informationSize);
    }
}
'@
    Add-Type -TypeDefinition $source -Language CSharp
}

# Returns the EcoQoS execution-speed state of a process as text: On, Off or System-managed, with the raw masks.
function Get-EcoQoSState {
    param([int]$ProcessId)
    Initialize-NativeMethods
    $handle = [VitalisMeasure.NativeMethods]::OpenProcess([VitalisMeasure.NativeMethods]::QueryLimitedInformation, $false, [uint32]$ProcessId)
    if ($handle -eq [IntPtr]::Zero) {
        return 'Not readable (process exited or access denied)'
    }
    try {
        $state = New-Object VitalisMeasure.ProcessPowerThrottlingState
        $state.Version = [VitalisMeasure.NativeMethods]::CurrentVersion
        $size = [uint32][System.Runtime.InteropServices.Marshal]::SizeOf([type][VitalisMeasure.ProcessPowerThrottlingState])
        $ok = [VitalisMeasure.NativeMethods]::GetProcessInformation($handle, [VitalisMeasure.NativeMethods]::ProcessPowerThrottling, [ref]$state, $size)
        if (-not $ok) {
            return 'Not readable (GetProcessInformation failed)'
        }
        $masks = 'ControlMask 0x{0:X}, StateMask 0x{1:X}' -f $state.ControlMask, $state.StateMask
        $control = $state.ControlMask -band [VitalisMeasure.NativeMethods]::ExecutionSpeed
        $stateBit = $state.StateMask -band [VitalisMeasure.NativeMethods]::ExecutionSpeed
        if ($control -eq 0) {
            return "System-managed (no explicit setting; $masks)"
        }
        if ($stateBit -ne 0) {
            return "On (EcoQoS execution-speed throttling; $masks)"
        }
        return "Off (explicitly disabled; $masks)"
    }
    finally {
        [void][VitalisMeasure.NativeMethods]::CloseHandle($handle)
    }
}

# Returns the p-th percentile of a sorted array by the nearest-rank method.
function Get-Percentile {
    param(
        [double[]]$Sorted,
        [double]$Percent
    )
    $rank = [int][math]::Ceiling($Percent / 100.0 * $Sorted.Length)
    $index = [math]::Min([math]::Max($rank - 1, 0), $Sorted.Length - 1)
    return $Sorted[$index]
}

# Returns one Markdown row: min, avg, P50, P95, max, first, last and change (last minus first).
function New-MetricRow {
    param(
        [string]$Label,
        [System.Collections.Generic.List[double]]$Values,
        [int]$Decimals
    )
    if ($Values.Count -eq 0) {
        return "| $Label | no samples | | | | | | | |"
    }
    $sorted = $Values.ToArray()
    [Array]::Sort($sorted)
    $sum = 0.0
    foreach ($v in $sorted) {
        $sum += $v
    }
    $first = $Values[0]
    $last = $Values[$Values.Count - 1]
    $numbers = @(
        $sorted[0],
        ($sum / $sorted.Length),
        (Get-Percentile -Sorted $sorted -Percent 50),
        (Get-Percentile -Sorted $sorted -Percent 95),
        $sorted[$sorted.Length - 1],
        $first,
        $last,
        ($last - $first)
    )
    $cells = New-Object System.Collections.Generic.List[string]
    foreach ($n in $numbers) {
        $cells.Add($n.ToString('F' + $Decimals, [System.Globalization.CultureInfo]::InvariantCulture))
    }
    return '| ' + $Label + ' | ' + ($cells -join ' | ') + ' |'
}

# ---- Setup -----------------------------------------------------------------

$target = Get-SingleProcess -Name $targetName
if ($null -eq $target) {
    Write-Error "No process named '$targetName' is running. Start it first; this script does not launch processes."
    exit 1
}
$explorer = Get-SingleProcess -Name 'explorer'
$explorerId = $null
if ($null -ne $explorer) {
    $explorerId = $explorer.Id
}
else {
    Write-Warning 'No explorer process is running; the Explorer rows will be empty.'
}

$targetId = $target.Id
# When the target is Explorer itself, its CPU rows would repeat the target rows, so Explorer is not sampled twice.
$trackExplorer = ($null -ne $explorerId -and $explorerId -ne $targetId)
$cpuInfo = Get-CimInstance -ClassName Win32_Processor | Select-Object -First 1
$cpuName = ([string]$cpuInfo.Name).Trim()
$computer = Get-CimInstance -ClassName Win32_ComputerSystem
$os = Get-CimInstance -ClassName Win32_OperatingSystem
$gpuNames = (@(Get-CimInstance -ClassName Win32_VideoController | ForEach-Object { $_.Name }) -join '; ')
$ramGiB = [math]::Round($computer.TotalPhysicalMemory / 1GB, 1)

# Counter names for the wakeup proxy. Thread instances are named after the process, so the wildcard
# selects the target's threads; the PID check then removes any other process with a similar name.
$threadPaths = @()
$ownerCounter = $null
$switchCounter = $null
if ($CountThreadWakeups) {
    $threadObject = Get-LocalCounterName -EnglishName 'Thread'
    $ownerCounter = Get-LocalCounterName -EnglishName 'ID Process'
    $switchCounter = Get-LocalCounterName -EnglishName 'Context Switches/sec'
    $threadPaths = @(
        "\$threadObject($targetName*)\$ownerCounter",
        "\$threadObject($targetName*)\$switchCounter"
    )
}

# ---- Sampling --------------------------------------------------------------

$vitalisOne = New-Object 'System.Collections.Generic.List[double]'
$vitalisAll = New-Object 'System.Collections.Generic.List[double]'
$privateMiB = New-Object 'System.Collections.Generic.List[double]'
$workingSetMiB = New-Object 'System.Collections.Generic.List[double]'
$handleCounts = New-Object 'System.Collections.Generic.List[double]'
$threadCounts = New-Object 'System.Collections.Generic.List[double]'
$explorerOne = New-Object 'System.Collections.Generic.List[double]'
$explorerAll = New-Object 'System.Collections.Generic.List[double]'
$switchRates = New-Object 'System.Collections.Generic.List[double]'

$ecoStart = $null
$ecoEnd = $null
if ($CheckEcoQoS) {
    $ecoStart = Get-EcoQoSState -ProcessId $targetId
}

$clock = [System.Diagnostics.Stopwatch]::StartNew()
$startedAt = Get-Date

$prevTarget = Read-ProcessSample -ProcessId $targetId
$prevExplorer = $null
if ($trackExplorer) {
    $prevExplorer = Read-CpuSeconds -ProcessId $explorerId
}
$prevSwitches = $null
if ($CountThreadWakeups) {
    $prevSwitches = Read-SwitchTotal -ProcessId $targetId -Paths $threadPaths -OwnerCounter $ownerCounter -SwitchCounter $switchCounter
    if ($null -eq $prevSwitches) {
        Write-Warning 'The thread counters could not be read; the wakeup rows will be empty.'
    }
}
$prevWall = $clock.Elapsed.TotalSeconds

Write-Host ("Measuring {0} (PID {1}) for {2} min, sampling every {3} s ({4} samples)." -f $targetName, $targetId, $Minutes, $IntervalSeconds, $sampleCount)
if ($CountThreadWakeups) {
    Write-Host 'If this is a locked-session run (SC-006), lock the session now with Win+L.'
}

$exitedEarly = $false
for ($k = 1; $k -le $sampleCount; $k++) {
    # Wait until the k-th due time, so the samples do not drift.
    $wait = ($k * $IntervalSeconds) - $clock.Elapsed.TotalSeconds
    if ($wait -gt 0) {
        Start-Sleep -Milliseconds ([int][math]::Round($wait * 1000))
    }
    $now = $clock.Elapsed.TotalSeconds
    $wall = $now - $prevWall

    $current = Read-ProcessSample -ProcessId $targetId
    if ($null -eq $current) {
        $exitedEarly = $true
        break
    }
    $cpuOne = ($current.CpuSeconds - $prevTarget.CpuSeconds) / $wall * 100
    $vitalisOne.Add($cpuOne)
    $vitalisAll.Add($cpuOne / $logicalProcessors)
    $privateMiB.Add($current.PrivateMiB)
    $workingSetMiB.Add($current.WorkingSetMiB)
    $handleCounts.Add($current.Handles)
    $threadCounts.Add($current.Threads)

    if ($trackExplorer) {
        $explorerNow = Read-CpuSeconds -ProcessId $explorerId
        if ($null -ne $explorerNow -and $null -ne $prevExplorer) {
            $explorerPct = ($explorerNow - $prevExplorer) / $wall * 100
            $explorerOne.Add($explorerPct)
            $explorerAll.Add($explorerPct / $logicalProcessors)
        }
        $prevExplorer = $explorerNow
    }

    if ($CountThreadWakeups -and $null -ne $prevSwitches) {
        $currentSwitches = Read-SwitchTotal -ProcessId $targetId -Paths $threadPaths -OwnerCounter $ownerCounter -SwitchCounter $switchCounter
        if ($null -ne $currentSwitches) {
            # A thread that exits lowers the sum; that interval counts as zero instead of a negative rate.
            $switchDelta = [math]::Max(0.0, [double]($currentSwitches.Total - $prevSwitches.Total))
            $seconds = ($currentSwitches.Time - $prevSwitches.Time).TotalSeconds
            if ($seconds -gt 0) {
                $switchRates.Add($switchDelta / $seconds)
            }
            $prevSwitches = $currentSwitches
        }
    }

    $prevTarget = $current
    $prevWall = $now
}
$elapsedTotal = $clock.Elapsed.TotalSeconds

if ($exitedEarly) {
    Write-Warning ("{0} exited after {1} samples; the statistics cover the samples taken." -f $targetName, $vitalisOne.Count)
}
if ($CheckEcoQoS) {
    $ecoEnd = Get-EcoQoSState -ProcessId $targetId
}

# ---- Report ----------------------------------------------------------------

$explorerText = 'not running'
if ($null -ne $explorerId) {
    $explorerText = "explorer, PID $explorerId"
    if (-not $trackExplorer) {
        $explorerText += ' (same as target)'
    }
}

$lines = New-Object System.Collections.Generic.List[string]
$lines.Add('## Idle resource measurement')
$lines.Add('')
$lines.Add('| Item | Value |')
$lines.Add('|---|---|')
$lines.Add('| Started | ' + $startedAt.ToString('yyyy-MM-dd HH:mm:ss', [System.Globalization.CultureInfo]::InvariantCulture) + ' (local time) |')
$lines.Add('| Window | ' + [math]::Round($elapsedTotal) + ' s, sample every ' + $IntervalSeconds + ' s, ' + $vitalisOne.Count + ' samples |')
$lines.Add('| Computer | ' + $env:COMPUTERNAME + ' |')
$lines.Add('| OS | ' + $os.Caption + ' ' + $os.Version + ' (build ' + $os.BuildNumber + ') |')
$lines.Add('| CPU | ' + $cpuName + ', ' + $logicalProcessors + ' logical processors |')
$lines.Add('| GPU | ' + $gpuNames + ' |')
$lines.Add('| RAM | ' + $ramGiB + ' GiB |')
$lines.Add("| Target | $targetName, PID $targetId |")
$lines.Add("| Explorer | $explorerText |")
if ($CheckEcoQoS) {
    $lines.Add("| EcoQoS at start | $ecoStart |")
    $lines.Add("| EcoQoS at end | $ecoEnd |")
}
$lines.Add('')
$lines.Add('| Metric | Min | Avg | P50 | P95 | Max | First | Last | Change |')
$lines.Add('|---|---|---|---|---|---|---|---|---|')
$lines.Add((New-MetricRow -Label "$targetName CPU, % of one logical CPU" -Values $vitalisOne -Decimals 2))
$lines.Add((New-MetricRow -Label "$targetName CPU, % of whole machine" -Values $vitalisAll -Decimals 3))
$lines.Add((New-MetricRow -Label "$targetName private bytes, MiB" -Values $privateMiB -Decimals 1))
$lines.Add((New-MetricRow -Label "$targetName working set, MiB" -Values $workingSetMiB -Decimals 1))
$lines.Add((New-MetricRow -Label "$targetName handles" -Values $handleCounts -Decimals 0))
$lines.Add((New-MetricRow -Label "$targetName threads" -Values $threadCounts -Decimals 0))
if ($trackExplorer) {
    $lines.Add((New-MetricRow -Label 'explorer CPU, % of one logical CPU' -Values $explorerOne -Decimals 2))
    $lines.Add((New-MetricRow -Label 'explorer CPU, % of whole machine' -Values $explorerAll -Decimals 3))
}
if ($CountThreadWakeups) {
    $lines.Add((New-MetricRow -Label "$targetName thread context switches per second (wakeup proxy)" -Values $switchRates -Decimals 1))
}
$lines.Add('')
$lines.Add('Change is last minus first. CPU percentages come from the TotalProcessorTime delta over the wall time between samples.')

foreach ($line in $lines) {
    Write-Output $line
}

if (-not [string]::IsNullOrWhiteSpace($OutputPath)) {
    $resolved = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputPath)
    $folder = Split-Path -Parent $resolved
    if ($folder -and -not (Test-Path -LiteralPath $folder)) {
        New-Item -ItemType Directory -Force -Path $folder | Out-Null
    }
    [System.IO.File]::WriteAllLines($resolved, [string[]]$lines.ToArray(), (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "Written to $resolved"
}
exit 0
