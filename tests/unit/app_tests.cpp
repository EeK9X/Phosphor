// Backend unit tests for the Windows app's logic, built with MinGW and run under Wine (or on Windows):
// version compare for updates, the game list (add, find in any case, save and load), text helpers, and
// which programs are never offered as games.
#include "../../src/app/anticheat.h"
#include "../../src/app/detect.h"
#include "../../src/app/games.h"
#include "../../src/app/install.h"
#include "../../src/app/textsize.h"
#include "../../src/app/update.h"
#include "../../src/common/control.h"
#include "../../src/common/uifont.h"
#include "../../src/common/version.h"
#include "check.h"

#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include <windows.h>
#include <shellapi.h>

#include <cstdlib>
#include <fstream>
#include <string>

using namespace phosphor;

namespace {
std::wstring g_dir;
}

TEST("Semibold text asks for the installed Semibold face at normal weight, not the family's Bold") {
    // Windows 11: GDI lists Segoe UI Variable's Semibold as its own family; FW_SEMIBOLD on the main family gives Bold.
    UiFontChoice f = PickUiFont(L"Segoe UI Variable Text", FW_SEMIBOLD, true);
    CHECK_EQ(std::wstring(f.face), std::wstring(L"Segoe UI Variable Text Semibold"));
    CHECK_EQ(f.weight, FW_NORMAL);
    f = PickUiFont(L"Segoe UI", FW_SEMIBOLD, true);   // Windows 10
    CHECK_EQ(std::wstring(f.face), std::wstring(L"Segoe UI Semibold"));
    CHECK_EQ(f.weight, FW_NORMAL);
    f = PickUiFont(L"Segoe UI", FW_SEMIBOLD, false);   // no Semibold face: the family at FW_SEMIBOLD
    CHECK_EQ(std::wstring(f.face), std::wstring(L"Segoe UI"));
    CHECK_EQ(f.weight, FW_SEMIBOLD);
    f = PickUiFont(L"Segoe UI Variable Text", FW_NORMAL, true);   // other weights are unchanged
    CHECK_EQ(std::wstring(f.face), std::wstring(L"Segoe UI Variable Text"));
    CHECK_EQ(f.weight, FW_NORMAL);
}

TEST("Text size: 5 stops, 100% exactly in the middle") {
    CHECK_EQ(textsize::kCount, 5);
    CHECK_EQ(textsize::kStops[0], 70);
    CHECK_EQ(textsize::kStops[1], 85);
    CHECK_EQ(textsize::kStops[2], 100);
    CHECK_EQ(textsize::kStops[3], 125);
    CHECK_EQ(textsize::kStops[4], 150);
    CHECK_EQ(textsize::kStops[textsize::kCount / 2], textsize::kDefault);
    CHECK_EQ(textsize::kDefaultIndex, textsize::kCount / 2);
    CHECK_EQ(textsize::StopAt(0.5f), textsize::kDefaultIndex);   // the middle of the track is 100%
    CHECK_EQ(textsize::IndexOf(100), 2);
}

TEST("Text size: positions along the track snap to the nearest stop and clamp at the ends") {
    CHECK_EQ(textsize::StopAt(-3.f), 0);
    CHECK_EQ(textsize::StopAt(0.f), 0);
    CHECK_EQ(textsize::StopAt(0.1f), 0);
    CHECK_EQ(textsize::StopAt(0.2f), 1);
    CHECK_EQ(textsize::StopAt(0.74f), 3);
    CHECK_EQ(textsize::StopAt(0.9f), 4);
    CHECK_EQ(textsize::StopAt(1.f), 4);
    CHECK_EQ(textsize::StopAt(7.f), 4);
}

TEST("Text size: saved values load as a stop; 175% and 200% become 150%") {
    for (int i = 0; i < textsize::kCount; ++i) CHECK_EQ(textsize::Normalize(textsize::kStops[i]), textsize::kStops[i]);
    CHECK_EQ(textsize::Normalize(175), 150);
    CHECK_EQ(textsize::Normalize(200), 150);
    CHECK_EQ(textsize::Normalize(0), 100);
    CHECK_EQ(textsize::Normalize(90), 100);
    CHECK_EQ(textsize::Normalize(-5), 100);
    CHECK_EQ(textsize::Normalize(300), 100);
    CHECK_EQ(textsize::IndexOf(175), 2);   // not a stop: the middle one
}

TEST("HDR output: switched off for a game, it stays off when the default settings have it on") {
    const std::wstring ini = g_dir + L"\\phosphor.ini";
    auto read = [&]() {
        wchar_t v[16] = {};
        GetPrivateProfileStringW(L"hdrgame.exe", L"hdr_output", L"", v, 16, ini.c_str());
        return std::wstring(v);
    };
    Settings s;
    s.hdrOutput = true;
    SaveSettingsSection(L"hdrgame.exe", s);
    CHECK(read() == L"1");
    s.hdrOutput = false;
    SaveSettingsSection(L"hdrgame.exe", s);
    CHECK(read() == L"0");   // written, or the game would take over [default]'s 1 (0.44)
    DeleteSettingsSection(L"hdrgame.exe");
}

