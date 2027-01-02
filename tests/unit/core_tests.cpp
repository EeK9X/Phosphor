// Backend unit tests that build and run on Linux: settings (defaults, CRT models, reading phosphor.ini and per-game
// profiles, old keys, clamping), shortcuts, anti-cheat detection, and where the filter draws the picture.
#include "../../src/app/anticheat.h"
#include "../../src/app/game_filter.h"
#include "../../src/common/report.h"
#include "../../src/common/sample.h"
#include "../../src/common/library.h"
#include "../../src/common/control.h"
#include "../../src/common/look.h"
#include "../../src/common/mpv_shader.h"
#include "../../src/common/preset.h"
#include "../../src/common/settings.h"
#include "../../src/common/suggest.h"
#include "../../src/common/version.h"
#include "../../src/dx/hdr_kind.h"
#include "../../src/layer/runtime.h"
#include "../../src/layer/status.h"
#include "../../src/linux/game_info.h"
#include "../../src/linux/keys.h"
#include "../../src/linux/link.h"
#include "../../src/linux/store.h"
#include "../../src/linux/editor.h"
#include "check.h"

#include <array>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <random>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace phosphor;
namespace fs = std::filesystem;

namespace {

fs::path g_dir;

void Write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::trunc) << text;
}

// phosphor.ini for the settings tests, in a fresh folder.
void UseIni(const std::string& text) {
    Write(g_dir / "phosphor.ini", text);
    std::error_code ec;
    fs::remove_all(g_dir / "Profiles", ec);
}

}  // namespace

TEST("factory settings are the Sony PVM model") {
    const Settings s = FactorySettings();
    CHECK_EQ(s.model, (int)kModelPvm);
    CHECK_EQ(s.mask, 1);
    CHECK_EQ(s.maskSize, 3);
    CHECK_EQ(s.cable, 0);
    CHECK(s.beamMin < s.beamMax);
    CHECK(s.enabledAtStart);
}

TEST("every CRT model has a name, a description and valid values") {
    for (int m = kModelCustom; m < kModelCount; ++m) {
        CHECK(ModelName(m) != nullptr && ModelName(m)[0] != 0);
        CHECK(ModelDescription(m) != nullptr);
        if (m == kModelCustom) continue;
        Settings s;
        ApplyModel(s, m);
        CHECK_EQ(s.model, m);
        CHECK(s.mask >= 0 && s.mask <= 3);
        CHECK(s.maskSize == 2 || s.maskSize == 3 || s.maskSize == 4 || s.maskSize == 6);
        CHECK(s.beamMin <= s.beamMax);
        CHECK(s.gamma >= 1.8f && s.gamma <= 2.8f);
        CHECK(s.curve >= 0.0f && s.curve <= 1.0f);
    }
}

TEST("an unknown model becomes Custom and keeps the values") {
    Settings s;
    s.blur = 0.77f;
    ApplyModel(s, 99);
    CHECK_EQ(s.model, (int)kModelCustom);
    CHECK_NEAR(s.blur, 0.77, 1e-6);
    ApplyModel(s, -1);
    CHECK_EQ(s.model, (int)kModelCustom);
}

TEST("no phosphor.ini: built-in defaults") {
    std::error_code ec;
    fs::remove(g_dir / "phosphor.ini", ec);
    const Settings s = LoadSettings("game.exe");
    const Settings d;
    CHECK_EQ(s.sourceLines, d.sourceLines);
    CHECK_EQ(s.mask, d.mask);
    CHECK_NEAR(s.gamma, d.gamma, 1e-6);
}

TEST("phosphor.ini [default] values are read, with comments and any case") {
    UseIni("; Phosphor settings\n[Default]\nsource_lines = 240\nSCANLINE_STRENGTH=0.5 ; half\nmask_type=3\nmask_size=6\n"
           "mask_bgr=yes\ncable=3\ngamma=2.5\nphosphors=2\nscreen_curve=0.25\neven_lines=true\ndecimate_x=1\n"
           "line_average=off\npicture_shape=1\nenabled_at_start=0\n# other\n[app]\nsource_lines=999\n");
    const Settings s = LoadSettings("");
    CHECK_EQ(s.sourceLines, 240);
    CHECK_NEAR(s.scanStrength, 0.5, 1e-6);
    CHECK_EQ(s.mask, 3);
    CHECK_EQ(s.maskSize, 6);
    CHECK(s.maskBgr);
    CHECK_EQ(s.cable, 3);
    CHECK_NEAR(s.gamma, 2.5, 1e-6);
    CHECK_EQ(s.phosphors, 2);
    CHECK_NEAR(s.curve, 0.25, 1e-6);
    CHECK(s.evenLines);
    CHECK(s.decimateX);
    CHECK(!s.lineAverage);
    CHECK_EQ(s.aspect, 1);
    CHECK(!s.enabledAtStart);
}

TEST("values out of range are clamped, unreadable values ignored") {
    UseIni("[default]\nsource_lines=99999\nsource_width=-5\ngamma=abc\nblur=7\nglow=-1\ncable=12\nmask_type=9\n"
           "color_temperature=1000\nbrightness=10\nenabled_at_start=maybe\n");
    const Settings s = LoadSettings("");
    const Settings d;
    CHECK_EQ(s.sourceLines, 2160);
    CHECK_EQ(s.sourceWidth, 0);
    CHECK_NEAR(s.gamma, d.gamma, 1e-6);
    CHECK_NEAR(s.blur, 1.0, 1e-6);
    CHECK_NEAR(s.glow, 0.0, 1e-6);
    CHECK_EQ(s.cable, 4);
    CHECK_EQ(s.mask, 3);
    CHECK_NEAR(s.temperature, 5000.0, 1e-3);
    CHECK_NEAR(s.brightness, 2.0, 1e-6);
    CHECK_EQ(s.enabledAtStart, d.enabledAtStart);
}

TEST("a mask size of 5 becomes 4, and beam max is never below beam min") {
    UseIni("[default]\nmask_size=5\nbeam_min=0.5\nbeam_max=0.2\n");
    const Settings s = LoadSettings("");
    CHECK_EQ(s.maskSize, 4);
    CHECK_NEAR(s.beamMin, 0.5, 1e-6);
    CHECK_NEAR(s.beamMax, 0.5, 1e-6);
}

TEST("mask size: 8 is kept, a bigger or odd one becomes the size below") {
    const std::pair<const char*, int> sizes[] = {{"8", 8}, {"7", 6}, {"99", 8}, {"1", 2}, {"6", 6}};
    for (const auto& [text, want] : sizes) {
        UseIni(std::string("[default]\nmask_size=") + text + "\n");
        CHECK_EQ(LoadSettings("").maskSize, want);
    }
}

TEST("mask sizes fit the screen's height, whatever its width") {
    const int heights[] = {1080, 1440, 1600, 2160, 2880, 4320};
    const int want[][6] = {{2, 2, 2, 2, 3, 4}, {2, 2, 2, 3, 4, 6}, {2, 3, 3, 4, 6, 8}, {3, 4, 4, 6, 8, 8}};   // of 2, 3, 4 and 6 at 4K
    for (int size = 0; size < 4; ++size)
        for (int h = 0; h < 6; ++h) CHECK_EQ(FitMask(kMaskSizes[size], heights[h]), want[size][h]);
    CHECK_EQ(FitMask(3, 0), 3);
}

TEST("library presets fit the screen; the person's own presets stay as saved") {
    Preset p;
    p.look = FactorySettings();
    p.look.model = kModelCustom;
    p.look.maskSize = 6;
    Settings own, library;
    UsePresetOn(own, p, false, 1440);
    CHECK_EQ(own.maskSize, 6);
    CHECK(PresetInUse(own, p, {1440}));
    p.fitMask = true;
    UsePresetOn(library, p, false, 1440);
    CHECK_EQ(library.maskSize, 4);
    CHECK(PresetInUse(library, p, {1440}));
    CHECK(PresetInUse(library, p, {2160, 1440}));   // the game was on the second screen
    CHECK(PresetInUse(own, p, {1440}));     // picked before 0.55: still named
    CHECK(!PresetInUse(library, p, {2160}));
    CHECK(WritePreset(p).find("mask_size=6\n") != std::string::npos);   // shared as published
}

TEST("8 px mask: every pattern draws in the sample picture, with the light of the others") {
    SampleView v;
    v.width = 240; v.height = 144; v.pixelsPerLine = 9;
    for (int mask : {1, 2, 3}) {
        Settings s;
        s.mask = mask; s.maskStrength = 0.4f; s.maskHighlights = 0.0f; s.maskSize = 4;
        std::vector<uint32_t> four, eight;
        RenderSample(s, v, four);
        s.maskSize = 8;
        RenderSample(s, v, eight);
        CHECK(four != eight);
        double a = 0, b = 0;
        for (size_t i = 0; i < four.size(); ++i) a += (four[i] >> 8) & 255, b += (eight[i] >> 8) & 255;
        CHECK_NEAR(b / a, 1.0, 0.03);
    }
}

TEST("ultrawide: 480 lines keep square dots across a 32:9 screen, and a cable blurs no more than at 16:9") {
    Settings st;
    st.sourceLines = 480;
    st.cable = 3;
    const rt::PassParams wide = rt::MakeParamsFor(st, 5120, 1440, true, false), hd = rt::MakeParamsFor(st, 2560, 1440, true, false);
    CHECK_EQ(wide.srcW, 1707u);
    CHECK_EQ(rt::MakeParamsFor(st, 3440, 1440, true, false).srcW, 1147u);
    CHECK_NEAR(wide.signal.cable[0], hd.signal.cable[0], 1e-6);
    CHECK_NEAR(wide.signal.cable[1], hd.signal.cable[1], 1e-6);
    SampleView v;   // the sample picture blurs like the game
    v.width = 240; v.height = 144; v.pixelsPerLine = 9;
    std::vector<uint32_t> a, b;
    v.gameColumns = 1707;
    RenderSample(st, v, a);
    v.gameColumns = 853;
    RenderSample(st, v, b);
    CHECK(a == b);
    st.composite = 1;   // Real composite decodes with a fixed reach
    CHECK_EQ(rt::MakeParamsFor(st, 5120, 1440, true, false).srcW, 1280u);
    st = Settings();
    st.aspect = 1;      // a 4:3 game in the middle of an ultrawide screen
    const rt::PassParams mid = rt::MakeParamsFor(st, 5120, 1440, true, false);
    CHECK_EQ(mid.srcW, 640u);
    CHECK_NEAR(mid.crt.outRect[2], 1920.0, 1e-3);
}

TEST("old mask key (0.7 and older) maps to the new mask settings") {
    struct Case { const char* value; int mask, size; bool bgr; };
    for (const Case& c : {Case{"0", 0, 3, false}, Case{"1", 1, 3, false}, Case{"2", 1, 3, true}, Case{"3", 1, 2, false}}) {
        UseIni(std::string("[default]\nmask=") + c.value + "\n");
        const Settings s = LoadSettings("");
        CHECK_EQ(s.mask, c.mask);
        CHECK_EQ(s.maskSize, c.size);
        CHECK_EQ(s.maskBgr, c.bgr);
    }
}

TEST("a game's profile overrides the defaults, matched in any case") {
    UseIni("[default]\nsource_lines=480\nblur=0.3\n");
    Write(g_dir / "Profiles" / "retrogame.exe.ini", "[profile]\nsource_lines=224\n");
    const Settings game = LoadSettings("RetroGame.EXE");
    CHECK_EQ(game.sourceLines, 224);
    CHECK_NEAR(game.blur, 0.3, 1e-6);
    const Settings other = LoadSettings("other.exe");
    CHECK_EQ(other.sourceLines, 480);
}

TEST("games kept in phosphor.ini by 0.6 and older still load") {
    UseIni("[default]\nsource_lines=480\n[oldgame.exe]\nsource_lines=240\n");
    CHECK_EQ(LoadSettings("OldGame.exe").sourceLines, 240);
    // A profile file wins over the old section.
    Write(g_dir / "Profiles" / "oldgame.exe.ini", "[profile]\nsource_lines=360\n");
    CHECK_EQ(LoadSettings("oldgame.exe").sourceLines, 360);
}

TEST("a console in a multi-system emulator has its own look, else the emulator's (0.38)") {
    UseIni("[default]\nsource_lines=480\n");
    Write(g_dir / "Profiles" / "retroarch.exe.ini", "[profile]\nsource_lines=240\n");
    CHECK_EQ(LoadSettings("retroarch.exe@nes").sourceLines, 240);   // no NES look yet: RetroArch's
    Write(g_dir / "Profiles" / "retroarch.exe@nes.ini", "[profile]\nsource_lines=224\n");
    CHECK_EQ(LoadSettings("RetroArch.exe@nes").sourceLines, 224);
    CHECK_EQ(LoadSettings("retroarch.exe").sourceLines, 240);        // the emulator's own look is unchanged
    CHECK_EQ(LoadSettings("retroarch.exe@snes").sourceLines, 240);
    CHECK_EQ(LoadSettings("me@home.exe").sourceLines, 480);           // '@' in a program's own name: not a console
}

TEST("profiles folder can be moved with [paths] profiles=") {
    const fs::path elsewhere = g_dir / "elsewhere; with #";
    UseIni("[paths]\nprofiles=" + elsewhere.string() + "\n[default]\nsource_lines=480\n");
    CHECK_EQ(ProfilesDir(), elsewhere.string());
    Write(elsewhere / "moved.exe.ini", "[profile]\nsource_lines=200\n");
    CHECK_EQ(LoadSettings("moved.exe").sourceLines, 200);
    CHECK_EQ(ProfilePath("Moved.exe"), (elsewhere / "moved.exe.ini").string());
}

TEST("settings brought back from a copy can't point the profiles folder to another computer") {
    std::string dropped;
    for (const char* dir : {"\\\\pc\\share", "//pc/share", "\\/pc/share", "\\\\?\\UNC\\pc\\share", "\\??\\UNC\\pc\\share",
                            "\"\\\\pc\\share\"", "Profiles", "\\Profiles"}) {
        const std::string text = std::string("[app]\r\ntheme=1\r\n [ Paths ] \r\n Profiles = ") + dir + "\r\n[default]\r\nglow=0.5";
        CHECK_EQ(WithoutRemoteProfiles(text, dropped), std::string("[app]\r\ntheme=1\r\n [ Paths ] \r\n[default]\r\nglow=0.5"));
        CHECK_EQ(dropped, std::string(dir));
    }
    // Every line Phosphor could read counts, also a repeated key or section.
    UseIni(WithoutRemoteProfiles("[paths]\nprofiles=C:\\a\nprofiles=\\\\pc\\a\n[app]\n[PATHS]\nprofiles=\\\\pc\\b\n", dropped));
    CHECK_EQ(ReadIniValue("paths", "profiles"), std::string("C:\\a"));
    // A folder on a drive stays, and so does everything else.
    for (const char* text : {"[paths]\r\nprofiles=D:\\Games; old #1\\Profiles\r\n", "[paths]\nprofiles=\n", "",
                             "[app]\nprofiles=\\\\pc\\share\n"}) {
        CHECK_EQ(WithoutRemoteProfiles(text, dropped), std::string(text));
        CHECK_EQ(dropped, std::string());
    }
}

TEST("ReadIniValue reads one key of one section") {
    UseIni("[app]\noled_care = 0\n[hotkeys]\ntoggle=Ctrl+F5\n");
    CHECK_EQ(ReadIniValue("app", "oled_care"), std::string("0"));
    CHECK_EQ(ReadIniValue("hotkeys", "toggle"), std::string("Ctrl+F5"));
    CHECK_EQ(ReadIniValue("app", "missing"), std::string());
}

TEST("default shortcuts: Ctrl+F10, Ctrl+F11, Ctrl+F9") {
    UseIni("");
    const Hotkeys h = LoadHotkeys();
    CHECK_EQ(HotkeyName(h.toggle), std::string("Ctrl+F10"));
    CHECK_EQ(HotkeyName(h.mask), std::string("Ctrl+F11"));
    CHECK_EQ(HotkeyName(h.reload), std::string("Ctrl+F9"));
    CHECK_EQ(HotkeyName(h.compare), std::string("Ctrl+F6"));
    CHECK_EQ(HotkeyName(h.overlay), std::string("Ctrl+F12"));
    CHECK_EQ(HotkeyName(h.nextProfile), std::string("Ctrl+F3"));
    UseIni("[hotkeys]\nmask=Ctrl+F12\nreload=Ctrl+F3\n");   // chosen before 0.58: the new ones don't take their keys
    CHECK_EQ(LoadHotkeys().overlay, 0u);
    CHECK_EQ(LoadHotkeys().nextProfile, 0u);
}

TEST("shortcuts from phosphor.ini; bad ones keep the default") {
    UseIni("[hotkeys]\ntoggle=Alt+Shift+F2\nmask=Banana\nreload=ctrl+num5\ncompare=F4\n");
    const Hotkeys h = LoadHotkeys();
    CHECK_EQ(HotkeyName(h.toggle), std::string("Alt+Shift+F2"));
    CHECK_EQ(HotkeyName(h.mask), std::string("Ctrl+F11"));
    CHECK_EQ(HotkeyName(h.reload), std::string("Ctrl+Num5"));
    CHECK_EQ(HotkeyName(h.compare), std::string("F4"));
    UseIni("[hotkeys]\nmask=Ctrl+F6\n");   // from before 0.43: Hold to compare doesn't take its keys
    CHECK_EQ(HotkeyName(LoadHotkeys().mask), std::string("Ctrl+F6"));
    CHECK_EQ(LoadHotkeys().compare, 0u);
}

TEST("shortcuts: Open settings is Ctrl+F5, a cleared one stays cleared, and what is saved reads back") {
    UseIni("");
    CHECK_EQ(HotkeyName(LoadHotkeys().settings), std::string("Ctrl+F5"));
    UseIni("[hotkeys]\ntoggle=none\nmask=Ctrl+F5\n");
    Hotkeys h = LoadHotkeys();
    CHECK_EQ(h.toggle, 0u);
    CHECK_EQ(h.settings, 0u);   // taken by a shortcut chosen before 0.54
    h.toggle = ParseHotkey("Ctrl+Delete");
    h.settings = ParseHotkey("Alt+Backspace");
    h.reload = 0;
    std::string ini = "[hotkeys]\n";
    for (const auto& [key, value] : HotkeyValues(h)) ini += key + "=" + value + "\n";
    UseIni(ini);
    const Hotkeys back = LoadHotkeys();
    CHECK(HotkeyValues(back) == HotkeyValues(h));
    CHECK_EQ(back.toggle, h.toggle);
    CHECK_EQ(back.settings, h.settings);
    CHECK_EQ(back.reload, 0u);
}

TEST("shortcuts for the resolution's lines: Ctrl+= and Ctrl+-, unless another shortcut has those keys") {
    UseIni("");
    Hotkeys h = LoadHotkeys();
    CHECK_EQ(HotkeyName(h.moreLines), std::string("Ctrl+="));
    CHECK_EQ(HotkeyName(h.fewerLines), std::string("Ctrl+-"));
    std::set<unsigned> all;
    for (const auto& [key, value] : HotkeyValues(h)) CHECK(all.insert(ParseHotkey(value)).second);   // no two alike
    UseIni("[hotkeys]\nmask=Ctrl+-\nmore_lines=none\n");
    h = LoadHotkeys();
    CHECK_EQ(h.moreLines, 0u);
    CHECK_EQ(h.fewerLines, 0u);
}

TEST("a held shortcut: one line at once, more after 0.4 s, five at a time after 2 s, nothing after letting go") {
    rt::KeyRepeat k;
    int at[4] = {}, total = 0;
    for (int ms = 0; ms < 3000; ms += 10) {   // 100 frames a second
        total += k.Next(true, 7.0 + ms / 1000.0);
        if (ms == 0) at[0] = total;
        if (ms == 390) at[1] = total;
        if (ms == 1000) at[2] = total;
        if (ms == 1990) at[3] = total;
    }
    CHECK_EQ(at[0], 1);
    CHECK_EQ(at[1], 1);
    CHECK(at[2] >= 11 && at[2] <= 14);
    CHECK(at[3] >= 27 && at[3] <= 34);
    CHECK(total >= at[3] + 75 && total <= at[3] + 105);
    rt::KeyRepeat slow;   // as far in a game at 15 frames a second
    int far = 0;
    for (int i = 0; i < 45; ++i) far += slow.Next(true, 7.0 + i / 15.0);
    CHECK(std::abs(far - total) <= 10);
    CHECK(slow.Next(true, 60.0) <= 20);   // a game that stood still for a while
    CHECK_EQ(k.Next(false, 11.0), 0);
    CHECK_EQ(k.Next(true, 11.01), 1);
    CHECK_EQ(k.Next(true, 11.02), 0);
}

