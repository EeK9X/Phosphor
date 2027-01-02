# The whole app with stand-in games on real Windows: Phosphor.exe finds each listed game as it comes to the front and the
# filter draws in it. Wine can't show these: its shader compiler accepts names Microsoft's refuses (until 0.52.0 no
# Direct3D 9 game was filtered on Windows, and every Wine test passed), and it sends no foreground events.
# games_test.ps1 <folder with app\ (Phosphor), games\ (stand-in games) and sm3check.exe>
param([string]$dir = 'screen')
$ErrorActionPreference = 'Stop'
$dir = (Resolve-Path $dir).Path
$env:PHOSPHOR_TEST_NO_AUTO_CHECK = '1'
$script:fail = 0
function Check($what, $ok) { if ($ok) { "PASS $what" } else { "FAIL $what"; $script:fail = 1 } }
function Run($exe, $arguments) {
    $s = New-Object Diagnostics.ProcessStartInfo $exe, $arguments
    $s.UseShellExecute = $false
    $s.WorkingDirectory = Split-Path $exe
    [Diagnostics.Process]::Start($s)
}

$sm3 = & "$dir\sm3check.exe" | Out-String
$sm3
Check "Direct3D 9 shaders: Microsoft's compiler takes every variant" ($sm3 -match 'ps_3_0 ok' -and $sm3 -notmatch 'ps_3_0 refused')
Check "Direct3D 9 shaders draw the same picture as the others" ($sm3 -match '(?m)^checked all' -and $sm3 -notmatch '(?m)^FAIL')

$root = "$dir\games-test"
Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
$app = "$root\Phosphor"
New-Item -ItemType Directory "$app\Data" -Force | Out-Null
Copy-Item "$dir\app\*" $app -Recurse -Force
[IO.File]::WriteAllText("$app\Data\install.ini", "mode=portable`r`nbackup=`r`n")
[IO.File]::WriteAllText("$app\Data\phosphor.ini", "[default]`r`nsource_lines=60`r`nbrightness=0.7`r`n")
# name, stand-in game, arguments, graphics API in the status block (src/layer/status.h). OpenGL and Vulkan are in
# dither_test.ps1, which brings a driver for them. Frames are slow there: the processor draws them.
$games = @(
    @('nine32', 'x86\dx9game.exe', '--seconds 12', 6), @('nine64', 'dx9game.exe', '--seconds 12', 6),
    @('nineex', 'x86\dx9game.exe', '--seconds 12 --ex', 6),
    @('full', 'x86\dx9game.exe', '--seconds 12 --size 1024 768 --fullscreen', 6),
    @('small', 'dx9game.exe', '--seconds 12 --size 240 160', 6),
    @('eleven32', 'x86\dx11game.exe', '--seconds 14', 3), @('eleven64', 'dx11game.exe', '--seconds 14 --flip', 3),
    @('ten', 'dx11game.exe', '--seconds 14 --api d3d10', 4), @('twelve', 'dx12game.exe', '--seconds 14', 2),
    @('engine', 'dx12game.exe', '--seconds 14 --engine --format bgra', 2), @('beam', 'dx12game.exe', '--seconds 14 --beam --format bgra', 2),
    @('mixed', 'dx12game.exe', '--seconds 14 --mixed', 2),
    # next to an overlay that keeps writing over the function that shows the picture (old_overlay.h)
    @('over9', 'dx9game.exe', '--seconds 14 --old-overlay hold', 6), @('over932', 'x86\dx9game.exe', '--seconds 14 --old-overlay again', 6),
    @('over10', 'dx11game.exe', '--seconds 14 --api d3d10 --old-overlay hold', 4),
    @('over11', 'dx11game.exe', '--seconds 14 --flip --old-overlay hold', 3), @('over11again', 'dx11game.exe', '--seconds 14 --flip --old-overlay again', 3),
    @('over1132', 'x86\dx11game.exe', '--seconds 14 --old-overlay again', 3),
    @('over12', 'dx12game.exe', '--seconds 14 --old-overlay hold', 2), @('over12again', 'dx12game.exe', '--seconds 14 --old-overlay again', 2),
    @('over11closes', 'dx11game.exe', '--seconds 24 --flip --old-overlay closes', 3),
    # still starting when their window comes to the front (slow_start.h)
    @('cloak9', 'dx9game.exe', '--seconds 24 --slow-start cloak', 6), @('cloak932', 'x86\dx9game.exe', '--seconds 24 --slow-start cloak', 6),
    @('cloak10', 'dx11game.exe', '--seconds 24 --api d3d10 --slow-start cloak', 4),
    @('cloak11', 'dx11game.exe', '--seconds 24 --flip --slow-start cloak', 3), @('cloak12', 'dx12game.exe', '--seconds 24 --slow-start cloak', 2),
    @('late9', 'late\dx9game.exe', '--seconds 24 --slow-start vulkan', 6), @('late10', 'late\dx11game.exe', '--seconds 24 --api d3d10 --slow-start vulkan', 4),
    @('late11', 'late\dx11game.exe', '--seconds 24 --flip --slow-start vulkan', 3), @('late12', 'late\dx12game.exe', '--seconds 24 --slow-start vulkan', 2),
    @('busy11', 'dx11game.exe', '--seconds 24 --flip --slow-start busy', 3), @('busy12', 'dx12game.exe', '--seconds 24 --slow-start busy', 2))
