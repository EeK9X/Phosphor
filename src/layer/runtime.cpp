// Game-side state shared by the Vulkan layer and the Direct3D 12 module. See runtime.h.

#include "runtime.h"
#include "../common/look.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include "../linux/game_info.h"
#include "../linux/keys.h"
#include "../linux/link.h"
#endif

#include "../common/control.h"
#include "../common/version.h"
#include "line_finder.h"
#include "status.h"

namespace phosphor::rt {
namespace {

using phosphor::Settings;

// Never destroyed: a game can still present on another thread while its exit handlers run.
struct GlobalState {
    std::mutex mutex;                   // settings, exe, loaded
    Settings settings;
    std::string exe;
    std::atomic<uint32_t> gamePid{0};   // ActFor: the game this process stands in for, 0: itself
    bool loaded = false;
    bool video = false;                 // a video player on the Videos tab: follows the shared video look
    std::atomic<bool> active{true};     // false: this process is not the game the launcher started
    std::atomic<bool> enabled{true};
    std::atomic<int> maskOverride{-1};  // set by Ctrl+F11, -1 = use settings
    std::atomic<bool> oledCare{true};   // phosphor.ini [app] oled_care (the app sends changes): shift the picture slowly
    const std::chrono::steady_clock::time_point loadedAt = std::chrono::steady_clock::now();

    std::mutex frameMutex;              // everything below: hotkey edges, timing, status block
    bool keyF9 = false, keyF10 = false, keyF11 = false;   // reload, toggle, mask: key held last frame
    bool keyPrev = false, keyNext = false;                // the preset shortcuts (0.37)
    bool keySettings = false;                             // opens the app (0.54)
    bool keyOverlay = false, keyProfile = false;          // Filter Overlay, next profile (0.58)
    phosphor::rt::KeyRepeat keyMore, keyFewer;            // the resolution's lines (0.56)
    std::atomic<int64_t> linesAsked{0}, numberUntil{0};   // the app was asked for other lines then; the picture shows them as a number until then (Milliseconds)
    phosphor::Hotkeys hotkeys;
    double gpuMsSum = 0.0;              // GPU cost of the pass over the current report period
    uint64_t gpuSamples = 0;
    uint64_t frames = 0;
    float lastAverage = -1.0f;
    std::chrono::steady_clock::time_point lastReport = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point lastTick = std::chrono::steady_clock::now();
    phosphor::StatusBlock* status = nullptr;
#ifndef _WIN32
    phosphor::linux_link::GameBlock* link = nullptr;   // this game's file, read by the settings window
#endif
    const phosphor::ControlBlock* control = nullptr;   // the app's control block, null while the app is closed
    uint32_t controlGeneration = 0;
    bool appOpen = false;                       // the app's window exists (control block open and guiWindow live)
    uint64_t deadWindow = 0;                    // guiWindow of an app that ended without clearing it (a crash)
    bool offForQuit = false;                    // the filter is off because the app is closed (quit, or never opened)
    uint32_t hdr = 0;                           // status block: Phosphor's HDR output state (kHdrOff...)
    bool filterWhenClosed = false;              // phosphor.ini [app] test.filter_without_app: automated tests only
    bool started = false;                       // first present seen
    std::atomic<bool> comparing{false};         // the compare shortcut is held (0.43)
    std::atomic<uint32_t> output{0};            // status.h: 0 no swapchain yet, 1 filtered, 2 not supported, 3 can't draw
    uint32_t missedFrames = 0;                  // OutputAfterFrame
    std::atomic<uint32_t> rebuildEpoch{1};      // bumped by Ctrl+F9 and by the app switching the filter on
    std::atomic<uint64_t> presents{0};          // every present seen, for RetryGate
    std::atomic<uint64_t> drawn{0};             // those with the filter on them
    FieldClock fieldClock;                      // 480i: PollHotkeysImpl moves it on once a frame
    std::chrono::steady_clock::time_point fieldTime{};
    std::atomic<int> field{0};
    std::atomic<uint32_t> fieldPairs{0};
};
GlobalState& gState = *new GlobalState;

std::mutex gBarsMutex;
BarFinder gBars;
std::atomic<bool> gNoProbeLogged{false};

// "Find" (0.54): probes go to the line finder until it has enough, then each present works through one of them.
struct Finding {
    uint32_t id = 0;                    // the app's question, 0: none open
    uint32_t seen = 0;                  // the last question taken up
    uint32_t presents = 0;                  // since it came
    LineFinder lines, width;
};
Finding gFind;                          // gBarsMutex
std::atomic<bool> gLooking{false};      // it needs more probes
std::atomic<uint32_t> gProbeShift{0};

LineTracker gTracker;                   // gBarsMutex. Resolution: Auto (0.57)


bool SameNameNoCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
    return true;
}

// PHOSPHOR_TARGET as UTF-8 (the exe name the launcher started), or empty.
std::string TargetName() {
#ifdef _WIN32
    wchar_t buf[1024] = {};
    DWORD n = GetEnvironmentVariableW(L"PHOSPHOR_TARGET", buf, 1024);
    if (n == 0 || n >= 1024) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
    std::string out(len > 0 ? len - 1 : 0, '\0');
    if (len > 0) WideCharToMultiByte(CP_UTF8, 0, buf, -1, out.data(), len, nullptr, nullptr);
    return out;
#else
    const char* t = std::getenv("PHOSPHOR_TARGET");
    return t ? std::string(t) : std::string();
#endif
}

Settings CurrentSettings() {
    std::lock_guard<std::mutex> lock(gState.mutex);
    return gState.settings;
}

void EnsureSettingsImpl() {
    std::lock_guard<std::mutex> lock(gState.mutex);
    if (gState.loaded) return;
    gState.loaded = true;
    gState.exe = ExeName();
    // The launcher names the game it started. Child processes inherit PHOSPHOR_ENABLE (crash reporters,
    // helper processes), so the layer stays out of the way in anything else.
    std::string target = TargetName();
    if (!target.empty() && !SameNameNoCase(target, gState.exe)) {
        gState.active = false;
        Log("Phosphor %s loaded in a helper process (launched for %s); staying inactive here.",
            PHOSPHOR_VERSION_STRING, target.c_str());
        return;
    }
#ifndef _WIN32
    if (phosphor::linux_game::IsHelper(gState.exe)) {
        gState.active = false;
        return;
    }
    // The launcher checks the game it starts; this catches one started by the game's own launcher.
    if (const std::string found = phosphor::linux_game::AntiCheatHere(); !found.empty()) {
        gState.active = false;
        Log("Filter off: this game uses %s.", found.c_str());
        phosphor::linux_link::OpenGame(gState.exe, phosphor::linux_game::GamePath(), found);   // so the window can say it
        return;
    }
    // Before the settings are read, so no change falls in between.
    gState.control = phosphor::linux_link::OpenControl();
    if (gState.control) gState.controlGeneration = __atomic_load_n(&gState.control->generation, __ATOMIC_ACQUIRE);
#endif
    gState.video = phosphor::IsVideoPlayer(gState.exe);
    gState.settings = phosphor::LoadSettings(gState.exe);
    gState.enabled = gState.settings.enabledAtStart;
    gState.oledCare = phosphor::ReadIniValue("app", "oled_care") != "0";
    gState.filterWhenClosed = phosphor::ReadIniValue("app", "test.filter_without_app") == "1";

    Log("Phosphor %s loaded. Filter %s. Source %d lines. Settings: %s", PHOSPHOR_VERSION_STRING,
        gState.enabled ? "on" : "off", gState.settings.sourceLines, phosphor::SettingsPath().c_str());
}

[[maybe_unused]] bool IsVideo() {
    std::lock_guard<std::mutex> lock(gState.mutex);
    return gState.video;
}

[[maybe_unused]] std::string CurrentExe() {
    std::lock_guard<std::mutex> lock(gState.mutex);
    return gState.exe;
}

#ifdef _WIN32
// Opens the app's control block if the app is running. frameMutex held.
void TryOpenControl() {
    if (gState.control) return;
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, phosphor::ControlName().c_str());
    if (!h) return;
    auto* c = (const phosphor::ControlBlock*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(phosphor::ControlBlock));
    // The handle stays open for the game's lifetime: a view alone keeps the memory but not the name, so without it
    // a Phosphor opened again after quitting would make a new block this game never sees.
    if (!c) { CloseHandle(h); return; }
    if (c->magic != phosphor::kControlMagic || c->version != phosphor::kControlVersion) {
        UnmapViewOfFile(c);
        CloseHandle(h);
        return;
    }
    gState.control = c;
    // The settings file is current at this point; only later changes need applying.
    gState.controlGeneration = __atomic_load_n(&c->generation, __ATOMIC_ACQUIRE);
    // CheckApp runs right after this and sees the app as just opened, so a filter waiting for it switches on.
    gState.appOpen = false;
}