TEST("lines up and down: from any choice, within the limits, the width stays, 480i ends") {
    Settings s;
    s.sourceLines = 224; s.sourceWidth = 256;
    StepLines(s, 1);
    CHECK(ResolutionText(s, false) == L"256 \u00d7 225");
    StepLines(s, -1);
    CHECK_EQ(s.sourceLines, 224);
    StepLines(s, 5000);
    CHECK_EQ(s.sourceLines, kCustomLinesMax);
    StepLines(s, -5000);
    CHECK_EQ(s.sourceLines, kCustomLinesMin);
    s.sourceLines = 1080;   // from phosphor.ini: more never means fewer
    StepLines(s, 1);
    CHECK_EQ(s.sourceLines, 1080);
    StepLines(s, -1);
    CHECK_EQ(s.sourceLines, 1079);
    s.sourceLines = 480; s.interlaced = s.autoLines = true;
    StepLines(s, -1);
    CHECK(!s.interlaced && !s.autoLines && s.sourceLines == 479);
    for (int n : {1, -1, 5, -5}) CHECK(EventSteps(LinesEvent(n)) == n && (LinesEvent(n) & 0xffff) == kEventLines);
}

TEST("shortcut names round-trip through ParseHotkey") {
    for (const char* name : {"Ctrl+F10", "F1", "F24", "Alt+Shift+Num5", "Ctrl+PageUp", "Shift+;", "Ctrl+Alt+Shift+Z", "9",
                             "Ctrl+Num+", "Ctrl+ScrollLock", "Key200", "Ctrl+\\"}) {
        const unsigned code = ParseHotkey(name);
        CHECK(code != 0);
        CHECK_EQ(HotkeyName(code), std::string(name));
    }
    CHECK_EQ(ParseHotkey("Ctrl+F10"), 0x79u | (kModCtrl << 16));
    CHECK_EQ(ParseHotkey("  control + a "), (unsigned)'A' | (kModCtrl << 16));
}

TEST("shortcuts that are not understood give 0") {
    for (const char* bad : {"", "Ctrl+", "F0", "F25", "Banana", "Ctrl+Banana", "Key0", "Key999", "Win+F1"}) CHECK_EQ(ParseHotkey(bad), 0u);
    CHECK_EQ(HotkeyName(0), std::string());
}

TEST("anti-cheat: online games known by name") {
    CHECK_EQ(DetectAntiCheat(L"C:\\Games\\CS2.exe", {}, {}), std::wstring(L"Valve Anti-Cheat"));
    CHECK_EQ(DetectAntiCheat(L"valorant.exe", {}, {}), std::wstring(L"Riot Vanguard"));
}

TEST("anti-cheat: loaded modules and files beside the game") {
    CHECK_EQ(DetectAntiCheat(L"game.exe", {L"C:\\Windows\\System32\\d3d11.dll", L"C:\\G\\EasyAntiCheat_x64.dll"}, {}),
             std::wstring(L"Easy Anti-Cheat"));
    CHECK_EQ(DetectAntiCheat(L"game.exe", {}, {L"D:\\G\\readme.txt", L"D:\\G\\BEService_x64.exe"}), std::wstring(L"BattlEye"));
    CHECK_EQ(DetectAntiCheat(L"game.exe", {L"C:\\G\\mygame_anticheat.dll"}, {}), std::wstring());   // prefix only
    CHECK_EQ(DetectAntiCheat(L"game.exe", {L"C:\\G\\AntiCheat.dll"}, {}), std::wstring(L"anti-cheat"));
}

TEST("anti-cheat: single-player games are not flagged") {
    CHECK_EQ(DetectAntiCheat(L"C:\\Emu\\retroarch.exe", {L"C:\\Windows\\System32\\vulkan-1.dll", L"C:\\Emu\\reshade.dll"},
                             {L"C:\\Emu\\cores", L"C:\\Emu\\retroarch.cfg"}), std::wstring());
}

// Last: the filter reads its settings once per game, like in a real game.
TEST("4:3 picture with even lines: side bars, whole screen rows per line, picture centered") {
    UseIni("[default]\npicture_shape=1\nsource_lines=240\neven_lines=1\nmask_type=2\nmask_size=4\nmask_bgr=1\n[app]\noled_care=0\n");
    rt::EnsureSettings();
    CHECK(rt::Active());
    const rt::PassParams p = rt::MakeParams(1920, 1080, true, false);
    CHECK_NEAR(p.signal.inRect[0], 0.125, 1e-6);
    CHECK_NEAR(p.signal.inRect[2], 0.75, 1e-6);
    CHECK_NEAR(p.signal.inRect[3], 1.0, 1e-6);
    CHECK_EQ(p.srcH, 240u);
    CHECK_EQ(p.srcW, 320u);
    CHECK_NEAR(p.crt.outRect[3], 960, 1e-3);   // 4 screen rows per line
    CHECK_NEAR(p.crt.outRect[2], 1280, 1e-3);
    CHECK_NEAR(p.crt.outRect[0], 320, 1e-3);
    CHECK_NEAR(p.crt.outRect[1], 60, 1e-3);
    CHECK_EQ(p.crt.maskType, 2);
    CHECK_EQ(p.crt.maskSize, 4 | 16);
    CHECK_EQ(p.crt.encodeSrgb, 1);
    CHECK_EQ(p.signal.decodeSrgb, 0);
    // A tall window gets bars above and below instead.
    const rt::PassParams tall = rt::MakeParams(1000, 1000, false, true);
    CHECK_NEAR(tall.signal.inRect[1], 0.125, 1e-6);
    CHECK_NEAR(tall.signal.inRect[3], 0.75, 1e-6);
    CHECK_EQ(tall.signal.decodeSrgb, 1);
}

// ---------------------------------------------------------------- Truer CRT: mask, dither, levels, vertical games

TEST("black level, video levels and vertical game: off by default, read and clamped") {
    UseIni("[default]\nsource_lines=240\n");
    Settings d = LoadSettings("game.exe");
    CHECK_NEAR(d.blackLevel, 0.0, 1e-9);
    CHECK_EQ(d.videoLevels, 0);
    CHECK(!d.verticalGame);
    UseIni("[default]\nblack_level=0.04\nvideo_levels=1\nvertical_game=1\n");
    Settings s = LoadSettings("game.exe");
    CHECK_NEAR(s.blackLevel, 0.04, 1e-6);
    CHECK_EQ(s.videoLevels, 1);
    CHECK(s.verticalGame);
    UseIni("[default]\nblack_level=0.9\nvideo_levels=7\n");
    Settings c = LoadSettings("game.exe");
    CHECK_NEAR(c.blackLevel, 0.1, 1e-6);
    CHECK_EQ(c.videoLevels, 1);
    // A model never changes them.
    Settings m = s;
    ApplyModel(m, kModelConsumer);
    CHECK_NEAR(m.blackLevel, 0.04, 1e-6);
    CHECK(m.verticalGame);
}

TEST("mask per color: a bright color keeps the mask in its dim channels, light is kept and never clips") {
    const float avg = 1.0f / 3.0f;
    // A bright orange: red 0.9, green 0.3, full mask strength, no "mask in highlights".
    const float redLit = MaskedChannel(0.9f, 1, 1, 0, avg), redOff = MaskedChannel(0.9f, 0, 1, 0, avg);
    const float greenLit = MaskedChannel(0.3f, 1, 1, 0, avg), greenOff = MaskedChannel(0.3f, 0, 1, 0, avg);
    CHECK(redLit <= 1.0f + 1e-5f);                                   // red spreads instead of clipping
    CHECK_NEAR((redLit + 2 * redOff) / 3, 0.9, 1e-5);                // and keeps its light
    CHECK_NEAR(greenLit, 0.9, 1e-5);                                 // green keeps its full mask:
    CHECK_NEAR(greenOff, 0.0, 1e-6);                                 // lit stripe x3, others dark
    // Before (one limit from the brightest channel) green's mask was almost gone: strength 0.15.
    CHECK(greenLit - greenOff > 0.8f);
    // White still clips nowhere and stays white on average.
    CHECK_NEAR((MaskedChannel(1, 1, 1, 0, avg) + 2 * MaskedChannel(1, 0, 1, 0, avg)) / 3, 1.0, 1e-5);
    // Full "mask in highlights" keeps the full mask even near white (the roll-off brings it back later).
    CHECK_NEAR(MaskedChannel(0.9f, 0, 1, 1, avg), 0.0, 1e-6);
}

// ---------------------------------------------------------------- 0.35: soft stripes

// One channel's hard and soft stripes over a mask period of w pixels (red of the grille, crt.frag stripes()).
static void RedStripes(int w, std::vector<float>& hard, std::vector<float>& soft) {
    hard.assign(w, 0.0f);
    for (int i = 0; i < w; ++i) hard[i] = w == 2 ? (i == 0) : w == 3 ? (i == 0) : w == 4 ? (i < 2) : (i < 2);
    soft.assign(w, 0.0f);
    for (int i = 0; i < w; ++i) soft[i] = 0.5f * hard[i] + 0.25f * (hard[(i + w - 1) % w] + hard[(i + 1) % w]);
}

TEST("soft stripes: light is kept, nothing passes white, and the light falls off from the lit stripe") {
    for (int w : {2, 3, 4, 6}) {
        std::vector<float> hard, soft;
        RedStripes(w, hard, soft);
        const float avg = (w == 2 || w == 4) ? 0.5f : 1.0f / 3.0f, peak = w >= 4 ? 0.75f : 0.5f;
        float softMax = 0.0f;
        for (float v : soft) softMax = std::max(softMax, v);
        CHECK_NEAR(softMax, peak, 1e-6);                     // the peak the shaders use
        for (float c : {0.05f, 0.3f, 0.6f, 0.9f, 1.0f})
            for (float strength : {0.3f, 0.7f, 1.0f})
                for (float hl : {0.0f, 0.5f}) {
                    float sum = 0.0f, top = 0.0f;
                    for (int i = 0; i < w; ++i) {
                        const float v = MaskedChannelSoft(c, hard[i], soft[i], peak, strength, hl, avg);
                        sum += v;
                        top = std::max(top, v);
                    }
                    CHECK_NEAR(sum / w, c, 1e-5);           // the channel keeps its light
                    if (hl == 0.0f) CHECK(top <= 1.0f + 1e-5f);   // and never passes white
                }
    }
    // A dim channel needs no room: exactly the hard mask.
    std::vector<float> hard, soft;
    RedStripes(6, hard, soft);
    for (int i = 0; i < 6; ++i)
        CHECK_NEAR(MaskedChannelSoft(0.2f, hard[i], soft[i], 0.75f, 1, 0, 1.0f / 3), MaskedChannel(0.2f, hard[i], 1, 0, 1.0f / 3), 1e-6);
    // Full "mask in highlights" keeps the hard mask as it is.
    for (int i = 0; i < 6; ++i)
        CHECK_NEAR(MaskedChannelSoft(0.9f, hard[i], soft[i], 0.75f, 1, 1, 1.0f / 3), MaskedChannel(0.9f, hard[i], 1, 1, 1.0f / 3), 1e-6);
    // A bright channel (6 px: R R . . . .): the even fill lights every dark pixel alike; soft stripes light the
    // pixels next to the lit pair more than the far ones, and keep the far ones darker than the even fill.
    float hardV[6], softV[6];
    for (int i = 0; i < 6; ++i) {
        hardV[i] = MaskedChannel(0.8f, hard[i], 1, 0, 1.0f / 3);
        softV[i] = MaskedChannelSoft(0.8f, hard[i], soft[i], 0.75f, 1, 0, 1.0f / 3);
    }
    CHECK_NEAR(hardV[2], hardV[3], 1e-6);
    CHECK(softV[2] > softV[3] + 0.1f);
    CHECK(softV[3] < hardV[3] - 0.05f);
}

TEST("soft stripes: off by default, read from the file, saved in presets, sent to the game; models turn it off") {
    UseIni("[default]\nsource_lines=240\n");
    CHECK(!LoadSettings("game.exe").maskSoft);
    UseIni("[default]\nmask_soft=1\n");
    Settings s = LoadSettings("game.exe");
    CHECK(s.maskSoft);
    CHECK(FromLive(ToLive(s)).maskSoft);
    const std::string text = WritePreset(MakePreset(s, "Soft", "", "", "0.35.0"));
    CHECK(text.find("mask_soft=1\n") != std::string::npos);
    const PresetRead r = ReadPreset(text, "0.35.0");
    CHECK(r.ok() && r.preset.look.maskSoft);
    Settings m = s;
    ApplyModel(m, kModelPvm);
    CHECK(!m.maskSoft);
    Settings t;
    CopyPageValues(kPageScreen, s, t);
    CHECK(t.maskSoft);
}

TEST("soft stripes: change a bright grille picture, and only the grille") {
    SampleView v;
    v.width = 240; v.height = 120; v.pixelsPerLine = 4.5;
    for (int mask : {1, 2, 3}) {
        Settings s;
        s.mask = mask; s.maskSize = 6; s.maskStrength = 1.0f; s.maskHighlights = 0.0f; s.brightness = 1.3f;
        std::vector<uint32_t> a, b;
        RenderSample(s, v, a);
        s.maskSoft = true;
        RenderSample(s, v, b);
        if (mask == 1) CHECK(a != b);
        else CHECK(a == b);
    }
}

TEST("vertical game: both passes work on the transposed frame") {
    Settings st;
    st.sourceLines = 240;
    st.aspect = 1;   // 4:3, on its side for a vertical game: a 3:4 picture in the middle of the screen
    st.verticalGame = true;
    const rt::PassParams p = rt::MakeParamsFor(st, 1920, 1080, true, false);
    CHECK_EQ(p.signal.transpose, 1);
    CHECK_EQ(p.crt.transpose, 1);
    CHECK_NEAR(p.crt.outW, 1080, 1e-6);   // transposed screen
    CHECK_NEAR(p.crt.outH, 1920, 1e-6);
    CHECK_NEAR(p.signal.inW, 1080, 1e-6);
    CHECK_NEAR(p.signal.inH, 1920, 1e-6);
    // On the transposed frame (1080 x 1920) a 4:3 picture has bars above and below: on screen, side bars.
    CHECK_NEAR(p.signal.inRect[0], 0.0, 1e-9);
    CHECK_NEAR(p.signal.inRect[3], 1080.0 / (4.0 / 3.0) / 1920.0, 1e-6);
    CHECK_EQ(p.srcH, 240u);   // 240 lines across the screen
    CHECK_EQ(p.srcW, 320u);
    st.verticalGame = false;
    const rt::PassParams q = rt::MakeParamsFor(st, 1920, 1080, true, false);
    CHECK_EQ(q.signal.transpose, 0);
    CHECK_EQ(q.crt.transpose, 0);
    CHECK_NEAR(q.crt.outW, 1920, 1e-6);
}

TEST("dither step follows the back buffer; black level and limited range reach the signal pass") {
    Settings st;
    st.blackLevel = 0.03f;
    st.videoLevels = 1;
    const rt::PassParams p8 = rt::MakeParamsFor(st, 1920, 1080, true, false, 8);
    const rt::PassParams p10 = rt::MakeParamsFor(st, 1920, 1080, true, false, 10);
    CHECK_NEAR(p8.crt.ditherStep, 1.0 / 255.0, 1e-9);
    CHECK_NEAR(p10.crt.ditherStep, 1.0 / 1023.0, 1e-9);
    CHECK_NEAR(p8.signal.black, 0.03, 1e-6);
    CHECK_EQ(p8.signal.limited, 1);
    st.videoLevels = 0;
    st.blackLevel = 0.5f;   // clamped
    const rt::PassParams pf = rt::MakeParamsFor(st, 1920, 1080, true, false);
    CHECK_EQ(pf.signal.limited, 0);
    CHECK_NEAR(pf.signal.black, 0.1, 1e-6);
}

// ---------------------------------------------------------------- 0.25: HDR output

TEST("HDR output: off by default, read from the file, sent to the game, and a model never changes it") {
    UseIni("[default]\nsource_lines=240\n");
    CHECK(!LoadSettings("game.exe").hdrOutput);
    UseIni("[default]\nhdr_output=1\n");
    Settings s = LoadSettings("game.exe");
    CHECK(s.hdrOutput);
    CHECK(FromLive(ToLive(s)).hdrOutput);
    s.hdrOutput = false;
    CHECK(!FromLive(ToLive(s)).hdrOutput);
    Settings m;
    m.hdrOutput = true;
    ApplyModel(m, kModelConsumer);
    CHECK(m.hdrOutput);
}

TEST("HDR output: headroom is peak over paper white, 1 to 8, and 1 when unknown") {
    CHECK_NEAR(rt::HdrHeadroom(1000.0f, 200.0f), 5.0, 1e-6);
    CHECK_NEAR(rt::HdrHeadroom(400.0f, 203.0f), 400.0 / 203.0, 1e-5);
    CHECK_NEAR(rt::HdrHeadroom(150.0f, 203.0f), 1.0, 1e-9);     // a dim display: no headroom, never below white
    CHECK_NEAR(rt::HdrHeadroom(10000.0f, 80.0f), 8.0, 1e-9);    // capped
    CHECK_NEAR(rt::HdrHeadroom(0.0f, 203.0f), 1.0, 1e-9);
    CHECK_NEAR(rt::HdrHeadroom(1000.0f, 0.0f), 1.0, 1e-9);
}

TEST("HDR output: the CRT pass writes scRGB at paper white with the display's headroom (ditherStep carries it)") {
    Settings st;
    rt::PassParams p = rt::MakeParamsFor(st, 1920, 1080, true, true, 8);
    CHECK_EQ(p.crt.encodeSrgb, 1);
    rt::ApplyHdrOutput(p, 240.0f, 960.0f);
    CHECK_EQ(p.crt.encodeSrgb, 2 + 240);       // crt.frag: HDR output, paper white 240 nits
    CHECK_NEAR(p.crt.ditherStep, 4.0, 1e-6);   // crt.frag reads the headroom here in HDR
    CHECK_EQ(p.signal.decodeSrgb, 1);          // left as MakeParams set it (UNORM views: the shader decodes)
    rt::PassParams q = rt::MakeParamsFor(st, 1920, 1080, true, true, 8);
    rt::ApplyHdrOutput(q, 0.0f, 0.0f);         // unknown: the HDR reference white, no headroom
    CHECK_EQ(q.crt.encodeSrgb, 2 + 203);
    CHECK_NEAR(q.crt.ditherStep, 1.0, 1e-9);
    rt::ApplyHdrOutput(q, 2000.0f, 1000.0f);   // paper white kept in 80..480 nits
    CHECK_EQ(q.crt.encodeSrgb, 2 + 480);
}

// ---------------------------------------------------------------- 0.44: games in their own HDR, corner focus

TEST("HDR games: what a picture holds, from its format, its color space, the screen and the user's answer") {
    using namespace dx;
    auto kind = [](PixelKind p, bool known, int space, bool display, int answer = 0) {
        HdrClues c;
        c.pixels = p; c.known = known; c.space = space; c.displayHdr = display; c.answer = answer;
        return GameHdrKind(c);
    };
    CHECK(kind(PixelKind::k8Bit, false, 0, true) == HdrKind::kSdr);
    // 10 bits: the game's color space decides; the display and the answer only when that isn't known.
    CHECK(kind(PixelKind::k10Bit, true, 0, true, 1) == HdrKind::kSdr);
    CHECK(kind(PixelKind::k10Bit, true, 12, false, 2) == HdrKind::kHdr10);
    CHECK(kind(PixelKind::k10Bit, true, 1, true) == HdrKind::kOther);
    CHECK(kind(PixelKind::k10Bit, false, 0, false) == HdrKind::kSdr);
    CHECK(kind(PixelKind::k10Bit, false, 0, true) == HdrKind::kAsk);   // never guessed
    CHECK(kind(PixelKind::k10Bit, false, 0, true, 1) == HdrKind::kHdr10);
    CHECK(kind(PixelKind::k10Bit, false, 0, true, 2) == HdrKind::kSdr);
    // Float: scRGB on an HDR screen, whatever its color space was left at; HDR10 in float isn't handled.
    CHECK(kind(PixelKind::kFloat, false, 0, true) == HdrKind::kScRgb);
    CHECK(kind(PixelKind::kFloat, true, 1, true) == HdrKind::kScRgb);
    CHECK(kind(PixelKind::kFloat, true, 12, true) == HdrKind::kOther);
    CHECK(kind(PixelKind::kFloat, true, 1, false) == HdrKind::kOther);
    CHECK(kind(PixelKind::kOther, true, 0, true) == HdrKind::kOther);
}

TEST("HDR games: the passes get the game's format, its normal white and the screen's headroom") {
    Settings st;
    st.videoLevels = 1;
    st.phosphors = 1;
    st.temperature = 7000;
    const rt::PassParams sdr = rt::MakeParamsFor(st, 1920, 1080, true, true, 10);
    rt::PassParams p = sdr;
    rt::ApplyGameHdr(p, true, 250.0f, 1000.0f);
    CHECK_EQ(p.signal.decodeSrgb, 2);
    CHECK_EQ(p.signal.whiteNits, 250);
    CHECK_EQ(p.signal.limited, 0);
    CHECK_EQ(p.crt.encodeSrgb, 2 + 250 + 2048);
    CHECK_NEAR(p.crt.ditherStep, 4.0, 1e-6);
    // White light stays the white the look asks for: the matrix rows only moved to BT.2020.
    double before[3], after[3];
    const float* a[3] = {sdr.signal.row0, sdr.signal.row1, sdr.signal.row2};
    const float* b[3] = {p.signal.row0, p.signal.row1, p.signal.row2};
    for (int r = 0; r < 3; ++r) {
        before[r] = a[r][0] + a[r][1] + a[r][2];
        after[r] = b[r][0] + b[r][1] + b[r][2];
    }
    CHECK_NEAR(after[0], 0.627404 * before[0] + 0.329283 * before[1] + 0.043313 * before[2], 1e-4);
    CHECK_NEAR(after[2], 0.016391 * before[0] + 0.088013 * before[1] + 0.895595 * before[2], 1e-4);
    p = sdr;
    rt::ApplyGameHdr(p, false, 20.0f, 0.0f);   // kept in 80..480 nits; no headroom known
    CHECK_EQ(p.signal.decodeSrgb, 3);
    CHECK_EQ(p.crt.encodeSrgb, 2 + 80 + 1024);
    CHECK_NEAR(p.crt.ditherStep, 1.0, 1e-9);
}

