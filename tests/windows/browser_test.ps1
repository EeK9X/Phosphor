# Screen-copy filter (0.36) with a real video in a real browser on GitHub's windows-2022 runner: Microsoft Edge, then
# Mozilla Firefox, each in full screen (kiosk) playing tests/windows/video.html (a VP9 test video, no copy protection).
# Checks, for EeK's real-PC problems with 0.22 to 0.30 (the filter only updated while the mouse moved, and the
# picture shook left and right):
#   - the filter starts for the listed browser and its overlay shows
#   - with the mouse still, the filter keeps drawing new frames and the browser keeps playing the video under the
#     overlay (the page stays visible: the overlay doesn't make the browser think it's covered)
#   - the filtered picture holds still: the video's white frame is at the same place in every saved picture
#   - the picture gets scanlines, and changes with the video
#   - clicks go through the overlay to the page
#   - a black picture (the stand-in for copy-protected video) makes the filter step aside, and it comes back after
#   - a still page draws no new frames (the filter never copies itself)
#   - another window in front hides the overlay; closing the browser hides it too
# Run from a folder holding phosphor_screen.exe, video.html and video.webm:
#   powershell -ExecutionPolicy Bypass -File browser_test.ps1 <folder>
param([string]$Dir = ".")
$ErrorActionPreference = "Stop"
$Dir = (Resolve-Path $Dir).Path
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName Microsoft.VisualBasic
Add-Type -AssemblyName System.Windows.Forms
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class U {
    [DllImport("user32.dll")] public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr w);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    public static void CtrlF10() {   // Phosphor's "filter on/off" shortcut
        keybd_event(0x11, 0, 0, UIntPtr.Zero); keybd_event(0x79, 0, 0, UIntPtr.Zero);
        System.Threading.Thread.Sleep(700);   // the runner draws with the CPU: one filter loop takes up to 0.3 s there
        keybd_event(0x79, 0, 2, UIntPtr.Zero); keybd_event(0x11, 0, 2, UIntPtr.Zero);
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr w, System.Text.StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr w, out uint pid);
    public static string Front() {
        IntPtr w = GetForegroundWindow(); var s = new System.Text.StringBuilder(128); GetClassName(w, s, 128);
        uint pid; GetWindowThreadProcessId(w, out pid);
        return s.ToString() + " (process " + pid + ")";
    }
    // Visible top-level windows and their child windows, with class, size and extended style (to see where a browser
    // draws).
    public delegate bool EnumProc(IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, EnumProc f, IntPtr l);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr w, out RECT r);
    [DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr w, int i);
    static string Describe(IntPtr w, string indent) {
        var s = new System.Text.StringBuilder(128); GetClassName(w, s, 128); RECT r; GetWindowRect(w, out r);
        uint pid; GetWindowThreadProcessId(w, out pid);
        return indent + s + " " + (r.R - r.L) + "x" + (r.B - r.T) + " at " + r.L + "," + r.T + " visible " + IsWindowVisible(w) +
            " exstyle 0x" + GetWindowLong(w, -20).ToString("x") + " process " + pid + (w == GetForegroundWindow() ? " (front)" : "");
    }
    public static string Windows() {
        var o = new System.Text.StringBuilder();
        EnumWindows((w, l) => {
            if (!IsWindowVisible(w)) return true;
            o.AppendLine(Describe(w, ""));
            EnumChildWindows(w, (c, l2) => { o.AppendLine(Describe(c, "    ")); return true; }, IntPtr.Zero);
            return true;
        }, IntPtr.Zero);
        return o.ToString();
    }
}
"@
[U]::SetProcessDPIAware() | Out-Null
$script:fail = 0
function Check($name, $ok) { if ($ok) { "PASS $name" } else { "FAIL $name"; $script:fail = 1 } }

