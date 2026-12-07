<#
.SYNOPSIS
Animated test window for run-fps-check.ps1. Run it only through that script.

.DESCRIPTION
Shows a 220 by 120 WPF window at the bottom right corner of the primary work area. A square rotates with a
DoubleAnimation that repeats forever, so WPF presents a frame at each refresh of the display. The window is
not activated, is not topmost and is not in the taskbar, so it takes no keyboard focus. When the first frame
is rendered, the script writes "rendered" to -ReadyFile. It closes itself after -Seconds.

Start it with powershell.exe -STA, because WPF needs a single-threaded apartment.

.PARAMETER Seconds
Seconds that the window stays open (3 to 120).

.PARAMETER ReadyFile
File that the script writes when the first frame is rendered. The caller waits for it.
#>
#Requires -Version 5.1
[CmdletBinding()]
param(
    [ValidateRange(3, 120)]
    [int]$Seconds = 12,

    [Parameter(Mandatory = $true)]
    [string]$ReadyFile
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationFramework, PresentationCore, WindowsBase

$work = [System.Windows.SystemParameters]::WorkArea
$window = New-Object System.Windows.Window
$window.Title = 'Vitalis FPS check'
$window.Width = 220
$window.Height = 120
$window.ResizeMode = [System.Windows.ResizeMode]::NoResize
$window.WindowStartupLocation = [System.Windows.WindowStartupLocation]::Manual
$window.Left = $work.Right - 220 - 16
$window.Top = $work.Bottom - 120 - 16
$window.Topmost = $false
$window.ShowInTaskbar = $false
$window.ShowActivated = $false

$canvas = New-Object System.Windows.Controls.Canvas
$square = New-Object System.Windows.Shapes.Rectangle
$square.Width = 60
$square.Height = 60
$square.Fill = [System.Windows.Media.Brushes]::SteelBlue
[System.Windows.Controls.Canvas]::SetLeft($square, 80)
[System.Windows.Controls.Canvas]::SetTop($square, 30)
$square.RenderTransformOrigin = New-Object System.Windows.Point(0.5, 0.5)
$rotate = New-Object System.Windows.Media.RotateTransform
$square.RenderTransform = $rotate
$spin = New-Object System.Windows.Media.Animation.DoubleAnimation
$spin.From = 0
$spin.To = 360
$spin.Duration = New-Object System.Windows.Duration ([TimeSpan]::FromSeconds(2))
$spin.RepeatBehavior = [System.Windows.Media.Animation.RepeatBehavior]::Forever
$rotate.BeginAnimation([System.Windows.Media.RotateTransform]::AngleProperty, $spin)
[void]$canvas.Children.Add($square)
$window.Content = $canvas

$window.Add_ContentRendered({ Set-Content -LiteralPath $ReadyFile -Value 'rendered' -Encoding ascii })

$app = New-Object System.Windows.Application
$timer = New-Object System.Windows.Threading.DispatcherTimer
$timer.Interval = [TimeSpan]::FromSeconds($Seconds)
$timer.Add_Tick({
    $timer.Stop()
    $window.Close()
})
$timer.Start()
$window.Show()
[void]$app.Run()