// The app's window exists now. frameMutex held.
bool AppRunning() {
    if (!gState.control) return false;
    const uint64_t w = __atomic_load_n(&gState.control->guiWindow, __ATOMIC_ACQUIRE);
    return w != 0 && IsWindow((HWND)(uintptr_t)w);
}

// The filter runs only while the app is open ([app] test.filter_without_app = 1 lets the automated tests run games
// without it; 0.31 removed the "Filter after Phosphor quits" option). A Vulkan game can load the layer with the app
// closed: an older Phosphor (or a crash) could leave the loader setting behind. Such a game
// starts with the filter waiting, and opening the app switches it on.
// Quitting Phosphor switches the filter off in running games, and opening it again restores it.
// Every present: one memory read (the app clears guiWindow as it quits). Once a second (`full`): IsWindow,
// for an app that ended without clearing it. frameMutex held.
void CheckApp(bool full) {
    const phosphor::ControlBlock* c = gState.control;
    if (!c) return;
    const uint64_t w = __atomic_load_n(&c->guiWindow, __ATOMIC_ACQUIRE);
    if (full && w != 0 && w != gState.deadWindow && !IsWindow((HWND)(uintptr_t)w)) gState.deadWindow = w;
    const bool open = w != 0 && w != gState.deadWindow;
    if (open == gState.appOpen) return;
    gState.appOpen = open;
    if (!open) {
        // Read now, not at load (tests change it). Once per quit.
        gState.filterWhenClosed = phosphor::ReadIniValue("app", "test.filter_without_app") == "1";
        if (gState.filterWhenClosed) {
            Log("Phosphor was closed; the filter stays (test setting).");
        } else if (gState.enabled) {
            gState.enabled = false;
            gState.offForQuit = true;
            Log("Filter off: Phosphor was closed.");
        }
    } else if (gState.offForQuit) {
        gState.offForQuit = false;
        if (!gState.enabled) {
            gState.enabled = true;
            gState.rebuildEpoch++;
            Log("Filter back on: Phosphor is open again.");
        }
    }
}

DWORD GamePid() { return gState.gamePid ? gState.gamePid.load() : GetCurrentProcessId(); }

// Tells the app something changed. A posted message: never blocks the game. frameMutex held.
void NotifyApp(int event) {
    if (!gState.control) return;
    uint64_t w = __atomic_load_n(&gState.control->guiWindow, __ATOMIC_ACQUIRE);
    if (w) PostMessageW((HWND)(uintptr_t)w, phosphor::kMsgGameEvent, (WPARAM)GamePid(), (LPARAM)event);
}
#endif

