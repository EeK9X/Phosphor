// Anti-cheat detection, shared with Flatline (same list). Phosphor refuses games that show any sign of anti-cheat.
#include "anticheat.h"

#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#endif

#include <array>
#include <cwctype>
#include <string_view>

namespace phosphor {
namespace {

std::wstring LowerName(std::wstring s) {
    for (auto& c : s) c = (wchar_t)std::towlower(c);
    return s;
}

struct Sign {
    std::wstring_view text;   // Lower case.
    std::wstring_view name;
};

// Module names (prefix match): DLLs anti-cheat systems load into the game.
constexpr std::array kModulePrefixes{
    Sign{L"easyanticheat", L"Easy Anti-Cheat"},
    Sign{L"eosanticheat", L"Easy Anti-Cheat"},
    Sign{L"beclient", L"BattlEye"},
    Sign{L"battleye", L"BattlEye"},
    Sign{L"ace-", L"Anti-Cheat Expert"},
    Sign{L"sguard", L"Anti-Cheat Expert"},
    Sign{L"npgg", L"nProtect GameGuard"},
    Sign{L"gameguard", L"nProtect GameGuard"},
    Sign{L"xhunter", L"XIGNCODE3"},
    Sign{L"x3.xem", L"XIGNCODE3"},
    Sign{L"pbcl", L"PunkBuster"},
    Sign{L"pbsv", L"PunkBuster"},
    Sign{L"faceit", L"FACEIT"},
    Sign{L"equ8", L"EQU8"},
    Sign{L"mhyprot", L"miHoYo anti-cheat"},
    Sign{L"mhypbase", L"miHoYo anti-cheat"},
    Sign{L"ehsvc", L"AhnLab HackShield"},
    Sign{L"vgk", L"Riot Vanguard"},
    Sign{L"anticheat", L"anti-cheat"},
};

// Files and folders near the game (exact names).
constexpr std::array kNearbyNames{
    Sign{L"easyanticheat", L"Easy Anti-Cheat"},
    Sign{L"easyanticheat_eos", L"Easy Anti-Cheat"},
    Sign{L"easyanticheat_eos_setup.exe", L"Easy Anti-Cheat"},
    Sign{L"easyanticheat_setup.exe", L"Easy Anti-Cheat"},
    Sign{L"start_protected_game.exe", L"Easy Anti-Cheat"},
    Sign{L"battleye", L"BattlEye"},
    Sign{L"beservice.exe", L"BattlEye"},
    Sign{L"beservice_x64.exe", L"BattlEye"},
    Sign{L"anticheatexpert", L"Anti-Cheat Expert"},
    Sign{L"gameguard", L"nProtect GameGuard"},
    Sign{L"gameguard.des", L"nProtect GameGuard"},
    Sign{L"xigncode", L"XIGNCODE3"},
    Sign{L"punkbuster", L"PunkBuster"},
    Sign{L"equ8", L"EQU8"},
    Sign{L"mhypbase.dll", L"miHoYo anti-cheat"},
    Sign{L"faceit", L"FACEIT"},
};

// Online games whose anti-cheat lives outside the game folder (VAC, Vanguard,
// Ricochet, Warden) or that are online-only.
constexpr std::array kExeNames{
    Sign{L"cs2.exe", L"Valve Anti-Cheat"},
    Sign{L"csgo.exe", L"Valve Anti-Cheat"},
    Sign{L"dota2.exe", L"Valve Anti-Cheat"},
    Sign{L"tf_win64.exe", L"Valve Anti-Cheat"},
    Sign{L"tf.exe", L"Valve Anti-Cheat"},
    Sign{L"left4dead2.exe", L"Valve Anti-Cheat"},
    Sign{L"deadlock.exe", L"Valve Anti-Cheat"},
    Sign{L"project8.exe", L"Valve Anti-Cheat"},
    Sign{L"valorant-win64-shipping.exe", L"Riot Vanguard"},
    Sign{L"valorant.exe", L"Riot Vanguard"},
    Sign{L"league of legends.exe", L"Riot Vanguard"},
    Sign{L"cod.exe", L"Ricochet"},
    Sign{L"cod24-cod.exe", L"Ricochet"},
    Sign{L"blackops6.exe", L"Ricochet"},
    Sign{L"modernwarfare.exe", L"Ricochet"},
    Sign{L"overwatch.exe", L"Warden"},
    Sign{L"wow.exe", L"Warden"},
    Sign{L"destiny2.exe", L"BattlEye"},
    Sign{L"r5apex.exe", L"Easy Anti-Cheat"},
    Sign{L"r5apex_dx12.exe", L"Easy Anti-Cheat"},
    Sign{L"fortniteclient-win64-shipping.exe", L"Easy Anti-Cheat"},
    Sign{L"rainbowsix.exe", L"BattlEye"},
    Sign{L"rainbowsix_be.exe", L"BattlEye"},
    Sign{L"tslgame.exe", L"BattlEye"},
    Sign{L"gta5.exe", L"BattlEye"},
    Sign{L"gta5_enhanced.exe", L"BattlEye"},
    Sign{L"escapefromtarkov.exe", L"BattlEye"},
    Sign{L"marvel-win64-shipping.exe", L"Anti-Cheat Expert"},
    Sign{L"thefinals.exe", L"Easy Anti-Cheat"},
    Sign{L"robloxplayerbeta.exe", L"Hyperion"},
};

std::wstring BaseName(const std::wstring& path) {
    const auto slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

} // namespace

std::wstring DetectAntiCheat(const std::wstring& exeName,
                             const std::vector<std::wstring>& loadedModules,
                             const std::vector<std::wstring>& nearbyEntries) {
    const auto exe = LowerName(BaseName(exeName));
    for (const auto& sign : kExeNames)
        if (exe == sign.text) return std::wstring(sign.name);
    for (const auto& module : loadedModules) {
        const auto name = LowerName(BaseName(module));
        for (const auto& sign : kModulePrefixes)
            if (name.compare(0, sign.text.size(), sign.text) == 0) return std::wstring(sign.name);
    }
    for (const auto& entry : nearbyEntries) {
        const auto name = LowerName(BaseName(entry));
        for (const auto& sign : kNearbyNames)
            if (name == sign.text) return std::wstring(sign.name);
    }
    return {};
}

#ifdef _WIN32
std::vector<std::wstring> NearbyEntries(const std::wstring& exePath) {
    std::vector<std::wstring> out;
    std::wstring dir = exePath.substr(0, exePath.find_last_of(L"\\/"));
    for (int level = 0; level < 4 && dir.size() > 3; ++level) {
        // Folders of many games and programs: what is in them says nothing about this one. Easy Anti-Cheat has a folder
        // of its own in Program Files (x86).
        const std::wstring folder = LowerName(BaseName(dir));
        if (folder == L"common" || folder == L"program files" || folder == L"program files (x86)") break;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
        if (h != INVALID_HANDLE_VALUE) {
            int count = 0;
            do {
                if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) out.emplace_back(fd.cFileName);
            } while (++count < 4000 && FindNextFileW(h, &fd));
            FindClose(h);
        }
        size_t slash = dir.find_last_of(L"\\/");
        if (slash == std::wstring::npos) break;
        dir = dir.substr(0, slash);
    }
    return out;
}

std::wstring AntiCheatHere() {
    std::vector<wchar_t> path(32768);
    const DWORD n = GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size());
    const std::wstring exe(path.data(), n);
    std::vector<std::wstring> modules;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        MODULEENTRY32W me{sizeof(me)};
        for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) modules.emplace_back(me.szModule);
        CloseHandle(snap);
    }
    return DetectAntiCheat(exe, modules, NearbyEntries(exe));
}
#endif

} // namespace phosphor
