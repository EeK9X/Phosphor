#include "game_filter.h"

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <set>
#include <unordered_map>

namespace phosphor {
namespace {

std::wstring LowerText(std::wstring s) {
    for (auto& c : s) c = (wchar_t)std::towlower(c);
    return s;
}

std::wstring Trimmed(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::iswspace(s[a])) ++a;
    while (b > a && std::iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring FileNameOf(const std::wstring& path) {
    const auto slash = path.find_last_of(L"\\/");
    return LowerText(Trimmed(slash == std::wstring::npos ? path : path.substr(slash + 1)));
}

// Lower case, forward slashes turned to back slashes, no trailing slash.
std::wstring Folder(std::wstring path) {
    path = LowerText(path);
    std::replace(path.begin(), path.end(), L'/', L'\\');
    while (!path.empty() && path.back() == L'\\') path.pop_back();
    return path;
}

const std::unordered_map<std::wstring, const wchar_t*>& Index() {
    static const auto index = [] {
        std::unordered_map<std::wstring, const wchar_t*> map;
        for (const auto& category : BuiltInIgnored())
            for (const auto* app : category.apps) map.emplace(app, category.name);
        return map;
    }();
    return index;
}

// Apps people do filter, on the Videos tab, so they aren't on the ignored list. They never come up as the game.
bool IsBrowser(const std::wstring& name) {
    static const std::set<std::wstring> names{
        L"chrome.exe", L"msedge.exe", L"firefox.exe", L"brave.exe", L"opera.exe", L"vivaldi.exe", L"arc.exe", L"waterfox.exe",
        L"librewolf.exe", L"floorp.exe", L"zen.exe", L"thorium.exe", L"chromium.exe", L"iexplore.exe"};
    return names.count(name) != 0;
}
bool IsMediaApp(const std::wstring& name) {
    static const std::set<std::wstring> names{
        L"photos.exe", L"microsoft.photos.exe", L"microsoft.media.player.exe", L"video.ui.exe", L"spotify.exe", L"itunes.exe",
        L"applemusic.exe", L"tidal.exe", L"plex.exe", L"plex htpc.exe", L"foobar2000.exe", L"musicbee.exe", L"aimp.exe"};
    return names.count(name) != 0;
}

bool Has(const std::vector<std::wstring>& names, const std::wstring& name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

}  // namespace

const std::vector<BlockCategory>& BuiltInIgnored() {
    // Wrong or missing names cost nothing: the program is then judged by its graphics API and signs of a game.
    static const std::vector<BlockCategory> list{
        {L"Windows", {
            L"explorer.exe", L"applicationframehost.exe", L"searchhost.exe", L"searchapp.exe", L"startmenuexperiencehost.exe",
            L"shellexperiencehost.exe", L"textinputhost.exe", L"lockapp.exe", L"systemsettings.exe", L"taskmgr.exe",
            L"widgets.exe", L"phoneexperiencehost.exe", L"gamebar.exe", L"gamebarftserver.exe", L"xboxpcapp.exe",
            L"xboxpcappft.exe", L"gamelaunchhelper.exe", L"winstore.app.exe", L"notepad.exe", L"mspaint.exe",
            L"calculatorapp.exe", L"snippingtool.exe", L"screenclippinghost.exe", L"clipchamp.exe", L"windowsterminal.exe", L"wt.exe",
            L"openconsole.exe", L"conhost.exe", L"powershell.exe", L"pwsh.exe", L"cmd.exe", L"mstsc.exe",
            L"onedrive.exe", L"msedgewebview2.exe", L"outlook.exe", L"olk.exe", L"hxoutlook.exe"}},
        {L"Game launchers", {
            L"steam.exe", L"steamwebhelper.exe", L"epicgameslauncher.exe", L"epicwebhelper.exe", L"goggalaxy.exe",
            L"galaxyclient.exe", L"battle.net.exe", L"eadesktop.exe", L"origin.exe", L"ubisoftconnect.exe", L"upc.exe",
            L"riotclientux.exe", L"riotclientservices.exe", L"itch.exe", L"heroic.exe", L"playnite.desktopapp.exe", L"launchbox.exe"}},
        {L"Chat and calls", {
            L"discord.exe", L"slack.exe", L"teams.exe", L"ms-teams.exe", L"zoom.exe", L"skype.exe", L"whatsapp.exe",
            L"telegram.exe", L"signal.exe", L"element.exe", L"teamspeak.exe", L"ts3client_win64.exe"}},
        {L"Overlays and system tools", {
            L"msiafterburner.exe", L"rtss.exe", L"nvidia app.exe", L"nvidia overlay.exe", L"nvcontainer.exe", L"nvcplui.exe",
            L"nvidia broadcast.exe", L"radeonsoftware.exe", L"obs64.exe", L"obs32.exe", L"streamlabs obs.exe", L"sharex.exe",
            L"capframex.exe", L"presentmon.exe", L"lossless scaling.exe", L"skif.exe", L"phosphor.exe", L"phosphor_screen.exe",
            L"flatline.exe", L"hwinfo64.exe", L"wallpaper32.exe", L"wallpaper64.exe", L"lively.exe", L"rainmeter.exe",
            L"powertoys.exe", L"displayfusion.exe", L"signalrgb.exe", L"icue.exe", L"lghub.exe", L"steelseriesgg.exe",
            L"anydesk.exe", L"teamviewer.exe", L"everything.exe", L"oledtextfix.exe", L"puretype.exe",
            L"puretypeui.exe", L"mactray.exe", L"macloader.exe", L"macloader64.exe", L"macwiz.exe"}},
        {L"Office and notes", {
            L"winword.exe", L"excel.exe", L"powerpnt.exe", L"onenote.exe", L"msaccess.exe", L"acrobat.exe", L"acrord32.exe",
            L"notion.exe", L"obsidian.exe", L"claude.exe", L"chatgpt.exe", L"1password.exe", L"bitwarden.exe",
            L"keepassxc.exe", L"dropbox.exe"}},
        {L"Creative and developer apps", {
            L"photoshop.exe", L"illustrator.exe", L"afterfx.exe", L"adobe premiere pro.exe", L"lightroom.exe", L"resolve.exe",
            L"blender.exe", L"krita.exe", L"figma.exe", L"code.exe", L"cursor.exe", L"devenv.exe", L"notepad++.exe",
            L"unrealeditor.exe", L"unity.exe", L"qrenderdoc.exe"}},
    };
    return list;
}

const wchar_t* IgnoredCategory(const std::wstring& exe) {
    const auto it = Index().find(FileNameOf(exe));
    return it == Index().end() ? nullptr : it->second;
}

bool IgnoredApps::Ignores(const std::wstring& exe) const {
    const auto name = FileNameOf(exe);
    return Has(added, name) || (IgnoredCategory(name) && !Has(unchecked, name));
}

void IgnoredApps::Set(const std::wstring& exe, bool ignore) {
    const auto name = FileNameOf(exe);
    if (name.empty()) return;
    for (auto* list : {&added, &unchecked}) list->erase(std::remove(list->begin(), list->end(), name), list->end());
    if (ignore == (IgnoredCategory(name) != nullptr)) return;
    (ignore ? added : unchecked).push_back(name);
}

bool IgnoredApps::NeverAPlayer(const std::wstring& exe) const { return Ignores(exe) || IsBrowser(FileNameOf(exe)); }

bool IsEmulator(const std::wstring& exe) {
    static const std::set<std::wstring> names{
        L"retroarch.exe", L"dolphin.exe", L"pcsx2.exe", L"pcsx2-qt.exe", L"pcsx2-qtx64.exe", L"pcsx2-qtx64-avx2.exe",
        L"rpcs3.exe", L"ryujinx.exe", L"yuzu.exe", L"suyu.exe", L"citron.exe", L"eden.exe", L"citra-qt.exe", L"azahar.exe",
        L"lime3ds.exe", L"cemu.exe", L"xemu.exe", L"xenia.exe", L"xenia_canary.exe", L"duckstation-qt-x64-releaseltcg.exe",
        L"duckstation.exe", L"ppssppwindows64.exe", L"ppssppwindows.exe", L"vita3k.exe", L"shadps4.exe", L"flycast.exe",
        L"redream.exe", L"melonds.exe", L"mame.exe", L"mame64.exe", L"mednafen.exe", L"ares.exe", L"bsnes.exe",
        L"mesen.exe", L"snes9x.exe", L"snes9x-x64.exe", L"project64.exe", L"mgba.exe", L"scummvm.exe", L"dosbox.exe",
        L"dosbox-x.exe", L"dosbox-staging.exe", L"86box.exe", L"pcem.exe",
        // 0.38: the rest of presets/suggest.txt's emulators (a unit test keeps the two in step)
        L"mameui64.exe", L"fbneo.exe", L"fbneo64.exe", L"stella.exe", L"stella64.exe", L"nestopia.exe", L"punes.exe",
        L"punes64.exe", L"fceux.exe", L"fceux64.exe", L"simple64-gui.exe", L"rmg.exe", L"sudachi.exe", L"sameboy.exe",
        L"nanoboyadvance.exe", L"visualboyadvance-m.exe", L"desmume.exe", L"blastem.exe", L"yabasanshiro.exe",
        L"kronos.exe", L"winuae.exe", L"winuae64.exe", L"x64sc.exe"};
    return names.count(FileNameOf(exe)) != 0;
}

GameEvidence FindGameEvidence(const std::wstring& exePath, const std::vector<std::wstring>& modules) {
    bool strong = false;
    const auto path = Folder(exePath);
    static const wchar_t* const stores[] = {
        L"\\steamapps\\common\\", L"\\epic games\\", L"\\gog games\\", L"\\gog galaxy\\games\\", L"\\xboxgames\\",
        L"\\ea games\\", L"\\origin games\\", L"\\ubisoft game launcher\\games\\", L"\\riot games\\",
        L"\\amazon games\\library\\", L"\\battle.net\\games\\", L"\\itch\\apps\\", L"\\heroic\\games\\"};
    for (const auto* store : stores)
        if (path.find(store) != std::wstring::npos) strong = true;
    const auto exe = FileNameOf(exePath);
    for (const std::wstring end : {L"-win64-shipping.exe", L"-wingdk-shipping.exe", L"-win32-shipping.exe"})
        if (exe.size() > end.size() && exe.compare(exe.size() - end.size(), end.size(), end) == 0) strong = true;
    static const std::set<std::wstring> strongModules{
        L"steam_api.dll", L"steam_api64.dll", L"eossdk-win64-shipping.dll", L"eossdk-win32-shipping.dll", L"galaxy.dll",
        L"galaxy64.dll", L"xgameruntime.dll", L"discord_game_sdk.dll", L"unityplayer.dll", L"gameassembly.dll",
        L"nvngx_dlss.dll", L"nvngx_dlssg.dll", L"nvngx_dlssd.dll", L"sl.interposer.dll", L"amd_fidelityfx_dx12.dll",
        L"amd_fidelityfx_vk.dll", L"amd_fidelityfx_loader_dx12.dll", L"libxess.dll", L"libxess_fg.dll", L"amd_ags_x64.dll"};
    static const std::set<std::wstring> weakModules{
        L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll", L"xinput1_2.dll", L"xinput1_1.dll", L"dinput8.dll",
        L"gameinput.dll", L"sdl2.dll", L"sdl3.dll", L"sdl.dll", L"fmod.dll", L"fmod64.dll", L"fmodstudio.dll",
        L"fmodstudio64.dll", L"fmodex.dll", L"fmodex64.dll", L"openal32.dll", L"soft_oal.dll", L"xaudio2_7.dll",
        L"bink2w64.dll", L"binkw64.dll", L"binkw32.dll", L"bink2w32.dll", L"physx3_x64.dll", L"physx_64.dll", L"physxloader.dll"};
    auto family = [](const std::wstring& name) -> std::wstring {   // versions of one library count once
        for (const wchar_t* f : {L"xinput", L"fmod", L"bink", L"sdl", L"physx"})
            if (name.rfind(f, 0) == 0) return f;
        if (name == L"soft_oal.dll") return L"openal32.dll";
        return name;
    };
    std::set<std::wstring> weak;
    for (const auto& module : modules) {
        const auto name = FileNameOf(module);
        if (strongModules.count(name)) strong = true;
        else if (weakModules.count(name)) weak.insert(family(name));
    }
    if (strong) return GameEvidence::Strong;
    return weak.size() >= 2 ? GameEvidence::Weak : GameEvidence::None;
}

std::vector<std::wstring> SplitNameList(const std::wstring& list) {
    std::vector<std::wstring> out;
    std::wstring item;
    auto flush = [&] {
        const auto name = FileNameOf(item);
        item.clear();
        if (!name.empty() && std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
    };
    for (wchar_t c : list) {
        if (c == L',' || c == L';' || c == L'\n' || c == L'\r') flush();
        else item += c;
    }
    flush();
    return out;
}

std::wstring JoinNameList(const std::vector<std::wstring>& names) {
    std::wstring out;
    for (const auto& n : names) {
        if (!out.empty()) out += L", ";
        out += n;
    }
    return out;
}

bool IgnoredApps::NeverTheGame(const std::wstring& exePath, const std::wstring& windowsFolder) const {
    const auto name = FileNameOf(exePath);
    if (name.empty()) return false;
    if (Ignores(name) || IsBrowser(name) || IsMediaApp(name)) return true;
    if (Has(unchecked, name)) return false;
    const auto windows = Folder(windowsFolder);
    if (windows.empty()) return false;
    const auto path = Folder(exePath);
    return path.size() > windows.size() + 1 && path.compare(0, windows.size(), windows) == 0 && path[windows.size()] == L'\\';
}

int GameScore(const GameFacts& f) {
    if (f.notGame && !f.listed) return 0;   // "Ignore" wins unless it was switched on on purpose
    if (f.filtered) return 4;
    if (f.listed) return 3;
    if (f.vulkanOrD3D12 || f.fullscreen || f.emulator || f.evidence == GameEvidence::Strong) return 2;
    if (f.otherApi) return 1;   // Direct3D 9-11 and OpenGL draw ordinary apps too: the "Ignore" check box is for those
    return 0;
}

bool FollowForeground(int shownScore, int newScore) {
    if (newScore <= 0) return false;
    return shownScore < 3 || newScore >= 3;
}

}  // namespace phosphor