int64_t Milliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Applies settings the app changed. One memory read per present when nothing changed. frameMutex held.
void PollControl() {
    const phosphor::ControlBlock* c = gState.control;
    if (!c) return;
#ifdef _WIN32
    if (gState.active && c->stayOutOf == GetCurrentProcessId()) StayOut("anti-cheat");
#endif
    const uint32_t gen = __atomic_load_n(&c->generation, __ATOMIC_ACQUIRE);
    if (gen == gState.controlGeneration) return;
    char exe[sizeof(c->exe)];
    phosphor::LiveSettings live;
    uint32_t keys[11] = {};
    uint32_t oled = 1;
    bool consistent = false;
    for (int attempt = 0; attempt < 4 && !consistent; ++attempt) {
        const uint32_t before = __atomic_load_n(&c->sequence, __ATOMIC_ACQUIRE);
        if (before & 1u) continue;
        std::memcpy(exe, c->exe, sizeof(exe));
        std::memcpy(&live, &c->settings, sizeof(live));
        keys[0] = c->hotkeyToggle;
        keys[1] = c->hotkeyMask;
        keys[2] = c->hotkeyReload;
        keys[3] = c->hotkeyPresetPrev;
        keys[4] = c->hotkeyPresetNext;
        keys[5] = c->hotkeyCompare;
        keys[6] = c->hotkeySettings;
        keys[7] = c->hotkeyMoreLines;
        keys[8] = c->hotkeyFewerLines;
        keys[9] = c->hotkeyOverlay;
        keys[10] = c->hotkeyNextProfile;
        oled = c->oledCare;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        consistent = __atomic_load_n(&c->sequence, __ATOMIC_ACQUIRE) == before;
    }
    if (!consistent) return;   // the app is mid-write: pick it up next frame
    gState.controlGeneration = gen;
    gState.hotkeys = {keys[0], keys[1], keys[2], keys[3], keys[4], keys[5], keys[6], keys[7], keys[8], keys[9], keys[10]};   // 0: cleared, no shortcut
    gState.oledCare = oled != 0;
    exe[sizeof(exe) - 1] = '\0';
    const std::string self = CurrentExe();
    Settings fresh;
    if (exe[0] == '\0') {
        fresh = phosphor::LoadSettings(self);   // defaults changed: rare, re-read the file
    } else if (SameNameNoCase(exe, self) || (IsVideo() && std::strcmp(exe, "video") == 0)) {   // [video]: every player
        fresh = phosphor::FromLive(live);
        if (fresh.beamMax < fresh.beamMin) fresh.beamMax = fresh.beamMin;
        // The video look's on/off goes to players only while "Filter video players" is on, and to the screen-copy
        // filter only while its own switch is on (the app writes the switches before it sends).
        if (IsVideo() && std::strcmp(exe, "video") == 0 && fresh.enabledAtStart)
            fresh.enabledAtStart = SameNameNoCase(self, phosphor::kScreenExe) ? phosphor::ScreenFilterActive()
                                                                             : phosphor::VideoPlayersActive();
    } else {
        return;   // another game's settings
    }
    const bool forThisGame = exe[0] != '\0';
    bool wasOn;
    {
        std::lock_guard<std::mutex> lock(gState.mutex);
        wasOn = forThisGame ? gState.enabled.load() : gState.settings.enabledAtStart;
        gState.settings = fresh;
    }
    gState.maskOverride = -1;
    // The number shows with the app's answer: a video player or a game without the app gets none, and keeps its lines.
    if (const int64_t now = Milliseconds(); forThisGame && gState.linesAsked && now - gState.linesAsked < 3000) gState.numberUntil = now + 2000;
    // Settings sent for this game carry the on/off state the app shows, which follows Ctrl+F10: they always win.
    // (0.6 compared against the saved state, so after Ctrl+F10 off the app's switch could no longer turn it on.)
    if (fresh.enabledAtStart != wasOn) {
        gState.enabled = fresh.enabledAtStart;
        gState.offForQuit = false;
        if (fresh.enabledAtStart) gState.rebuildEpoch++;   // a pass that gave up gets a fresh start
        Log("Filter %s (Phosphor app).", fresh.enabledAtStart ? "on" : "off");
    }
}

#ifdef _WIN32
std::atomic<DWORD> gShortcutProcess{0};

bool OurWindowHasFocus() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId() || (pid != 0 && pid == gShortcutProcess.load());
}

bool Down(unsigned vk) { return (GetAsyncKeyState((int)vk) & 0x8000) != 0; }
#else
bool OurWindowHasFocus() { return phosphor::keys::GameHasFocus(); }
bool Down(unsigned vk) { return phosphor::keys::Down(vk); }
#endif

constexpr unsigned kKeyShift = 0x10, kKeyCtrl = 0x11, kKeyAlt = 0x12;   // Windows key codes, on Linux too (keys.h)

// A shortcut (settings.h packing) is held: its key, with exactly its modifiers.
bool Held(unsigned code) {
    const unsigned vk = code & 0xFFFF;
    const unsigned mods = code >> 16;
    return vk && Down(vk) && Down(kKeyCtrl) == ((mods & phosphor::kModCtrl) != 0) &&
           Down(kKeyAlt) == ((mods & phosphor::kModAlt) != 0) && Down(kKeyShift) == ((mods & phosphor::kModShift) != 0);
}

// It went down this frame.
bool Pressed(unsigned code, bool& wasDown) {
    const bool down = Held(code);
    bool edge = down && !wasDown;
    wasDown = down;
    return edge;
}

// Once per present, before the frame is filtered.
void NextField() {
    const auto now = std::chrono::steady_clock::now();
    const double since = std::chrono::duration<double>(now - gState.fieldTime).count();
    gState.fieldTime = now;
    const bool before = gState.field != 0;
    gState.field = gState.fieldClock.Next(since);
    gState.fieldPairs = gState.fieldClock.fields / 2;
    static int logged = 0;
    if (CurrentSettings().interlaced && before != (gState.field != 0) && logged++ < 20)
        Log("480i: %s.", before ? "the game is too slow, every line in every frame" : "every other line each frame");
}

int MaskInUse() { return gState.maskOverride >= 0 ? gState.maskOverride.load() : CurrentSettings().mask; }

// "Find": takes up the app's question, and answers it once the line finder is through. frameMutex held.
void PollFind() {
    const phosphor::ControlBlock* c = gState.control;
    if (!c || !gState.status) return;
    const uint32_t id = __atomic_load_n(&c->findId, __ATOMIC_ACQUIRE);
    std::lock_guard<std::mutex> lock(gBarsMutex);
    if (id != gFind.seen) {
        gFind.seen = id;
        if (c->findPid != gState.status->pid) return;   // for another game
        gFind.id = id;
        gFind.presents = 0;
        gFind.lines = gFind.width = LineFinder{};
        gLooking = true;
        Log("Looking for the game's resolution.");
    }
    if (!gFind.id) return;
    LineAnswer a;
    int width = 0;
    if (gFind.lines.Full() && gFind.width.Full()) {
        gLooking = false;
        if (!gFind.lines.Step() || (gFind.lines.Answer().lines && !gFind.width.Step())) return;
        a = gFind.lines.Answer();
        width = DotsAcross(a, gFind.width.Answer());
        a.bars = a.bars || (width && gFind.width.Answer().bars);   // a width counts from the picture's edge, so Shape has to find it
    } else if (++gFind.presents < 900 && gState.enabled && !gNoProbeLogged) {
        return;
    }
    gLooking = false;
    Log("Resolution: %d lines%s, width %d, finer parts %d (clearness %.2f).", a.lines, a.bars ? " between black bars" : "", width, a.finer, a.strength);
    phosphor::WriteFound(gState.status, gFind.id, a.lines, a.finer, a.bars, width);
    gFind.id = 0;
    gFind.lines = gFind.width = LineFinder{};
#ifdef _WIN32
    NotifyApp(phosphor::kEventFound);
#endif
}