TEST("HDR games and corner focus: settings are kept, sent to the game, reset with their page, and written to go back") {
    UseIni("[default]\nhdr_output=1\nhdr_game=2\nhdr_white=300\ncorner_focus=0.4\n");
    Settings s = LoadSettings("game.exe");
    CHECK_EQ(s.hdrGame, 2);
    CHECK_NEAR(s.hdrWhite, 300.0, 1e-6);
    CHECK_NEAR(s.cornerFocus, 0.4, 1e-6);
    const Settings live = FromLive(ToLive(s));
    CHECK_EQ(live.hdrGame, 2);
    CHECK_NEAR(live.hdrWhite, 300.0, 1e-6);
    CHECK_NEAR(live.cornerFocus, 0.4, 1e-6);
    const Settings base;
    CHECK(!SamePageValues(s, base));
    CopyPageValues(kPagePicture, base, s);
    CopyPageValues(kPageColor, base, s);
    CopyPageValues(kPageTube, base, s);
    CHECK_EQ(s.hdrGame, 0);
    CHECK_NEAR(s.hdrWhite, 203.0, 1e-6);
    CHECK_NEAR(s.cornerFocus, 0.0, 1e-9);
    CHECK(s.hdrOutput);   // its switch isn't on a page (0.58)
    s.hdrOutput = false;
    // Written even when unchanged: a game set back to them must not take over the default settings' values.
    int written = 0;
    for (const auto& [key, value] : SettingsValues(s))
        if ((key == "hdr_game" && value == "0") || (key == "hdr_white" && value == "203") || (key == "hdr_output" && value == "0")) ++written;
    CHECK_EQ(written, 3);
    UseIni("[default]\nhdr_game=7\nhdr_white=5\ncorner_focus=9\n");   // out of range
    s = LoadSettings("game.exe");
    CHECK_EQ(s.hdrGame, kHdrGameCopy);
    CHECK_NEAR(s.hdrWhite, 80.0, 1e-6);
    CHECK_NEAR(s.cornerFocus, 1.0, 1e-6);
}

TEST("corner focus travels with misconvergence in one value, and presets carry it") {
    CHECK_NEAR(PackConvergence(0.0f, 0.0f), 0.0, 1e-9);
    CHECK_NEAR(PackConvergence(0.35f, 0.0f), 0.35, 1e-6);   // as before 0.44
    for (float conv : {0.0f, 0.25f, 1.0f})
        for (float focus : {0.01f, 0.5f, 1.0f}) {
            const float v = PackConvergence(conv, focus);   // crt.frag's cornerFocus() and misconvergence()
            CHECK_NEAR(std::floor(v * 0.5f) * 0.01f, focus, 1e-4);
            CHECK_NEAR(v - 2.0f * std::floor(v * 0.5f), conv, 1e-4);
        }
    Settings s = FactorySettings();
    CHECK(WritePreset(MakePreset(s, "x", "", "", "0.44.0")).find("corner_focus") == std::string::npos);   // files as before 0.44
    s.cornerFocus = 0.6f;
    CHECK(PresetHasShape(s));
    CHECK_NEAR(MakePreset(s, "x", "", "", "0.44.0").look.cornerFocus, 0.6, 1e-6);
}

TEST("HDR games: a float pixel's brightness for the search for black bars") {
    const uint16_t black[3] = {0, 0, 0}, white[3] = {0x3c00, 0, 0}, quarter[3] = {0, 0x3400, 0}, bright[3] = {0, 0, 0x4a00},
                   negative[3] = {0xbc00, 0, 0};
    CHECK_EQ((int)rt::LevelFloat(black), 0);
    CHECK_EQ((int)rt::LevelFloat(white), 255);
    CHECK_EQ((int)rt::LevelFloat(quarter), 127);
    CHECK_EQ((int)rt::LevelFloat(bright), 255);
    CHECK_EQ((int)rt::LevelFloat(negative), 0);
}

// ---------------------------------------------------------------- 0.16: video players and the Auto picture shape

TEST("video players share the [video] look over the video factory settings, apart from [default]") {
    UseIni("[default]\nsource_lines=240\nblur=0.6\n[video]\nsource_lines=576\n");
    Write(g_dir / "players.txt", "# players\n133000000000000000\tC:\\Players\\MPV.exe\tmpv\n"
                                 "133000000000000001\tC:\\Players\\vlc.exe\tVLC\n");
    CHECK(IsVideoPlayer("mpv.exe"));
    CHECK(IsVideoPlayer("VLC.EXE"));
    CHECK(!IsVideoPlayer("game.exe"));
    CHECK(!IsVideoPlayer(""));
    const Settings video = LoadSettings("mpv.exe");
    const Settings factory = VideoFactorySettings();
    CHECK_EQ(video.sourceLines, 576);                    // from [video]
    CHECK_NEAR(video.blur, factory.blur, 1e-6);          // not from [default]
    CHECK_EQ(video.aspect, rt::kShapeAuto);
    CHECK_EQ(video.model, (int)kModelTrinitron);
    CHECK_EQ(LoadSettings("game.exe").sourceLines, 240); // games keep [default]
    CHECK_EQ(LoadVideoSettings().sourceLines, 576);
    std::error_code ec;
    fs::remove(g_dir / "players.txt", ec);
    CHECK(!IsVideoPlayer("mpv.exe"));
}

TEST("a listed player stays unfiltered unless the Videos tab and the players switch are on") {
    Write(g_dir / "players.txt", "133000000000000000\tC:\\Players\\mpv.exe\tmpv\n");
    UseIni("[video]\nenabled_at_start=1\n");
    CHECK(!VideoPlayersActive());                          // off by default
    CHECK(!LoadSettings("mpv.exe").enabledAtStart);
    UseIni("[app]\nvideos=1\n[video]\nenabled_at_start=1\n");
    CHECK(VideoPlayersActive());                           // the players switch is on unless turned off
    CHECK(LoadSettings("mpv.exe").enabledAtStart);
    UseIni("[app]\nvideos=1\nvideo_players=0\n[video]\nenabled_at_start=1\n");
    CHECK(!VideoPlayersActive());
    CHECK(!LoadSettings("mpv.exe").enabledAtStart);
    CHECK(LoadVideoSettings().enabledAtStart);             // the saved look itself is kept
    std::error_code ec;
    fs::remove(g_dir / "players.txt", ec);
}

TEST("picture_shape 3 (Auto) and 4 (Stretch to 4:3) are read; out of range is clamped") {
    UseIni("[default]\npicture_shape=3\n");
    CHECK_EQ(LoadSettings("x.exe").aspect, 3);
    UseIni("[default]\npicture_shape=9\n");
    CHECK_EQ(LoadSettings("x.exe").aspect, 4);
}

TEST("Stretch to 4:3: same height and lines, 4:3 wide; widescreen and vertical pictures are left alone") {
    Settings st;
    st.sourceLines = 200;
    st.aspect = rt::kShapeStretch;
    auto out = [&](uint32_t w, uint32_t h) { return rt::MakeParamsFor(st, w, h, true, false); };
    // DOS 320 x 200 filling its frame: 1600 x 1000 becomes 1333 x 1000 in the middle; the input stays the whole frame.
    const rt::PassParams dos = out(1600, 1000);
    CHECK_NEAR(dos.crt.outRect[3], 1000, 1e-2);
    CHECK_NEAR(dos.crt.outRect[2], 4000.0 / 3, 1e-2);
    CHECK_NEAR(dos.crt.outRect[0], (1600 - 4000.0 / 3) / 2, 1e-2);
    CHECK_NEAR(dos.signal.inRect[2], 1.0, 1e-6);
    CHECK_EQ(dos.srcW, 320u);   // the game's own columns
    // SNES 256 x 224 with no room to grow wider: smaller, still 4:3 and in the middle.
    const rt::PassParams snes = out(1024, 896);
    CHECK_NEAR(snes.crt.outRect[2], 1024, 1e-2);
    CHECK_NEAR(snes.crt.outRect[3], 768, 1e-2);
    CHECK_NEAR(snes.crt.outRect[1], 64, 1e-2);
    CHECK_NEAR(out(1536, 896).crt.outRect[2], 896 * 4.0 / 3, 1e-2);   // CPS-2, 384 x 224
    CHECK_NEAR(out(1920, 1080).crt.outRect[2], 1920, 1e-2);           // widescreen
    CHECK_NEAR(out(900, 1200).crt.outRect[3], 1200, 1e-2);            // a vertical game
    st.verticalGame = true;                                            // on its side: 3:4 on the screen
    CHECK_NEAR(out(1000, 1600).crt.outRect[2], 4000.0 / 3, 1e-2);
}

namespace {
// kProbeLines columns of height h and rows of width w: picture (level 200) inside bars of barY / barX pixels.
struct Probe {
    std::vector<uint8_t> cols, rows;
    Probe(uint32_t w, uint32_t h, uint32_t barX, uint32_t barY, uint8_t picture = 200) {
        cols.assign((size_t)rt::kProbeLines * h, 0);
        rows.assign((size_t)rt::kProbeLines * w, 0);
        for (uint32_t i = 0; i < rt::kProbeLines; ++i) {
            const uint32_t x = rt::ProbePos(i, w), y = rt::ProbePos(i, h);
            const bool colIn = x >= barX && x < w - barX, rowIn = y >= barY && y < h - barY;
            for (uint32_t k = 0; k < h; ++k) cols[(size_t)i * h + k] = colIn && k >= barY && k < h - barY ? picture : 0;
            for (uint32_t k = 0; k < w; ++k) rows[(size_t)i * w + k] = rowIn && k >= barX && k < w - barX ? picture : 0;
        }
    }
};
}  // namespace

TEST("bar finder: letterbox and pillarbox found after repeated probes, the picture grows back fast") {
    rt::BarFinder f;
    double r[4];
    const Probe letterbox(1920, 1080, 0, 140);
    for (int i = 0; i < 5; ++i) f.Feed(1920, 1080, letterbox.cols.data(), letterbox.rows.data());
    f.Rect(1920, 1080, r);
    CHECK_NEAR(r[3], 1.0, 1e-9);                         // 5 probes: not yet
    f.Feed(1920, 1080, letterbox.cols.data(), letterbox.rows.data());
    f.Rect(1920, 1080, r);
    CHECK_NEAR(r[1], 140.0 / 1080, 1e-9);                // 6th: bars in use
    CHECK_NEAR(r[3], 800.0 / 1080, 1e-9);
    CHECK_NEAR(r[0], 0.0, 1e-9);
    // A 4:3 picture in the middle (pillarbox): side bars of 240 pixels.
    const Probe pillar(1920, 1080, 240, 0);
    for (int i = 0; i < 6; ++i) f.Feed(1920, 1080, pillar.cols.data(), pillar.rows.data());
    f.Rect(1920, 1080, r);
    CHECK_NEAR(r[0], 240.0 / 1920, 1e-9);
    CHECK_NEAR(r[1], 0.0, 1e-9);                          // the picture grew in height: already back
    // Back to a full picture: 2 probes are enough to grow.
    const Probe full(1920, 1080, 0, 0);
    f.Feed(1920, 1080, full.cols.data(), full.rows.data());
    f.Feed(1920, 1080, full.cols.data(), full.rows.data());
    f.Rect(1920, 1080, r);
    CHECK_NEAR(r[0], 0.0, 1e-9);
    CHECK_NEAR(r[2], 1.0, 1e-9);
    // Another frame size: the whole frame until probes of that size come in.
    f.Rect(1280, 720, r);
    CHECK_NEAR(r[2], 1.0, 1e-9);
}

TEST("bar finder: dark frames, one-sided dark areas and tiny bars change nothing") {
    rt::BarFinder f;
    double r[4];
    const Probe black(1280, 720, 0, 0, 0);                // a black frame (fade): no answer
    for (int i = 0; i < 20; ++i) f.Feed(1280, 720, black.cols.data(), black.rows.data());
    f.Rect(1280, 720, r);
    CHECK_NEAR(r[3], 1.0, 1e-9);
    CHECK_EQ(rt::BarFinder::Bar(black.cols.data(), 720), -1);
    // Dark only at the top of the picture (a night sky): bars are taken as equal, the narrower side wins -> none.
    Probe sky(1280, 720, 0, 0);
    for (uint32_t i = 0; i < rt::kProbeLines; ++i)
        for (uint32_t k = 0; k < 200; ++k) sky.cols[(size_t)i * 720 + k] = 0;
    CHECK_EQ(rt::BarFinder::Bar(sky.cols.data(), 720), 0);
    // Bars under 1 % of the height are no bars; a "picture" under a quarter of the frame isn't believed.
    const Probe thin(1280, 720, 0, 5);
    CHECK_EQ(rt::BarFinder::Bar(thin.cols.data(), 720), 0);
    const Probe tiny(1280, 720, 0, 300);
    CHECK_EQ(rt::BarFinder::Bar(tiny.cols.data(), 720), -1);
    // Noise below the dark threshold in the bars still counts as black.
    Probe noisy(1280, 720, 0, 90);
    for (auto& v : noisy.cols) if (v == 0) v = 20;
    CHECK_EQ(rt::BarFinder::Bar(noisy.cols.data(), 720), 90);
    // Changing bars that never repeat (a flickering scene) are never used.
    for (int i = 0; i < 12; ++i) {
        const Probe flicker(1280, 720, 0, i % 2 ? 60 : 120);
        f.Feed(1280, 720, flicker.cols.data(), flicker.rows.data());
    }
    f.Rect(1280, 720, r);
    CHECK_NEAR(r[3], 1.0, 1e-9);
}

TEST("bar finder: a found picture size holds through dark scenes, subtitles and player controls (0.31)") {
    rt::BarFinder f;
    double r[4];
    const Probe film(1920, 1080, 0, 140);
    for (int i = 0; i < 6; ++i) f.Feed(1920, 1080, film.cols.data(), film.rows.data());
    f.Rect(1920, 1080, r);
    CHECK_NEAR(r[1], 140.0 / 1080, 1e-9);
    // Subtitles or a player's control bar in the bottom bar only: the size stays.
    Probe subs(1920, 1080, 0, 140);
    for (uint32_t i = 0; i < rt::kProbeLines; ++i)
        for (uint32_t k = 1080 - 100; k < 1080 - 60; ++k) subs.cols[(size_t)i * 1080 + k] = 230;
    for (int i = 0; i < 30; ++i) f.Feed(1920, 1080, subs.cols.data(), subs.rows.data());
    f.Rect(1920, 1080, r);
    CHECK_NEAR(r[1], 140.0 / 1080, 1e-9);
    // A dark scene whose picture edges are dark too (looks like bigger bars) for 2 seconds: the size stays.
    const Probe dark(1920, 1080, 0, 260);
    for (int i = 0; i < 30; ++i) f.Feed(1920, 1080, dark.cols.data(), dark.rows.data());
    f.Rect(1920, 1080, r);
    CHECK_NEAR(r[1], 140.0 / 1080, 1e-9);
    // The film itself changes shape and stays so (about 3 seconds): then the new size is used.
    for (int i = 0; i < 45; ++i) f.Feed(1920, 1080, dark.cols.data(), dark.rows.data());
    f.Rect(1920, 1080, r);
    CHECK_NEAR(r[1], 260.0 / 1080, 1e-9);
}

TEST("Auto shape: MakeParams uses the whole frame until bars are found") {
    UseIni("[default]\npicture_shape=3\n[app]\noled_care=0\n");
    // The runtime loaded its settings in an earlier test; this checks the frame rect for an unseen size only.
    rt::BarFinder f;
    double r[4];
    f.Rect(640, 480, r);
    CHECK_NEAR(r[0], 0.0, 1e-9);
    CHECK_NEAR(r[2], 1.0, 1e-9);
    CHECK_EQ(rt::ProbePos(0, 800), 50u);
    CHECK_EQ(rt::ProbePos(7, 800), 750u);
    const uint8_t px[4] = {10, 240, 30, 255};
    CHECK_EQ((int)rt::Level8(px), 240);
    CHECK_EQ((int)rt::Level10(1023u << 10), 255);
    CHECK_EQ((int)rt::Level10((1023u << 30) | 4u), 1);   // alpha ignored
}

// ---- CRT model sample picture (0.17)

namespace {
std::vector<uint32_t> Sample(const Settings& s, int w = 240, int h = 90, double ppl = 9.0) {
    SampleView v;
    v.width = w; v.height = h; v.pixelsPerLine = ppl; v.gameColumns = 427;
    std::vector<uint32_t> out;
    RenderSample(s, v, out);
    return out;
}
int Chan(uint32_t p, int c) { return (int)(p >> (16 - 8 * c)) & 255; }   // 0 red, 1 green, 2 blue
// A plain look: no mask, no scanlines, no blur, glow or cable, neutral color.
Settings PlainLook() {
    Settings s;
    s.model = kModelCustom; s.mask = 0; s.scanStrength = 0; s.blur = 0; s.glow = 0; s.cable = 0; s.ringing = 0;
    s.gamma = 2.2f; s.temperature = 6500; s.saturation = 1; s.phosphors = 0; s.brightness = 1; s.sourceLines = 240;
    return s;
}
}  // namespace

TEST("sample picture: fills its size, and the same look always draws the same picture") {
    Settings s = FactorySettings();
    const auto a = Sample(s), b = Sample(s);
    CHECK_EQ(a.size(), (size_t)240 * 90);
    CHECK(a == b);
    int lit = 0;
    for (uint32_t p : a) lit += p != 0;
    CHECK(lit > (int)a.size() / 2);
}

TEST("sample picture: every CRT model draws a different picture") {
    std::vector<std::vector<uint32_t>> seen;
    for (int m = kModelPvm; m < kModelCount; ++m) {
        Settings s = FactorySettings();
        ApplyModel(s, m);
        const auto img = Sample(s);
        for (const auto& other : seen) CHECK(img != other);
        seen.push_back(img);
    }
}

TEST("sample picture: a plain look shows the test picture as it is (white bar white, black step black)") {
    const auto img = Sample(PlainLook());
    // The left 62 % holds color bars (top half: white first) and gray steps (bottom half: black first).
    const uint32_t white = img[(size_t)20 * 240 + 6], black = img[(size_t)70 * 240 + 6];
    for (int c = 0; c < 3; ++c) {
        CHECK(Chan(white, c) >= 250);
        CHECK(Chan(black, c) <= 5);
    }
    const uint32_t red = img[(size_t)20 * 240 + 112];   // the red bar: sixth of seven, cells 12 and 13 at 9 px each
    CHECK(Chan(red, 0) >= 250);
    CHECK(Chan(red, 1) <= 5);
}

TEST("sample picture: scanlines leave dark gaps between lines in the white bar") {
    Settings s = PlainLook();
    s.scanStrength = 1; s.beamMin = 0.12f; s.beamMax = 0.30f;
    const auto img = Sample(s, 240, 90, 9.0);
    // Line 1 covers rows 9..17: its middle row is bright, the rows at its edges darker.
    const int mid = Chan(img[(size_t)13 * 240 + 6], 1), edge = Chan(img[(size_t)9 * 240 + 6], 1);
    CHECK(mid > edge + 20);
}

TEST("sample picture: an aperture grille draws red, green and blue stripes on whole screen pixels") {
    Settings s = PlainLook();
    s.mask = 1; s.maskSize = 3; s.maskStrength = 1; s.maskHighlights = 1;
    const auto img = Sample(s);
    const size_t row = (size_t)20 * 240;
    for (int x = 3; x < 6; ++x) {   // three neighbors in the white bar: each one is lit mostly in its own color
        const uint32_t p = img[row + x];
        const int c = x % 3;
        CHECK(Chan(p, c) > Chan(p, (c + 1) % 3) + 60);
        CHECK(Chan(p, c) > Chan(p, (c + 2) % 3) + 60);
    }
}

TEST("sample picture: lines follow the screen's pixels per line") {
    Settings s = PlainLook();
    s.scanStrength = 1;
    // 4.5 pixels per line (480 lines on a 2160-line screen) gives twice as many gaps down the white bar as 9.
    auto gaps = [&](double ppl) {
        const auto img = Sample(s, 240, 90, ppl);
        int n = 0;
        for (int y = 1; y < 44; ++y)
            if (Chan(img[(size_t)y * 240 + 6], 1) < Chan(img[(size_t)(y - 1) * 240 + 6], 1) &&
                Chan(img[(size_t)y * 240 + 6], 1) <= Chan(img[(size_t)(y + 1) * 240 + 6], 1))
                ++n;
        return n;
    };
    const int coarse = gaps(9.0), fine = gaps(4.5);
    CHECK(coarse >= 3);
    CHECK(fine >= 2 * coarse - 1);
}

