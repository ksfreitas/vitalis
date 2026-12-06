<#
.SYNOPSIS
Compares the readings of the Vitalis Windows sampler with the performance counters that Task Manager reads (SC-007, task T064).

.DESCRIPTION
Builds the accuracy example (crates\vitalis-sensors\examples\accuracy.rs) and runs it for -Seconds seconds.
A counter job reads the performance counters with PDH at one-second intervals. For every counter sample the job
appends a line to a sync file, and the example takes its own sample at the moment that line appears. Both sides
therefore sample the same moments. The first counter sample only starts the run and is not compared.

Load made during the run, all of it local:
  - CPU: two background jobs burn two logical processors for 10 seconds, in the middle of the run.
  - Disk: one copy of a 200 MB file between two files in a temporary folder, about 3 seconds into the run.
  - Network: nothing is generated. The comparison uses whatever traffic the machine makes on its own.

Tolerances (SC-007):
  - usage readings (CPU, memory, system volume occupancy, GPU usage, video memory as a share of its capacity):
    the difference is in percentage points and must be at most 3;
  - rates (network, disk read and write): the difference, as a percentage of the reference floored at
    4 KiB/s, must be at most 5 %.
A reading passes when its mean difference is within tolerance and at least 90 % of the seconds are within it.
Pass or fail is decided on "% Processor Utility" for the CPU. "% Processor Time" is reported as information.

Thermal and battery are not compared. The sampler reports them as unavailable, and the script records the reason.

The script prints a Markdown table and a per-second table. It writes nothing except temporary files under %TEMP%,
which it removes together with its jobs. It needs no elevation and changes no system setting. It runs on
Windows PowerShell 5.1 with cargo on PATH. Exit code 1 means at least one reading failed.

