#include "games.h"
#include "anticheat.h"
#include "install.h"

#include <windows.h>

#include <cmath>
#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

namespace phosphor {

namespace {

const wchar_t* kLoaderSettingsKey = L"SOFTWARE\\Khronos\\Vulkan\\LoaderSettings";
const wchar_t* kImplicitLayersKey = L"SOFTWARE\\Khronos\\Vulkan\\ImplicitLayers";
const wchar_t* kLoaderSettingsName = L"vk_loader_settings.json";

bool EndsWithNoCase(const std::wstring& s, const std::wstring& tail) {
    if (s.size() < tail.size()) return false;
    return _wcsicmp(s.c_str() + s.size() - tail.size(), tail.c_str()) == 0;
}

std::wstring LoaderSettingsFile() { return DataDirW() + L"\\" + kLoaderSettingsName; }
std::wstring IniPath() { return Utf8ToWide(SettingsPath()); }

std::string JsonString(const std::wstring& w) {
    std::string s = WideToUtf8(w), out = "\"";
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if ((unsigned char)c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned char)c);
            out += buf;
        } else out += c;
    }
    return out + "\"";
}

uint64_t Now() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

}  // namespace

bool ReadFileBytes(const std::wstring& path, std::string& out) {
    std::ifstream in(path.c_str(), std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), {});
    return !in.bad();
}

bool WriteFileUtf8(const std::wstring& path, const std::string& text) {
    const std::wstring tmp = path + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(f, text.data(), (DWORD)text.size(), &written, nullptr) && written == text.size() &&
              FlushFileBuffers(f);
    CloseHandle(f);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

bool IsBlankFile(const std::wstring& path) {
    std::string text;
    return ReadFileBytes(path, text) && text.find_first_not_of(std::string("\0 \t\r\n", 5)) == std::string::npos;
}

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)std::towlower(c);
    return s;
}

std::wstring FileName(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring Utf8ToWide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring DataDirW() { return Utf8ToWide(DataDir()); }

std::wstring GameList::File() const { return DataDirW() + L"\\" + file_; }

// ---------------------------------------------------------------- game list

void GameList::Load() {
    entries_.clear();
    std::ifstream in(File().c_str(), std::ios::binary);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        GameEntry e;
        e.added = std::strtoull(line.substr(0, tab).c_str(), nullptr, 10);
        std::string rest = line.substr(tab + 1);
        size_t tab2 = rest.find('\t');
        if (tab2 != std::string::npos) {
            const size_t tab3 = rest.find('\t', tab2 + 1);
            e.name = Utf8ToWide(rest.substr(tab2 + 1, tab3 == std::string::npos ? tab3 : tab3 - tab2 - 1));
            if (tab3 != std::string::npos) e.played = std::strtoull(rest.c_str() + tab3 + 1, nullptr, 10);
            rest = rest.substr(0, tab2);
        }
        e.path = Utf8ToWide(rest);
        if (!e.path.empty() && !ContainsExact(e.path)) entries_.push_back(e);
    }
}

bool GameList::Save() const {
    CreateDirectoryW(DataDirW().c_str(), nullptr);
    std::string text = file_ == L"players.txt"
                           ? "# Video players Phosphor is on for: FILETIME <tab> exe path <tab> name. Edit in the Phosphor app.\r\n"
                       : file_ == L"screen_apps.txt"
                           ? "# Apps the screen-copy filter is on for: FILETIME <tab> exe path or name <tab> name. Edit in the Phosphor app.\r\n"
                           : "# Games in Phosphor: FILETIME <tab> exe path as the game reports it <tab> name <tab> FILETIME last played. Edit in the Phosphor app.\r\n";
    for (const auto& e : entries_)
        text += std::to_string(e.added) + "\t" + WideToUtf8(e.path) + "\t" + WideToUtf8(e.name) + (e.played ? "\t" + std::to_string(e.played) : "") + "\r\n";
    const bool ok = WriteFileUtf8(File(), text);
    MirrorBackup();
    return ok;
}

