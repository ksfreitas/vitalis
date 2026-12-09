<#
.SYNOPSIS
Removes Vitalis for the current user. Administrator rights are not needed.

.DESCRIPTION
Stops Vitalis.exe and VitalisSettings.exe only when they run from the install folder. Then it removes
the HKCU Run value named Vitalis, the GPU preference values of Vitalis.exe and VitalisSettings.exe, the Start menu
shortcut Vitalis.lnk and the install folder. The GPU preference key itself and its other values are kept.
When the optional elevated mode task exists (\Vitalis\Vitalis, ADR 0010), it deletes that task too. Deleting
a task that needs elevation asks for it once (UAC), only when the script runs interactively.
The settings and logs folder, %LOCALAPPDATA%\Vitalis, is kept unless -RemoveUserData is given.
When Vitalis installed the PawnIO driver for the optional elevated mode (ADR 0018), the marker value
PawnIOInstalledByVitalis = 1 in HKLM\SOFTWARE\Vitalis says so. Then this script runs the PawnIO uninstaller,
C:\Program Files\PawnIO\uninstall.exe -uninstall -silent, after Vitalis has quit, removes the marker value, and deletes
the marker key only when no other value or subkey is left in it. Exit code 3010 (restart needed) counts as removed. Without
the marker, PawnIO is left alone. The uninstaller needs administrator rights: when this uninstall is not elevated, the
uninstaller is not started (no UAC prompt), a warning says that PawnIO was left in place, the marker is kept, and the rest
of the uninstall goes on.
Nothing else is changed except this PawnIO step.

The install folder is removed only when it holds the install marker .vitalis-installed, which
Install-Vitalis.ps1 writes. Any other folder is refused before a step runs, so a folder of the user's own, or the
folder of an extracted zip, is never deleted. A folder of an install made before the marker existed is upgraded with
Install-Vitalis.ps1 first, which adds the marker.

This script can run from inside the install folder. It moves its own working folder out of the
install folder before it deletes it.

.PARAMETER InstallDir
Install folder. Default: the folder this script is in when it contains Vitalis.exe, otherwise
%LOCALAPPDATA%\Programs\Vitalis. It must be inside the user profile and must hold the install marker .vitalis-installed.
When the script runs from its own folder without a marker, pass -InstallDir to name the install folder.

.PARAMETER RemoveUserData
Also delete the settings and logs folder (see -DataDir). Without this switch the folder is kept.

.PARAMETER DataDir
Settings and logs folder. Default: %LOCALAPPDATA%\Vitalis. The tests use a temporary folder.

.PARAMETER StartMenuDir
Folder of the Start menu shortcut. Default: the per-user Programs folder. The tests use a temporary folder.

.PARAMETER RunKeyPath
Registry key of the launch-at-login value. Default: the HKCU Run key. The tests use a scratch key.

.PARAMETER TaskName
Full path of the elevated mode task to delete when it exists. Default: \Vitalis\Vitalis (ADR 0010). The tests use a
scratch task name, never the default.

.PARAMETER GpuPreferenceKeyPath
Registry key of the GPU preference values of Vitalis.exe and VitalisSettings.exe. Default:
HKCU\Software\Microsoft\DirectX\UserGpuPreferences. The tests use a scratch key.

.PARAMETER NoElevationPrompt
Do not ask for elevation to delete the task. Without it, an access-denied delete is repeated by one elevated step
(UAC), only when the script runs interactively. The tests pass this switch.

.PARAMETER PawnIoUninstallerPath
PawnIO uninstaller that runs when the PawnIO marker is 1. Default: C:\Program Files\PawnIO\uninstall.exe (ADR 0018). The
tests use a harmless fake exe, never the default.

.PARAMETER PawnIoMarkerKey
Registry key of the PawnIO marker value PawnIOInstalledByVitalis. Default: HKLM\SOFTWARE\Vitalis (ADR 0018). The tests use
a scratch key, never the default.

.PARAMETER AssumeElevation
Tests only. Elevated or NotElevated replaces the check of the process token in the PawnIO step; Actual (the default) asks
Windows. The tests use it so that the PawnIO branches do not depend on the account that runs them.

