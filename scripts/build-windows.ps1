<#
.SYNOPSIS
Checks the Windows toolchain, builds the Vitalis native shells, packages the app folder and the release zip, and runs the native tests.

.DESCRIPTION
Builds native\windows\Vitalis.sln for x64 (projects Vitalis, VitalisSettings and Tests) with MSBuild, then packages the
app folder and the release zip with packaging\windows\build-app.ps1, then runs tests.exe from the build output. Each
native project runs tools\windows\build-rust.ps1 in its BuildRustCore target, so cargo builds the vitalis-core static
library inside the MSBuild run. This script does not call cargo itself. After the first call, the later calls in the
same run find nothing to compile.

Output, for the build root (native\windows\build by default, or -VitalisBuildRoot):
  <root>\<Configuration>\x64\Vitalis.exe
  <root>\<Configuration>\x64\VitalisSettings.exe
  <root>\<Configuration>\x64\tests.exe
  target\<release|debug>\vitalis_core.lib

Run with Windows PowerShell 5.1:
  powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1

Package, under dist at the repository root, written by packaging\windows\build-app.ps1:
  dist\Vitalis\                               app folder
  dist\Vitalis-<version>-win-x64.zip          release zip, not written with -NoZip
  dist\Vitalis-<version>-win-x64.zip.sha256   SHA-256 file, not written with -NoZip

The package step reads the same build root. The dist folder and zip are kept when the tests fail.

.PARAMETER Configuration
Release (default) or Debug.

.PARAMETER SkipTests
Do not run tests.exe after the build. tests.exe is still built.

.PARAMETER NoZip
Package the app folder only, without the release zip and its .sha256 file. build-app.ps1 gets -NoZip too.

.PARAMETER VitalisBuildRoot
MSBuild output root, passed to MSBuild as /p:VitalisBuildRoot and to build-app.ps1. Empty means native\windows\build.
Relative paths resolve from the repository root. Use a private folder to keep the default output untouched.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1

Builds, packages dist\Vitalis and dist\Vitalis-<version>-win-x64.zip, and runs the tests.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1 -SkipTests -NoZip -VitalisBuildRoot native\windows\build-pack

Builds into a private folder, packages the app folder only, and skips the tests.
#>
[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',

    # A switch, not [bool]: powershell.exe -File passes -Name:$false as the string '$false', which a [bool] rejects.
    [switch]$SkipTests,

    [string]$VitalisBuildRoot = '',

    # Passed to build-app.ps1, which then writes the app folder only, without the zip and its .sha256 file.
    [switch]$NoZip
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# Toolchain floor. The Rust minimum is read from rust-version in the workspace manifest.
$minVisualStudioVersion = [version]'17.14'
$requiredSdkVersion = '10.0.26100.0'
$expectedHostTriple = 'x86_64-pc-windows-msvc'

function Fail {
    param([string]$Message)
    [Console]::Error.WriteLine("build-windows: ${Message}")
    exit 1
}

# Reads one key from one TOML table with a line scan. It is enough for the workspace manifest, which uses plain strings.
function Read-TomlValue {
    param([string]$Path, [string]$Table, [string]$Key)
    $inTable = $false
    foreach ($line in Get-Content -LiteralPath $Path) {
        if ($line -match '^\s*\[([^\]]+)\]\s*$') {
            $inTable = ($Matches[1].Trim() -eq $Table)
            continue
        }
        if ($inTable -and $line -match ('^\s*' + [regex]::Escape($Key) + '\s*=\s*"([^"]*)"')) {
            return $Matches[1]
        }
    }
    return ''
}

# Returns the version printed by "<tool> -V", for example "cargo 1.99.1 (...)".
function Get-ToolVersion {
    param([string]$Tool)
    $output = @(& $Tool -V)
    if ($LASTEXITCODE -ne 0) { Fail "${Tool} -V failed with exit code ${LASTEXITCODE}." }
    $firstLine = [string]$output[0]
    if ($firstLine -notmatch '^\S+\s+(\d+\.\d+\.\d+)') { Fail "Cannot read the ${Tool} version from '${firstLine}'." }
    return [version]$Matches[1]
}

# Returns the values of one vswhere property as strings. -Latest keeps only the newest installation that has the component.
function Get-VsProperty {
    param([string]$VsWhere, [string]$ComponentId, [string]$Property, [switch]$Latest)
    $arguments = @('-products', '*', '-requires', $ComponentId, '-property', $Property)
    if ($Latest) { $arguments = @('-latest') + $arguments }
    $values = @(& $VsWhere @arguments)
    if ($LASTEXITCODE -ne 0) { Fail "vswhere failed with exit code ${LASTEXITCODE}." }
    return @($values | Where-Object { -not [string]::IsNullOrWhiteSpace([string]$_) } | ForEach-Object { [string]$_ })
}

$repoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))

