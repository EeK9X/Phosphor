# Flatline's window over a game on real Windows, as tests/flatline_window_test.sh does under Wine: the filter is drawn once
# in what the player sees, whichever of the two was in the game first: on the screen for the game alone, in the stand-in's
# window for the two together (White in flatline_standin.cpp). The settings take white down to 70 %, so a second time shows
# as a darker white. OpenGL is left to Wine: these machines have no driver for it.
# flatline_test.ps1 <folder with app\ (Phosphor) and games\ (stand-in games, FlatlinePacer.dll)>
param([string]$dir = 'screen')
$ErrorActionPreference = 'Stop'
$dir = (Resolve-Path $dir).Path
$script:fail = 0
function Check($what, $ok) { if ($ok) { "PASS $what" } else { "FAIL $what"; $script:fail = 1 } }
$root = "$dir\flatline-test"
Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory "$root\x86" -Force | Out-Null
Copy-Item "$dir\games\*.exe", "$dir\games\FlatlinePacer.dll", "$dir\app\phosphor_dx.dll" $root
Copy-Item "$dir\games\x86\*.exe", "$dir\games\x86\FlatlinePacer32.dll", "$dir\app\phosphor_dx32.dll" "$root\x86"
[IO.File]::WriteAllText("$root\phosphor.ini", "[default]`r`nsource_lines=60`r`nbrightness=0.7`r`n[app]`r`ntest.filter_without_app=1`r`n")
$env:PHOSPHOR_CONFIG = "$root\phosphor.ini"
Add-Type -AssemblyName System.Drawing
# The brightness of the white bar at the picture's top left: its average, because scanlines and mask make single dots differ.
function White($file) {
    $b = New-Object Drawing.Bitmap 400, 160
    $g = [Drawing.Graphics]::FromImage($b)
    $g.CopyFromScreen(0, 0, 0, 0, $b.Size)
    $g.Dispose()
    $b.Save($file)
    $sum = 0
    foreach ($y in 8..70) { foreach ($x in 10..40) { $sum += $b.GetPixel($x, $y).G } }
    $b.Dispose()
    [math]::Round($sum / (63 * 31), 1)
}
function Show($name, $exe, $dll, $order, $extra) {
    $wait = if ($exe -like 'dx12*') { 20 } else { 13 }   # these machines draw in software, Direct3D 12 at 3 pictures a second
    $env:FLATLINE_TEST_ORDER = $order
    $folder = Split-Path "$root\$exe"
    Remove-Item "$folder\flatline.txt" -ErrorAction SilentlyContinue
    $s = New-Object Diagnostics.ProcessStartInfo "$root\$exe", "--seconds $($wait + 3) --hold-at 5 --status-out $name.txt $extra --load $dll --load-at 2"
    $s.UseShellExecute = $false
    $s.WorkingDirectory = $folder
    $p = [Diagnostics.Process]::Start($s)
    Start-Sleep $wait
    $white = White "$dir\flatline-$name.png"
    if (!$p.WaitForExit(60000)) { $p.Kill() }
    if ($order) {
        $lines = @(Get-Content "$folder\flatline.txt" -ErrorAction SilentlyContinue)
        $script:shown = $lines -contains 'shown 1'
        $last = @($lines -match '^white ')
        $white = if ($last) { [double]($last[-1] -replace 'white ') } else { 0 }
        if (!$script:shown) { Get-Content "$folder\flatline.txt", "$folder\$name.txt" -ErrorAction SilentlyContinue | Out-Host }
    }
    $white
}
$one = @{}
foreach ($g in @('nine', 'dx9game.exe', ''), @('ten', 'dx11game.exe', '--api d3d10'), @('eleven', 'dx11game.exe', '--flip'), @('twelve', 'dx12game.exe', ''),
        @('nine32', 'x86\dx9game.exe', ''), @('eleven32', 'x86\dx11game.exe', '')) {
    $phosphor = if ($g[1] -like 'x86*') { 'phosphor_dx32.dll' } else { 'phosphor_dx.dll' }
    $flatline = $phosphor -replace 'phosphor_dx', 'FlatlinePacer'
    $alone = $one[$g[0]] = Show "$($g[0])-one" $g[1] $phosphor '' $g[2]
    Check "the filter draws: $($g[0]) (white is $alone)" ($alone -gt 20 -and $alone -lt 230)
    foreach ($order in 'first', 'last') {
        $white = Show "$($g[0])-$order" $g[1] $flatline $order $g[2]
        Check "the stand-in's window is up: $($g[0]), Flatline $order" $script:shown
        Check "the filter is drawn once: $($g[0]), Flatline $order (white is $white)" ([math]::Abs($white - $alone) -lt 8)
    }
}
# Flatline 2.26's steady motion: it takes the picture without the filter, and its window gets the filter.
$env:FLATLINE_TEST_STEADY = '1'
foreach ($g in @('eleven', 'dx11game.exe', '--flip', 'FlatlinePacer.dll'), @('twelve', 'dx12game.exe', '', 'FlatlinePacer.dll'),
        @('eleven32', 'x86\dx11game.exe', '', 'FlatlinePacer32.dll')) {
    $white = Show "$($g[0])-steady" $g[1] $g[3] 'first' $g[2]
    $said = @(@(Get-Content "$(Split-Path "$root\$($g[1])")\flatline.txt" -ErrorAction SilentlyContinue) -match '^unfiltered ')
    Check "Flatline gets the picture without the filter: $($g[0])" ($said -and $said[-1] -eq 'unfiltered 1')
    Check "its window is filtered once: $($g[0]) (white is $white)" ([math]::Abs($white - $one[$g[0]]) -lt 8)
}
Get-Content "$root\phosphor.log"
exit $script:fail
