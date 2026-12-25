# The screen copy without the app on a real Windows desktop (GitHub's windows-2025 runner): drive.exe starts it as the app
# does, for a stand-in old game that draws with DirectDraw. Another screen size, a still picture, and the end of the game
# and of the app. Run from the folder that prepare.sh makes:
#   powershell -ExecutionPolicy Bypass -File alone_test.ps1 <folder>
param([string]$Dir = ".")
$ErrorActionPreference = "Stop"
$Dir = (Resolve-Path $Dir).Path
Set-Location $Dir
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class S {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] public struct DevMode {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string name;
        public short specVersion, driverVersion, size, driverExtra; public int fields, x, y, orientation, fixedOutput;
        public short color, duplex, yResolution, ttOption, collate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string form;
        public short logPixels; public int bits, width, height, flags, frequency, a, b, c, d, e, f, g, h;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool EnumDisplaySettingsW(string d, int n, ref DevMode m);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int ChangeDisplaySettingsW(ref DevMode m, int flags);
    public static string Size() { var m = new DevMode(); m.size = (short)Marshal.SizeOf(m); EnumDisplaySettingsW(null, -1, ref m); return m.width + "x" + m.height; }
    // The first size other than the current one.
    public static string Other() {
        var m = new DevMode(); m.size = (short)Marshal.SizeOf(m); string now = Size();
        for (int i = 0; EnumDisplaySettingsW(null, i, ref m); i++)
            if (m.width >= 800 && m.bits == 32 && m.width + "x" + m.height != now && ChangeDisplaySettingsW(ref m, 0) == 0) return Size();
        return now;
    }
    // Back to the size at the start.
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int ChangeDisplaySettingsW(IntPtr m, int flags);
    public static void Back() { ChangeDisplaySettingsW(IntPtr.Zero, 0); }
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr w, System.Text.StringBuilder s, int n);
    public static string Front() { var s = new System.Text.StringBuilder(128); GetClassNameW(GetForegroundWindow(), s, 128); return s.ToString(); }
}
"@
[S]::SetProcessDPIAware() | Out-Null
$script:fail = 0
function Check($name, $ok) { if ($ok) { "PASS $name" } else { "FAIL $name"; $script:fail = 1 } }
function Until([int]$seconds, [scriptblock]$done) {
    for ($i = 0; $i -lt $seconds * 4; $i++) { if (& $done) { return $true }; Start-Sleep -Milliseconds 250 }
    return $false
}
$data = Join-Path $Dir "Data"
$log = Join-Path $data "phosphor.log"
function Log() { return (Get-Content -ErrorAction SilentlyContinue $log | Out-String) }
function Shown() { return ((.\drive.exe look) -match "^overlay shown") }
function Running() { return [bool](Get-Process -ErrorAction SilentlyContinue phosphor_rust_screen) }
New-Item -ItemType Directory -Force $data | Out-Null
Set-Content -Path (Join-Path $data "phosphor.ini") -Value "[default]`r`nsource_lines=120`r`npicture_shape=0`r`n[app]`r`ntest.filter_without_app=1`r`noled_care=0`r`n" -NoNewline
Remove-Item -ErrorAction SilentlyContinue $log, env:PHOSPHOR_RUST_CONFIG, env:PHOSPHOR_SCREEN_DUMP

"screen: $([S]::Size())"
$old = Start-Process -PassThru .\oldgame.exe -ArgumentList "120", "--front" -RedirectStandardOutput oldgame.txt
Start-Sleep 3
$env:PHOSPHOR_SCREEN_STATS = Join-Path $Dir "stats.txt"
# Without a window of its own, which would come in front of the game.
$app = Start-Process -PassThru -WindowStyle Hidden .\drive.exe -ArgumentList "app", "phosphor_rust_screen.exe", $old.Id, "200"
Check "an old game: the filter comes on" (Until 20 { Shown })
"in front: $([S]::Front()); $(.\drive.exe look)"
Start-Sleep 11
Get-Content -ErrorAction SilentlyContinue stats.txt
Check "it is a copy of the screen" ((Log) -match "Screen copy started: \d+x\d+, screen copy .*OldGame")
Check "that keeps up with a moving picture" ((Log) -match "Screen copy: (\d+) new pictures in the first 10 s" -and [int]$Matches[1] -gt 50)
$before = [regex]::Matches((Log), "Screen copy started").Count
$size = [S]::Other()
"screen: $size"
# The stand-in keeps its size, so it only fills a screen that got smaller.
Check "another screen size: the copy starts anew or steps aside" (Until 15 { ([regex]::Matches((Log), "Screen copy started").Count -gt $before) -or -not (Shown) })
.\drive.exe look
Stop-Process -Id $old.Id -Force
Check "the game ends: the filter goes" (Until 5 { -not (Shown) })
Start-Sleep 2
$rest = .\drive.exe cpu phosphor_rust_screen.exe 10
"processor time in 10 s without the game in front: $rest"
Check "at rest it uses next to nothing" ([double]($rest -replace " ms", "") -le 50)

# A still picture, filtered: nothing to do either.
$still = Start-Process -PassThru .\msedge.exe -ArgumentList "60"
Start-Sleep 3
.\drive.exe game $still.Id
Check "another game: the filter comes on for it" (Until 20 { Shown })
"in front: $([S]::Front()); running: $(Running)"
Start-Sleep 5
$drawn = (Get-Content stats.txt) -replace " .*", ""
$rest = .\drive.exe cpu phosphor_rust_screen.exe 10
"processor time in 10 s over a still picture: $rest, $drawn then $((Get-Content stats.txt) -replace ' .*', '')"
Check "a still picture isn't drawn again" ([int](((Get-Content stats.txt) -replace " .*", "") -replace "drawn=", "") - [int]($drawn -replace "drawn=", "") -le 3)
Check "the app ends: so does the screen copy" ((Running) -and $(Stop-Process -Id $app.Id -Force; Until 15 { -not (Running) }))
Stop-Process -Id $still.Id -Force -ErrorAction SilentlyContinue
[S]::Back()
"screen: $([S]::Size())"
"log:"
Log
exit $script:fail
