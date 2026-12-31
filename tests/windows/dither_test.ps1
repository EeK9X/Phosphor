# Dither blending (0.53), real composite and Find (0.54) on real Windows (GitHub's windows-2025 runner), with the drivers and shader
# compilers Windows programs get. The stand-in games draw tests/dither_picture.h in each graphics API, with each effect off
# and on; dither_check.exe measures the screen. dither_test.sh does the same under Wine, whose shader compiler accepts more.
# OpenGL and Vulkan have no driver on GitHub's Windows machines, so they run on Mesa's software one, next to the game.
#   dither_test.ps1 <folder with app\ (Phosphor), games\ (stand-in games), dither_check.exe, fakeapp.exe and, for OpenGL and Vulkan,
#                    mesa\ (Mesa's x64\ and x86\) and loader\vulkan-1.dll>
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
function Settings($blend, $cable, $composite) {
    [IO.File]::WriteAllText($env:PHOSPHOR_CONFIG, "[app]`ntest.filter_without_app = 1`noled_care = 0`n[default]`nsource_lines = 240`n" +
        "source_width = 256`nmask_type = 0`nscanline_strength = 0`nblur = 0`nglow = 0`nringing = 0`nbrightness = 1`ncable = $cable`n" +
        "game_type = 1`ndither_blend = $blend`nexp.composite = $composite`n")
}

# Vulkan: Phosphor registers its layer for the listed game. The runner's programs run as administrator, and for those the
# Vulkan loader reads only HKEY_LOCAL_MACHINE, so what Phosphor registered for the user is copied there, with Mesa's driver.
New-Item -ItemType Directory "$root\vk", "$root\Phosphor\Data" -Force | Out-Null
Copy-Item "$dir\games\vkgame.exe", "$dir\loader\vulkan-1.dll" "$root\vk"
Copy-Item "$dir\app\*" "$root\Phosphor" -Recurse -Force
[IO.File]::WriteAllText("$root\Phosphor\Data\install.ini", "mode=portable`r`nbackup=`r`n")
[IO.File]::WriteAllText("$root\Phosphor\Data\games.txt", "130000000000000000`t$root\vk\vkgame.exe`tVulkan Test Game`r`n")
$config = $env:PHOSPHOR_CONFIG
$env:PHOSPHOR_CONFIG = ''   # the app reads its own Data folder
$phosphor = Run "$root\Phosphor\Phosphor.exe" ''
Start-Sleep 8
$phosphor.Kill()
$env:PHOSPHOR_CONFIG = $config
$khronos = 'SOFTWARE\Khronos\Vulkan'
$ours = (Get-Item "HKCU:\$khronos\LoaderSettings" -ErrorAction SilentlyContinue).Property | Where-Object { $_ -like "$root\*" }
New-Item "HKLM:\$khronos\LoaderSettings", "HKLM:\$khronos\Drivers" -Force | Out-Null
New-ItemProperty "HKLM:\$khronos\Drivers" "$dir\mesa\x64\lvp_icd.x86_64.json" -PropertyType DWord -Value 0 -Force | Out-Null
if ($ours) {
    'PASS Phosphor registers its Vulkan layer for the listed game'
    New-ItemProperty "HKLM:\$khronos\LoaderSettings" $ours -PropertyType DWord -Value 0 -Force | Out-Null
} else {
    Fail 'Phosphor registers its Vulkan layer for the listed game'
    Get-ChildItem "$root\Phosphor\Data" | ForEach-Object { $_.Name }
}

# name, stand-in game, arguments, API in the status block (src/layer/status.h)
$load = '--load phosphor_dx.dll --load-at 2'
$cases = @(
    @('d3d9', 'x64\dx9game.exe', $load, 6), @('d3d9-32bit', 'x86\dx9game.exe', $load, 6),
    @('d3d11', 'x64\dx11game.exe', $load, 3), @('d3d11-32bit', 'x86\dx11game.exe', $load, 3),
    @('d3d10', 'x64\dx11game.exe', "$load --api d3d10", 4), @('d3d12', 'x64\dx12game.exe', $load, 2),
    @('opengl', 'x64\gl\glgame.exe', $load, 5), @('opengl-overlay', 'x64\gl\glgame.exe', "$load --old-overlay hold", 5), @('opengl-overlay-again', 'x64\gl\glgame.exe', "$load --old-overlay again", 5), @('opengl-32bit', 'x86\gl\glgame.exe', $load, 5),
    @('vulkan', 'vk\vkgame.exe', '', 1))
foreach ($c in $cases) {
    "===== $($c[0])"
    # name, dither blending, cable (3 composite), real composite
    foreach ($s in @('plain', 0, 0, 0), @('blend', 1, 0, 0), @('cable', 0, 3, 0), @('composite', 0, 3, 2)) {
        $name = "$($c[0])-$($s[0])"
        Settings $s[1] $s[2] $s[3]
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
    if ("$found" -ne 'found lines=217 finer=0 bars=0') { Fail "$($c[0]): Find reads the lines the game draws" }
    if (!$p.HasExited) { $p.Kill() }
    $p.WaitForExit()
    & $check differs "$root\$($c[0])-cable.bmp" "$root\$($c[0])-composite.bmp"
    if ($LASTEXITCODE) { Fail "$($c[0]): real composite" }
    & $check compare "$root\$($c[0])-plain.bmp" "$root\$($c[0])-blend.bmp" 5 240
    if ($LASTEXITCODE) { Fail "$($c[0]): dither blending" }
}
$log = Get-Content "$root\phosphor.log" -ErrorAction SilentlyContinue
$log | Select-Object -Last 60
if (!($log -match 'Direct3D 9 back buffer') -or $log -match 'needs a simpler|pass fits|refused a') { Fail "Direct3D 9: Windows' compiler and driver take every pass as it is" }
exit $script:fail
