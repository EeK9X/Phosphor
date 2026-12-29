Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$root = (Get-Location).Path; mkdir res | Out-Null
function Shot($f) { $b=[System.Windows.Forms.Screen]::PrimaryScreen.Bounds; $i=New-Object Drawing.Bitmap $b.Width,$b.Height; $g=[Drawing.Graphics]::FromImage($i); $g.CopyFromScreen(0,0,0,0,$i.Size); $i.Save($f)
  $x=[int]($b.Width*0.5); $o=''; for($y=200;$y -lt 224;$y++){ $o += $i.GetPixel($x,$y).G.ToString()+' ' }; $o }
$core = "$env:WINDIR\System32\D3D12Core.dll"; (Get-Item $core).VersionInfo.FileVersion
$h=[Runtime.InteropServices.NativeLibrary]::Load($core); $a=[IntPtr]::Zero
$inbox=0; if([Runtime.InteropServices.NativeLibrary]::TryGetExport($h,'D3D12SDKVersion',[ref]$a)){ $inbox=[Runtime.InteropServices.Marshal]::ReadInt32($a) }; "inbox SDK version $inbox"
foreach ($v in '4.6','4.8') {
  curl.exe -sfL -o "g$v.zip" "https://godot-releases.nbg1.your-objectstorage.com/$v-stable/Godot_v$v-stable_win64.exe.zip"
  Expand-Archive "g$v.zip" "g$v"
  foreach ($mode in 'plain','core') {
    $n="$v-$mode"; "=== $n"
    $d="$root\t-$n"; mkdir $d,"$d\ph\Data" | Out-Null
    Copy-Item (Get-ChildItem "g$v\*win64.exe").FullName "$d\Game.exe"; Copy-Item -r p\tmp-godot\proj "$d\proj"
    Copy-Item p\phosphor_dx.dll,p\inject.exe "$d\ph"
    "[default]`nsource_lines = 60`nmask = 0`n[app]`ntest.filter_without_app = 1`n" | Set-Content "$d\ph\Data\phosphor.ini"
    if ($mode -eq 'core') { mkdir "$d\x86_64" | Out-Null; Copy-Item $core "$d\x86_64"; Copy-Item $core $d; "`n[rendering]`nrendering_device/d3d12/agility_sdk_version=$inbox`n" | Add-Content "$d\proj\project.godot" }
    $p = Start-Process "$d\Game.exe" -WorkingDirectory $d -ArgumentList '--path',"$d\proj",'--rendering-driver','d3d12','--verbose' -PassThru -RedirectStandardOutput "res\$n.out" -RedirectStandardError "res\$n.err"
    Start-Sleep 20; "before: " + (Shot "$root\res\$n-before.png")
    $p.Refresh(); "exited: $($p.HasExited)"
    $j = Start-Process "$d\ph\inject.exe" -ArgumentList $p.Id,"$d\ph\phosphor_dx.dll" -PassThru -Wait; "inject $($j.ExitCode)"
    Start-Sleep 8; "after: " + (Shot "$root\res\$n-after.png")
    if (!$p.HasExited) { (Get-Process -Id $p.Id).Modules | ? { $_.ModuleName -match 'd3d|dxgi|vulkan|opengl' } | % { "$($_.FileName) $($_.FileVersionInfo.FileVersion)" }; Stop-Process -Id $p.Id -Force }
    Get-Content "$d\ph\Data\phosphor.log"
    Get-Content "res\$n.out","res\$n.err" | Select-String 'D3D12|Vulkan|ERROR|OpenGL|Agility' | Select -First 12 | % { $_.Line }
  }
}
exit 0