.PARAMETER Seconds
Length of the run in seconds, from 12 to 600 (default 30). The CPU burn covers the middle 10 seconds.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\accuracy-check.ps1
#>
[CmdletBinding()]
param(
    [ValidateRange(12, 600)]
    [int]$Seconds = 30
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$exePath = Join-Path $repoRoot 'target\release\examples\accuracy.exe'
$invariant = [System.Globalization.CultureInfo]::InvariantCulture
$MiB = 1048576.0
$RateFloor = 4096.0
$UsageTolerancePoints = 3.0
$RateTolerancePercent = 5.0
$RequiredShare = 0.9

# ---- Localized counter names (the approach of measure-idle.ps1) -----------------------------------
# The English name is looked up in the Perflib 009 table; its local name comes from the table of the
# current UI language. A name can have several Perflib indices ("% Processor Time" also belongs to the
# older Processor object), so every candidate is matched against the counters that Get-Counter lists
# for the object. Counters without a local name (the GPU ones on pt-BR) keep their English name.

$perflibBase = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Perflib'
$perflibEnglish = @((Get-ItemProperty -Path "$perflibBase\009" -Name Counter).Counter)
$perflibLocalKey = '{0:X4}' -f (Get-UICulture).LCID
$perflibLocal = @()
if (Test-Path -LiteralPath "$perflibBase\$perflibLocalKey") {
    $perflibLocal = @((Get-ItemProperty -Path "$perflibBase\$perflibLocalKey" -Name Counter).Counter)
}

# Returns every local name of an English object or counter name, one per Perflib index that has it.
function Get-PerflibNames {
    param([string]$EnglishName)
    $indices = New-Object System.Collections.Generic.List[string]
    for ($i = 1; $i -lt $perflibEnglish.Count; $i += 2) {
        if ($perflibEnglish[$i] -eq $EnglishName) {
            $indices.Add([string]$perflibEnglish[$i - 1])
        }
    }
    $names = New-Object System.Collections.Generic.List[string]
    foreach ($index in $indices) {
        for ($j = 1; $j -lt $perflibLocal.Count; $j += 2) {
            if ([string]$perflibLocal[$j - 1] -eq $index) {
                $names.Add([string]$perflibLocal[$j])
            }
        }
    }
    return $names.ToArray()
}

# Returns the localized counter path of an English object, counter and instance ('' for none).
function Get-LocalCounterPath {
    param(
        [string]$Object,
        [string]$Counter,
        [string]$Instance = ''
    )
    $objectNames = @(Get-PerflibNames -EnglishName $Object)
    $localObject = $Object
    if ($objectNames.Count -gt 0) {
        $localObject = $objectNames[0]
    }
    $set = Get-Counter -ListSet $localObject
    $candidates = @(Get-PerflibNames -EnglishName $Counter)
    if ($candidates.Count -eq 0) {
        $candidates = @($Counter)
    }
    foreach ($candidate in $candidates) {
        if ($Instance -ne '') {
            $probe = "\$localObject(*)\$candidate"
            $path = "\$localObject($Instance)\$candidate"
        }
        else {
            $probe = "\$localObject\$candidate"
            $path = $probe
        }
        if ($set.Counter -contains $probe) {
            return $path
        }
    }
    throw "No localized path for '$Object' / '$Counter' (object '$localObject')."
}

$counterPaths = [ordered]@{
    CpuUtility   = Get-LocalCounterPath -Object 'Processor Information' -Counter '% Processor Utility' -Instance '_Total'
    CpuTime      = Get-LocalCounterPath -Object 'Processor Information' -Counter '% Processor Time' -Instance '_Total'
    MemAvailable = Get-LocalCounterPath -Object 'Memory' -Counter 'Available MBytes'
    MemCommitted = Get-LocalCounterPath -Object 'Memory' -Counter 'Committed Bytes'
    NetReceived  = Get-LocalCounterPath -Object 'Network Interface' -Counter 'Bytes Received/sec' -Instance '*'
    NetSent      = Get-LocalCounterPath -Object 'Network Interface' -Counter 'Bytes Sent/sec' -Instance '*'
    DiskRead     = Get-LocalCounterPath -Object 'PhysicalDisk' -Counter 'Disk Read Bytes/sec' -Instance '_Total'
    DiskWrite    = Get-LocalCounterPath -Object 'PhysicalDisk' -Counter 'Disk Write Bytes/sec' -Instance '_Total'
    VolumeFree   = Get-LocalCounterPath -Object 'LogicalDisk' -Counter '% Free Space' -Instance $env:SystemDrive
    GpuEngine    = Get-LocalCounterPath -Object 'GPU Engine' -Counter 'Utilization Percentage' -Instance '*'
    GpuMemory    = Get-LocalCounterPath -Object 'GPU Adapter Memory' -Counter 'Dedicated Usage' -Instance '*'
}
$counterPathList = [string[]]@($counterPaths.Values)

# ---- Helpers for the samples ---------------------------------------------------------------------

# Maps the lower-cased counter path (without the host name) to its value, for one counter sample.
function ConvertTo-ValueMap {
    param([object]$Sample)
    $map = @{}
    foreach ($item in $Sample.Values) {
        $key = ($item.Path -replace '^\\\\[^\\]+', '').ToLowerInvariant()
        $map[$key] = [double]$item.Value
    }
    return $map
}

# Returns the value of one counter path, or $null when the sample has no such counter.
function Get-Value {
    param(
        [hashtable]$Map,
        [string]$Path
    )
    $key = $Path.ToLowerInvariant()
    if ($Map.ContainsKey($key)) {
        return [double]$Map[$key]
    }
    return $null
}

# Returns the instances of a wildcard counter path ('\Object(*)\Counter'), with their values.
function Get-InstanceValues {
    param(
        [hashtable]$Map,
        [string]$WildcardPath
    )
    $index = $WildcardPath.IndexOf('(*)')
    $prefix = $WildcardPath.Substring(0, $index + 1).ToLowerInvariant()
    $suffix = $WildcardPath.Substring($index + 2).ToLowerInvariant()
    $result = New-Object System.Collections.Generic.List[object]
    foreach ($key in $Map.Keys) {
        if ($key.StartsWith($prefix, [System.StringComparison]::Ordinal) -and $key.EndsWith($suffix, [System.StringComparison]::Ordinal)) {
            $instance = $key.Substring($prefix.Length, $key.Length - $prefix.Length - $suffix.Length)
            $result.Add([pscustomobject]@{ Instance = $instance; Value = [double]$Map[$key] })
        }
    }
    return $result.ToArray()
}

# The comparison key of an interface or adapter name: PDH replaces punctuation and adds "#n" to
# duplicates, so only letters and digits are kept.
function Get-NameKey {
    param([string]$Name)
    $withoutCopy = $Name -replace '#\d+$', ''
    return ([regex]::Replace($withoutCopy, '[^\p{L}\p{N}]', '')).ToLowerInvariant()
}

# Returns the sum of the values of the instances whose names match one of the physical interfaces.
function Get-PhysicalSum {
    param(
        [object[]]$Entries,
        [string[]]$PhysicalKeys
    )
    if ($PhysicalKeys.Count -eq 0) {
        return $null
    }
    $sum = 0.0
    foreach ($entry in $Entries) {
        if ($PhysicalKeys -contains (Get-NameKey -Name $entry.Instance)) {
            $sum += $entry.Value
        }
    }
    return $sum
}

# Returns the sampler's JSON number as a double, or $null.
function Get-Number {
    param($Value)
    if ($null -eq $Value) {
        return $null
    }
    return [double]$Value
}

# Returns, per GPU LUID, the busy share of each engine type: the sum over the instances of that
# engine type. Instance names look like "...luid_0x<high>_0x<low>..._engtype_3D".
function Get-GpuEngineTotals {
    param([hashtable]$Map)
    $totals = @{}
    foreach ($entry in (Get-InstanceValues -Map $Map -WildcardPath $counterPaths.GpuEngine)) {
        if ($entry.Instance -notmatch 'luid_0x([0-9a-f]{8})_0x([0-9a-f]{8})') {
            continue
        }
        $luid = ('{0}_{1}' -f $Matches[1], $Matches[2]).ToUpperInvariant()
        $engine = 'unknown'
        if ($entry.Instance -match 'engtype_(.+)$') {
            $engine = $Matches[1]
        }
        if (-not $totals.ContainsKey($luid)) {
            $totals[$luid] = @{}
        }
        if (-not $totals[$luid].ContainsKey($engine)) {
            $totals[$luid][$engine] = 0.0
        }
        $totals[$luid][$engine] += $entry.Value
    }
    return $totals
}

# Returns, per GPU LUID, the dedicated video memory in use (the sum over the adapter's instances).
function Get-GpuMemoryTotals {
    param([hashtable]$Map)
    $totals = @{}
    foreach ($entry in (Get-InstanceValues -Map $Map -WildcardPath $counterPaths.GpuMemory)) {
        if ($entry.Instance -notmatch 'luid_0x([0-9a-f]{8})_0x([0-9a-f]{8})') {
            continue
        }
        $luid = ('{0}_{1}' -f $Matches[1], $Matches[2]).ToUpperInvariant()
        if (-not $totals.ContainsKey($luid)) {
            $totals[$luid] = 0.0
        }
        $totals[$luid] += $entry.Value
    }
    return $totals
}

# The GPU usage reference of one LUID: the busiest engine type, clamped to 100 as the sampler does.
# An adapter without engine instances is idle (0).
function Get-GpuUsageReference {
    param(
        [hashtable]$Engines,
        [string]$Luid
    )
    if (-not $Engines.ContainsKey($Luid)) {
        return 0.0
    }
    $busiest = 0.0
    foreach ($value in $Engines[$Luid].Values) {
        if ($value -gt $busiest) {
            $busiest = $value
        }
    }
    return [math]::Min(100.0, $busiest)
}

# Returns the reference values of one second: the counter sample of that second and the sampler's
# line for it, expressed in the same units.
function Get-SecondValues {
    param(
        [hashtable]$Map,
        [object]$Row,
        [string[]]$PhysicalKeys,
        [double]$TotalMemory
    )
    $values = @{}
    $values.Second = [int]$Row.t_s

    $values.CpuSampler = Get-Number $Row.cpu_usage_pct
    $values.CpuUtility = Get-Value -Map $Map -Path $counterPaths.CpuUtility
    $values.CpuTime = Get-Value -Map $Map -Path $counterPaths.CpuTime

    $values.MemSampler = Get-Number $Row.mem_used_pct
    $available = Get-Value -Map $Map -Path $counterPaths.MemAvailable
    $values.MemReference = $null
    if ($null -ne $available) {
        $values.MemReference = ($TotalMemory - $available * $MiB) / $TotalMemory * 100.0
    }
    $values.CommitSampler = Get-Number $Row.mem_commit_used_bytes
    $values.CommitReference = Get-Value -Map $Map -Path $counterPaths.MemCommitted

    $values.RxSampler = Get-Number $Row.net_rx_bps
    $values.RxReference = Get-PhysicalSum -Entries (Get-InstanceValues -Map $Map -WildcardPath $counterPaths.NetReceived) -PhysicalKeys $PhysicalKeys
    $values.TxSampler = Get-Number $Row.net_tx_bps
    $values.TxReference = Get-PhysicalSum -Entries (Get-InstanceValues -Map $Map -WildcardPath $counterPaths.NetSent) -PhysicalKeys $PhysicalKeys

    $values.ReadSampler = Get-Number $Row.disk_read_bps
    $values.ReadReference = Get-Value -Map $Map -Path $counterPaths.DiskRead
    $values.WriteSampler = Get-Number $Row.disk_write_bps
    $values.WriteReference = Get-Value -Map $Map -Path $counterPaths.DiskWrite

    $values.OccSampler = Get-Number $Row.disk_occupied_pct
    $free = Get-Value -Map $Map -Path $counterPaths.VolumeFree
    $values.OccReference = $null
    if ($null -ne $free) {
        $values.OccReference = 100.0 - $free
    }

    $engines = Get-GpuEngineTotals -Map $Map
    $memories = Get-GpuMemoryTotals -Map $Map
    foreach ($gpu in @($Row.gpus)) {
        $luid = [string]$gpu.luid
        $values["GpuUsageSampler|$luid"] = Get-Number $gpu.usage_pct
        $values["GpuUsageReference|$luid"] = Get-GpuUsageReference -Engines $engines -Luid $luid
        $values["VramSampler|$luid"] = Get-Number $gpu.vram_pct
        $values["VramReference|$luid"] = $null
        if ($memories.ContainsKey($luid) -and [double]$gpu.vram_total_bytes -gt 0) {
            $values["VramReference|$luid"] = $memories[$luid] / [double]$gpu.vram_total_bytes * 100.0
        }
    }
    return $values
}

# Compares the sampler and the reference over all seconds. Usage is in percentage points; rates are a
# percentage of the reference floored at 4 KiB/s; committed memory is information in MiB.
function Get-ReadingStats {
    param(
        [object[]]$Seconds,
        [string]$SamplerKey,
        [string]$ReferenceKey,
        [string]$Kind
    )
    $differences = New-Object System.Collections.Generic.List[double]
    $sumSampler = 0.0
    $sumReference = 0.0
    $compared = 0
    $within = 0
    foreach ($second in $Seconds) {
        $sampler = $second[$SamplerKey]
        $reference = $second[$ReferenceKey]
        if ($null -eq $sampler -or $null -eq $reference) {
            continue
        }
        $compared++
        $sumSampler += $sampler
        $sumReference += $reference
        if ($Kind -eq 'rate') {
            $difference = [math]::Abs($sampler - $reference) / [math]::Max([math]::Abs($reference), $RateFloor) * 100.0
            $ok = ($difference -le $RateTolerancePercent)
        }
        elseif ($Kind -eq 'bytes') {
            $difference = [math]::Abs($sampler - $reference) / $MiB
            $ok = $true
        }
        else {
            $difference = [math]::Abs($sampler - $reference)
            $ok = ($difference -le $UsageTolerancePoints)
        }
        $differences.Add([double]$difference)
        if ($ok) {
            $within++
        }
    }
    $stats = @{
        Compared      = $compared
        Total         = $Seconds.Count
        Within        = $within
        MeanSampler   = $null
        MeanReference = $null
        MeanDiff      = $null
        MaxDiff       = $null
    }
    if ($compared -gt 0) {
        $stats.MeanSampler = $sumSampler / $compared
        $stats.MeanReference = $sumReference / $compared
        $stats.MeanDiff = ($differences | Measure-Object -Average).Average
        $stats.MaxDiff = ($differences | Measure-Object -Maximum).Maximum
    }
    return $stats
}

# Returns the status of one reading. Information readings are not decided.
function Get-Status {
    param(
        [hashtable]$Stats,
        [string]$Kind,
        [string]$Role
    )
    if ($Kind -eq 'bytes') {
        return 'Info'
    }
    if ($Stats.Compared -eq 0) {
        return 'Fail (no data)'
    }
    $tolerance = $UsageTolerancePoints
    if ($Kind -eq 'rate') {
        $tolerance = $RateTolerancePercent
    }
    $passed = ($Stats.MeanDiff -le $tolerance) -and (($Stats.Within / $Stats.Total) -ge $RequiredShare)
    if ($Role -eq 'info') {
        if ($passed) { return 'Pass (info)' } else { return 'Fail (info)' }
    }
    if ($passed) { return 'Pass' } else { return 'Fail' }
}

# Formats a number with the invariant culture.
function Format-Number {
    param(
        [double]$Value,
        [string]$Format
    )
    return $Value.ToString($Format, $invariant)
}

# Returns the sampler's probe reason for a source as the snake-case reason of the C ABI ("no_sensor").
function Get-ProbeReason {
    param(
        [string]$Source,
        [string]$Probe
    )
    if ($Probe -match ("$Source Err\((\w+)\)")) {
        $reason = $Matches[1] -creplace '([a-z])([A-Z])', '$1_$2'
        return @{ Snake = $reason.ToLowerInvariant(); Raw = $Matches[1] }
    }
    if ($Probe -match ("$Source Ok")) {
        return @{ Snake = 'available'; Raw = 'Ok' }
    }
    return @{ Snake = 'unknown'; Raw = 'not in the probe line' }
}

# ---- Machine and mapping (read before the run, nothing is started) --------------------------------

$computer = Get-CimInstance -ClassName Win32_ComputerSystem
$os = Get-CimInstance -ClassName Win32_OperatingSystem
$processor = Get-CimInstance -ClassName Win32_Processor | Select-Object -First 1
$videoNames = (@(Get-CimInstance -ClassName Win32_VideoController | ForEach-Object { $_.Name }) -join '; ')
$totalMemory = [double]$computer.TotalPhysicalMemory

# Interface LUID (high_low, hexadecimal) to adapter description, for the sampler's physical interfaces.
# Get-NetAdapter has no LUID property, so the LUID comes from ConvertInterfaceIndexToLuid (iphlpapi.dll),
# declared here in memory; nothing is installed.
if ($null -eq ('VitalisAccuracy.Iphlpapi' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

namespace VitalisAccuracy
{
    public static class Iphlpapi
    {
        [DllImport("iphlpapi.dll")]
        public static extern uint ConvertInterfaceIndexToLuid(uint interfaceIndex, out ulong interfaceLuid);
    }
}
'@
}
$adapterByLuid = @{}
foreach ($nic in @(Get-NetAdapter -IncludeHidden)) {
    $luid = [uint64]0
    $status = [VitalisAccuracy.Iphlpapi]::ConvertInterfaceIndexToLuid([uint32]$nic.ifIndex, [ref]$luid)
    if ($status -ne 0) {
        continue
    }
    # The halves come from the bytes: PowerShell's -band on UInt64 values above 2^63 is not reliable.
    $luidBytes = [BitConverter]::GetBytes([uint64]$luid)
    $luidText = ('{0:X8}_{1:X8}' -f [BitConverter]::ToUInt32($luidBytes, 4), [BitConverter]::ToUInt32($luidBytes, 0))
    $adapterByLuid[$luidText] = $nic.InterfaceDescription
}

# ---- Build and run --------------------------------------------------------------------------------

Push-Location -LiteralPath $repoRoot
try {
    & cargo build --release -p vitalis-sensors --example accuracy
    if ($LASTEXITCODE -ne 0) {
        throw "cargo build failed with exit code $LASTEXITCODE."
    }
}
finally {
    Pop-Location
}
if (-not (Test-Path -LiteralPath $exePath)) {
    throw "The example was not built: $exePath"
}

$work = Join-Path ([System.IO.Path]::GetTempPath()) ('vitalis-accuracy-' + [guid]::NewGuid().ToString('N'))
$syncFile = Join-Path $work 'counter-samples.txt'
$readyFile = "$syncFile.ready"
$exampleOut = Join-Path $work 'example.jsonl'
$exampleErr = Join-Path $work 'example.err'
$copySource = Join-Path $work 'load-source.bin'
$copyTarget = Join-Path $work 'load-copy.bin'

$example = $null
$counterJob = $null
$copyJob = $null
$burnJobs = @()
$counterSamples = @()
$counterState = $null
$copyState = $null
$burnStates = @()
$exampleExit = $null
$copiedBytes = 0
$firstSampleMs = $null

try {
    New-Item -ItemType Directory -Path $work | Out-Null

    # 200 MB of random data for the disk load. It is written before the run, so it does not count.
    $buffer = [byte[]]::new([int](200MB))
    (New-Object System.Random).NextBytes($buffer)
    [System.IO.File]::WriteAllBytes($copySource, $buffer)
    $buffer = $null

    # The example sets up (probe, adapters) and then waits for the sync file.
    $example = Start-Process -FilePath $exePath -ArgumentList ('{0} "{1}"' -f $Seconds, $syncFile) -NoNewWindow -PassThru -RedirectStandardOutput $exampleOut -RedirectStandardError $exampleErr
    # Reading the handle keeps the exit code available after WaitForExit (PowerShell 5.1 otherwise returns it empty).
    $null = $example.Handle
    $deadline = (Get-Date).AddSeconds(60)
    while (-not (Test-Path -LiteralPath $readyFile)) {
        if ($example.HasExited) {
            throw "The example exited early with code $($example.ExitCode)."
        }
        if ((Get-Date) -gt $deadline) {
            throw 'The example did not become ready.'
        }
        Start-Sleep -Milliseconds 20
    }

    # The counter job: PDH samples at one-second intervals; each sample is appended to the sync file.
    # Each sample is returned as plain objects (time in Unix milliseconds, and path and value of every
    # counter instance): Receive-Job flattens the Get-Counter objects into strings.
    $counterJob = Start-Job -Name 'vitalis-accuracy-counters' -ScriptBlock {
        param([string[]]$Paths, [int]$Count, [string]$SyncFile)
        Get-Counter -Counter $Paths -SampleInterval 1 -MaxSamples $Count | ForEach-Object {
            $ms = (New-Object System.DateTimeOffset -ArgumentList $_.Timestamp).ToUnixTimeMilliseconds()
            [System.IO.File]::AppendAllText($SyncFile, ("{0}`r`n" -f $ms))
            $values = @($_.CounterSamples | ForEach-Object {
                [pscustomobject]@{ Path = [string]$_.Path; Value = [double]$_.CookedValue }
            })
            [pscustomobject]@{ TimeMs = $ms; Values = $values }
        }
    } -ArgumentList @($counterPathList, ($Seconds + 1), $syncFile)

    # The first sample (the start of the run) is the first line of the sync file.
    $deadline = (Get-Date).AddSeconds(90)
    while ($null -eq $firstSampleMs) {
        if (Test-Path -LiteralPath $syncFile) {
            $text = [System.IO.File]::ReadAllText($syncFile)
            if ($text.Contains("`n")) {
                $firstSampleMs = [long]($text.Split("`n")[0].Trim())
            }
        }
        if ($counterJob.State -eq 'Failed' -or (Get-Date) -gt $deadline) {
            throw "The counter job did not return a first sample (state $($counterJob.State))."
        }
        if ($null -eq $firstSampleMs) {
            Start-Sleep -Milliseconds 20
        }
    }
    $runStart = [System.DateTimeOffset]::FromUnixTimeMilliseconds($firstSampleMs).UtcDateTime

    # Load, scheduled from the first sample. The burn covers the middle 10 seconds of the run.
    $burnFrom = $runStart.AddSeconds([math]::Floor($Seconds / 2) - 5)
    $burnUntil = $burnFrom.AddSeconds(10)
    for ($core = 1; $core -le 2; $core++) {
        $burnJobs += Start-Job -Name "vitalis-accuracy-burn-$core" -ScriptBlock {
            param([DateTime]$From, [DateTime]$Until)
            while ([DateTime]::UtcNow -lt $From) { Start-Sleep -Milliseconds 50 }
            while ([DateTime]::UtcNow -lt $Until) { [void][math]::Sqrt(2.5) }
        } -ArgumentList @($burnFrom, $burnUntil)
    }
    $copyAt = $runStart.AddSeconds(3)
    $copyJob = Start-Job -Name 'vitalis-accuracy-copy' -ScriptBlock {
        param([string]$Source, [string]$Target, [DateTime]$At)
        while ([DateTime]::UtcNow -lt $At) { Start-Sleep -Milliseconds 50 }
        Copy-Item -LiteralPath $Source -Destination $Target
    } -ArgumentList @($copySource, $copyTarget, $copyAt)

    if (-not $example.WaitForExit(($Seconds + 60) * 1000)) {
        throw 'The accuracy example did not finish in time.'
    }
    $exampleExit = $example.ExitCode

    $null = Wait-Job -Job $counterJob -Timeout 60
    $counterState = $counterJob.State
    $counterSamples = @(Receive-Job -Job $counterJob)
    $null = Wait-Job -Job $copyJob -Timeout 60
    $copyState = $copyJob.State
    foreach ($job in $burnJobs) {
        $null = Wait-Job -Job $job -Timeout 60
        $burnStates += $job.State
    }
    if (Test-Path -LiteralPath $copyTarget) {
        $copiedBytes = (Get-Item -LiteralPath $copyTarget).Length
    }

    $exampleLines = @(Get-Content -LiteralPath $exampleOut -Encoding UTF8)
    $exampleMessages = @(Get-Content -LiteralPath $exampleErr -Encoding UTF8)
}
finally {
    foreach ($job in @($counterJob, $copyJob) + @($burnJobs)) {
        if ($null -ne $job) {
            Stop-Job -Job $job -ErrorAction SilentlyContinue
            Remove-Job -Job $job -Force -ErrorAction SilentlyContinue
        }
    }
    if ($null -ne $example -and -not $example.HasExited) {
        $example.Kill()
    }
    if (Test-Path -LiteralPath $work) {
        Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    }
}

# ---- Pairing and statistics ----------------------------------------------------------------------

if ($exampleExit -ne 0) {
    throw "The example exited with code $exampleExit."
}
if ($counterSamples.Count -ne ($Seconds + 1)) {
    throw "Expected $($Seconds + 1) counter samples, got $($counterSamples.Count) (job state $counterState)."
}

$rows = New-Object System.Collections.Generic.List[object]
foreach ($line in $exampleLines) {
    if ($line.Trim().StartsWith('{')) {
        $rows.Add(($line | ConvertFrom-Json))
    }
}
if ($rows.Count -ne $Seconds) {
    throw "Expected $Seconds lines from the example, got $($rows.Count)."
}

# Each example line names the counter sample that closes its second (pdh_ms). Pair them exactly.
$sampleMs = New-Object System.Collections.Generic.List[long]
foreach ($sample in $counterSamples) {
    $sampleMs.Add([long]$sample.TimeMs)
}

$physical = New-Object System.Collections.Generic.List[object]
foreach ($iface in @($rows[0].net_ifaces)) {
    $description = $adapterByLuid[[string]$iface.luid]
    if ($null -eq $description) {
        $description = '(no adapter with this LUID)'
    }
    $physical.Add([pscustomobject]@{ Luid = [string]$iface.luid; Description = $description; Key = (Get-NameKey -Name $description) })
}
$physicalKeys = [string[]]@($physical | ForEach-Object { $_.Key } | Where-Object { $_ -ne '' -and $_ -ne (Get-NameKey -Name '(no adapter with this LUID)') })

$pairs = New-Object System.Collections.Generic.List[hashtable]
$latencies = New-Object System.Collections.Generic.List[double]
$pairedWithoutSample = 0
for ($index = 0; $index -lt $rows.Count; $index++) {
    $row = $rows[$index]
    $sampleIndex = [array]::IndexOf($sampleMs.ToArray(), [long]$row.pdh_ms)
    if ($sampleIndex -lt 1) {
        $pairedWithoutSample++
        continue
    }
    $latencies.Add([double]([long]$row.wall_ms - [long]$row.pdh_ms))
    $pairs.Add((Get-SecondValues -Map (ConvertTo-ValueMap -Sample $counterSamples[$sampleIndex]) -Row $row -PhysicalKeys $physicalKeys -TotalMemory $totalMemory))
}
if ($pairedWithoutSample -gt 0 -or $pairs.Count -ne $Seconds) {
    throw "Pairing failed: $pairedWithoutSample lines have no counter sample; $($pairs.Count) pairs."
}

# GPUs of the sampler, in the order of the first line.
$gpus = @($rows[0].gpus)

# Readings: sampler key, reference key, kind (usage, rate or bytes) and role (reference or info).
$readingDefs = New-Object System.Collections.Generic.List[hashtable]
$readingDefs.Add(@{ Label = 'CPU usage (Task Manager)'; Reference = '% Processor Utility, _Total'; SamplerKey = 'CpuSampler'; ReferenceKey = 'CpuUtility'; Kind = 'usage'; Role = 'reference' })
$readingDefs.Add(@{ Label = 'CPU usage, information'; Reference = '% Processor Time, _Total'; SamplerKey = 'CpuSampler'; ReferenceKey = 'CpuTime'; Kind = 'usage'; Role = 'info' })
$readingDefs.Add(@{ Label = 'Memory in use'; Reference = 'Available MBytes; total from Win32_ComputerSystem'; SamplerKey = 'MemSampler'; ReferenceKey = 'MemReference'; Kind = 'usage'; Role = 'reference' })
$readingDefs.Add(@{ Label = 'Memory committed, information (MiB)'; Reference = 'Committed Bytes'; SamplerKey = 'CommitSampler'; ReferenceKey = 'CommitReference'; Kind = 'bytes'; Role = 'info' })
$readingDefs.Add(@{ Label = 'Network received, physical interfaces'; Reference = 'Bytes Received/sec, matched instances'; SamplerKey = 'RxSampler'; ReferenceKey = 'RxReference'; Kind = 'rate'; Role = 'reference' })
$readingDefs.Add(@{ Label = 'Network sent, physical interfaces'; Reference = 'Bytes Sent/sec, matched instances'; SamplerKey = 'TxSampler'; ReferenceKey = 'TxReference'; Kind = 'rate'; Role = 'reference' })
$readingDefs.Add(@{ Label = 'Disk read, all physical disks'; Reference = 'PhysicalDisk(_Total) Disk Read Bytes/sec'; SamplerKey = 'ReadSampler'; ReferenceKey = 'ReadReference'; Kind = 'rate'; Role = 'reference' })
$readingDefs.Add(@{ Label = 'Disk write, all physical disks'; Reference = 'PhysicalDisk(_Total) Disk Write Bytes/sec'; SamplerKey = 'WriteSampler'; ReferenceKey = 'WriteReference'; Kind = 'rate'; Role = 'reference' })
$readingDefs.Add(@{ Label = 'System volume occupied'; Reference = "LogicalDisk($env:SystemDrive) % Free Space, 100 minus"; SamplerKey = 'OccSampler'; ReferenceKey = 'OccReference'; Kind = 'usage'; Role = 'reference' })
foreach ($gpu in $gpus) {
    $luid = [string]$gpu.luid
    $readingDefs.Add(@{ Label = "GPU usage: $($gpu.name)"; Reference = 'GPU Engine Utilization Percentage, busiest engine type'; SamplerKey = "GpuUsageSampler|$luid"; ReferenceKey = "GpuUsageReference|$luid"; Kind = 'usage'; Role = 'reference' })
    $readingDefs.Add(@{ Label = "GPU video memory: $($gpu.name)"; Reference = 'GPU Adapter Memory Dedicated Usage, share of capacity'; SamplerKey = "VramSampler|$luid"; ReferenceKey = "VramReference|$luid"; Kind = 'usage'; Role = 'reference' })
}

$resultRows = New-Object System.Collections.Generic.List[object]
$passCount = 0
$failCount = 0
$infoCount = 0
foreach ($def in $readingDefs) {
    $stats = Get-ReadingStats -Seconds $pairs.ToArray() -SamplerKey $def.SamplerKey -ReferenceKey $def.ReferenceKey -Kind $def.Kind
    $status = Get-Status -Stats $stats -Kind $def.Kind -Role $def.Role
    if ($status -like 'Pass*') { $passCount++ } elseif ($status -like 'Fail*') { $failCount++ } else { $infoCount++ }
    switch ($def.Kind) {
        'rate' {
            $unit = ' B/s'
            $meanSampler = if ($null -ne $stats.MeanSampler) { (Format-Number $stats.MeanSampler 'N0') + $unit } else { '-' }
            $meanReference = if ($null -ne $stats.MeanReference) { (Format-Number $stats.MeanReference 'N0') + $unit } else { '-' }
            $meanDiff = if ($null -ne $stats.MeanDiff) { (Format-Number $stats.MeanDiff 'F2') + ' %' } else { '-' }
            $maxDiff = if ($null -ne $stats.MaxDiff) { (Format-Number $stats.MaxDiff 'F2') + ' %' } else { '-' }
        }
        'bytes' {
            $meanSampler = if ($null -ne $stats.MeanSampler) { (Format-Number ($stats.MeanSampler / $MiB) 'N0') + ' MiB' } else { '-' }
            $meanReference = if ($null -ne $stats.MeanReference) { (Format-Number ($stats.MeanReference / $MiB) 'N0') + ' MiB' } else { '-' }
            $meanDiff = if ($null -ne $stats.MeanDiff) { (Format-Number $stats.MeanDiff 'F1') + ' MiB' } else { '-' }
            $maxDiff = if ($null -ne $stats.MaxDiff) { (Format-Number $stats.MaxDiff 'F1') + ' MiB' } else { '-' }
        }
        default {
            $meanSampler = if ($null -ne $stats.MeanSampler) { (Format-Number $stats.MeanSampler 'F1') + ' %' } else { '-' }
            $meanReference = if ($null -ne $stats.MeanReference) { (Format-Number $stats.MeanReference 'F1') + ' %' } else { '-' }
            $meanDiff = if ($null -ne $stats.MeanDiff) { (Format-Number $stats.MeanDiff 'F2') + ' pp' } else { '-' }
            $maxDiff = if ($null -ne $stats.MaxDiff) { (Format-Number $stats.MaxDiff 'F2') + ' pp' } else { '-' }
        }
    }
    $resultRows.Add([pscustomobject]@{
        Reading = $def.Label
        Reference = $def.Reference
        MeanSampler = $meanSampler
        MeanReference = $meanReference
        MeanDiff = $meanDiff
        MaxDiff = $maxDiff
        Within = "$($stats.Within)/$($stats.Total)"
        Status = $status
    })
}

# Thermal and battery: the sampler's reasons, from the probe line on stderr.
$probeLine = ''
foreach ($message in $exampleMessages) {
    if ($message.StartsWith('probe:')) { $probeLine = $message }
}
$thermal = Get-ProbeReason -Source 'thermal' -Probe $probeLine
$battery = Get-ProbeReason -Source 'battery' -Probe $probeLine

# ---- Output ----------------------------------------------------------------------------------------

$latencyMean = ($latencies | Measure-Object -Average).Average
$latencyMax = ($latencies | ForEach-Object { [math]::Abs($_) } | Measure-Object -Maximum).Maximum

Write-Output '## Accuracy check (SC-007)'
Write-Output ''
Write-Output ("Date: {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm' ))
Write-Output ("Computer: {0}; OS: {1} (build {2}); CPU: {3}, {4} logical processors; RAM: {5:N1} GiB" -f $env:COMPUTERNAME, $os.Caption, $os.BuildNumber, ([string]$processor.Name).Trim(), [Environment]::ProcessorCount, ($totalMemory / 1GB))
Write-Output ("GPUs (Win32_VideoController): {0}" -f $videoNames)
Write-Output ("Run: {0} s; pairs: {1}; the example's sample came {2:N1} ms (mean) and {3:N1} ms (max) after the counter sample." -f $Seconds, $pairs.Count, $latencyMean, $latencyMax)
Write-Output ("Load: CPU burn on 2 logical processors from second {0} to {1}; copy of {2:N0} bytes started at second 3 (job state {3})." -f ([math]::Floor($Seconds / 2) - 5), ([math]::Floor($Seconds / 2) + 5), $copiedBytes, $copyState)
Write-Output ''
foreach ($gpu in $gpus) {
    Write-Output ("Sampler GPU slot {0}: {1}, LUID {2}" -f $gpu.slot, $gpu.name, $gpu.luid)
}
foreach ($iface in $physical) {
    $matched = @()
    foreach ($instance in (Get-InstanceValues -Map (ConvertTo-ValueMap -Sample $counterSamples[1]) -WildcardPath $counterPaths.NetReceived)) {
        if ($iface.Key -eq (Get-NameKey -Name $instance.Instance)) { $matched += $instance.Instance }
    }
    Write-Output ("Sampler physical interface: LUID {0}, adapter '{1}', counter instance(s) '{2}'" -f $iface.Luid, $iface.Description, ($matched -join "', '"))
}
Write-Output ("Thermal: not compared; sampler reason {0} ({1}). Battery: not compared; sampler reason {2} ({3})." -f $thermal.Raw, $thermal.Snake, $battery.Raw, $battery.Snake)
Write-Output ''
Write-Output '| Reading | Reference (performance counter) | Mean sampler | Mean reference | Mean difference | Max difference | Seconds within tolerance | Status |'
Write-Output '|---|---|---|---|---|---|---|---|'
foreach ($r in $resultRows) {
    Write-Output ("| {0} | {1} | {2} | {3} | {4} | {5} | {6} | {7} |" -f $r.Reading, $r.Reference, $r.MeanSampler, $r.MeanReference, $r.MeanDiff, $r.MaxDiff, $r.Within, $r.Status)
}
Write-Output ("| Thermal (hottest zone) | not compared | - | - | - | - | - | Not applicable: {0} |" -f $thermal.Snake)
Write-Output ("| Battery | not compared | - | - | - | - | - | Not applicable: {0} |" -f $battery.Snake)
Write-Output ''
Write-Output ("Summary: {0} pass, {1} fail, {2} information." -f $passCount, $failCount, $infoCount)
Write-Output ''
Write-Output '| t (s) | CPU sampler % | CPU utility % | Memory used sampler % | Memory used ref % | Disk write sampler B/s | Disk write ref B/s | Net rx sampler B/s | Net rx ref B/s |'
Write-Output '|---|---|---|---|---|---|---|---|---|'
foreach ($second in $pairs) {
    Write-Output ("| {0} | {1} | {2} | {3} | {4} | {5} | {6} | {7} | {8} |" -f $second.Second,
        (Format-Number ([double]$second.CpuSampler) 'F1'), (Format-Number ([double]$second.CpuUtility) 'F1'),
        (Format-Number ([double]$second.MemSampler) 'F2'), (Format-Number ([double]$second.MemReference) 'F2'),
        (Format-Number ([double]$second.WriteSampler) 'N0'), (Format-Number ([double]$second.WriteReference) 'N0'),
        (Format-Number ([double]$second.RxSampler) 'N0'), (Format-Number ([double]$second.RxReference) 'N0'))
}

if ($failCount -gt 0) {
    exit 1
}
exit 0