// Resolution: Auto, once per present.
bool Following(const Settings& s) { return phosphor::FollowsLines(s, IsVideo()); }
void FollowLines() {
    if (!kExperimentalBuild) return;
    const Settings s = CurrentSettings();
    std::lock_guard<std::mutex> lock(gBarsMutex);
    if (Following(s)) gTracker.Step();
    else if (gTracker.Height()) gTracker = LineTracker{};   // picked again later, it starts from the lines set then
}
// The lines the filter draws now.
int LinesInUse() {
    const Settings s = CurrentSettings();
    if (!Following(s)) return s.sourceLines;
    std::lock_guard<std::mutex> lock(gBarsMutex);
    const int found = gTracker.Grid().lines;
    return found ? found : s.sourceLines;
}

// Polled once per present: a few key states, no hooks, no threads.
void PollHotkeysImpl(uint32_t api) {
    gState.presents++;
    std::lock_guard<std::mutex> frameLock(gState.frameMutex);
    if (kExperimentalBuild) NextField();
    FollowLines();
#ifdef _WIN32
    if (!gState.started) {
        // First present: open the status block and tell the app this game is running with the layer.
        gState.started = true;
        gState.hotkeys = phosphor::LoadHotkeys();
        gState.status = phosphor::OpenStatusBlock(api, GamePid());
        TryOpenControl();
        if (!gState.filterWhenClosed && !AppRunning() && gState.enabled) {
            gState.enabled = false;
            gState.offForQuit = true;   // opening the app switches it on
            Log("Filter waiting: Phosphor isn't running. It switches on when Phosphor opens.");
        }
        phosphor::WriteSwitches(gState.status, gState.enabled, MaskInUse());
        NotifyApp(phosphor::kEventStarted);
    } else if (gState.status && gState.status->api != api) {
        gState.status->api = api;   // the game moved to another API (an emulator switching renderers)
    }
    CheckApp(false);
    PollControl();
    PollFind();
#else
    if (!gState.started) {
        // The game was started with Phosphor's launch line, so the filter doesn't wait for an app.
        gState.started = true;
        gState.hotkeys = phosphor::LoadHotkeys();
        gState.link = phosphor::linux_link::OpenGame(gState.exe, phosphor::linux_game::GamePath(), "");
        if (gState.link) {
            gState.status = &gState.link->status;
            phosphor::InitStatus(gState.status, api);
        }
        if (const char* off = std::getenv("PHOSPHOR_TEST_OFF")) if (off[0] == '1') gState.enabled = false;
    }
    PollControl();
    PollFind();
    if (!phosphor::keys::Refresh()) return;
#endif
    const phosphor::Hotkeys& hk = gState.hotkeys;
    bool reload = Pressed(hk.reload, gState.keyF9);
    bool toggle = Pressed(hk.toggle, gState.keyF10);
    bool cycle = Pressed(hk.mask, gState.keyF11);
    bool prev = Pressed(hk.presetPrev, gState.keyPrev);
    bool next = Pressed(hk.presetNext, gState.keyNext);
    bool settings = Pressed(hk.settings, gState.keySettings);
    bool overlay = Pressed(hk.overlay, gState.keyOverlay);
    bool profile = Pressed(hk.nextProfile, gState.keyProfile);
    if ((reload || toggle || cycle || prev || next || settings || overlay || profile) && !OurWindowHasFocus())
        reload = toggle = cycle = prev = next = settings = overlay = profile = false;
    gState.comparing = gState.enabled && Held(hk.compare) && OurWindowHasFocus();
    // More or fewer lines: the app counts them, as it does for the presets, so it saves them for this game. Not while the
    // filter is off, when they would change unseen.
    const auto pressed = [&](unsigned code) { return gState.enabled && Held(code) && OurWindowHasFocus(); };
    const int64_t now = Milliseconds();
    const int lines = gState.keyMore.Next(pressed(hk.moreLines), (double)now / 1000.0) - gState.keyFewer.Next(pressed(hk.fewerLines), (double)now / 1000.0);
    if (lines) gState.linesAsked = now;
    if (toggle) {
        gState.enabled = !gState.enabled;
        gState.offForQuit = false;   // the player chose: reopening the app does not override it
        Log("Filter %s (shortcut %s).", gState.enabled ? "on" : "off", phosphor::HotkeyName(hk.toggle).c_str());
    }
    if (cycle) {
        int next = (MaskInUse() + 1) % 4;
        gState.maskOverride = next;
        const char* names[] = {"off", "aperture grille", "slot mask", "shadow mask"};
        Log("Mask: %s (shortcut).", names[next]);
    }
    if (reload) {
        gState.hotkeys = phosphor::LoadHotkeys();
        Settings fresh = phosphor::LoadSettings(gState.exe);
        {
            std::lock_guard<std::mutex> lock(gState.mutex);
            gState.settings = fresh;
        }
        gState.maskOverride = -1;
        gState.rebuildEpoch++;   // also rebuilds the filter's GPU objects
        Log("Settings reloaded and filter restarted (shortcut). Source %d lines, mask %d.", fresh.sourceLines, fresh.mask);
    }
#ifdef _WIN32
    if (toggle || cycle || reload) {
        // The app reads the state as soon as it is told: the state goes first, not with the frame.
        phosphor::WriteSwitches(gState.status, gState.enabled, MaskInUse());
        NotifyApp(phosphor::kEventHotkey);
    }
    // The app picks the preset and sends its look back like any change (works in exclusive fullscreen, where the
    // app's windows can't show over the game).
    if (prev || next) {
        Log("%s preset (shortcut).", next ? "Next" : "Previous");
        NotifyApp(next ? phosphor::kEventPresetNext : phosphor::kEventPresetPrev);
    }
    if (lines) NotifyApp(phosphor::LinesEvent(lines));
    if (profile) {
        Log("Next profile (shortcut).");
        NotifyApp(phosphor::kEventNextProfile);
    }
    if ((settings || overlay) && gState.control) {
        // Only the program in front may put another one there, so the game passes that right on.
        DWORD app = 0;
        GetWindowThreadProcessId((HWND)(uintptr_t)__atomic_load_n(&gState.control->guiWindow, __ATOMIC_ACQUIRE), &app);
        if (app) AllowSetForegroundWindow(app);
        Log("%s (shortcut).", settings ? "Open settings" : "Filter Overlay");
        NotifyApp(settings ? phosphor::kEventSettings : phosphor::kEventOverlay);
    }
#else
    // The window picks the preset, when it is open, and sends its look like any change.
    if (gState.link && next) gState.link->presetNext++;
    if (gState.link && prev) gState.link->presetPrev++;
    if (gState.link && settings) gState.link->openSettings++;
    if (gState.link && profile) gState.link->nextProfile++;
    (void)overlay;   // the Linux window has no panel over the game
    if (gState.link) gState.link->lineSteps += lines;
#endif
}