std::vector<GameEntry> GameList::Distinct() const {
    std::vector<GameEntry> out;
    for (const auto& e : entries_) {
        bool seen = false;
        for (const auto& o : out)
            if (_wcsicmp(o.path.c_str(), e.path.c_str()) == 0) seen = true;
        if (!seen) out.push_back(e);
    }
    return out;
}

std::vector<std::wstring> GameList::AllPaths() const {
    std::vector<std::wstring> out;
    for (const auto& e : entries_) out.push_back(e.path);
    return out;
}

bool GameList::Contains(const std::wstring& path) const {
    for (const auto& e : entries_)
        if (_wcsicmp(e.path.c_str(), path.c_str()) == 0) return true;
    return false;
}

bool GameList::ContainsExact(const std::wstring& path) const {
    for (const auto& e : entries_)
        if (e.path == path) return true;
    return false;
}

uint64_t GameList::AddedTime(const std::wstring& path) const {
    uint64_t t = 0;
    for (const auto& e : entries_)
        if (_wcsicmp(e.path.c_str(), path.c_str()) == 0) t = std::max(t, e.added);
    return t;
}

bool GameList::Add(const std::wstring& path, const std::wstring& name) {
    if (ContainsExact(path)) return false;
    std::wstring n = name.empty() ? NameOf(path) : name;
    entries_.push_back({path, Now(), 0, n});
    return true;
}

void GameList::SetPlayed(const std::wstring& path) {
    for (auto& e : entries_)
        if (_wcsicmp(e.path.c_str(), path.c_str()) == 0) e.played = Now();
}

std::wstring GameList::NameOf(const std::wstring& path) const {
    for (const auto& e : entries_)
        if (_wcsicmp(e.path.c_str(), path.c_str()) == 0 && !e.name.empty()) return e.name;
    return {};
}

void GameList::SetName(const std::wstring& path, const std::wstring& name) {
    for (auto& e : entries_)
        if (_wcsicmp(e.path.c_str(), path.c_str()) == 0) e.name = name;
}

void GameList::Remove(const std::wstring& path) {
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [&](const GameEntry& e) { return _wcsicmp(e.path.c_str(), path.c_str()) == 0; }),
                   entries_.end());
}

bool GameList::SharesFileName(const std::wstring& path) const {
    const std::wstring name = FileName(path);
    return std::any_of(entries_.begin(), entries_.end(), [&](const GameEntry& e) {
        return _wcsicmp(FileName(e.path).c_str(), name.c_str()) == 0 && _wcsicmp(e.path.c_str(), path.c_str()) != 0;
    });
}

void GameList::CheckAntiCheat() {
    for (auto& e : entries_) {
        // A game on another computer isn't checked here: asking one that is off can take half a minute. The layer checks.
        const bool remote = e.path.compare(0, 2, L"\\\\") == 0 || GetDriveTypeW(e.path.substr(0, 3).c_str()) == DRIVE_REMOTE;
        e.antiCheat = DetectAntiCheat(e.path, {}, remote ? std::vector<std::wstring>{} : NearbyEntries(e.path));
    }
}

std::wstring GameList::AntiCheatOf(const std::wstring& path) const {
    for (const auto& e : entries_)
        if (_wcsicmp(e.path.c_str(), path.c_str()) == 0) return e.antiCheat;
    return {};
}

// ---------------------------------------------------------------- Vulkan loader settings

namespace {
// "...\\phosphor_layer.json" -> "...\\phosphor_layer32.json", beside it.
std::wstring Manifest32(const std::wstring& manifest) { return manifest.substr(0, manifest.rfind(L'.')) + L"32.json"; }
}  // namespace