// "Export for mpv" (0.17): the two passes of the shader file, each compiled as a GLSL fragment shader the way mpv does,
// with stand-ins for the names mpv provides (HOOKED_*, the saved PHOSPHOR_SIGNAL_*, frame, target_size).
namespace {
std::vector<std::string> MpvPasses(const std::string& file) {
    std::vector<std::string> passes;
    size_t at = 0;
    while ((at = file.find("//!HOOK", at)) != std::string::npos) {
        const size_t next = file.find("//!HOOK", at + 1);
        passes.push_back(file.substr(at, next == std::string::npos ? std::string::npos : next - at));
        at = next == std::string::npos ? file.size() : next;
    }
    return passes;
}
bool CompilesForMpv(const std::string& pass, const std::string& name) {
    const std::string prelude =
        "#version 330\n"
        "uniform sampler2D HOOKED_raw;\nuniform vec2 HOOKED_size;\nvec2 HOOKED_pos = gl_FragCoord.xy / HOOKED_size;\n"
        "uniform sampler2D PHOSPHOR_SIGNAL_raw;\nuniform vec2 PHOSPHOR_SIGNAL_size;\nuniform vec2 target_size;\n"
        "vec2 PHOSPHOR_SIGNAL_pos = gl_FragCoord.xy / target_size;\nuniform int frame;\n";
    const fs::path path = g_dir / (name + ".frag");
    Write(path, prelude + pass + "\nout vec4 mpv_out;\nvoid main() { mpv_out = hook(); }\n");
    return std::system(("glslangValidator \"" + path.string() + "\" > \"" + path.string() + ".log\" 2>&1").c_str()) == 0;
}
}  // namespace

TEST("Export for mpv: two passes that compile, for every cable, bezel and line setting") {
    Settings s = VideoFactorySettings();
    const std::string file = MpvShader(s, "9.9.9");
    CHECK(file.find("Phosphor 9.9.9") != std::string::npos);
    CHECK(file.find(kMpvConfLine) != std::string::npos);
    CHECK(file.find("#version") == std::string::npos);
    CHECK(file.find("uniform Params") == std::string::npos);
    CHECK(file.find("//!HEIGHT 480\n") != std::string::npos);
    CHECK(file.find("//!SAVE PHOSPHOR_SIGNAL") != std::string::npos);
    const auto passes = MpvPasses(file);
    CHECK_EQ((int)passes.size(), 2);
    CHECK(passes.size() == 2 && passes[1].find("//!BIND PHOSPHOR_SIGNAL") != std::string::npos);
    int n = 0;
    for (int cable = 0; cable <= 4; ++cable)
        for (int bezel = 0; bezel <= 4; bezel += 2)
            for (int even = 0; even <= 1; ++even) {
                s.cable = cable; s.bezel = bezel; s.evenLines = even != 0; s.sourceWidth = even ? 640 : 0;
                const auto p = MpvPasses(MpvShader(s, "9.9.9"));
                CHECK_EQ((int)p.size(), 2);
                for (size_t i = 0; i < p.size(); ++i) {
                    const std::string name = "mpv" + std::to_string(n++);
                    if (!CompilesForMpv(p[i], name)) {
                        std::ifstream log(g_dir / (name + ".frag.log"));
                        std::printf("  cable %d bezel %d even %d pass %zu:\n%s\n", cable, bezel, even, i + 1,
                                    std::string(std::istreambuf_iterator<char>(log), {}).c_str());
                        CHECK(false);
                    }
                }
            }
    s.sourceWidth = 640;
    CHECK(MpvShader(s, "1").find("//!WIDTH 640\n") != std::string::npos);
    s.sourceWidth = 0; s.cable = 4;   // a wide film blurs no more than 16:9, as in games
    CHECK(MpvShader(s, "1").find("float cableW = min(srcW, floor(srcH * 16.0 / 9.0 + 0.5));") != std::string::npos);
}

TEST("Export for mpv: Real composite goes into the shader, for the composite and RF cables only (0.40)") {
    Settings s = VideoFactorySettings();
    s.composite = 2;
    auto has = [&](int cable, const char* args) {   // the signal pass's last parameters: ..., composite, padding
        s.cable = cable;
        return MpvPasses(MpvShader(s, "1")).at(0).find(args) != std::string::npos;
    };
    CHECK(has(3, ", 0, 0, 2, 0);"));
    CHECK(has(4, ", 0, 0, 2, 0);"));
    CHECK(has(2, ", 0, 0, 0, 0);"));   // S-Video keeps the color apart
    s.cable = 3;
    CHECK(CompilesForMpv(MpvPasses(MpvShader(s, "1")).at(0), "mpv-composite"));
}

// ---------------------------------------------------------------- settings values that are not plain numbers (0.20)

TEST("settings refuse nan, inf and hex numbers (a NaN turned the game's picture black)") {
    for (const char* bad : {"nan", "NaN", "-nan", "inf", "-inf", "infinity", "0x1p3", "0.5abc", "", "--1", "1e", "."}) {
        UseIni(std::string("[default]\nblur = ") + bad + "\nmask_size = " + bad + "\n");
        const Settings s = LoadSettings("");
        CHECK(std::isfinite(s.blur));
        CHECK_EQ(s.blur, Settings{}.blur);
        CHECK_EQ(s.maskSize, Settings{}.maskSize);
    }
    UseIni("[default]\nblur = 1e999\nglow = -1e999\ngamma=2.6\nmask_size = 99999999999999999999\n");
    const Settings s = LoadSettings("");
    CHECK_EQ(s.blur, 1.0f);
    CHECK_EQ(s.glow, 0.0f);
    CHECK(std::fabs(s.gamma - 2.6f) < 1e-6f);
    CHECK_EQ(s.maskSize, 8);
}

// ---------------------------------------------------------------- presets (0.20)

TEST("preset: writing and reading back gives the same look, in canonical form") {
    Settings look = FactorySettings();
    ApplyModel(look, kModelArcade);
    look.curve = 0.3f; look.bezel = 3; look.bezelExtended = true; look.blur = 0.333f; look.temperature = 7123.4f;
    look.blackLevel = 0.025f; look.videoLevels = 1; look.verticalGame = true;
    const Preset p = MakePreset(look, "Warm arcade", "Someone", "Slot mask, strong glow", "0.19.0");
    const std::string text = WritePreset(p);
    CHECK(text.find("\r") == std::string::npos);
    CHECK(text.find("name=Warm arcade\n") != std::string::npos);
    CHECK(text.find("blur=0.33\n") != std::string::npos);
    CHECK(text.find("color_temperature=7123\n") != std::string::npos);
    CHECK(text.find("black_level=0.025\n") != std::string::npos);
    CHECK(text.find("video_levels=1\n") != std::string::npos);
    CHECK(text.find("vertical_game") == std::string::npos);   // the game's own setting
    CHECK(text.find("source_lines") == std::string::npos);
    CHECK(text.find("enabled_at_start") == std::string::npos);
    const PresetRead r = ReadPreset(text, "0.19.0");
    CHECK(r.ok());
    CHECK_EQ(r.preset.name, std::string("Warm arcade"));
    CHECK_EQ(r.preset.author, std::string("Someone"));
    CHECK_EQ(r.preset.madeWith, std::string("0.19.0"));
    CHECK(PresetLookEquals(r.preset.look, look, true));
    CHECK_EQ(WritePreset(r.preset), text);   // the same bytes again: a download list can check them by SHA-256
}

TEST("preset: decimal point whatever the locale") {
    Settings look = FactorySettings();
    look.blur = 0.25f;
    CHECK(WritePreset(MakePreset(look, "x", "", "", "0.19.0")).find("blur=0.25\n") != std::string::npos);
}

TEST("preset: using one keeps the game's own values and follows the tube and bezel switch") {
    Settings look = FactorySettings();
    ApplyModel(look, kModelConsumer);
    look.curve = 0.5f; look.bezel = 4;
    Settings game = FactorySettings();
    game.sourceLines = 240; game.aspect = 1; game.enabledAtStart = false; game.curve = 0.1f; game.bezel = 1;
    Settings a = game;
    ApplyPresetLook(a, look, false);
    CHECK_EQ(a.sourceLines, 240);
    CHECK_EQ(a.aspect, 1);
    CHECK_EQ(a.enabledAtStart, false);
    CHECK_EQ(a.mask, look.mask);
    CHECK_EQ(a.model, (int)kModelCustom);
    CHECK_EQ(a.bezel, 1);
    CHECK(PresetLookEquals(a, look, false));
    CHECK(!PresetLookEquals(a, look, true));
    Settings b = game;
    ApplyPresetLook(b, look, true);
    CHECK_EQ(b.bezel, 4);
    CHECK(PresetLookEquals(b, look, true));
    CHECK(PresetHasShape(look));
    CHECK(!PresetHasShape(FactorySettings()));
}

TEST("preset: per-game keys in a file are ignored, missing keys are factory values") {
    const PresetRead r = ReadPreset("[preset]\nformat=1\nname=Odd\n[look]\nsource_lines=240\npicture_shape=2\n"
                                    "enabled_at_start=0\nglow=0.4\n", "0.19.0");
    CHECK(r.ok());
    const Settings f = FactorySettings();
    CHECK_EQ(r.preset.look.sourceLines, f.sourceLines);
    CHECK_EQ(r.preset.look.aspect, f.aspect);
    CHECK_EQ(r.preset.look.enabledAtStart, f.enabledAtStart);
    CHECK(std::fabs(r.preset.look.glow - 0.4f) < 1e-6f);
    CHECK_EQ(r.preset.look.maskSize, f.maskSize);
}

TEST("preset: untrusted values are clamped, NaN refused, unknown keys skipped") {
    const PresetRead r = ReadPreset("[preset]\nformat=1\nname=Bad\n[look]\nblur=nan\nglow=inf\nmask_size=5\n"
                                    "mask_type=99\nbrightness=-3\nbeam_min=0.5\nbeam_max=0.1\nsomething=1\n"
                                    "gamma=0x1p1\ncable=2 ; comment\n", "0.19.0");
    CHECK(r.ok());
    const Settings& s = r.preset.look;
    CHECK_EQ(s.blur, FactorySettings().blur);
    CHECK_EQ(s.glow, FactorySettings().glow);
    CHECK_EQ(s.maskSize, 4);
    CHECK_EQ(s.mask, 3);
    CHECK_EQ(s.brightness, 0.5f);
    CHECK(s.beamMax >= s.beamMin);
    CHECK_EQ(s.gamma, FactorySettings().gamma);
    CHECK_EQ(s.cable, 2);
}

TEST("preset: line ends, BOMs and UTF-16") {
    const std::string lf = "[preset]\nformat=1\nname=Caf\xC3\xA9 #1; best\n[look]\nglow=0.25\n";
    for (std::string v : {lf, std::string("\xEF\xBB\xBF") + lf}) {
        for (const char* nl : {"\n", "\r\n", "\r"}) {
            std::string t;
            for (char c : v) t += c == '\n' ? std::string(nl) : std::string(1, c);
            const PresetRead r = ReadPreset(t, "0.19.0");
            CHECK(r.ok());
            CHECK_EQ(r.preset.name, std::string("Caf\xC3\xA9 #1; best"));
            CHECK(std::fabs(r.preset.look.glow - 0.25f) < 1e-6f);
        }
    }
    std::string u16 = "\xFF\xFE";
    for (char c : std::string("[preset]\r\nformat=1\r\nname=Wide\r\n[look]\r\nglow=0.1\r\n")) u16 += c, u16 += '\0';
    const PresetRead w = ReadPreset(u16, "0.19.0");
    CHECK(w.ok());
    CHECK_EQ(w.preset.name, std::string("Wide"));
}

TEST("preset: damaged, binary, huge and non-preset text is refused") {
    CHECK(ReadPreset("", "0.19.0").error == PresetError::Empty);
    CHECK(ReadPreset("  \n\n", "0.19.0").error == PresetError::Empty);
    CHECK(ReadPreset("hello there", "0.19.0").error == PresetError::NotPreset);
    CHECK(ReadPreset("[default]\nblur=0.2\n", "0.19.0").error == PresetError::NotPreset);
    CHECK(ReadPreset("[preset]\nname=x\n", "0.19.0").error == PresetError::NotPreset);
    CHECK(ReadPreset("[preset]\nformat=abc\n", "0.19.0").error == PresetError::NotPreset);
    CHECK(ReadPreset(std::string("[preset]\nformat=1\0\n", 19), "0.19.0").error == PresetError::Binary);
    CHECK(ReadPreset("[preset]\nformat=1\nname=" + std::string(2000, 'a') + "\n", "0.19.0").error == PresetError::TooBig);
    std::string many = "[preset]\nformat=1\n";
    for (int i = 0; i < 300; ++i) many += "; line\n";
    CHECK(ReadPreset(many, "0.19.0").error == PresetError::TooBig);
    CHECK(ReadPreset(std::string(40000, ' '), "0.19.0").error == PresetError::TooBig);
}

TEST("preset: newer format and min_version") {
    const PresetRead a = ReadPreset("[preset]\nformat=2\nname=Future\nnew_thing=1\n[look]\nglow=0.2\nnew_key=3\n", "0.19.0");
    CHECK(a.ok());
    CHECK(a.newerFormat);
    CHECK(!a.needsNewer);
    const PresetRead b = ReadPreset("[preset]\nformat=1\nname=Later\nmin_version=0.21.0\n", "0.19.0");
    CHECK(b.ok());
    CHECK(b.needsNewer);
    CHECK(!ReadPreset("[preset]\nformat=1\nname=Now\nmin_version=0.19.0\n", "0.19.0").needsNewer);
    CHECK_EQ(ComparePresetVersions("0.19.0", "0.20.0"), -1);
    CHECK_EQ(ComparePresetVersions("0.19.10", "0.19.9"), 1);
    CHECK_EQ(ComparePresetVersions("1.0", "1.0.0"), 0);
}

TEST("preset: names are cleaned of control and direction characters") {
    CHECK_EQ(CleanPresetText("  a\tb\x01 c\xE2\x80\xAE" "d\xE2\x80\x8F  ", 40), std::string("a b cd"));
    CHECK_EQ(CleanPresetText("abcdef", 3), std::string("abc"));
    CHECK_EQ(CleanPresetText("\xC3\xA9\xC3\xA9\xC3\xA9", 2), std::string("\xC3\xA9\xC3\xA9"));
    CHECK_EQ(CleanPresetText("bad\xFF\xFEutf", 40), std::string("badutf"));
    // A newline in a name can't add a key to the file.
    const Preset p = MakePreset(FactorySettings(), "x\nformat=9\r\n[look]", "a\rb", "c\x0b" "d", "0.19.0");
    const std::string text = WritePreset(p);
    CHECK(text.find("name=x format=9 [look]\n") != std::string::npos);
    size_t sections = 0;
    for (size_t at = text.find("\n["); at != std::string::npos; at = text.find("\n[", at + 1)) ++sections;
    CHECK_EQ(sections, (size_t)2);   // [preset] and [look]: the name's "[look]" stays inside its line
    CHECK_EQ(ReadPreset(text, "0.19.0").preset.format, 1);
    CHECK_EQ(p.author, std::string("a b"));
}

TEST("preset: safe file names") {
    CHECK_EQ(PresetFileStem("Warm arcade"), std::string("Warm arcade"));
    CHECK_EQ(PresetFileStem("a/b\\c:d*e?f\"g<h>i|j"), std::string("a_b_c_d_e_f_g_h_i_j"));
    CHECK_EQ(PresetFileStem("..\\..\\evil"), std::string("_.._evil"));
    CHECK_EQ(PresetFileStem("  trailing...  "), std::string("trailing"));
    CHECK_EQ(PresetFileStem("..."), std::string("Preset"));
    CHECK_EQ(PresetFileStem(""), std::string("Preset"));
    CHECK_EQ(PresetFileStem("CON"), std::string("_CON"));
    CHECK_EQ(PresetFileStem("nul.txt"), std::string("_nul.txt"));
    CHECK_EQ(PresetFileStem("com7"), std::string("_com7"));
    CHECK_EQ(PresetFileStem("LPT\xC2\xB9"), std::string("_LPT\xC2\xB9"));
    CHECK_EQ(PresetFileStem("Console"), std::string("Console"));
    CHECK_EQ(PresetFileStem(std::string(100, 'x')).size(), (size_t)kPresetNameMax);
    CHECK_EQ(NumberedPresetName("Warm", 2), std::string("Warm (2)"));
    CHECK_EQ(NumberedPresetName(std::string(40, 'y'), 12).size(), (size_t)kPresetNameMax);
}


TEST("sample picture: black level lifts the black step, 0 keeps it black") {
    Settings s = PlainLook();
    const uint32_t black0 = Sample(s)[(size_t)70 * 240 + 6];
    s.blackLevel = 0.1f;
    const uint32_t black1 = Sample(s)[(size_t)70 * 240 + 6];
    CHECK(Chan(black0, 1) <= 5);
    CHECK(Chan(black1, 1) > Chan(black0, 1) + 10);
}

// ---------------------------------------------------------------- preset library (0.21)

TEST("library: file names that could leave the folder or aren't the same everywhere are refused") {
    for (const char* bad : {"..\\evil.phosphor", "../evil.phosphor", "a/b.phosphor", "c:x.phosphor", "Upper.phosphor",
                            "con.phosphor", "nul.phosphor", "-dash.phosphor", ".phosphor", "a b.phosphor", "x.txt",
                            "evil.phosphor.exe"})
        CHECK(!LibraryFileNameOk(bad));
    CHECK(!LibraryFileNameOk(std::string(kLibraryFileMax + 1, 'x') + ".phosphor"));
    CHECK(LibraryFileNameOk(std::string(kLibraryFileMax, 'x') + ".phosphor"));
    CHECK(LibraryFileNameOk("console.phosphor"));
}

static std::string ReadRepoFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

// presets/: each one reads cleanly with the app's own parser, is in the canonical form WritePreset gives, has a unique
// name, and is built into Phosphor.
TEST("library: every preset in this repository is valid, canonical and built in") {
    std::set<std::string> names;
    size_t files = 0;
    for (const auto& entry : std::filesystem::directory_iterator("presets")) {
        if (entry.path().extension() != ".phosphor") continue;
        ++files;
        const std::string file = entry.path().filename().string(), bytes = ReadRepoFile("presets/" + file);
        CHECK(LibraryFileNameOk(file));
        const PresetRead r = ReadPreset(bytes, PHOSPHOR_VERSION_STRING);
        CHECK(r.ok() && !r.newerFormat && !r.needsNewer);
        CHECK_EQ(WritePreset(r.preset), bytes);
        CHECK(!r.preset.description.empty());
        CHECK(names.insert(r.preset.name).second);
        const BuiltInPreset* in = FindBuiltInPreset(file);
        CHECK(in != nullptr);
        if (in) CHECK(in->preset.fitMask && in->preset.name == r.preset.name && PresetLookEquals(in->preset.look, r.preset.look, true));
    }
    CHECK_EQ(files, (size_t)44);
    CHECK_EQ(BuiltInPresets().size(), files);
}

TEST("library: presets removed before 0.58 stay out, and only real file names count") {
    const auto gone = RemovedPresets("version=7\r\nremoved=sony-pvm.phosphor\r\nremoved = ../x.phosphor\nremoved=tv.phosphor\n");
    CHECK_EQ(gone.size(), (size_t)2);
    CHECK_EQ(gone[1], std::string("tv.phosphor"));
}