# Brightness change from one row to the next down the middle of a picture: scanlines make it large.
function RowStep([System.Drawing.Bitmap]$b) {
    $x = [int]($b.Width / 2); $y0 = [int]($b.Height / 2) - 100; $sum = 0.0; $prev = -1
    for ($y = $y0; $y -lt $y0 + 200; $y++) {
        $c = $b.GetPixel($x, $y); $v = ($c.R + $c.G + $c.B) / 3.0
        if ($prev -ge 0) { $sum += [Math]::Abs($v - $prev) }
        $prev = $v
    }
    return $sum / 199
}
# The video's white frame: first column from the left on the middle row brighter than 100.
function LeftEdge([System.Drawing.Bitmap]$b) {
    $y = [int]($b.Height / 2)
    for ($x = 0; $x -lt $b.Width; $x++) { $c = $b.GetPixel($x, $y); if (($c.R + $c.G + $c.B) / 3 -gt 100) { return $x } }
    return -1
}
# A screenshot of what is under the overlay (screenshots leave the overlay out).
function Shot([string]$file) {
    $bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $shot = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height
    $g = [System.Drawing.Graphics]::FromImage($shot)
    $g.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
    $g.Dispose()
    $shot.Save((Join-Path $Dir $file), [System.Drawing.Imaging.ImageFormat]::Png)
    $shot.Dispose()
}
# Sum of a grid of pixels inside the video: changes when the video moves.
function Signature([System.Drawing.Bitmap]$b) {
    $s = 0
    for ($y = [int]($b.Height * 0.3); $y -lt $b.Height * 0.7; $y += 7) {
        for ($x = [int]($b.Width * 0.35); $x -lt $b.Width * 0.65; $x += 7) { $c = $b.GetPixel($x, $y); $s += $c.R * 3 + $c.G * 5 + $c.B * 7 }
    }
    return $s
}

$overlayClass = "PhosphorScreenOverlay"
function OverlayVisible() {
    $o = [U]::FindWindow($overlayClass, [NullString]::Value)   # [NullString]: $null would become "" here
    return ($o -ne [IntPtr]::Zero) -and [U]::IsWindowVisible($o)
}