// Called once per present. gpuMs < 0 when no measurement is available (or the filter is off).
void NoteFrameImpl(bool drawing, double gpuMs) {
    const int lines = LinesInUse();
    const int mask = MaskInUse();
    std::lock_guard<std::mutex> frameLock(gState.frameMutex);
    if (gpuMs >= 0.0) {
        gState.gpuMsSum += gpuMs;
        gState.gpuSamples++;
    }
    gState.frames++;
    if (drawing) gState.drawn++;
    auto now = std::chrono::steady_clock::now();
    if (now - gState.lastReport >= std::chrono::seconds(10)) {
        if (gState.gpuSamples) {
            gState.lastAverage = (float)(gState.gpuMsSum / (double)gState.gpuSamples);
            Log("Filter cost: %.3f ms per frame on the GPU (average of %llu frames).", gState.lastAverage,
                (unsigned long long)gState.gpuSamples);
        }
        gState.gpuMsSum = 0.0;
        gState.gpuSamples = 0;
        gState.lastReport = now;
    }
    float shown = gState.gpuSamples ? (float)(gState.gpuMsSum / (double)gState.gpuSamples) : gState.lastAverage;
    gState.output = phosphor::OutputAfterFrame(gState.output, gState.enabled, drawing || gState.comparing, gState.missedFrames);
    if (gState.status)
        phosphor::WriteStatus(gState.status, drawing || gState.comparing, drawing ? shown : -1.0f, lines, gState.frames, gState.enabled,
                              mask, gState.output, gState.hdr);
#ifdef _WIN32
    if (now - gState.lastTick >= std::chrono::seconds(1)) {
        // Once a second: find the app if it opened after the game, and let it refresh its status line.
        gState.lastTick = now;
        TryOpenControl();
        CheckApp(true);
        NotifyApp(phosphor::kEventTick);
    }
#endif
}

}  // namespace

std::mutex gLogMutex;

std::string ExeName() {
#ifdef _WIN32
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring w(path);
    size_t slash = w.find_last_of(L"\\/");
    if (slash != std::wstring::npos) w = w.substr(slash + 1);
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    return s;
#else
    static const std::string& name = *new std::string(phosphor::linux_game::FileName(phosphor::linux_game::GamePath()));
    return name;
#endif
}

void Log(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(gLogMutex);
    std::string path = phosphor::DataDir();
#ifdef _WIN32
    CreateDirectoryA(path.c_str(), nullptr);
    path += "\\phosphor.log";
#else
    path += "/phosphor.log";
#endif
    FILE* f = std::fopen(path.c_str(), "a");
    if (!f) return;
    va_list args;
    va_start(args, fmt);
    std::fprintf(f, "[%s] ", ExeName().c_str());
    std::vfprintf(f, fmt, args);
    std::fprintf(f, "\n");
    va_end(args);
    std::fclose(f);
}

void EnsureSettings() { EnsureSettingsImpl(); }
void StayOut(const std::string& why) {
    std::lock_guard<std::mutex> lock(gState.mutex);
    if (!gState.active) return;
    gState.loaded = true;
    gState.active = false;
    Log("Filter off: this game uses %s.", why.c_str());
}
bool Active() { return gState.active; }
bool Enabled() { return gState.active && gState.enabled && !gState.comparing; }
HdrSettings CurrentHdr() {
    std::lock_guard<std::mutex> lock(gState.mutex);
    return {gState.settings.hdrOutput, gState.settings.hdrGame, gState.settings.hdrWhite};
}
#ifdef _WIN32
void ActFor(const std::string& exe, unsigned long pid) {
    EnsureSettingsImpl();
    std::lock_guard<std::mutex> frameLock(gState.frameMutex);
    if (gState.gamePid == pid) {
        // Back in the same game: changes sent while nothing was drawn may have been overwritten, so ask for them.
        if (pid) NotifyApp(phosphor::kEventStarted);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(gState.mutex);
        gState.exe = pid ? exe : ExeName();
        gState.video = !pid && phosphor::IsVideoPlayer(gState.exe);
        gState.settings = phosphor::LoadSettings(gState.exe);
        gState.enabled = gState.settings.enabledAtStart;
        Log("Screen copy: settings of %s.", gState.exe.c_str());
    }
    gState.gamePid = pid;
    gState.maskOverride = -1;
    gState.offForQuit = false;
    gState.comparing = false;
    phosphor::CloseStatusBlock(gState.status);
    gState.status = nullptr;
    gState.started = false;   // the next frame opens the new status block and tells the app
    std::lock_guard<std::mutex> lock(gBarsMutex);
    gBars = BarFinder{};
}
void SetShortcutProcess(unsigned long pid) { gShortcutProcess = (DWORD)pid; }
#else
void SetShortcutProcess(unsigned long) {}
#endif

void PollHotkeys(uint32_t api) {
    PollHotkeysImpl(api);
    // HDR output works in Direct3D 11 and 12 games (hdr_output.cpp) and Vulkan ones (phosphor_layer.cpp, Experimental),
    // which set the state after this: other APIs report it as not possible while the switch is on.
    if (api != phosphor::kApiD3D11 && api != phosphor::kApiD3D12)
        gState.hdr = gState.settings.hdrOutput ? phosphor::kHdrUnsupported : phosphor::kHdrOff;
}
void NoteFrame(bool drawing, double gpuMs) { NoteFrameImpl(drawing, gpuMs); }
void SetOutput(uint32_t output) { gState.output = output; }
void CantDraw() {
    gState.output = phosphor::kOutputCantDraw;
    gState.missedFrames = phosphor::kCantDrawFrames + 1;
    NoteFrame(false, -1.0);
}
void SetHdrState(uint32_t hdr) { gState.hdr = hdr; }

void NoteFailure(RetryGate& gate, const char* what) {
    gate.epoch = gState.rebuildEpoch;
    gate.frame = gState.presents;
    gate.tries++;
    Log("%s; frames pass through for now. Phosphor tries again by itself, or press the reload shortcut.", what);
}

bool FramesSeen() { return gState.presents.load() > 0; }
uint64_t FramesDrawn() { return gState.drawn.load(); }
uint64_t FrameCount() { return gState.presents.load(); }

bool ShouldRetry(RetryGate& gate) {
    if (gate.epoch != gState.rebuildEpoch) {
        gate.tries = 0;
        Log("Restarting the filter.");
        return true;
    }
    if (gate.tries < 5 && gState.presents - gate.frame > 240) {
        Log("Trying the filter again (attempt %d).", gate.tries + 1);
        return true;
    }
    return false;
}

