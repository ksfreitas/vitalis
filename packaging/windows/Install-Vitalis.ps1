<#
.SYNOPSIS
Installs Vitalis for the current user. Administrator rights are not needed.

.DESCRIPTION
Run this script from the extracted package folder, the one that contains Vitalis.exe.
It copies the package to the install folder, creates a Start menu shortcut, writes the
launch-at-login Run value and sets the GPU preference of both apps to the integrated GPU (see GPU preference
below). Running it again upgrades the install folder.

Install folder rules. The folder is used when it is missing or empty, or when it is an earlier install of this
app. An earlier install holds the marker file .vitalis-installed, which this script writes after the copy. An install
made before the marker existed is also accepted when it holds Vitalis.exe and this user's launch-at-login value or
Start menu shortcut points at that Vitalis.exe. An upgrade replaces the install folder as a whole, so keep other files
out of it. Any other non-empty folder is refused with exit code 1, and nothing in it is changed.

It writes only these: the install folder, a temporary sibling folder while the files are copied,
the Start menu shortcut, the HKCU Run value named Vitalis and the GPU preference values of the two apps
(see below). It stops only Vitalis.exe and
VitalisSettings.exe that run from the install folder. It never touches the settings and logs
folder, %LOCALAPPDATA%\Vitalis. No elevation or service is involved. Vitalis installs no driver: the optional elevated
mode installs the bundled PawnIO driver (ADR 0018) from the pawnio folder of the package. This script only copies those
files.

When the optional elevated mode task exists (\Vitalis\Vitalis, ADR 0010), the task starts Vitalis at
sign-in, so the Run value is not written (a stale one is removed). The task itself is left as it is.

GPU preference. Windows keeps a GPU setting per app in HKCU\Software\Microsoft\DirectX\UserGpuPreferences: one value
named with the full path of the exe, whose data is GpuPreference=1; (power saving, the integrated GPU) or
GpuPreference=2; (high performance). The app also writes its value at start. This script writes GpuPreference=1; for
Vitalis.exe and VitalisSettings.exe after the copy, so that the first start already uses the integrated GPU. A value
that already exists is the user's choice made in Windows and is never overwritten. The key is created when it is
missing. A failure here is a warning, not an install failure.

.PARAMETER InstallDir
Install folder. Default: %LOCALAPPDATA%\Programs\Vitalis. It must be inside the user profile.

.PARAMETER NoStartMenuShortcut
Do not create the Start menu shortcut.

.PARAMETER NoRunValue
Do not start Vitalis at sign-in. An existing Vitalis Run value is removed.

.PARAMETER Start
Start Vitalis.exe after the install.

.PARAMETER StartMenuDir
Folder for the Start menu shortcut. Default: the per-user Programs folder. The tests use a temporary folder.

.PARAMETER RunKeyPath
Registry key of the launch-at-login value. Default: the HKCU Run key. The tests use a scratch key.

.PARAMETER TaskName
Full path of the elevated mode task whose presence stops the Run value from being written. Default: \Vitalis\Vitalis
(ADR 0010). The tests use a scratch task name.

.PARAMETER GpuPreferenceKeyPath
Registry key of the GPU preference values. Default: HKCU\Software\Microsoft\DirectX\UserGpuPreferences.
The tests use a scratch key.

.NOTES
Exit codes: 0 when the install finished and every copied file matches the package, 1 otherwise.
#>
[CmdletBinding()]
param(
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA 'Programs\Vitalis'),

    [switch]$NoStartMenuShortcut,

    [switch]$NoRunValue,

    [switch]$Start,

    [string]$StartMenuDir = ([Environment]::GetFolderPath('Programs')),

    [string]$RunKeyPath = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run',

    [string]$TaskName = '\Vitalis\Vitalis',

    [string]$GpuPreferenceKeyPath = 'HKCU:\Software\Microsoft\DirectX\UserGpuPreferences'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# These names must match the app. The Run value name and the command form come from kValueName and
