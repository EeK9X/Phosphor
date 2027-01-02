# Dither blending (0.53), real composite, the 8 px mask (0.55), Find (0.54), the shortcut for more lines (0.56), Auto (0.57) and Vulkan's HDR output (0.55) on real Windows (GitHub's windows-2025 runner), with the drivers and shader
# compilers Windows programs get. The stand-in games draw tests/dither_picture.h in each graphics API, with each effect off
# and on; dither_check.exe measures the screen. dither_test.sh does the same under Wine, whose shader compiler accepts more.
# OpenGL and Vulkan have no driver on GitHub's Windows machines, so they run on Mesa's software one, next to the game.
#   dither_test.ps1 <folder with app\ (Phosphor), games\ (stand-in games), dither_check.exe, fakeapp.exe and, for OpenGL and Vulkan,
#                    mesa\ (Mesa's x64\ and x86\) and loader\ (vulkan-1.dll and x86\vulkan-1.dll); hdr\: the Experimental
#                    layer, phosphor_layer.dll and phosphor_layer32.dll; old\: the Experimental Phosphor>
param([string]$dir = 'screen')
$ErrorActionPreference = 'Stop'
$dir = (Resolve-Path $dir).Path
$env:PHOSPHOR_TEST_NO_AUTO_CHECK = '1'
$env:GALLIUM_DRIVER = 'llvmpipe'
$check = "$dir\dither_check.exe"
$script:fail = 0
function Fail($what) { "FAIL $what"; $script:fail = 1 }
function Run($exe, $arguments) {
    $s = New-Object Diagnostics.ProcessStartInfo $exe, $arguments
    $s.UseShellExecute = $false
    $s.WorkingDirectory = Split-Path $exe
    [Diagnostics.Process]::Start($s)
}
& $check size
if ($LASTEXITCODE) { Fail 'the display is at least 1280x720'; exit 1 }

$root = "$dir\dither-test"
Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
foreach ($arch in 'x64', 'x86') {
    New-Item -ItemType Directory "$root\$arch\gl" -Force | Out-Null
    $games = if ($arch -eq 'x86') { "$dir\games\x86" } else { "$dir\games" }
    Copy-Item "$games\*.exe" "$root\$arch"
    Copy-Item "$dir\app\phosphor_dx$(if ($arch -eq 'x86') { '32' }).dll" "$root\$arch\phosphor_dx.dll"
    Copy-Item "$games\glgame.exe", "$root\$arch\phosphor_dx.dll", "$dir\mesa\$arch\*.dll" "$root\$arch\gl"
}
$env:PHOSPHOR_CONFIG = "$root\phosphor.ini"
function Settings($blend, $cable, $composite, $more = '') {
    [IO.File]::WriteAllText($env:PHOSPHOR_CONFIG, "[app]`ntest.filter_without_app = 1`noled_care = 0`n[default]`nsource_lines = 240`n" +
        "source_width = 256`nmask_type = 0`nscanline_strength = 0`nblur = 0`nglow = 0`nringing = 0`nbrightness = 1`ncable = $cable`n" +
        "game_type = 1`ndither_blend = $blend`nexp.composite = $composite`n$more")
}

# Vulkan: Phosphor registers its layer for the listed games, 64-bit and 32-bit. The runner's programs run as administrator,
# and for those the Vulkan loader reads only HKEY_LOCAL_MACHINE (a 32-bit game its own half, WOW6432Node), so what Phosphor
# registered for the user is copied there, with Mesa's driver.
New-Item -ItemType Directory "$root\vk", "$root\vk32", "$root\Phosphor\Data" -Force | Out-Null
Copy-Item "$dir\games\vkgame.exe", "$dir\loader\vulkan-1.dll" "$root\vk"
Copy-Item "$dir\games\x86\vkgame.exe", "$dir\loader\x86\vulkan-1.dll" "$root\vk32"
Copy-Item "$dir\app\*" "$root\Phosphor" -Recurse -Force
[IO.File]::WriteAllText("$root\Phosphor\Data\install.ini", "mode=portable`r`nbackup=`r`n")
[IO.File]::WriteAllText("$root\Phosphor\Data\games.txt", "130000000000000000`t$root\vk\vkgame.exe`tVulkan Test Game`r`n" +
    "130000000000000001`t$root\vk32\vkgame.exe`t32-bit Vulkan Test Game`r`n")
