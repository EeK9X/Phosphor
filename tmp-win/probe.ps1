Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$root = (Get-Location).Path; mkdir res | Out-Null; $env:PHOSPHOR_TEST_NO_AUTO_CHECK='1'
function Shot($f) { $b=[System.Windows.Forms.Screen]::PrimaryScreen.Bounds; $i=New-Object Drawing.Bitmap $b.Width,$b.Height; $g=[Drawing.Graphics]::FromImage($i); $g.CopyFromScreen(0,0,0,0,$i.Size); $i.Save($f) }
mkdir w\games\x86 | Out-Null; Copy-Item -r p\app w\app; Copy-Item p\win\dx9game.exe w\games; Copy-Item p\win\x86\dx9game.exe w\games\x86; Copy-Item p\win\sm3check.exe w; Copy-Item p\games_test.ps1 w
powershell -ExecutionPolicy Bypass -File w\games_test.ps1 w; "games_test exit $LASTEXITCODE"
Invoke-WebRequest https://reshade.me/downloads/ReShade_Setup_6.9.1.exe -OutFile rs.zip
if ((Get-FileHash rs.zip).Hash -ne '383354D97BAB8378BCC132E2E214010F7220F45021903108754BC4DAC01B8ECA') { "wrong ReShade file"; exit 1 }
7z x -y rs.zip -ors | Out-Null; Get-ChildItem rs
$cases = @(
 @('rs9-32','x86\dx9game.exe','--seconds 16',0,'ReShade32.dll','d3d9.dll'), @('rs9-64','dx9game.exe','--seconds 16',0,'ReShade64.dll','d3d9.dll'), @('rs9-late','x86\dx9game.exe','--seconds 25',8,'ReShade32.dll','d3d9.dll'),
 @('rs11-64','dx11game.exe','--frames 100000 --flip',0,'ReShade64.dll','dxgi.dll'), @('rs11-64-late','dx11game.exe','--frames 100000',8,'ReShade64.dll','dxgi.dll'), @('rs11-d3d11','dx11game.exe','--frames 100000',0,'ReShade64.dll','d3d11.dll'),
 @('rs11-32','x86\dx11game.exe','--frames 100000',0,'ReShade32.dll','dxgi.dll'), @('rs12-64','dx12game.exe','--frames 100000',0,'ReShade64.dll','dxgi.dll'), @('rs12-late','dx12game.exe','--frames 100000',8,'ReShade64.dll','dxgi.dll'))
foreach ($c in $cases) {
  $n=$c[0]; "=== $n"; $d="$root\t-$n"; mkdir "$d\Mega Man + é" | Out-Null; Copy-Item -r p\app "$d\ph"; mkdir "$d\ph\Data" -Force | Out-Null
  $exe="$d\Mega Man + é\My Game.exe"; Copy-Item "p\win\$($c[1])" $exe; Copy-Item "rs\$($c[4])" "$d\Mega Man + é\$($c[5])"
  [IO.File]::WriteAllText("$d\ph\Data\install.ini","mode=portable`r`nbackup=`r`n")
  [IO.File]::WriteAllText("$d\ph\Data\phosphor.ini","[default]`r`nsource_lines=60`r`nmask=0`r`n")
  [IO.File]::WriteAllText("$d\ph\Data\games.txt","130000000000000000`t$exe`tGame`r`n")
  if ($c[3] -eq 0) { $ph = Start-Process "$d\ph\Phosphor.exe" -WorkingDirectory "$d\ph" -PassThru; Start-Sleep 5 }
  $p = Start-Process $exe -WorkingDirectory "$d\Mega Man + é" -ArgumentList $c[2] -PassThru -RedirectStandardOutput "res\$n.out"
  if ($c[3] -gt 0) { Start-Sleep $c[3]; $ph = Start-Process "$d\ph\Phosphor.exe" -WorkingDirectory "$d\ph" -PassThru }
  Start-Sleep 11; Shot "$root\res\$n.png"; "exited: $($p.HasExited)"
  if (!$p.HasExited -and $c[2] -match 'seconds') { $p.WaitForExit(20000) | Out-Null }
  $p,$ph | ? { !$_.HasExited } | % { Stop-Process -Id $_.Id -Force }; Start-Sleep 1
  Get-Content "$d\Mega Man + é\ReShade.log" -ErrorAction SilentlyContinue | Select-String "Initializing|Recreated|Failed|ERROR|WARN" | Select -First 8
  Get-Content "res\$n.out" -ErrorAction SilentlyContinue | Select -Last 6
  if (Test-Path "$d\ph\Data\phosphor.log") { Get-Content "$d\ph\Data\phosphor.log" } else { "NO phosphor.log" }
}
exit 0