TEST("presets: a short category before \": \" groups a preset; other names have none") {
    auto check = [](const char* name, const char* cat, const char* title) {
        const PresetNameParts p = SplitPresetName(name);
        CHECK_EQ(p.category, std::string(cat));
        CHECK_EQ(p.title, std::string(title));
    };
    check("TV: Trinitron living room", "TV", "Trinitron living room");
    check("Console: SNES RGB on a PVM", "Console", "SNES RGB on a PVM");
    check("My look", "", "My look");
    check("Ratio 4:3 sharp", "", "Ratio 4:3 sharp");            // a colon without a space after it
    check("A very long category name: x", "", "A very long category name: x");   // longer than 16
    check(": no category", "", ": no category");
    check("TV: ", "", "TV: ");                                   // nothing after it
    check("Time 10:30: late", "", "Time 10:30: late");           // another colon comes first
    check("PC:  two spaces", "PC", "two spaces");
    // Every published preset has one, so the menu never shows a downloaded preset outside its group.
    for (const auto& e : fs::directory_iterator("presets"))
        if (e.path().extension() == ".phosphor") {
            std::ifstream f(e.path(), std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            const PresetRead r = ReadPreset(bytes, PHOSPHOR_VERSION_STRING);
            if (SplitPresetName(r.preset.name).category.empty()) std::printf("  no category: %s\n", r.preset.name.c_str());
            CHECK(!SplitPresetName(r.preset.name).category.empty());
        }
}

TEST("phosphors: Japanese TVs (NTSC-J) are saved, keep white neutral at 6500 K and never clip a channel") {
    Settings s;
    ApplySettingValue(s, "phosphors", "3");
    CHECK_EQ(s.phosphors, kPhosphorsNtscJ);
    Settings look = PlainLook();
    look.phosphors = kPhosphorsNtscJ;
    double m[3][3];
    TubeColorMatrix(look, m);
    for (int r = 0; r < 3; ++r) CHECK_NEAR(m[r][0] + m[r][1] + m[r][2], 1.0, 1e-6);   // white stays white
    // NTSC-J red is more orange and its green more yellow than sRGB's: pure red needs some green.
    CHECK(m[1][0] > 0.01);
    // At 9300 K white is bluish, and the gains are scaled so no channel goes above 1 (blue doesn't clip).
    look.temperature = kNtscJKelvin;
    TubeColorMatrix(look, m);
    double white[3];
    for (int r = 0; r < 3; ++r) white[r] = m[r][0] + m[r][1] + m[r][2];
    CHECK(white[2] <= 1.0 + 1e-9 && white[2] > white[0]);
    CHECK_NEAR(std::max({white[0], white[1], white[2]}), 1.0, 1e-6);
}

TEST("phosphors: the old saved values keep their meaning") {
    Settings us = PlainLook(), eu = PlainLook(), jp = PlainLook();
    us.phosphors = 1; eu.phosphors = 2; jp.phosphors = 3;
    double a[3][3], b[3][3], c[3][3];
    TubeColorMatrix(us, a); TubeColorMatrix(eu, b); TubeColorMatrix(jp, c);
    CHECK(std::fabs(a[0][0] - b[0][0]) > 1e-4 && std::fabs(a[0][0] - c[0][0]) > 1e-4 && std::fabs(b[0][0] - c[0][0]) > 1e-4);
}

TEST("PC monitor model: fine dot mask, RGB, 9300 K, its own shape") {
    Settings s;
    s.modelShape = true;
    ApplyModel(s, kModelPc);
    CHECK_EQ(s.model, (int)kModelPc);
    CHECK_EQ(s.mask, 3);
    CHECK_EQ(s.maskSize, 3);
    CHECK_EQ(s.cable, 0);
    CHECK_NEAR(s.temperature, 9300.0, 1e-6);
    CHECK_EQ(s.bezel, 3);
    CHECK(std::wstring(ModelName(kModelPc)) == L"PC monitor");
    // the model never touches the game's resolution
    Settings r;
    r.sourceLines = 240;
    ApplyModel(r, kModelPc);
    CHECK_EQ(r.sourceLines, 240);
    CHECK_EQ(r.sourceWidth, 0);
}

TEST("Resolution: TV line counts, then PC modes with their own width") {
    int n = 0;
    const ResolutionChoice* c = ResolutionChoices(false, &n);
    CHECK_EQ(n, 12);
    CHECK_EQ(c[0].lines, 144);   // Game Boy (0.54)
    CHECK_EQ(c[1].lines, 224);
    CHECK(!c[7].pc);
    CHECK(c[8].pc);
    Settings s;
    ApplyResolution(s, false, 6);   // a console's exact dots (0.53)
    CHECK_EQ(s.sourceLines, 224);
    CHECK_EQ(s.sourceWidth, 320);
    CHECK_EQ(ResolutionIndex(s, false), 6);
    ApplyModel(s, kModelPc);
    GameTypeBefore before;
    ModelResolution(s, kModelPvm, before);   // a TV model leaves it alone
    CHECK_EQ(ResolutionIndex(s, false), 6);
    ModelResolution(s, kModelPc, before);   // PC monitor and back: the exact size returns, not 240p
    CHECK_EQ(ResolutionIndex(s, false), 8);
    ModelResolution(s, kModelPvm, before);
    CHECK_EQ(ResolutionIndex(s, false), 6);
    ApplyResolution(s, false, 8);   // VGA 320 x 200: drawn twice, 400 lines of 320 pixels
    CHECK_EQ(s.sourceLines, 400);
    CHECK_EQ(s.sourceWidth, 320);
    CHECK_EQ(ResolutionIndex(s, false), 8);
    CHECK(ResolutionText(s, false) == L"VGA 320 \u00d7 200");
    ApplyResolution(s, false, 10);   // 640 x 400 (PC-98): same lines as VGA, told apart by the width
    CHECK_EQ(ResolutionIndex(s, false), 10);
    ApplyResolution(s, false, 9);
    CHECK_EQ(s.sourceLines, 350);
    ApplyResolution(s, false, 11);
    CHECK_EQ(s.sourceLines, 200);
    CHECK_EQ(s.sourceWidth, 640);
    ApplyResolution(s, false, 2);   // back to a TV count: the width follows the picture's shape again
    CHECK_EQ(s.sourceLines, 240);
    CHECK_EQ(s.sourceWidth, 0);
    ApplyResolution(s, false, 99);   // out of range: unchanged
    CHECK_EQ(s.sourceLines, 240);
    s.sourceLines = 300;   // a line count from phosphor.ini that no choice has
    CHECK_EQ(ResolutionIndex(s, false), -1);
    CHECK(ResolutionText(s, false) == L"300p");
    // Custom (0.52): whole numbers within what the filter can draw, the width optional.
    s.interlaced = true;
    CHECK(ApplyCustomResolution(s, " 448 ", "512"));
    CHECK_EQ(s.sourceLines, 448);
    CHECK_EQ(s.sourceWidth, 512);
    CHECK(!s.interlaced);
    CHECK_EQ(ResolutionIndex(s, false), -1);
    CHECK(ResolutionText(s, false) == L"512 \u00d7 448");
    for (const char* bad : {"", "0", "119", "769", "-240", "24o", "240.5", "99999999999"}) CHECK(!ApplyCustomResolution(s, bad, "512"));
    for (const char* bad : {"0x", "159", "1281", "-1"}) CHECK(!ApplyCustomResolution(s, "448", bad));
    CHECK_EQ(s.sourceLines, 448);   // a refused one changes nothing
    CHECK_EQ(s.sourceWidth, 512);
    CHECK(ApplyCustomResolution(s, "768", "1280") && ApplyCustomResolution(s, "120", "160"));
    CHECK(ApplyCustomResolution(s, "256", ""));
    CHECK(ResolutionText(s, false) == L"256p");
    CHECK(ApplyCustomResolution(s, "480", ""));   // the same as a choice: that one shows as picked
    CHECK(ResolutionText(s, false) == L"480p");
    const ResolutionChoice* v = ResolutionChoices(true, &n);   // the video look: TV counts only
    CHECK_EQ(n, 4);
    for (int i = 0; i < n; ++i) CHECK(!v[i].pc);
}

TEST("480i: the fields take turns 60 times a second, one repeats once in 3600, and it stops for a slow game") {
    rt::FieldClock c;
    int f = 0;
    for (int i = 0; i < 60; ++i) f = c.Next(1.0 / 60.0);
    CHECK(f == 1 || f == 2);
    int repeats = 0;
    for (int i = 0; i < 7200; ++i) {
        const int now = c.Next(1.0 / 60.0);
        CHECK(now == 1 || now == 2);
        if (now == f) ++repeats;
        f = now;
    }
    CHECK_EQ(repeats, 2);
    CHECK(c.Next(0.5) != 0);   // one long frame (loading) doesn't stop it
    for (int i = 0; i < 100; ++i) f = c.Next(1.0 / 30.0);
    CHECK_EQ(f, 0);
    for (int i = 0; i < 100; ++i) f = c.Next(1.0 / 40.0);   // between the two limits: stays as it was
    CHECK_EQ(f, 0);
    for (int i = 0; i < 100; ++i) f = c.Next(1.0 / 50.0);   // PAL
    CHECK(f != 0);
    for (int i = 0; i < 100; ++i) f = c.Next(1.0 / 40.0);
    CHECK(f != 0);
    // Faster games: still about 60 fields a second, so a 60 Hz screen that shows only some of the frames gets both.
    for (int fps : {120, 240, 1000}) {
        for (int i = 0; i < 300; ++i) f = c.Next(1.0 / fps);
        int fields = 0;
        for (int i = 0; i < 2 * fps; ++i) {
            const int now = c.Next(1.0 / fps);
            fields += now != f;
            f = now;
        }
        CHECK(fields >= 116 && fields <= 124);
    }
}

TEST("480i: half the lines at the full width, only when it is on and the picture has 400 lines or more") {
    Settings st = FactorySettings();
    st.aspect = 1;
    st.sourceLines = 480;
    CHECK_EQ(rt::MakeParamsFor(st, 1920, 1080, true, false, 8, 1).srcH, 480u);   // off
    st.interlaced = true;
    const rt::PassParams a = rt::MakeParamsFor(st, 1920, 1080, true, false, 8, 1), b = rt::MakeParamsFor(st, 1920, 1080, true, false, 8, 2);
    CHECK_EQ(a.srcH, 240u);
    CHECK_EQ(a.srcW, 640u);
    CHECK_NEAR(rt::FieldShift(a.crt.transpose), -0.25, 1e-9);
    CHECK_NEAR(rt::FieldShift(b.signal.transpose), 0.25, 1e-9);
    CHECK_EQ(a.crt.transpose & 1, 0);
    CHECK_EQ(rt::MakeParamsFor(st, 1920, 1080, true, false).srcH, 480u);   // a slow game: every line
    st.evenLines = true;   // Integer scaling: the same size with and without fields, or the picture would jump with the frame rate
    CHECK_NEAR(rt::MakeParamsFor(st, 3840, 2160, true, false, 8, 1).crt.outRect[3], 1920.0, 1e-6);
    CHECK_NEAR(rt::MakeParamsFor(st, 3840, 2160, true, false).crt.outRect[3], 1920.0, 1e-6);
    st.evenLines = false;
    st.verticalGame = true;
    CHECK_EQ(rt::MakeParamsFor(st, 1920, 1080, true, false, 8, 2).crt.transpose, 5);
    st.verticalGame = false;
    st.sourceLines = 240;
    CHECK_EQ(rt::MakeParamsFor(st, 1920, 1080, true, false, 8, 1).srcH, 240u);
}

TEST("480i: kept, sent to the game, reset with its page, and shown as 480p by the Stable build") {
    UseIni("[default]\nsource_lines=480\ninterlaced=1\n");
    Settings s = LoadSettings("game.exe");
    CHECK(s.interlaced);
    CHECK(FromLive(ToLive(s)).interlaced);
    CHECK(!SamePageValues(s, Settings()));
    CHECK(ResolutionText(s, false) == L"480p");   // the unit tests are a Stable build; interlace_test drives the Experimental one
    // A look saved for a game before 0.45 has no interlaced line: it keeps drawing every line.
    UseIni("[default]\nsource_lines=480\ninterlaced=1\n[old.exe]\nsource_lines=400\nsource_width=320\n");
    CHECK(!LoadSettings("old.exe").interlaced);
    CHECK(LoadSettings("game.exe").interlaced);
    ApplyResolution(s, false, 1);
    CHECK(!s.interlaced);
    s.interlaced = true;
    CopyPageValues(kPagePicture, Settings(), s);
    CHECK(!s.interlaced);
}

static bool SaveLinuxProfile(const std::string& exe, const Settings& s) {
    Profiles p = linux_store::LoadProfiles(exe);
    p.live = s;
    p.Save(1);
    return linux_store::SaveProfiles(exe, p);
}

TEST("Auto resolution: kept, sent to the game, reset with its page, and only the lines in the Stable build") {
    UseIni("[default]\nsource_lines=224\nauto_lines=1\n[old.exe]\nsource_lines=240\n");
    Settings s = LoadSettings("game.exe");
    CHECK(s.autoLines);
    CHECK(FromLive(ToLive(s)).autoLines);
    Settings same = s;
    same.autoLines = false;
    CHECK(!SamePageValues(s, same));
    CHECK(SaveLinuxProfile("saved.exe", s) && LoadSettings("saved.exe").autoLines);
    CHECK(!LoadSettings("old.exe").autoLines);   // a look saved for a game before 0.57 doesn't take it over
    CHECK(!FollowsLines(s, false));              // find_tests is an Experimental build too
    CHECK(ResolutionText(s, false) == L"224p");
    CopyPageValues(kPagePicture, Settings(), s);
    CHECK(!s.autoLines);
}

TEST("Find: using the answer sets the lines, and Shape only for black bars it would miss") {
    Settings s;
    s.sourceWidth = 320;
    s.interlaced = true;
    s.aspect = 0;
    CHECK_EQ(FoundSize({217, 0, false}), std::string("217 lines"));
    CHECK_EQ(FoundSize({224, 0, false, 256}), std::string("256 \u00d7 224"));
    CHECK_EQ(FoundText(s, {217, 0, false}), std::string());
    CHECK(FoundText(s, {217, 360, false}).find("360 lines") != std::string::npos);
    CHECK(FoundText(s, {217, 0, true}).find("Shape changes to Auto") != std::string::npos);
    UseFound(s, {217, 360, false});
    CHECK_EQ(s.sourceLines, 217);
    CHECK_EQ(s.sourceWidth, 0);
    CHECK(!s.interlaced);
    CHECK_EQ(s.aspect, 0);
    s.autoLines = true;
    UseFound(s, {240, 0, true, 256});
    CHECK_EQ(s.sourceWidth, 256);
    CHECK(!s.autoLines);
    CHECK_EQ(s.aspect, 3);
    s.aspect = 4;   // Stretch to 4:3 finds the bars too
    CHECK_EQ(FoundText(s, {240, 0, true}), std::string());
    UseFound(s, {240, 0, true});
    CHECK_EQ(s.aspect, 4);
}

TEST("Resolution: a PC mode reaches the passes with its own width") {
    Settings st = FactorySettings();
    st.aspect = 1;
    ApplyResolution(st, false, 8);
    const rt::PassParams p = rt::MakeParamsFor(st, 1920, 1080, true, false);
    CHECK_EQ(p.srcH, 400u);
    CHECK_EQ(p.srcW, 320u);
    ApplyResolution(st, false, 10);
    const rt::PassParams q = rt::MakeParamsFor(st, 1920, 1080, true, false);
    CHECK_EQ(q.srcW, 640u);
}

namespace {
struct CompRow {
    std::vector<float> y, i, q;
};
void CompAt(const void* p, int k, float out[3]) {
    const CompRow& r = *(const CompRow*)p;
    const int n = (int)r.y.size(), j = std::clamp(k, 0, n - 1);
    out[0] = r.y[j]; out[1] = r.i[j]; out[2] = r.q[j];
}
CompRow FlatRow(int n, float y, float i, float q) { return {std::vector<float>(n, y), std::vector<float>(n, i), std::vector<float>(n, q)}; }
CompRow DitherRow(int n) {   // 1-pixel black and white columns: the Mega Drive's dithering
    CompRow r = FlatRow(n, 0, 0, 0);
    for (int x = 0; x < n; x += 2) r.y[x] = 1.0f;
    return r;
}
}  // namespace

TEST("real composite: a flat color decodes to itself on every console") {
    const CompRow row = FlatRow(320, 0.5f, 0.2f, -0.1f);
    for (int timing = 1; timing <= 3; ++timing)
        for (int line = 0; line < 3; ++line) {
            float c[3];
            CompositeDecode(CompAt, &row, 160, line, line, timing, 320, c);
            CHECK_NEAR(c[0], 0.5, 0.02);
            CHECK_NEAR(c[1], 0.2, 0.03);
            CHECK_NEAR(c[2], -0.1, 0.03);
        }
}

TEST("real composite: Mega Drive dithering blends in brightness and turns into color (rainbow)") {
    const CompRow row = DitherRow(320);
    float c[3];
    CompositeDecode(CompAt, &row, 160, 0, 0, 3, 320, c);
    CHECK_NEAR(c[0], 0.5, 0.12);   // the black and white columns blend to gray
    CHECK(std::hypot(c[1], c[2]) > 0.1);   // and the fine pattern is read as color
    float d[3];
    CompositeDecode(CompAt, &row, 160, 0, 1, 3, 320, d);   // the next frame: the Mega Drive's pattern stands still
    CHECK_NEAR(d[1], c[1], 1e-5);
    CHECK_NEAR(d[2], c[2], 1e-5);
    CompositeDecode(CompAt, &row, 160, 1, 0, 3, 320, d);   // and is the same on the next line (vertical stripes)
    CHECK_NEAR(d[1], c[1], 1e-5);
}

TEST("real composite: most consoles' and NES patterns move from line to line and frame to frame") {
    const CompRow row = DitherRow(320);
    for (int timing : {1, 2}) {
        float a[3], b[3], f[3];
        CompositeDecode(CompAt, &row, 160, 0, 0, timing, 320, a);
        CompositeDecode(CompAt, &row, 160, 1, 0, timing, 320, b);
        CompositeDecode(CompAt, &row, 160, 0, 1, timing, 320, f);
        CHECK(std::fabs(a[1] - b[1]) + std::fabs(a[2] - b[2]) > 0.05);   // next line: the carrier's phase moved
        CHECK(std::fabs(a[1] - f[1]) + std::fabs(a[2] - f[2]) > 0.05);   // next frame: it crawls
    }
}

TEST("real composite: read from phosphor.ini, reaches the signal pass only for composite and RF") {
    UseIni("[default]\nexp.composite = 3\ncable = 3\n");
    CHECK_EQ(LoadSettings("game.exe").composite, 3);
    UseIni("[default]\nexp.composite = 9\n");
    CHECK_EQ(LoadSettings("game.exe").composite, 3);   // clamped
    CHECK_EQ(Settings{}.composite, 0);                                           // off by default
    Settings st = FactorySettings();
    st.composite = 2;
    st.cable = 3;
    CHECK_EQ(rt::MakeParamsFor(st, 1920, 1080, true, false).signal.composite, 2);
    st.cable = 4;
    CHECK_EQ(rt::MakeParamsFor(st, 1920, 1080, true, false).signal.composite, 2);
    st.cable = 2;   // S-Video kept color apart: no composite artifacts
    CHECK_EQ(rt::MakeParamsFor(st, 1920, 1080, true, false).signal.composite, 0);
    Settings m;
    m.composite = 1;
    ApplyModel(m, kModelConsumer);   // CRT models leave it as it is
    CHECK_EQ(m.composite, 1);
}

// Dither blending (0.53): a made-up 256 x 224 picture with a shaded background.
struct DotPicture {
    int w = 256, h = 224;
    std::vector<std::array<float, 3>> d = std::vector<std::array<float, 3>>(256 * 224);
    std::array<float, 3>& at(int x, int y) { return d[(size_t)std::clamp(y, 0, h - 1) * w + std::clamp(x, 0, w - 1)]; }
    DotPicture() {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) at(x, y) = {0.10f, 0.12f + 0.04f * ((x / 9 + y / 7) % 3), 0.15f + 0.001f * (float)y};
    }
    void Text(int x, int y) {   // one-dot letters: H M X K W E I I I #
        static const char* const rows[7] = {"1000101000101000101001010001011110101010010100", "1000101101100101001010010001010000101010010100",
                                            "1000101010100010001100010101010000101010111110", "1111101010100010001100010101011110101010010100",
                                            "1000101000100010001010010101010000101010111110", "1000101000100101001001011011010000101010010100",
                                            "1000101000101000101001010001011110101010010100"};
        for (int r = 0; r < 7; ++r)
            for (int c = 0; rows[r][c]; ++c)
                if (rows[r][c] == '1') at(x + c, y + r) = {0.9f, 0.9f, 0.9f};
    }
    DotPicture Blended() const {
        DotPicture o = *this;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                BlendDither([](const void* p, int px, int py, float rgb[3]) {
                    const auto& v = const_cast<DotPicture*>((const DotPicture*)p)->at(px, py);
                    for (int i = 0; i < 3; ++i) rgb[i] = v[i];
                }, this, x, y, o.at(x, y).data());
        return o;
    }
    // How much green steps from dot to dot across, in a part of the picture; and the part's mean.
    double Steps(int x0, int y0, int x1, int y1) {
        double s = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x + 1 < x1; ++x) s += std::fabs(at(x, y)[1] - at(x + 1, y)[1]);
        return s;
    }
    double Mean(int x0, int y0, int x1, int y1) {
        double s = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) s += at(x, y)[1];
        return s / ((x1 - x0) * (y1 - y0));
    }
};

TEST("dither blending: checkerboards and tall dotted columns blend, edges and narrow strips too, light stays the same") {
    DotPicture p;
    auto fill = [&](int x0, int y0, int x1, int y1, bool columns) {
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x)
                if ((x + (columns ? 0 : y)) & 1) p.at(x, y) = columns ? std::array<float, 3>{0.6f, 0.8f, 0.9f} : std::array<float, 3>{0, 0, 0};
    };
    const int parts[4][5] = {{20, 20, 80, 60, 0}, {100, 20, 140, 90, 1}, {20, 80, 23, 120, 0}, {40, 80, 46, 88, 0}};
    for (const auto& r : parts) fill(r[0], r[1], r[2], r[3], r[4] != 0);
    DotPicture o = p.Blended();
    for (const auto& r : parts) {
        const double left = o.Steps(r[0], r[1], r[2], r[3]) / p.Steps(r[0], r[1], r[2], r[3]);
        const double light = o.Mean(r[0], r[1], r[2], r[3]) / p.Mean(r[0], r[1], r[2], r[3]);
        if (left > 0.12 || std::fabs(light - 1) > 0.05) std::printf("  part at %d,%d: %.3f of the pattern left, light x %.3f\n", r[0], r[1], left, light);
        CHECK(left < 0.12);
        CHECK_NEAR(light, 1.0, 0.05);
    }
}