# $quick: only the start and the five seconds with the mouse still, reported without checks (the Edge variants).
# $startOn 0: the filter starts off (no overlay; the copy still counts the window's new pictures).
function Run-Browser([string]$name, [string]$exe, [string[]]$browserArgs, [string]$procName, [switch]$quick, [int]$startOn = 1) {
    "===== $name ====="
    if (-not (Test-Path $exe)) { Check "$name is installed on the runner" $false; return }
    $work = Join-Path $Dir $name
    $data = Join-Path $work "Data"
    New-Item -ItemType Directory -Force $data | Out-Null
    # The shared video look as it comes (Trinitron TV, 480 lines, Auto shape), no OLED pixel shift.
    Set-Content -Path (Join-Path $data "phosphor.ini") -Value "[video]`r`nenabled_at_start = $startOn`r`n[app]`r`nvideos = 1`r`nexp.screen_filter = 1`r`ntest.filter_without_app = 1`r`noled_care = 0`r`n" -NoNewline
    $leaf = Split-Path -Leaf $exe
    Set-Content -Path (Join-Path $data "screen_apps.txt") -Value "# apps`r`n133000000000000000`t$exe`t$name`r`n" -NoNewline
    $env:PHOSPHOR_CONFIG = Join-Path $data "phosphor.ini"
    $env:PHOSPHOR_SCREEN_DUMP = Join-Path $work "pic-%d.bmp"
    $env:PHOSPHOR_SCREEN_DUMP_EVERY = "2"   # GitHub's runner has no GPU: the filter draws a few frames a second there
    $env:PHOSPHOR_SCREEN_STATS = Join-Path $work "stats.txt"
    $log = Join-Path $data "phosphor.log"

    $screen = Start-Process -PassThru (Join-Path $Dir "phosphor_screen.exe")
    Start-Sleep 1
    [U]::SetCursorPos(0, 0) | Out-Null
    $browser = Start-Process -PassThru $exe -ArgumentList $browserArgs

    # The page's own report, from its window title.
    function Page() {
        $p = Get-Process -Name $procName -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowTitle -match "frames=" } | Select-Object -First 1
        if (-not $p) { return $null }
        $t = $p.MainWindowTitle
        if ($t -match "frames=(\d+) clicks=(\d+) vis=(\w+) hidden=(\d+) t=([\d.]+)") {
            return @{ frames = [int]$Matches[1]; clicks = [int]$Matches[2]; vis = $Matches[3]; hidden = [int]$Matches[4]; t = [double]$Matches[5] }
        }
        return $null
    }
    function WaitPage([double]$t, [int]$limit) {
        for ($i = 0; $i -lt $limit * 4; $i++) { $pg = Page; if ($pg -and $pg.t -ge $t) { return $pg }; Start-Sleep -Milliseconds 250 }
        return Page
    }
    function Drawn() {
        $s = Get-Content -ErrorAction SilentlyContinue $env:PHOSPHOR_SCREEN_STATS | Out-String
        if ($s -match "drawn=(\d+) copied=(\d+) aside=(\d) looks=(\d+)") {
            return @{ drawn = [int]$Matches[1]; copied = [int]$Matches[2]; aside = [int]$Matches[3]; looks = [int]$Matches[4] }
        }
        return @{ drawn = -1; copied = -1; aside = -1; looks = -1 }
    }

    $pg = WaitPage 8 60
    "page at start: $(if ($pg) { "frames $($pg.frames), t $($pg.t)" } else { 'no title' })"
    # Pictures from here on only (the first ones can show the browser's start-up screen).
    Remove-Item -ErrorAction SilentlyContinue (Join-Path $work "pic-*.bmp")
    Check "$name plays the video (the page reports frames)" ($pg -and $pg.frames -gt 0)
    $logText = Get-Content -ErrorAction SilentlyContinue $log | Out-String
    "in front: $([U]::Front()); $name process $($browser.Id)"
    Shot "${name}-under-overlay.png"
    Check "$name in full screen: the filter starts with a window copy" ($logText -match "Screen copy started: \d+x\d+, window copy \(")
    Check "$name in full screen: the overlay shows" (OverlayVisible)

    # Five seconds with the mouse still.
    # The runner draws with the CPU (no GPU), where one filtered frame takes about 0.25 s; a real GPU takes about 1 ms.
    # 0.22 to 0.30 drew nothing new here until the mouse moved.
    $d1 = Drawn; $p1 = Page
    Start-Sleep 5
    $d2 = Drawn; $p2 = Page
    "5 s, mouse still: filter drew $($d2.drawn - $d1.drawn) frames (copied $($d2.copied - $d1.copied), looked $($d2.looks - $d1.looks) times); page drew $($p2.frames - $p1.frames) video frames; visibility $($p2.vis), hidden $($p2.hidden)"
    if ($quick) {
        "windows on the screen:"; [U]::Windows()
        Get-Process -Name $procName -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
        Stop-Process -Id $screen.Id -Force -ErrorAction SilentlyContinue
        Start-Sleep 2
        "log:"; Get-Content -ErrorAction SilentlyContinue $log | Select-String "Screen copy" | Out-String
        return
    }
    Check "${name}, mouse still: the filter keeps drawing new frames (8 or more in 5 s)" (($d2.drawn - $d1.drawn) -ge 8)
    Check "${name}, mouse still: the video keeps playing under the overlay (60 or more frames in 5 s)" (($p2.frames - $p1.frames) -ge 60)
    Check "${name}: the page stays visible under the overlay" ($p2.vis -eq "visible" -and $p2.hidden -eq 0)

    # Pictures saved every 30 drawn frames: the video's frame holds still, the video inside moves, scanlines.
    $pics = @(Get-ChildItem -ErrorAction SilentlyContinue (Join-Path $work "pic-*.bmp") | Sort-Object { [int]($_.BaseName -replace '\D', '') })
    $edges = @(); $sigs = @(); $step = 0
    foreach ($f in $pics) {
        $b = New-Object System.Drawing.Bitmap $f.FullName
        $edges += LeftEdge $b; $sigs += Signature $b
        if ($f -eq $pics[0]) { $step = RowStep $b; $b.Save((Join-Path $Dir "${name}-filtered.png"), [System.Drawing.Imaging.ImageFormat]::Png) }
        $b.Dispose()
    }
    "pictures: $($pics.Count), left edges: $($edges -join ' '), row-to-row change: $step"
    $spread = if ($edges.Count) { ($edges | Measure-Object -Maximum).Maximum - ($edges | Measure-Object -Minimum).Minimum } else { 99 }
    Check "${name}: the filter saved pictures over time (6 or more)" ($pics.Count -ge 6)
    Check "${name}: the picture holds still (the video's frame moves 1 pixel at most)" ($edges.Count -ge 6 -and ($edges -notcontains -1) -and $spread -le 1)
    Check "${name}: the filtered picture follows the video" (($sigs | Select-Object -Unique).Count -ge [Math]::Min(4, $sigs.Count))
    Check "${name}: the copy gets scanlines" ($step -gt 4)

    # Ctrl+F10: the filter goes off (the overlay hides, the copy goes on) and comes back on with the newest picture.
    [U]::CtrlF10(); Start-Sleep 2
    $offHidden = -not (OverlayVisible); $o1 = Drawn
    Start-Sleep 2
    $o2 = Drawn
    [U]::CtrlF10(); Start-Sleep 2
    $o3 = Drawn
    "Ctrl+F10 off: overlay hidden $offHidden, copied $($o2.copied - $o1.copied) and drew $($o2.drawn - $o1.drawn) in 2 s; on again: overlay visible $(OverlayVisible), drew $($o3.drawn - $o2.drawn)"
    Check "${name}, Ctrl+F10: the filter goes off and the overlay hides" ($offHidden -and ($o2.drawn - $o1.drawn) -eq 0)
    Check "${name}, Ctrl+F10 again: the filter is back with new pictures" ((OverlayVisible) -and ($o3.drawn - $o2.drawn) -ge 1)

    # Clicks go through the overlay to the page.
    "before the click, in front: $([U]::Front())"
    Shot "${name}-before-click.png"
    $bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    [U]::SetCursorPos([int]($bounds.Width / 2), [int]($bounds.Height / 2)) | Out-Null
    [U]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 50; [U]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep 1
    [U]::SetCursorPos(0, 0) | Out-Null
    $pg = Page
    Check "${name}: clicks go through the overlay to the page" ($pg -and $pg.clicks -ge 1)

    # Black from 30 to 36 s (copy-protected stand-in): the filter steps aside, then comes back.
    $null = WaitPage 34 40
    $aside = Drawn
    $hidden = -not (OverlayVisible)
    "black picture: aside $($aside.aside), overlay hidden $hidden"
    Check "${name}, black picture: the filter steps aside and the overlay hides" ($aside.aside -eq 1 -and $hidden)
    $null = WaitPage 40 20
    "after the black: aside $((Drawn).aside), overlay visible $(OverlayVisible)"
    Check "${name}, picture back: the filter is on it again" ((Drawn).aside -eq 0 -and (OverlayVisible))

    # A still page (paused at 44 s): no new frames, so the filter never feeds on its own picture.
    $null = WaitPage 46 20
    $s1 = Drawn
    Start-Sleep 4
    $s2 = Drawn
    "still page, 4 s: filter drew $($s2.drawn - $s1.drawn) frames"
    Check "${name}, still page: the filter draws (almost) nothing new" (($s2.drawn - $s1.drawn) -le 3)

    # Another window in front: the overlay goes; back to the browser: it comes back.
    $np = Start-Process -PassThru notepad.exe
    Start-Sleep 2
    Check "${name}, another window in front: the overlay hides" (-not (OverlayVisible))
    Stop-Process -Id $np.Id -Force -ErrorAction SilentlyContinue
    Start-Sleep 1
    $front = Get-Process -Name $procName -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowTitle -match "frames=" } | Select-Object -First 1
    if ($front) { try { [Microsoft.VisualBasic.Interaction]::AppActivate($front.Id) } catch { "AppActivate: $_" } } else { "no $name window with the page's title" }
    Start-Sleep 2
    "back to $name : overlay visible $(OverlayVisible)"

    # The browser closes: the overlay goes.
    Get-Process -Name $procName -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep 3
    Check "$name closed: the overlay goes away" (-not (OverlayVisible))
    Stop-Process -Id $screen.Id -Force -ErrorAction SilentlyContinue
    Start-Sleep 1
    "log:"
    Get-Content -ErrorAction SilentlyContinue $log | Out-String
}

