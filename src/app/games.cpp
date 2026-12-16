#include "games.h"
#include "install.h"

#include <windows.h>

#include <cmath>
#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <fstream>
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

bool WriteFileUtf8(const std::wstring& path, const std::string& text) {
    const std::wstring tmp = path + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(f, text.data(), (DWORD)text.size(), &written, nullptr) && written == text.size();
    CloseHandle(f);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

}  // namespace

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
            e.name = Utf8ToWide(rest.substr(tab2 + 1));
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
                           : "# Games Phosphor is on for: FILETIME <tab> exe path as the game reports it <tab> name. Edit in the Phosphor app.\r\n";
    for (const auto& e : entries_)
        text += std::to_string(e.added) + "\t" + WideToUtf8(e.path) + "\t" + WideToUtf8(e.name) + "\r\n";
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
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    std::wstring n = name.empty() ? NameOf(path) : name;
    entries_.push_back({path, ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime, n});
    return true;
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

// ---------------------------------------------------------------- Vulkan loader settings

bool ApplyLoaderSettings(const GameList& games, const std::wstring& manifestPath, std::wstring& error,
                         const GameList* extra) {
    const std::wstring file = LoaderSettingsFile();
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kLoaderSettingsKey, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &key,
                        nullptr) != ERROR_SUCCESS) {
        error = L"Could not open the Vulkan loader settings key in the registry.";
        return false;
    }
    auto paths = games.AllPaths();
    if (extra)
        for (const auto& p : extra->AllPaths())
            if (!games.ContainsExact(p)) paths.push_back(p);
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
        "      \"layers\": [\n"
        "        {\n"
        "          \"control\": \"on\",\n"
        "          \"name\": \"VK_LAYER_PHOSPHOR_crt\",\n"
        "          \"path\": " + JsonString(manifestPath) + ",\n"
        "          \"treat_as_implicit_manifest\": false\n"
        "        },\n"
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

void EnsureSettingsFile() {
    CreateDirectoryW(DataDirW().c_str(), nullptr);
    const std::wstring path = IniPath();
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    WriteFileUtf8(path, DefaultSettingsText());
}

namespace {
void WriteSettings(const std::wstring& ini, const std::wstring& section, const Settings& s) {
    auto put = [&](const wchar_t* key, const std::wstring& value) {
        WritePrivateProfileStringW(section.c_str(), key, value.c_str(), ini.c_str());
    };
    auto num = [](double v) {
        wchar_t buf[32];
        std::swprintf(buf, 32, L"%.2f", v);
        return std::wstring(buf);
    };
    auto num3 = [](double v) {
        wchar_t buf[32];
        std::swprintf(buf, 32, L"%.3f", v);
        return std::wstring(buf);
    };
    put(L"enabled_at_start", s.enabledAtStart ? L"1" : L"0");
    put(L"crt_model", std::to_wstring(s.model));
    put(L"base_model", std::to_wstring(s.baseModel));
    put(L"source_lines", std::to_wstring(s.sourceLines));
    put(L"source_width", std::to_wstring(s.sourceWidth));
    put(L"picture_shape", std::to_wstring(s.aspect));
    put(L"even_lines", s.evenLines ? L"1" : L"0");
    put(L"decimate_x", s.decimateX ? L"1" : L"0");
    put(L"line_average", s.lineAverage ? L"1" : L"0");
    put(L"scanline_strength", num(s.scanStrength));
    put(L"beam_min", num(s.beamMin));
    put(L"beam_max", num(s.beamMax));
    WritePrivateProfileStringW(section.c_str(), L"mask", nullptr, ini.c_str());   // 0.7's key, replaced by the three below
    put(L"mask_type", std::to_wstring(s.mask));
    put(L"mask_size", std::to_wstring(s.maskSize));
    put(L"mask_bgr", s.maskBgr ? L"1" : L"0");
    put(L"mask_soft", s.maskSoft ? L"1" : L"0");
    put(L"mask_strength", num(s.maskStrength));
    put(L"mask_highlights", num(s.maskHighlights));
    put(L"blur", num(s.blur));
    put(L"glow", num(s.glow));
    put(L"cable", std::to_wstring(s.cable));
    put(L"ringing", num(s.ringing));
    put(L"gamma", num(s.gamma));
    put(L"color_temperature", std::to_wstring((int)std::lround(s.temperature)));
    put(L"saturation", num(s.saturation));
    put(L"phosphors", std::to_wstring(s.phosphors));
    put(L"brightness", num(s.brightness));
    put(L"black_level", num3(s.blackLevel));
    put(L"video_levels", std::to_wstring(s.videoLevels));
    put(L"vertical_game", s.verticalGame ? L"1" : L"0");
    // 0.25 Experimental: the key is there only while on. The Stable build reads it too, so it keeps it as it was.
    if (s.hdrOutput) put(L"hdr_output", L"1");
    else WritePrivateProfileStringW(section.c_str(), L"hdr_output", nullptr, ini.c_str());
    put(L"exp.composite", std::to_wstring(s.composite));   // both builds keep it; only Experimental uses it
    put(L"screen_curve", num(s.curve));
    put(L"curve_type", std::to_wstring(s.curveType));
    put(L"convergence", num(s.convergence));
    put(L"bezel", std::to_wstring(s.bezel));
    put(L"bezel_size", num(s.bezelSize));
    put(L"bezel_reflection", num(s.bezelReflect));
    put(L"bezel_glow", num(s.bezelGlow));
    put(L"bezel_extended", s.bezelExtended ? L"1" : L"0");
    put(L"bezel_color", std::to_wstring(s.bezelColor));
    put(L"bezel_fit", s.bezelFit ? L"1" : L"0");
    put(L"model_shape", s.modelShape ? L"1" : L"0");
}
}  // namespace

void SaveSettingsSection(const std::wstring& section, const Settings& s) {
    WriteSettings(IniPath(), section, s);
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

bool SaveProfile(const std::wstring& exe, const Settings& s) {
    const std::wstring dir = ProfilesDirW();
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    const std::wstring file = ProfileFile(exe);
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES)
        WriteFileUtf8(file, "; Phosphor profile for " + WideToUtf8(Lower(exe)) + ". Missing values come from [default] in phosphor.ini.\r\n");
    WriteSettings(file, L"profile", s);
    WritePrivateProfileStringW(Lower(exe).c_str(), nullptr, nullptr, IniPath().c_str());   // 0.6's copy
    MirrorBackup();
    return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES;
}

void DeleteProfile(const std::wstring& exe) {
    DeleteFileW(ProfileFile(exe).c_str());
    WritePrivateProfileStringW(Lower(exe).c_str(), nullptr, nullptr, IniPath().c_str());
    MirrorBackup();
}

void DeleteConsoleProfiles(const std::wstring& program) {
    const std::wstring dir = ProfilesDirW();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\" + Lower(program) + L"@*.ini").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do DeleteFileW((dir + L"\\" + fd.cFileName).c_str());
    while (FindNextFileW(h, &fd));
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
        if (!HasProfile(l)) SaveProfile(l, LoadSettings(WideToUtf8(l)));
        else WritePrivateProfileStringW(sec.c_str(), nullptr, nullptr, IniPath().c_str());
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

bool HasSettingsSection(const std::wstring& section) {
    wchar_t buf[256] = {};
    return GetPrivateProfileSectionW(section.c_str(), buf, 256, IniPath().c_str()) > 0;
}

}  // namespace phosphor