TEST("dither blending: text, window borders, single dots, hatching two dots wide and plain areas stay exactly as they are") {
    DotPicture p;
    p.Text(10, 10);
    p.Text(60, 40);
    for (int y = 60; y < 200; ++y) p.at(20, y) = p.at(22, y) = {0.9f, 0.9f, 0.9f};   // a double border
    for (int x = 20; x < 120; ++x) p.at(x, 60) = p.at(x, 62) = {0.9f, 0.9f, 0.9f};
    for (int i = 0; i < 60; ++i) p.at(130 + i, 60 + i) = {0.9f, 0.1f, 0.1f};           // a diagonal line
    for (int i = 0; i < 40; ++i) p.at((i * 37) % 100 + 30, (i * 53) % 120 + 70) = {1, 1, 1};   // stars
    for (int y = 130; y < 200; ++y)
        for (int x = 150; x < 210; ++x)
            if (((x >> 1) + (y >> 1)) & 1) p.at(x, y) = {0, 0, 0};
    DotPicture o = p.Blended();
    int changed = 0;
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x)
            if (o.at(x, y) != p.at(x, y) && !changed++) std::printf("  first changed dot: %d,%d\n", x, y);
    CHECK_EQ(changed, 0);
}

TEST("dither blending: off by default, read from phosphor.ini, reaches the signal pass with any cable, models leave it") {
    UseIni("[default]\nsource_lines=240\n");
    CHECK(!LoadSettings("game.exe").ditherBlend);
    UseIni("[default]\ndither_blend=1\n");
    Settings s = LoadSettings("game.exe");
    CHECK(s.ditherBlend);
    CHECK(FromLive(ToLive(s)).ditherBlend);
    s.cable = 0;
    s.composite = 2;
    CHECK_EQ(rt::MakeParamsFor(s, 1920, 1080, true, false).signal.composite, 4);
    s.cable = 3;
    CHECK_EQ(rt::MakeParamsFor(s, 1920, 1080, true, false).signal.composite, 6);
    ApplyModel(s, kModelConsumer);
    CHECK(s.ditherBlend);
    Settings plain;
    CHECK(!SamePageValues(s, plain) && WritePreset(MakePreset(s, "A", "", "", "1")).find("dither") == std::string::npos);   // the game's, not the look's
    CopyPageValues(kPageSignal, plain, s);
    CHECK(!s.ditherBlend);
}

TEST("dither blending: the sample picture's dotted mist changes, and only that") {
    SampleView v;
    v.width = 720; v.height = 360; v.pixelsPerLine = 9;
    Settings s;
    s.sourceLines = 240;
    std::vector<uint32_t> a, b;
    RenderSample(s, v, a);
    s.ditherBlend = true;
    RenderSample(s, v, b);
    int inside = 0, outside = 0;
    for (int y = 0; y < v.height; ++y)
        for (int x = 0; x < v.width; ++x)
            if (a[(size_t)y * v.width + x] != b[(size_t)y * v.width + x]) ++(x > v.width * 62 / 100 && y > v.height / 2 ? inside : outside);
    CHECK(inside > 500);
    CHECK_EQ(outside, 0);
}

// Property tests: one rule checked on many generated inputs (fixed seed, so a failure repeats). They guard what past
// bugs touched: settings files that must stay in range (a NaN turned the picture black), presets that must read back
// the same look and the same bytes, and version order.
namespace {

std::mt19937& Rng() {
    static std::mt19937 rng(20261207);
    return rng;
}
int Pick(int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(Rng()); }

// The [look] keys as the preset writer lists them.
std::vector<std::string> LookKeys() {
    const std::string text = WritePreset(MakePreset(FactorySettings(), "x", "", "", "0.20.0"));
    std::vector<std::string> keys;
    const size_t look = text.find("[look]\n");
    size_t at = text.find('\n', look) + 1;
    while (at < text.size()) {
        const size_t eq = text.find('=', at), end = text.find('\n', at);
        if (eq < end) keys.push_back(text.substr(at, eq - at));
        at = end + 1;
    }
    return keys;
}

// Any value a hand-edited or downloaded file might hold.
std::string RandomValue() {
    switch (Pick(0, 6)) {
        case 0: return std::to_string(Pick(-5, 5));
        case 1: return std::to_string(Pick(-100000, 100000));
        case 2: return std::to_string(Pick(-2000, 2000) / 100.0);
        case 3: return std::to_string(Pick(0, 1000) / 1000.0);
        case 4: { static const char* odd[] = {"nan", "inf", "-inf", "0x10", "", "abc", "1e9", "-0", "1,5"}; return odd[Pick(0, 8)]; }
        case 5: return std::to_string(Pick(1000, 12000));
        default: return std::to_string(Pick(0, 1));
    }
}

std::string RandomLookSection(const std::vector<std::string>& keys) {
    std::string out;
    for (const auto& k : keys) if (Pick(0, 4)) out += k + "=" + RandomValue() + "\n";
    return out;
}

}  // namespace

TEST("property: any preset values read back as the same look and the same bytes") {
    const auto keys = LookKeys();
    CHECK(keys.size() > 20);
    for (int i = 0; i < 1500; ++i) {
        const std::string text = "[preset]\nformat=1\nname=Test " + std::to_string(i) + "\n\n[look]\n" + RandomLookSection(keys);
        const PresetRead first = ReadPreset(text, "0.20.0");
        CHECK(first.ok());
        if (!first.ok()) continue;
        const std::string canonical = WritePreset(first.preset);
        const PresetRead again = ReadPreset(canonical, "0.20.0");
        CHECK(again.ok());
        CHECK(PresetLookEquals(again.preset.look, first.preset.look, true));
        CHECK_EQ(WritePreset(again.preset), canonical);
        CHECK(canonical.find("nan") == std::string::npos && canonical.find("inf") == std::string::npos);
    }
}

TEST("property: any phosphor.ini values load clamped, and a preset of them keeps the look") {
    const auto keys = LookKeys();
    for (int i = 0; i < 400; ++i) {
        UseIni("[default]\n" + RandomLookSection(keys));
        const Settings s = LoadSettings("");
        // Loading clamps: saving the loaded look and reading it back changes nothing.
        const PresetRead r = ReadPreset(WritePreset(MakePreset(s, "x", "", "", "0.20.0")), "0.20.0");
        CHECK(r.ok());
        CHECK(PresetLookEquals(r.preset.look, s, true));
        CHECK(s.beamMax >= s.beamMin);
        CHECK(s.gamma == s.gamma && s.blur == s.blur && s.brightness == s.brightness && s.temperature == s.temperature);
    }
}

TEST("property: preset version order is a total order that compares numbers part by part") {
    auto version = [] { return std::to_string(Pick(0, 2)) + "." + std::to_string(Pick(0, 30)) + "." + std::to_string(Pick(0, 12)); };
    auto sign = [](int v) { return (v > 0) - (v < 0); };
    for (int i = 0; i < 3000; ++i) {
        const auto a = version(), b = version(), c = version();
        CHECK_EQ(ComparePresetVersions(a, a), 0);
        CHECK_EQ(sign(ComparePresetVersions(a, b)), -sign(ComparePresetVersions(b, a)));
        if (ComparePresetVersions(a, b) <= 0 && ComparePresetVersions(b, c) <= 0) CHECK(ComparePresetVersions(a, c) <= 0);
        int pa[3], pb[3];
        std::sscanf(a.c_str(), "%d.%d.%d", &pa[0], &pa[1], &pa[2]);
        std::sscanf(b.c_str(), "%d.%d.%d", &pb[0], &pb[1], &pb[2]);
        const int expect = std::lexicographical_compare(pa, pa + 3, pb, pb + 3) ? -1 : std::lexicographical_compare(pb, pb + 3, pa, pa + 3) ? 1 : 0;
        CHECK_EQ(sign(ComparePresetVersions(a, b)), expect);
    }
}

// ---------------------------------------------------------------- which programs are games (0.31)

TEST("an Xbox PC game (Game Pass) is a game: installed in XboxGames") {
    // EeK 0.30: Marvel Cosmic Invasion (G:\XboxGames\...\Content\Game.exe) wasn't found, the Xbox app was.
    CHECK(FindGameEvidence(L"G:\\XboxGames\\MARVEL Cosmic Invasion\\Content\\Game.exe", {}) == GameEvidence::Strong);
    CHECK(IgnoredCategory(L"XboxPcApp.exe") != nullptr);
    CHECK(IgnoredCategory(L"G:\\XboxGames\\MARVEL Cosmic Invasion\\Content\\Game.exe") == nullptr);
    GameFacts game;
    game.otherApi = true;
    game.evidence = GameEvidence::Strong;
    CHECK_EQ(GameScore(game), 2);
}

TEST("game signs: engines, SDKs and two different weak signs") {
    CHECK(FindGameEvidence(L"C:\\Games\\x.exe", {L"UnityPlayer.dll"}) == GameEvidence::Strong);
    CHECK(FindGameEvidence(L"C:\\Games\\Foo-Win64-Shipping.exe", {}) == GameEvidence::Strong);
    CHECK(FindGameEvidence(L"C:\\Games\\x.exe", {L"xinput1_4.dll", L"XINPUT1_3.dll"}) == GameEvidence::None);   // one family
    CHECK(FindGameEvidence(L"C:\\Games\\x.exe", {L"xinput1_4.dll", L"C:\\Games\\fmod.dll"}) == GameEvidence::Weak);
    CHECK(FindGameEvidence(L"C:\\Tools\\x.exe", {}) == GameEvidence::None);
}

TEST("Notepad, browsers and the person's own list are never games; listed games always are") {
    IgnoredApps none, mine;
    mine.Set(L"MyTool.exe", true);
    CHECK(none.NeverTheGame(L"C:\\Program Files\\WindowsApps\\Notepad\\Notepad.exe", L""));
    CHECK(none.NeverTheGame(L"firefox.exe", L""));
    CHECK(none.NeverTheGame(L"C:\\Windows\\System32\\anything.exe", L"C:\\Windows"));
    CHECK(!none.NeverTheGame(L"C:\\WindowsGames\\x.exe", L"C:\\Windows"));   // only inside the folder itself
    CHECK(mine.NeverTheGame(L"D:\\Tools\\MyTool.exe", L""));
    CHECK(!mine.NeverTheGame(L"D:\\Games\\Game.exe", L""));
    GameFacts f;
    f.notGame = true;
    f.otherApi = f.fullscreen = true;
    CHECK_EQ(GameScore(f), 0);
    f.filtered = true;   // marked "Not a game" while the filter is in it (0.31 review): still hidden
    CHECK_EQ(GameScore(f), 0);
    f.filtered = false;
    f.listed = true;   // switched on on purpose
    CHECK_EQ(GameScore(f), 3);
    f.filtered = true;
    CHECK_EQ(GameScore(f), 4);
}

TEST("the game shown follows the program in front unless a game Phosphor is on runs") {
    // EeK 0.30: the Xbox app stayed shown after its game came to the front.
    CHECK(FollowForeground(2, 1));    // an unlisted program shown: the one in front wins
    CHECK(FollowForeground(1, 2));
    CHECK(FollowForeground(0, 1));
    CHECK(!FollowForeground(3, 2));   // a listed game stays shown
    CHECK(!FollowForeground(4, 2));
    CHECK(FollowForeground(4, 3));    // a second listed game, the first still open with its filter: it gets the filter too
    CHECK(FollowForeground(3, 3));    // another listed game comes up
    CHECK(!FollowForeground(1, 0));   // never a non-game
}

TEST("a report leaves out folder names and the owner's name") {
    const std::vector<std::string> owner = {"Dana", "DANA-PC", "Dana Smith"};
    const auto hide = [&](const char* t) { return HidePersonal(t, owner); };
    CHECK_EQ(hide("Settings: C:\\People\\Dana Smith\\My Games\\Phosphor\\Data\\phosphor.ini"), std::string("Settings: phosphor.ini"));
    CHECK_EQ(hide("load D:/Dana/a.b/game.exe failed (5)"), std::string("load game.exe failed (5)"));
    CHECK_EQ(hide("folder \"C:\\People\\Dana Smith\" is full"), std::string("folder \"<folder>\" is full"));
    CHECK_EQ(hide("C:\\People\\Dana Smith couldn't be opened"), std::string("<folder>"));   // no way to tell where the name ends
    CHECK_EQ(hide("profiles=\\\\nas\\Dana\\Looks\nglow=0.5"), std::string("profiles=<folder>\nglow=0.5"));
    CHECK_EQ(hide("C:\\Secret\\a.dll, E:\\Private\\b.dll"), std::string("a.dll, b.dll"));
    CHECK_EQ(hide("file:///media/dana/Games/x.exe"), std::string("file://x.exe"));
    CHECK_EQ(hide("/media/dana/.steam/Best Game/run.exe"), std::string("run.exe"));
    CHECK_EQ(hide("DANA's save on dana-pc, Danaher stays"), std::string("<name>'s save on <name>, Danaher stays"));
    CHECK_EQ(hide("0.18 ms per frame, 256 x 224, 4:3, and/or"), std::string("0.18 ms per frame, 256 x 224, 4:3, and/or"));
    CHECK_EQ(hide("C:\\"), std::string("<folder>"));
    CHECK_EQ(hide("Settings: D:\\Games;Old\\a=b\\Private\\phosphor.ini"), std::string("Settings: phosphor.ini"));
    CHECK_EQ(hide("C:\\Secret\\a.dll;E:\\Private\\b.dll"), std::string("a.dll;b.dll"));
    // Any path, wherever it stands: no folder is left.
    unsigned seed = 7;
    const auto next = [&](unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 16) % n; };
    const char* starts[] = {"C:\\", "z:/", "\\\\server\\", "/home/", "/run/media/"};
    const char* files[] = {"game.exe", "phosphor.ini", "", "a b.dll"};
    for (int i = 0; i < 500; ++i) {
        std::string t = next(2) ? "x " : "[g.exe] ";
        const char* start = starts[next(5)];
        t += start;
        for (unsigned k = 0; k <= next(4); ++k) t += std::string("Private") + (next(2) ? " Folder.old" : "") + (start[0] == '/' || start[1] == '/' ? "/" : "\\");
        t += files[next(4)];
        t += next(2) ? "\n" : ", then C:\\Private\\";
        const std::string out = HidePersonal(t, {});
        if (out.find("Private") != std::string::npos) std::printf("left in: %s\n", t.c_str());
        CHECK(out.find("Private") == std::string::npos);
    }
}

TEST("a long session's filter cost lines don't push out the rest of the log") {
    std::string log = "[a.exe] No picture from this game yet.\n";
    for (int i = 0; i < 2000; ++i) log += "[b.exe] Filter cost: 0.296 ms per frame on the GPU (average of 551 frames).\n";
    log += "[c.exe] Filter cost: 1.000 ms per frame on the GPU (average of 60 frames).";
    CHECK_EQ(OneCostLine(log), std::string("[a.exe] No picture from this game yet.\n"
                                           "[b.exe] Filter cost: 0.296 ms per frame on the GPU (average of 551 frames).\n"
                                           "[c.exe] Filter cost: 1.000 ms per frame on the GPU (average of 60 frames)."));
    CHECK_EQ(OneCostLine(""), std::string());
}

TEST("a report has what a fix needs, and the end of the log") {
    ReportInfo r;
    r.made = "2026-12-31 02:20";
    r.version = "0.56.0 Stable";
    r.system = "Windows 11 (10.0.26100)";
    r.cards = {"Test Card, driver 1.2.3.4"};
    r.screens = {"2560 x 1440, 360 Hz, 100%, HDR off, main"};
    r.games.push_back({"Best Game", "best.exe", false, "Filter off.", {"DirectX 12, 64-bit"}, "glow=0.5\r\nmask=1\r\n"});
    r.games.push_back({"Other", "other.exe", true, "Starting", {}, ""});
    r.defaults = IniSection("; note\r\n[app]\r\nprofiles=C:\\Me\r\n[Default]\r\nsource_lines=240\r\n[x.exe]\r\nglow=1\r\n", "default");
    for (int i = 0; i < 20000; ++i) r.log += "[best.exe] line " + std::to_string(i) + "\r\n";
    const std::string t = ReportText(r);
    for (const char* want : {"Phosphor: 0.56.0 Stable\n", "Windows 11 (10.0.26100)\n", "Test Card, driver 1.2.3.4\n", "2560 x 1440",
                             "Best Game (best.exe), closed\n  Games tab: Filter off.\n  DirectX 12, 64-bit\n  Settings:\n    glow=0.5\n    mask=1\n",
                             "Other (other.exe), running\n", "  Settings: the default ones\n", "== Default settings ==\nsource_lines=240\n\n",
                             "[best.exe] line 19999\n"}) {
        if (t.find(want) == std::string::npos) std::printf("missing: %s\n", want);
        CHECK(t.find(want) != std::string::npos);
    }
    CHECK(t.find("line 100\n") == std::string::npos);
    CHECK(t.size() < kReportLogBytes + 4096);
    CHECK_EQ(LogEnd("one\ntwo\nthree\n", 8), std::string("three\n"));   // whole lines only
}

TEST("the game card says when a game's picture isn't filtered") {
    // Until 0.52.0 the card said "Starting the filter" for good, or "Filter on." when nothing was drawn.
    CHECK(!NoPictureComes(false, 5000));
    CHECK(NoPictureComes(false, 15000));
    CHECK(!NoPictureComes(true, 60000));
    // Until 0.54.0 it said "Filter on." for a game whose picture was seen once and never filtered.
    CHECK(!NothingDrawn(true, 0, 4000));
    CHECK(NothingDrawn(true, 0, 5000));
    CHECK(!NothingDrawn(false, 0, 60000));
    CHECK(!NothingDrawn(true, 1, 60000));
    uint32_t missed = 0, output = 0;
    for (int i = 0; i < 1000; ++i) output = OutputAfterFrame(output, false, false, missed);
    CHECK_EQ(output, 0u);                     // off: nothing to draw
    for (int i = 0; i < 300; ++i) output = OutputAfterFrame(output, true, false, missed);
    CHECK_EQ(output, 0u);                     // still making the shaders
    CHECK_EQ(output = OutputAfterFrame(output, true, false, missed), kOutputCantDraw);
    CHECK_EQ(OutputAfterFrame(1, true, true, missed), 1u);    // draws after all
    CHECK_EQ(OutputAfterFrame(2, true, false, missed), 2u);   // a format of its own: the card has another line for that
    CHECK_EQ(OutputAfterFrame(output, false, false, missed), 0u);   // switched off
}

TEST("ignored apps: names only, any case, no repeats; built-in ones can be unchecked and come back") {
    IgnoredApps a;
    a.Set(L"C:\\a\\Tool.EXE", true);
    a.Set(L"TOOL.exe", true);
    CHECK_EQ(JoinNameList(a.added), std::wstring(L"tool.exe"));
    CHECK(a.Ignores(L"D:\\x\\tool.exe"));
    a.Set(L"tool.exe", false);
    CHECK(a.added.empty() && a.unchecked.empty() && !a.Ignores(L"tool.exe"));
    CHECK(a.Ignores(L"Discord.exe"));
    a.Set(L"C:\\Discord\\Discord.exe", false);
    CHECK_EQ(JoinNameList(a.unchecked), std::wstring(L"discord.exe"));
    CHECK(!a.Ignores(L"discord.exe") && !a.NeverTheGame(L"C:\\Discord\\Discord.exe", L"C:\\Windows"));
    a.Set(L"mspaint.exe", false);   // also one in the Windows folder
    CHECK(!a.NeverTheGame(L"C:\\Windows\\System32\\mspaint.exe", L"C:\\Windows"));
    a.Set(L"discord.exe", true);
    CHECK(a.added.empty() && a.Ignores(L"discord.exe"));
    CHECK_EQ(SplitNameList(L" a.exe ,\n,A.EXE").size(), (size_t)1);
}

TEST("ignored apps: the built-in list leaves out what people filter, and has no app twice") {
    std::set<std::wstring> all;
    for (const auto& group : BuiltInIgnored())
        for (const auto* app : group.apps) CHECK(all.insert(app).second);
    for (const wchar_t* app : {L"chrome.exe", L"firefox.exe", L"photos.exe", L"microsoft.media.player.exe", L"spotify.exe", L"plex.exe",
                               L"bigbox.exe", L"playnite.fullscreenapp.exe", L"parsecd.exe"})
        CHECK(!all.count(app));
    const IgnoredApps a;
    CHECK(a.NeverTheGame(L"chrome.exe", L"") && a.NeverTheGame(L"photos.exe", L""));   // but they never come up as the game
    CHECK(!a.NeverTheGame(L"bigbox.exe", L""));
}

// ---------------------------------------------------------------- presets and the model's tube and bezel (0.31)