if ([System.Environment]::OSVersion.Platform -ne [System.PlatformID]::Win32NT) { Fail 'This build requires Windows.' }
if (-not [System.Environment]::Is64BitOperatingSystem) { Fail 'This build requires a 64-bit Windows installation.' }

# Build root. The default matches the default of native\windows\Directory.Build.props.
$buildRoot = Join-Path $repoRoot 'native\windows\build'
$msbuildRootArg = ''
if (-not [string]::IsNullOrWhiteSpace($VitalisBuildRoot)) {
    $buildRoot = $VitalisBuildRoot
    if (-not [System.IO.Path]::IsPathRooted($buildRoot)) { $buildRoot = Join-Path $repoRoot $buildRoot }
    $buildRoot = [System.IO.Path]::GetFullPath($buildRoot).TrimEnd('\')
    if ($buildRoot -match '^[A-Za-z]:$') { Fail 'VitalisBuildRoot must not be a drive root.' }
    # Directory.Build.props adds the trailing backslash itself. Leaving it off keeps a quoted argument from ending in an escaped quote.
    $msbuildRootArg = $buildRoot
}

# Input files.
$workspaceManifest = Join-Path $repoRoot 'Cargo.toml'
$solution = Join-Path $repoRoot 'native\windows\Vitalis.sln'
$rustScript = Join-Path $repoRoot 'tools\windows\build-rust.ps1'
foreach ($required in @($workspaceManifest, $solution, $rustScript)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) { Fail "Required file is missing: ${required}." }
}
$minRust = Read-TomlValue -Path $workspaceManifest -Table 'workspace.package' -Key 'rust-version'
if ([string]::IsNullOrEmpty($minRust)) { Fail "No rust-version key under [workspace.package] in ${workspaceManifest}." }

# Rust. rustup adds cargo to the user PATH, but a session opened before that install does not see it.
$cargoBin = Join-Path $env:USERPROFILE '.cargo\bin'
if ((-not (Get-Command cargo -ErrorAction SilentlyContinue)) -and (Test-Path -LiteralPath (Join-Path $cargoBin 'cargo.exe') -PathType Leaf)) {
    $env:Path = "${cargoBin};${env:Path}"
}
foreach ($tool in @('cargo', 'rustc')) {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        Fail "Missing ${tool}. Install Rust with rustup (stable, ${expectedHostTriple}) and make sure %USERPROFILE%\.cargo\bin is on PATH."
    }
}
$minRustVersion = [version]$minRust
$cargoVersion = Get-ToolVersion -Tool 'cargo'
$rustcVersion = Get-ToolVersion -Tool 'rustc'
if ($cargoVersion -lt $minRustVersion) { Fail "cargo ${cargoVersion} is older than the required ${minRust} (rust-version in Cargo.toml). Run: rustup update stable" }
if ($rustcVersion -lt $minRustVersion) { Fail "rustc ${rustcVersion} is older than the required ${minRust} (rust-version in Cargo.toml). Run: rustup update stable" }

$rustcVerbose = @(& rustc -vV)
if ($LASTEXITCODE -ne 0) { Fail "rustc -vV failed with exit code ${LASTEXITCODE}." }
$hostLine = @($rustcVerbose | Where-Object { $_ -like 'host:*' })
$hostTriple = ''
if ($hostLine.Count -gt 0) { $hostTriple = ([string]$hostLine[0] -replace '^host:\s*', '').Trim() }
if ($hostTriple -ne $expectedHostTriple) {
    Fail "The default Rust host is '${hostTriple}', but this build needs ${expectedHostTriple}. Run: rustup default stable-${expectedHostTriple}"
}

