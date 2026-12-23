# Games in their own HDR (0.44, Experimental) on real Windows (GitHub's windows-2025 runner): a game that sets HDR10 itself,
# as real games do, is recognized through its SetColorSpace1 call and filtered without asking. Wine refuses that color
# space, so tests/hdr_game_test.sh can't check it. PHOSPHOR_TEST_HDR_DISPLAY=1 stands in for an HDR screen.
#   powershell -ExecutionPolicy Bypass -File hdr_game_test.ps1 <folder with hdr\ : dx11game, dx12game, Experimental phosphor_dx.dll>
param([string]$Dir = ".")
$ErrorActionPreference = "Stop"
$hdr = Join-Path (Resolve-Path $Dir).Path "hdr"
$script:fail = 0
function Check($name, $ok) { if ($ok) { "PASS $name" } else { "FAIL $name"; $script:fail = 1 } }
$env:PHOSPHOR_TEST_HDR_DISPLAY = "1"
$env:PHOSPHOR_CONFIG = Join-Path $hdr "phosphor.ini"
$log = Join-Path $hdr "phosphor.log"
Set-Content $env:PHOSPHOR_CONFIG "[app]`r`ntest.filter_without_app=1`r`noled_care=0`r`n[default]`r`nsource_lines=240`r`nhdr_output=1`r`n" -NoNewline

foreach ($game in "dx11game", "dx12game") {
    "===== $game ====="
    $out = Join-Path $hdr "$game.txt"
    Remove-Item $log, $out -ErrorAction SilentlyContinue
    $gameArgs = "--format", "rgb10", "--frames", "900", "--load", "phosphor_dx.dll", "--load-at", "2", "--hdr10-at", "300", "--status-out", $out
    if ($game -eq "dx11game") { $gameArgs += "--flip" }
    $p = Start-Process (Join-Path $hdr "$game.exe") $gameArgs -WorkingDirectory $hdr -PassThru
    if (!$p.WaitForExit(120000)) { $p.Kill() }
    $text = Get-Content $out -Raw -ErrorAction SilentlyContinue
    $said = Get-Content $log -Raw -ErrorAction SilentlyContinue
    $text; $said
    Check "$game says its picture is HDR10, and Windows takes it" ($text -match "HDR10 at frame 300: hr=0x00000000")
    Check "$game is recognized and filtered without asking" (($said -match "own HDR \(HDR10\); filtered") -and ($text -match "enabled 1 .* hdr 4"))
    Check "$game keeps presenting" ($text -match "present failures 0")
}
exit $script:fail