int BarFinder::Bar(const uint8_t* lines, uint32_t n, int* both, int count) {
    constexpr uint8_t kDark = 24;   // brighter than this is picture (video black is 0; compression noise stays below)
    if (n < 16) return -1;
    int bar = -1;
    if (both) *both = -1;
    for (uint32_t l = 0; l < kProbeLines; ++l) {
        const uint8_t* v = lines + (size_t)l * n;
        uint32_t a = 0;
        while (a < n && v[a] <= kDark) ++a;
        if (a == n) continue;   // all dark: says nothing
        uint32_t b = 0;
        while (b < n && v[n - 1 - b] <= kDark) ++b;
        const int lineBar = (int)std::min(a, b), wider = (int)std::max(a, b);
        bar = bar < 0 ? lineBar : std::min(bar, lineBar);
        if (both) *both = *both < 0 ? wider : std::min(*both, wider);
    }
    if (bar < 0) return -1;
    if ((uint32_t)bar * 100 < n) {                  // under 1 %: no bars
        // Unless they are just what a game leaves that gives each of its `count` lines the same whole number of rows
        // (0.57: 239 lines of 6 rows leave 3 above and below on a 1440-row screen). Without them the lines are half a line off.
        const int spare = count > 0 && n / count >= 2 ? (int)(n % count) / 2 : 0;
        return bar >= spare && spare * 100 < (int)n ? spare : 0;
    }
    if ((n - 2 * (uint32_t)bar) * 4 < n) return -1; // a picture under a quarter of the frame: not believable
    return bar;
}

void BarFinder::Feed(uint32_t w, uint32_t h, const uint8_t* cols, const uint8_t* rows, int down, int across) {
    if (w != width || h != height) *this = BarFinder{w, h};
    auto step = [](const uint8_t* lines, uint32_t n, int dots, uint32_t& inUse, uint32_t& cand, int& count) {
        int both = -1;
        const int seen = Bar(lines, n, &both, dots);
        if (seen < 0) return;
        const uint32_t s = (uint32_t)seen;
        auto alike = [n](uint32_t a, uint32_t b) { return a == b || ((a > b ? a - b : b - a) <= 2 && std::min(a, b) * 100 >= n); };
        if (alike(s, inUse)) { count = 0; return; }
        // 0.31: a smaller bar counts only when picture shows on both sides: subtitles or a player's controls in one
        // bar don't grow the picture.
        if (s < inUse && both >= 0 && (uint32_t)both + 2 >= inUse) return;
        if (count > 0 && alike(s, cand)) ++count;
        else { cand = s; count = 1; }
        // Growing picture: 2 probes. Shrinking picture: 6 for the first bars found, then 45 (about 3 seconds at 60
        // frames per second) once bars are in use, so a dark scene never shrinks a picture that has been found (0.31).
        if (count >= (s < inUse ? 2 : inUse == 0 ? 6 : 45)) { inUse = cand; count = 0; }
    };
    step(cols, h, down, barY, candY, countY);
    step(rows, w, across, barX, candX, countX);
}

void BarFinder::Rect(uint32_t w, uint32_t h, double out[4]) const {
    out[0] = out[1] = 0.0;
    out[2] = out[3] = 1.0;
    if (w != width || h != height || !w || !h) return;
    out[0] = (double)barX / w;
    out[1] = (double)barY / h;
    out[2] = 1.0 - 2.0 * out[0];
    out[3] = 1.0 - 2.0 * out[1];
}

static bool FindsBars(const Settings& s) { return s.aspect == kShapeAuto || s.aspect == kShapeStretch; }

bool WantProbe() {
    if (!gState.enabled) return false;
    if (gLooking) {
        if (gState.presents.load() & 1u) return false;
        gProbeShift++;
        return true;
    }
    const Settings s = CurrentSettings();
    if (!FindsBars(s) && !Following(s)) return false;
    return (gState.presents.load() & 3u) == 0;
}

uint32_t ProbeAt(uint32_t i, uint32_t n) {
    const uint32_t cell = n / kProbeLines;
    if (!gLooking || cell < 2) return ProbePos(i, n);
    return std::min(i * cell + gProbeShift.load() * 37u % cell, n - 1);
}

void FeedProbe(uint32_t width, uint32_t height, const uint8_t* cols, const uint8_t* rows) {
    std::lock_guard<std::mutex> lock(gBarsMutex);
    const uint32_t bx = gBars.barX, by = gBars.barY;
    const Settings s = CurrentSettings();
    gBars.Feed(width, height, cols, rows, s.verticalGame ? s.sourceWidth : s.sourceLines, s.verticalGame ? s.sourceLines : s.sourceWidth);
    if (gLooking) {
        (s.verticalGame ? gFind.width : gFind.lines).Add(cols, height);
        (s.verticalGame ? gFind.lines : gFind.width).Add(rows, width);
    }
    if (Following(s)) {
        s.verticalGame ? gTracker.Look(rows, width) : gTracker.Look(cols, height);
        // One the search found shows here at the next look.
        static int logged = 0, last = 0;
        if (const LineGrid g = gTracker.Grid(); g.lines && g.lines != last && logged++ < 50)
            Log("Resolution: Auto, %d lines of %.2f rows from row %.0f.", last = g.lines, g.pitch, g.offset);
    }
    if (FindsBars(s) && (gBars.barX != bx || gBars.barY != by))
        Log("Picture area: %ux%u inside %ux%u (Auto shape).", width - 2 * gBars.barX, height - 2 * gBars.barY, width, height);
}

std::atomic<bool> gProbeLogged{false};
void ProbeStarted(const char* api) {
    if (!gProbeLogged.exchange(true)) Log("%s: Auto picture shape, looking for black bars around the picture.", api);
}

void NoProbe(const char* api) {
    if (!gNoProbeLogged.exchange(true))
        Log("%s: the Auto picture shape can't look for black bars here; the picture fills the frame.", api);
}


PassParams MakeParams(uint32_t width, uint32_t height, bool encodeSrgb, bool decodeSrgb, int outBits) {
    const Settings s = CurrentSettings();
    LineGrid grid;
    if (Following(s)) {
        std::lock_guard<std::mutex> lock(gBarsMutex);
        if (gTracker.Height() == (s.verticalGame ? width : height)) grid = gTracker.Grid();
    }
    PassParams p = MakeParamsFor(s, width, height, encodeSrgb, decodeSrgb, outBits, kExperimentalBuild ? gState.field.load() : 0, grid.lines ? &grid : nullptr);
    // 480i: the composite signal's timing moves on once per pair of fields, or each line would always get the same phase.
    if (p.signal.transpose >> 1) p.signal.frame = (int32_t)gState.fieldPairs;
    if (const int64_t until = gState.numberUntil; until && Milliseconds() < until) {
        const int lines = s.sourceLines;
        if (lines < 1000) p.crt.decimateX |= lines << 1;   // three digits; more only from phosphor.ini
    }
    return p;
}

