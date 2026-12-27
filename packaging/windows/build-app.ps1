<#
.SYNOPSIS
Assembles the Windows app folder and the release zip from the native build output.

.DESCRIPTION
Packages the output of scripts\build-windows.ps1. Run that script first, with the same -VitalisBuildRoot. This script
does not run MSBuild, so it packages whatever the last build produced.

Output, under OutputRoot (default dist at the repository root):
  Vitalis\                                 app folder
  Vitalis-<version>-win-x64.zip            release zip, skipped with -NoZip
  Vitalis-<version>-win-x64.zip.sha256     "<sha256>  <zip file name>", lower case, skipped with -NoZip

App folder layout:
  Vitalis.exe            resident app: Win32 with the Rust core linked in, and the WinUI 3 tray menu, which loads the
                         self-contained Windows App SDK runtime on the first open of the menu
  Vitalis.pri            resource index of Vitalis.exe (the tray menu XAML); it stays next to the exe
  VitalisSettings.exe    settings app: WinUI 3 on the self-contained Windows App SDK runtime
  VitalisSettings.pri    resource index of VitalisSettings.exe
  Windows App SDK files  the runtime both apps load, minus the pruned list below
  licenses\              copy of the repository licenses folder
  pawnio\                PawnIO files of the optional elevated mode (ADR 0018), see below
  LICENSE                copy of the repository LICENSE
  .vitalis-dist          marker; the app folder is only cleared when the marker is present

Pruning: the Windows App SDK runtime carries AI, vision, imaging, search and workload components that Vitalis does
not load. Only the names in $unusedComponents are removed, and the step fails when the list matches nothing, so a
changed runtime layout is noticed. -KeepAllComponents skips the step, for diagnosis.

Fonts: AGENTS.md forbids shipping font files. After the copies, the step fails when the app folder holds a font file
(.ttf, .otf, .ttc, .woff, .woff2, .eot, .fon) and names the files. Nothing is removed silently.

PawnIO: before anything is copied, every file listed in native\windows\third_party\pawnio\SHA256SUMS must exist and match
its SHA-256 (ADR 0018), and every file under modules and licenses must be listed there. The step fails and names the file
otherwise. After the copy, the copies in the app folder are hashed against the same list. The pawnio folder of the app holds
PawnIO_setup.exe, the modules, the licenses, README.md and SHA256SUMS.

Zip: the entries sit at the root: the app folder content, then Install-Vitalis.ps1 and Uninstall-Vitalis.ps1 from
packaging\windows when they exist. The marker is not shipped. Entries are sorted ordinally, with forward slashes and a
fixed timestamp of 2000-01-01 00:00:00, so the same folder always gives the same bytes.

The version comes from crates\vitalis-core\Cargo.toml. When that crate inherits it (version.workspace = true), the
version comes from [workspace.package] in the root Cargo.toml, which is the value CARGO_PKG_VERSION takes.

.PARAMETER Configuration
Release (default) or Debug.

.PARAMETER OutputRoot
Destination folder. Empty means dist at the repository root. Relative paths resolve from the repository root.

.PARAMETER VitalisBuildRoot
The MSBuild output root that scripts\build-windows.ps1 used. Empty means native\windows\build.

.PARAMETER KeepAllComponents
Keep the Windows App SDK files that the pruning step would otherwise remove.

.PARAMETER NoZip
Write the app folder only, without the release zip and its .sha256 file.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File packaging\windows\build-app.ps1
#>
[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',

    [string]$OutputRoot = 'dist',

    [string]$VitalisBuildRoot = '',

    # A switch, not [bool]: powershell.exe -File passes -Name:$false as the string '$false', which a [bool] rejects.
    [switch]$KeepAllComponents,

    # Writes the app folder only. Steps 5 and 6 (zip and .sha256 file) are skipped.
    [switch]$NoZip
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Fail {
    param([string]$Message)
    [Console]::Error.WriteLine("build-app: ${Message}")
    exit 1
}

# Reads one key from one TOML table with a line scan. It is enough for the manifests, which use plain strings.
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

function Copy-RequiredFile {
    param([string]$Source, [string]$Destination)
    if (-not (Test-Path -LiteralPath $Source -PathType Leaf)) { Fail "Required file is missing: ${Source}" }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Destination) | Out-Null
    Copy-Item -LiteralPath $Source -Destination $Destination -Force
}