# Visual Studio. The newest installation with the C++ tools is used; its version and components are checked.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) {
    Fail "vswhere.exe not found at ${vswhere}. Install Visual Studio 2022 version 17.14 or newer with the C++ workload."
}
$vcToolsId = 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64'
$vsPaths = @(Get-VsProperty -VsWhere $vswhere -ComponentId $vcToolsId -Property 'installationPath' -Latest)
if ($vsPaths.Count -eq 0) {
    Fail "No Visual Studio installation with the C++ tools (${vcToolsId}) was found. Install the Desktop development with C++ workload, version 17.14 or newer."
}
$vsPath = $vsPaths[0]
$vsVersions = @(Get-VsProperty -VsWhere $vswhere -ComponentId $vcToolsId -Property 'installationVersion' -Latest)
if ($vsVersions.Count -eq 0) { Fail "vswhere did not report the version of ${vsPath}." }
$vsVersion = [version]$vsVersions[0]
if ($vsVersion -lt $minVisualStudioVersion) {
    Fail "Visual Studio ${vsVersion} at ${vsPath} is older than ${minVisualStudioVersion}. Update Visual Studio 2022 to 17.14 or newer."
}

# The Visual Studio Installer is only named in the hint. This script never installs components.
$requiredComponents = @(
    'Microsoft.Component.MSBuild',
    'Microsoft.VisualStudio.Component.Roslyn.Compiler',
    'Microsoft.VisualStudio.ComponentGroup.WindowsAppSDK.Cpp'
)
foreach ($componentId in $requiredComponents) {
    $withComponent = @(Get-VsProperty -VsWhere $vswhere -ComponentId $componentId -Property 'installationPath')
    if ($withComponent -notcontains $vsPath) {
        Fail "Missing Visual Studio component ${componentId} in ${vsPath}. Add it in the Visual Studio Installer (Modify), then run this script again."
    }
}

$sdkInclude = Join-Path ${env:ProgramFiles(x86)} "Windows Kits\10\Include\${requiredSdkVersion}"
if (-not (Test-Path -LiteralPath $sdkInclude -PathType Container)) {
    Fail "Windows SDK ${requiredSdkVersion} not found at ${sdkInclude}. Add the Windows 11 SDK (10.0.26100) in the Visual Studio Installer."
}

$msbuild = Join-Path $vsPath 'MSBuild\Current\Bin\MSBuild.exe'
if (-not (Test-Path -LiteralPath $msbuild -PathType Leaf)) { Fail "MSBuild not found: ${msbuild}." }

Write-Host "Visual Studio ${vsVersion} (${vsPath})"
Write-Host "Windows SDK   ${requiredSdkVersion}"
Write-Host "cargo ${cargoVersion}, rustc ${rustcVersion} (minimum ${minRust}), host ${hostTriple}"

# Build. Targets are quoted: the semicolons would split them in PowerShell. /nr:false stops MSBuild node processes from keeping files locked.
$buildArgs = @(
    $solution,
    '/restore',
    '/nologo',
    '/nr:false',
    '/v:minimal',
    '/t:Vitalis;VitalisSettings;Tests',
    '/p:Platform=x64',
    "/p:Configuration=${Configuration}"
)
if (-not [string]::IsNullOrEmpty($msbuildRootArg)) { $buildArgs += "/p:VitalisBuildRoot=${msbuildRootArg}" }
Write-Host "> msbuild Vitalis.sln /restore /t:Vitalis;VitalisSettings;Tests /p:Platform=x64 /p:Configuration=${Configuration}"
& $msbuild @buildArgs
if ($LASTEXITCODE -ne 0) { Fail "msbuild failed with exit code ${LASTEXITCODE}." }

