<#
.SYNOPSIS
Round-trip test for Install-Vitalis.ps1 and Uninstall-Vitalis.ps1. The CI job (T116) runs this script.

.DESCRIPTION
Runs the install and uninstall scripts as separate Windows PowerShell processes, with temporary folders
and a scratch registry key. Without -PackageDir it builds a fake package in %TEMP%. The Vitalis.exe of
the fake package is a copy of ping.exe, so the test can start a real process from the install folder and
check that the next install stops it.

With -PackageDir, the test installs and uninstalls a copy of that folder (for example dist\Vitalis).
The copy is made in %TEMP% without the build marker. The installer scripts are the ones in the copy when
the folder has them. dist\Vitalis does not: build-app.ps1 adds the scripts to the zip root only, so the
scripts from packaging\windows are used then (the same files the zip gets). The real Vitalis.exe is never
started: a copy of ping.exe under the install folder stands in for it.

Prints one PASS or FAIL line per assertion. Exit code 0 when every assertion passes, 1 otherwise.

The test never writes the real HKCU Run key or the real HKCU DirectX UserGpuPreferences key (that key is only read,
before and after, to show that it did not change), and never creates %LOCALAPPDATA%\Vitalis or
%LOCALAPPDATA%\Programs\Vitalis. Its scratch keys and temporary folders are removed at the end.

The elevated mode task (\Vitalis\Vitalis, ADR 0010) is never created, changed or deleted by this test: its presence is
only compared before and after. The task handling of Install and Uninstall runs on the scratch task \Vitalis-Test\Task,
registered with a least-privilege copy of the logon task XML. If the account may not register that task without
elevation, those checks are skipped and the run says so.

The PawnIO step of Uninstall (ADR 0018) is tested with three fake uninstallers in the temporary folder and a scratch marker
key under HKCU: a copy of ping.exe, which exits 1 (the marker is kept), an uninstall-ok.cmd file, which exits 0 (the
marker is removed), and an uninstall-restart.cmd file, which exits 3010 (the marker is removed and a restart is noted).
The runs of those checks pass -AssumeElevation Elevated, so the result does not depend on the account that runs the test.
A run with -AssumeElevation NotElevated checks that the uninstaller is not started and the marker is kept. The fake package holds fake PawnIO files. The real PawnIO and the real HKLM key are never named by
this test; the real HKLM marker is only compared before and after.

The refusals are checked on stderr, where the scripts write their ERROR lines. A folder that holds Vitalis.exe but no
install marker (.vitalis-installed) is refused by both scripts, and its files stay. Uninstall 1 also stops a stand-in
copy of ping.exe that runs from the install folder, and the test asserts that it exited.

.PARAMETER PackageDir
Package folder to install and uninstall instead of the fake package, for example dist\Vitalis. It must
contain Vitalis.exe, VitalisSettings.exe, Vitalis.pri, licenses\ and pawnio\. A relative path resolves from the current folder.