# LoginItem::ExpectedCommand in native/windows/Platform/LoginItem.cpp: "<exe>" --background.
$runValueName = 'Vitalis'
$runArgument = ' --background'
$exeName = 'Vitalis.exe'
$settingsExeName = 'VitalisSettings.exe'
$processNames = @('Vitalis', 'VitalisSettings')
$shortcutName = 'Vitalis.lnk'
$shortcutDescription = 'Vitalis'
# The PawnIO files (ADR 0018) are part of the package. The optional elevated mode installs PawnIO from them; this script
# only copies them.
$requiredFiles = @(
    $exeName, $settingsExeName, 'Vitalis.pri', 'Install-Vitalis.ps1', 'Uninstall-Vitalis.ps1',
    'pawnio\PawnIO_setup.exe',
    'pawnio\modules\AMDFamily17.bin', 'pawnio\modules\IntelMSR.bin', 'pawnio\modules\LpcIO.bin',
    'pawnio\modules\SmbusPIIX4.bin', 'pawnio\modules\SmbusI801.bin'
)
$requiredFolders = @('licenses')
# Written after the copy into the install folder. The uninstaller removes only a folder that holds it (see the header).
$markerName = '.vitalis-installed'
# GPU preference (Windows Settings > System > Display > Graphics). The value name is the full path of the exe. The data
# GpuPreference=1; is power saving, the integrated GPU; GpuPreference=2; is high performance.
$gpuPreferenceValue = 'GpuPreference=1;'

function Fail {
    param([string]$Message)
    [Console]::Error.WriteLine("ERROR: $Message")
    exit 1
}