TEST("a preset made without a tube gets its model's tube and bezel when the switch is on") {
    // EeK 0.30: "Tube and bezel" did nothing for presets (every starter preset is flat, model_shape=0).
    const PresetRead r = ReadPreset("[preset]\nformat=1\nname=P\n[look]\ncrt_model=2\nmodel_shape=0\nbezel=0\n", "0.31.0");
    CHECK(r.ok());
    Settings s = FactorySettings();
    UsePresetOn(s, r.preset, true);
    Settings bvm;
    ApplyModelShape(bvm, kModelBvm);
    CHECK_EQ(s.bezel, bvm.bezel);
    CHECK(s.curve == bvm.curve);
    CHECK_EQ(s.model, (int)kModelCustom);
    CHECK_EQ(s.baseModel, (int)kModelBvm);
    Settings off = FactorySettings();
    UsePresetOn(off, r.preset, false);
    CHECK_EQ(off.bezel, 0);
}

TEST("a preset's own tube and bezel win over its model's") {
    const PresetRead r = ReadPreset("[preset]\nformat=1\nname=P\n[look]\ncrt_model=1\nmodel_shape=1\nbezel=3\nscreen_curve=0.5\n", "0.31.0");
    Settings s = FactorySettings();
    UsePresetOn(s, r.preset, true);
    CHECK_EQ(s.bezel, 3);
    CHECK(std::fabs(s.curve - 0.5f) < 1e-6f);
}

TEST("a preset's game type is used when it has one, kept when it doesn't") {
    // EeK 0.30: "Pixel art, clean" left Game type on 3D.
    const PresetRead pixel = ReadPreset("[preset]\nformat=1\nname=P\n[look]\ngame_type=1\n", "0.31.0");
    CHECK_EQ(pixel.preset.gameType, 1);
    Settings s = FactorySettings();
    UsePresetOn(s, pixel.preset, false);
    CHECK(s.decimateX);
    CHECK(!s.lineAverage);
    const PresetRead none = ReadPreset("[preset]\nformat=1\nname=P\n[look]\nmask_type=2\n", "0.31.0");
    CHECK_EQ(none.preset.gameType, -1);
    UsePresetOn(s, none.preset, false);
    CHECK(s.decimateX);   // kept
    CHECK(WritePreset(pixel.preset).find("game_type=1\n") != std::string::npos);
    CHECK(WritePreset(none.preset).find("game_type") == std::string::npos);
}

TEST("changed model values (Custom) still know their model's tube") {
    Settings s = FactorySettings();
    ApplyModel(s, kModelConsumer);
    CHECK_EQ(s.baseModel, (int)kModelConsumer);
    s.model = kModelCustom;   // a value changed by hand
    CHECK_EQ(ShapeModel(s), (int)kModelConsumer);
    Settings old;             // a Custom profile from before 0.31: no base_model
    CHECK_EQ(ShapeModel(old), (int)kModelPvm);
    ApplySettingValue(old, "base_model", "5");
    CHECK_EQ(ShapeModel(old), (int)kModelArcade);
}

TEST("Reset page: each page puts back only its own values, and all pages together put back everything") {
    const Settings base = FactorySettings();
    Settings changed = base;
    ApplyModel(changed, kModelArcade);   // every value a model sets, beam widths included
    changed.sourceLines = 224; changed.aspect = 1; changed.mask = 3; changed.cable = 4; changed.gamma = 2.7f;
    changed.curve = 0.6f; changed.bezel = 4; changed.bezelColor = 1; changed.hdrOutput = true;
    Settings t = changed;
    CopyPageValues(kPagePicture, base, t);
    CHECK_EQ(t.sourceLines, base.sourceLines);
    CHECK_EQ(t.aspect, base.aspect);
    CHECK(t.hdrOutput);   // not on a page (0.58)
    CHECK_EQ(t.mask, 3);   // other pages untouched
    CHECK_EQ(t.bezel, 4);
    for (int page = 0; page < kSettingsPages; ++page) CopyPageValues(page, base, t);
    CHECK(PresetLookEquals(t, base, true));
    CHECK_EQ(t.bezelColor, base.bezelColor);
    CHECK_EQ(t.sourceLines, base.sourceLines);
}

TEST("video players: music and video apps can be added as players, browsers and Notepad can't (0.31 review)") {
    CHECK(!IgnoredApps().NeverAPlayer(L"C:\\Program Files\\Plex\\Plex HTPC.exe"));
    CHECK(!IgnoredApps().NeverAPlayer(L"C:\\foobar2000\\foobar2000.exe"));
    CHECK(!IgnoredApps().NeverAPlayer(L"C:\\mpv\\mpv.exe"));
    CHECK(IgnoredApps().NeverAPlayer(L"C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe"));
    CHECK(IgnoredApps().NeverAPlayer(L"C:\\Windows\\notepad.exe"));
}

TEST("mpv export: a bezel always gets room around the picture, whatever Picture size says (0.31 review)") {
    Settings s;
    s.bezel = 1;
    s.bezelFit = false;
    CHECK(MpvShader(s, "1").find("r.zw *= f;") != std::string::npos);
    s.bezel = 0;
    CHECK(MpvShader(s, "1").find("r.zw *= f;") == std::string::npos);
}

// ---- Golden pictures (0.31): each CRT model's sample picture against a saved reference in tests/golden/. A change
// to the look shows up here; when it is meant, run PHOSPHOR_UPDATE_GOLDEN=1 tests/unit/run.sh and look at the new
// .ppm files before committing them.
TEST("golden: every CRT model's sample picture matches its reference") {
    const bool update = std::getenv("PHOSPHOR_UPDATE_GOLDEN") != nullptr;
    fs::create_directories("tests/golden");
    for (int m = kModelPvm; m < kModelCount; ++m) {
        Settings s;
        ApplyModel(s, m);
        const int w = 160, h = 60;
        const auto px = Sample(s, w, h, 9.0);
        const std::string path = "tests/golden/model-" + std::to_string(m) + ".ppm";
        if (update) {
            std::ofstream f(path, std::ios::binary);
            f << "P6\n" << w << " " << h << "\n255\n";
            for (uint32_t p : px) for (int c = 0; c < 3; ++c) f.put((char)Chan(p, c));
            continue;
        }
        std::ifstream f(path, std::ios::binary);
        std::string magic;
        int fw = 0, fh = 0, maxv = 0;
        f >> magic >> fw >> fh >> maxv;
        f.get();
        CHECK(f.good() && magic == "P6" && fw == w && fh == h);
        if (!f.good() || fw != w || fh != h) continue;
        int worst = 0, off = 0;
        for (uint32_t p : px)
            for (int c = 0; c < 3; ++c) {
                const int d = std::abs(Chan(p, c) - (int)(uint8_t)f.get());
                worst = std::max(worst, d);
                if (d > 2) ++off;
            }
        if (off) std::printf("  model %d: %d values differ, by up to %d\n", m, off, worst);
        CHECK_EQ(off, 0);
    }
}

// ---------------------------------------------------------------- preset suggestions (0.38)

namespace {
const char* kSmallList =
    "[suggest]\nformat=1\nversion=3\nlegacy_api=pc\n"
    "[consoles]\nmd=Sega Genesis|console-genesis-composite.phosphor\nps=PlayStation|console-playstation-composite.phosphor\n"
    "gb=Game Boy|\npc=Older PC game|pc-trinitron-monitor.phosphor\n"
    "[programs]\nretroarch.exe=cores\nduckstation*=ps\nduckstation-gb.exe=gb\n"
    "[cores]\ngenesis_plus_gx*=md\npcsx_rearmed=ps\n"
    "[folders]\nsega classics=md\n";
}  // namespace

TEST("suggest: the list this repository publishes reads cleanly and names only presets in the library") {
    const SuggestList list = ParseSuggestList(ReadRepoFile("presets/suggest.txt"));
    CHECK(list.ok());
    CHECK(list.version >= 1);
    CHECK(list.consoles.size() >= 20);
    for (const auto& c : list.consoles) {
        if (c.preset.empty()) continue;
        if (!FindBuiltInPreset(c.preset)) check::Fail(__FILE__, __LINE__, "not in the library: " + c.preset);
    }
    // Every emulator the list names is also one the Games tab treats as a game (game_filter.cpp IsEmulator).
    for (const auto& r : list.programs) {
        if (r.pattern.back() == '*') continue;
        if (!IsEmulator(std::wstring(r.pattern.begin(), r.pattern.end())))
            check::Fail(__FILE__, __LINE__, "not in IsEmulator: " + r.pattern);
    }
    // Spot checks on the shipped list.
    auto console = [&](const char* path, const char* core = "") {
        SuggestFacts f;
        f.exePath = path;
        f.core = core;
        const SuggestMatch m = MatchConsole(list, f);
        return m.console ? m.console->id : std::string("-");
    };
    CHECK_EQ(console("C:\\Emu\\Dolphin-x64\\Dolphin.exe"), std::string("gamecube"));
    CHECK_EQ(console("C:\\Emu\\DuckStation\\duckstation-qt-x64-ReleaseLTCG.exe"), std::string("playstation"));
    CHECK_EQ(console("C:\\RetroArch-Win64\\retroarch.exe", "genesis_plus_gx"), std::string("mega_drive"));
    CHECK_EQ(console("C:\\RetroArch-Win64\\retroarch.exe", "snes9x"), std::string("snes"));
    CHECK_EQ(console("C:\\RetroArch-Win64\\retroarch.exe", "mupen64plus_next_gles3"), std::string("n64"));
    CHECK_EQ(console("D:\\SteamLibrary\\steamapps\\common\\Sega Classics\\SEGAGameRoom.exe"), std::string("mega_drive"));
    CHECK_EQ(console("C:\\Games\\Cyberpunk 2077\\bin\\x64\\Cyberpunk2077.exe"), std::string("-"));
}

TEST("suggest: program, core, folder and old DirectX rules find the console; exact names beat '*'") {
    const SuggestList list = ParseSuggestList(kSmallList);
    CHECK(list.ok());
    CHECK_EQ(list.version, 3L);
    auto match = [&](const char* path, const char* core, bool legacy) {
        SuggestFacts f;
        f.exePath = path;
        f.core = core;
        f.legacyApi = legacy;
        return MatchConsole(list, f);
    };
    SuggestMatch m = match("C:/Emu/RetroArch/RetroArch.EXE", "Genesis_Plus_GX_Wide", false);
    CHECK(m.perConsole);
    CHECK(m.console && m.console->id == "md");
    m = match("C:\\Emu\\RetroArch\\retroarch.exe", "", false);   // no core loaded yet: per console, none known
    CHECK(m.perConsole);
    CHECK(m.console == nullptr);
    m = match("C:\\Emu\\RetroArch\\retroarch.exe", "unknown_core", true);   // RetroArch never falls back to the API
    CHECK(m.console == nullptr);
    m = match("C:\\Emu\\duckstation-gb.exe", "", false);   // the exact rule wins over duckstation*
    CHECK(m.console && m.console->id == "gb");
    CHECK(!m.perConsole);
    m = match("C:\\Emu\\DuckStation-Qt.exe", "", false);
    CHECK(m.console && m.console->id == "ps");
    m = match("E:\\steam\\steamapps\\common\\Sega Classics\\SEGAGameRoom.exe", "", true);   // folder before the API
    CHECK(m.console && m.console->id == "md");
    m = match("C:\\sega classics", "", false);   // the program's own name is not a folder
    CHECK(m.console == nullptr);
    m = match("C:\\Games\\Old\\game.exe", "", true);
    CHECK(m.console && m.console->id == "pc");
    m = match("C:\\Games\\New\\game.exe", "", false);
    CHECK(m.console == nullptr);
    CHECK(!MatchConsole(SuggestList{}, SuggestFacts{}).console);
}

TEST("suggest: a list with a broken line is refused whole; unknown sections and keys are skipped") {
    auto err = [](const std::string& text) { return ParseSuggestList(text).error; };
    const std::string head = "[suggest]\nformat=1\nversion=1\n[consoles]\nmd=Sega Genesis|console-genesis-composite.phosphor\n";
    CHECK(err(head) == SuggestError::None);
    CHECK(err(head + "[programs]\nx.exe=nope\n") == SuggestError::BadEntry);          // unknown console
    CHECK(err(head + "[programs]\nx.exe=md\nx.exe=md\n") == SuggestError::BadEntry);  // listed twice
    CHECK(err(head + "[programs]\nX.exe=md\n") == SuggestError::BadEntry);            // upper case
    CHECK(err(head + "[programs]\na*b.exe=md\n") == SuggestError::BadEntry);          // '*' not at the end
    CHECK(err(head + "[programs]\n*=md\n") == SuggestError::BadEntry);                // matches everything
    CHECK(err(head + "[programs]\n..\\x.exe=md\n") == SuggestError::BadEntry);        // a path
    CHECK(err(head + "[cores]\nsnes=cores\n") == SuggestError::BadEntry);              // "cores" only in [programs]
    CHECK(err(head + "[consoles]\nMD2=X|\n") == SuggestError::BadEntry);              // id
    CHECK(err(head + "[consoles]\nmd2=X|../evil.phosphor\n") == SuggestError::BadEntry);   // preset file name
    CHECK(err(head + "[consoles]\nmd2=" + std::string(41, 'x') + "|\n") == SuggestError::BadEntry);   // name too long
    CHECK(err(head + "[consoles]\nmd=Again|\n") == SuggestError::BadEntry);           // console listed twice
    CHECK(err("[suggest]\nformat=1\nversion=1\nlegacy_api=nope\n") == SuggestError::BadEntry);
    CHECK(err("[suggest]\nformat=2\nversion=9\n") == SuggestError::NewerFormat);
    CHECK(err("[suggest]\nversion=9\n") == SuggestError::NotList);
    CHECK(err("") == SuggestError::Empty);
    CHECK(err(std::string("[suggest]\0format=1", 18)) == SuggestError::NotList);
    CHECK(err(head + std::string(kSuggestMaxBytes, ';')) == SuggestError::TooBig);
    const SuggestList later = ParseSuggestList(head + "future_key=1\n[titles]\nanything goes here=md\n[programs]\nx.exe=md\n");
    CHECK(later.ok());
    CHECK_EQ(later.programs.size(), (size_t)1);
    // A rule may come before the console it names.
    CHECK(err("[suggest]\nformat=1\nversion=1\n[programs]\nx.exe=md\n[consoles]\nmd=Sega Genesis|\n") == SuggestError::None);
}

TEST("suggest: console sections, core names and the Not now list") {
    CHECK_EQ(ConsoleSection("RetroArch.exe", "mega_drive"), std::string("retroarch.exe@mega_drive"));
    CHECK_EQ(SectionProgram("retroarch.exe@mega_drive"), std::string("retroarch.exe"));
    CHECK_EQ(SectionConsole("retroarch.exe@mega_drive"), std::string("mega_drive"));
    CHECK_EQ(SectionProgram("retroarch.exe"), std::string("retroarch.exe"));
    CHECK_EQ(SectionConsole("retroarch.exe"), std::string());
    CHECK_EQ(SectionProgram("me@home.exe"), std::string("me@home.exe"));   // '@' in a program's own name
    CHECK_EQ(SectionConsole("me@home.exe"), std::string());
    CHECK_EQ(SectionConsole("@nes"), std::string());
    CHECK_EQ(LibretroCore("Genesis_Plus_GX_libretro.dll"), std::string("genesis_plus_gx"));
    CHECK_EQ(LibretroCore("_libretro.dll"), std::string());
    CHECK_EQ(LibretroCore("d3d11.dll"), std::string());
    const auto list = ParseSectionList(" Dolphin.exe, retroarch.exe@nes,,dolphin.exe ");
    CHECK_EQ(list.size(), (size_t)2);
    CHECK_EQ(JoinSectionList(list), std::string("dolphin.exe, retroarch.exe@nes"));
    CHECK_EQ(JoinSectionList({"a,b", "c"}), std::string("c"));
}

TEST("linux: a Windows game in Wine goes by its .exe, anything else by its own file") {
    using linux_game::PickGamePath;
    const std::string wine = "/usr/lib/wine/wine64-preloader";
    const std::vector<std::string> files = {"/usr/lib/libc.so.6", "/games/tool.exe", "/games/My Game/Game.EXE"};
    CHECK_EQ(PickGamePath(wine, "C:\\my game\\game.exe", files), std::string("/games/My Game/Game.EXE"));
    CHECK_EQ(PickGamePath(wine, "Game", {files[0], files[2]}), std::string("/games/My Game/Game.EXE"));   // renamed by its launcher
    CHECK_EQ(PickGamePath(wine, "Game", {files[0]}), std::string());
    CHECK_EQ(PickGamePath("/usr/bin/retroarch", "retroarch", files), std::string("/usr/bin/retroarch"));
}

TEST("linux: anti-cheat is found by name, Steam number, loaded libraries, and up to three folders above the game") {
    using linux_game::AntiCheatOf;
    const fs::path common = g_dir / "common", top = common / "game";
    fs::create_directories(top / "a" / "b" / "c");
    const std::string near = (top / "a" / "b" / "game.exe").string(), far = (top / "a" / "b" / "c" / "game.exe").string();
    CHECK_EQ(AntiCheatOf(near, ""), std::string());
    fs::create_directories(common / "BattlEye");   // another game's
    CHECK_EQ(AntiCheatOf(near, ""), std::string());
    fs::create_directories(top / "EasyAntiCheat");
    CHECK_EQ(AntiCheatOf(near, ""), std::string("Easy Anti-Cheat"));
    CHECK_EQ(AntiCheatOf(far, ""), std::string("Easy Anti-Cheat"));
    fs::remove_all(top / "EasyAntiCheat");
    CHECK_EQ(AntiCheatOf((top / "cs2.exe").string(), ""), std::string("Valve Anti-Cheat"));
    CHECK_EQ(AntiCheatOf((top / "cs2").string(), ""), std::string("Valve Anti-Cheat"));   // the Linux program
    CHECK_EQ(AntiCheatOf((top / "hl2_linux").string(), "440"), std::string("Valve Anti-Cheat"));
    CHECK_EQ(AntiCheatOf(near, "", {"/x/easyanticheat_x64.so"}), std::string("Easy Anti-Cheat"));
    fs::remove_all(common);
}

TEST("linux: the window sees a game's file while the game runs, and its changes reach the game") {
    using namespace linux_link;
    ControlBlock* window = MakeControl();
    const ControlBlock* game = OpenControl();
    CHECK(window && game);
    if (!window || !game) return;
    Settings s;
    s.sourceLines = 240;
    const uint32_t before = game->generation;
    WriteControl(window, "game.exe", s, Hotkeys(), true);
    CHECK_EQ(game->generation, before + 1);
    CHECK_EQ(game->sequence % 2, 0u);
    CHECK_EQ(std::string(game->exe), std::string("game.exe"));
    CHECK_EQ(FromLive(game->settings).sourceLines, 240);
    CHECK_EQ(MakeControl()->generation, before + 1);   // opening the window again keeps it

    // A process of its own, as its lock ends with it
    int ready[2], end[2];
    CHECK(pipe(ready) == 0 && pipe(end) == 0);
    const pid_t pid = fork();
    if (pid == 0) {
        close(end[1]);
        GameBlock* b = OpenGame("Game.exe", "/games/Game.exe", "");
        if (b) { InitStatus(&b->status, kApiVulkan); WriteStatus(&b->status, true, 0.2f, 240, 7, true, 1, 1); }
        char c = b ? 1 : 0;
        if (write(ready[1], &c, 1) != 1 || read(end[0], &c, 1) < 0) _exit(1);
        _exit(0);
    }
    char ok = 0;
    CHECK(read(ready[0], &ok, 1) == 1 && ok == 1);
    std::vector<Game> games = Games();
    CHECK_EQ(games.size(), (size_t)1);
    if (games.size() == 1) {
        CHECK(games[0].running);
        CHECK_EQ(std::string(games[0].block.exe), std::string("Game.exe"));
        CHECK_EQ(games[0].block.status.frames, (uint64_t)7);
        Forget(games[0]);   // still running: kept
        CHECK_EQ(Games().size(), (size_t)1);
    }
    close(end[1]);
    waitpid(pid, nullptr, 0);
    games = Games();
    CHECK_EQ(games.size(), (size_t)1);
    if (games.size() == 1) {
        CHECK(!games[0].running);
        Forget(games[0]);
    }
    CHECK(Games().empty());
}

TEST("settings: everything saved reads back the same, and the HDR key is there only while on") {
    Settings s;
    ApplyModel(s, kModelArcade);
    s.sourceLines = 240; s.aspect = 1; s.decimateX = true; s.blackLevel = 0.035f; s.bezel = 2; s.maskSoft = true; s.composite = 2;
    s.enabledAtStart = false;
    for (bool hdr : {false, true}) {
        s.hdrOutput = hdr;
        Settings back;
        for (const auto& [key, value] : SettingsValues(s))
            if (!value.empty()) ApplySettingValue(back, key, value);
        CHECK(SettingsValues(back) == SettingsValues(s));
        CHECK_EQ(back.hdrOutput, hdr);
    }
}

