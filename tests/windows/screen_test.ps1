# Screen-copy filter (0.36) on a real Windows desktop (GitHub's windows-2022 runner) with a stand-in app: the window copy,
# the overlay on top, clicks passing through it, and the overlay left out of screenshots.
# Run from a folder holding phosphor_screen.exe and the stand-in browser msedge.exe (tests/fullscreen_app.cpp).
#   powershell -ExecutionPolicy Bypass -File screen_test.ps1 <folder>
param([string]$Dir = ".")
$ErrorActionPreference = "Stop"
$Dir = (Resolve-Path $Dir).Path
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class U {
    [DllImport("user32.dll")] public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr w);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
}
"@
[U]::SetProcessDPIAware() | Out-Null
$fail = 0
function Check($name, $ok) { if ($ok) { "PASS $name" } else { "FAIL $name"; $script:fail = 1 } }

# Brightness change from one row to the next down the middle of a picture: scanlines make it large.
function RowStep([System.Drawing.Bitmap]$b) {
    $x = [int]($b.Width / 2); $y0 = [int]($b.Height / 2) - 100; $sum = 0.0; $prev = -1
    for ($y = $y0; $y -lt $y0 + 200; $y++) {
        $c = $b.GetPixel($x, $y); $v = ($c.R + $c.G + $c.B) / 3.0
        if ($prev -ge 0) { $sum += [Math]::Abs($v - $prev) }
        $prev = $v
    }
    return $sum / 199
}

$data = Join-Path $Dir "Data"
New-Item -ItemType Directory -Force $data | Out-Null
Set-Content -Path (Join-Path $data "phosphor.ini") -Value "[video]`r`nsource_lines = 120`r`npicture_shape = 0`r`nenabled_at_start = 1`r`n[app]`r`nvideos = 1`r`nexp.screen_filter = 1`r`ntest.filter_without_app = 1`r`noled_care = 0`r`n" -NoNewline
Set-Content -Path (Join-Path $data "screen_apps.txt") -Value "# apps`r`n133000000000000000`tC:\Apps\msedge.exe`tStand-in browser`r`n" -NoNewline
$env:PHOSPHOR_CONFIG = Join-Path $data "phosphor.ini"
$env:PHOSPHOR_SCREEN_DUMP = Join-Path $Dir "screen.bmp"
$clicks = Join-Path $Dir "clicks.txt"
Remove-Item -ErrorAction SilentlyContinue $clicks, $env:PHOSPHOR_SCREEN_DUMP

$app = Start-Process -PassThru (Join-Path $Dir "msedge.exe") -ArgumentList "60", "--clicks", "`"$clicks`""
Start-Sleep 3
$screen = Start-Process -PassThru (Join-Path $Dir "phosphor_screen.exe")
Start-Sleep 10

$log = Get-Content -ErrorAction SilentlyContinue (Join-Path $data "phosphor.log") | Out-String
$log
Check "the screen copy starts for a listed app in full screen" ($log -match "Screen copy started: \d+x\d+, window copy \(")
# [NullString]::Value: PowerShell turns $null into "" for a string parameter, and FindWindow would then look for an
# empty title and find nothing.
$overlay = [U]::FindWindow("PhosphorScreenOverlay", [NullString]::Value)
"overlay window: $overlay, visible: $([U]::IsWindowVisible($overlay))"
Check "the overlay shows" ([U]::IsWindowVisible($overlay))
Check "the filtered picture is saved" (Test-Path $env:PHOSPHOR_SCREEN_DUMP)
if (Test-Path $env:PHOSPHOR_SCREEN_DUMP) {
    $b = New-Object System.Drawing.Bitmap $env:PHOSPHOR_SCREEN_DUMP
    $b.Save((Join-Path $Dir "screen-filtered.png"), [System.Drawing.Imaging.ImageFormat]::Png)
    $step = RowStep $b
    $mid = $b.GetPixel([int]($b.Width * 3 / 18), [int]($b.Height / 2))   # inside the white bar
    $b.Dispose()
    "filtered: row-to-row change $step, white bar $mid"
    Check "the copy of the app gets scanlines" ($step -gt 4)
    Check "the copy shows the app's own picture (the white bar is bright)" (($mid.R + $mid.G + $mid.B) / 3 -gt 60)
}

# A screenshot (BitBlt of the screen) leaves the overlay out: it shows the app as it is, without scanlines.
Add-Type -AssemblyName System.Windows.Forms
$bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
$shot = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height
$g = [System.Drawing.Graphics]::FromImage($shot)
$g.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
$g.Dispose()
$shot.Save((Join-Path $Dir "screenshot.png"), [System.Drawing.Imaging.ImageFormat]::Png)
$shotStep = RowStep $shot
$shot.Dispose()
"screenshot: row-to-row change $shotStep"
Check "screen copies leave the overlay out (no scanlines in a screenshot)" ($shotStep -lt 1)

# Clicks go through the overlay to the app.
$cx = [int]($bounds.Width / 2); $cy = [int]($bounds.Height / 2)
[U]::SetCursorPos($cx, $cy) | Out-Null
[U]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 50; [U]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
Start-Sleep 1
Check "clicks pass through the overlay to the app" ((Test-Path $clicks) -and ((Get-Content $clicks | Out-String) -match "click"))

# The app leaves full screen (it quits): the overlay goes away.
Stop-Process -Id $app.Id -Force
Start-Sleep 3
Check "the overlay goes away when the app leaves" (($overlay -ne [IntPtr]::Zero) -and -not [U]::IsWindowVisible($overlay))
Stop-Process -Id $screen.Id -Force -ErrorAction SilentlyContinue
"log at the end:"
Get-Content -ErrorAction SilentlyContinue (Join-Path $data "phosphor.log") | Out-String
exit $fail
