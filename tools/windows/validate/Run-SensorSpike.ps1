<#
.SYNOPSIS
Runs the one-off hardware spike of specs/archived/windows-temperature-fans-power (plan T006). Needs an elevated PowerShell.

.DESCRIPTION
Builds `crates/vitalis-sensors/examples/sensors_spike.rs` in release mode and runs it with the script `Sensors-Spike.txt` that
sits beside this file. The spike loads the signed PawnIO modules of `native/windows/third_party/pawnio/modules` on the
installed PawnIO driver. The script reads the processor identity, the AMD SMN and RAPL registers, the Super I/O chip ids and
environment controller base, the SPD5118 temperature registers of the memory modules, and whether the Vitalis logon task
exists. Its writes are the select, index and entry-key writes that reading needs. The allowed functions are listed under
"Allowed module functions" in specs/archived/windows-temperature-fans-power/contracts.md. The answers go to `<OutFile>` (default:
validation\sensors-spike-output.txt under the feature spec). Paste that file into
`specs/archived/windows-temperature-fans-power/validation/sensors-spike.md`. The default output file is git-ignored.

Run it from an administrator PowerShell, from the repository root:
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\validate\Run-SensorSpike.ps1

The script exits with a non-zero code when the build or the spike fails, and prints "Done" only after both succeed.

.PARAMETER OutFile
Where the spike writes its output. The file is appended to. A relative path resolves from the repository root.
#>
param(
    [string]$OutFile = ''
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
if (-not (New-Object Security.Principal.WindowsPrincipal $identity).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Run this script from an elevated (administrator) PowerShell.'
}
if ($OutFile -eq '') {
    $OutFile = Join-Path $root 'specs\archived\windows-temperature-fans-power\validation\sensors-spike-output.txt'
}

Push-Location $root
# Push-Location changes only the PowerShell location. The module paths in the script are repository-relative and the spike
# opens them from the process working directory, so that directory is set too, and restored at the end.
$previousDirectory = [Environment]::CurrentDirectory
[Environment]::CurrentDirectory = $root
try {
    cargo build -p vitalis-sensors --example sensors_spike --release --locked
    if ($LASTEXITCODE -ne 0) { throw 'cargo build failed' }
    $exe = Join-Path $root 'target\release\examples\sensors_spike.exe'
    # Repository-relative, so the output shows the module path without the folder of this machine.
    $modules = 'native\windows\third_party\pawnio\modules'
    $template = Get-Content (Join-Path $PSScriptRoot 'Sensors-Spike.txt') -Raw
    $script = $template.Replace('@MODULES@', $modules)
    $scriptFile = Join-Path $env:TEMP 'vitalis-sensors-spike-script.txt'
    [IO.File]::WriteAllText($scriptFile, $script, (New-Object Text.UTF8Encoding($false)))
    New-Item -ItemType Directory -Force (Split-Path $OutFile) | Out-Null
    & $exe $scriptFile $OutFile
    if ($LASTEXITCODE -ne 0) { throw "sensors_spike.exe failed with exit code $LASTEXITCODE" }
    Write-Host "Done. Output: $OutFile"
}
finally {
    [Environment]::CurrentDirectory = $previousDirectory
    Pop-Location
}