int FieldClock::Next(double sinceLast) {
    seconds += (std::clamp(sinceLast, 0.0, 0.1) - seconds) / 16.0;   // one long frame doesn't stop it
    running = seconds < (running ? 1.0 / 38.0 : 1.0 / 45.0);
    if (++held >= (int)std::max(1.0, std::round(1.0 / 60.0 / std::max(seconds, 1e-4)))) {
        held = 0;
        ++fields;
    }
    return running ? 1 + (int)((fields + fields / 3601) & 1) : 0;
}

PassParams MakeParamsFor(const Settings& set, uint32_t width, uint32_t height, bool encodeSrgb, bool decodeSrgb, int outBits,
                         int field, const LineGrid* grid) {
    Settings st = set;
    if (grid) st.sourceLines = grid->lines;
    PassParams pp{};
    // Vertical game (TATE): everything below is worked out on the transposed frame (x <-> y), where the lines run
    // across as usual; both shaders transpose their positions back, so on screen the lines run up and down.
    const bool tate = st.verticalGame;
    if (tate) std::swap(width, height);
    const double W = (double)std::max(1u, width), H = (double)std::max(1u, height);

    // Where the picture sits in the frame (uv).
    double ix = 0.0, iy = 0.0, iw = 1.0, ih = 1.0;
    if (FindsBars(st)) {
        double r[4];
        {
            std::lock_guard<std::mutex> lock(gBarsMutex);
            gBars.Rect(tate ? height : width, tate ? width : height, r);
        }
        ix = r[0]; iy = r[1]; iw = r[2]; ih = r[3];
        if (tate) { std::swap(ix, iy); std::swap(iw, ih); }   // the bars were found on the frame itself
    } else if (st.aspect == 1 || st.aspect == 2) {
        const double shape = st.aspect == 1 ? 4.0 / 3.0 : 16.0 / 9.0;
        if (W / H > shape + 1e-3) { iw = H * shape / W; ix = (1.0 - iw) * 0.5; }      // side bars
        else if (W / H < shape - 1e-3) { ih = W / shape / H; iy = (1.0 - ih) * 0.5; } // bars above and below
    }
    if (grid) { iy = std::max(0.0, grid->offset) / H; ih = grid->lines * grid->pitch / H; }   // exactly on the game's own lines
    const double picW = iw * W, picH = ih * H;

    // Original grid.
    static_assert(kCustomLinesMax == (int)kSignalTexH && kCustomWidthMax <= (int)kSignalTexW);
    double srcH = std::clamp(st.sourceLines, 16, (int)kSignalTexH);
    double srcW = st.sourceWidth > 0 ? (double)st.sourceWidth : std::floor(srcH * picW / picH + 0.5);
    const int cable = std::clamp(st.cable, 0, 4), composite = cable >= 3 ? std::clamp(st.composite, 0, 3) : 0;
    srcW = std::clamp(srcW, 16.0, (double)(composite ? kCompositeMaxW : kSignalTexW));
    if (!st.interlaced || srcH < 400) field = 0;
    const double allLines = srcH;
    if (field) srcH = std::floor(srcH / 2);   // 480i: the grid is this field's lines, half of them, at the full width
    pp.srcW = (uint32_t)srcW;
    pp.srcH = (uint32_t)srcH;

    // Where it is drawn on screen: the same place, or (even lines) a whole number of screen rows per line.
    double ox = ix * W, oy = iy * H, ow = picW, oh = picH;
    // Stretched to 4:3: the height stays, so the scanlines do too, unless the wider picture wouldn't fit. Only from square
    // up to CPS-2's 384 x 224 (1.71): a taller one is a vertical game, a wider one a widescreen game or bars not found
    // yet. Never where bars can't be looked for: they would count as part of the picture.
    if (st.aspect == kShapeStretch && !gNoProbeLogged && picW / picH >= 1.0 && picW / picH < 1.74) {
        const double nw = std::min(picH * 4.0 / 3.0, W), nh = nw * 3.0 / 4.0;
        ox += (ow - nw) * 0.5; oy += (oh - nh) * 0.5;
        ow = nw; oh = nh;
    }
    // Bezel: a frame bezelK x the picture's height wide on every side. With "Fit bezel" (bezelFit; always before 0.31)
    // the picture shrinks, around its center, until the whole frame fits on the screen; otherwise the picture keeps its
    // size and the frame shows only where there is room (side bars, a picture smaller than the screen). The width
    // follows the picture shape setting only, so the bezel keeps its size when a game changes resolution.
    static const double kBezelWidth[5] = {0.0, 0.085, 0.05, 0.03, 0.10};   // off, home TV, PVM, slim, rounded
    const int bezel = std::clamp(st.bezel, 0, 4);
    const double bezelK = kBezelWidth[bezel] * std::clamp((double)st.bezelSize, 0.5, 1.5);
    if (bezel && st.bezelFit) {
        const double f = std::min({1.0, W / (ow + 2.0 * bezelK * oh), H / (oh * (1.0 + 2.0 * bezelK))});
        const double cx = ox + ow * 0.5, cy = oy + oh * 0.5;
        ow *= f; oh *= f;
        ox = cx - ow * 0.5; oy = cy - oh * 0.5;
    }
    if (st.evenLines) {
        const double k = std::floor(oh / allLines + 1e-6);   // 8.9999999 rows a line are 9
        if (k >= 1.0 && k * allLines < oh) {
            const double nh = k * allLines, nw = std::floor(ow * nh / oh + 0.5);
            ox = std::floor(ox + (ow - nw) * 0.5);
            oy = std::floor(oy + (oh - nh) * 0.5);
            ow = nw; oh = nh;
        }
    }
    // OLED pixel shift: the picture (scanlines and mask with it) moves one pixel a minute along a 4 x 4 path, -2..+1 pixels
    // each way, so the same OLED pixels are not always the dark gaps and the same color stripes. Whole pixels only, so
    // the picture never blurs or changes brightness. Same idea as a TV's pixel shift, for screens without one.
    if (gState.oledCare) {
        const auto minutes = std::chrono::duration_cast<std::chrono::minutes>(std::chrono::steady_clock::now() - gState.loadedAt).count();
        const int step = (int)(minutes % 16), row = step / 4, col = (row & 1) ? 3 - step % 4 : step % 4;
        ox += col - 2;
        oy += row - 2;
    }

    SignalParams& s = pp.signal;
    double cm[3][3];
    TubeColorMatrix(st, cm);
    float* rows[3] = {s.row0, s.row1, s.row2};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) rows[r][c] = (float)cm[r][c];
    s.row0[3] = std::clamp(st.gamma, 1.8f, 2.8f);
    s.row1[3] = std::clamp(st.ringing, 0.0f, 1.0f);
    s.inRect[0] = (float)ix; s.inRect[1] = (float)iy; s.inRect[2] = (float)iw; s.inRect[3] = (float)ih;
    s.inW = (float)W; s.inH = (float)H;
    s.srcW = (float)srcW; s.srcH = (float)srcH;
    // Cable bandwidth as samples per active line (luma, chroma); blur sigma = 0.45 source pixels per sample.
    static const double band[5][2] = {{0, 0}, {600, 300}, {440, 140}, {300, 110}, {240, 80}};
    const double lineW = CableWidth(st, srcW, allLines);
    for (int i = 0; i < 2; ++i) s.cable[i] = band[cable][i] > 0 ? (float)(0.45 * lineW / band[cable][i]) : 0.0f;
    if (cable == 4) {   // RF: a faint echo to the right and a little snow
        s.cable[2] = (float)std::max(2.0, std::floor(0.015 * lineW + 0.5));
        s.cable[3] = 0.12f;
        s.row2[3] = 0.03f;
    }
    s.decodeSrgb = decodeSrgb ? 1 : 0;
    s.lineAverage = st.lineAverage ? 1 : 0;
    s.frame = (int32_t)(gState.presents.load() & 0x7fffffff);
    s.black = std::clamp(st.blackLevel, 0.0f, 0.1f);
    s.limited = st.videoLevels == 1 ? 1 : 0;
    s.transpose = (tate ? 1 : 0) | field << 1;
    s.composite = composite | (st.ditherBlend ? 4 : 0);   // composite and RF only; any cable

    CrtParams& c = pp.crt;
    c.outRect[0] = (float)ox; c.outRect[1] = (float)oy; c.outRect[2] = (float)ow; c.outRect[3] = (float)oh;
    c.outW = (float)W; c.outH = (float)H;
    c.srcW = (float)srcW; c.srcH = (float)srcH;
    c.texW = (float)kSignalTexW; c.texH = (float)kSignalTexH;
    c.scanStrength = st.scanStrength;
    c.beamMin = st.beamMin;
    c.beamMax = std::max(st.beamMax, st.beamMin);
    c.maskStrength = st.maskStrength;
    c.maskHighlights = st.maskHighlights;
    c.blur = st.blur;
    c.glow = std::clamp(st.glow, 0.0f, 0.5f);
    c.brightness = st.brightness;
    c.curve = std::clamp(st.curve, 0.0f, 1.0f);
    c.maskType = std::clamp(gState.maskOverride >= 0 ? gState.maskOverride.load() : st.mask, 0, 3);
    int size = st.maskSize;
    if (!phosphor::ValidMaskSize(size)) size = 3;
    c.maskSize = size | (st.maskBgr ? 16 : 0) | (st.maskSoft ? 32 : 0);   // +32: soft grille stripes (0.35)
    c.decimateX = st.decimateX ? 1 : 0;
    c.encodeSrgb = encodeSrgb ? 1 : 0;
    c.curveType = st.curveType == 1 ? 1 : 0;
    c.convergence = PackConvergence(st.convergence, st.cornerFocus);
    c.bezelStyle = bezel | (bezel && st.bezelColor == 1 ? 16 : 0);
    c.bezelSize = (float)(bezelK * oh);
    c.bezelReflect = std::clamp(st.bezelReflect, 0.0f, 2.0f);
    c.bezelGlow = std::clamp(st.bezelGlow, 0.0f, 1.0f);
    c.bezelExtended = bezel && st.bezelExtended ? 1 : 0;
    c.transpose = s.transpose;
    c.ditherStep = outBits >= 10 ? 1.0f / 1023.0f : 1.0f / 255.0f;
    return pp;
}

}  // namespace phosphor::rt