bool ApplyLoaderSettings(GameList& games, const std::wstring& manifestPath, std::wstring& error, GameList* extra) {
    const std::wstring file = LoaderSettingsFile();
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kLoaderSettingsKey, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &key,
                        nullptr) != ERROR_SUCCESS) {
        error = L"Could not open the Vulkan loader settings key in the registry.";
        return false;
    }
    std::vector<std::wstring> paths;
    games.CheckAntiCheat();
    for (const auto& p : games.AllPaths())
        if (games.AntiCheatOf(p).empty()) paths.push_back(p);
    if (extra) {
        extra->CheckAntiCheat();
        for (const auto& p : extra->AllPaths())
            if (!games.ContainsExact(p) && extra->AntiCheatOf(p).empty()) paths.push_back(p);
    }
    if (paths.empty()) {
        RegDeleteValueW(key, file.c_str());
        RegCloseKey(key);
        DeleteFileW(file.c_str());
        return true;
    }
    // One settings block for the listed exe paths: Phosphor's layer on, every other layer as Windows has it.
    std::string json =
        "{\n"
        "  \"file_format_version\": \"1.0.0\",\n"
        "  \"settings_array\": [\n"
        "    {\n"
        "      \"app_keys\": [\n";
    for (size_t i = 0; i < paths.size(); ++i)
        json += "        " + JsonString(paths[i]) + (i + 1 < paths.size() ? ",\n" : "\n");
    json +=
        "      ],\n"
        "      \"layers\": [\n";
    // The 64-bit layer and the 32-bit one: a game's loader skips the one whose manifest is for the other kind.
    for (const std::wstring& manifest : {manifestPath, Manifest32(manifestPath)})
        json +=
            "        {\n"
            "          \"control\": \"on\",\n"
            "          \"name\": \"VK_LAYER_PHOSPHOR_crt\",\n"
            "          \"path\": " + JsonString(manifest) + ",\n"
            "          \"treat_as_implicit_manifest\": false\n"
            "        },\n";
    json +=
        "        { \"control\": \"unordered_layer_location\" }\n"
        "      ]\n"
        "    }\n"
        "  ]\n"
        "}\n";
    CreateDirectoryW(DataDirW().c_str(), nullptr);
    if (!WriteFileUtf8(file, json)) {
        RegCloseKey(key);
        error = L"Could not write " + file;
        return false;
    }
    DWORD zero = 0;
    LONG r = RegSetValueExW(key, file.c_str(), 0, REG_DWORD, (const BYTE*)&zero, sizeof(zero));
    RegCloseKey(key);
    if (r != ERROR_SUCCESS) {
        error = L"Could not register the Vulkan loader settings.";
        return false;
    }
    return true;
}

std::wstring ForeignLoaderSettings() {
    const std::wstring ours = LoaderSettingsFile();
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kLoaderSettingsKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return {};
    std::wstring found;
    for (DWORD i = 0;; ++i) {
        wchar_t name[2048];
        DWORD len = 2048;
        if (RegEnumValueW(key, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        std::wstring n(name, len);
        if (EndsWithNoCase(n, std::wstring(L"\\") + kLoaderSettingsName) && _wcsicmp(n.c_str(), ours.c_str()) != 0 &&
            GetFileAttributesW(n.c_str()) != INVALID_FILE_ATTRIBUTES) {
            found = n;
            break;
        }
    }
    RegCloseKey(key);
    return found;
}

void RemoveOldRegistration() {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kImplicitLayersKey, 0, KEY_READ | KEY_WRITE, &key) != ERROR_SUCCESS) return;
    std::vector<std::wstring> stale;
    for (DWORD i = 0;; ++i) {
        wchar_t name[2048];
        DWORD len = 2048;
        if (RegEnumValueW(key, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        std::wstring n(name, len);
        if (EndsWithNoCase(n, L"\\phosphor_layer.json")) stale.push_back(n);
    }
    for (const auto& n : stale) RegDeleteValueW(key, n.c_str());
    RegCloseKey(key);
}

void UnregisterLoaderSettingsIn(const std::wstring& dataDir) {
    const std::wstring file = dataDir + L"\\" + kLoaderSettingsName;
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kLoaderSettingsKey, 0, KEY_READ | KEY_WRITE, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, file.c_str());
        RegCloseKey(key);
    }
    DeleteFileW(file.c_str());
    DeleteFileW((file + L".tmp").c_str());
}

