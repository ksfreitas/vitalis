<#
.SYNOPSIS
Builds the Rust core static library (vitalis_core.lib) that the Windows shells link.

.DESCRIPTION
Runs cargo build for the vitalis-core crate on the MSVC host toolchain and checks that
target\release\vitalis_core.lib (Release) or target\debug\vitalis_core.lib (Debug) exists.
native\windows\Vitalis\Vitalis.vcxproj and native\windows\Tests\Tests.vcxproj call it as a
PreBuildEvent. Cargo skips the compile when nothing changed, so repeated builds stay fast.

Run with Windows PowerShell 5.1:
  powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\build-rust.ps1 -Configuration Release

.PARAMETER Configuration
Release (default, cargo --release) or Debug (cargo without --release).

.PARAMETER Help
Print the usage and exit 0.
#>
[CmdletBinding()]
param(
    [string]$Configuration = 'Release',

    [switch]$Help,

    # Collects unknown arguments so they can be reported with the usage text, exit code 2.
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$UnknownArguments = @()
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# The library is built for the host toolchain, so its path is target\<profile>\vitalis_core.lib
# and the MSBuild projects can find it. A different host would put the output somewhere else.
$expectedHostTriple = 'x86_64-pc-windows-msvc'

function Get-UsageText {
    return @'
Usage: powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\build-rust.ps1 [-Configuration Release|Debug] [-Help]

Builds the vitalis-core static library (vitalis_core.lib) on the x86_64-pc-windows-msvc host toolchain.
Release runs cargo build --release and writes target\release; Debug writes target\debug.

Options:
  -Configuration Release|Debug  Build configuration (default Release).
  -Help                         Print this usage and exit.
'@
}

function Fail {
    param([string]$Message)
    [Console]::Error.WriteLine("build-rust: ${Message}")
    exit 1
}

if ($Help) {
    [Console]::Out.WriteLine((Get-UsageText))
    exit 0
}

if ($UnknownArguments.Count -gt 0) {
    [Console]::Error.WriteLine("build-rust: Unknown argument: $($UnknownArguments -join ' ')")
    [Console]::Error.WriteLine((Get-UsageText))
    exit 2
}

# Configuration is checked by hand so a bad value gets the usage text and exit code 2.
if ($Configuration -ieq 'Release') {
    $Configuration = 'Release'
    $profileDir = 'release'
    $cargoProfileArgs = @('--release')
}
elseif ($Configuration -ieq 'Debug') {
    $Configuration = 'Debug'
    $profileDir = 'debug'
    $cargoProfileArgs = @()
}
else {
    [Console]::Error.WriteLine("build-rust: -Configuration must be Release or Debug, not '${Configuration}'.")
    [Console]::Error.WriteLine((Get-UsageText))
    exit 2
}

# This script lives in tools\windows, so the repository root is two levels up.
$repoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$manifest = Join-Path $repoRoot 'Cargo.toml'
if (-not (Test-Path -LiteralPath $manifest -PathType Leaf)) { Fail "Workspace manifest is missing: ${manifest}." }

# rustup adds cargo to the user PATH, but a session opened before that install does not see it.
$cargoBin = Join-Path $env:USERPROFILE '.cargo\bin'
if ((-not (Get-Command cargo -ErrorAction SilentlyContinue)) -and (Test-Path -LiteralPath (Join-Path $cargoBin 'cargo.exe') -PathType Leaf)) {
    $env:Path = "${cargoBin};${env:Path}"
}
foreach ($tool in @('cargo', 'rustc')) {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        Fail "Missing ${tool}. Install Rust with rustup (stable, $expectedHostTriple) and make sure %USERPROFILE%\.cargo\bin is on PATH."
    }
}

$rustcVerbose = @(& rustc -vV)
if ($LASTEXITCODE -ne 0) { Fail "rustc -vV failed with exit code ${LASTEXITCODE}." }
$hostLine = $rustcVerbose | Where-Object { $_ -like 'host:*' } | Select-Object -First 1
$hostTriple = ''
if ($hostLine) { $hostTriple = ([string]$hostLine -replace '^host:\s*', '').Trim() }
if ($hostTriple -ne $expectedHostTriple) {
    Fail "The default Rust host is '${hostTriple}', but this build needs ${expectedHostTriple}. Run: rustup default stable-${expectedHostTriple}"
}

# --locked keeps Cargo.lock as committed; cargo updates the lock only in an explicit change.
$cargoArgs = @('build', '-p', 'vitalis-core', '--manifest-path', $manifest, '--locked') + $cargoProfileArgs
Write-Host ('> cargo ' + ($cargoArgs -join ' '))
& cargo @cargoArgs
if ($LASTEXITCODE -ne 0) { Fail "cargo build failed with exit code ${LASTEXITCODE}." }

$libPath = Join-Path $repoRoot "target\${profileDir}\vitalis_core.lib"
if (-not (Test-Path -LiteralPath $libPath -PathType Leaf)) {
    Fail "cargo finished but the library is missing: ${libPath}. Check that vitalis-core builds as a staticlib."
}
Write-Host "vitalis_core.lib (${Configuration}): ${libPath}"
exit 0