namespace phosphor::rt {

float HdrHeadroom(float peakNits, float paperNits) {
    if (!(paperNits > 0.0f) || !(peakNits > 0.0f)) return 1.0f;
    return std::clamp(peakNits / paperNits, 1.0f, 8.0f);
}

void ApplyHdrOutput(PassParams& p, float paperNits, float peakNits) {
    const float paper = std::clamp(paperNits > 0.0f ? paperNits : 203.0f, 80.0f, 480.0f);
    p.crt.encodeSrgb = 2 + (int32_t)std::lround(paper);
    p.crt.ditherStep = HdrHeadroom(peakNits, paper);
    // The signal pass keeps decoding as MakeParams set it: in the shader (UNORM views, Direct3D 11) or in hardware
    // (sRGB views, Direct3D 12). Either way the CRT pass gets linear light.
}

void ApplyGameHdr(PassParams& p, bool hdr10, float whiteNits, float peakNits) {
    const float white = std::clamp(whiteNits, 80.0f, 480.0f);
    p.signal.decodeSrgb = hdr10 ? 2 : 3;
    p.signal.whiteNits = (int32_t)std::lround(white);
    p.signal.limited = 0;   // HDR formats are full range
    p.crt.encodeSrgb = 2 + p.signal.whiteNits + (hdr10 ? 2048 : 1024);
    // The whole range of the screen, not HdrHeadroom's 8 times white: the game's highlights are real ones.
    p.crt.ditherStep = std::max(peakNits / white, 1.0f);
    // The tube's color matrix is for BT.709 light, the picture is BT.2020: there and back around it.
    static const M3 to709 = {{{1.660491, -0.587641, -0.072850}, {-0.124550, 1.132900, -0.008349}, {-0.018151, -0.100579, 1.118730}}};
    static const M3 to2020 = {{{0.627404, 0.329283, 0.043313}, {0.069097, 0.919540, 0.011362}, {0.016391, 0.088013, 0.895595}}};
    float* rows[3] = {p.signal.row0, p.signal.row1, p.signal.row2};
    M3 tube{};
    for (int r = 0; r < 3; ++r) std::copy(rows[r], rows[r] + 3, tube.m[r]);
    const M3 m = Mul(to2020, Mul(tube, to709));
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) rows[r][c] = (float)m.m[r][c];
}

}  // namespace phosphor::rt
