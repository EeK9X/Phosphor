Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$root = (Get-Location).Path; mkdir res | Out-Null
function Shot($f) { $b=[System.Windows.Forms.Screen]::PrimaryScreen.Bounds; $i=New-Object Drawing.Bitmap $b.Width,$b.Height; $g=[Drawing.Graphics]::FromImage($i); $g.CopyFromScreen(0,0,0,0,$i.Size); $i.Save($f)
  $o=''; for($y=200;$y -lt 224;$y++){ $o += $i.GetPixel(40,$y).G.ToString()+' ' }; $o }
curl.exe -sfL -o sdk.zip "https://api.nuget.org/v3-flatcontainer/microsoft.direct3d.d3d12/1.618.5/microsoft.direct3d.d3d12.1.618.5.nupkg"
Expand-Archive sdk.zip sdk; $core = "$root\sdk\build\native\bin\x64\D3D12Core.dll"
"signature: $((Get-AuthenticodeSignature $core).Status) $((Get-AuthenticodeSignature $core).SignerCertificate.Subject)"; (Get-Item $core).VersionInfo.FileVersion
foreach ($v in '4.6','4.8') {
  curl.exe -sfL -o "g$v.zip" "https://godot-releases.nbg1.your-objectstorage.com/$v-stable/Godot_v$v-stable_win64.exe.zip"; Expand-Archive "g$v.zip" "g$v"
  foreach ($dll in 'old_dx.dll','phosphor_dx.dll') {
    $n="$v-$dll"; "=== $n"; $d="$root\t-$n"; mkdir "$d\ph\Data","$d\x86_64" | Out-Null
    Copy-Item (Get-ChildItem "g$v\*win64.exe").FullName "$d\Game.exe"; Copy-Item -r p\tmp-godot\proj "$d\proj"; Copy-Item $core $d; Copy-Item $core "$d\x86_64"
    "`n[rendering]`nrendering_device/d3d12/agility_sdk_version=618`n" | Add-Content "$d\proj\project.godot"
    Copy-Item p\inject.exe "$d\ph"; Copy-Item "p\$dll" "$d\ph\phosphor_dx.dll"
    "[default]`nsource_lines = 60`nmask = 0`n[app]`ntest.filter_without_app = 1`n" | Set-Content "$d\ph\Data\phosphor.ini"
    $p = Start-Process "$d\Game.exe" -WorkingDirectory $d -ArgumentList '--path',"$d\proj",'--rendering-driver','d3d12','--verbose' -PassThru -RedirectStandardOutput "res\$n.out" -RedirectStandardError "res\$n.err"
    Start-Sleep 18; "before: " + (Shot "$root\res\$n-before.png")
    $j = Start-Process "$d\ph\inject.exe" -ArgumentList $p.Id,"$d\ph\phosphor_dx.dll" -PassThru -Wait; "inject $($j.ExitCode)"
    Start-Sleep 12; "after: " + (Shot "$root\res\$n-after.png"); "exited: $($p.HasExited)"
    if (!$p.HasExited) { (Get-Process -Id $p.Id).Modules | ? { $_.ModuleName -match 'd3d12' } | % { "$($_.FileName) $($_.FileVersionInfo.FileVersion)" }; Stop-Process -Id $p.Id -Force; Start-Sleep 1 }
    Get-Content "$d\ph\Data\phosphor.log"
    Get-Content "res\$n.out","res\$n.err" | Select-String 'Using Device|ERROR|Agility' | Select -First 5 | % { $_.Line }
  }
}
exit 0
