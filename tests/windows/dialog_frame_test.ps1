# A dialog stands out from the window behind it on real Windows, which draws the title bar, border and shadow (Wine
# draws none): the border has Phosphor's color and the main window is dimmed. Dark and light, with pictures.
#   powershell -ExecutionPolicy Bypass -File dialog_frame_test.ps1 <folder with app\ and uidrive.exe>
param([string]$Dir = ".")
$ErrorActionPreference = "Stop"
$Dir = (Resolve-Path $Dir).Path
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class F {
    public struct R { public int L, T, Rt, B; }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr w, int a, out R r, int size);
    // Where the window is on the screen, as Windows draws it (without the invisible part of its frame).
    public static R Bounds(string cls) {
        R r = new R();
        DwmGetWindowAttribute(FindWindow(cls, null), 9, out r, Marshal.SizeOf(r));
        return r;
    }
}
"@
[F]::SetProcessDPIAware() | Out-Null
$fail = 0
function Check($name, $ok) { if ($ok) { "PASS $name" } else { "FAIL $name"; $script:fail = 1 } }
$drive = Join-Path $Dir "uidrive.exe"
$app = Join-Path $Dir "app"
$ini = Join-Path $app "Data\phosphor.ini"
New-Item -ItemType Directory -Force (Join-Path $app "Data") | Out-Null
$env:PHOSPHOR_CONFIG = $null
$env:PHOSPHOR_TEST_NO_AUTO_CHECK = "1"

function Shot([F+R]$r, $file) {   # the window and 40 pixels around it
    $b = New-Object System.Drawing.Bitmap ($r.Rt - $r.L + 80), ($r.B - $r.T + 80)
    $g = [System.Drawing.Graphics]::FromImage($b)
    $g.CopyFromScreen($r.L - 40, $r.T - 40, 0, 0, $b.Size)
    $g.Dispose()
    if ($file) { $b.Save((Join-Path $Dir $file), [System.Drawing.Imaging.ImageFormat]::Png) }
    return $b
}
function Near($c, $want) {
    return [Math]::Abs($c.R - $want[0]) -le 10 -and [Math]::Abs($c.G - $want[1]) -le 10 -and [Math]::Abs($c.B - $want[2]) -le 10
}

foreach ($look in @(@{ name = "dark"; theme = 0; border = 118, 127, 141 }, @{ name = "light"; theme = 1; border = 128, 136, 150 })) {
    Set-Content $ini "[app]`r`nclose_to_tray=0`r`ntheme=$($look.theme)`r`n[default]`r`nsource_lines=240"
    $p = Start-Process -PassThru (Join-Path $app "Phosphor.exe") -WorkingDirectory $app
    Start-Sleep 6
    [F]::SetCursorPos(2, 2) | Out-Null
    & $drive - click 150 22 | Out-Null    # CRT filter tab
    Start-Sleep 1
    $main = [F]::Bounds("PhosphorMainWindow")
    $before = Shot $main $null
    & $drive - click 556 193 | Out-Null   # the Resolution list
    & $drive - pick last | Out-Null       # Custom
    & $drive Phosphor wait | Out-Host
    $open = $LASTEXITCODE -eq 0
    Check "$($look.name): the dialog opens" $open
    Start-Sleep 1
    $after = Shot $main "dialog-$($look.name).png"
    $d = [F]::Bounds("PhosphorDialog")
    "main $($main.L),$($main.T),$($main.Rt),$($main.B) dialog $($d.L),$($d.T),$($d.Rt),$($d.B)"
    # The picture starts 40 pixels up and left of the main window. A page spot 8 pixels inside its left edge:
    $x = 48; $y = [int](($main.B - $main.T) / 2) + 40
    $b0 = $before.GetPixel($x, $y); $a0 = $after.GetPixel($x, $y)
    "page before $b0, behind the dialog $a0"
    Check "$($look.name): the window behind the dialog is dimmed by 30%" ((Near $a0 @(($b0.R * 0.7), ($b0.G * 0.7), ($b0.B * 0.7))) -and $a0.G -lt $b0.G)
    if ($open) {
        $my = [int](($d.T + $d.B) / 2) - $main.T + 40
        foreach ($side in @(@{ n = "left"; x = $d.L }, @{ n = "right"; x = $d.Rt - 1 })) {
            $row = -3..3 | ForEach-Object { $after.GetPixel($side.x - $main.L + 40 + $_, $my) }
            "$($side.n) edge: $(($row | ForEach-Object { "$($_.R)/$($_.G)/$($_.B)" }) -join ' ')"
            Check "$($look.name): the dialog has a clear $($side.n) border" (@($row | Where-Object { Near $_ $look.border }).Count -ge 1)
        }
    }
    $before.Dispose(); $after.Dispose()
    Stop-Process -Id $p.Id -Force
    Start-Sleep 2
}
exit $fail
