# The preview from its zip on a real Windows desktop (GitHub's windows-2025 runner, Direct3D in software): it starts, every
# page fits, the filter gets into 64-bit and 32-bit Direct3D 11 and Direct3D 12 stand-in games, quitting takes it out,
# and uninstall leaves nothing. Run from the folder that prepare.sh makes.
param([string]$Dir = ".")
$ErrorActionPreference = "Stop"
$Dir = (Resolve-Path $Dir).Path
Set-Location $Dir
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
$env:APPKIT_TEST_NO_AUTO_CHECK = "1"
$app = "$Dir\a folder with spaces & more\Phosphor"
$data = "$app\Data"
$script:failed = 0
function Check([string]$name, [bool]$ok) {
    if ($ok) { Write-Host "PASS $name" } else { Write-Host "FAIL $name"; $script:failed = 1 }
}
function Ui { & "$Dir\ui.exe" @args | Out-Host; return $LASTEXITCODE -eq 0 }
function Shot([string]$name) {
    $b = [System.Windows.Forms.SystemInformation]::VirtualScreen
    $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    try { $g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size); $bmp.Save("$Dir\$name.png") } catch { Write-Host "no picture: $_" }
    $g.Dispose(); $bmp.Dispose()
}
function Log { if (Test-Path "$data\phosphor.log") { Get-Content "$data\phosphor.log" -Raw } else { "" } }

Expand-Archive (Get-Item "$Dir\Phosphor-Rust-*-portable.zip").FullName $app
$files = (Get-ChildItem $app).Name
New-Item -ItemType Directory $data | Out-Null
"[app]`r`nvideos=1`r`n" | Set-Content "$data\phosphor.ini" -Encoding ascii -NoNewline
# The preview's own mark: settings without it are another program's.
"Settings and data of Phosphor-Rust. Uninstall in the app removes them.`r`n" | Set-Content "$data\about this folder.txt" -Encoding ascii -NoNewline

# Files with the names of Windows' own, as could lie in a Downloads folder. Loading one of them would stop the start.
$planted = "version.dll", "winhttp.dll", "dwmapi.dll", "dxgi.dll", "d3d11.dll"
foreach ($name in $planted) { "not a program" | Set-Content "$app\$name" }

$clock = [Diagnostics.Stopwatch]::StartNew()
$p = Start-Process "$app\Phosphor-Rust.exe" -WorkingDirectory $app -PassThru
Check "the window opens" (Ui wait)
Write-Host "  after $($clock.ElapsedMilliseconds) ms"
Check "nothing to complain about" (Ui own=9:0)
foreach ($tab in 10..14) {
    Check "tab $tab fits" (Ui "press=$tab" sleep=400 is=0:0 is=1:0 is=9:0)
    Shot "tab-$tab"
}
Check "back to the games" (Ui press=10)
Start-Sleep 3
$cpu = (Get-Process -Id $p.Id).TotalProcessorTime.TotalMilliseconds
Start-Sleep 10
$q = Get-Process -Id $p.Id
Write-Host "  at rest: $([int]($q.TotalProcessorTime.TotalMilliseconds - $cpu)) ms of processor time in 10 s, $([int]($q.PrivateMemorySize64 / 1MB)) MB of its own memory"

foreach ($game in @(@("dx11game.exe", "Direct3D 11 swap chain"), @("dx12game.exe", "Direct3D 12 swap chain"), @("x86\dx11game.exe", "Direct3D 11 swap chain"))) {
    $name = $game[0]
    Remove-Item "$data\phosphor.log" -ErrorAction SilentlyContinue
    New-Item -ItemType Directory "$Dir\games\$name" -Force | Out-Null
    $exe = "$Dir\games\$name\" + ($name -replace '[\\.]', '-') + ".exe"
    Copy-Item "$Dir\$name" $exe
    $g = Start-Process $exe -ArgumentList "--frames 1000000" -PassThru
    Start-Sleep 5
    Check "${name}: found" (Ui own=5:1)
    # The switch, and what the filter in the game says back.
    Check "${name}: switched on, it reports" (Ui press=10 press=20 own=11:1)
    Start-Sleep 3
    $text = Log
    Check "${name}: draws ($($game[1]))" ($text -match [regex]::Escape($game[1]) -and $text -notmatch "failed|panic")
    Write-Host $text
    Shot ("game-" + ($name -replace '[\\.]', '-'))
    if ($name -eq "dx11game.exe") {
        Check "after quitting: the app ends" (Ui cmd=2 gone)
        Start-Sleep 2
        Check "and the filter goes off" ((Log) -match "Filter off: Phosphor was closed")
        $p = Start-Process "$app\Phosphor-Rust.exe" -WorkingDirectory $app -PassThru
        Check "open again: it is back" (Ui wait own=11:1)
    }
    Check "${name}: still runs" (-not $g.HasExited)
    Stop-Process -Id $g.Id -Force
    Check "${name}: its end is seen" (Ui own=5:0)
}

Check "no planted file was used" (-not (Get-Process Phosphor-Rust | ForEach-Object { $_.Modules } | Where-Object { $_.ModuleName -in $planted -and $_.FileName -like "$app*" }))
foreach ($name in $planted) { Remove-Item "$app\$name" }
"mine" | Set-Content "$app\holiday.txt"
Check "uninstall" (Ui press=13 press=434 dialog=101 dialog=2 gone)
Start-Sleep 8
$left = (Get-ChildItem $app -Recurse -File).FullName
Check "only someone else's file is left ($left)" ("$left" -eq "$app\holiday.txt")
$run = Get-ItemProperty "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -ErrorAction SilentlyContinue
Check "nothing starts with Windows" (-not ("$run" -match "Phosphor"))
$crash = Get-WinEvent -FilterHashtable @{ LogName = "Application"; ProviderName = "Application Error"; StartTime = (Get-Date).AddMinutes(-15) } -ErrorAction SilentlyContinue |
    Where-Object { $_.Message -match "hosphor|dx1" }
Check "no crash in Windows' log" (-not $crash)
if ($crash) { $crash | ForEach-Object { Write-Host $_.Message } }
exit $script:failed