$config = $env:PHOSPHOR_CONFIG
$env:PHOSPHOR_CONFIG = ''   # the app reads its own Data folder
$phosphor = Run "$root\Phosphor\Phosphor.exe" ''
Start-Sleep 8
$phosphor.Kill()
$env:PHOSPHOR_CONFIG = $config
$ours = (Get-Item 'HKCU:\SOFTWARE\Khronos\Vulkan\LoaderSettings' -ErrorAction SilentlyContinue).Property | Where-Object { $_ -like "$root\*" }
if ($ours) { 'PASS Phosphor registers its Vulkan layer for the listed games' }
else {
    Fail 'Phosphor registers its Vulkan layer for the listed games'
    Get-ChildItem "$root\Phosphor\Data" | ForEach-Object { $_.Name }
}
foreach ($k in @('HKLM:\SOFTWARE\Khronos\Vulkan', 'x64\lvp_icd.x86_64.json'), @('HKLM:\SOFTWARE\WOW6432Node\Khronos\Vulkan', 'x86\lvp_icd.x86.json')) {
    New-Item "$($k[0])\LoaderSettings", "$($k[0])\Drivers" -Force | Out-Null
    New-ItemProperty "$($k[0])\Drivers" "$dir\mesa\$($k[1])" -PropertyType DWord -Value 0 -Force | Out-Null
    if ($ours) { New-ItemProperty "$($k[0])\LoaderSettings" $ours -PropertyType DWord -Value 0 -Force | Out-Null }
}

# name, stand-in game, arguments, API in the status block (src/layer/status.h)
$load = '--load phosphor_dx.dll --load-at 2'
$cases = @(
    @('d3d9', 'x64\dx9game.exe', $load, 6), @('d3d9-32bit', 'x86\dx9game.exe', $load, 6),
    @('d3d11', 'x64\dx11game.exe', $load, 3), @('d3d11-32bit', 'x86\dx11game.exe', $load, 3),
    @('d3d10', 'x64\dx11game.exe', "$load --api d3d10", 4), @('d3d12', 'x64\dx12game.exe', $load, 2),
    @('opengl', 'x64\gl\glgame.exe', $load, 5), @('opengl-overlay', 'x64\gl\glgame.exe', "$load --old-overlay hold", 5), @('opengl-overlay-again', 'x64\gl\glgame.exe', "$load --old-overlay again", 5), @('opengl-32bit', 'x86\gl\glgame.exe', $load, 5),
    @('vulkan', 'vk\vkgame.exe', '', 1), @('vulkan-32bit', 'vk32\vkgame.exe', '', 1))
