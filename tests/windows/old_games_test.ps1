# Old games through the screen copy (0.43, Experimental) on a real Windows desktop (GitHub's windows-2025 runner): the
# Experimental Phosphor.exe finds a stand-in game (tests/oldgame.cpp) that draws with DirectDraw or Direct3D 8, and
# filters it without loading anything into it: in a borderless window, in DirectDraw's own full screen, and at
# 640 x 480. It also comes back when the game changes the resolution later, or was minimized.
# Direct3D 8 is checked only where the runner has it (it needs a graphics driver).
# Run from a folder holding oldgame.exe and old\ (the Experimental build):
#   powershell -ExecutionPolicy Bypass -File old_games_test.ps1 <folder>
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
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr w);
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr w, int show);
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr w, System.Text.StringBuilder s, int n);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr w, out RECT r);
    // For the log, when a check fails: is the game in front, and does it fill the screen?
    public static string Where() {
        IntPtr g = FindWindow("OldGame", null), f = GetForegroundWindow();
        RECT r; GetWindowRect(g, out r);
        var c = new System.Text.StringBuilder(64); GetClassName(f, c, 64);
        return "screen " + GetSystemMetrics(0) + "x" + GetSystemMetrics(1) + ", game " + r.L + "," + r.T + " to " + r.R + "," + r.B +
               (IsIconic(g) ? " minimized" : "") + (IsWindowVisible(g) ? "" : " hidden") + ", in front: " + c;
    }
}
"@
[U]::SetProcessDPIAware() | Out-Null
$script:fail = 0
function Check($name, $ok) { if ($ok) { "PASS $name" } else { "FAIL $name"; $script:fail = 1 } }
function Overlay() {
    $o = [U]::FindWindow("PhosphorScreenOverlay", [NullString]::Value)
    return ($o -ne [IntPtr]::Zero) -and [U]::IsWindowVisible($o)
}
# Brightness change from one row to the next down the last (gray) bar: scanlines make it large (white blooms over them).
function RowStep([System.Drawing.Bitmap]$b) {
    $x = [int]($b.Width * 9 / 10); $y0 = [int]($b.Height / 2) - 100; $sum = 0.0; $prev = -1
    for ($y = $y0; $y -lt $y0 + 200; $y++) {
        $c = $b.GetPixel($x, $y); $v = ($c.R + $c.G + $c.B) / 3.0
        if ($prev -ge 0) { $sum += [Math]::Abs($v - $prev) }
        $prev = $v
    }
    return $sum / 199
}

$app = Join-Path $Dir "old"
$data = Join-Path $app "Data"
$game = Join-Path $Dir "oldgame.exe"
$log = Join-Path $data "phosphor.log"
New-Item -ItemType Directory -Force $data | Out-Null
$env:PHOSPHOR_TEST_NO_AUTO_CHECK = "1"

function Run-Game([string]$name, [string[]]$gameArgs, [bool]$must, [bool]$minimize = $false) {
    "===== $name ====="
    Set-Content -Path (Join-Path $data "phosphor.ini") -Value "[default]`r`nsource_lines=120`r`npicture_shape=0`r`n[app]`r`nexp.old_games=1`r`noled_care=0`r`n" -NoNewline
    Set-Content -Path (Join-Path $data "games.txt") -Value "# games`r`n133000000000000000`t$game`tOld game`r`n" -NoNewline
    $dump = Join-Path $Dir "$name.bmp"
    $env:PHOSPHOR_SCREEN_DUMP = $dump
    Remove-Item -ErrorAction SilentlyContinue $log, $dump
    $phosphor = Start-Process -PassThru (Join-Path $app "Phosphor.exe")
    Start-Sleep 4
    $old = Start-Process -PassThru $game -ArgumentList (@("60", "--front") + $gameArgs) -RedirectStandardOutput (Join-Path $Dir "$name.txt")
    Start-Sleep 7
    if ($minimize) { [U]::ShowWindowAsync([U]::FindWindow("OldGame", [NullString]::Value), 6) | Out-Null }   # SW_MINIMIZE
    Start-Sleep 7
    Get-Content -ErrorAction SilentlyContinue (Join-Path $Dir "$name.txt")
    "graphics DLLs in the game: " + ((Get-Process -Id $old.Id -ErrorAction SilentlyContinue).Modules.ModuleName -match "^(d3d|ddraw|dxgi|opengl|vulkan|phosphor)" -join ", ")
    $text = Get-Content -ErrorAction SilentlyContinue $log | Out-String
    $text
    $shown = Overlay
    [U]::Where()
    $step = 0
    if (Test-Path $dump) {
        $b = New-Object System.Drawing.Bitmap $dump
        $b.Save((Join-Path $Dir "$name.png"), [System.Drawing.Imaging.ImageFormat]::Png)
        $step = RowStep $b
        $white = $b.GetPixel([int]($b.Width / 10), [int]($b.Height / 2))
        "filtered: $($b.Width)x$($b.Height), row-to-row change $step, white bar $white"
        $b.Dispose()
    }
    "overlay visible: $shown"
    $draws = [bool](Select-String -Quiet -Path (Join-Path $Dir "$name.txt") -Pattern "borderless|exclusive")
    if (-not $must -and -not $draws) { "not checked: the stand-in can't draw here" }
    else {
        Check "${name}: the filter starts by itself with the game's settings" ($text -match "settings of oldgame.exe" -and $text -match "Screen copy started")
        Check "${name}: the overlay shows" $shown
        if ($minimize) { Check "${name}: the filter stopped and started again" ($text -match "(?s)no listed app or old game fills a screen.*Screen copy started") }
        Check "${name}: the game's picture gets scanlines" ($step -gt 4)
        Check "${name}: nothing is loaded into the game" (-not ($text -match "\[oldgame.exe\]"))
    }
    Stop-Process -Id $old.Id -Force -ErrorAction SilentlyContinue
    Start-Sleep 3
    if ($must -or $draws) { Check "${name}: the filter goes when the game ends" (-not (Overlay) -and -not (Get-Process phosphor_screen -ErrorAction SilentlyContinue)) }
    Stop-Process -Id $phosphor.Id -Force -ErrorAction SilentlyContinue
    Start-Sleep 2
}

Run-Game "directdraw-borderless" @() $true
Run-Game "direct3d8-borderless" @("--d3d8") $false
Run-Game "directdraw-640x480" @("--exclusive", "640", "480") $true
foreach ($n in 2..8) { Run-Game "directdraw-640x480-$n" @("--exclusive", "640", "480") $true }   # while a rare failure is looked at
Run-Game "directdraw-late-640x480" @("--mode-wait", "3000", "--exclusive", "640", "480") $true
Run-Game "directdraw-minimized" @("--exclusive", "640", "480") $true $true
Run-Game "directdraw-exclusive" @("--exclusive") $true
Run-Game "direct3d8-exclusive" @("--d3d8", "--exclusive") $false
exit $script:fail
