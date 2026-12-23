# Phosphor's programs take Windows' DLLs from the system folder, also when files with the same names sit next to them.
# The same as tests/system_dll_test.sh, on real Windows.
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
$names = "dwmapi.dll", "version.dll", "dxgi.dll", "winhttp.dll", "bcrypt.dll", "d3d11.dll"
foreach ($n in $names) { Set-Content (Join-Path $Dir $n) "not a DLL" }

# Whether the program starts and every module with one of the names comes from the system folder (`$used` lists them). Not Start-Process: it goes through the shell, which resets the error mode, and then Windows' message
# keeps a program that can't start in the process list (and stays on the screen).
function Starts($exe) {
    $info = New-Object Diagnostics.ProcessStartInfo (Join-Path $Dir $exe)
    $info.UseShellExecute = $false
    $info.WorkingDirectory = $Dir
    $p = [Diagnostics.Process]::Start($info)
    for ($i = 0; $i -lt 30 -and -not $p.HasExited; $i++) {
        try { $p.Refresh(); $used = @($p.Modules | Where-Object { $names -contains $_.ModuleName } | ForEach-Object { $_.FileName }) } catch { $used = @() }
        if ($used.Count -gt 0) { break }
        Start-Sleep -Milliseconds 200
    }
    Start-Sleep 1   # long enough to end by itself if a DLL is refused
    if ($p.HasExited) {
        "  $exe ended with 0x{0:x8}" -f $p.ExitCode | Out-Host
        if ($p.ExitCode -ne 0) { return $false }
    } else { $p.Kill(); $p.WaitForExit() }
    "  $exe ran with: $($used -join ', ')" | Out-Host
    $script:used = $used
    return @($used | Where-Object { $_ -notlike "$env:SystemRoot\System32\*" }).Count -eq 0
}

# control.exe is linked to dxgi.dll the usual way: it must fail, or this test shows nothing.
Check "a program linked the usual way doesn't start (the test works)" (-not (Starts "control.exe"))
foreach ($exe in "Phosphor.exe", "phosphor_screen.exe") {
    Check "$exe starts and uses Windows' own DLLs" (Starts $exe)
    if ($exe -eq "Phosphor.exe") { Check "Phosphor.exe has loaded at least one of them" ($used.Count -gt 0) }
}
foreach ($n in $names) { Remove-Item (Join-Path $Dir $n) }
exit $fail