.NOTES
Exit codes: 0 when every step succeeded, 1 when a step failed or the install folder was refused.
Each failed step is named on stderr. The PawnIO step is a warning and does not change the exit code.
#>
[CmdletBinding()]
param(
    [string]$InstallDir = '',

    [switch]$RemoveUserData,

    [string]$DataDir = (Join-Path $env:LOCALAPPDATA 'Vitalis'),

    [string]$StartMenuDir = ([Environment]::GetFolderPath('Programs')),

    [string]$RunKeyPath = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run',

    [string]$TaskName = '\Vitalis\Vitalis',

    [string]$GpuPreferenceKeyPath = 'HKCU:\Software\Microsoft\DirectX\UserGpuPreferences',

    [switch]$NoElevationPrompt,

    # PawnIO (ADR 0018). The tests point these at a harmless fake exe and a scratch key. The defaults are the real PawnIO
    # uninstaller and the real marker key.
    [string]$PawnIoUninstallerPath = 'C:\Program Files\PawnIO\uninstall.exe',

    [string]$PawnIoMarkerKey = 'HKLM:\SOFTWARE\Vitalis',

    # Tests only. Elevated or NotElevated replaces the check of the process token in the PawnIO step; Actual asks Windows.
    [ValidateSet('Actual', 'Elevated', 'NotElevated')]
    [string]$AssumeElevation = 'Actual'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# These names must match the app and the installer. See Install-Vitalis.ps1 and LoginItem.cpp.
$runValueName = 'Vitalis'
$exeName = 'Vitalis.exe'
$settingsExeName = 'VitalisSettings.exe'
$markerName = '.vitalis-installed'
$processNames = @('Vitalis', 'VitalisSettings')
$shortcutName = 'Vitalis.lnk'
# PawnIO marker (ADR 0018), written by the elevated helper in HKLM\SOFTWARE\Vitalis after Vitalis installed PawnIO.
$pawnIoMarkerValueName = 'PawnIOInstalledByVitalis'

# Removal steps keep going after a failure, so one run reports every step that failed.
$failures = New-Object System.Collections.Generic.List[string]

function Fail {
    param([string]$Message)
    [Console]::Error.WriteLine("ERROR: $Message")
    exit 1
}

function Add-Failure {
    param([string]$Step, [string]$Message)
    $script:failures.Add("$Step ($Message)")
    [Console]::Error.WriteLine("ERROR: $Step failed: $Message")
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

# Stops the running copies of the app whose image is inside $Dir. Throws when a copy cannot be stopped.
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
                    throw "Could not stop $name (PID $($proc.Id)) in $Dir. Quit Vitalis and run the uninstaller again."
                }
            }
        }
    }
}