void UnregisterAll() {
    RemoveOldRegistration();
    UnregisterLoaderSettingsIn(DataDirW());
}

// ---------------------------------------------------------------- settings file

bool EnsureSettingsFile() {
    CreateDirectoryW(DataDirW().c_str(), nullptr);
    const std::wstring path = IniPath();
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES && !IsBlankFile(path)) return false;
    WriteFileUtf8(path, DefaultSettingsText());
    return true;
}

namespace {
// Only the values that differ from the file: Windows rewrites the whole file for each one.
void WriteSettings(const std::wstring& ini, const std::wstring& section, const Settings& s) {
    std::vector<wchar_t> lines(8192);
    while (GetPrivateProfileSectionW(section.c_str(), lines.data(), (DWORD)lines.size(), ini.c_str()) == lines.size() - 2)
        lines.resize(lines.size() * 2);
    std::map<std::wstring, std::wstring> saved;
    for (const wchar_t* p = lines.data(); *p; p += wcslen(p) + 1) {
        const std::wstring line = p;
        const size_t eq = line.find(L'='), end = line.find_last_not_of(L" \t=", eq);
        if (eq != std::wstring::npos && end != std::wstring::npos) saved.emplace(Lower(line.substr(0, end + 1)), line.substr(eq + 1));
    }
    for (const auto& [key, value] : SettingsValues(s)) {
        const std::wstring k = Utf8ToWide(key), v = Utf8ToWide(value);
        const auto old = saved.find(k);
        if (old == saved.end() ? v.empty() : !v.empty() && old->second == v) continue;
        WritePrivateProfileStringW(section.c_str(), k.c_str(), v.empty() ? nullptr : v.c_str(), ini.c_str());
    }
}
}  // namespace

void WriteSettingsSection(const std::wstring& section, const Settings& s) { WriteSettings(IniPath(), section, s); }

void SaveSettingsSection(const std::wstring& section, const Settings& s) {
    WriteSettingsSection(section, s);
    MirrorBackup();
}

namespace {
std::wstring gProfilesDir;   // cached: ProfilesDir() reads phosphor.ini
}
std::wstring ProfilesDirW() {
    if (gProfilesDir.empty()) gProfilesDir = Utf8ToWide(ProfilesDir());
    return gProfilesDir;
}
std::wstring ProfileFile(const std::wstring& exe) { return ProfilesDirW() + L"\\" + Lower(exe) + L".ini"; }

namespace {
// What Default means for a game; for a console in RetroArch ("retroarch.exe@nes") it is the emulator's look.
Settings DefaultsFor(const std::wstring& exe) {
    const size_t at = exe.find_last_of(L'@');
    return LoadSettings(at == std::wstring::npos || at == 0 ? "" : WideToUtf8(Lower(exe.substr(0, at))));
}
}  // namespace

Profiles LoadProfiles(const std::wstring& exe) {
    std::string text;
    ReadFileBytes(ProfileFile(exe), text);
    return ParseProfiles(text, DefaultsFor(exe));
}

bool SaveProfiles(const std::wstring& exe, const Profiles& p) {
    if (p.Nothing() && p.live.enabledAtStart == DefaultsFor(exe).enabledAtStart) {
        if (HasProfile(exe)) DeleteProfile(exe);
        return true;
    }
    const std::wstring dir = ProfilesDirW();
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    const bool ok = WriteFileUtf8(ProfileFile(exe), ProfilesText(p, WideToUtf8(exe), "\r\n"));
    MirrorBackup();
    return ok;
}

