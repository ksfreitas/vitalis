<#
.SYNOPSIS
Converts the Windows string resources into StringIds.h and Strings.rc.

.DESCRIPTION
Reads every *.resw file in the pt-BR and en-US folders under -StringsDir and merges them per language.
Resources.resw holds the shared strings; the other files hold the strings of one area (for example
Settings.General.resw), so each area can be edited without touching the others. A key may be defined in
one file only: a key that two files define is an error. The merged key sets must be the same in both
languages, every value must be non-blank, and each key must use the same {n} placeholders in both
languages. Otherwise the script lists the problems and exits 1 without writing anything.

Each key gets a numeric id: keys are sorted by ordinal comparison and numbered from 1000, so the ids
only change when keys are added or removed. StringIds.h holds one inline constexpr constant per key
(IDS_ followed by the key in upper case with underscores). Strings.rc holds one STRINGTABLE block per
language, pt-BR first. Strings.rc is saved as UTF-16 LE with a byte order mark, so rc.exe reads the
non-ASCII text as written. The output has no timestamps, so repeated runs give identical files.

Run with Windows PowerShell 5.1:
  powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\resw-to-rc.ps1 -StringsDir native\windows\Strings -OutputDir <folder>

.PARAMETER StringsDir
Folder that holds the pt-BR and en-US subfolders. Each subfolder needs a Resources.resw file and may hold
other *.resw files; all of them are merged per language.

.PARAMETER OutputDir
Folder for StringIds.h and Strings.rc. It is created when missing.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$StringsDir,

    [Parameter(Mandatory = $true)]
    [string]$OutputDir
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# Ids start here and count up in key order. Both languages use the same ids.
$firstId = 1000

# Folder name and the RC LANGUAGE statement for each shipped language. pt-BR is the fallback language.
$languages = @(
    [pscustomobject]@{ Folder = 'pt-BR'; RcLanguage = 'LANGUAGE LANG_PORTUGUESE, SUBLANG_PORTUGUESE_BRAZILIAN' },
    [pscustomobject]@{ Folder = 'en-US'; RcLanguage = 'LANGUAGE LANG_ENGLISH, SUBLANG_ENGLISH_US' }
)

function Fail {
    param([string]$Message)
    [Console]::Error.WriteLine("resw-to-rc: $Message")
    exit 1
}

# Adds the entries of one .resw file to $Entries (key -> value) and records its file name in $Sources (key -> file).
# Fails on an invalid key and on a key that is already defined, in this file or in another one.
function Add-Resw {
    param([string]$Path, [hashtable]$Entries, [hashtable]$Sources)

    $fileName = Split-Path -Leaf $Path
    $doc = New-Object System.Xml.XmlDocument
    $doc.Load($Path)
    foreach ($node in $doc.SelectNodes('/root/data')) {
        $key = $node.GetAttribute('name')
        if ($key -cnotmatch '^[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)*$') {
            Fail "invalid key '$key' in $Path (use lower-case dotted names)"
        }
        if ($Entries.ContainsKey($key)) {
            Fail "duplicate key '$key' in $fileName and $($Sources[$key])"
        }
        $value = ''
        $valueNode = $node.SelectSingleNode('value')
        if ($null -ne $valueNode) {
            $value = $valueNode.InnerText
        }
        $Entries[$key] = $value
        $Sources[$key] = $fileName
    }
}

# Returns the {n} placeholders of a value, sorted and joined with spaces, so two languages compare as strings.
function Get-Placeholders {
    param([string]$Value)

    $found = New-Object System.Collections.Generic.List[string]
    foreach ($match in [regex]::Matches($Value, '\{[0-9]+\}')) {
        $found.Add($match.Value)
    }
    $sorted = $found.ToArray()
    [Array]::Sort($sorted, [StringComparer]::Ordinal)
    return ($sorted -join ' ')
}

# Escapes a value as an RC string literal: backslash and quote are doubled, line breaks become \n.
function ConvertTo-RcLiteral {
    param([string]$Value)

    $escaped = $Value.Replace('\', '\\').Replace('"', '""')
    $escaped = $escaped.Replace("`r`n", '\n').Replace("`n", '\n').Replace("`r", '\n')
    return '"' + $escaped + '"'
}

$StringsDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($StringsDir)
$OutputDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDir)