.PARAMETER RequireTaskChecks
Count a skipped elevated mode task check as a failed check. The CI workflow passes it, so the task checks cannot be
skipped there without the run failing.
#>
[CmdletBinding()]
param(
    [string]$PackageDir = '',

    [switch]$RequireTaskChecks
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$realRunKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$scratchRoot = 'HKCU:\Software\Vitalis-Test'
$scratchRunKey = 'HKCU:\Software\Vitalis-Test\Run'
# GPU preference key (see Install-Vitalis.ps1). The scratch key lives under $scratchRoot; the real key is only read.
$realGpuKey = 'HKCU:\Software\Microsoft\DirectX\UserGpuPreferences'
$scratchGpuKey = 'HKCU:\Software\Vitalis-Test\UserGpuPreferences'
$gpuIntegratedValue = 'GpuPreference=1;'
$gpuHighValue = 'GpuPreference=2;'
$runValueName = 'Vitalis'
$realDataDir = Join-Path $env:LOCALAPPDATA 'Vitalis'
$realInstallDir = Join-Path $env:LOCALAPPDATA 'Programs\Vitalis'
# The elevated mode task (ADR 0010) is never named by this test except the real one, which is only compared before and
# after. Every install and uninstall below passes the scratch task name.
$realTaskName = '\Vitalis\Vitalis'
$scratchTaskName = '\Vitalis-Test\Task'
$scratchTaskFolderName = 'Vitalis-Test'
# Written by build-app.ps1 into dist\Vitalis; the release zip does not hold it.
$buildMarkerName = '.vitalis-dist'
# Written by Install-Vitalis.ps1 into the install folder after the copy; it is not part of the package.
$installMarkerName = '.vitalis-installed'
# PawnIO (ADR 0018). The install must copy these files. The marker branch of Uninstall runs against a fake uninstaller and the
# scratch key below, never against the real PawnIO or the real HKLM key.
$pawnioFiles = @(
    'pawnio\PawnIO_setup.exe',
    'pawnio\modules\AMDFamily17.bin',
    'pawnio\modules\IntelMSR.bin',
    'pawnio\modules\LpcIO.bin',
    'pawnio\modules\SmbusPIIX4.bin',
    'pawnio\modules\SmbusI801.bin'
)
$realPawnIoKey = 'HKLM:\SOFTWARE\Vitalis'
$scratchPawnIoKey = 'HKCU:\Software\Vitalis-Test\Vitalis'
$pawnIoMarkerValueName = 'PawnIOInstalledByVitalis'

$passedCount = 0
$failedCount = 0
$skippedCount = 0

function Assert-Check {
    param([string]$Name, [bool]$Passed, [string]$Detail = '')
    if ($Passed) {
        $script:passedCount++
        Write-Host "PASS $Name"
    }
    else {
        $script:failedCount++
        if ([string]::IsNullOrEmpty($Detail)) { Write-Host "FAIL $Name" }
        else { Write-Host "FAIL $Name - $Detail" }
    }
}

# Paths are passed with quotes, so folders with spaces survive the command line of powershell.exe.
function Quote-Arg {
    param([string]$Value)
    return '"' + $Value + '"'
}

# Runs a script in its own powershell.exe and returns the exit code, stdout lines and stderr lines. The two streams go to
# separate temporary files: under $ErrorActionPreference = 'Stop', a native command's stderr would become an error record.
function Invoke-Script {
    param([string]$ScriptPath, [string[]]$Arguments)
    $argList = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', (Quote-Arg $ScriptPath)) + $Arguments
    $outFile = [System.IO.Path]::GetTempFileName()
    $errFile = [System.IO.Path]::GetTempFileName()
    try {
        $proc = Start-Process -FilePath 'powershell.exe' -ArgumentList $argList -NoNewWindow -Wait -PassThru -RedirectStandardOutput $outFile -RedirectStandardError $errFile
        $stdout = @(Get-Content -LiteralPath $outFile -ErrorAction SilentlyContinue)
        $stderr = @(Get-Content -LiteralPath $errFile -ErrorAction SilentlyContinue)
        return [pscustomobject]@{ ExitCode = $proc.ExitCode; Output = $stdout; Error = $stderr }
    }
    finally {
        Remove-Item -LiteralPath $outFile, $errFile -Force -ErrorAction SilentlyContinue
    }
}

function Get-RunValueData {
    param([string]$KeyPath)
    if (-not (Test-Path -LiteralPath $KeyPath)) { return $null }
    $item = Get-ItemProperty -LiteralPath $KeyPath -ErrorAction SilentlyContinue
    if (($null -eq $item) -or ($item.PSObject.Properties.Name -notcontains $runValueName)) { return $null }
    return [string]$item.$runValueName
}

function Set-ScratchRunValue {
    param([string]$Command)
    New-ItemProperty -Path $scratchRunKey -Name $runValueName -Value $Command -PropertyType String -Force | Out-Null
}

# Returns the string data of the named value in the key, or $null when the key or the value is absent.
function Get-NamedValueData {
    param([string]$KeyPath, [string]$Name)
    if (-not (Test-Path -LiteralPath $KeyPath)) { return $null }
    $item = Get-ItemProperty -LiteralPath $KeyPath -ErrorAction SilentlyContinue
    if (($null -eq $item) -or ($item.PSObject.Properties.Name -notcontains $Name)) { return $null }
    return [string]$item.$Name
}

# Presets a value of the scratch GPU key (the key is created when missing).
function Set-ScratchGpuValue {
    param([string]$Name, [string]$Value)
    if (-not (Test-Path -LiteralPath $scratchGpuKey)) { New-Item -Path $scratchGpuKey -Force | Out-Null }
    New-ItemProperty -Path $scratchGpuKey -Name $Name -Value $Value -PropertyType String -Force | Out-Null
}

# Returns the values of the real GPU preference key as text lines, so that a change can be seen. Read only.
function Get-RealGpuSnapshot {
    if (-not (Test-Path -LiteralPath $realGpuKey)) { return '(no key)' }
    $key = Get-Item -LiteralPath $realGpuKey
    $lines = @($key.GetValueNames() | Sort-Object | ForEach-Object { $_ + '=' + [string]$key.GetValue($_) })
    return ($lines -join "`n")
}

# Runs schtasks.exe quietly and returns its exit code. cmd.exe keeps the error text of schtasks away from PowerShell,
# which would turn it into an error record under $ErrorActionPreference = 'Stop'.
function Invoke-Schtasks {
    param([string]$Arguments)
    cmd.exe /d /c "schtasks.exe $Arguments >nul 2>&1" | Out-Null
    return $LASTEXITCODE
}

# True when a task with that full path exists. Read-only. The name is quoted for cmd.exe, so a path with spaces survives.
function Test-TaskPresent {
    param([string]$Name)
    return ((Invoke-Schtasks "/Query /TN $(Quote-Arg $Name)") -eq 0)
}

# The least-privilege copy of the logon task XML (ADR 0010): the shape of BuildLogonTaskXml in
# native/windows/Platform/ElevatedTask.cpp with RunLevel LeastPrivilege. Its action runs cmd.exe and never Vitalis.
function New-ScratchTaskXml {
    param([string]$Path, [string]$User)
    $escUser = [System.Security.SecurityElement]::Escape($User)
    $escCommand = [System.Security.SecurityElement]::Escape((Join-Path $env:SystemRoot 'System32\cmd.exe'))
    $escFolder = [System.Security.SecurityElement]::Escape((Join-Path $env:SystemRoot 'System32'))
    $lines = @(
        '<?xml version="1.0" encoding="UTF-16"?>',
        '<Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">',
        '  <RegistrationInfo>',
        '    <Description>Round-trip test task (ADR 0010). Not the elevated mode task.</Description>',
        '  </RegistrationInfo>',
        '  <Triggers>',
        '    <LogonTrigger>',
        '      <Enabled>true</Enabled>',
        "      <UserId>$escUser</UserId>",
        '    </LogonTrigger>',
        '  </Triggers>',
        '  <Principals>',
        '    <Principal id="Author">',
        "      <UserId>$escUser</UserId>",
        '      <LogonType>InteractiveToken</LogonType>',
        '      <RunLevel>LeastPrivilege</RunLevel>',
        '    </Principal>',
        '  </Principals>',
        '  <Settings>',
        '    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>',
        '    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>',
        '    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>',
        '    <AllowHardTerminate>true</AllowHardTerminate>',
        '    <StartWhenAvailable>true</StartWhenAvailable>',
        '    <Enabled>true</Enabled>',
        '    <Hidden>false</Hidden>',
        '    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>',
        '    <Priority>7</Priority>',
        '  </Settings>',
        '  <Actions Context="Author">',
        '    <Exec>',
        "      <Command>$escCommand</Command>",
        '      <Arguments>/c exit 0</Arguments>',
        "      <WorkingDirectory>$escFolder</WorkingDirectory>",
        '    </Exec>',
        '  </Actions>',
        '</Task>'
    )
    [System.IO.File]::WriteAllText($Path, (($lines -join "`n") + "`n"), [System.Text.Encoding]::Unicode)
}

# Deletes the empty scratch folder \Vitalis-Test (best effort). Only that name is passed here.
function Remove-ScratchTaskFolder {
    try {
        $service = New-Object -ComObject Schedule.Service
        try {
            $service.Connect()
            $root = $service.GetFolder('\')
            $root.DeleteFolder($scratchTaskFolderName, 0)
        }
        finally {
            [void][System.Runtime.InteropServices.Marshal]::ReleaseComObject($service)
        }
    }
    catch {
        # A folder that still holds something stays.
    }
}

# Returns one text line per difference between the package and the copy. Empty when they match.
function Get-TreeMismatches {
    param([string]$Source, [string]$Copy)
    $problems = @()
    if (-not (Test-Path -LiteralPath $Copy -PathType Container)) {
        $problems += "folder missing: $Copy"
        return $problems
    }
    $sourceFiles = @(Get-ChildItem -LiteralPath $Source -Recurse -File -Force)
    # The install marker is written into the copy only, so it is left out of the count.
    $copyFiles = @(Get-ChildItem -LiteralPath $Copy -Recurse -File -Force | Where-Object { $_.Name -ne $installMarkerName })
    if ($copyFiles.Count -ne $sourceFiles.Count) {
        $problems += "file count differs: $($copyFiles.Count) installed, $($sourceFiles.Count) in the package"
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

# Returns one text line per PawnIO file in $pawnioFiles that is missing from the copy or differs from the package. Empty when all match.
function Get-PawnIoMismatches {
    param([string]$Source, [string]$Copy)
    $problems = @()
    foreach ($relative in $pawnioFiles) {
        $sourceFile = Join-Path $Source $relative
        $copyFile = Join-Path $Copy $relative
        if (-not (Test-Path -LiteralPath $sourceFile -PathType Leaf)) { $problems += "not in the package: $relative"; continue }
        if (-not (Test-Path -LiteralPath $copyFile -PathType Leaf)) { $problems += "missing $relative"; continue }
        $sourceHash = (Get-FileHash -LiteralPath $sourceFile -Algorithm SHA256).Hash
        $copyHash = (Get-FileHash -LiteralPath $copyFile -Algorithm SHA256).Hash
        if ($sourceHash -ne $copyHash) { $problems += "hash differs: $relative" }
    }
    # The lines are written to the pipeline one by one; the caller collects them with @().
    $problems
}

function Get-ShortcutInfo {
    param([string]$Path)
    $shell = New-Object -ComObject WScript.Shell
    try {
        $link = $shell.CreateShortcut($Path)
        return [pscustomobject]@{ Target = [string]$link.TargetPath }
    }
    finally {
        [System.Runtime.InteropServices.Marshal]::ReleaseComObject($shell) | Out-Null
    }
}

function Test-LeftoverFolders {
    param([string]$Parent)
    $leftovers = @(Get-ChildItem -LiteralPath $Parent -Force | Where-Object { ($_.Name -like 'Vitalis.new-*') -or ($_.Name -like 'Vitalis.old-*') })
    return ($leftovers.Count -gt 0)
}

function New-FakeDataFolder {
    param([string]$Path)
    New-Item -ItemType Directory -Force -Path $Path | Out-Null
    Set-Content -LiteralPath (Join-Path $Path 'settings.json') -Value '{"launch_at_login":true}' -Encoding ascii
    Set-Content -LiteralPath (Join-Path $Path 'state.json') -Value '{}' -Encoding ascii
    Set-Content -LiteralPath (Join-Path $Path 'history.vtr') -Value 'fake history' -Encoding ascii
    Set-Content -LiteralPath (Join-Path $Path 'vitalis.log') -Value 'fake log' -Encoding ascii
}

# Copies a package folder the way the release zip holds it: every file except the build marker.
function Copy-PackageFolder {
    param([string]$Source, [string]$Destination)
    New-Item -ItemType Directory -Force -Path $Destination | Out-Null
    foreach ($item in @(Get-ChildItem -LiteralPath $Source -Force)) {
        $target = Join-Path $Destination $item.Name
        if ($item.PSIsContainer) {
            Copy-PackageFolder -Source $item.FullName -Destination $target
        }
        elseif ($item.Name -ne $buildMarkerName) {
            Copy-Item -LiteralPath $item.FullName -Destination $target -Force
        }
    }
}

# -PackageDir is checked before anything is created, so a wrong folder changes nothing.
$packageSource = $null
if (-not [string]::IsNullOrWhiteSpace($PackageDir)) {
    if (-not (Test-Path -LiteralPath $PackageDir -PathType Container)) {
        Write-Host "FAIL -PackageDir is not a folder: $PackageDir"
        exit 1
    }
    $packageSource = (Resolve-Path -LiteralPath $PackageDir).ProviderPath
    $missingParts = @(@('Vitalis.exe', 'VitalisSettings.exe', 'Vitalis.pri', 'licenses', 'pawnio') | Where-Object {
        -not (Test-Path -LiteralPath (Join-Path $packageSource $_))
    })
    if ($missingParts.Count -gt 0) {
        Write-Host ('FAIL -PackageDir is not a Vitalis package folder, missing: ' + ($missingParts -join ', '))
        exit 1
    }
}

$token = [guid]::NewGuid().ToString('N')
# %TEMP% can be in the 8.3 form (the GitHub runner gives C:\Users\RUNNER~1\...). Windows reports the paths of the installed
# files in the long form, so the expected paths and the relative paths of the SHA-256 check are built from the long form.
if (-not ('VitalisTest.LongPath' -as [type])) {
    Add-Type -Namespace 'VitalisTest' -Name 'LongPath' -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("kernel32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode, SetLastError = true)]
public static extern uint GetLongPathNameW(string shortPath, System.Text.StringBuilder longPath, uint bufferLength);
'@
}
$longBuffer = New-Object System.Text.StringBuilder 32768
$longLength = [VitalisTest.LongPath]::GetLongPathNameW($env:TEMP, $longBuffer, 32768)
$tempRoot = if ($longLength -gt 0) { $longBuffer.ToString() } else { $env:TEMP }
$root = Join-Path $tempRoot ('VitalisInstallTest-' + $token)
$pkg = Join-Path $root 'package'
$installDir = Join-Path $root 'Programs\Vitalis'
$declineDir = Join-Path $root 'Programs\NotVitalis'
$startMenu = Join-Path $root 'StartMenu'
$dataDir = Join-Path $root 'Data\Vitalis'
$installedExe = Join-Path $installDir 'Vitalis.exe'
$installedSettingsExe = Join-Path $installDir 'VitalisSettings.exe'
# A GPU preference value of another app in the same scratch key. The uninstall must leave it alone.
$unrelatedGpuExe = 'C:\Test\Unrelated\Other.exe'
$installedUninstall = Join-Path $installDir 'Uninstall-Vitalis.ps1'
$shortcutPath = Join-Path $startMenu 'Vitalis.lnk'
$expectedRunValue = '"' + $installedExe + '" --background'
$installScript = Join-Path $pkg 'Install-Vitalis.ps1'
$uninstallScript = Join-Path $pkg 'Uninstall-Vitalis.ps1'

# Every override points at a temporary folder or the scratch key. The defaults are never used here.
$installArgs = @('-InstallDir', (Quote-Arg $installDir), '-StartMenuDir', (Quote-Arg $startMenu), '-RunKeyPath', (Quote-Arg $scratchRunKey), '-TaskName', (Quote-Arg $scratchTaskName), '-GpuPreferenceKeyPath', (Quote-Arg $scratchGpuKey))
# -NoElevationPrompt keeps any UAC prompt out of the test.
# The PawnIO switches of Uninstall point at a fake uninstaller and a scratch key in every uninstall run of this test, so the
# real PawnIO and the real HKLM key are never used. The fake is created by the PawnIO checks below.
$fakePawnIoExe = Join-Path $root 'PawnIO\uninstall.exe'
$pawnIoArgs = @('-PawnIoUninstallerPath', (Quote-Arg $fakePawnIoExe), '-PawnIoMarkerKey', (Quote-Arg $scratchPawnIoKey), '-AssumeElevation', 'Elevated')
$baseUninstallArgs = @('-InstallDir', (Quote-Arg $installDir), '-DataDir', (Quote-Arg $dataDir), '-StartMenuDir', (Quote-Arg $startMenu), '-RunKeyPath', (Quote-Arg $scratchRunKey), '-TaskName', (Quote-Arg $scratchTaskName), '-GpuPreferenceKeyPath', (Quote-Arg $scratchGpuKey), '-NoElevationPrompt')
$uninstallArgs = $baseUninstallArgs + $pawnIoArgs
$pingProcess = $null
$standInProcess = $null

# State of the real machine before the test. The final checks compare with it.
$realRunBefore = Get-RunValueData -KeyPath $realRunKey
$realDataExisted = Test-Path -LiteralPath $realDataDir
$realInstallExisted = Test-Path -LiteralPath $realInstallDir
$realTaskExisted = Test-TaskPresent -Name $realTaskName
$realGpuBefore = Get-RealGpuSnapshot
$realPawnIoBefore = Get-NamedValueData -KeyPath $realPawnIoKey -Name $pawnIoMarkerValueName
Write-Host ('Before: real Run value present: ' + ($null -ne $realRunBefore) + '; real data folder exists: ' + $realDataExisted + '; real install folder exists: ' + $realInstallExisted + '; real elevated mode task present: ' + $realTaskExisted)

try {
    if (Test-Path -LiteralPath $scratchRoot) { Remove-Item -LiteralPath $scratchRoot -Recurse -Force }

    if ($null -eq $packageSource) {
        # Fake package with the layout of the release zip.
        New-Item -ItemType Directory -Force -Path (Join-Path $pkg 'licenses'), (Join-Path $pkg 'runtime\sub') | Out-Null
        Copy-Item -LiteralPath (Join-Path $env:SystemRoot 'System32\ping.exe') -Destination (Join-Path $pkg 'Vitalis.exe')
        Set-Content -LiteralPath (Join-Path $pkg 'VitalisSettings.exe') -Value 'fake settings app' -Encoding ascii
        Set-Content -LiteralPath (Join-Path $pkg 'Vitalis.pri') -Value 'fake resource index' -Encoding ascii
        Set-Content -LiteralPath (Join-Path $pkg 'licenses\LICENSE-TEST.txt') -Value 'fake license' -Encoding ascii
        Set-Content -LiteralPath (Join-Path $pkg 'runtime\sub\payload.bin') -Value 'fake runtime file' -Encoding ascii
        # One fake file per name in $pawnioFiles, so the install's required-file check and the hash checks run on them.
        foreach ($relative in $pawnioFiles) {
            $pawnioTarget = Join-Path $pkg $relative
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $pawnioTarget) | Out-Null
            Set-Content -LiteralPath $pawnioTarget -Value ('fake ' + $relative) -Encoding ascii
        }
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Install-Vitalis.ps1') -Destination $installScript
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Uninstall-Vitalis.ps1') -Destination $uninstallScript
    }
    else {
        # Copy of the package folder. The installer scripts stay the ones in the folder when it has them.
        Copy-PackageFolder -Source $packageSource -Destination $pkg
        Write-Host "Package under test: $packageSource (copied to $pkg)"
        foreach ($scriptName in @('Install-Vitalis.ps1', 'Uninstall-Vitalis.ps1')) {
            $scriptTarget = Join-Path $pkg $scriptName
            if (Test-Path -LiteralPath $scriptTarget -PathType Leaf) {
                $scriptOrigin = 'the package folder'
            }
            else {
                Copy-Item -LiteralPath (Join-Path $PSScriptRoot $scriptName) -Destination $scriptTarget
                $scriptOrigin = 'packaging\windows (the package folder has none)'
            }
            Write-Host "Installer script ${scriptName}: from $scriptOrigin"
        }
    }

    # A package without the resource index of the tray menu is not complete (ADR 0008): the installer refuses it.
    $priPath = Join-Path $pkg 'Vitalis.pri'
    $priAside = Join-Path $root 'Vitalis.pri'
    Move-Item -LiteralPath $priPath -Destination $priAside
    $r = Invoke-Script -ScriptPath $installScript -Arguments $installArgs
    $priText = (($r.Output + $r.Error) -join ' ')
    Assert-Check 'install 0: a package without Vitalis.pri is refused' (($r.ExitCode -ne 0) -and ($priText -match 'Vitalis\.pri')) ("exit code $($r.ExitCode): " + $priText)
    Assert-Check 'install 0: nothing is installed' (-not (Test-Path -LiteralPath $installDir))
    Move-Item -LiteralPath $priAside -Destination $priPath

    # Install 1: fresh install. Launch at login is on by default (FR-024).
    $r = Invoke-Script -ScriptPath $installScript -Arguments $installArgs
    Assert-Check 'install 1: exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | '))
    $diff = @(Get-TreeMismatches -Source $pkg -Copy $installDir)
    Assert-Check 'install 1: installed files match the package by SHA-256' ($diff.Count -eq 0) ($diff -join '; ')
    $pawnioDiff = @(Get-PawnIoMismatches -Source $pkg -Copy $installDir)
    Assert-Check 'install 1: pawnio folder holds PawnIO_setup.exe and the five modules, matching the package by SHA-256' ($pawnioDiff.Count -eq 0) ($pawnioDiff -join '; ')
    Assert-Check 'install 1: Start menu shortcut exists' (Test-Path -LiteralPath $shortcutPath -PathType Leaf)
    $shortcut = Get-ShortcutInfo -Path $shortcutPath
    Assert-Check 'install 1: shortcut targets the installed Vitalis.exe' ($shortcut.Target -eq $installedExe) ("target '" + $shortcut.Target + "'")
    $runNow = Get-RunValueData -KeyPath $scratchRunKey
    Assert-Check 'install 1: launch-at-login value has the form the app writes' ($runNow -ceq $expectedRunValue) ("value '" + $runNow + "'")
    Assert-Check 'install 1: no staging or backup folder left beside the install folder' (-not (Test-LeftoverFolders -Parent (Split-Path -Parent $installDir)))
    Assert-Check 'install 1: install marker written in the install folder' (Test-Path -LiteralPath (Join-Path $installDir $installMarkerName) -PathType Leaf)
    $gpuNow = Get-NamedValueData -KeyPath $scratchGpuKey -Name $installedExe
    Assert-Check 'install 1: GPU preference of Vitalis.exe is GpuPreference=1;' ($gpuNow -ceq $gpuIntegratedValue) ("value '" + $gpuNow + "'")
    $gpuNow = Get-NamedValueData -KeyPath $scratchGpuKey -Name $installedSettingsExe
    Assert-Check 'install 1: GPU preference of VitalisSettings.exe is GpuPreference=1;' ($gpuNow -ceq $gpuIntegratedValue) ("value '" + $gpuNow + "'")

    # A running copy of Vitalis.exe from the install folder. The next install must stop it. With a real package the
    # installed Vitalis.exe is never started: a copy of ping.exe in a subfolder of the install folder stands in for it.
    # The subfolder is under the install folder, so the next install stops this process and then removes the subfolder.
    if ($null -eq $packageSource) {
        $runningExe = $installedExe
    }
    else {
        $runningExe = Join-Path $installDir 'standin\Vitalis.exe'
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $runningExe) | Out-Null
        Copy-Item -LiteralPath (Join-Path $env:SystemRoot 'System32\ping.exe') -Destination $runningExe
    }
    $pingProcess = Start-Process -FilePath $runningExe -ArgumentList '-n 600 127.0.0.1' -WindowStyle Hidden -PassThru

    # Install 2: upgrade over a running copy. Idempotent: one shortcut, one value, the same files.
    $r = Invoke-Script -ScriptPath $installScript -Arguments $installArgs
    Assert-Check 'install 2 (upgrade): exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | '))
    Assert-Check 'install 2: the running Vitalis.exe from the install folder was stopped' ($pingProcess.HasExited)
    $diff = @(Get-TreeMismatches -Source $pkg -Copy $installDir)
    Assert-Check 'install 2: installed files match the package by SHA-256' ($diff.Count -eq 0) ($diff -join '; ')
    $shortcutCount = @(Get-ChildItem -LiteralPath $startMenu -Filter '*.lnk' -File -Force).Count
    Assert-Check 'install 2: exactly one Start menu shortcut' ($shortcutCount -eq 1) "found $shortcutCount"
    $runNow = Get-RunValueData -KeyPath $scratchRunKey
    Assert-Check 'install 2: one launch-at-login value (names are unique), in the app form' ($runNow -ceq $expectedRunValue) ("value '" + $runNow + "'")
    Assert-Check 'install 2: no staging or backup folder left' (-not (Test-LeftoverFolders -Parent (Split-Path -Parent $installDir)))

    # Install 3: upgrade after the user turned launch at login off in the app (the value is removed).
    # The upgrade keeps that choice and does not write the value again.
    Remove-ItemProperty -Path $scratchRunKey -Name $runValueName
    $r = Invoke-Script -ScriptPath $installScript -Arguments $installArgs
    Assert-Check 'install 3 (upgrade): exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | '))
    Assert-Check 'install 3: launch-at-login stays off after an upgrade' ($null -eq (Get-RunValueData -KeyPath $scratchRunKey))

    # Install 4: -NoRunValue removes an existing value. The value is set first, as the app sets it.
    Set-ScratchRunValue -Command $expectedRunValue
    $r = Invoke-Script -ScriptPath $installScript -Arguments ($installArgs + @('-NoRunValue'))
    Assert-Check 'install 4 (-NoRunValue): exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | '))
    Assert-Check 'install 4 (-NoRunValue): launch-at-login value removed' ($null -eq (Get-RunValueData -KeyPath $scratchRunKey))
    Set-ScratchRunValue -Command $expectedRunValue

    # Uninstall 1: run from the install folder, as a user would. Settings and logs must stay. Before it runs, a stand-in
    # copy of ping.exe is started from a subfolder of the install folder: the uninstaller must stop it before the delete.
    # The real Vitalis.exe is never started, also with -PackageDir.
    $standInExe = Join-Path $installDir 'standin-uninstall\Vitalis.exe'
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $standInExe) | Out-Null
    Copy-Item -LiteralPath (Join-Path $env:SystemRoot 'System32\ping.exe') -Destination $standInExe
    $standInProcess = Start-Process -FilePath $standInExe -ArgumentList '-n 600 127.0.0.1' -WindowStyle Hidden -PassThru
    New-FakeDataFolder -Path $dataDir
    # An unrelated GPU preference value in the same key. The uninstall removes the two Vitalis values and must leave it alone.
    Set-ScratchGpuValue -Name $unrelatedGpuExe -Value $gpuHighValue
    $r = Invoke-Script -ScriptPath $installedUninstall -Arguments $uninstallArgs
    Assert-Check 'uninstall 1 (run from the install folder): exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | ') + ' ' + ($r.Error -join ' | '))
    Assert-Check 'uninstall 1: the running copy from the install folder was stopped' ($standInProcess.HasExited)
    Assert-Check 'uninstall 1: install folder removed' (-not (Test-Path -LiteralPath $installDir))
    Assert-Check 'uninstall 1: Start menu shortcut removed' (-not (Test-Path -LiteralPath $shortcutPath))
    Assert-Check 'uninstall 1: launch-at-login value removed' ($null -eq (Get-RunValueData -KeyPath $scratchRunKey))
    Assert-Check 'uninstall 1: GPU preference of Vitalis.exe removed' ($null -eq (Get-NamedValueData -KeyPath $scratchGpuKey -Name $installedExe))
    Assert-Check 'uninstall 1: GPU preference of VitalisSettings.exe removed' ($null -eq (Get-NamedValueData -KeyPath $scratchGpuKey -Name $installedSettingsExe))
    Assert-Check 'uninstall 1: GPU preference key and its unrelated value kept' ((Test-Path -LiteralPath $scratchGpuKey) -and ((Get-NamedValueData -KeyPath $scratchGpuKey -Name $unrelatedGpuExe) -ceq $gpuHighValue))
    $dataKept = (Test-Path -LiteralPath (Join-Path $dataDir 'settings.json') -PathType Leaf) -and
        (Test-Path -LiteralPath (Join-Path $dataDir 'state.json') -PathType Leaf) -and
        (Test-Path -LiteralPath (Join-Path $dataDir 'history.vtr') -PathType Leaf) -and
        (Test-Path -LiteralPath (Join-Path $dataDir 'vitalis.log') -PathType Leaf)
    Assert-Check 'uninstall 1: settings, state, history and logs kept without -RemoveUserData' $dataKept

    # Uninstall 2: the install folder is already gone. Recreate the data and remove it with -RemoveUserData.
    New-FakeDataFolder -Path $dataDir
    $r = Invoke-Script -ScriptPath $uninstallScript -Arguments ($uninstallArgs + @('-RemoveUserData'))
    Assert-Check 'uninstall 2 (-RemoveUserData): exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | '))
    Assert-Check 'uninstall 2 (-RemoveUserData): settings and logs folder removed' (-not (Test-Path -LiteralPath $dataDir))

    # Install 5: a first install (the install folder is gone) over a preset value. The preset GpuPreference=2; of
    # VitalisSettings.exe is the user's choice and stays; the missing value of Vitalis.exe is written as GpuPreference=1;.
    Set-ScratchGpuValue -Name $installedSettingsExe -Value $gpuHighValue
    $r = Invoke-Script -ScriptPath $installScript -Arguments $installArgs
    Assert-Check 'install 5 (preset GPU value): exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | ') + ' ' + ($r.Error -join ' | '))
    $gpuNow = Get-NamedValueData -KeyPath $scratchGpuKey -Name $installedSettingsExe
    Assert-Check 'install 5: preset GpuPreference=2; of VitalisSettings.exe is kept' ($gpuNow -ceq $gpuHighValue) ("value '" + $gpuNow + "'")
    $gpuNow = Get-NamedValueData -KeyPath $scratchGpuKey -Name $installedExe
    Assert-Check 'install 5: GPU preference of Vitalis.exe is written as GpuPreference=1;' ($gpuNow -ceq $gpuIntegratedValue) ("value '" + $gpuNow + "'")

    # Uninstall 3: removes the install of install 5. Both GPU values go, the preset one too; the unrelated value stays.
    $r = Invoke-Script -ScriptPath $installedUninstall -Arguments $uninstallArgs
    Assert-Check 'uninstall 3: exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | ') + ' ' + ($r.Error -join ' | '))
    Assert-Check 'uninstall 3: GPU preference values of both apps removed' (($null -eq (Get-NamedValueData -KeyPath $scratchGpuKey -Name $installedExe)) -and ($null -eq (Get-NamedValueData -KeyPath $scratchGpuKey -Name $installedSettingsExe)))
    Assert-Check 'uninstall 3: unrelated GPU value kept' ((Get-NamedValueData -KeyPath $scratchGpuKey -Name $unrelatedGpuExe) -ceq $gpuHighValue)

    # PawnIO marker branch of Uninstall (ADR 0018). The failing fake is a copy of ping.exe. It does not take -uninstall, so it
    # exits 1: the uninstaller reports that as a warning, keeps the marker and goes on. The succeeding fake is a .cmd file
    # that exits 0 for any arguments. The marker is a DWORD in the scratch key. The install folder is gone here, so these
    # runs remove nothing but the PawnIO step. The package copy of the script is used.
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $fakePawnIoExe) | Out-Null
    Copy-Item -LiteralPath (Join-Path $env:SystemRoot 'System32\ping.exe') -Destination $fakePawnIoExe
    # Marker absent: PawnIO is left alone, and the run says so in one line.
    Remove-Item -LiteralPath $scratchPawnIoKey -Recurse -Force -ErrorAction SilentlyContinue
    $r = Invoke-Script -ScriptPath $uninstallScript -Arguments $uninstallArgs
    Assert-Check 'uninstall without the PawnIO marker: exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | ') + ' ' + ($r.Error -join ' | '))
    Assert-Check 'uninstall without the PawnIO marker: PawnIO is left alone and the run says so' (($r.Output -join ' ') -match 'left as it is')

    # (a) Marker present and the failing fake (the copy of ping.exe) runs: its failure is only a warning, the exit code stays 0,
    # and the marker key is kept, because PawnIO was not removed.
    New-Item -Path $scratchPawnIoKey -Force | Out-Null
    New-ItemProperty -Path $scratchPawnIoKey -Name $pawnIoMarkerValueName -Value 1 -PropertyType DWord -Force | Out-Null
    $r = Invoke-Script -ScriptPath $uninstallScript -Arguments $uninstallArgs
    $pawnIoText = (($r.Output + $r.Error) -join ' ')
    Assert-Check 'uninstall with a failing PawnIO uninstaller: exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | ') + ' ' + ($r.Error -join ' | '))
    Assert-Check 'uninstall with a failing PawnIO uninstaller: the marker key is kept' ($null -ne (Get-NamedValueData -KeyPath $scratchPawnIoKey -Name $pawnIoMarkerValueName))
    Assert-Check 'uninstall with a failing PawnIO uninstaller: the output names PawnIO, the failed exit code and the kept marker' (($pawnIoText -match 'PawnIO uninstaller exited with code [1-9]') -and ($pawnIoText -match 'is kept because PawnIO was not removed')) $pawnIoText

    # (b) Marker present and the succeeding fake (uninstall-ok.cmd, exits 0) runs: PawnIO is reported as uninstalled and the
    # marker key is removed. Uninstall starts the .cmd file with Start-Process, which runs it through cmd.exe.
    $okPawnIoExe = Join-Path $root 'PawnIO\uninstall-ok.cmd'
    Set-Content -LiteralPath $okPawnIoExe -Value '@exit /b 0' -Encoding ascii
    New-Item -Path $scratchPawnIoKey -Force | Out-Null
    New-ItemProperty -Path $scratchPawnIoKey -Name $pawnIoMarkerValueName -Value 1 -PropertyType DWord -Force | Out-Null
    $okPawnIoArgs = $baseUninstallArgs + @('-PawnIoUninstallerPath', (Quote-Arg $okPawnIoExe), '-PawnIoMarkerKey', (Quote-Arg $scratchPawnIoKey), '-AssumeElevation', 'Elevated')
    $r = Invoke-Script -ScriptPath $uninstallScript -Arguments $okPawnIoArgs
    $pawnIoText = (($r.Output + $r.Error) -join ' ')
    Assert-Check 'uninstall with a succeeding PawnIO uninstaller: exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | ') + ' ' + ($r.Error -join ' | '))
    Assert-Check 'uninstall with a succeeding PawnIO uninstaller: the marker key is removed' (-not (Test-Path -LiteralPath $scratchPawnIoKey))
    Assert-Check 'uninstall with a succeeding PawnIO uninstaller: the output reports PawnIO as uninstalled' ($pawnIoText -match 'PawnIO: uninstalled') $pawnIoText

    # (c) Exit code 3010 (a restart is needed): the removal counts as done, so the marker value is removed and the output notes
    # the restart. The marker key holds one more value here, so the key stays, with that value.
    $restartPawnIoExe = Join-Path $root 'PawnIO\uninstall-restart.cmd'
    Set-Content -LiteralPath $restartPawnIoExe -Value '@exit /b 3010' -Encoding ascii
    New-Item -Path $scratchPawnIoKey -Force | Out-Null
    New-ItemProperty -Path $scratchPawnIoKey -Name $pawnIoMarkerValueName -Value 1 -PropertyType DWord -Force | Out-Null
    New-ItemProperty -Path $scratchPawnIoKey -Name 'OtherValue' -Value 'keep' -PropertyType String -Force | Out-Null
    $restartPawnIoArgs = $baseUninstallArgs + @('-PawnIoUninstallerPath', (Quote-Arg $restartPawnIoExe), '-PawnIoMarkerKey', (Quote-Arg $scratchPawnIoKey), '-AssumeElevation', 'Elevated')
    $r = Invoke-Script -ScriptPath $uninstallScript -Arguments $restartPawnIoArgs
    $pawnIoText = (($r.Output + $r.Error) -join ' ')
    Assert-Check 'uninstall with exit code 3010: exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | ') + ' ' + ($r.Error -join ' | '))
    Assert-Check 'uninstall with exit code 3010: the marker value is removed' ($null -eq (Get-NamedValueData -KeyPath $scratchPawnIoKey -Name $pawnIoMarkerValueName))
    Assert-Check 'uninstall with exit code 3010: the other value of the marker key is kept' ((Get-NamedValueData -KeyPath $scratchPawnIoKey -Name 'OtherValue') -ceq 'keep')
    Assert-Check 'uninstall with exit code 3010: PawnIO is reported as uninstalled and a restart is noted' (($pawnIoText -match 'PawnIO: uninstalled') -and ($pawnIoText -match 'restart')) $pawnIoText

    # (d) Not elevated (-AssumeElevation NotElevated): the uninstaller is not started, so the one that would succeed (uninstall-ok.cmd)
    # does not run. The marker value stays, and the warning says that PawnIO was left in place.
    New-Item -Path $scratchPawnIoKey -Force | Out-Null
    New-ItemProperty -Path $scratchPawnIoKey -Name $pawnIoMarkerValueName -Value 1 -PropertyType DWord -Force | Out-Null
    $notElevatedPawnIoArgs = $baseUninstallArgs + @('-PawnIoUninstallerPath', (Quote-Arg $okPawnIoExe), '-PawnIoMarkerKey', (Quote-Arg $scratchPawnIoKey), '-AssumeElevation', 'NotElevated')
    $r = Invoke-Script -ScriptPath $uninstallScript -Arguments $notElevatedPawnIoArgs
    $pawnIoText = (($r.Output + $r.Error) -join ' ')
    Assert-Check 'uninstall not elevated: exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | ') + ' ' + ($r.Error -join ' | '))
    Assert-Check 'uninstall not elevated: the uninstaller is not started, so the marker value is kept' ($null -ne (Get-NamedValueData -KeyPath $scratchPawnIoKey -Name $pawnIoMarkerValueName))
    Assert-Check 'uninstall not elevated: the output says PawnIO was left in place' ($pawnIoText -match 'PawnIO was left in place') $pawnIoText
    Assert-Check 'uninstall not elevated: PawnIO is not reported as uninstalled' ($pawnIoText -notmatch 'PawnIO: uninstalled') $pawnIoText
    Remove-Item -LiteralPath $scratchPawnIoKey -Recurse -Force -ErrorAction SilentlyContinue

    # Marker present and the uninstaller is missing: PawnIO is not touched, the marker is kept, and the exit code stays 0.
    New-Item -Path $scratchPawnIoKey -Force | Out-Null
    New-ItemProperty -Path $scratchPawnIoKey -Name $pawnIoMarkerValueName -Value 1 -PropertyType DWord -Force | Out-Null
    $missingPawnIoArgs = $baseUninstallArgs + @('-PawnIoUninstallerPath', (Quote-Arg (Join-Path $root 'PawnIO\missing.exe')), '-PawnIoMarkerKey', (Quote-Arg $scratchPawnIoKey), '-AssumeElevation', 'Elevated')
    $r = Invoke-Script -ScriptPath $uninstallScript -Arguments $missingPawnIoArgs
    Assert-Check 'uninstall with the PawnIO marker and no uninstaller: exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | ') + ' ' + ($r.Error -join ' | '))
    Assert-Check 'uninstall with the PawnIO marker and no uninstaller: the marker is kept' ($null -ne (Get-NamedValueData -KeyPath $scratchPawnIoKey -Name $pawnIoMarkerValueName))
    Remove-Item -LiteralPath $scratchPawnIoKey -Recurse -Force -ErrorAction SilentlyContinue

    # Refusals: a folder that Install-Vitalis.ps1 did not make is neither installed into nor removed. Each refusal must exit
    # with 1 and name the cause on stderr, so a crash with another exit code cannot pass as a refusal.
    New-Item -ItemType Directory -Force -Path $declineDir | Out-Null
    Set-Content -LiteralPath (Join-Path $declineDir 'keep.txt') -Value 'keep' -Encoding ascii
    $r = Invoke-Script -ScriptPath $installScript -Arguments @('-InstallDir', (Quote-Arg $declineDir), '-StartMenuDir', (Quote-Arg $startMenu), '-RunKeyPath', (Quote-Arg $scratchRunKey), '-TaskName', (Quote-Arg $scratchTaskName), '-GpuPreferenceKeyPath', (Quote-Arg $scratchGpuKey))
    Assert-Check 'install refuses a non-empty folder without an install marker and keeps its files' (($r.ExitCode -eq 1) -and (($r.Error -join ' ') -match 'no install marker') -and (Test-Path -LiteralPath (Join-Path $declineDir 'keep.txt') -PathType Leaf)) ("exit code $($r.ExitCode), stderr: " + ($r.Error -join ' | '))
    $declineUninstallArgs = @('-InstallDir', (Quote-Arg $declineDir), '-DataDir', (Quote-Arg $dataDir), '-StartMenuDir', (Quote-Arg $startMenu), '-RunKeyPath', (Quote-Arg $scratchRunKey), '-TaskName', (Quote-Arg $scratchTaskName), '-GpuPreferenceKeyPath', (Quote-Arg $scratchGpuKey), '-NoElevationPrompt') + $pawnIoArgs
    $r = Invoke-Script -ScriptPath $uninstallScript -Arguments $declineUninstallArgs
    Assert-Check 'uninstall refuses a folder without an install marker and keeps its files' (($r.ExitCode -eq 1) -and (($r.Error -join ' ') -match 'no install marker') -and (Test-Path -LiteralPath (Join-Path $declineDir 'keep.txt') -PathType Leaf)) ("exit code $($r.ExitCode), stderr: " + ($r.Error -join ' | '))

    # A folder with Vitalis.exe and keep.txt but no marker: the copy of an older install that no run value or shortcut
    # points at. Install and uninstall both refuse it, and both files stay.
    $foreignDir = Join-Path $root 'Programs\Foreign'
    New-Item -ItemType Directory -Force -Path $foreignDir | Out-Null
    Copy-Item -LiteralPath (Join-Path $env:SystemRoot 'System32\ping.exe') -Destination (Join-Path $foreignDir 'Vitalis.exe')
    Set-Content -LiteralPath (Join-Path $foreignDir 'keep.txt') -Value 'keep' -Encoding ascii
    $r = Invoke-Script -ScriptPath $installScript -Arguments @('-InstallDir', (Quote-Arg $foreignDir), '-StartMenuDir', (Quote-Arg $startMenu), '-RunKeyPath', (Quote-Arg $scratchRunKey), '-TaskName', (Quote-Arg $scratchTaskName), '-GpuPreferenceKeyPath', (Quote-Arg $scratchGpuKey))
    $foreignKept = (Test-Path -LiteralPath (Join-Path $foreignDir 'keep.txt') -PathType Leaf) -and (Test-Path -LiteralPath (Join-Path $foreignDir 'Vitalis.exe') -PathType Leaf)
    Assert-Check 'install refuses a folder with Vitalis.exe and no install marker, and keeps its files' (($r.ExitCode -eq 1) -and (($r.Error -join ' ') -match 'no install marker') -and $foreignKept) ("exit code $($r.ExitCode), stderr: " + ($r.Error -join ' | '))
    $foreignUninstallArgs = @('-InstallDir', (Quote-Arg $foreignDir), '-DataDir', (Quote-Arg $dataDir), '-StartMenuDir', (Quote-Arg $startMenu), '-RunKeyPath', (Quote-Arg $scratchRunKey), '-TaskName', (Quote-Arg $scratchTaskName), '-GpuPreferenceKeyPath', (Quote-Arg $scratchGpuKey), '-NoElevationPrompt') + $pawnIoArgs
    $r = Invoke-Script -ScriptPath $uninstallScript -Arguments $foreignUninstallArgs
    $foreignKept = (Test-Path -LiteralPath (Join-Path $foreignDir 'keep.txt') -PathType Leaf) -and (Test-Path -LiteralPath (Join-Path $foreignDir 'Vitalis.exe') -PathType Leaf)
    Assert-Check 'uninstall refuses a folder with Vitalis.exe and no install marker, and keeps its files' (($r.ExitCode -eq 1) -and (($r.Error -join ' ') -match 'no install marker') -and $foreignKept) ("exit code $($r.ExitCode), stderr: " + ($r.Error -join ' | '))

    # Run from its own folder without -InstallDir: the package folder holds Vitalis.exe and no marker, so the uninstaller
    # refuses, names -InstallDir on stderr and removes nothing.
    $ownFolderArgs = @('-DataDir', (Quote-Arg $dataDir), '-StartMenuDir', (Quote-Arg $startMenu), '-RunKeyPath', (Quote-Arg $scratchRunKey), '-TaskName', (Quote-Arg $scratchTaskName), '-GpuPreferenceKeyPath', (Quote-Arg $scratchGpuKey), '-NoElevationPrompt') + $pawnIoArgs
    $r = Invoke-Script -ScriptPath $uninstallScript -Arguments $ownFolderArgs
    $packageKept = (Test-Path -LiteralPath (Join-Path $pkg 'Vitalis.exe') -PathType Leaf) -and (Test-Path -LiteralPath $uninstallScript -PathType Leaf)
    Assert-Check 'uninstall run from its own folder refuses, names -InstallDir and keeps the folder' (($r.ExitCode -eq 1) -and (($r.Error -join ' ') -match '-InstallDir') -and $packageKept) ("exit code $($r.ExitCode), stderr: " + ($r.Error -join ' | '))

    # Elevated mode task (ADR 0010) on the scratch name. A least-privilege copy of the logon task is registered; on a
    # normal account that needs no elevation. If it is refused, these checks are skipped and the run says so.
    Invoke-Schtasks "/Delete /TN $(Quote-Arg $scratchTaskName) /F" | Out-Null
    $scratchXml = Join-Path $root 'scratch-task.xml'
    New-ScratchTaskXml -Path $scratchXml -User ($env:USERDOMAIN + '\' + $env:USERNAME)
    $createCode = Invoke-Schtasks "/Create /TN $(Quote-Arg $scratchTaskName) /XML $(Quote-Arg $scratchXml) /F"
    $scratchRegistered = (($createCode -eq 0) -and (Test-TaskPresent -Name $scratchTaskName))
    if ($scratchRegistered) {
        # Install with the task present: no Run value is written, the install says so, and the task is left alone.
        Remove-ItemProperty -Path $scratchRunKey -Name $runValueName -ErrorAction SilentlyContinue
        $r = Invoke-Script -ScriptPath $installScript -Arguments $installArgs
        Assert-Check 'task install: exit code 0 with the elevated mode task present' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | '))
        Assert-Check 'task install: no launch-at-login value is written while the task exists' ($null -eq (Get-RunValueData -KeyPath $scratchRunKey))
        Assert-Check 'task install: the install says that the task sets the start at login' (($r.Output -join "`n") -match 'elevated mode task')
        Assert-Check 'task install: the task is left in place' (Test-TaskPresent -Name $scratchTaskName)

        # Uninstall with the task present: the task goes, and so does the install folder.
        $r = Invoke-Script -ScriptPath $installedUninstall -Arguments $uninstallArgs
        Assert-Check 'task uninstall: exit code 0' ($r.ExitCode -eq 0) ("exit code $($r.ExitCode): " + ($r.Output -join ' | '))
        Assert-Check 'task uninstall: the scratch task is removed' (-not (Test-TaskPresent -Name $scratchTaskName))
        Assert-Check 'task uninstall: install folder removed' (-not (Test-Path -LiteralPath $installDir))
    }
    else {
        $skippedCount++
        Write-Host 'SKIP elevated mode task checks: a least-privilege scratch task could not be registered without elevation on this account, so the task handling of Install and Uninstall is not exercised in this run.'
        if ($RequireTaskChecks) {
            Assert-Check 'elevated mode task checks ran (-RequireTaskChecks)' $false 'the scratch task could not be registered, so the task checks were skipped'
        }
    }
}
catch {
    Assert-Check 'the test ran without an unexpected error' $false $_.Exception.Message
}
finally {
    foreach ($standIn in @($pingProcess, $standInProcess)) {
        if ($null -ne $standIn) {
            try { if (-not $standIn.HasExited) { Stop-Process -Id $standIn.Id -Force } } catch { }
        }
    }

    # The real machine must be unchanged by the test. The real Run value may exist (start at login is on); only its
    # change counts, so the check compares the value before and after.
    $realRunAfter = Get-RunValueData -KeyPath $realRunKey
    $realRunUnchanged = (($null -eq $realRunBefore) -and ($null -eq $realRunAfter)) -or ($realRunBefore -ceq $realRunAfter)
    Assert-Check 'real HKCU Run key is unchanged by the test' $realRunUnchanged
    $realGpuNow = Get-RealGpuSnapshot
    Assert-Check 'real HKCU DirectX UserGpuPreferences values are unchanged by the test' ($realGpuNow -ceq $realGpuBefore)
    $realDataNow = Test-Path -LiteralPath $realDataDir
    Assert-Check 'real %LOCALAPPDATA%\Vitalis is unchanged by the test' ($realDataNow -eq $realDataExisted) ("existed before: $realDataExisted, after: $realDataNow")
    $realInstallNow = Test-Path -LiteralPath $realInstallDir
    Assert-Check 'real %LOCALAPPDATA%\Programs\Vitalis is unchanged by the test' ($realInstallNow -eq $realInstallExisted) ("existed before: $realInstallExisted, after: $realInstallNow")
    $realPawnIoNow = Get-NamedValueData -KeyPath $realPawnIoKey -Name $pawnIoMarkerValueName
    $realPawnIoUnchanged = (($null -eq $realPawnIoBefore) -and ($null -eq $realPawnIoNow)) -or ($realPawnIoBefore -ceq $realPawnIoNow)
    Assert-Check 'real HKLM:\SOFTWARE\Vitalis PawnIO marker is unchanged by the test' $realPawnIoUnchanged ("before: $realPawnIoBefore, after: $realPawnIoNow")
    $realTaskNow = Test-TaskPresent -Name $realTaskName
    Assert-Check 'real elevated mode task (\Vitalis\Vitalis) is unchanged by the test' ($realTaskNow -eq $realTaskExisted) ("present before: $realTaskExisted, after: $realTaskNow")

    # The scratch task and its folder are removed. Only the scratch name is ever passed to schtasks here.
    if (Test-TaskPresent -Name $scratchTaskName) { Invoke-Schtasks "/Delete /TN $(Quote-Arg $scratchTaskName) /F" | Out-Null }
    Remove-ScratchTaskFolder
    Assert-Check 'scratch task removed' (-not (Test-TaskPresent -Name $scratchTaskName))

    if (Test-Path -LiteralPath $scratchRoot) { Remove-Item -LiteralPath $scratchRoot -Recurse -Force }
    Assert-Check 'scratch key HKCU:\Software\Vitalis-Test removed' (-not (Test-Path -LiteralPath $scratchRoot))
    if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue }
}

Write-Host ('Result: ' + $passedCount + ' passed, ' + $failedCount + ' failed, ' + $skippedCount + ' skipped')
if ($failedCount -gt 0) { exit 1 }
exit 0