foreach ($c in $cases) {
    "===== $($c[0])"
    # name, dither blending, cable (3 composite), real composite
    # mask8: the 8 px mask (0.55), for 5K and taller screens
    foreach ($s in @('plain', 0, 0, 0), @('blend', 1, 0, 0), @('cable', 0, 3, 0), @('composite', 0, 3, 2), @('mask8', 0, 0, 0)) {
        $name = "$($c[0])-$($s[0])"
        Settings $s[1] $s[2] $s[3] $(if ($s[0] -eq 'mask8') { "mask_type = 1`nmask_size = 8`nmask_strength = 0.8`n" })
        $p = Run "$root\$($c[1])" "--frames 1000000 --hold-at 5 --dither 240 --status-out $name.txt $($c[2])"
        & $check wait $p.Id $c[3] 60
        if ($LASTEXITCODE) { Fail "$($name): filtered"; Get-Content "$(Split-Path "$root\$($c[1])")\$name.txt" -ErrorAction SilentlyContinue }
        & $check grab "$root\$name.bmp"
        if (!$p.HasExited) { $p.Kill() }
        $p.WaitForExit()
    }
    # "Find" (0.54): the stand-in app asks a game that draws 217 lines how many it draws.
    Settings 0 0 0
    $exe = Split-Path $c[1] -Leaf
    $p = Run "$root\$($c[1])" "--frames 1000000 --dither 217 --status-out $($c[0])-find.txt $($c[2])"
    & $check wait $p.Id $c[3] 60
    $found = & "$dir\fakeapp.exe" 60 --find 1 $exe
    "$($c[0]): $found"
    if ("$found" -ne 'found lines=217 width=256 finer=0 bars=0') { Fail "$($c[0]): Find reads the lines the game draws" }
    if (!$p.HasExited) { $p.Kill() }
    $p.WaitForExit()
    # The shortcut for more lines (0.56): one more than 240, and the game shows the number for two seconds.
    $p = Run "$root\$($c[1])" "--frames 1000000 --hold-at 5 --dither 240 --status-out $($c[0])-lines.txt $($c[2])"
    & $check wait $p.Id $c[3] 60
    $more = & "$dir\fakeapp.exe" 60 --lines 1 $exe
    # Direct3D 12 on the runner takes 0.3 s a frame and shows it a few frames later: look until the number is there.
    foreach ($try in 1..8) {
        & $check grab "$root\$($c[0])-lines.bmp"
        $shown = & $check number "$root\$($c[0])-lines.bmp"
        if ("$shown" -ne 'none') { break }
        Start-Sleep -Milliseconds 200
    }
    Start-Sleep 4
    & $check grab "$root\$($c[0])-lines-after.bmp"
    if (!$p.HasExited) { $p.Kill() }
    $p.WaitForExit()
    $after = & $check number "$root\$($c[0])-lines-after.bmp"
    "$($c[0]): $more, shown $shown, later $after"
    if ("$more" -notmatch '^lines=(\d+) steps=\d+$' -or $Matches[1] -ne "$shown" -or [int]$Matches[1] -le 240 -or "$after" -ne 'none') { Fail "$($c[0]): the shortcut for more lines" }
    & $check differs "$root\$($c[0])-cable.bmp" "$root\$($c[0])-composite.bmp"
    if ($LASTEXITCODE) { Fail "$($c[0]): real composite" }
    & $check mask8 "$root\$($c[0])-mask8.bmp"
    if ($LASTEXITCODE) { Fail "$($c[0]): 8 px mask" }
    & $check compare "$root\$($c[0])-plain.bmp" "$root\$($c[0])-blend.bmp" 5 240
    if ($LASTEXITCODE) { Fail "$($c[0]): dither blending" }
}
# Flatline's motion clarity (flatline_standin.cpp): its window shows the game's picture from before the layer, and gets the
# layer's filter once. The brightness at the top left tells: lower than the game's, and lower still when filtered twice.
Add-Type -AssemblyName System.Drawing
function Level($bmp) {
    $b = New-Object Drawing.Bitmap $bmp
    $sum = 0
    foreach ($y in 8..70) { foreach ($x in 10..40) { $sum += $b.GetPixel($x, $y).G } }
    $b.Dispose()
    [math]::Round($sum / (63 * 31), 1)
}
foreach ($c in @('vulkan', 'vk', "$dir\games\FlatlinePacer.dll"), @('vulkan-32bit', 'vk32', "$dir\games\x86\FlatlinePacer32.dll")) {
    "===== $($c[0])-flatline"
    Settings 0 0 0 "brightness = 0.5`n"
    $p = Run "$root\$($c[1])\vkgame.exe" "--seconds 15 --hold-at 5 --dither 240 --status-out $($c[0])-alone.txt"
    Start-Sleep 10
    & $check grab "$root\$($c[0])-alone.bmp"
    if (!$p.WaitForExit(60000)) { $p.Kill() }
    $levels = @{}
    foreach ($steady in '', '1') {
        $env:FLATLINE_TEST_STEADY = $steady   # empty: an older Flatline, whose window stays without the filter
        $p = Run "$root\$($c[1])\vkgame.exe" "--seconds 20 --hold-at 5 --dither 240 --status-out $($c[0])-flatline$steady.txt --flatline $($c[2])"
        if (!$p.WaitForExit(90000)) { $p.Kill() }
        $last = @(@(Get-Content "$root\$($c[1])\flatline.txt" -ErrorAction SilentlyContinue) -match '^white ')
        $levels[$steady] = if ($last) { [double]($last[-1] -replace 'white ') } else { 0 }
    }
    $env:FLATLINE_TEST_STEADY = ''
    $alone = Level "$root\$($c[0])-alone.bmp"
    "$($c[0]): alone $alone, in Flatline's window $($levels['1']), in an older one's $($levels[''])"
    if ($alone -lt 20 -or [math]::Abs($levels['1'] - $alone) -ge 8) { Fail "$($c[0]): Flatline's window is filtered once" }
    if ($levels[''] - $alone -lt 15) { Fail "$($c[0]): an older Flatline's window stays as it was" }
}
# Vulkan's HDR output, in the Experimental layer: from the start, and with the filter off, where the game's picture stays.
# No screen here shows HDR: PHOSPHOR_TEST_HDR_DISPLAY=1 stands in for one, and shows the linear picture as it is.
Copy-Item "$dir\hdr\phosphor_layer*.dll" "$root\Phosphor" -Force
$env:PHOSPHOR_TEST_HDR_DISPLAY = '1'
foreach ($c in @('vulkan', 'vk'), @('vulkan-32bit', 'vk32')) {
    foreach ($s in @('hdr', 1), @('hdr-off', 0)) {
        $name = "$($c[0])-$($s[0])"
        "===== $name"
        Settings 0 0 0 "hdr_output = 1`nenabled_at_start = $($s[1])`n"
        $p = Run "$root\$($c[1])\vkgame.exe" "--seconds 15 --hold-at 5 --dither 240 --status-out $name.txt"
        Start-Sleep 10
        & $check grab "$root\$name.bmp"
        if (!$p.WaitForExit(60000)) { $p.Kill() }
        $text = Get-Content "$root\$($c[1])\$name.txt" -Raw -ErrorAction SilentlyContinue
        $text
        if ($text -notmatch "enabled $($s[1]) .* hdr 1" -or $text -notmatch 'present failures 0') { Fail "$($name): HDR output" }
        if ($text -notmatch 'sees \d+ formats, 0 not SDR') { Fail "$($name): the game isn't told of HDR formats" }
        if ($s[1]) { & $check hdr "$root\$name.bmp" "$root\$($c[0])-plain.bmp" } else { & $check hdr "$root\$name.bmp" }
        if ($LASTEXITCODE) { Fail "$($name): the picture" }
    }
}
Remove-Item Env:PHOSPHOR_TEST_HDR_DISPLAY
# Resolution: Auto (0.57), in the Experimental build: games that go from 217 to 240 lines while they run, set to 200.
foreach ($p in @('x64', ''), @('x86', '32')) {
    Copy-Item "$dir\old\phosphor_dx$($p[1]).dll" "$root\$($p[0])\phosphor_dx.dll" -Force
    Copy-Item "$dir\old\phosphor_dx$($p[1]).dll" "$root\$($p[0])\gl\phosphor_dx.dll" -Force
}
Settings 0 0 0 "source_lines = 200`nauto_lines = 1`n"
foreach ($c in $cases | Where-Object { $_[0] -notlike '*overlay*' }) {
    $before = @(Get-Content "$root\phosphor.log" -ErrorAction SilentlyContinue).Count
    $p = Run "$root\$($c[1])" "--frames 1000000 --dither 217240 --status-out $($c[0])-auto.txt $($c[2])"
    foreach ($try in 1..90) {
        Start-Sleep 1
        $seen = (@(Get-Content "$root\phosphor.log" -ErrorAction SilentlyContinue | Select-Object -Skip $before) |
            Select-String 'Resolution: Auto, (\d+) lines' | ForEach-Object { $_.Matches[0].Groups[1].Value }) -join ' '
        if ($seen -match '240$') { break }
    }
    if (!$p.HasExited) { $p.Kill() }
    $p.WaitForExit()
    "$($c[0]): Auto went to $seen"
    if ($seen -ne '217 240') { Fail "$($c[0]): Auto follows the game's lines" }
}
$log = Get-Content "$root\phosphor.log" -ErrorAction SilentlyContinue
$log | Select-Object -Last 60
if (!($log -match 'Direct3D 9 back buffer') -or $log -match 'needs a simpler|pass fits|refused a') { Fail "Direct3D 9: Windows' compiler and driver take every pass as it is" }
exit $script:fail