# Check the outputs. The Rust library is produced by the BuildRustCore target inside the MSBuild run.
$outDir = Join-Path $buildRoot "${Configuration}\x64"
foreach ($name in @('Vitalis.exe', 'VitalisSettings.exe', 'Vitalis.pri', 'tests.exe')) {
    if (-not (Test-Path -LiteralPath (Join-Path $outDir $name) -PathType Leaf)) { Fail "${name} was not produced in ${outDir}." }
}
$profileDir = 'debug'
if ($Configuration -eq 'Release') { $profileDir = 'release' }
$coreLib = Join-Path $repoRoot "target\${profileDir}\vitalis_core.lib"
if (-not (Test-Path -LiteralPath $coreLib -PathType Leaf)) { Fail "The Rust core library is missing: ${coreLib}." }

# Package. build-app.ps1 runs as a child process, so its exit code stays separate from this script's. It reads the same
# build root and writes the app folder and, unless -NoZip, the release zip and its .sha256 file under dist.
# The version comes from [workspace.package] in the root Cargo.toml, the value build-app.ps1 uses for the zip name.
$version = Read-TomlValue -Path $workspaceManifest -Table 'workspace.package' -Key 'version'
if ([string]::IsNullOrEmpty($version)) { Fail "No version key under [workspace.package] in ${workspaceManifest}." }
$distDir = Join-Path $repoRoot 'dist\Vitalis'
$zipPath = Join-Path $repoRoot "dist\Vitalis-${version}-win-x64.zip"

$buildScript = Join-Path $repoRoot 'packaging\windows\build-app.ps1'
if (-not (Test-Path -LiteralPath $buildScript -PathType Leaf)) { Fail "Build script is missing: ${buildScript}." }
$packageArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $buildScript, '-Configuration', $Configuration)
$packageNote = ''
if (-not [string]::IsNullOrEmpty($msbuildRootArg)) {
    $packageArgs += @('-VitalisBuildRoot', $buildRoot)
    $packageNote += " -VitalisBuildRoot ${buildRoot}"
}
if ($NoZip) {
    $packageArgs += '-NoZip'
    $packageNote += ' -NoZip'
}
Write-Host "> build-app.ps1 -Configuration ${Configuration}${packageNote}"
& powershell.exe @packageArgs
if ($LASTEXITCODE -ne 0) { Fail "build-app.ps1 failed with exit code ${LASTEXITCODE}." }

if (-not $NoZip -and -not (Test-Path -LiteralPath $zipPath -PathType Leaf)) {
    Fail "build-app.ps1 finished but the zip is missing: ${zipPath}."
}

# Tests run after packaging, so a failing test leaves the package in place for inspection.
$produced = "The dist folder ${distDir} was produced"
if (-not $NoZip) { $produced = "The dist folder ${distDir} and the zip ${zipPath} were produced" }

# Tests. tests.exe prints one summary line last: "<n> tests run, <n> failed, <n> failed checks".
$testsExe = Join-Path $outDir 'tests.exe'
if ($SkipTests) {
    Write-Host 'Tests skipped (-SkipTests).'
}
else {
    Write-Host "> tests.exe (${Configuration})"
    $testLines = @(& $testsExe | ForEach-Object { Write-Host $_; [string]$_ })
    $testsExitCode = $LASTEXITCODE
    $lastLine = ''
    if ($testLines.Count -gt 0) { $lastLine = [string]$testLines[-1] }
    Write-Host "Tests: ${lastLine}"
    if ($testsExitCode -ne 0) { Fail "tests.exe failed with exit code ${testsExitCode}. ${produced}, and nothing was removed. The build output is still usable for inspection; fix the tests before release." }
}

Write-Host ''
Write-Host "Folder:  ${distDir}"
if (-not $NoZip) {
    $zipItem = Get-Item -LiteralPath $zipPath
    $zipHash = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash
    Write-Host "Zip:     ${zipPath}"
    Write-Host ('Size:    {0:N1} MB ({1:N0} bytes)' -f ($zipItem.Length / 1MB), $zipItem.Length)
    Write-Host "SHA-256: ${zipHash}"
}
Write-Host "Build output: ${outDir}"
Write-Host "Rust core:    ${coreLib}"
Write-Host 'Done.'
exit 0
