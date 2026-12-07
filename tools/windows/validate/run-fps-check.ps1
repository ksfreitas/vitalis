<#
.SYNOPSIS
Live check of the frame-rate reading against an animated test window, without touching the running Vitalis.

.DESCRIPTION
  1. Starts fps-test-window.ps1 as a hidden powershell.exe -STA child: a 220 by 120 WPF window with a rotating
     square, not activated, open for -WindowSeconds. The script waits until the window reports its first
     rendered frame.
  2. Runs fps_probe.exe for -ProbeSeconds with --pid set to that child, --histogram and a session name of its
     own. The probe prints the sampler reading each second, the events by provider and event ID, and the
     events per second of the child.
  3. Checks that the probe's sessions are gone.

The session name is never Vitalis-FPS. A session with that name may belong to the owner's running Vitalis, and
starting a session with the same name stops it. The probe refuses to run when a session with its name is
listed. The script stops only the child process that it started.

If LogonUI.exe runs (the session is locked or on the sign-in screen), the window does not render: the script
skips the run and says so.

Build the probe first unless -SkipBuild is given.

With -SameImage the probe also gets --same-image. It lists the processes that share the test window's image
(powershell.exe) and prints the per-second maximum of their DxgKrnl Present_Info events, which is the reading
the sampler gives for an app: the busiest process of its set, not the sum. The script prints a verdict for that
reading, and the exit code follows it. The verdict for the test window alone is printed too.

.PARAMETER ProbeSeconds
Seconds the sampler and the histogram run (1 to 60).

.PARAMETER WindowSeconds
Seconds that the test window stays open after it is shown (4 to 120).

.PARAMETER SessionName
Name of the sampler's session. Default: Vitalis-FPS-check-<8 random characters>.

.PARAMETER Keywords
Hexadecimal keyword mask of the histogram session. Default: 08000000, the Present keyword that the sampler
enables, so the histogram sees what the sampler sees.

.PARAMETER SameImage
Also reads the max-of-set reading: passes --same-image to the probe and prints a verdict for the busiest
process that shares the test window's image. Under this switch the exit code follows that verdict. Without it
the script behaves as before.

