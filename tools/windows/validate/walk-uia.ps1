<#
.SYNOPSIS
Dumps the UI Automation tree of the Vitalis panel window of one process (read-only, unless -InvokeFirst).

.DESCRIPTION
Finds the top-level windows of the given process whose class is Vitalis.Panel, prints every element with
its control type, name, bounding rectangle, focusability and help text (HelpText, and FullDescription when the element has
one), and checks each element: a radio button must
expose InvokePattern, no element may have an empty name, and every element must lie inside its window.
The last line is a SUMMARY line. When the process has no Vitalis.Panel window, the last line is a FAIL line and the
exit code is 1. With -InvokeFirst the first radio button of the panel is invoked and the tree is printed again.
Nothing else is changed.

Copied from the earlier validation helper (%TEMP%\vitalis-a11y-scripts\walk-uia.ps1) so that the run
scripts do not depend on a temporary folder. Windows PowerShell 5.1, no elevation.

.PARAMETER ProcessId
Process id of Vitalis.exe (the resident process that owns the panel).

.PARAMETER InvokeFirst
Invoke the first radio button of the panel and print the tree again.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\validate\walk-uia.ps1 -ProcessId 1234
#>
param(
    [Parameter(Mandatory = $true)][int]$ProcessId,
    [switch]$InvokeFirst
)
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
$ae = [System.Windows.Automation.AutomationElement]
$walker = [System.Windows.Automation.TreeWalker]::ControlViewWalker
$cond = New-Object System.Windows.Automation.PropertyCondition($ae::ProcessIdProperty, $ProcessId)
$script:problems = 0
$script:elements = 0
$script:radios = 0
$script:selected = 0
$script:panelName = ''
$script:panelWindows = 0
$script:radioNames = @()
# Keyboard focusable elements with a HelpText: the rows that have a history chart.
$script:focusableHelp = 0
# UIA_FullDescriptionPropertyId (30159) has no named property in the .NET wrapper, so it is looked up by its id.
$script:fullDescription = $null
try { $script:fullDescription = [System.Windows.Automation.AutomationProperty]::LookupById(30159) } catch { $script:fullDescription = $null }

function Test-Inside($r, $w) {
    return ($r.X -ge ($w.X - 1)) -and ($r.Y -ge ($w.Y - 1)) -and (($r.X + $r.Width) -le ($w.X + $w.Width + 1)) -and (($r.Y + $r.Height) -le ($w.Y + $w.Height + 1))
}

function Show-Node($el, [int]$depth, $winRect) {
    $c = $el.Current
    $script:elements++
    $type = $c.ControlType.ProgrammaticName -replace '^ControlType\.', ''
    $r = $c.BoundingRectangle
    $help = [string]$c.HelpText
    $full = ''
    if ($null -ne $script:fullDescription) {
        try {
            $fullValue = $el.GetCurrentPropertyValue($script:fullDescription, $true)
            if ($fullValue -is [string]) { $full = $fullValue }
        }
        catch { $full = '' }
    }
    if ($c.IsKeyboardFocusable -and $help -ne '') { $script:focusableHelp++ }
    $patterns = @()
    foreach ($p in $el.GetSupportedPatterns()) { $patterns += $p.ProgrammaticName }
    $extra = ''
    if ($c.ControlType -eq [System.Windows.Automation.ControlType]::RadioButton) {
        $script:radios++
        $script:radioNames += $c.Name
        # GetCurrentPattern throws for a pattern the element does not support, so the supported patterns are checked first.
        if ($patterns -match '^SelectionItemPattern') {
            $sel = $el.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern)
            if ($sel.Current.IsSelected) { $script:selected++; $extra = ' SELECTED' }
        }
        else { $script:problems++; $extra += ' [no SelectionItemPattern]' }
        if (-not ($patterns -match '^InvokePattern')) { $script:problems++; $extra += ' [no InvokePattern]' }
    }
    if ([string]::IsNullOrEmpty($c.Name)) { $script:problems++; $extra += ' [empty name]' }
    if (-not (Test-Inside $r $winRect)) { $script:problems++; $extra += ' [outside window]' }
    $rect = '{0},{1} {2}x{3}' -f [int]$r.X, [int]$r.Y, [int]$r.Width, [int]$r.Height
    $helpText = ''
    if ($help -ne '') { $helpText += " | help='$help'" }
    if ($full -ne '') { $helpText += " | full='$full'" }
    Write-Output ('{0}{1} | {2} | {3}{4} | focusable={5}{6}' -f ('  ' * $depth), $type, $c.Name, $rect, $extra, $c.IsKeyboardFocusable, $helpText)
    $child = $walker.GetFirstChild($el)
    while ($null -ne $child) {
        Show-Node $child ($depth + 1) $winRect
        $child = $walker.GetNextSibling($child)
    }
}

$tops = $ae::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children, $cond)
Write-Output "pid $ProcessId top-level UIA windows: $($tops.Count)"
foreach ($w in $tops) {
    $wc = $w.Current
    Write-Output ("window class='{0}' name='{1}' hwnd={2} rect={3},{4} {5}x{6}" -f $wc.ClassName, $wc.Name, $wc.NativeWindowHandle, [int]$wc.BoundingRectangle.X, [int]$wc.BoundingRectangle.Y, [int]$wc.BoundingRectangle.Width, [int]$wc.BoundingRectangle.Height)
    if ($wc.ClassName -ne 'Vitalis.Panel') { continue }
    $script:panelWindows++
    $script:panelName = $wc.Name
    $winRect = $wc.BoundingRectangle
    Show-Node $w 0 $winRect
    if ($InvokeFirst) {
        $first = $null
        $child = $walker.GetFirstChild($w)
        while ($null -ne $child) {
            if ($child.Current.ControlType -eq [System.Windows.Automation.ControlType]::RadioButton) { $first = $child; break }
            $child = $walker.GetNextSibling($child)
        }
        if ($null -ne $first) {
            # Same check as Show-Node: an element without InvokePattern is reported and not invoked, so the dump does not abort.
            $invokable = @($first.GetSupportedPatterns() | Where-Object { $_.ProgrammaticName -match '^InvokePattern' })
            if ($invokable.Count -eq 0) {
                Write-Output "first radio button '$($first.Current.Name)' has no InvokePattern; not invoked"
            }
            else {
                $inv = $first.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
                $inv.Invoke()
                Start-Sleep -Milliseconds 600
                Write-Output "after Invoke of '$($first.Current.Name)':"
                $script:radios = 0; $script:selected = 0; $script:radioNames = @(); $script:elements = 0; $script:focusableHelp = 0
                Show-Node $w 0 $winRect
            }
        }
    }
}
if ($script:panelWindows -eq 0) {
    Write-Output "FAIL no Vitalis.Panel window for pid $ProcessId"
    exit 1
}
Write-Output "SUMMARY panel='$script:panelName' elements=$script:elements radioButtons=$script:radios selectedRadio=$script:selected problems=$script:problems focusableWithHelp=$script:focusableHelp"