TEST("linux: saving a game's look keeps the rest of its file, and [default] keeps the other sections") {
    using namespace linux_store;
    const std::string ini = SettingsPath();
    Write(ini, "; mine\n[default]\nblur = 0.90\n\n[app]\ntheme=1\n");
    Settings s;
    s.blur = 0.25f;
    CHECK(SaveProfiles("", SharedProfiles(s, s)));
    CHECK(ReadRepoFile(ini).find("default saved") == std::string::npos);
    CHECK(SetAppValue("hotkeys", "toggle", "Ctrl+F6"));
    const std::string text = ReadRepoFile(ini);
    CHECK_EQ(text.find("; mine\n[default]\nblur=0.25\n"), (size_t)0);
    CHECK(text.find("\n\n[app]\ntheme=1\n") != std::string::npos);
    CHECK_EQ(LoadHotkeys().toggle, 0x75u | (kModCtrl << 16));
    CHECK(SetAppValue("app", "theme", ""));
    CHECK_EQ(ReadIniValue("app", "theme"), std::string());

    CHECK(!HasProfile("Game.exe"));
    s.sourceLines = 200;
    CHECK(SaveLinuxProfile("Game.exe", s));
    CHECK(SaveLinuxProfile("game.EXE", s));   // any case: one profile
    CHECK_EQ(LoadSettings("game.exe").sourceLines, 200);
    DeleteProfile("game.exe");
    CHECK(!HasProfile("Game.exe"));
    fs::remove(ini);
}

TEST("linux: games are listed once, with the name Steam has for them") {
    using namespace linux_store;
    const fs::path lib = g_dir / "lib" / "steamapps";
    fs::create_directories(lib / "common" / "PK");
    Write((lib / "appmanifest_123.acf").string(), "\"AppState\"\n{\n\t\"appid\"\t\t\"123\"\n\t\"name\"\t\t\"Pixel Knight Saga\"\n}\n");
    linux_link::GameBlock b{};
    std::snprintf(b.exe, sizeof(b.exe), "PK.exe");
    std::snprintf(b.path, sizeof(b.path), "%s", (lib / "common" / "PK" / "PK.exe").c_str());
    CHECK_EQ(Describe(b).name, std::string("PK"));
    std::snprintf(b.steamApp, sizeof(b.steamApp), "123");
    CHECK_EQ(Describe(b).name, std::string("Pixel Knight Saga"));
    CHECK(Describe(b).windows);
    std::snprintf(b.steamApp, sizeof(b.steamApp), "../1");
    CHECK_EQ(Describe(b).name, std::string("PK"));
    std::snprintf(b.exe, sizeof(b.exe), "a\tb");
    CHECK(Describe(b).exe.empty());

    CHECK(SaveGames({{"PK.exe", "Pixel Knight Saga", true}, {"drift", "Neon Drift", false}, {"pk.EXE", "again", true}}));
    const auto games = LoadGames();
    CHECK_EQ(games.size(), (size_t)2);
    CHECK(games[0].windows && !games[1].windows);
    CHECK_EQ(games[1].name, std::string("Neon Drift"));
    fs::remove_all(g_dir / "lib");
}

// A game process for the window tests: runs until Stop, and does what `step` sends it (a letter each).
struct FakeGame {
    int to[2], from[2];
    pid_t pid;
    explicit FakeGame(const char* exe) {
        CHECK(pipe(to) == 0 && pipe(from) == 0);
        pid = fork();
        if (pid == 0) {
            close(to[1]);
            linux_link::GameBlock* b = linux_link::OpenGame(exe, std::string("/games/") + exe, "");
            if (!b) _exit(1);
            InitStatus(&b->status, kApiVulkan);
            bool on = true;
            int mask = 1;
            char c = 's';
            do {
                if (c == 'f') on = !on;
                if (c == 'm') mask = 2;
                if (c == 'o') mask = 3;
                if (c == 'n') b->presetNext++;
                if (c == 'p') b->nextProfile++;
                if (c == 'l') b->lineSteps -= 23;
                WriteStatus(&b->status, on, 0.2f, 240, 7, on, mask, 1);
                if (write(from[1], &c, 1) != 1) _exit(1);
            } while (read(to[0], &c, 1) == 1);
            _exit(0);
        }
        close(to[0]);
        char c;
        CHECK(read(from[0], &c, 1) == 1);
    }
    void Step(char c) {
        CHECK(write(to[1], &c, 1) == 1 && read(from[0], &c, 1) == 1);
    }
    void Stop() {
        close(to[1]);
        waitpid(pid, nullptr, 0);
    }
};

TEST("linux window: a started game joins the list, its look is saved for it, and its shortcuts are followed") {
    using linux_app::Editor;
    UseIni("");
    fs::remove_all(ProfilesDir());
    fs::remove(DataDir() + "/games.txt");
    Editor e;
    CHECK(!e.HasRunning() && e.Games().empty());
    FakeGame game("Game.exe");
    CHECK(e.Poll());
    CHECK(e.HasRunning() && e.IsRunning("game.EXE"));
    CHECK_EQ(e.Games().size(), (size_t)1);
    CHECK_EQ(e.RunningGame().name, std::string("Game"));
    CHECK(!e.Poll());   // nothing new

    e.Select("Game.exe");
    CHECK_EQ(e.Book().active, 0);
    Settings s = e.Look();
    s.glow = 0.31f;
    e.Change(s, true, false);   // a slider moves: the game sees it, no file yet
    CHECK(!linux_store::HasProfile("game.exe"));
    CHECK_EQ(linux_link::OpenControl()->settings.glow, 0.31f);
    CHECK_EQ(std::string(linux_link::OpenControl()->exe), std::string("game.exe"));
    e.Change(s, true);
    CHECK_EQ(LoadSettings("game.exe").glow, 0.31f);
    CHECK_EQ(LoadSettings("game.exe").model, (int)kModelCustom);
    CHECK(LoadSettings("").glow != 0.31f);
    CHECK(e.Bar().waiting && e.Bar().save == L"Save profile 1");

    game.Step('f');   // Ctrl+F10 in the game
    CHECK(e.Poll());
    CHECK(!e.Look().enabledAtStart && !LoadSettings("game.exe").enabledAtStart);
    game.Step('m');   // Ctrl+F11
    e.Poll();
    CHECK_EQ(e.Look().mask, 2);
    e.SetFilter("game.exe", true);
    CHECK_EQ(linux_link::OpenControl()->settings.enabled, 1u);

    // Ctrl+F8: the next preset, on the running game even while another one is shown
    CHECK(e.Store(MakePreset(FactorySettings(), "Mine", "", "", "0.43.0")));
    e.Select("");
    game.Step('n');
    CHECK(e.Poll());
    CHECK_EQ(e.Selected(), std::string("Game.exe"));
    CHECK_EQ(e.ActivePreset(), 0);
    CHECK(e.Bar().canUndo);

    // Ctrl+F3: the next saved profile
    e.SaveProfile(1);
    s = e.Look();
    s.glow = 0.77f;
    e.Change(s, true);
    e.SaveProfile(2);
    e.Select("");
    game.Step('p');
    CHECK(e.Poll());
    CHECK_EQ(e.Book().active, 1);
    CHECK(linux_link::OpenControl()->settings.glow != 0.77f);

    // Ctrl+- held: so many lines fewer, saved for the running game, also while another one is shown
    s = e.Look();
    s.sourceLines = 240;
    e.Change(s, false);
    const int model = e.Look().model;
    e.Select("");
    game.Step('o');   // Ctrl+F11 while another one is shown: the mask stays
    e.Poll();
    game.Step('l');
    CHECK(e.Poll());
    CHECK_EQ(e.Selected(), std::string("Game.exe"));
    CHECK_EQ(LoadSettings("game.exe").sourceLines, 217);
    CHECK_EQ(LoadSettings("game.exe").mask, 3);
    CHECK_EQ(linux_link::OpenControl()->settings.sourceLines, 217);
    CHECK_EQ(e.Look().model, model);
    CHECK(!e.Poll());

    game.Stop();
    CHECK(e.Poll());
    CHECK(!e.HasRunning());
    CHECK_EQ(Editor().Games().size(), (size_t)1);   // still listed after a restart
    e.Remove("Game.exe");
    CHECK(e.Games().empty() && e.Selected().empty());
    CHECK(!linux_store::HasProfile("game.exe"));
    fs::remove_all(PresetsDir());
}

TEST("linux window: a model pick can be undone, Manual values come back, and defaults can be reset") {
    using linux_app::Editor;
    UseIni("");
    fs::remove_all(ProfilesDir());
    Editor e;
    e.Select("a.exe");
    Settings s = e.Look();
    s.blur = 0.77f;
    e.Change(s, true);
    e.SaveProfile(1);
    e.PickModel(kModelPc);
    CHECK(e.Bar().canUndo && e.Look().decimateX);   // a PC monitor: pixel art at a PC mode
    e.PickModel(kModelArcade);
    CHECK(!e.Look().decimateX);
    CHECK_EQ(e.Look().sourceLines, 480);   // the resolution from before the PC monitor (always 240 until 0.53)
    CHECK_EQ(e.Look().sourceWidth, 0);
    e.PickModel(kModelCustom);
    CHECK_EQ(e.Look().blur, 0.77f);
    e.PickModel(kModelBvm);
    CHECK(Editor().Games().empty() && LoadSettings("a.exe").model == kModelBvm);
    {
        Editor later;   // the change is still there, and still not saved, after closing the window
        later.Select("a.exe");
        CHECK(later.Bar().waiting && later.Look().model == kModelBvm);
    }
    e.Undo();
    CHECK_EQ(e.Look().blur, 0.77f);
    CHECK_EQ(e.Look().sourceLines, s.sourceLines);
    CHECK(!e.Bar().canUndo);
    e.ResetPage(kPageSignal);
    CHECK_EQ(e.Look().blur, LoadSettings("").blur);
    CHECK(e.Bar().canUndo);
    e.UseProfile(0);
    CHECK_EQ(e.Look().blur, LoadSettings("").blur);
    CHECK(linux_store::LoadProfiles("a.exe").parked[1]);

    // The default settings: a change waits for Save too, and Reset to defaults is saved at once.
    e.Select("");
    s = e.Look();
    s.blur = 0.5f;
    e.Change(s, true);
    CHECK_EQ(LoadSettings("").blur, 0.5f);
    CHECK(e.Bar().waiting && e.Bar().save == L"Save");
    CHECK(SharedProfiles(LoadSettings(""), LoadSavedShared(false)).Changed());
    e.ResetDefaults();
    CHECK(!e.Bar().waiting && !linux_store::LoadProfiles("").Changed());
    CHECK_EQ(LoadSettings("").model, (int)kModelPvm);

    // Autosave: saved by itself, and Undo still goes back.
    e.SetAutosave(true);
    e.PickModel(kModelArcade);
    CHECK(!e.Bar().waiting && !e.Bar().showSave && e.Bar().canUndo && !linux_store::LoadProfiles("").Changed());
    e.Undo();
    CHECK_EQ(e.Look().model, (int)kModelPvm);
    CHECK(!e.Bar().canUndo);
    fs::remove_all(ProfilesDir());
}

TEST("linux window: removing a game while a profile was just added leaves the default settings alone (0.58 review)") {
    using linux_app::Editor;
    UseIni("");
    fs::remove_all(ProfilesDir());
    const int defaults = LoadSettings("").model;
    Editor e;
    e.Select("a.exe");
    e.PickModel(kModelArcade);
    e.SaveProfile(1);
    e.UseProfile(2);   // "Add"
    e.Remove("a.exe");
    CHECK_EQ(LoadSettings("").model, defaults);
    CHECK_EQ(e.Look().model, defaults);
    CHECK(!linux_store::HasProfile("a.exe"));
    fs::remove_all(ProfilesDir());
}

TEST("linux window: picking the CRT model again, and the first start, size the mask for the screen") {
    using linux_app::Editor;
    UseIni("");
    fs::remove_all(ProfilesDir());
    Editor e;
    e.Select("a.exe");
    e.PickModel(kModelTrinitron);
    CHECK_EQ(e.Look().maskSize, 4);
    e.screenHeight = 1440;
    e.PickModel(kModelTrinitron);
    CHECK_EQ(e.Look().maskSize, 3);
    CHECK_EQ(e.Look().model, (int)kModelTrinitron);
    UseIni(DefaultSettingsText());   // as the launcher makes it
    Editor first;
    first.screenHeight = 1440;
    first.FitDefaults();
    CHECK_EQ(LoadSettings("").maskSize, 2);
    CHECK_EQ(LoadSettings("").model, (int)kModelPvm);
    fs::remove_all(ProfilesDir());
}

TEST("linux window: own presets come first and can be renamed; downloaded ones give way to the built-in ones") {
    using linux_app::Editor;
    UseIni("");
    fs::remove_all(PresetsDir());
    Editor e;
    CHECK_EQ(e.Presets().size(), (size_t)44);
    const Preset p = MakePreset(FactorySettings(), "Look", "", "", "0.43.0");
    CHECK(e.Store(p));
    CHECK_EQ(e.FreeName("look"), std::string("look (2)"));
    CHECK(e.Rename(0, "Better look"));
    CHECK_EQ(e.Presets().size(), (size_t)45);
    CHECK_EQ(e.Presets()[0].preset.name, std::string("Better look"));
    CHECK(!e.Delete(1));   // a built-in one
    const std::string folder = PresetsDir() + "/Downloaded/", builtIn = BuiltInPresets()[0].file;
    fs::create_directories(folder);
    for (const std::string& file : {builtIn, std::string("no-longer-there.phosphor")}) std::ofstream(folder + file) << WritePreset(p);
    std::ofstream(folder + "library.ini") << "version=3\nremoved=" << BuiltInPresets()[1].file << "\n";
    e.ReadPresets();
    CHECK_EQ(e.Presets().size(), (size_t)45);   // two own ones, 43 built-in ones
    const auto groups = e.Groups();
    CHECK_EQ(groups[0].name, std::string("Custom"));
    CHECK_EQ(groups[0].items.size(), (size_t)2);
    CHECK(fs::exists(folder + builtIn));
    CHECK(e.Delete(0) && e.Delete(0));
    CHECK_EQ(e.Groups()[0].items.size() > 0 && e.Groups()[0].name != "Custom", true);
    fs::remove_all(PresetsDir());
}

// ---------------------------------------------------------------- profiles (0.58)

static Settings Glow(float g) {
    Settings s = FactorySettings();
    s.blur = g;
    return s;
}

TEST("profiles: a change waits for Save, Undo goes back, and saving from Default takes the first free one") {
    Profiles p = ParseProfiles("", FactorySettings());
    CHECK(p.Nothing() && !p.active && !p.NeedsSave());
    CHECK(SaveBarFor(p, false).canSave && !SaveBarFor(p, false).waiting);
    p.live.blur = 0.9f;
    CHECK(p.Changed() && !p.Nothing() && p.SaveSlot() == 1);
    p.Undo();
    CHECK(p.Nothing());
    p.live.blur = 0.9f;
    p.Save(1);
    CHECK(p.active == 1 && !p.Changed() && p.Count() == 1);
    p.live.enabledAtStart = false;   // the Filter switch isn't part of a profile
    CHECK(!p.Changed());
    p.Use(0);
    CHECK(!p.live.enabledAtStart && p.live.blur != 0.9f);
}

TEST("profiles: unsaved changes stay with their profile, and an unused one without changes goes away") {
    Profiles p = ParseProfiles("", FactorySettings());
    p.live.blur = 0.9f;
    p.Save(1);
    p.live.blur = 0.8f;
    p.Use(2);            // "Add": starts from the look you see
    CHECK(p.Empty() && p.live.blur == 0.8f && p.before == 1 && p.parked[1]);
    p.Use(1);
    CHECK(p.live.blur == 0.8f && p.Changed() && !p.parked[2]);
    p.Undo();
    CHECK(p.live.blur == 0.9f);
    p.Use(2);
    p.live.blur = 0.7f;
    p.Use(0);
    CHECK(p.parked[2] && !p.has[2]);
    p.Use(2);
    CHECK(p.live.blur == 0.7f && p.NeedsSave());
    p.Save(2);
    p.live.blur = 0.6f;
    p.Save(3);
    CHECK(p.Count() == 3 && p.saved[2].blur == 0.7f && p.FreeSlot() == 0);
    p.Use(0);
    p.live.blur = 0.1f;
    CHECK_EQ(p.SaveSlot(), 0);   // all in use: the person picks the one to replace
}

TEST("profiles: Ctrl+F3 goes through the saved ones, with Default when there is only one") {
    Profiles p = ParseProfiles("", FactorySettings());
    CHECK_EQ(p.Next(), 0);
    p.live.blur = 0.9f;
    p.Save(1);
    CHECK_EQ(p.Next(), 0);
    p.Use(0);
    CHECK_EQ(p.Next(), 1);
    p.Use(1);
    p.live.blur = 0.8f;
    p.Save(3);
    CHECK_EQ(p.Next(), 1);
    p.Use(1);
    CHECK_EQ(p.Next(), 3);
}

TEST("profiles: a file reads back as it was written, and one from before 0.58 is profile 1, saved") {
    const Settings d = FactorySettings();
    Profiles p = ParseProfiles("; Phosphor profile for a.exe\r\n[profile]\r\nenabled_at_start=0\r\nblur=0.9\r\n", d);
    CHECK(p.active == 1 && p.has[1] && !p.Changed() && p.live.blur == 0.9f && !p.live.enabledAtStart);
    p.live.blur = 0.8f;
    p.Use(2);
    p.live.blur = 0.7f;
    const Profiles q = ParseProfiles(ProfilesText(p, "A.exe", "\r\n"), d);
    CHECK(q.active == 2 && q.Empty() && q.before == 1 && q.NeedsSave() && !q.live.enabledAtStart);
    CHECK(q.live.blur == 0.7f && q.saved[1].blur == 0.9f && q.parked[1] && q.unsaved[1].blur == 0.8f);
    // The filter reads the same look from the file.
    UseIni("");
    fs::create_directories(ProfilesDir());
    std::ofstream(ProfilePath("a.exe"), std::ios::binary) << ProfilesText(p, "a.exe", "\r\n");
    CHECK(LoadSettings("a.exe").blur == 0.7f && !LoadSettings("a.exe").enabledAtStart);
    // Only the switch is the game's own: it follows the default settings.
    p = ParseProfiles("", d);
    p.live.enabledAtStart = false;
    UseIni("[default]\nblur=0.33\n");
    fs::create_directories(ProfilesDir());
    std::ofstream(ProfilePath("a.exe"), std::ios::binary) << ProfilesText(p, "a.exe", "\r\n");
    CHECK(LoadSettings("a.exe").blur == 0.33f && !LoadSettings("a.exe").enabledAtStart);
    fs::remove_all(ProfilesDir());
}

TEST("profiles: damaged files never lose the look in use") {
    const Settings d = Glow(0.2f);
    CHECK_EQ(ParseProfiles("[game]\nprofile=9\n[profile]\nblur=0.9\n", d).live.blur, 0.9f);
    CHECK_EQ(ParseProfiles("[game]\nprofile=2\nbefore=7\n", d).active, 0);
    CHECK_EQ(ParseProfiles("[game]\nprofile=2\n[saved 2]\nblur=0.4\n", d).live.blur, 0.4f);
    CHECK_EQ(ParseProfiles("[saved 9]\nblur=0.4\n[unsaved x]\n=\n", d).live.blur, 0.2f);
}

TEST("profiles: with Autosave a saved profile saves itself, one not saved yet waits") {
    Profiles p = ParseProfiles("", FactorySettings());
    CHECK(!SavesItself(p, true));
    p.live.blur = 0.9f;
    p.Save(1);
    CHECK(SavesItself(p, true) && !SavesItself(p, false));
    for (float g : {0.8f, 0.7f}) p.live.blur = g, p.AutoSave();
    CHECK(!p.Changed() && p.CanUndo() && p.saved[1].blur == 0.7f);
    p.Undo();   // back to before the first of them
    CHECK(p.live.blur == 0.9f && p.saved[1].blur == 0.9f && !p.CanUndo());
    p.Use(2);
    p.live.blur = 0.5f;
    CHECK(!SavesItself(p, true) && SaveBarFor(p, true).showSave);
}

TEST("linux: every key a shortcut can name exists on Linux") {
    for (unsigned vk = 1; vk < 0xFF; ++vk) {
        if (HotkeyName(vk).rfind("Key", 0) == 0) continue;   // no name: only written as a number
        if (!keys::EvdevCode(vk)) std::printf("no Linux key for %s\n", HotkeyName(vk).c_str());
        CHECK(keys::EvdevCode(vk) != 0);
    }
    CHECK_EQ(keys::EvdevCode(0x79), 68u);          // F10
    CHECK_EQ(keys::EvdevCode(0x7A), 87u);          // F11 isn't next to F10
    CHECK_EQ(keys::EvdevCode(0x11, true), 97u);    // right Ctrl
}

int main() {
    g_dir = fs::temp_directory_path() / ("phosphor-unit-" + std::to_string(::getpid()));
    std::error_code ec;
    fs::remove_all(g_dir, ec);
    fs::create_directories(g_dir);
    setenv("PHOSPHOR_CONFIG", (g_dir / "phosphor.ini").c_str(), 1);
    unsetenv("PHOSPHOR_TARGET");
    const int failed = check::RunAll();
    fs::remove_all(g_dir, ec);
    return failed ? 1 : 0;
}
