Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$root = (Get-Location).Path; mkdir res | Out-Null
$env:PHOSPHOR_TEST_NO_AUTO_CHECK='1'
function Shot($f) { $b=[System.Windows.Forms.Screen]::PrimaryScreen.Bounds; $i=New-Object Drawing.Bitmap $b.Width,$b.Height; $g=[Drawing.Graphics]::FromImage($i); $g.CopyFromScreen(0,0,0,0,$i.Size); $i.Save($f) }
$jobs = @()
foreach ($v in '4.4.1','4.6','4.8') { curl.exe -sfL -o "g$v.zip" "https://godot-releases.nbg1.your-objectstorage.com/$v-stable/Godot_v$v-stable_win64.exe.zip"; Expand-Archive "g$v.zip" "g$v" }
foreach ($c in @('4.4.1','opengl3'),@('4.4.1','d3d12'),@('4.6','d3d12'),@('4.6','vulkan'),@('4.8','d3d12'),@('4.8','opengl3')) {
  $v=$c[0]; $drv=$c[1]; $n="$v-$drv"; "=== $n"
  $d="$root\t-$n"; mkdir "$d\game" | Out-Null; Copy-Item -r p\app "$d\ph"; mkdir "$d\ph\Data" -Force | Out-Null
  Copy-Item (Get-ChildItem "g$v\*win64.exe").FullName "$d\game\Game.exe"; Copy-Item -r p\tmp-godot\proj "$d\proj"
  [IO.File]::WriteAllText("$d\ph\Data\install.ini","mode=portable`r`nbackup=`r`n")
  [IO.File]::WriteAllText("$d\ph\Data\phosphor.ini","[default]`r`nsource_lines=60`r`nmask=0`r`n")
  [IO.File]::WriteAllText("$d\ph\Data\games.txt","130000000000000000`t$d\game\Game.exe`tGame`r`n")
  $ph = Start-Process "$d\ph\Phosphor.exe" -WorkingDirectory "$d\ph" -PassThru; Start-Sleep 5
  $ev = Start-Process p\evlog.exe -ArgumentList "res\$n-ev.txt" -PassThru; Start-Sleep 1
  $p = Start-Process "$d\game\Game.exe" -WorkingDirectory "$d\game" -ArgumentList '--path',"$d\proj",'--rendering-driver',$drv,'--verbose' -PassThru -RedirectStandardOutput "res\$n.out" -RedirectStandardError "res\$n.err"
  Start-Sleep 22; Shot "$root\res\$n.png"
  "exited: $($p.HasExited)"
  if (!$p.HasExited) { "modules: " + (((Get-Process -Id $p.Id).Modules | ? { $_.ModuleName -match 'd3d|dxgi|vulkan|opengl|phosphor' } | % { $_.ModuleName }) -join ' ') }
  $p,$ph,$ev | ? { !$_.HasExited } | % { Stop-Process -Id $_.Id -Force }; Start-Sleep 1
  "game pid $($p.Id)"; Get-Content "res\$n-ev.txt" | Select-String "FOREGROUND|poll|'Engine'" | Select -First 14 | % { $_.Line }
  if (Test-Path "$d\ph\Data\phosphor.log") { Get-Content "$d\ph\Data\phosphor.log" } else { "NO phosphor.log" }
  Get-Content "res\$n.out","res\$n.err" | Select-String 'switching|Using Device|not support' | Select -First 5 | % { $_.Line }
}
exit 0