Profiles LoadSharedProfiles(const std::wstring& section) {
    const bool video = section == L"video";
    return SharedProfiles(video ? LoadVideoSettings() : LoadSettings(""), LoadSavedShared(video));
}

void SaveSharedProfiles(const std::wstring& section, const Profiles& p) {
    WriteSettingsSection(section, p.live);
    const std::wstring saved = section + L" saved";
    wchar_t some[4];
    if (p.Changed()) WriteSettingsSection(saved, p.saved[1]);
    else if (GetPrivateProfileSectionW(saved.c_str(), some, 4, IniPath().c_str())) WritePrivateProfileStringW(saved.c_str(), nullptr, nullptr, IniPath().c_str());
    MirrorBackup();
}

void DeleteProfile(const std::wstring& exe) {
    DeleteFileW(ProfileFile(exe).c_str());
    ForgetInBackup(ProfileFile(exe));
    WritePrivateProfileStringW(Lower(exe).c_str(), nullptr, nullptr, IniPath().c_str());
    MirrorBackup();
}

void DeleteConsoleProfiles(const std::wstring& program) {
    const std::wstring dir = ProfilesDirW();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\" + Lower(program) + L"@*.ini").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        DeleteFileW((dir + L"\\" + fd.cFileName).c_str());
        ForgetInBackup(dir + L"\\" + fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    MirrorBackup();
}

bool HasProfile(const std::wstring& exe) {
    return GetFileAttributesW(ProfileFile(exe).c_str()) != INVALID_FILE_ATTRIBUTES;
}

void MigrateOldSections() {
    // Phosphor 0.6 and older kept each game's settings as a section of phosphor.ini: move them to profile files.
    std::vector<wchar_t> names(65536);
    DWORD n = GetPrivateProfileSectionNamesW(names.data(), (DWORD)names.size(), IniPath().c_str());
    std::vector<std::wstring> sections;
    for (const wchar_t* p = names.data(); p < names.data() + n && *p; p += wcslen(p) + 1) sections.push_back(p);
    for (const auto& sec : sections) {
        const std::wstring l = Lower(sec);
        if (l.size() < 5 || l.compare(l.size() - 4, 4, L".exe") != 0) continue;
        if (!HasProfile(l)) {
            Profiles p = LoadProfiles(l);
            p.live = LoadSettings(WideToUtf8(l));
            p.Save(1);
            if (!SaveProfiles(l, p)) continue;
        }
        WritePrivateProfileStringW(sec.c_str(), nullptr, nullptr, IniPath().c_str());
    }
}

std::wstring ReadAppValue(const wchar_t* key, const wchar_t* fallback) {
    wchar_t buf[2048] = {};
    GetPrivateProfileStringW(L"app", key, fallback, buf, 2048, IniPath().c_str());
    return buf;
}

void WriteAppValue(const wchar_t* section, const wchar_t* key, const std::wstring& value) {
    WritePrivateProfileStringW(section, key, value.empty() ? nullptr : value.c_str(), IniPath().c_str());
    if (std::wstring(section) == L"paths") gProfilesDir.clear();
    MirrorBackup();
}

namespace {
const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
}

bool StartsWithWindows() {
    wchar_t buf[2048] = {};
    DWORD size = sizeof(buf);
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, L"Phosphor", RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS;
}

void SetStartWithWindows(bool on) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    if (on) {
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --startup";
        RegSetValueExW(key, L"Phosphor", 0, REG_SZ, (const BYTE*)cmd.c_str(), (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, L"Phosphor");
    }
    RegCloseKey(key);
}

void DeleteSettingsSection(const std::wstring& section) {
    WritePrivateProfileStringW(section.c_str(), nullptr, nullptr, IniPath().c_str());
    MirrorBackup();
}

}  // namespace phosphor
