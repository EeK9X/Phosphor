# HDR through a copy of the screen (0.55, Experimental) on real Windows (GitHub's windows-2025 runner), for the graphics APIs
# with no HDR of their own: Direct3D 9, Direct3D 10 and OpenGL. The Experimental Phosphor.exe filters a stand-in game that
# holds one picture; its HDR picture must show the colors dither_test.ps1 got from the same filter inside the same game.
# Runs after dither_test.ps1, in its folder. No screen here shows HDR (PHOSPHOR_TEST_HDR_DISPLAY=1 stands in for one), and
# none has a variable refresh rate.
#   screen_hdr_test.ps1 <folder with old\ (the Experimental build), dither_check.exe and dither-test\>
param([string]$dir = 'screen')
$ErrorActionPreference = 'Stop'
$dir = (Resolve-Path $dir).Path
$root = "$dir\dither-test"
$check = "$dir\dither_check.exe"
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class U {
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr w, System.Text.StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr w, int[] r);
    public static string Front() {
        var c = new System.Text.StringBuilder(64); var r = new int[4]; IntPtr w = GetForegroundWindow();
        GetClassName(w, c, 64); GetWindowRect(w, r);
        return "in front: " + c + " " + String.Join(",", r);
    }
}
"@
$env:PHOSPHOR_TEST_NO_AUTO_CHECK = '1'
$env:PHOSPHOR_TEST_HDR_DISPLAY = '1'
$env:GALLIUM_DRIVER = 'llvmpipe'
Remove-Item Env:PHOSPHOR_CONFIG -ErrorAction SilentlyContinue   # the app reads its own Data folder
$script:fail = 0
function Check($name, $ok) { if ($ok) { "PASS $name" } else { "FAIL $name"; $script:fail = 1 } }
function Run($exe, $arguments) {
    $s = New-Object Diagnostics.ProcessStartInfo $exe, $arguments
    $s.UseShellExecute = $false
    $s.WorkingDirectory = Split-Path $exe
    [Diagnostics.Process]::Start($s)
}
& $check size
if ($LASTEXITCODE) { 'FAIL the display is at least 1280x720'; exit 1 }

$app = "$root\screen-hdr"
Copy-Item "$dir\old" $app -Recurse -Force
New-Item -ItemType Directory "$app\Data" -Force | Out-Null
[IO.File]::WriteAllText("$app\Data\install.ini", "mode=portable`r`nbackup=`r`n")
# name (as in dither_test.ps1), stand-in game, arguments. "moving" is for the lag: the held picture never changes.
foreach ($c in @('d3d9', 'x64\dx9game.exe', '--hold-at 5'), @('d3d10', 'x64\dx11game.exe', '--api d3d10 --hold-at 5'),
               @('opengl', 'x64\gl\glgame.exe', '--hold-at 5'), @('moving', 'x64\dx9game.exe', '')) {
    $name = $c[0]
    $game = "$root\$($c[1])"
    $exe = Split-Path $game -Leaf
    "===== $name"
    [IO.File]::WriteAllText("$app\Data\phosphor.ini", "[app]`noled_care = 0`n[default]`nsource_lines = 240`nsource_width = 256`n" +
        "mask_type = 0`nscanline_strength = 0`nblur = 0`nglow = 0`nringing = 0`nbrightness = 1`ncable = 0`ngame_type = 1`n" +
        "dither_blend = 0`nhdr_output = 1`nhdr_game = 3`n")
    [IO.File]::WriteAllText("$app\Data\games.txt", "130000000000000000`t$game`tTest Game`r`n")
    Remove-Item "$app\Data\phosphor.log" -ErrorAction SilentlyContinue
    # Every filtered picture of a held game; the last one counts, as the first may be from before it held still.
    $env:PHOSPHOR_SCREEN_DUMP = if ($name -eq 'moving') { '' } else { "$root\$name-screen-hdr-%d.bmp" }
    $env:PHOSPHOR_SCREEN_DUMP_EVERY = '1'
    $phosphor = Run "$app\Phosphor.exe" ''
    Start-Sleep 4
    $p = Run $game "--frames 1000000 --front 1 --dither 240 $($c[2])"   # second: Windows gives a new program the front
    for ($i = 0; $i -lt 40; ++$i) {   # the log's summary comes 10 s after the copy starts
        Start-Sleep 1
        $log = Get-Content "$app\Data\phosphor.log" -Raw -ErrorAction SilentlyContinue
        if ($log -match 'in the first 10 s') { break }
    }
    $log
    [U]::Front()
    $modules = (Get-Process -Id $p.Id -ErrorAction SilentlyContinue).Modules.ModuleName
    Check "$($name): the game is filtered in HDR through the copy" ($log -match "settings of $exe" -and $log -match 'HDR output on' -and
        $log -match 'Screen copy started: 1280x720, screen copy' -and $log -match 'overlay shown')
    Check "$($name): nothing of Phosphor's is in the game" ($modules -and !($modules -match '^phosphor'))
    if (!$p.HasExited) { $p.Kill() }
    $p.WaitForExit()
    Start-Sleep 3
    Check "$($name): the copy ends with the game" (!(Get-Process phosphor_screen -ErrorAction SilentlyContinue))
    $phosphor.Kill()
    $phosphor.WaitForExit()
    if ($name -ne 'moving') {
        $shown = Get-ChildItem "$root\$name-screen-hdr-*.bmp" | Sort-Object LastWriteTime | Select-Object -Last 1
        "pictures: $(@(Get-ChildItem "$root\$name-screen-hdr-*.bmp").Count), last $($shown.Name)"
        & $check hdr "$($shown.FullName)" "$root\$name-plain.bmp"
        if ($LASTEXITCODE) { Check "$($name): the picture" $false }
    } else {
        $lag = [regex]::Match("$log", '([\d.]+) ms from Windows. picture to the filtered one').Groups[1].Value
        Check "the lag is measured (on a software driver: $lag ms)" ($lag -and [double]$lag -gt 0)
    }
}
exit $script:fail
