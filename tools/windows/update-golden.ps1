<#
.SYNOPSIS
Writes the golden PNGs of the tray renderer tests (native\windows\Tests\golden) and lists what changed.

.DESCRIPTION
Builds the Tests project (and Platform through its reference) of native\windows\Vitalis.sln into its own
build root, native\windows\build-golden, then runs tests.exe --update-golden. That run renders every tray renderer
case at each size and writes <case>_<size>.png instead of comparing. The script prints the golden files
that were created, changed or removed. Look at the PNGs before committing a changed golden.

Run with Windows PowerShell 5.1:
  powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\update-golden.ps1

.PARAMETER Help
Print the usage and exit 0.
#>
[CmdletBinding()]
param(
    [switch]$Help,

    # Collects unknown arguments so they can be reported with the usage text, exit code 2.
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$UnknownArguments = @()
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Get-UsageText {
    return @'
Usage: powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\update-golden.ps1 [-Help]

Rebuilds the Tests project (through native\windows\Vitalis.sln) in native\windows\build-golden and writes the tray renderer golden PNGs
(native\windows\Tests\golden\<case>_<size>.png) with tests.exe --update-golden.
Prints the golden files that were created, changed or removed.

Options:
  -Help  Print this usage and exit.
'@
}

function Fail {
    param([string]$Message)
    [Console]::Error.WriteLine("update-golden: ${Message}")
    exit 1
}

if ($Help) {
    [Console]::Out.WriteLine((Get-UsageText))
    exit 0
}

if ($UnknownArguments.Count -gt 0) {
    [Console]::Error.WriteLine("update-golden: Unknown argument: $($UnknownArguments -join ' ')")
    [Console]::Error.WriteLine((Get-UsageText))
    exit 2
}

# This script lives in tools\windows, so the repository root is two levels up.
$repoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$windowsRoot = Join-Path $repoRoot 'native\windows'
$solution = Join-Path $windowsRoot 'Vitalis.sln'
$goldenDir = Join-Path $windowsRoot 'Tests\golden'
# Own build root, so the golden build never mixes with the normal build output.
$buildRoot = Join-Path $windowsRoot 'build-golden'
if (-not (Test-Path -LiteralPath $solution -PathType Leaf)) { Fail "Solution is missing: ${solution}." }

$msbuild = 'C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe'
if (-not (Test-Path -LiteralPath $msbuild -PathType Leaf)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere -PathType Leaf) {
        $found = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
        if ($found) { $msbuild = [string]$found }
    }
}
if (-not (Test-Path -LiteralPath $msbuild -PathType Leaf)) { Fail 'MSBuild.exe not found. Install Visual Studio 2022 with the C++ workload.' }

# Built through the solution: the Tests project's build steps use $(SolutionDir).
$msbuildArgs = @($solution, '/t:Tests', '/p:Configuration=Release', '/p:Platform=x64', '/m', '/v:minimal', "/p:VitalisBuildRoot=$buildRoot\")
Write-Host ('> MSBuild ' + ($msbuildArgs -join ' '))
& $msbuild @msbuildArgs
if ($LASTEXITCODE -ne 0) { Fail "build failed with exit code ${LASTEXITCODE}." }

$testsExe = Join-Path $buildRoot 'Release\x64\tests.exe'
if (-not (Test-Path -LiteralPath $testsExe -PathType Leaf)) { Fail "tests.exe is missing after the build: ${testsExe}." }

if (-not (Test-Path -LiteralPath $goldenDir -PathType Container)) {
    New-Item -ItemType Directory -Path $goldenDir | Out-Null
}

# SHA-256 of every golden PNG, by file name, so the run can report what it changed.
function Get-GoldenHashes {
    $hashes = @{}
    foreach ($file in Get-ChildItem -LiteralPath $goldenDir -Filter '*.png' -File) {
        $hashes[$file.Name] = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
    }
    return $hashes
}

$before = Get-GoldenHashes

Write-Host '> tests.exe --update-golden'
& $testsExe '--update-golden'
if ($LASTEXITCODE -ne 0) { Fail "tests.exe --update-golden failed with exit code ${LASTEXITCODE}; the golden files are not trustworthy." }

$after = Get-GoldenHashes
$changed = @()
foreach ($name in ($after.Keys | Sort-Object)) {
    if (-not $before.ContainsKey($name)) {
        $changed += "new      $name"
    }
    elseif ($before[$name] -ne $after[$name]) {
        $changed += "changed  $name"
    }
}
foreach ($name in ($before.Keys | Sort-Object)) {
    if (-not $after.ContainsKey($name)) { $changed += "removed  $name" }
}

if ($changed.Count -eq 0) {
    Write-Host "No golden file changed ($($after.Count) files in $goldenDir)."
}
else {
    Write-Host 'Changed golden files:'
    foreach ($line in $changed) { Write-Host "  $line" }
    Write-Host "$($after.Count) golden files in $goldenDir."
}
exit 0