.PARAMETER SkipBuild
Runs the probe that is already built.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\validate\run-fps-check.ps1
#>
#Requires -Version 5.1
[CmdletBinding()]
param(
    [ValidateRange(1, 60)]
    [int]$ProbeSeconds = 8,

    [ValidateRange(4, 120)]
    [int]$WindowSeconds = 12,

    [string]$SessionName = ('Vitalis-FPS-check-' + [guid]::NewGuid().ToString('N').Substring(0, 8)),

    [string]$Keywords = '08000000',

    [switch]$SameImage,

    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$repo = Resolve-Path (Join-Path $PSScriptRoot '..\..\..')
$windowScript = Join-Path $PSScriptRoot 'fps-test-window.ps1'
$probe = Join-Path $repo 'target\release\examples\fps_probe.exe'
$histogramName = "$SessionName-hist"

if ($SessionName -eq 'Vitalis-FPS' -or $SessionName -notmatch '^[A-Za-z0-9._-]{1,100}$') {
    throw "SessionName '$SessionName' is not allowed: use a short name that is not Vitalis-FPS."
}

function Get-ListedSessions {
    # The first column of `logman query -ets` is the session name.
    $listed = @()
    foreach ($line in (logman query -ets)) {
        $first = ($line -split '\s+' | Where-Object { $_ -ne '' } | Select-Object -First 1)
        if ($first) { $listed += $first }
    }
    return $listed
}

Write-Output "Vitalis processes (not touched): $((Get-Process -Name Vitalis, VitalisSettings -ErrorAction SilentlyContinue | ForEach-Object { "$($_.ProcessName) $($_.Id)" }) -join ', ')"

if (Get-Process -Name LogonUI -ErrorAction SilentlyContinue) {
    Write-Output 'SKIPPED: LogonUI.exe is running, so the session is locked or on the sign-in screen. The test window would not render.'
    exit 2
}

$listed = Get-ListedSessions
foreach ($name in @($SessionName, $histogramName)) {
    if ($listed -contains $name) {
        throw "A session named $name is already listed by logman; choose another -SessionName."
    }
}

if (-not $SkipBuild) {
    Push-Location $repo
    try {
        cargo build -p vitalis-sensors --example fps_probe --release --locked
        if ($LASTEXITCODE -ne 0) { throw "cargo build failed with exit code $LASTEXITCODE" }
    }
    finally {
        Pop-Location
    }
}
if (-not (Test-Path -LiteralPath $probe)) { throw "The probe is not built: $probe" }

$readyFile = Join-Path ([IO.Path]::GetTempPath()) ("vitalis-fps-ready-" + [guid]::NewGuid().ToString('N') + '.txt')
$child = Start-Process -FilePath 'powershell.exe' -ArgumentList @(
    '-NoProfile', '-NoLogo', '-ExecutionPolicy', 'Bypass', '-STA',
    '-File', ('"' + $windowScript + '"'),
    '-Seconds', $WindowSeconds,
    '-ReadyFile', ('"' + $readyFile + '"')
) -WindowStyle Hidden -PassThru

try {
    $deadline = (Get-Date).AddSeconds(10)
    while (-not (Test-Path -LiteralPath $readyFile) -and -not $child.HasExited -and (Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 200
    }
    if (-not (Test-Path -LiteralPath $readyFile)) {
        throw 'The test window did not render within 10 s. The desktop may be locked or the display off, so the run is invalid.'
    }
    Write-Output "Test window rendered: child pid $($child.Id). Window open for $WindowSeconds s."

    $probeArgs = @(
        '--seconds', $ProbeSeconds,
        '--pid', $child.Id,
        '--session-name', $SessionName,
        '--histogram',
        '--keywords', $Keywords
    )
    if ($SameImage) { $probeArgs += '--same-image' }
    Write-Output "Running: fps_probe $($probeArgs -join ' ')"
    $output = & $probe @probeArgs
    $probeCode = $LASTEXITCODE
    $probeExit = $probeCode
    $output | ForEach-Object { Write-Output $_ }
    Write-Output "fps_probe exit code: $probeCode"

    # Verdict: the test window presents about once per refresh, so its DxgKrnl Present_Info (0x00b8) events
    # must reach at least 30 per second on average. Below that the frames were not counted.
    $row = $output | Where-Object { $_ -match '^DxgKrnl\s+0x00b8\s+\d+\s+\d+' } | Select-Object -First 1
    if ($row -and $row -match '^DxgKrnl\s+0x00b8\s+(\d+)\s+(\d+)') {
        $targetEvents = [int]$Matches[2]
        $perSecond = [math]::Round($targetEvents / $ProbeSeconds, 1)
        if ($perSecond -ge 30) {
            Write-Output "VERDICT: PASS. The test window's Present_Info events: $targetEvents in $ProbeSeconds s ($perSecond per second)."
        }
        else {
            Write-Output "VERDICT: FAIL. The test window's Present_Info events: $targetEvents in $ProbeSeconds s ($perSecond per second, expected 30 or more)."
            $probeCode = 1
        }
    }
    else {
        Write-Output 'VERDICT: FAIL. No Present_Info (0x00b8) events of the test window were seen.'
        $probeCode = 1
    }

    if ($SameImage) {
        # Verdict for the max-of-set reading: per second, the busiest process that shares the test window's image.
        # Its average must reach the same 30 per second. Under -SameImage this verdict sets the exit code.
        $sameImagePass = $false
        $setLine = $output | Where-Object { $_ -match '^same-image maximum of DxgKrnl 0x00b8 per second, over \d+ processes: ' } | Select-Object -First 1
        if ($setLine -and $setLine -match '^same-image maximum of DxgKrnl 0x00b8 per second, over (\d+) processes: (.*)$') {
            $setProcesses = [int]$Matches[1]
            $setPerSecond = @($Matches[2].Trim() -split '\s+' | Where-Object { $_ -ne '' } | ForEach-Object { [double]$_ })
            $setAverage = 0
            $setPeak = 0
            if ($setPerSecond.Count -gt 0) {
                $setAverage = [math]::Round(($setPerSecond | Measure-Object -Average).Average, 1)
                $setPeak = ($setPerSecond | Measure-Object -Maximum).Maximum
            }
            if ($setAverage -ge 30) {
                $sameImagePass = $true
                Write-Output "VERDICT (same image): PASS. The busiest of $setProcesses processes that share the test window image presents $setAverage per second on average over $($setPerSecond.Count) s (peak $setPeak)."
            }
            else {
                Write-Output "VERDICT (same image): FAIL. The busiest of $setProcesses processes that share the test window image presents $setAverage per second on average over $($setPerSecond.Count) s (peak $setPeak, expected 30 or more)."
            }
        }
        else {
            Write-Output 'VERDICT (same image): FAIL. No same-image maximum line was printed, so the set of processes was not read.'
        }
        # The exit code follows this verdict, and a probe run that did not exit with 0 fails it.
        $probeCode = if ($sameImagePass -and $probeExit -eq 0) { 0 } else { 1 }
    }
}
finally {
    if (-not $child.WaitForExit(15000)) {
        Stop-Process -Id $child.Id -Force -ErrorAction SilentlyContinue
        Write-Output 'The test window child did not close on time and was stopped.'
    }
    Remove-Item -LiteralPath $readyFile -ErrorAction SilentlyContinue
}

$listed = Get-ListedSessions
foreach ($name in @($SessionName, $histogramName)) {
    Write-Output "session ${name} listed after the run: $($listed -contains $name)"
}
exit $probeCode
