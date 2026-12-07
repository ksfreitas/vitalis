<#
.SYNOPSIS
Builds Vitalis.sln targets with MSBuild while holding a machine-wide build lock.

.DESCRIPTION
The C++/WinRT "Generated Files" folder of VitalisSettings sits inside the project folder and is shared by every build of
that project, so two MSBuild runs of VitalisSettings at the same time break each other. This script holds the named
mutex Global\vitalis-settings-build for the whole MSBuild run, so builds started by different agents or sessions queue
up. It waits at most 20 minutes for the lock.

The MSBuild call follows scripts\build-windows.ps1: /restore, x64, quoted targets, /p:VitalisBuildRoot and
/p:SolutionDir. The script deletes nothing. It returns the exit code of MSBuild.

Run with Windows PowerShell 5.1:
  powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\build-settings-locked.ps1 -BuildRoot <dir>

.PARAMETER BuildRoot
MSBuild output root, passed as /p:VitalisBuildRoot without a trailing backslash. Relative paths resolve from the
repository root. Use a private folder so the default output stays untouched.

.PARAMETER Targets
Solution project names for /t:, separated by semicolons. Default: Platform;VitalisSettings;Tests.

.PARAMETER Configuration
Release or Debug. Default: Release, as in scripts\build-windows.ps1.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\build-settings-locked.ps1 -BuildRoot native\windows\build-locktest -Targets 'Platform;VitalisSettings;Tests' -Configuration Debug
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string]$BuildRoot,

    [ValidatePattern('^[A-Za-z_][A-Za-z0-9_.]*(;[A-Za-z_][A-Za-z0-9_.]*)*$')]
    [string]$Targets = 'Platform;VitalisSettings;Tests',

    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$lockName = 'Global\vitalis-settings-build'
$lockTimeoutMs = 20 * 60 * 1000
# The Community edition path is tried first. When it is missing, vswhere finds the MSBuild of another edition
# (Professional, Enterprise or Build Tools), as update-golden.ps1 does.
$msbuild = 'C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe'
if (-not (Test-Path -LiteralPath $msbuild -PathType Leaf)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere -PathType Leaf) {
        $found = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
        if ($found) { $msbuild = [string]$found }
    }
}

function Fail {
    param([string]$Message)
    [Console]::Error.WriteLine("build-settings-locked: ${Message}")
    exit 1
}

# True when the exception, or one of its inner exceptions, is AbandonedMutexException. PowerShell wraps the exceptions
# thrown by .NET method calls, so the type is looked up through the inner exceptions.
function Test-AbandonedMutex {
    param($ErrorRecord)
    $exception = $ErrorRecord.Exception
    while ($null -ne $exception) {
        if ($exception -is [System.Threading.AbandonedMutexException]) { return $true }
        $exception = $exception.InnerException
    }
    return $false
}

# Takes the lock and returns $true, or returns $false when the wait times out. An abandoned mutex (the previous owner
# exited without releasing it) is acquired by the wait, so it counts as acquired.
function Enter-BuildLock {
    param([System.Threading.Mutex]$Mutex, [int]$TimeoutMs)
    $owned = $false
    try {
        $owned = $Mutex.WaitOne(0)
    }
    catch {
        if (-not (Test-AbandonedMutex $_)) { throw }
        return $true
    }
    if ($owned) { return $true }
    Write-Host 'waiting for the settings build lock'
    try {
        return $Mutex.WaitOne($TimeoutMs)
    }
    catch {
        if (-not (Test-AbandonedMutex $_)) { throw }
        return $true
    }
}

if ([System.Environment]::OSVersion.Platform -ne [System.PlatformID]::Win32NT) { Fail 'This build requires Windows.' }

$repoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$solution = Join-Path $repoRoot 'native\windows\Vitalis.sln'
if (-not (Test-Path -LiteralPath $solution -PathType Leaf)) { Fail "Solution not found: ${solution}." }
if (-not (Test-Path -LiteralPath $msbuild -PathType Leaf)) { Fail "MSBuild not found: ${msbuild}." }

# Build root. Directory.Build.props adds the trailing backslash itself, so it is left off here.
$buildRootFull = $BuildRoot
if (-not [System.IO.Path]::IsPathRooted($buildRootFull)) { $buildRootFull = Join-Path $repoRoot $BuildRoot }
$buildRootFull = [System.IO.Path]::GetFullPath($buildRootFull).TrimEnd('\')
if ($buildRootFull -match '^[A-Za-z]:$') { Fail 'BuildRoot must not be a drive root.' }

# Solution directory with the trailing backslash that $(SolutionDir) expects. A trailing backslash before a closing quote
# breaks the MSBuild command line, so a repository path with spaces is refused here.
$solutionDir = [System.IO.Path]::GetFullPath((Join-Path $repoRoot 'native\windows')).TrimEnd('\') + '\'
if ($solutionDir -match '\s') { Fail "The repository path must not contain spaces: ${solutionDir}" }

$mutex = New-Object System.Threading.Mutex -ArgumentList @($false, $lockName)
$acquired = $false
$msbuildExitCode = 1
try {
    $acquired = Enter-BuildLock -Mutex $mutex -TimeoutMs $lockTimeoutMs
    if (-not $acquired) {
        [Console]::Error.WriteLine('build-settings-locked: timed out after 20 minutes waiting for the settings build lock.')
    }
    else {
        Write-Host 'build lock acquired'
        $buildArgs = @(
            $solution,
            '/restore',
            '/nologo',
            '/nr:false',
            '/v:minimal',
            "/t:${Targets}",
            '/p:Platform=x64',
            "/p:Configuration=${Configuration}",
            "/p:VitalisBuildRoot=${buildRootFull}",
            "/p:SolutionDir=${solutionDir}"
        )
        Write-Host "> msbuild Vitalis.sln /restore /t:${Targets} /p:Platform=x64 /p:Configuration=${Configuration} /p:VitalisBuildRoot=${buildRootFull}"
        & $msbuild @buildArgs
        $msbuildExitCode = $LASTEXITCODE
    }
}
finally {
    if ($acquired) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}

if ($msbuildExitCode -ne 0) { [Console]::Error.WriteLine("build-settings-locked: msbuild exit code ${msbuildExitCode}.") }
exit $msbuildExitCode