function Resolve-FullPath {
    param([string]$Path)
    return [System.IO.Path]::GetFullPath($Path).TrimEnd('\')
}

function Test-IsUnder {
    param([string]$Path, [string]$Dir)
    $child = (Resolve-FullPath $Path) + '\'
    $parent = (Resolve-FullPath $Dir) + '\'
    return $child.StartsWith($parent, [StringComparison]::OrdinalIgnoreCase)
}

# True for a folder inside the user profile, but not the profile folder itself.
function Test-IsInsideProfile {
    param([string]$Path)
    $profileDir = Resolve-FullPath $env:USERPROFILE
    $full = Resolve-FullPath $Path
    return ($full -ne $profileDir) -and (Test-IsUnder -Path $full -Dir $profileDir)
}

# Stops the running copies of the app whose image is inside $Dir. A tray app may ignore the close
# request, so the wait decides whether Stop-Process is needed.
function Stop-AppFromDir {
    param([string]$Dir)
    foreach ($name in $processNames) {
        foreach ($proc in @(Get-Process -Name $name -ErrorAction SilentlyContinue)) {
            $procPath = $null
            try { $procPath = $proc.Path } catch { $procPath = $null }
            if (-not $procPath -or -not (Test-IsUnder -Path $procPath -Dir $Dir)) { continue }
            try { [void]$proc.CloseMainWindow() } catch { }
            if (-not $proc.WaitForExit(3000)) {
                Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
                if (-not $proc.WaitForExit(10000)) {
                    throw "Could not stop $name (PID $($proc.Id)) in $Dir. Quit Vitalis and run the installer again."
                }
            }
        }
    }
}

function Copy-Tree {
    param([string]$Source, [string]$Destination)
    New-Item -ItemType Directory -Force -Path $Destination | Out-Null
    foreach ($child in @(Get-ChildItem -LiteralPath $Source -Force)) {
        $target = Join-Path $Destination $child.Name
        if ($child.PSIsContainer) {
            Copy-Tree -Source $child.FullName -Destination $target
        }
        else {
            Copy-Item -LiteralPath $child.FullName -Destination $target -Force
        }
    }
}

# Compares every file of the package with the copy. Returns one text line per problem, empty when equal.
function Get-TreeMismatches {
    param([string]$Source, [string]$Copy)
    $problems = @()
    $sourceFiles = @(Get-ChildItem -LiteralPath $Source -Recurse -File -Force)
    $copyFiles = @(Get-ChildItem -LiteralPath $Copy -Recurse -File -Force)
    if ($copyFiles.Count -ne $sourceFiles.Count) {
        $problems += "file count differs: $($copyFiles.Count) copied, $($sourceFiles.Count) in the package"
    }
    foreach ($file in $sourceFiles) {
        $relative = $file.FullName.Substring($Source.Length).TrimStart('\')
        $other = Join-Path $Copy $relative
        if (-not (Test-Path -LiteralPath $other -PathType Leaf)) {
            $problems += "missing $relative"
            continue
        }
        $sourceHash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
        $copyHash = (Get-FileHash -LiteralPath $other -Algorithm SHA256).Hash
        if ($sourceHash -ne $copyHash) { $problems += "hash differs: $relative" }
    }
    # The lines are written to the pipeline one by one; the caller collects them with @().
    $problems
}

# The Run value that holds the launch-at-login command. Returns $null when the value is absent.
function Get-RunValue {
    param([string]$KeyPath)
    if (-not (Test-Path -LiteralPath $KeyPath)) { return $null }
    $item = Get-ItemProperty -LiteralPath $KeyPath -ErrorAction SilentlyContinue
    if (($null -eq $item) -or ($item.PSObject.Properties.Name -notcontains $runValueName)) { return $null }
    return [string]$item.$runValueName
}

function Set-RunValue {
    param([string]$KeyPath, [string]$Command)
    if (-not (Test-Path -LiteralPath $KeyPath)) { New-Item -Path $KeyPath -Force | Out-Null }
    New-ItemProperty -Path $KeyPath -Name $runValueName -Value $Command -PropertyType String -Force | Out-Null
}

# Returns $true when a value was removed, $false when none existed.
function Remove-RunValue {
    param([string]$KeyPath)
    if ($null -eq (Get-RunValue -KeyPath $KeyPath)) { return $false }
    Remove-ItemProperty -Path $KeyPath -Name $runValueName -ErrorAction Stop
    return $true
}

# Runs schtasks.exe quietly and returns its exit code. cmd.exe keeps the error text of schtasks away from PowerShell,
# which would turn it into an error record under $ErrorActionPreference = 'Stop'.
function Invoke-Schtasks {
    param([string]$Arguments)
    cmd.exe /d /c "schtasks.exe $Arguments >nul 2>&1" | Out-Null
    return $LASTEXITCODE
}

# True when the elevated mode task exists (ADR 0010). schtasks /Query only reads, so no elevation is needed.
function Test-ElevatedTask {
    param([string]$Name)
    return ((Invoke-Schtasks "/Query /TN $Name") -eq 0)
}

# True when this user's launch-at-login value or Start menu shortcut points at $ExePath. It is used only for a folder that
# holds Vitalis.exe and no marker, which is an install of an older version. Nothing else counts as an earlier install.
function Test-LegacyInstall {
    param([string]$ExePath)
    $runCommand = Get-RunValue -KeyPath $RunKeyPath
    if (($null -ne $runCommand) -and $runCommand.StartsWith('"' + $ExePath + '"', [StringComparison]::OrdinalIgnoreCase)) {
        return $true
    }
    $shortcut = Join-Path $StartMenuDir $shortcutName
    if (Test-Path -LiteralPath $shortcut -PathType Leaf) {
        $target = ''
        $shell = New-Object -ComObject WScript.Shell
        try {
            $link = $shell.CreateShortcut($shortcut)
            $target = [string]$link.TargetPath
        }
        finally {
            [System.Runtime.InteropServices.Marshal]::ReleaseComObject($shell) | Out-Null
        }
        if ($target -ieq $ExePath) { return $true }
    }
    return $false
}

# Returns the GPU preference data of the exe path $Name, or $null when the key or the value is absent.
function Get-GpuPreference {
    param([string]$KeyPath, [string]$Name)
    if (-not (Test-Path -LiteralPath $KeyPath)) { return $null }
    $item = Get-ItemProperty -LiteralPath $KeyPath -ErrorAction SilentlyContinue
    if (($null -eq $item) -or ($item.PSObject.Properties.Name -notcontains $Name)) { return $null }
    return [string]$item.$Name
}

# Writes the integrated GPU preference for the exe path $Name only when no value with that name exists, so a value the
# user set in Windows is kept. Returns $true when the value was written, $false when one already existed.
function Set-GpuPreferenceIfMissing {
    param([string]$KeyPath, [string]$Name)
    if ($null -ne (Get-GpuPreference -KeyPath $KeyPath -Name $Name)) { return $false }
    if (-not (Test-Path -LiteralPath $KeyPath)) { New-Item -Path $KeyPath -Force | Out-Null }
    New-ItemProperty -Path $KeyPath -Name $Name -Value $gpuPreferenceValue -PropertyType String | Out-Null
    return $true
}

try {
    $sourceDir = Resolve-FullPath $PSScriptRoot
    $installFull = Resolve-FullPath $InstallDir
    $exePath = Join-Path $installFull $exeName
    $settingsExePath = Join-Path $installFull $settingsExeName
    $shortcutPath = Join-Path $StartMenuDir $shortcutName

    if ($installFull -match '^[A-Za-z]:$') {
        Fail "Refusing to install into a drive root: $InstallDir"
    }
    if (-not (Test-IsInsideProfile -Path $installFull)) {
        Fail "The install folder must be inside your user profile ($env:USERPROFILE): $installFull"
    }
    if ((Test-IsUnder -Path $installFull -Dir $sourceDir) -or (Test-IsUnder -Path $sourceDir -Dir $installFull)) {
        Fail "The install folder and the package folder must not overlap: $installFull"
    }

    # The package must be complete. A partial copy would install an app that cannot start.
    foreach ($relative in $requiredFiles) {
        if (-not (Test-Path -LiteralPath (Join-Path $sourceDir $relative) -PathType Leaf)) {
            Fail "This is not a complete Vitalis package: $relative is missing. Run the installer from the extracted zip folder."
        }
    }
    foreach ($relative in $requiredFolders) {
        if (-not (Test-Path -LiteralPath (Join-Path $sourceDir $relative) -PathType Container)) {
            Fail "This is not a complete Vitalis package: the $relative folder is missing."
        }
    }

    # An existing install folder must be empty or an earlier install of this app (see the header). Anything else is left alone.
    $markerPath = Join-Path $installFull $markerName
    if (Test-Path -LiteralPath $installFull) {
        if (-not (Test-Path -LiteralPath $installFull -PathType Container)) {
            Fail "The install path is a file: $installFull"
        }
    }
    $isUpgrade = $false
    if (Test-Path -LiteralPath $installFull -PathType Container) {
        if (@(Get-ChildItem -LiteralPath $installFull -Force).Count -gt 0) {
            if (Test-Path -LiteralPath $markerPath -PathType Leaf) {
                $isUpgrade = $true
            }
            elseif ((Test-Path -LiteralPath $exePath -PathType Leaf) -and (Test-LegacyInstall -ExePath $exePath)) {
                $isUpgrade = $true
            }
            else {
                Fail "The folder is not empty and is not an earlier Vitalis install (it has no install marker, $markerName): $installFull. Choose another -InstallDir, or move the folder aside."
            }
        }
    }

    # Stop only the running copies from this install folder, so that the files can be replaced.
    Stop-AppFromDir -Dir $installFull

    # Copy to a sibling folder first and check every copied file against the package. Only then swap the
    # folders, so that a failed copy leaves the previous install in place.
    $parent = Split-Path -Parent $installFull
    $leaf = Split-Path -Leaf $installFull
    New-Item -ItemType Directory -Force -Path $parent | Out-Null
    $token = [guid]::NewGuid().ToString('N')
    $stageDir = Join-Path $parent ($leaf + '.new-' + $token)
    $backupDir = Join-Path $parent ($leaf + '.old-' + $token)
    $fileCount = 0
    try {
        Copy-Tree -Source $sourceDir -Destination $stageDir
        $problems = @(Get-TreeMismatches -Source $sourceDir -Copy $stageDir)
        if ($problems.Count -gt 0) {
            throw ('The copy does not match the package: ' + ($problems -join '; '))
        }
        $fileCount = @(Get-ChildItem -LiteralPath $stageDir -Recurse -File -Force).Count
        $hadFolder = Test-Path -LiteralPath $installFull
        if ($hadFolder) { [System.IO.Directory]::Move($installFull, $backupDir) }
        try {
            [System.IO.Directory]::Move($stageDir, $installFull)
        }
        catch {
            if ($hadFolder) { [System.IO.Directory]::Move($backupDir, $installFull) }
            throw
        }
    }
    catch {
        if (Test-Path -LiteralPath $stageDir) {
            Remove-Item -LiteralPath $stageDir -Recurse -Force -ErrorAction SilentlyContinue
        }
        $hint = 'The previous install was kept.'
        if (Test-Path -LiteralPath $backupDir) { $hint = "The previous files are in $backupDir." }
        Fail "Could not install into $installFull ($($_.Exception.Message)). $hint Quit Vitalis and run the installer again."
    }
    # The marker is written after the swap, so it is never part of the package and the uninstaller can tell this folder
    # from a folder of the user's own. It is ASCII text, one line.
    Set-Content -LiteralPath $markerPath -Value 'Vitalis install marker. Written by Install-Vitalis.ps1; Uninstall-Vitalis.ps1 removes the folder only when this file is present.' -Encoding ASCII
    if (Test-Path -LiteralPath $backupDir) {
        try {
            Remove-Item -LiteralPath $backupDir -Recurse -Force -ErrorAction Stop
        }
        catch {
            Write-Warning "The old files in $backupDir could not be deleted. Delete that folder by hand."
        }
    }

    if (-not $NoStartMenuShortcut) {
        New-Item -ItemType Directory -Force -Path $StartMenuDir | Out-Null
        $shell = New-Object -ComObject WScript.Shell
        try {
            $shortcut = $shell.CreateShortcut($shortcutPath)
            $shortcut.TargetPath = $exePath
            $shortcut.WorkingDirectory = $installFull
            $shortcut.Description = $shortcutDescription
            # The icon is the first icon resource of Vitalis.exe.
            $shortcut.IconLocation = "$exePath,0"
            $shortcut.Save()
        }
        finally {
            [System.Runtime.InteropServices.Marshal]::ReleaseComObject($shell) | Out-Null
        }
    }

    # FR-024 (spec.md, General tab): "start at login, on by default after install". A first install
    # therefore writes the Run value. A reinstall keeps the choice the user made in the app: an existing
    # value is rewritten so that it points at the new path, and a missing value stays missing. -NoRunValue
    # removes the value. The value has the same form the app writes, so the app reads it as on.
    # ADR 0010: when the elevated mode task exists it starts Vitalis at sign-in, so the Run value is never written
    # here (a second, non-elevated start would follow). A stale value is removed; the task is left as it is.
    $runBefore = Get-RunValue -KeyPath $RunKeyPath
    $runCommand = '"' + $exePath + '"' + $runArgument
    $elevatedTaskPresent = Test-ElevatedTask -Name $TaskName
    if ($elevatedTaskPresent) {
        Remove-RunValue -KeyPath $RunKeyPath | Out-Null
        $runState = 'set by the elevated mode task (no Run value)'
    }
    elseif ($NoRunValue) {
        Remove-RunValue -KeyPath $RunKeyPath | Out-Null
        $runState = 'off'
    }
    elseif ((-not $isUpgrade) -or ($null -ne $runBefore)) {
        Set-RunValue -KeyPath $RunKeyPath -Command $runCommand
        $readBack = Get-RunValue -KeyPath $RunKeyPath
        if ($readBack -cne $runCommand) {
            throw 'The Run value did not match after writing.'
        }
        $runState = 'on'
    }
    else {
        $runState = 'off (kept as set in the app)'
    }

    # GPU preference of the two apps (see the header). A missing value is written as the integrated GPU (power saving); an
    # existing value is the user's choice and is kept. A failure is a warning, never an install failure: the app still runs,
    # with the GPU that Windows picks for it. This runs before the optional start, so the first start already uses it.
    $gpuStates = @()
    foreach ($gpuExePath in @($exePath, $settingsExePath)) {
        $gpuExeName = Split-Path -Leaf $gpuExePath
        try {
            if (Set-GpuPreferenceIfMissing -KeyPath $GpuPreferenceKeyPath -Name $gpuExePath) {
                $gpuStates += "$gpuExeName written"
            }
            else {
                $gpuStates += "$gpuExeName kept, already set"
            }
        }
        catch {
            $gpuStates += "$gpuExeName not written"
            Write-Warning "Could not write the GPU preference of $gpuExeName in $GpuPreferenceKeyPath ($($_.Exception.Message)). Set it in Windows Settings > System > Display > Graphics if needed."
        }
    }

    if ($Start) {
        Start-Process -FilePath $exePath -WorkingDirectory $installFull
    }

    Write-Host ''
    Write-Host "Vitalis installed in $installFull ($fileCount files, SHA-256 checked against the package)"
    if ($NoStartMenuShortcut) {
        Write-Host 'Start menu shortcut: not created'
    }
    else {
        Write-Host "Start menu shortcut: $shortcutPath"
    }
    Write-Host "Start at sign-in: $runState"
    Write-Host "Integrated GPU preference: $($gpuStates -join ', ')"
    if ($elevatedTaskPresent) {
        Write-Host "Note: the elevated mode task $TaskName is present. It starts Vitalis at sign-in; the start at login"
        Write-Host '      setting still decides whether a sign-in start runs. The task is not changed by this install.'
    }
    Write-Host 'Remove it with Uninstall-Vitalis.ps1 in the install folder.'
    exit 0
}
catch {
    Fail $_.Exception.Message
}