# Read every file of both languages first, so a missing file is reported before any comparison.
# Resources.resw is required in each folder; the other *.resw files are optional.
$maps = @{}
foreach ($language in $languages) {
    $folder = Join-Path $StringsDir $language.Folder
    $shared = Join-Path $folder 'Resources.resw'
    if (-not (Test-Path -LiteralPath $shared -PathType Leaf)) {
        Fail "missing resource file: $shared"
    }
    $files = @(Get-ChildItem -LiteralPath $folder -Filter '*.resw' -File | Sort-Object -Property Name)
    $entries = @{}
    $sources = @{}
    foreach ($file in $files) {
        Add-Resw -Path $file.FullName -Entries $entries -Sources $sources
    }
    $maps[$language.Folder] = $entries
}
$pt = $maps['pt-BR']
$en = $maps['en-US']

if ($pt.Count -eq 0) {
    Fail 'pt-BR Resources.resw has no entries'
}

# Key parity: every key must exist in both languages.
$missingInEn = @($pt.Keys | Where-Object { -not $en.ContainsKey($_) } | Sort-Object)
$missingInPt = @($en.Keys | Where-Object { -not $pt.ContainsKey($_) } | Sort-Object)
$problems = New-Object System.Collections.Generic.List[string]
if ($missingInEn.Count -gt 0) {
    $problems.Add('missing in en-US: ' + ($missingInEn -join ', '))
}
if ($missingInPt.Count -gt 0) {
    $problems.Add('missing in pt-BR: ' + ($missingInPt -join ', '))
}

# Blank values and placeholder parity, checked on the same keys.
foreach ($language in $languages) {
    $map = $maps[$language.Folder]
    foreach ($key in @($map.Keys | Sort-Object)) {
        if ([string]::IsNullOrWhiteSpace($map[$key])) {
            $problems.Add("blank value: $($language.Folder) $key")
        }
    }
}
foreach ($key in @($pt.Keys | Sort-Object)) {
    if (-not $en.ContainsKey($key)) {
        continue
    }
    if ((Get-Placeholders $pt[$key]) -cne (Get-Placeholders $en[$key])) {
        $problems.Add("placeholders differ: $key")
    }
}

if ($problems.Count -gt 0) {
    Fail ('string resources are not in parity: ' + ($problems -join '; '))
}

# Ids: sorted by key (ordinal), numbered from $firstId. The constant names must not collide.
$keys = [string[]]@($pt.Keys)
[Array]::Sort($keys, [StringComparer]::Ordinal)
$entries = New-Object System.Collections.Generic.List[object]
$constNames = @{}
for ($index = 0; $index -lt $keys.Count; $index++) {
    $key = $keys[$index]
    $constName = 'IDS_' + ($key.ToUpperInvariant() -creplace '[^A-Z0-9]', '_')
    if ($constNames.ContainsKey($constName)) {
        Fail "keys '$($constNames[$constName])' and '$key' both map to $constName"
    }
    $constNames[$constName] = $key
    $entries.Add([pscustomobject]@{ Key = $key; Const = $constName; Id = $firstId + $index })
}

# StringIds.h
$header = New-Object System.Collections.Generic.List[string]
$header.Add('// Generated by tools/windows/resw-to-rc.ps1 from native/windows/Strings/*/Resources.resw. Do not edit.')
$header.Add('// The same ids index the STRINGTABLE entries in Strings.rc for both languages.')
$header.Add('#pragma once')
$header.Add('')
$header.Add('namespace vitalis::strings {')
$header.Add('')
foreach ($entry in $entries) {
    $header.Add("inline constexpr unsigned $($entry.Const) = $($entry.Id);  // $($entry.Key)")
}
$header.Add('')
$header.Add('}  // namespace vitalis::strings')
$headerText = ($header -join "`n") + "`n"

# Strings.rc
$rc = New-Object System.Collections.Generic.List[string]
$rc.Add('// Generated by tools/windows/resw-to-rc.ps1 from native/windows/Strings/*/Resources.resw. Do not edit.')
$rc.Add('// Saved as UTF-16 LE with a byte order mark. The ids match StringIds.h.')
$rc.Add('#include <winres.h>')
foreach ($language in $languages) {
    $map = $maps[$language.Folder]
    $rc.Add('')
    $rc.Add($language.RcLanguage)
    $rc.Add('STRINGTABLE')
    $rc.Add('BEGIN')
    foreach ($entry in $entries) {
        $literal = ConvertTo-RcLiteral -Value $map[$entry.Key]
        $rc.Add("    $($entry.Id)    $literal  // $($entry.Key)")
    }
    $rc.Add('END')
}
$rcText = ($rc -join "`n") + "`n"

New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText((Join-Path $OutputDir 'StringIds.h'), $headerText, $utf8NoBom)
[System.IO.File]::WriteAllText((Join-Path $OutputDir 'Strings.rc'), $rcText, [System.Text.Encoding]::Unicode)

[Console]::Out.WriteLine("resw-to-rc: $($entries.Count) keys written to $OutputDir")
exit 0
