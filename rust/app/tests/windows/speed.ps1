# How fast the preview starts and what it uses, next to the released Phosphor, on this Windows computer. Only prints numbers.
param([string]$Dir = ".")
$ErrorActionPreference = "Stop"
$Dir = (Resolve-Path $Dir).Path
$env:APPKIT_TEST_NO_AUTO_CHECK = "1"
[Net.ServicePointManager]::SecurityProtocol = "Tls12"
$latest = Invoke-RestMethod "https://raw.githubusercontent.com/EeK9X/Phosphor/builds/latest.json"
$zip = "$Dir\released.zip"
Invoke-WebRequest "https://raw.githubusercontent.com/EeK9X/Phosphor/builds/$($latest.zip)" -OutFile $zip -UseBasicParsing
if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $latest.sha256) { throw "the released zip has another checksum" }
$new = "$Dir\speed\new"; $old = "$Dir\speed\old"
Expand-Archive (Get-Item "$Dir\Phosphor-Rust-*-portable.zip").FullName $new
Expand-Archive $zip $old
$ini = "[app]`r`nvideos=1`r`ncheck_updates=0`r`n"
foreach ($d in $new, $old) {
    New-Item -ItemType Directory "$d\Data" -Force | Out-Null
    $ini | Set-Content "$d\Data\phosphor.ini" -Encoding ascii -NoNewline
}
"Settings and data of Phosphor-Rust. Uninstall in the app removes them.`r`n" | Set-Content "$new\Data\about this folder.txt" -Encoding ascii -NoNewline
"mode=portable`r`nbackup=`r`n" | Set-Content "$old\Data\install.ini" -Encoding ascii -NoNewline
foreach ($round in 1, 2) {
    Write-Host -NoNewline "$($latest.version): "; & "$Dir\speed.exe" "$old\Phosphor.exe" PhosphorMainWindow 11
    Write-Host -NoNewline "Rust preview: "; & "$Dir\speed.exe" "$new\Phosphor-Rust.exe" Phosphor-Rust.Main 11
}
foreach ($d in $old, $new) {
    Get-ChildItem $d -File | Where-Object { $_.Extension -in ".exe", ".dll" } | ForEach-Object { Write-Host ("  {0,-26} {1,6:N0} KB" -f $_.Name, ($_.Length / 1KB)) }
}
exit 0