TEST("saving settings writes only what changed and leaves the rest of the file alone") {
    const std::wstring ini = g_dir + L"\\phosphor.ini";
    auto put = [&](const wchar_t* key, const wchar_t* value) { WritePrivateProfileStringW(L"saved.exe", key, value, ini.c_str()); };
    auto get = [&](const wchar_t* key) {
        wchar_t v[32] = {};
        GetPrivateProfileStringW(L"saved.exe", key, L"none", v, 32, ini.c_str());
        return std::wstring(v);
    };
    Settings s;
    s.glow = 0.4f;
    SaveSettingsSection(L"saved.exe", s);
    const std::wstring glow = get(L"glow"), mask = get(L"mask_type");
    put(L"own_note", L"keep me");
    put(L"mask", L"2");   // a key from an old version
    put(L"mask_type", L"0 ; typed by hand");
    put(L"GLOW", L"0.1");   // names count in any case
    SaveSettingsSection(L"saved.exe", s);
    CHECK(get(L"glow") == glow);
    CHECK(get(L"mask_type") == mask);
    CHECK(get(L"mask") == L"none");
    CHECK(get(L"own_note") == L"keep me");

    // The same settings again: the file isn't written at all.
    const FILETIME old{0, 0x01D00000};
    FILETIME now{};
    HANDLE f = CreateFileW(ini.c_str(), FILE_WRITE_ATTRIBUTES, 7, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(SetFileTime(f, nullptr, nullptr, &old));
    CloseHandle(f);
    SaveSettingsSection(L"saved.exe", s);
    f = CreateFileW(ini.c_str(), FILE_READ_ATTRIBUTES, 7, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(GetFileTime(f, nullptr, nullptr, &now));
    CloseHandle(f);
    CHECK(CompareFileTime(&old, &now) == 0);
    DeleteSettingsSection(L"saved.exe");
}

TEST("versions compare by number, not by text") {
    CHECK_EQ(CompareVersions(L"0.10.0", L"0.9.4"), 1);
    CHECK_EQ(CompareVersions(L"0.9.4", L"0.10.0"), -1);
    CHECK_EQ(CompareVersions(L"1.2.0", L"1.2.0"), 0);
    CHECK_EQ(CompareVersions(L"1.2", L"1.2.0"), 0);
    CHECK_EQ(CompareVersions(L"1.2.1", L"1.2"), 1);
    CHECK_EQ(CompareVersions(L"2.0.0", L"1.99.99"), 1);
    CHECK_EQ(CompareVersions(L"0.12.0", PHOSPHOR_VERSION_WSTRING) <= 0, true);
}

TEST("update channels: the file per channel, and what a check offers") {
    CHECK_EQ(std::wstring(ChannelFile(false)), std::wstring(L"latest.json"));
    CHECK_EQ(std::wstring(ChannelFile(true)), std::wstring(L"latest-experimental.json"));
    // Same channel: only a newer version.
    CHECK(OffersInstall(L"0.20.0", L"0.19.0", false, false));
    CHECK(!OffersInstall(L"0.19.0", L"0.19.0", false, false));
    CHECK(!OffersInstall(L"0.18.0", L"0.19.0", true, true));
    // Switching channel: the other build whatever its version, so going back to Stable works at the same or a lower one.
    CHECK(OffersInstall(L"0.19.0", L"0.19.0", true, false));
    CHECK(OffersInstall(L"0.18.0", L"0.19.0", true, false));
    CHECK(OffersInstall(L"0.19.0", L"0.19.0", false, true));
}

TEST("update channels: an empty Experimental channel gives Stable") {
    // No Experimental file, or one older than Stable's (left over): nothing to test.
    CHECK(ExperimentalChannelEmpty(false, L"", L"0.32.0"));
    CHECK(ExperimentalChannelEmpty(true, L"0.31.1", L"0.32.0"));
    // Built with Stable (features exist): a real channel.
    CHECK(!ExperimentalChannelEmpty(true, L"0.32.0", L"0.32.0"));
    CHECK(!ExperimentalChannelEmpty(true, L"0.33.0", L"0.32.0"));
    // Then Stable's file decides: a Stable app stays put or updates, an Experimental app goes back to Stable.
    CHECK(!OffersInstall(L"0.32.0", L"0.32.0", false, false));
    CHECK(OffersInstall(L"0.32.0", L"0.31.1", false, false));
    CHECK(OffersInstall(L"0.32.0", L"0.32.0", true, false));
    CHECK(std::wstring(NoExperimentalText()).find(L"No experimental features right now") == 0);
}

TEST("update channel: saved in update.ini, and the file goes when nothing is left") {
    const std::wstring ini = g_dir + L"\\update.ini";
    DeleteFileW(ini.c_str());
    CHECK(!ExperimentalChannel());
    CHECK(SetExperimentalChannel(true));
    CHECK(ExperimentalChannel());
    CHECK(SetExperimentalChannel(false));
    CHECK(!ExperimentalChannel());
    CHECK(GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES);   // nothing left: the file goes
}

TEST("start-up check: once a day, and only when on") {
    const long long day = 24 * 3600, now = 1800000000;
    CHECK(AutoCheckDue(true, 0, now));                   // never checked
    CHECK(!AutoCheckDue(true, now - 60, now));           // a minute ago
    CHECK(!AutoCheckDue(true, now - day + 1, now));      // just under a day
    CHECK(AutoCheckDue(true, now - day, now));           // exactly a day
    CHECK(AutoCheckDue(true, now - 5 * day, now));
    CHECK(AutoCheckDue(true, now + 3600, now));          // the clock went back: don't wait years
    CHECK(!AutoCheckDue(false, 0, now));                 // off: never
    CHECK(!AutoCheckDue(false, now - 5 * day, now));
}

TEST("start-up check: on by default, saved in update.ini next to the channel") {
    const std::wstring ini = g_dir + L"\\update.ini";
    DeleteFileW(ini.c_str());
    CHECK(AutoCheckEnabled());                           // no file: on
    CHECK(LastAutoCheck() == 0);
    CHECK(SetExperimentalChannel(true));
    CHECK(SetAutoCheckEnabled(false));
    CHECK(!AutoCheckEnabled());
    CHECK(ExperimentalChannel());                        // the channel line is kept
    CHECK(SetAutoCheckEnabled(true));
    CHECK(AutoCheckEnabled());                           // on again: the AutoCheck line goes
    CHECK(SetExperimentalChannel(false));
    CHECK(GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES);
    // A bad saved day (text, negative, huge) counts as never checked, so the check just runs.
    for (const char* bad : {"LastCheck=abc\r\n", "LastCheck=-5\r\n", "LastCheck=99999999999999999999\r\n", "LastCheck=\r\n"}) {
        FILE* f = _wfopen(ini.c_str(), L"wb");
        fputs(bad, f);
        fclose(f);
        CHECK(LastAutoCheck() == 0);
    }
    FILE* f = _wfopen(ini.c_str(), L"wb");
    fputs("LastCheck=1800000000\r\n", f);
    fclose(f);
    CHECK(LastAutoCheck() == 1800000000);
    DeleteFileW(ini.c_str());
}

TEST("start-up check: only a newer version on the person's own channel gets a notice") {
    UpdateResult r;
    r.kind = UpdateResult::kNewer;
    CHECK(AutoNoticeWanted(r));
    r.channelSwitch = true;                              // an offer to switch channel would nag every day
    CHECK(!AutoNoticeWanted(r));
    r.channelSwitch = false;
    r.kind = UpdateResult::kUpToDate;
    CHECK(!AutoNoticeWanted(r));
    r.kind = UpdateResult::kError;                       // offline, bad JSON, GitHub down: silent
    CHECK(!AutoNoticeWanted(r));
    CHECK(AutoCheckDelayMs() == 10000);
}

TEST("a token left by an earlier build is removed, the channel kept, even while update.ini is open elsewhere") {
    // Options > About reads update.ini while the update check writes it; a delete-then-write used to fail there.
    const std::wstring ini = g_dir + L"\\update.ini";
    {
        FILE* f = _wfopen(ini.c_str(), L"wb");
        fputs("# Update settings.\r\nToken=github_pat_TEST_old_plain_text_token\r\nTokenEnc=0123abcd\r\nChannel=experimental\r\n", f);
        fclose(f);
    }
    HANDLE reader = CreateFileW(ini.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(reader != INVALID_HANDLE_VALUE);
    ForgetOldToken();
    CloseHandle(reader);
    std::string text;
    {
        FILE* f = _wfopen(ini.c_str(), L"rb");
        char buf[4096];
        size_t n = f ? fread(buf, 1, sizeof(buf), f) : 0;
        if (f) fclose(f);
        text.assign(buf, n);
    }
    CHECK(text.find("Token") == std::string::npos);
    CHECK(ExperimentalChannel());
    CHECK(SetExperimentalChannel(false));
    CHECK(GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES);
}

TEST("text helpers: lower case, file name, UTF-8 round trip") {
    CHECK_EQ(Lower(L"C:\\Games\\RetroArch.EXE"), std::wstring(L"c:\\games\\retroarch.exe"));
    CHECK_EQ(FileName(L"C:\\a\\b\\game.exe"), std::wstring(L"game.exe"));
    CHECK_EQ(FileName(L"game.exe"), std::wstring(L"game.exe"));
    const std::wstring text = L"Spiele\u00E4\u00F6 \u30B2\u30FC\u30E0 \U0001F3AE";
    CHECK(WideToUtf8(text).size() > text.size());
    CHECK_EQ(Utf8ToWide(WideToUtf8(text)), text);
}

TEST("game list: add, find in any case, names, remove every case variant") {
    GameList list;
    CHECK(list.Empty());
    CHECK(list.Add(L"C:\\Games\\Retro\\game.exe", L"Retro Game"));
    CHECK(!list.Add(L"C:\\Games\\Retro\\game.exe", L"again"));   // the exact path is listed once
    CHECK(list.Add(L"c:\\games\\retro\\GAME.exe", L""));          // another spelling the loader may see
    CHECK(list.Contains(L"C:\\GAMES\\RETRO\\GAME.EXE"));
    CHECK(list.ContainsExact(L"c:\\games\\retro\\GAME.exe"));
    CHECK(!list.ContainsExact(L"C:\\GAMES\\RETRO\\GAME.EXE"));
    CHECK_EQ(list.NameOf(L"c:\\games\\retro\\game.exe"), std::wstring(L"Retro Game"));
    CHECK_EQ(list.Distinct().size(), (size_t)1);
    CHECK_EQ(list.AllPaths().size(), (size_t)2);
    CHECK(list.AddedTime(L"C:\\Games\\Retro\\game.exe") > 0);
    list.SetName(L"C:\\Games\\Retro\\game.exe", L"Renamed");
    CHECK_EQ(list.NameOf(L"C:\\Games\\Retro\\game.exe"), std::wstring(L"Renamed"));
    list.Remove(L"C:\\GAMES\\retro\\game.EXE");
    CHECK(list.Empty());
    CHECK_EQ(list.AddedTime(L"C:\\Games\\Retro\\game.exe"), (uint64_t)0);
}

TEST("game list: saved to games.txt and read back, with non-English names") {
    GameList list;
    CHECK(list.Add(L"D:\\Emu\\\u30B2\u30FC\u30E0.exe", L"\u30B2\u30FC\u30E0"));
    CHECK(list.Add(L"D:\\Ports\\port.exe", L"Port"));
    CHECK(list.Save());
    GameList again;
    again.Load();
    CHECK_EQ(again.AllPaths().size(), (size_t)2);
    CHECK(again.ContainsExact(L"D:\\Emu\\\u30B2\u30FC\u30E0.exe"));
    CHECK_EQ(again.NameOf(L"d:\\ports\\PORT.exe"), std::wstring(L"Port"));
    CHECK_EQ(again.AddedTime(L"D:\\Ports\\port.exe"), list.AddedTime(L"D:\\Ports\\port.exe"));
}

TEST("game list: when a game was last played is kept, and a list from before 0.58 has none") {
    GameList list;
    list.Load();
    list.Add(L"C:\\Games\\Played.exe", L"Played");
    list.Add(L"C:\\Games\\New.exe", L"New");
    list.SetPlayed(L"c:\\games\\PLAYED.exe");
    CHECK(list.Save());
    GameList back;
    back.Load();
    for (const auto& e : back.Distinct()) {
        if (e.name == L"Played") CHECK(e.played >= e.added);
        if (e.name == L"New") CHECK_EQ(e.played, (uint64_t)0);
    }
    for (const wchar_t* game : {L"C:\\Games\\Played.exe", L"C:\\Games\\New.exe"}) back.Remove(game);
    CHECK(back.Save());
}

TEST("game profiles: saved whole, gone when nothing is the game's own, and the default settings keep what was saved") {
    Profiles p = LoadProfiles(L"prof.exe");
    CHECK(SaveProfiles(L"prof.exe", p) && !HasProfile(L"prof.exe"));
    p.live.blur = 0.91f;
    CHECK(SaveProfiles(L"prof.exe", p) && HasProfile(L"prof.exe"));
    CHECK_EQ(LoadSettings("prof.exe").blur, 0.91f);
    CHECK(LoadProfiles(L"prof.exe").Changed());
    p.Undo();
    p.live.enabledAtStart = false;
    CHECK(SaveProfiles(L"prof.exe", p) && !LoadSettings("prof.exe").enabledAtStart);
    p.live.enabledAtStart = true;
    CHECK(SaveProfiles(L"prof.exe", p) && !HasProfile(L"prof.exe"));

    Profiles d = LoadSharedProfiles(L"default");
    const float was = d.live.blur;
    d.live.blur = 0.91f;
    SaveSharedProfiles(L"default", d);
    CHECK_EQ(LoadSettings("").blur, 0.91f);
    CHECK(LoadSharedProfiles(L"default").Changed() && !LoadSharedProfiles(L"video").Changed());
    d = LoadSharedProfiles(L"default");
    d.Undo();
    SaveSharedProfiles(L"default", d);
    CHECK_EQ(LoadSettings("").blur, was);
    CHECK(!LoadSharedProfiles(L"default").Changed());
}

TEST("game list: a damaged games.txt loads what it can") {
    const std::wstring file = g_dir + L"\\games.txt";
    FILE* f = _wfopen(file.c_str(), L"wb");
    CHECK(f != nullptr);
    if (!f) return;
    std::fputs("# comment\r\nno tab here\r\n123\tC:\\ok.exe\tOK\r\n456\tC:\\ok.exe\tduplicate\r\n789\t\tempty path\r\n", f);
    std::fclose(f);
    GameList list;
    list.Load();
    CHECK_EQ(list.AllPaths().size(), (size_t)1);
    CHECK_EQ(list.NameOf(L"C:\\ok.exe"), std::wstring(L"OK"));
    CHECK_EQ(list.AddedTime(L"C:\\ok.exe"), (uint64_t)123);
}

TEST("video players are kept in players.txt, apart from the games") {
    GameList games;
    games.Load();
    const size_t gamesBefore = games.AllPaths().size();
    GameList players(L"players.txt");
    CHECK(players.Add(L"C:\\Players\\mpv.exe", L"mpv"));
    CHECK(players.Save());
    CHECK(GetFileAttributesW((g_dir + L"\\players.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
    GameList again(L"players.txt");
    again.Load();
    CHECK(again.Contains(L"c:\\players\\MPV.exe"));
    CHECK_EQ(again.NameOf(L"C:\\Players\\mpv.exe"), std::wstring(L"mpv"));
    GameList gamesAgain;
    gamesAgain.Load();
    CHECK(!gamesAgain.Contains(L"C:\\Players\\mpv.exe"));
    CHECK_EQ(gamesAgain.AllPaths().size(), gamesBefore);
}

TEST("Windows' own programs are never offered as games") {
    CHECK(IsIgnoredProcess(L"explorer.exe"));
    CHECK(IsIgnoredProcess(L"Explorer.EXE"));
    CHECK(IsIgnoredProcess(L"Phosphor.exe"));
    CHECK(!IsIgnoredProcess(L"retroarch.exe"));
    CHECK(IsIgnoredProcess(L"OLEDTextFix.exe"));   // OLED text-fringing fixes are never games
    CHECK(IsIgnoredProcess(L"PureType.exe"));
    // 0.31: EeK's testing found Notepad shown as the game, and Edge/Firefox expected
    CHECK(IsIgnoredProcess(L"C:\\Program Files\\WindowsApps\\Microsoft.WindowsNotepad\\Notepad\\Notepad.exe"));
    CHECK(IsIgnoredProcess(L"msedge.exe"));
    CHECK(IsIgnoredProcess(L"XboxPcApp.exe"));
    wchar_t windir[MAX_PATH] = {};
    GetWindowsDirectoryW(windir, MAX_PATH);
    CHECK(IsIgnoredProcess(std::wstring(windir) + L"\\System32\\mspaint2.exe"));   // anything in the Windows folder
    CHECK(!IsIgnoredProcess(L"G:\\XboxGames\\MARVEL Cosmic Invasion\\Content\\Game.exe"));
}

TEST("an ignored app is never the game, until it is unchecked") {
    const std::wstring game = L"D:\\Tools\\SomeTool.exe";
    CHECK(!IsIgnoredProcess(game));
    IgnoredApps list;
    list.Set(game, true);
    SetIgnoredApps(list);
    CHECK(IsIgnoredProcess(game));
    CHECK(IsIgnoredProcess(L"sometool.EXE"));
    list.Set(game, false);
    SetIgnoredApps(list);
    CHECK(!IsIgnoredProcess(game));
    SetIgnoredApps({});
}

TEST("OLEDTextFix note shows only over windowed games") {
    CHECK(IsScreenTextFix(L"OLEDTextFix.exe"));
    CHECK(!IsScreenTextFix(L"puretype.exe"));
    CHECK(ScreenTextFixNote(false, false).empty());
    CHECK(ScreenTextFixNote(true, true).empty());   // it pauses itself for fullscreen games
    CHECK(ScreenTextFixNote(true, false).find(L"Ctrl+Alt+F") != std::wstring::npos);
    ScreenTextFixRunning();   // the process list can be read (none running here)
    CHECK(!ScreenTextFixRunning());
}

TEST("only Phosphor's own set-aside files count as old files") {
    CHECK(IsOldProgramFile(L"Phosphor.exe.old"));
    CHECK(IsOldProgramFile(L"PHOSPHOR_DX.dll.3.old"));
    CHECK(!IsOldProgramFile(L"notes.txt.old"));   // deleted at every start up to 0.46
    CHECK(!IsOldProgramFile(L"phosphor_dx.dll.older"));
    CHECK(!IsOldProgramFile(L"phosphor_dx.dll.33.old"));
    CHECK(!IsOldProgramFile(L"phosphor_dx.dll"));
}

TEST("a game profile deleted in Phosphor goes from the settings copy, and nothing else does") {
    const std::wstring config = _wgetenv(L"PHOSPHOR_CONFIG");
    _wputenv_s(L"PHOSPHOR_CONFIG", L"");   // the test exe's folder is a portable Phosphor folder for a moment
    const std::wstring data = Utf8ToWide(AppFolder()) + L"\\Data", copy = g_dir + L"\\Phosphor Settings";
    CreateDirectoryW(data.c_str(), nullptr);
    CreateDirectoryW(copy.c_str(), nullptr);
    CreateDirectoryW((copy + L"\\Profiles").c_str(), nullptr);
    std::ofstream((data + L"\\install.ini").c_str()) << "mode=portable\nbackup=" << WideToUtf8(copy) << "\n";
    // Another PC's profile in the same copy, and another program's file.
    std::ofstream((copy + L"\\Profiles\\other-pc.exe.ini").c_str()) << "[profile]\n";
    std::ofstream((copy + L"\\Profiles\\other.ini").c_str()) << "[main]\n";
    auto inCopy = [&](const wchar_t* name) { return GetFileAttributesW((copy + L"\\Profiles\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES; };
    WriteAppValue(L"paths", L"profiles", L"");   // forgets the profiles folder of the tests before
    CHECK(BackupDir() == copy);
    CHECK(ProfilesDirW() == Utf8ToWide(AppFolder()) + L"\\Profiles");
    const std::wstring profile = Utf8ToWide(AppFolder()) + L"\\Profiles\\unit.exe.ini";
    CreateDirectoryW((Utf8ToWide(AppFolder()) + L"\\Profiles").c_str(), nullptr);
    std::ofstream(profile.c_str()) << "[profile]\nglow=0.5\n";
    MirrorBackup();
    CHECK(inCopy(L"unit.exe.ini"));
    DeleteFileW(profile.c_str());
    MirrorBackup();
    CHECK(inCopy(L"unit.exe.ini"));   // gone from the folder, but not deleted in Phosphor
    DeleteProfile(L"unit.exe");
    CHECK(!inCopy(L"unit.exe.ini"));
    CHECK(inCopy(L"other-pc.exe.ini"));
    CHECK(inCopy(L"other.ini"));
    for (const wchar_t* name : {L"\\install.ini", L"\\phosphor.ini", L"\\games.txt"}) DeleteFileW((data + name).c_str());
    RemoveDirectoryW(data.c_str());
    RemoveDirectoryW((Utf8ToWide(AppFolder()) + L"\\Profiles").c_str());
    _wputenv_s(L"PHOSPHOR_CONFIG", config.c_str());
    WriteAppValue(L"paths", L"profiles", L"");
}

namespace {
void Put(const std::wstring& path, const std::string& text) { std::ofstream(path.c_str(), std::ios::binary | std::ios::trunc) << text; }
std::string Get(const std::wstring& path) {
    std::string text;
    ReadFileBytes(path, text);
    return text;
}

// The test exe's folder is a portable Phosphor folder with a settings copy while one of these exists.
struct PortableWithCopy {
    std::wstring config = _wgetenv(L"PHOSPHOR_CONFIG"), data = Utf8ToWide(AppFolder()) + L"\\Data";
    std::wstring profiles = Utf8ToWide(AppFolder()) + L"\\Profiles", copy = g_dir + L"\\drive\\Phosphor Settings";
    PortableWithCopy() {
        _wputenv_s(L"PHOSPHOR_CONFIG", L"");
        for (const std::wstring& d : {data, profiles, g_dir + L"\\drive", copy, copy + L"\\Profiles"}) CreateDirectoryW(d.c_str(), nullptr);
        Put(data + L"\\install.ini", "mode=portable\r\nbackup=" + WideToUtf8(copy) + "\r\n");
        WriteAppValue(L"paths", L"profiles", L"");   // forgets the profiles folder of the tests before
        Put(copy + L"\\phosphor.ini", "[default]\r\nglow=0.4\r\n");
        Put(copy + L"\\games.txt", "1\tC:\\Games\\a.exe\tA\r\n");
        Put(copy + L"\\Profiles\\a.exe.ini", "[profile]\r\nglow=0.5\r\n");
    }
    ~PortableWithCopy() {
        for (const wchar_t* n : {L"\\install.ini", L"\\phosphor.ini", L"\\games.txt", L"\\players.txt"}) DeleteFileW((data + n).c_str());
        DeleteFileW((profiles + L"\\a.exe.ini").c_str());
        RemoveDirectoryW(data.c_str());
        RemoveDirectoryW(profiles.c_str());
        _wputenv_s(L"PHOSPHOR_CONFIG", config.c_str());
        WriteAppValue(L"paths", L"profiles", L"");
    }
};
}  // namespace

TEST("settings files a power cut left blank come back from the settings copy and never replace it") {
    PortableWithCopy p;
    Put(p.data + L"\\phosphor.ini", "");
    Put(p.data + L"\\games.txt", std::string(64, '\0'));
    Put(p.profiles + L"\\a.exe.ini", std::string(64, '\0'));
    CHECK(IsBlankFile(p.data + L"\\phosphor.ini"));
    CHECK(IsBlankFile(p.data + L"\\games.txt"));
    CHECK(!IsBlankFile(p.data + L"\\install.ini"));
    CHECK(!IsBlankFile(p.data + L"\\none.ini"));
    MirrorBackup();
    CHECK_EQ(Get(p.copy + L"\\phosphor.ini"), std::string("[default]\r\nglow=0.4\r\n"));
    CHECK(Get(p.copy + L"\\games.txt").find("a.exe") != std::string::npos);
    RepairFromBackup();
    CHECK_EQ(Get(p.data + L"\\phosphor.ini"), std::string("[default]\r\nglow=0.4\r\n"));
    CHECK(Get(p.data + L"\\games.txt").find("a.exe") != std::string::npos);
    CHECK_EQ(Get(p.profiles + L"\\a.exe.ini"), std::string("[profile]\r\nglow=0.5\r\n"));
    Put(p.data + L"\\phosphor.ini", "\r\n");
    MirrorBackup();
    EnsureSettingsFile();   // without a copy to take them from, a blank file gets the defaults
    CHECK(!IsBlankFile(p.data + L"\\phosphor.ini"));
    // Files that are fine stay as they are, also when the copy is older.
    Put(p.data + L"\\phosphor.ini", "[default]\r\nglow=0.6\r\n");
    RepairFromBackup();
    CHECK_EQ(Get(p.data + L"\\phosphor.ini"), std::string("[default]\r\nglow=0.6\r\n"));
}

TEST("settings lost while the copy's drive isn't connected: the copy is set aside when it is back") {
    PortableWithCopy p;
    const std::wstring drive = g_dir + L"\\drive", away = g_dir + L"\\away";
    Put(p.copy + L"\\players.txt", "1\tC:\\Players\\mpv.exe\tmpv\r\n");
    Put(p.data + L"\\phosphor.ini", "[default]\r\n");
    Put(p.data + L"\\games.txt", "# Games\r\n");
    Put(p.data + L"\\players.txt", "");
    CHECK(MoveFileW(drive.c_str(), away.c_str()) != 0);
    RepairFromBackup();
    Put(p.data + L"\\players.txt", "# Players\r\n");
    MirrorBackup();
    CHECK(GetFileAttributesW(drive.c_str()) == INVALID_FILE_ATTRIBUTES);
    CHECK(MoveFileW(away.c_str(), drive.c_str()) != 0);
    RepairFromBackup();
    MirrorBackup();
    CHECK_EQ(Get(p.copy + L" (old)\\phosphor.ini"), std::string("[default]\r\nglow=0.4\r\n"));
    CHECK(Get(p.copy + L" (old)\\games.txt").find("a.exe") != std::string::npos);
    CHECK(Get(p.copy + L" (old)\\players.txt").find("mpv.exe") != std::string::npos);
    CHECK_EQ(Get(p.copy + L"\\players.txt"), std::string("# Players\r\n"));
    MirrorBackup();   // once only
    CHECK(GetFileAttributesW((p.copy + L" (old 2)").c_str()) == INVALID_FILE_ATTRIBUTES);
}

TEST("two games with one file name share a profile") {
    GameList list(L"shared.txt");
    list.Add(L"C:\\One\\Game.exe", L"One");
    CHECK(!list.SharesFileName(L"C:\\One\\Game.exe"));
    list.Add(L"c:\\one\\game.exe", L"One");   // the same game, other letters
    CHECK(!list.SharesFileName(L"C:\\One\\Game.exe"));
    list.Add(L"C:\\Two\\game.exe", L"Two");
    CHECK(list.SharesFileName(L"C:\\One\\Game.exe"));
    CHECK(list.SharesFileName(L"C:\\Two\\game.exe"));
}

TEST("the Vulkan loader's list leaves out games with anti-cheat, also when they were listed before") {
    for (const wchar_t* d : {L"\\plain", L"\\online", L"\\online\\bin"}) CreateDirectoryW((g_dir + d).c_str(), nullptr);
    const std::wstring plain = g_dir + L"\\plain\\plain.exe", online = g_dir + L"\\online\\bin\\online.exe";
    GameList list(L"loader.txt"), players(L"loader-players.txt");
    list.Add(plain, L"Plain");
    list.Add(online, L"Online");
    list.Add(L"C:\\cs\\cs2.exe", L"Known by its name");
    players.Add(g_dir + L"\\online\\bin\\player.exe", L"Player");
    std::wstring error;
    auto loaded = [&](const char* exe) { return Get(DataDirW() + L"\\vk_loader_settings.json").find(exe) != std::string::npos; };
    CHECK(ApplyLoaderSettings(list, L"C:\\x\\phosphor_layer.json", error, &players));
    CHECK(loaded("plain.exe") && loaded("online.exe") && loaded("player.exe") && !loaded("cs2.exe"));
    CHECK(loaded("x\\\\phosphor_layer.json") && loaded("x\\\\phosphor_layer32.json"));   // 64-bit and 32-bit games
    CreateDirectoryW((g_dir + L"\\online\\BattlEye").c_str(), nullptr);   // an update of the game brings anti-cheat
    CHECK(ApplyLoaderSettings(list, L"C:\\x\\phosphor_layer.json", error, &players));
    CHECK(loaded("plain.exe") && !loaded("online.exe") && !loaded("player.exe"));
    CHECK_EQ(list.AntiCheatOf(online), std::wstring(L"BattlEye"));
    CHECK(list.AntiCheatOf(plain).empty());
    // Easy Anti-Cheat's own folder in Program Files (x86) says nothing about the programs next to it.
    for (const wchar_t* d : {L"\\Program Files (x86)", L"\\Program Files (x86)\\EasyAntiCheat", L"\\Program Files (x86)\\mpv"})
        CreateDirectoryW((g_dir + d).c_str(), nullptr);
    CHECK(NearbyEntries(g_dir + L"\\Program Files (x86)\\mpv\\mpv.exe").size() == 0);
    CHECK(list.Contains(online));
    UnregisterAll();
}

namespace {
void* g_table[1];
VKAPI_ATTR VkResult VKAPI_CALL FakeCreate(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance* out) {
    *out = (VkInstance)&g_table;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL FakeDestroy(VkInstance, const VkAllocationCallbacks*) {}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL FakeNext(VkInstance, const char* name) {
    const std::string n = name;
    return n == "vkCreateInstance" ? (PFN_vkVoidFunction)FakeCreate : n == "vkDestroyInstance" ? (PFN_vkVoidFunction)FakeDestroy : nullptr;
}
// Loads the built layer as the Vulkan loader does, creates an instance, and returns what the layer logged.
std::string LayerLog(const std::wstring& signForSecond = L"") {
    const std::wstring log = DataDirW() + L"\\phosphor.log";
    DeleteFileW(log.c_str());
    HMODULE m = LoadLibraryW(L"build\\win\\phosphor_layer.dll");
    if (!m) return "no layer";
    auto gipa = (PFN_vkGetInstanceProcAddr)(void*)GetProcAddress(m, "vkGetInstanceProcAddr");
    auto create = (PFN_vkCreateInstance)gipa(nullptr, "vkCreateInstance");
    VkLayerInstanceLink link{nullptr, FakeNext, nullptr};
    VkLayerInstanceCreateInfo chain{VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, nullptr, VK_LAYER_LINK_INFO, {}};
    chain.u.pLayerInfo = &link;
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, &chain};
    VkInstance instance{};
    const VkResult r = create(&ci, nullptr, &instance);
    if (!signForSecond.empty()) {   // the anti-cheat shows up between the game's first instance and its second
        CreateDirectoryW(signForSecond.c_str(), nullptr);
        chain.u.pLayerInfo = &link;
        create(&ci, nullptr, &instance);
        RemoveDirectoryW(signForSecond.c_str());
    }
    ((PFN_vkDestroyInstance)gipa(instance, "vkDestroyInstance"))(instance, nullptr);
    FreeLibrary(m);
    return r == VK_SUCCESS ? Get(log) : "create failed";
}
}  // namespace

TEST("the Vulkan layer does nothing in a game with anti-cheat") {
    CHECK(AntiCheatHere().empty());
    CHECK(LayerLog().find("loaded. Filter on") != std::string::npos);
    const std::wstring sign = Utf8ToWide(AppFolder()) + L"\\BattlEye";
    CreateDirectoryW(sign.c_str(), nullptr);
    CHECK_EQ(AntiCheatHere(), std::wstring(L"BattlEye"));
    const std::string log = LayerLog();
    RemoveDirectoryW(sign.c_str());
    CHECK(log.find("Filter off: this game uses BattlEye.") != std::string::npos);
    CHECK(log.find("loaded. Filter") == std::string::npos);
    CHECK(LayerLog(sign).find("Filter off: this game uses BattlEye.") != std::string::npos);
}

int wmain() {
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    g_dir = std::wstring(temp) + L"phosphor-app-unit-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(g_dir.c_str(), nullptr);
    _wputenv_s(L"PHOSPHOR_CONFIG", (g_dir + L"\\phosphor.ini").c_str());
    const int failed = check::RunAll();
    SHFILEOPSTRUCTW op{};
    std::wstring from = g_dir + L'\0';
    op.wFunc = FO_DELETE; op.pFrom = from.c_str(); op.fFlags = FOF_NO_UI;
    SHFileOperationW(&op);
    return failed ? 1 : 0;
}