# The Run value that holds the launch-at-login command. Returns $null when the value is absent.
function Get-RunValue {
    param([string]$KeyPath)
    if (-not (Test-Path -LiteralPath $KeyPath)) { return $null }
    $item = Get-ItemProperty -LiteralPath $KeyPath -ErrorAction SilentlyContinue
    if (($null -eq $item) -or ($item.PSObject.Properties.Name -notcontains $runValueName)) { return $null }
    return [string]$item.$runValueName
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

# Deletes the elevated mode task. Returns $true when the task is gone. A delete the account may not make is retried
# by one elevated schtasks run, started with the UAC prompt, only when allowed (interactive runs). Otherwise the task
# is left and the caller reports it.
function Remove-ElevatedTask {
    param([string]$Name, [bool]$AllowElevationPrompt)
    Invoke-Schtasks "/Delete /TN $Name /F" | Out-Null
    if (-not (Test-ElevatedTask -Name $Name)) { return $true }
    if (-not $AllowElevationPrompt) { return $false }
    try {
        # Each argument is one element of the array, so $Name is never parsed as script text. The name is quoted, so a space in
        # it does not split the argument.
        Start-Process -FilePath 'schtasks.exe' -ArgumentList @('/Delete', '/TN', ('"{0}"' -f $Name), '/F') -Verb RunAs -Wait
    }
    catch {
        # The UAC prompt was declined or failed. The task check below decides.
    }
    return (-not (Test-ElevatedTask -Name $Name))
}

# Deletes the task folder when it is empty. Best effort: Windows may refuse without elevation, and then the empty
# folder stays. Nothing else in the folder is touched.
function Remove-EmptyTaskFolder {
    param([string]$FolderPath)
    try {
        $service = New-Object -ComObject Schedule.Service
        try {
            $service.Connect()
            $root = $service.GetFolder('\')
            $root.DeleteFolder($FolderPath.TrimStart('\'), 0)
        }
        finally {
            [void][System.Runtime.InteropServices.Marshal]::ReleaseComObject($service)
        }
    }
    catch {
        # A folder that still holds tasks, or that Windows keeps, stays as it is.
    }
}

# Returns the GPU preference data of the exe path $Name, or $null when the key or the value is absent.
function Get-GpuPreference {
    param([string]$KeyPath, [string]$Name)
    if (-not (Test-Path -LiteralPath $KeyPath)) { return $null }
    $item = Get-ItemProperty -LiteralPath $KeyPath -ErrorAction SilentlyContinue
    if (($null -eq $item) -or ($item.PSObject.Properties.Name -notcontains $Name)) { return $null }
    return [string]$item.$Name
}

# Returns $true when the GPU preference value $Name was removed, $false when none existed. The key itself is kept.
function Remove-GpuPreference {
    param([string]$KeyPath, [string]$Name)
    if ($null -eq (Get-GpuPreference -KeyPath $KeyPath -Name $Name)) { return $false }
    Remove-ItemProperty -Path $KeyPath -Name $Name -ErrorAction Stop
    # Read back: the value must be gone under this exact name.
    if ($null -ne (Get-GpuPreference -KeyPath $KeyPath -Name $Name)) { throw "The GPU preference value $Name is still present after the removal." }
    return $true
}

# Returns the value of PawnIOInstalledByVitalis in the marker key (1 when Vitalis installed PawnIO), or $null when the key or
# the value is absent. Reading HKLM needs no elevation.
function Get-PawnIoMarker {
    param([string]$KeyPath)
    if (-not (Test-Path -LiteralPath $KeyPath)) { return $null }
    $item = Get-ItemProperty -LiteralPath $KeyPath -ErrorAction SilentlyContinue
    if (($null -eq $item) -or ($item.PSObject.Properties.Name -notcontains $pawnIoMarkerValueName)) { return $null }
    return $item.$pawnIoMarkerValueName
}

# Removes the PawnIO marker value, then deletes the marker key only when no other value and no subkey is left in it. Returns
# $true when the key was deleted. Writing HKLM needs administrator rights.
function Remove-PawnIoMarker {
    param([string]$KeyPath)
    Remove-ItemProperty -Path $KeyPath -Name $pawnIoMarkerValueName -ErrorAction Stop
    $key = Get-Item -LiteralPath $KeyPath -ErrorAction Stop
    if (($key.ValueCount -eq 0) -and ($key.SubKeyCount -eq 0)) {
        Remove-Item -LiteralPath $KeyPath -ErrorAction Stop
        return $true
    }
    return $false
}

# True when the process runs with administrator rights (its token is elevated). -AssumeElevation replaces the check for the tests.
function Test-IsElevated {
    if ($AssumeElevation -eq 'Elevated') { return $true }
    if ($AssumeElevation -eq 'NotElevated') { return $false }
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal $identity
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

try {
    # Leave the install folder first: a process whose current folder is inside it blocks its deletion.
    # Set-Location moves only the PowerShell location, so the process current directory is moved too.
    Set-Location -LiteralPath $env:TEMP
    [System.IO.Directory]::SetCurrentDirectory($env:TEMP)

    $scriptDir = Resolve-FullPath $PSScriptRoot
    $targetInstall = $InstallDir
    $targetFromScriptDir = $false
    if ([string]::IsNullOrEmpty($targetInstall)) {
        if (Test-Path -LiteralPath (Join-Path $scriptDir $exeName) -PathType Leaf) {
            $targetInstall = $scriptDir
            $targetFromScriptDir = $true
        }
        else {
            $targetInstall = Join-Path $env:LOCALAPPDATA 'Programs\Vitalis'
        }
    }
    $installFull = Resolve-FullPath $targetInstall
    $markerPath = Join-Path $installFull $markerName
    $shortcutPath = Join-Path $StartMenuDir $shortcutName
    $dataFull = Resolve-FullPath $DataDir

    if ($installFull -match '^[A-Za-z]:$') {
        Fail "Refusing to remove a drive root: $targetInstall"
    }
    if (-not (Test-IsInsideProfile -Path $installFull)) {
        Fail "Refusing to remove a folder outside your user profile: $installFull"
    }
    # Only a folder that Install-Vitalis.ps1 made (it holds the marker) is removed. Anything else is refused before any step runs.
    if (Test-Path -LiteralPath $installFull) {
        if (-not (Test-Path -LiteralPath $installFull -PathType Container)) {
            Fail "The install path is a file, nothing was removed: $installFull"
        }
        if (-not (Test-Path -LiteralPath $markerPath -PathType Leaf)) {
            if ($targetFromScriptDir) {
                Fail "Refusing to remove the folder this script runs from: $installFull has no install marker ($markerName), so nothing was removed. Pass -InstallDir with the install folder to name it explicitly."
            }
            Fail "Refusing to remove ${installFull}: it has no install marker ($markerName), so Install-Vitalis.ps1 did not make it. Nothing was removed."
        }
    }
    $installExists = Test-Path -LiteralPath $installFull -PathType Container

    try {
        Stop-AppFromDir -Dir $installFull
    }
    catch {
        Add-Failure 'Stop Vitalis' $_.Exception.Message
    }

    try {
        if (Remove-RunValue -KeyPath $RunKeyPath) {
            Write-Host "Removed: Run value $runValueName in $RunKeyPath"
        }
    }
    catch {
        Add-Failure 'Remove the launch-at-login value' $_.Exception.Message
    }

    # GPU preference values of the two apps (see Install-Vitalis.ps1). Only these two values are removed. The key and every
    # other value stay, and a value that is not there is not an error.
    foreach ($gpuExePath in @((Join-Path $installFull $exeName), (Join-Path $installFull $settingsExeName))) {
        try {
            if (Remove-GpuPreference -KeyPath $GpuPreferenceKeyPath -Name $gpuExePath) {
                Write-Host "Removed: GPU preference value $gpuExePath in $GpuPreferenceKeyPath"
            }
        }
        catch {
            Add-Failure 'Remove the GPU preference value' "$gpuExePath could not be removed: $($_.Exception.Message)"
        }
    }

    # ADR 0010: the elevated mode task starts Vitalis at sign-in, so it is removed with the app. Its folder goes too
    # when it is empty.
    try {
        if (Test-ElevatedTask -Name $TaskName) {
            $allowPrompt = ([Environment]::UserInteractive -and (-not $NoElevationPrompt))
            if (Remove-ElevatedTask -Name $TaskName -AllowElevationPrompt $allowPrompt) {
                Remove-EmptyTaskFolder -FolderPath (Split-Path -Parent $TaskName)
                Write-Host "Removed: elevated mode task $TaskName"
            }
            else {
                Add-Failure 'Remove the elevated mode task' "task left: $TaskName could not be deleted without elevation. Delete it in Task Scheduler, or run the uninstaller again and accept the elevation prompt."
            }
        }
    }
    catch {
        Add-Failure 'Remove the elevated mode task' $_.Exception.Message
    }

    try {
        if (Test-Path -LiteralPath $shortcutPath -PathType Leaf) {
            Remove-Item -LiteralPath $shortcutPath -Force
            Write-Host "Removed: $shortcutPath"
        }
    }
    catch {
        Add-Failure 'Remove the Start menu shortcut' $_.Exception.Message
    }

    # PawnIO (ADR 0018). The elevated helper writes the marker only after Vitalis installed PawnIO, so only that case removes
    # it. Without the marker, PawnIO belongs to someone else and is left alone. Running the PawnIO uninstaller and deleting
    # the marker need administrator rights; without them this step is a warning, and nothing else fails because of it.
    try {
        $pawnIoMarker = Get-PawnIoMarker -KeyPath $PawnIoMarkerKey
        if ($pawnIoMarker -ne 1) {
            Write-Host 'PawnIO: not installed by Vitalis (no marker), so it is left as it is.'
        }
        elseif (-not (Test-IsElevated)) {
            # The PawnIO uninstaller needs administrator rights. Without them it is not started, so no UAC prompt is shown. The marker
            # is kept, and a later uninstall from an elevated PowerShell removes PawnIO.
            Write-Warning 'PawnIO was left in place: this uninstall is not elevated, so the PawnIO uninstaller was not started and the PawnIO marker is kept. Run the uninstaller from an elevated PowerShell, or remove PawnIO in Apps & features.'
        }
        elseif (-not (Test-Path -LiteralPath $PawnIoUninstallerPath -PathType Leaf)) {
            Write-Warning "PawnIO uninstaller not found: $PawnIoUninstallerPath. PawnIO is not removed and the marker is kept."
        }
        else {
            # The uninstaller runs silently and is waited for. A failure is only a warning, and the marker key is kept so that
            # PawnIO does not stay installed with no record that Vitalis put it there.
            $pawnIoExit = $null
            try {
                $pawnIoProcess = Start-Process -FilePath $PawnIoUninstallerPath -ArgumentList '-uninstall -silent' -Wait -PassThru -WindowStyle Hidden
                $pawnIoExit = $pawnIoProcess.ExitCode
            }
            catch {
                Write-Warning "The PawnIO uninstaller could not be run ($($_.Exception.Message)). PawnIO was not removed by this uninstall."
            }
            # 0 and 3010 (ERROR_SUCCESS_REBOOT_REQUIRED) both mean that PawnIO is removed; 3010 needs a restart to finish.
            $pawnIoRemoved = (($pawnIoExit -eq 0) -or ($pawnIoExit -eq 3010))
            if ($pawnIoRemoved) {
                Write-Host 'PawnIO: uninstalled.'
                if ($pawnIoExit -eq 3010) { Write-Host 'PawnIO: a restart is needed to finish the removal.' }
            }
            elseif ($null -ne $pawnIoExit) {
                Write-Warning "The PawnIO uninstaller exited with code $pawnIoExit. PawnIO may still be installed; check Apps & features."
            }
            if ($pawnIoRemoved) {
                try {
                    $markerKeyDeleted = Remove-PawnIoMarker -KeyPath $PawnIoMarkerKey
                    Write-Host "Removed: marker value $pawnIoMarkerValueName in $PawnIoMarkerKey"
                    if ($markerKeyDeleted) { Write-Host "Removed: marker key $PawnIoMarkerKey (it held no other values)" }
                    else { Write-Host "Kept: marker key $PawnIoMarkerKey (it holds other values or subkeys)" }
                }
                catch {
                    Write-Warning "Could not remove the PawnIO marker in $PawnIoMarkerKey ($($_.Exception.Message)). Deleting it needs administrator rights."
                }
            }
            else {
                Write-Warning "The marker key $PawnIoMarkerKey is kept because PawnIO was not removed."
            }
        }
    }
    catch {
        Write-Warning "Could not read the marker key $PawnIoMarkerKey ($($_.Exception.Message)). PawnIO was left as it is."
    }

    if ($installExists) {
        # Retry briefly: antivirus scans and handle releases can hold files for a moment after the app stops.
        $removed = $false
        $lastError = ''
        for ($attempt = 1; ($attempt -le 5) -and (-not $removed); $attempt++) {
            try {
                Remove-Item -LiteralPath $installFull -Recurse -Force -ErrorAction Stop
                $removed = $true
            }
            catch {
                $lastError = $_.Exception.Message
                if ($attempt -lt 5) { Start-Sleep -Milliseconds 500 }
            }
        }
        if ($removed) {
            Write-Host "Removed: $installFull"
        }
        else {
            Add-Failure 'Remove the install folder' "$installFull could not be removed after 5 attempts: $lastError Quit Vitalis and run the uninstaller again."
        }
    }

    try {
        if (Test-Path -LiteralPath $dataFull -PathType Container) {
            if ($RemoveUserData) {
                if (((Split-Path -Leaf $dataFull) -ne 'Vitalis') -or (-not (Test-IsInsideProfile -Path $dataFull))) {
                    throw "Refusing to delete an unexpected folder: $dataFull"
                }
                Remove-Item -LiteralPath $dataFull -Recurse -Force -ErrorAction Stop
                Write-Host "Removed: $dataFull"
            }
            else {
                Write-Host "Kept settings and logs: $dataFull (pass -RemoveUserData to delete them)"
            }
        }
    }
    catch {
        Add-Failure 'Remove the settings and logs' $_.Exception.Message
    }

    Write-Host ''
    if ($failures.Count -gt 0) {
        [Console]::Error.WriteLine('ERROR: The uninstall did not finish. Failed steps: ' + ($failures -join '; '))
        exit 1
    }
    Write-Host 'Vitalis was removed.'
    exit 0
}
catch {
    Fail $_.Exception.Message
}