$list = ''
foreach ($g in $games + , @('first', 'dx9game.exe', '')) {
    New-Item -ItemType Directory "$root\$($g[0])" | Out-Null
    Copy-Item "$dir\games\$($g[1])" "$root\$($g[0])\$($g[0]).exe"
    # by name only: these machines have no Vulkan
    if ($g[0] -like 'late*') { Copy-Item "$env:windir\System32\version.dll" "$root\$($g[0])\vulkan-1.dll" }
    $list += "130000000000000000`t$root\$($g[0])\$($g[0]).exe`t$($g[0])`r`n"
}
[IO.File]::WriteAllText("$app\Data\games.txt", $list)
Add-Type -AssemblyName System.Drawing
# The darkest point down the picture's white bar. The games draw it plain white at the top left; with the filter at 70 %
# brightness it is darker. The status block alone isn't proof: until 0.52.0 it said "filtered" in Direct3D 10 games that
# weren't.
function DarkestWhite($file) {
    $b = New-Object Drawing.Bitmap 400, 160
    $g = [Drawing.Graphics]::FromImage($b)
    $g.CopyFromScreen(0, 0, 0, 0, $b.Size)
    $g.Dispose()
    $b.Save($file)
    $darkest = (8..70 | ForEach-Object { $b.GetPixel(15, $_).G } | Measure-Object -Minimum).Minimum
    $b.Dispose()
    $darkest
}
function Report($name) { Get-Content "$root\$name\out.txt" -Raw -ErrorAction SilentlyContinue }

$phosphor = Run "$app\Phosphor.exe" ''
Start-Sleep 5
foreach ($g in $games) {
    $p = Run "$root\$($g[0])\$($g[0]).exe" "--status-out out.txt $($g[2])"
    Start-Sleep $(if ($g[2] -match 'closes|slow-start') { 19 } else { 9 })
    $white = DarkestWhite "$dir\game-$($g[0]).png"
    if (!$p.WaitForExit(60000)) { $p.Kill() }
    $r = Report $g[0]
    $r
    Check "game filtered: $($g[0])" ($r -match "output 1 api $($g[3])")
    if ($g[3] -eq 2) { Check "the game's own pictures keep going: $($g[0])" ($r -match 'present failures 0\b') }
    if ($g[0] -like 'over*') {
        $seen = if ($r -match 'status: .* frames (\d+)') { [int]$Matches[1] } else { 0 }
        $calls = if ($r -match 'old overlay calls (\d+)') { [int]$Matches[1] } else { 0 }
        Check "the filter and the overlay both keep going: $($g[0]) ($seen filtered, $calls overlay)" ($seen -gt 20 -and ($calls -ge $seen -or $g[0] -like '*closes'))
    }
    if ($g[0] -ne 'full') {   # a screenshot can't see exclusive full screen
        Check "the picture on screen is filtered: $($g[0]) (white is $white)" ($white -gt 20 -and $white -lt 245)
    }
}
# A game that loses its graphics device: the Games tab must not say "Filter on" (status output 3)
$p = Run "$root\twelve\twelve.exe" '--seconds 14 --lose-after 3 --status-out lost.txt'
if (!$p.WaitForExit(60000)) { $p.Kill() }
$r = Get-Content "$root\twelve\lost.txt" -Raw
$r
Check 'a game that lost its graphics device is not called filtered' ($r -match 'output 3 api 2' -and $r -notmatch 'present failures 0\b')
# A second listed game comes to the front while the first is still open with its filter
$first = Run "$root\first\first.exe" '--seconds 40 --status-out out.txt'
Start-Sleep 8
$second = Run "$root\nine64\nine64.exe" '--seconds 14 --status-out second.txt'
if (!$second.WaitForExit(60000)) { $second.Kill() }
Check "a second listed game gets the filter too" ((Get-Content "$root\nine64\second.txt" -Raw) -match 'output 1 api 6')
if (!$first.HasExited) { $first.Kill() }
$phosphor.Kill()
Get-Content "$app\Data\phosphor.log"
exit $script:fail
