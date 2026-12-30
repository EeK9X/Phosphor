Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$root = (Get-Location).Path; mkdir res | Out-Null; $env:PHOSPHOR_TEST_NO_AUTO_CHECK='1'
function Shot($f) { $b=[System.Windows.Forms.Screen]::PrimaryScreen.Bounds; $i=New-Object Drawing.Bitmap $b.Width,$b.Height; $g=[Drawing.Graphics]::FromImage($i); $g.CopyFromScreen(0,0,0,0,$i.Size); $i.Save($f) }
$cases = @(
 @('9-32','x86\dx9game.exe','--seconds 14',0), @('9-64','dx9game.exe','--seconds 14',0), @('9-32-320','x86\dx9game.exe','--seconds 14 --size 320 240',0),
 @('9-32-full','x86\dx9game.exe','--seconds 25 --size 1024 768 --fullscreen',0), @('9-32-full-late','x86\dx9game.exe','--seconds 30 --size 1024 768 --fullscreen',8),
 @('9-32-late','x86\dx9game.exe','--seconds 25',8), @('9ex-32','x86\dx9game.exe','--seconds 14 --ex',0),
 @('11-32','x86\dx11game.exe','--frames 100000',0), @('11-64','dx11game.exe','--frames 100000',0), @('11-64-flip','dx11game.exe','--frames 100000 --flip',0),
 @('11-64-late','dx11game.exe','--frames 100000 --flip',8), @('12-64','dx12game.exe','--frames 100000',0))
"=== sm3check"; & p\win\sm3check.exe --save-prefix "$root\res\sm3-" 2>&1
foreach ($c in $cases) {
  $n=$c[0]; "=== $n"; $d="$root\t-$n"; mkdir "$d\Mega Man + é" | Out-Null; Copy-Item -r p\app "$d\ph"; mkdir "$d\ph\Data" -Force | Out-Null
  $exe="$d\Mega Man + é\My Game.exe"; Copy-Item "p\win\$($c[1])" $exe
  [IO.File]::WriteAllText("$d\ph\Data\install.ini","mode=portable`r`nbackup=`r`n")
  [IO.File]::WriteAllText("$d\ph\Data\phosphor.ini","[default]`r`nsource_lines=60`r`nmask=0`r`n")
  [IO.File]::WriteAllText("$d\ph\Data\games.txt","130000000000000000`t$exe`tGame`r`n")
  if ($c[3] -eq 0) { $ph = Start-Process "$d\ph\Phosphor.exe" -WorkingDirectory "$d\ph" -PassThru; Start-Sleep 5 }
  $p = Start-Process $exe -WorkingDirectory "$d\Mega Man + é" -ArgumentList $c[2] -PassThru -RedirectStandardOutput "res\$n.out"
  if ($c[3] -gt 0) { Start-Sleep $c[3]; $ph = Start-Process "$d\ph\Phosphor.exe" -WorkingDirectory "$d\ph" -PassThru }
  Start-Sleep 11; Shot "$root\res\$n.png"; "exited: $($p.HasExited)"
  if (!$p.HasExited -and $c[2] -match 'seconds') { $p.WaitForExit(20000) | Out-Null }
  $p,$ph | ? { !$_.HasExited } | % { Stop-Process -Id $_.Id -Force }; Start-Sleep 1
  Get-Content "res\$n.out" -ErrorAction SilentlyContinue | Select -Last 6
  if (Test-Path "$d\ph\Data\phosphor.log") { Get-Content "$d\ph\Data\phosphor.log" } else { "NO phosphor.log" }
}
exit 0