$url = "file:///" + ((Join-Path $Dir "video.html") -replace '\\', '/')
$edge = "${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe"
if (-not (Test-Path $edge)) { $edge = "$env:ProgramFiles\Microsoft\Edge\Application\msedge.exe" }
function EdgeArgs([string]$dirName) {
    return @("--kiosk", $url, "--edge-kiosk-type=fullscreen", "--no-first-run", "--no-default-browser-check",
        "--autoplay-policy=no-user-gesture-required", "--user-data-dir=`"$(Join-Path $Dir $dirName)`"")
}
# Edge variants (not checks; the numbers say what makes Edge's window copy stop): the filter off (no overlay, the
# copy still counts frames), Edge's own full screen instead of kiosk, no GPU process, no DirectComposition, and no
# occlusion check.
if ($env:PHOSPHOR_EDGE_VARIANTS) {
    Run-Browser "Edge-filter-off" $edge (EdgeArgs "edge-profile-v1") "msedge" -quick -startOn 0
    Run-Browser "Edge-start-fullscreen" $edge @("--start-fullscreen", $url, "--no-first-run", "--no-default-browser-check",
        "--autoplay-policy=no-user-gesture-required", "--user-data-dir=`"$(Join-Path $Dir "edge-profile-v2")`"") "msedge" -quick
    Run-Browser "Edge-disable-gpu" $edge ((EdgeArgs "edge-profile-v3") + "--disable-gpu") "msedge" -quick
    Run-Browser "Edge-no-dcomp" $edge ((EdgeArgs "edge-profile-v4") + "--disable-direct-composition") "msedge" -quick
    Run-Browser "Edge-no-occlusion" $edge ((EdgeArgs "edge-profile-v5") + "--disable-features=CalculateNativeWinOcclusion") "msedge" -quick
}
Run-Browser "Edge" $edge (EdgeArgs "edge-profile") "msedge"

# Firefox: a fresh profile that starts straight on the page, with no first-run screens (the Terms of Use screen covered
# the page in the first runs). Enterprise policies (distribution\policies.json) and profile settings.
$ffDir = "$env:ProgramFiles\Mozilla Firefox"
if (Test-Path $ffDir) {
    New-Item -ItemType Directory -Force (Join-Path $ffDir "distribution") | Out-Null
    Set-Content -Path (Join-Path $ffDir "distribution\policies.json") -Value '{"policies":{"SkipTermsOfUse":true,"DontCheckDefaultBrowser":true,"OverrideFirstRunPage":"","OverridePostUpdatePage":"","DisableTelemetry":true,"UserMessaging":{"WhatsNew":false,"ExtensionRecommendations":false,"FeatureRecommendations":false,"SkipOnboarding":true,"MoreFromMozilla":false,"FirefoxLabs":false}}}'
}
$ffProfile = Join-Path $Dir "firefox-profile"
New-Item -ItemType Directory -Force $ffProfile | Out-Null
Set-Content -Path (Join-Path $ffProfile "user.js") -Value @'
user_pref("browser.shell.checkDefaultBrowser", false);
user_pref("browser.aboutwelcome.enabled", false);
user_pref("datareporting.policy.dataSubmissionEnabled", false);
user_pref("toolkit.telemetry.reportingpolicy.firstRun", false);
user_pref("media.autoplay.default", 0);
user_pref("browser.startup.homepage_override.mstone", "ignore");
user_pref("browser.preonboarding.enabled", false);
user_pref("termsofuse.bypassNotification", true);
user_pref("termsofuse.acceptedVersion", 999);
user_pref("termsofuse.acceptedDate", "1735689600000");
user_pref("datareporting.policy.dataSubmissionPolicyBypassNotification", true);
user_pref("trailhead.firstrun.didSeeAboutWelcome", true);
'@
Run-Browser "Firefox" "$env:ProgramFiles\Mozilla Firefox\firefox.exe" @("-kiosk", "-no-remote", "-profile", "`"$ffProfile`"", $url) "firefox"
exit $script:fail
