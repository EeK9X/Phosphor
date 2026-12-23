# Phosphor's programs take Windows' DLLs from the system folder, also when files with the same names sit next to them.
# Real Windows only: Wine doesn't read the load configuration (tools/set_load_config.py).
#   powershell -ExecutionPolicy Bypass -File system_dll_test.ps1 <folder with the unpacked zip>
param([string]$Dir = ".")
$ErrorActionPreference = "Stop"
$Dir = (Resolve-Path $Dir).Path
Add-Type @"
using System.Runtime.InteropServices;
public static class E { [DllImport("kernel32.dll")] public static extern uint SetErrorMode(uint mode); }
"@
[E]::SetErrorMode(0x8003) | Out-Null   # a program that can't start ends instead of showing a message (inherited)
$fail = 0
function Check($name, $ok) { if ($ok) { "PASS $name" } else { "FAIL $name"; $script:fail = 1 } }

New-Item -ItemType Directory -Force (Join-Path $Dir "Data") | Out-Null
$env:PHOSPHOR_CONFIG = Join-Path $Dir "Data\phosphor.ini"
$env:PHOSPHOR_TEST_NO_AUTO_CHECK = "1"
Set-Content $env:PHOSPHOR_CONFIG "[app]"
# Not DLLs at all: a program that picks one of them can't start.
$names = "dwmapi.dll", "version.dll", "dxgi.dll", "winhttp.dll", "d3d11.dll"
foreach ($n in $names) { Set-Content (Join-Path $Dir $n) "not a DLL" }

# Whether the program gets past loading its DLLs: it is still running, or ended by itself with a normal code.
function Starts($exe) {
    $p = Start-Process -PassThru -WorkingDirectory $Dir (Join-Path $Dir $exe)
    $null = $p.Handle   # keeps ExitCode readable
    if ($p.WaitForExit(6000)) { "  $exe ended with 0x{0:x8}" -f $p.ExitCode | Out-Host; return $p.ExitCode -ge 0 }
    $local = @($p.Modules | Where-Object { $names -contains $_.ModuleName -and $_.FileName -like "$Dir*" })
    Stop-Process -Id $p.Id -Force
    return $local.Count -eq 0
}

foreach ($exe in "Phosphor.exe", "phosphor_screen.exe") {
    Check "$exe starts with other files of those names next to it" (Starts $exe)
    # The same program without its load configuration must fail, or this test shows nothing.
    $b = [IO.File]::ReadAllBytes((Join-Path $Dir $exe))
    $entry = [BitConverter]::ToInt32($b, 0x3C) + 24 + 112 + 80
    for ($i = 0; $i -lt 8; $i++) { $b[$entry + $i] = 0 }
    [IO.File]::WriteAllBytes((Join-Path $Dir "control.exe"), $b)
    Check "$exe without the setting doesn't start (the test works)" (-not (Starts "control.exe"))
}
foreach ($n in $names) { Remove-Item (Join-Path $Dir $n) }
exit $fail