# Reads SHA256SUMS (ADR 0018) into a table: the path with \ maps to the lower-case SHA-256. Each line is "<sha256>  <path>",
# with / in the path. The lookup ignores case. A malformed line, a path named twice or an empty list fails the build and names it.
function Read-PawnIoPins {
    param([string]$SumsPath)
    if (-not (Test-Path -LiteralPath $SumsPath -PathType Leaf)) { Fail "PawnIO checksum list is missing: ${SumsPath}" }
    $pins = @{}
    foreach ($line in @(Get-Content -LiteralPath $SumsPath)) {
        $text = $line.Trim()
        if ($text -eq '') { continue }
        $parts = [regex]::Match($text, '^([0-9a-fA-F]{64})  (.+)$')
        if (-not $parts.Success) { Fail "PawnIO checksum list has a malformed line: ${text}" }
        $relative = $parts.Groups[2].Value.Replace('/', '\')
        if ($pins.ContainsKey($relative)) { Fail "PawnIO checksum list names a file twice: ${relative}" }
        $pins[$relative] = $parts.Groups[1].Value.ToLowerInvariant()
    }
    if ($pins.Count -eq 0) { Fail "PawnIO checksum list names no file: ${SumsPath}" }
    return $pins
}

# Fails on the first file under the modules and licenses folders of the pawnio source that SHA256SUMS does not list (ADR 0018).
function Test-PawnIoUnlisted {
    param([string]$Source, [hashtable]$Pins)
    foreach ($folderName in @('modules', 'licenses')) {
        $folder = Join-Path $Source $folderName
        if (-not (Test-Path -LiteralPath $folder -PathType Container)) { Fail "PawnIO folder is missing: ${folder}" }
        foreach ($file in @(Get-ChildItem -LiteralPath $folder -File -Recurse -Force)) {
            $relative = $file.FullName.Substring($Source.Length).TrimStart('\')
            if (-not $Pins.ContainsKey($relative)) { Fail "PawnIO file is not listed in SHA256SUMS: ${relative}" }
        }
    }
}

# Every file that the list names under $Folder must exist and match its SHA-256 (ADR 0018). The first problem fails the build and
# names the file. It runs on the pawnio source before the copy and on the copies in the app folder after it.
function Test-PawnIoFiles {
    param([string]$Folder, [hashtable]$Pins)
    foreach ($relative in @($Pins.Keys)) {
        $file = Join-Path $Folder $relative
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { Fail "PawnIO file listed in SHA256SUMS is missing: ${file}" }
        $expected = $Pins[$relative]
        $actual = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($actual -ne $expected) { Fail "PawnIO file does not match SHA256SUMS: ${file} (listed ${expected}, found ${actual})" }
    }
}

# Returns the files under a folder as objects, skipping build-only files by extension and name.
function Get-ShippableFiles {
    param([string]$Folder, [switch]$Recurse)
    $excludedExtensions = @('.pdb', '.lib', '.exp', '.obj', '.ilk', '.iobj', '.ipdb', '.idb', '.pch', '.tlog', '.log')
    $excludedNames = @('tests.exe')
    $items = @(Get-ChildItem -LiteralPath $Folder -File -Force -Recurse:$Recurse)
    return @($items | Where-Object {
        ($excludedExtensions -notcontains $_.Extension.ToLowerInvariant()) -and
        ($excludedNames -notcontains $_.Name.ToLowerInvariant())
    })
}

$repoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$marker = '.vitalis-dist'

# Version: one source, crates\vitalis-core. The crate inherits the version from the workspace in this repository.
$coreManifest = Join-Path $repoRoot 'crates\vitalis-core\Cargo.toml'
$workspaceManifest = Join-Path $repoRoot 'Cargo.toml'
foreach ($required in @($coreManifest, $workspaceManifest)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) { Fail "Version manifest is missing: ${required}" }
}
$version = Read-TomlValue -Path $coreManifest -Table 'package' -Key 'version'
if ([string]::IsNullOrEmpty($version)) {
    if (-not (Select-String -LiteralPath $coreManifest -Pattern '^\s*version\.workspace\s*=\s*true\s*$' -Quiet)) {
        Fail "No version key under [package] in ${coreManifest}."
    }
    $version = Read-TomlValue -Path $workspaceManifest -Table 'workspace.package' -Key 'version'
    if ([string]::IsNullOrEmpty($version)) { Fail "No version key under [workspace.package] in ${workspaceManifest}." }
}
if ($version -notmatch '^\d+\.\d+\.\d+$') { Fail "Version '${version}' is not X.Y.Z." }

# Build output from scripts\build-windows.ps1.
$buildRoot = Join-Path $repoRoot 'native\windows\build'
if (-not [string]::IsNullOrWhiteSpace($VitalisBuildRoot)) {
    $buildRoot = $VitalisBuildRoot
    if (-not [System.IO.Path]::IsPathRooted($buildRoot)) { $buildRoot = Join-Path $repoRoot $buildRoot }
    $buildRoot = [System.IO.Path]::GetFullPath($buildRoot).TrimEnd('\')
}
$buildDir = Join-Path $buildRoot "${Configuration}\x64"
foreach ($name in @('Vitalis.exe', 'VitalisSettings.exe', 'Vitalis.pri')) {
    if (-not (Test-Path -LiteralPath (Join-Path $buildDir $name) -PathType Leaf)) {
        Fail "${name} was not found in ${buildDir}. Run scripts\build-windows.ps1 -Configuration ${Configuration} first, with the same -VitalisBuildRoot."
    }
}

# PawnIO (ADR 0018): the pinned driver files are checked before the output folder is touched, so a bad pin never clears a
# previous package. Every file listed in SHA256SUMS must exist and match its SHA-256.
$pawnioSource = Join-Path $repoRoot 'native\windows\third_party\pawnio'
if (-not (Test-Path -LiteralPath $pawnioSource -PathType Container)) { Fail "PawnIO folder is missing: ${pawnioSource}" }
$pawnioPins = Read-PawnIoPins -SumsPath (Join-Path $pawnioSource 'SHA256SUMS')
Test-PawnIoUnlisted -Source $pawnioSource -Pins $pawnioPins
Test-PawnIoFiles -Folder $pawnioSource -Pins $pawnioPins

# Output folders. Only a folder this script created (it has the marker) is cleared.
if (-not [System.IO.Path]::IsPathRooted($OutputRoot)) { $OutputRoot = Join-Path $repoRoot $OutputRoot }
$OutputRoot = [System.IO.Path]::GetFullPath($OutputRoot).TrimEnd('\')
if ($OutputRoot -eq $repoRoot) { Fail 'OutputRoot must not be the repository root.' }
if ($OutputRoot -match '^[A-Za-z]:$') { Fail 'OutputRoot must not be a drive root.' }
$distDir = Join-Path $OutputRoot 'Vitalis'
New-Item -ItemType Directory -Force -Path $OutputRoot | Out-Null
if (Test-Path -LiteralPath $distDir) {
    $existing = @(Get-ChildItem -LiteralPath $distDir -Force)
    $hasMarker = Test-Path -LiteralPath (Join-Path $distDir $marker) -PathType Leaf
    if ($existing.Count -gt 0 -and -not $hasMarker) {
        Fail "Refusing to clear ${distDir}: it is not empty and has no ${marker} marker. Choose another -OutputRoot."
    }
    Remove-Item -LiteralPath $distDir -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $distDir | Out-Null
# The marker is written before any copy, so an interrupted run can still be cleared by the next one.
Set-Content -LiteralPath (Join-Path $distDir $marker) -Value 'Written by packaging/windows/build-app.ps1.' -Encoding ASCII

# Step 1: App files. Top-level files and the subfolders that hold WinUI resources (language folders, Microsoft.UI.Xaml).
# The obj folder holds build intermediates, so it is never copied.
$appFiles = @(Get-ShippableFiles -Folder $buildDir)
foreach ($folder in @(Get-ChildItem -LiteralPath $buildDir -Directory -Force)) {
    if ($folder.Name -ieq 'obj') { continue }
    $appFiles += @(Get-ShippableFiles -Folder $folder.FullName -Recurse)
}
if (@($appFiles | Where-Object { $_.Name -ieq 'Vitalis.exe' }).Count -eq 0) { Fail 'Vitalis.exe is not in the shippable file list.' }
foreach ($file in $appFiles) {
    $relative = $file.FullName.Substring($buildDir.Length).TrimStart('\')
    $destination = Join-Path $distDir $relative
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destination) | Out-Null
    Copy-Item -LiteralPath $file.FullName -Destination $destination -Force
}

# Step 1b: PawnIO files (ADR 0018), copied after the hash check in preflight. The installer, the modules, the licenses,
# README.md and SHA256SUMS all come along, so the shipped pawnio folder is self-describing. Install-Vitalis.ps1 checks
# the installer and the modules as required files.
$pawnioDist = Join-Path $distDir 'pawnio'
Copy-RequiredFile -Source (Join-Path $pawnioSource 'PawnIO_setup.exe') -Destination (Join-Path $pawnioDist 'PawnIO_setup.exe')
foreach ($name in @('README.md', 'SHA256SUMS')) {
    Copy-RequiredFile -Source (Join-Path $pawnioSource $name) -Destination (Join-Path $pawnioDist $name)
}
foreach ($folderName in @('modules', 'licenses')) {
    $folderSource = Join-Path $pawnioSource $folderName
    if (-not (Test-Path -LiteralPath $folderSource -PathType Container)) { Fail "PawnIO folder is missing: ${folderSource}" }
    foreach ($file in @(Get-ChildItem -LiteralPath $folderSource -File -Recurse -Force)) {
        $relative = $file.FullName.Substring($folderSource.Length).TrimStart('\')
        Copy-RequiredFile -Source $file.FullName -Destination (Join-Path (Join-Path $pawnioDist $folderName) $relative)
    }
}

# Step 1c: The copies in the app folder are hashed against the same list (ADR 0018), so a copy that differs from the checked
# source fails the packaging here and names the file.
Test-PawnIoFiles -Folder $pawnioDist -Pins $pawnioPins

# Step 2: Licenses. LICENSE at the root, and the repository licenses folder as licenses\.
Copy-RequiredFile -Source (Join-Path $repoRoot 'LICENSE') -Destination (Join-Path $distDir 'LICENSE')
$licensesSource = Join-Path $repoRoot 'licenses'
if (-not (Test-Path -LiteralPath $licensesSource -PathType Container)) { Fail "Licenses folder is missing: ${licensesSource}" }
foreach ($file in @(Get-ChildItem -LiteralPath $licensesSource -File -Recurse -Force)) {
    $relative = $file.FullName.Substring($licensesSource.Length).TrimStart('\')
    Copy-RequiredFile -Source $file.FullName -Destination (Join-Path (Join-Path $distDir 'licenses') $relative)
}

# Step 2b: Font guard. AGENTS.md forbids shipping font files. The check runs on the whole app folder after the copies, so a
# font from any build subfolder (the Windows App SDK runtime included) stops the packaging and is named.
$fontExtensions = @('.ttf', '.otf', '.ttc', '.woff', '.woff2', '.eot', '.fon')
$fontFiles = @(Get-ChildItem -LiteralPath $distDir -File -Recurse -Force | Where-Object { $fontExtensions -contains $_.Extension.ToLowerInvariant() })
if ($fontFiles.Count -gt 0) {
    $fontNames = @($fontFiles | ForEach-Object { $_.FullName.Substring($distDir.Length).TrimStart('\') })
    Fail ('Font files must not be shipped (AGENTS.md). Remove them from the build output: ' + ($fontNames -join ', '))
}

# Size before pruning, from the files copied so far.
$beforeFiles = @(Get-ChildItem -LiteralPath $distDir -File -Recurse -Force | Where-Object { $_.Name -ne $marker })
$beforeBytes = [long](($beforeFiles | Measure-Object -Property Length -Sum).Sum)

# Step 3: Prune Windows App SDK files that Vitalis never loads. The list is explicit, so a new runtime file stays
# until someone decides on it. Vitalis ships no ONNX Runtime of its own, so the onnxruntime.dll in the runtime is the
# Windows App SDK AI stack's copy, which the settings app does not call. DirectML.dll is not redistributed: a copy
# next to the app would shadow the OS DirectML. The list is applied to the app folder root only.
$unusedComponents = @(
    'DirectML.dll',
    'onnxruntime.dll',
    'Microsoft.Windows.AI.*',
    'Microsoft.Windows.Internal.AI.*',
    'Microsoft.Windows.Vision.winmd',
    'Microsoft.Windows.VisionInternal.winmd',
    'Microsoft.Windows.Internal.Vision.winmd',
    'Microsoft.Windows.SemanticSearch*.winmd',
    'Microsoft.Windows.SemanticSearchInternal.winmd',
    'Microsoft.Windows.Internal.SemanticSearch.winmd',
    'Microsoft.Windows.Private.Workloads.*',
    'Microsoft.Windows.Workloads.winmd',
    'Microsoft.Windows.ImageCreationInternal.winmd',
    'Microsoft.Windows.Internal.ImageCreation.winmd',
    'Microsoft.Graphics.Imaging*.winmd',
    'Microsoft.Graphics.ImagingInternal*.winmd',
    'Microsoft.Graphics.Internal.Imaging.winmd'
)
if ($KeepAllComponents) {
    Write-Host 'Keeping all Windows App SDK files (-KeepAllComponents).'
    $removedBytes = [long]0
    $removedCount = 0
}
else {
    $removeFiles = @()
    foreach ($file in @(Get-ChildItem -LiteralPath $distDir -File -Force)) {
        foreach ($pattern in $unusedComponents) {
            if ($file.Name -like $pattern) {
                $removeFiles += $file
                break
            }
        }
    }
    if ($removeFiles.Count -eq 0) {
        Fail 'The unused-component list matched no file in the app folder; the Windows App SDK layout may have changed. Review $unusedComponents in build-app.ps1.'
    }
    $removedBytes = [long](($removeFiles | Measure-Object -Property Length -Sum).Sum)
    $removedCount = $removeFiles.Count
    foreach ($file in $removeFiles) {
        Remove-Item -LiteralPath $file.FullName -Force
        Write-Host "  removed $($file.Name)"
    }
}

# Step 4: Summary. The unpruned size is the size before pruning, so both numbers come from the same copy.
$afterFiles = @(Get-ChildItem -LiteralPath $distDir -File -Recurse -Force | Where-Object { $_.Name -ne $marker })
$afterBytes = [long](($afterFiles | Measure-Object -Property Length -Sum).Sum)
Write-Host ''
Write-Host ('Pruned:   {0} files, {1:N1} MB ({2:N0} bytes)' -f $removedCount, ($removedBytes / 1MB), $removedBytes)
Write-Host ('Unpruned: {0:N1} MB ({1:N0} bytes) before pruning' -f ($beforeBytes / 1MB), $beforeBytes)
Write-Host ('App folder: {0} files, {1:N1} MB ({2:N0} bytes): {3}' -f $afterFiles.Count, ($afterBytes / 1MB), $afterBytes, $distDir)

# With -NoZip the app folder is the whole output, so the script ends after the summary above.
if ($NoZip) { exit 0 }

# Step 5: Release zip. Entries sit at the zip root, sorted ordinally with forward slashes and a fixed timestamp.
$entryMap = @{}
foreach ($file in $afterFiles) {
    $entryName = $file.FullName.Substring($distDir.Length).TrimStart('\').Replace('\', '/')
    $entryMap[$entryName] = $file.FullName
}
$installScripts = @('Install-Vitalis.ps1', 'Uninstall-Vitalis.ps1')
foreach ($scriptName in $installScripts) {
    $source = Join-Path $PSScriptRoot $scriptName
    if (Test-Path -LiteralPath $source -PathType Leaf) {
        if ($entryMap.ContainsKey($scriptName)) { Fail "Zip entry name is used twice: ${scriptName}" }
        $entryMap[$scriptName] = $source
    }
    else {
        Write-Warning "${scriptName} is not in packaging\windows; the zip is written without it."
    }
}
$entryNames = [string[]]@($entryMap.Keys)
[Array]::Sort($entryNames, [StringComparer]::Ordinal)

$zipName = "Vitalis-${version}-win-x64.zip"
$zipPath = Join-Path $OutputRoot $zipName
if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }
if (Test-Path -LiteralPath "${zipPath}.sha256") { Remove-Item -LiteralPath "${zipPath}.sha256" -Force }

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$entryTime = New-Object System.DateTimeOffset -ArgumentList 2000, 1, 1, 0, 0, 0, ([TimeSpan]::Zero)
$archive = [System.IO.Compression.ZipFile]::Open($zipPath, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($entryName in $entryNames) {
        $entry = $archive.CreateEntry($entryName, [System.IO.Compression.CompressionLevel]::Optimal)
        $entry.LastWriteTime = $entryTime
        $sourceStream = [System.IO.File]::OpenRead($entryMap[$entryName])
        try {
            $targetStream = $entry.Open()
            try { $sourceStream.CopyTo($targetStream) } finally { $targetStream.Dispose() }
        }
        finally { $sourceStream.Dispose() }
    }
}
finally { $archive.Dispose() }

# Step 6: SHA-256 file in sha256sum format: "<hash>  <file name>", lower-case hex, ASCII, LF line end.
$zipSize = (Get-Item -LiteralPath $zipPath).Length
$zipHash = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
$shaPath = "${zipPath}.sha256"
[System.IO.File]::WriteAllText($shaPath, "${zipHash}  ${zipName}`n", [System.Text.Encoding]::ASCII)

Write-Host ''
Write-Host "Zip:     ${zipPath}"
Write-Host ('Zip size: {0:N1} MB ({1:N0} bytes), {2} entries' -f ($zipSize / 1MB), $zipSize, $entryNames.Count)
Write-Host "SHA-256: ${zipHash}"
Write-Host "SHA-256 file: ${shaPath}"
exit 0
