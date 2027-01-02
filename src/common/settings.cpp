#include "settings.h"
#include "text.h"
#include "version.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace phosphor {

namespace {

bool ParseBool(const std::string& v, bool fallback) {
    std::string l = Lower(v);
    if (l == "1" || l == "true" || l == "yes" || l == "on") return true;
    if (l == "0" || l == "false" || l == "no" || l == "off") return false;
    return fallback;
}

// Only plain decimal numbers count, all of the value: "nan", "inf", hex ("0x1p3") and "0.5abc" keep the fallback.
// (std::clamp passes NaN through, and a NaN reaching the filter turns the game's picture black.)
bool PlainNumber(const std::string& v, bool allowPoint) {
    size_t i = 0;
    if (i < v.size() && (v[i] == '-' || v[i] == '+')) ++i;
    bool digits = false, point = false, exp = false;
    for (; i < v.size(); ++i) {
        const char c = v[i];
        if (c >= '0' && c <= '9') digits = true;
        else if (c == '.' && allowPoint && !point && !exp) point = true;
        else if ((c == 'e' || c == 'E') && allowPoint && digits && !exp) {
            exp = true;
            if (i + 1 < v.size() && (v[i + 1] == '-' || v[i + 1] == '+')) ++i;
            if (i + 1 >= v.size()) return false;
        } else return false;
    }
    return digits;
}

float ParseFloat(const std::string& v, float fallback, float lo, float hi) {
    if (!PlainNumber(v, true)) return fallback;
    const double d = std::strtod(v.c_str(), nullptr);
    if (!std::isfinite(d)) return d > 0 ? hi : d < 0 ? lo : fallback;   // 1e999: out of range, clamped
    return std::clamp((float)std::clamp(d, -1e30, 1e30), lo, hi);
}

int ParseInt(const std::string& v, int fallback, int lo, int hi) {
    if (!PlainNumber(v, false)) return fallback;
    long long n = std::strtoll(v.c_str(), nullptr, 10);
    return (int)std::clamp<long long>(n, lo, hi);
}

}  // namespace

void ApplySettingValue(Settings& s, const std::string& key, const std::string& value) {
    if (key == "enabled_at_start") s.enabledAtStart = ParseBool(value, s.enabledAtStart);
    else if (key == "crt_model") s.model = ParseInt(value, s.model, 0, kModelCount - 1);
    else if (key == "base_model") s.baseModel = ParseInt(value, s.baseModel, 0, kModelCount - 1);
    else if (key == "source_lines") {
        s.sourceLines = ParseInt(value, s.sourceLines, 120, 2160);
        s.interlaced = s.autoLines = false;   // a game's settings from before these don't take them over from the default ones; their keys come after this one
    }
    else if (key == "auto_lines") s.autoLines = ParseBool(value, s.autoLines);
    else if (key == "interlaced") s.interlaced = ParseInt(value, s.interlaced, 0, 1) != 0;
    else if (key == "source_width") s.sourceWidth = ParseInt(value, s.sourceWidth, 0, 3840);
    else if (key == "picture_shape") s.aspect = ParseInt(value, s.aspect, 0, 4);
    else if (key == "even_lines") s.evenLines = ParseBool(value, s.evenLines);
    else if (key == "decimate_x") s.decimateX = ParseBool(value, s.decimateX);
    else if (key == "line_average") s.lineAverage = ParseBool(value, s.lineAverage);
    else if (key == "scanline_strength") s.scanStrength = ParseFloat(value, s.scanStrength, 0.f, 1.f);
    else if (key == "beam_min") s.beamMin = ParseFloat(value, s.beamMin, 0.08f, 0.6f);
    else if (key == "beam_max") s.beamMax = ParseFloat(value, s.beamMax, 0.08f, 0.8f);
    else if (key == "mask") {
        // Phosphor 0.7 and older: 0 off, 1 RGB grille, 2 BGR grille, 3 magenta/green grille (3 pixels, 2 for 3)
        const int old = ParseInt(value, 1, 0, 3);
        s.mask = old == 0 ? 0 : 1;
        s.maskSize = old == 3 ? 2 : 3;
        s.maskBgr = old == 2;
    }
    else if (key == "mask_type") s.mask = ParseInt(value, s.mask, 0, 3);
    else if (key == "mask_size") {
        const int n = ParseInt(value, s.maskSize, kMaskSizes[0], 8);
        s.maskSize = ValidMaskSize(n) ? n : n - 1;   // 5 and 7: the size below
    }
    else if (key == "mask_bgr") s.maskBgr = ParseBool(value, s.maskBgr);
    else if (key == "mask_strength") s.maskStrength = ParseFloat(value, s.maskStrength, 0.f, 1.f);
    else if (key == "mask_highlights") s.maskHighlights = ParseFloat(value, s.maskHighlights, 0.f, 1.f);
    else if (key == "mask_soft") s.maskSoft = ParseBool(value, s.maskSoft);
    else if (key == "blur") s.blur = ParseFloat(value, s.blur, 0.f, 1.f);
    else if (key == "glow") s.glow = ParseFloat(value, s.glow, 0.f, 0.5f);
    else if (key == "cable") s.cable = ParseInt(value, s.cable, 0, 4);
    else if (key == "ringing") s.ringing = ParseFloat(value, s.ringing, 0.f, 1.f);
    else if (key == "gamma") s.gamma = ParseFloat(value, s.gamma, 1.8f, 2.8f);
    else if (key == "color_temperature") s.temperature = ParseFloat(value, s.temperature, 5000.f, 9300.f);
    else if (key == "saturation") s.saturation = ParseFloat(value, s.saturation, 0.f, 2.f);
    else if (key == "phosphors") s.phosphors = ParseInt(value, s.phosphors, 0, 3);
    else if (key == "brightness") s.brightness = ParseFloat(value, s.brightness, 0.5f, 2.f);
    else if (key == "black_level") s.blackLevel = ParseFloat(value, s.blackLevel, 0.f, 0.1f);
    else if (key == "video_levels") s.videoLevels = ParseInt(value, s.videoLevels, 0, 1);
    else if (key == "vertical_game") s.verticalGame = ParseBool(value, s.verticalGame);
    else if (key == "hdr_output") s.hdrOutput = ParseBool(value, s.hdrOutput);
    else if (key == "hdr_game") s.hdrGame = ParseInt(value, s.hdrGame, 0, kHdrGameCopy);
    else if (key == "hdr_white") s.hdrWhite = ParseFloat(value, s.hdrWhite, 80.f, 480.f);
    else if (key == "dither_blend") s.ditherBlend = ParseBool(value, s.ditherBlend);
    else if (key == "exp.composite") s.composite = ParseInt(value, s.composite, 0, 3);
    else if (key == "screen_curve") s.curve = ParseFloat(value, s.curve, 0.f, 1.f);
    else if (key == "curve_type") s.curveType = ParseInt(value, s.curveType, 0, 1);
    else if (key == "convergence") s.convergence = ParseFloat(value, s.convergence, 0.f, 1.f);
    else if (key == "corner_focus") s.cornerFocus = ParseFloat(value, s.cornerFocus, 0.f, 1.f);
    else if (key == "bezel") s.bezel = ParseInt(value, s.bezel, 0, 4);
    else if (key == "bezel_size") s.bezelSize = ParseFloat(value, s.bezelSize, 0.5f, 1.5f);
    else if (key == "bezel_reflection") s.bezelReflect = ParseFloat(value, s.bezelReflect, 0.f, 2.f);
    else if (key == "bezel_glow") s.bezelGlow = ParseFloat(value, s.bezelGlow, 0.f, 1.f);
    else if (key == "bezel_extended") s.bezelExtended = ParseBool(value, s.bezelExtended);
    else if (key == "bezel_color") s.bezelColor = ParseInt(value, s.bezelColor, 0, 1);
    else if (key == "bezel_fit") s.bezelFit = ParseBool(value, s.bezelFit);
    else if (key == "model_shape") s.modelShape = ParseBool(value, s.modelShape);
}

std::vector<std::pair<std::string, std::string>> SettingsValues(const Settings& s) {
    std::vector<std::pair<std::string, std::string>> out;
    auto put = [&](const char* key, const std::string& value) { out.emplace_back(key, value); };
    auto fixed = [](double v, int digits) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.*f", digits, v);
        std::string text = buf;
        std::replace(text.begin(), text.end(), ',', '.');   // a program that set its country's number format
        return text;
    };
    auto num = [&](double v) { return fixed(v, 2); };
    auto num3 = [&](double v) { return fixed(v, 3); };
    put("enabled_at_start", s.enabledAtStart ? "1" : "0");
    put("crt_model", std::to_string(s.model));
    put("base_model", std::to_string(s.baseModel));
    put("source_lines", std::to_string(s.sourceLines));
    put("auto_lines", s.autoLines ? "1" : "0");
    put("interlaced", s.interlaced ? "1" : "0");
    put("source_width", std::to_string(s.sourceWidth));
    put("picture_shape", std::to_string(s.aspect));
    put("even_lines", s.evenLines ? "1" : "0");
    put("decimate_x", s.decimateX ? "1" : "0");
    put("line_average", s.lineAverage ? "1" : "0");
    put("scanline_strength", num(s.scanStrength));
    put("beam_min", num(s.beamMin));
    put("beam_max", num(s.beamMax));
    put("mask", "");   // 0.7's key, replaced by the three below
    put("mask_type", std::to_string(s.mask));
    put("mask_size", std::to_string(s.maskSize));
    put("mask_bgr", s.maskBgr ? "1" : "0");
    put("mask_soft", s.maskSoft ? "1" : "0");
    put("mask_strength", num(s.maskStrength));
    put("mask_highlights", num(s.maskHighlights));
    put("blur", num(s.blur));
    put("glow", num(s.glow));
    put("cable", std::to_string(s.cable));
    put("ringing", num(s.ringing));
    put("gamma", num(s.gamma));
    put("color_temperature", std::to_string((int)std::lround(s.temperature)));
    put("saturation", num(s.saturation));
    put("phosphors", std::to_string(s.phosphors));
    put("brightness", num(s.brightness));
    put("black_level", num3(s.blackLevel));
    put("video_levels", std::to_string(s.videoLevels));
    put("vertical_game", s.verticalGame ? "1" : "0");
    // Always written, so a game can be set back to these when the default settings hold something else.
    put("hdr_output", s.hdrOutput ? "1" : "0");
    put("hdr_game", std::to_string(s.hdrGame));
    put("hdr_white", std::to_string((int)std::lround(s.hdrWhite)));
    put("dither_blend", s.ditherBlend ? "1" : "0");
    put("exp.composite", std::to_string(s.composite));
    put("screen_curve", num(s.curve));
    put("curve_type", std::to_string(s.curveType));
    put("convergence", num(s.convergence));
    put("corner_focus", num(s.cornerFocus));
    put("bezel", std::to_string(s.bezel));
    put("bezel_size", num(s.bezelSize));
    put("bezel_reflection", num(s.bezelReflect));
    put("bezel_glow", num(s.bezelGlow));
    put("bezel_extended", s.bezelExtended ? "1" : "0");
    put("bezel_color", std::to_string(s.bezelColor));
    put("bezel_fit", s.bezelFit ? "1" : "0");
    put("model_shape", s.modelShape ? "1" : "0");
    return out;
}

namespace {
void Apply(Settings& s, const std::string& key, const std::string& value) { ApplySettingValue(s, key, value); }
}  // namespace

#ifdef _WIN32
namespace {
std::string Utf8(const wchar_t* w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n - 1 : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
    return out;
}
}  // namespace

// The folder of the module this code is in: Phosphor.exe, or a Phosphor DLL loaded into a game. All of them sit in the
// folder the zip was unpacked to.
std::string AppFolder() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&AppFolder), &self);
    wchar_t path[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(self, path, (DWORD)(sizeof(path) / sizeof(path[0])));
    if (n == 0 || n >= sizeof(path) / sizeof(path[0])) return ".";
    std::wstring w(path, n);
    size_t slash = w.find_last_of(L"\\/");
    if (slash != std::wstring::npos) w.resize(slash);
    return Utf8(w.c_str());
}

std::string PortableDataDir() { return AppFolder() + "\\Data"; }

std::string StandardDataDir() {
    wchar_t* local = nullptr;
    std::string out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) out = Utf8(local) + "\\Phosphor";
    CoTaskMemFree(local);
    return out;
}

bool IsPortable() {
    const std::string d = PortableDataDir();
    int n = MultiByteToWideChar(CP_UTF8, 0, d.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, d.c_str(), -1, w.data(), n);
    DWORD a = GetFileAttributesW(w.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
#endif

std::string DataDir() {
    if (const char* p = std::getenv("PHOSPHOR_CONFIG")) {
        std::string s = p;
        size_t slash = s.find_last_of("/\\");
        return slash == std::string::npos ? std::string(".") : s.substr(0, slash);
    }
#ifdef _WIN32
    // Portable: a Data folder next to Phosphor's files. Standard: %LOCALAPPDATA%\Phosphor.
    return IsPortable() ? PortableDataDir() : StandardDataDir();
#else
    if (const char* x = std::getenv("XDG_CONFIG_HOME")) return std::string(x) + "/phosphor";
    if (const char* h = std::getenv("HOME")) return std::string(h) + "/.config/phosphor";
    return ".";
#endif
}

std::string SettingsPath() {
    if (const char* p = std::getenv("PHOSPHOR_CONFIG")) return p;
#ifdef _WIN32
    return DataDir() + "\\phosphor.ini";
#else
    return DataDir() + "/phosphor.ini";
#endif
}

namespace {

std::string ReadText(const std::string& path) {
#ifdef _WIN32
    std::wstring wpath;
    int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    wpath.resize(n > 0 ? n - 1 : 0);
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath.data(), n);
    std::ifstream in(wpath.c_str());
#else
    std::ifstream in(path);
#endif
    if (!in) return {};
    std::stringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

// Calls fn(key, value) for every entry of one section (lower-case name) of an ini text.
template <typename Fn>
void ForSection(const std::string& text, const std::string& wanted, Fn fn) {
    std::istringstream lines(text);
    std::string line, section;
    while (std::getline(lines, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = Lower(Trim(line.substr(1, line.size() - 2)));
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos || section != wanted) continue;
        std::string key = Lower(Trim(line.substr(0, eq)));
        std::string value = Trim(line.substr(eq + 1));
        if (key != "profiles") {   // a folder may hold ; or #
            size_t comment = value.find_first_of(";#");
            if (comment != std::string::npos) value = Trim(value.substr(0, comment));
        }
        fn(key, value);
    }
}

std::string Join(const std::string& dir, const std::string& name) {
#ifdef _WIN32
    return dir + "\\" + name;
#else
    return dir + "/" + name;
#endif
}

}  // namespace

std::string ReadIniValue(const std::string& section, const std::string& key) {
    std::string out;
    ForSection(ReadText(SettingsPath()), section, [&](const std::string& k, const std::string& v) {
        if (k == key) out = v;
    });
    return out;
}

std::string DefaultProfilesDir() {
#ifdef _WIN32
    if (std::getenv("PHOSPHOR_CONFIG")) return Join(DataDir(), "Profiles");
    if (IsPortable()) return Join(AppFolder(), "Profiles");
    wchar_t* roaming = nullptr;
    std::string out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming)))
        out = Utf8(roaming) + "\\Phosphor\\Profiles";
    CoTaskMemFree(roaming);
    return out.empty() ? Join(DataDir(), "Profiles") : out;
#else
    return Join(DataDir(), "Profiles");
#endif
}

std::string ProfilesDir() {
    std::string custom = ReadIniValue("paths", "profiles");
    return custom.empty() ? DefaultProfilesDir() : custom;
}

std::string WithoutRemoteProfiles(const std::string& text, std::string& dropped) {
    // Reads the lines as ForSection does, so every line ProfilesDir() could use is seen.
    dropped.clear();
    std::istringstream lines(text);
    std::string raw, section, out;
    while (std::getline(lines, raw)) {
        const std::string line = Trim(raw);
        const size_t eq = line.find('=');
        if (line.size() > 1 && line.front() == '[' && line.back() == ']') {
            section = Lower(Trim(line.substr(1, line.size() - 2)));
        } else if (section == "paths" && eq != std::string::npos && Lower(Trim(line.substr(0, eq))) == "profiles") {
            const std::string dir = Trim(line.substr(eq + 1));
            const bool onDrive = dir.size() > 2 && std::isalpha((unsigned char)dir[0]) && dir[1] == ':' &&
                                 (dir[2] == '\\' || dir[2] == '/');
            if (!dir.empty() && !onDrive) {
                dropped = dir;
                continue;
            }
        }
        out += raw;
        if (!lines.eof()) out += '\n';
    }
    return out;
}

std::string ProfilePath(const std::string& exeName) { return Join(ProfilesDir(), Lower(exeName) + ".ini"); }

Settings VideoFactorySettings() {
    Settings s;
    ApplyModel(s, kModelTrinitron);   // a Sony TV: what most people watched TV and tapes on
    s.sourceLines = 480;              // NTSC TV, DVD
    s.aspect = 3;                     // Auto: finds the black bars around the video
    s.lineAverage = true;             // video is far sharper than its line count: average each line
    return s;
}

std::string VideoPlayersPath() {
#ifdef _WIN32
    return DataDir() + "\\players.txt";
#else
    return DataDir() + "/players.txt";
#endif
}

namespace {
// True when a list in the app's format (FILETIME <tab> exe path or exe name <tab> name) has this exe file name.
bool ListHasExe(const std::string& listPath, const std::string& exeName) {
    const std::string want = Lower(exeName);
    if (want.empty()) return false;
    std::istringstream in(ReadText(listPath));
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        size_t a = line.find('\t');
        if (a == std::string::npos) continue;
        std::string path = line.substr(a + 1);
        size_t b = path.find('\t');
        if (b != std::string::npos) path = path.substr(0, b);
        size_t slash = path.find_last_of("\\/");
        if (Lower(slash == std::string::npos ? path : path.substr(slash + 1)) == want) return true;
    }
    return false;
}
}  // namespace

bool IsVideoPlayer(const std::string& exeName) {
    // The screen-copy filter (0.22) draws the video look too.
    return Lower(exeName) == kScreenExe || ListHasExe(VideoPlayersPath(), exeName);
}

std::string ScreenAppsPath() {
#ifdef _WIN32
    return DataDir() + "\\screen_apps.txt";
#else
    return DataDir() + "/screen_apps.txt";
#endif
}

bool IsScreenApp(const std::string& exeName) { return ListHasExe(ScreenAppsPath(), exeName); }

bool ScreenFilterActive() {
    bool videos = false, screen = false;
    ForSection(ReadText(SettingsPath()), "app", [&](const std::string& k, const std::string& v) {
        if (k == "videos") videos = v == "1";
        if (k == "exp.screen_filter") screen = v == "1";
    });
    return videos && screen;
}

bool VideoPlayersActive() {
    bool videos = false, players = true;
    ForSection(ReadText(SettingsPath()), "app", [&](const std::string& k, const std::string& v) {
        if (k == "videos") videos = v == "1";
        if (k == "video_players") players = v != "0";
    });
    return videos && players;
}

Settings LoadVideoSettings() {
    Settings s = VideoFactorySettings();
    ForSection(ReadText(SettingsPath()), "video", [&](const std::string& k, const std::string& v) { Apply(s, k, v); });
    if (s.beamMax < s.beamMin) s.beamMax = s.beamMin;
    return s;
}

Settings LoadSavedShared(bool video) {
    Settings s = video ? LoadVideoSettings() : LoadSettings("");
    ForSection(ReadText(SettingsPath()), video ? "video saved" : "default saved", [&](const std::string& k, const std::string& v) { Apply(s, k, v); });
    return s;
}

Settings LoadSettings(const std::string& exeName) {
    // Video players on the Videos tab share one look, [video], kept apart from the games' [default].
    if (IsVideoPlayer(exeName)) {
        Settings v = LoadVideoSettings();
        if (Lower(exeName) == kScreenExe ? !ScreenFilterActive() : !VideoPlayersActive()) v.enabledAtStart = false;
        return v;
    }
    Settings s;
    const std::string text = ReadText(SettingsPath());
    auto apply = [&](const std::string& k, const std::string& v) { Apply(s, k, v); };
    ForSection(text, "default", apply);
    const std::string game = Lower(exeName);
    if (!game.empty()) {
        const std::string profile = ReadText(ProfilePath(game));
        // 0.38: a console in a multi-system emulator ("retroarch.exe@nes", suggest.h) without its own look uses the
        // emulator's.
        const size_t at = game.find_last_of('@');
        const bool console = at != std::string::npos && at > 0 && at + 1 < game.size() &&
                             game.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_", at + 1) == std::string::npos;
        // 0.58: no [profile] means the default settings; the Filter switch is the game's own either way (profiles.h).
        bool own = false;
        ForSection(profile, "profile", [&](const std::string& k, const std::string& v) { own = true; Apply(s, k, v); });
        if (!own && console) s = LoadSettings(game.substr(0, at));
        else if (profile.empty()) ForSection(text, game, apply);   // Phosphor 0.6 and older kept games in phosphor.ini
        ForSection(profile, "game", [&](const std::string& k, const std::string& v) { if (k == "enabled_at_start") Apply(s, k, v); });
    }
    if (s.beamMax < s.beamMin) s.beamMax = s.beamMin;
    return s;
}

namespace {
struct KeyName { unsigned vk; const char* name; };
const KeyName kKeyNames[] = {
    {0x08, "Backspace"}, {0x09, "Tab"}, {0x0D, "Enter"}, {0x13, "Pause"}, {0x14, "CapsLock"}, {0x20, "Space"},
    {0x21, "PageUp"}, {0x22, "PageDown"}, {0x23, "End"}, {0x24, "Home"}, {0x25, "Left"}, {0x26, "Up"},
    {0x27, "Right"}, {0x28, "Down"}, {0x2C, "PrintScreen"}, {0x2D, "Insert"}, {0x2E, "Delete"},
    {0x6A, "Num*"}, {0x6B, "Num+"}, {0x6D, "Num-"}, {0x6E, "Num."}, {0x6F, "Num/"}, {0x91, "ScrollLock"},
    {0xBA, ";"}, {0xBB, "="}, {0xBC, ","}, {0xBD, "-"}, {0xBE, "."}, {0xBF, "/"}, {0xC0, "`"},
    {0xDB, "["}, {0xDC, "\\"}, {0xDD, "]"}, {0xDE, "'"},
};
}  // namespace

std::string HotkeyName(unsigned code) {
    const unsigned vk = code & 0xFFFF, mods = code >> 16;
    if (!vk) return {};
    std::string out;
    if (mods & kModCtrl) out += "Ctrl+";
    if (mods & kModAlt) out += "Alt+";
    if (mods & kModShift) out += "Shift+";
    if (vk >= 0x70 && vk <= 0x87) return out + "F" + std::to_string(vk - 0x6F);
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return out + (char)vk;
    if (vk >= 0x60 && vk <= 0x69) return out + "Num" + std::to_string(vk - 0x60);
    for (const auto& k : kKeyNames)
        if (k.vk == vk) return out + k.name;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "Key%u", vk);
    return out + buf;
}

unsigned ParseHotkey(const std::string& text) {
    unsigned mods = 0, vk = 0;
    std::string rest = Trim(text);
    for (;;) {
        // A trailing "+" key ("Ctrl++") is the plus key, not a separator.
        size_t plus = rest.find('+', 1);
        if (plus == std::string::npos) break;
        const std::string part = Lower(Trim(rest.substr(0, plus)));
        if (part == "ctrl" || part == "control") mods |= kModCtrl;
        else if (part == "alt") mods |= kModAlt;
        else if (part == "shift") mods |= kModShift;
        else break;
        rest = Trim(rest.substr(plus + 1));
    }
    const std::string key = Lower(rest);
    if (key.empty()) return 0;
    if (key.size() == 1 && ((key[0] >= '0' && key[0] <= '9') || (key[0] >= 'a' && key[0] <= 'z')))
        vk = (unsigned)std::toupper((unsigned char)key[0]);
    else if (key.size() >= 2 && key[0] == 'f' && std::isdigit((unsigned char)key[1])) {
        int n = std::atoi(key.c_str() + 1);
        if (n >= 1 && n <= 24) vk = 0x6F + (unsigned)n;
    } else if (key.size() == 4 && key.rfind("num", 0) == 0 && std::isdigit((unsigned char)key[3])) {
        vk = 0x60 + (unsigned)(key[3] - '0');
    } else if (key.rfind("key", 0) == 0 && key.size() > 3) {
        vk = (unsigned)std::atoi(key.c_str() + 3);
    } else {
        for (const auto& k : kKeyNames)
            if (Lower(k.name) == key) vk = k.vk;
    }
    if (!vk || vk > 0xFE) return 0;
    return vk | (mods << 16);
}

namespace {
struct HotkeyKey { const char* key; unsigned Hotkeys::*code; };
const HotkeyKey kHotkeyKeys[] = {{"toggle", &Hotkeys::toggle}, {"mask", &Hotkeys::mask}, {"reload", &Hotkeys::reload},
                                 {"preset_prev", &Hotkeys::presetPrev}, {"preset_next", &Hotkeys::presetNext},
                                 {"compare", &Hotkeys::compare}, {"settings", &Hotkeys::settings},
                                 {"more_lines", &Hotkeys::moreLines}, {"fewer_lines", &Hotkeys::fewerLines},
                                 {"overlay", &Hotkeys::overlay}, {"next_profile", &Hotkeys::nextProfile}};
}  // namespace

std::vector<std::pair<std::string, std::string>> HotkeyValues(const Hotkeys& h) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& k : kHotkeyKeys) out.push_back({k.key, h.*k.code ? HotkeyName(h.*k.code) : "none"});
    return out;
}

Hotkeys LoadHotkeys() {
    Hotkeys h;
    unsigned saved = 0;   // one bit for each shortcut the file has
    ForSection(ReadText(SettingsPath()), "hotkeys", [&](const std::string& k, const std::string& v) {
        const unsigned code = ParseHotkey(v);
        if (!code && Lower(Trim(v)) != "none") return;
        for (size_t i = 0; i < std::size(kHotkeyKeys); ++i)
            if (k == kHotkeyKeys[i].key) h.*kHotkeyKeys[i].code = code, saved |= 1u << i;
    });
    for (size_t i = 0; i < std::size(kHotkeyKeys); ++i) {
        if (saved >> i & 1u) continue;
        for (size_t o = 0; o < std::size(kHotkeyKeys); ++o)
            if (o != i && (saved >> o & 1u) && h.*kHotkeyKeys[o].code == h.*kHotkeyKeys[i].code) h.*kHotkeyKeys[i].code = 0;
    }
    return h;
}

const char* DefaultSettingsText() {
    return
        "; Phosphor settings. Changes apply in game with Ctrl+F9 (reload).\n"
        "; [default] applies to every game. A game's own settings are in the Profiles folder, <exe name>.ini.\n"
        "\n"
        "; The values below are the Sony PVM model (crt_model = 1).\n[default]\n"
        "enabled_at_start = 1      ; filter on when the game starts (Ctrl+F10 toggles)\n"
        "source_lines = 480        ; the game's original line count: 224/240 for 8/16-bit, 480 for Xbox/PS2/Dreamcast\n"
        "auto_lines = 0            ; 1 = follow the game when its line count changes (Experimental build), from source_lines on\n"
        "interlaced = 0            ; 1 = 480i, every other line each frame (Experimental build, 400 lines or more)\n"
        "source_width = 0          ; original width in pixels, 0 = follow the picture's shape\n"
        "picture_shape = 0         ; 0 = fills the frame, 1 = 4:3 in the middle (side bars), 2 = 16:9, 3 = auto (finds black bars), 4 = auto, stretched to 4:3\n"
        "even_lines = 0            ; 1 = every line the same height (the picture may shrink a little)\n"
        "decimate_x = 0            ; 1 = snap to the original pixel grid horizontally (pixel art)\n"
        "line_average = 1          ; 1 = average the rows inside each line (3D games rendered at high resolution)\n"
        "crt_model = 1             ; preset the values came from: 0 custom, 1 PVM, 2 BVM, 3 Trinitron, 4 home TV, 5 arcade\n"
        "scanline_strength = 1.0   ; 0..1\n"
        "beam_min = 0.12           ; beam width on dark content, in line heights\n"
        "beam_max = 0.32           ; beam width on bright content\n"
        "mask_type = 1             ; 0 off, 1 aperture grille, 2 slot mask, 3 shadow (dot) mask (Ctrl+F11 cycles)\n"
        "mask_size = 3             ; screen pixels per color group: 2, 3, 4, 6 or 8\n"
        "mask_bgr = 0              ; 1 = blue-green-red order\n"
        "mask_strength = 0.45      ; 0..1\n"
        "mask_highlights = 0.5     ; 0 = the mask fades in bright areas, 1 = full mask there too\n"
        "mask_soft = 0             ; 1 = grille: bright light spreads softly from each stripe (0 = evenly)\n"
        "blur = 0.05               ; amplifier blur 0..1, softens dithering\n"
        "glow = 0.05               ; 0..0.5, light spreading around bright areas\n"
        "cable = 0                 ; 0 RGB, 1 component, 2 S-Video, 3 composite, 4 RF\n"
        "ringing = 0.0             ; 0..1, light and dark halos at edges, like analog video\n"
        "gamma = 2.4               ; tube gamma, 2.2 keeps the game's contrast, 2.4-2.5 is a typical CRT\n"
        "color_temperature = 6500  ; white point in kelvin, 5000..9300 (9300 = Japanese TVs)\n"
        "saturation = 1.0          ; 0..2\n"
        "phosphors = 1             ; 0 modern (sRGB), 1 SMPTE-C (US TVs), 2 EBU (European TVs), 3 NTSC-J (Japanese TVs)\n"
        "brightness = 1.15         ; overall gain\n"
        "black_level = 0.0         ; 0..0.1, lifts black like a tube's brightness knob (0 = true black)\n"
        "dither_blend = 0          ; 1 = checkerboards and dotted columns blend into the color they stood for\n"
        "video_levels = 0          ; 0 full range (PC), 1 limited range 16-235 (stretched to full)\n"
        "vertical_game = 0         ; 1 = vertical arcade game shown upright (TATE): lines run up and down\n"
        "; Tube and bezel: all off unless you switch them on.\n"
        "screen_curve = 0.0        ; 0..1, curved glass with rounded corners (0 = flat)\n"
        "curve_type = 0            ; 0 spherical (most TVs), 1 cylindrical (Trinitron: flat top to bottom)\n"
        "convergence = 0.0         ; 0..1, red and blue drift apart toward the corners\n"
        "corner_focus = 0.0        ; 0..1, the picture softens toward the corners\n"
        "bezel = 0                 ; 0 off, 1 home TV, 2 PVM, 3 slim, 4 rounded\n"
        "bezel_size = 1.0          ; 0.5..1.5, width of the bezel\n"
        "bezel_reflection = 1.0    ; 0..2, the picture reflected on the bezel\n"
        "bezel_glow = 0.3          ; 0..1, the picture's edge lighting the border inside the bezel\n"
        "bezel_extended = 0        ; 1 = the bezel reaches the screen's edges (fills the side bars)\n"
        "bezel_color = 0           ; 0 black, 1 dark gray\n"
        "bezel_fit = 0             ; 1 = the picture shrinks so the whole bezel shows\n"
        "model_shape = 0           ; 1 = choosing a CRT model also sets its curve, misconvergence and bezel\n"
        "\n"
        "[hotkeys]\n"
        "toggle = Ctrl+F10\n"
        "mask = Ctrl+F11\n"
        "reload = Ctrl+F9\n"
        "preset_prev = Ctrl+F7     ; previous and next preset (Phosphor must be open)\n"
        "preset_next = Ctrl+F8\n"
        "more_lines = Ctrl+=       ; the resolution, line by line; hold to go faster (Phosphor must be open)\n"
        "fewer_lines = Ctrl+-\n"
        "next_profile = Ctrl+F3    ; the game's next saved profile (Phosphor must be open)\n"
        "overlay = Ctrl+F12        ; Filter Overlay, a small panel over the game (Phosphor must be open)\n"
        "compare = Ctrl+F6         ; hold to see the game without the filter\n"
        "settings = Ctrl+F5        ; opens Phosphor over the game (Phosphor must be running). none = no shortcut\n";
}


const wchar_t* ModelName(int model) {
    switch (model) {
        case kModelPvm: return L"Sony PVM";
        case kModelBvm: return L"Sony BVM";
        case kModelTrinitron: return L"Trinitron TV";
        case kModelConsumer: return L"Home TV";
        case kModelArcade: return L"Arcade";
        case kModelPc: return L"PC monitor";
        default: return L"Manual";
    }
}

const wchar_t* ModelDescription(int model) {
    switch (model) {
        case kModelPvm: return L"Studio monitor: sharp thin lines, fine aperture grille, RGB.";
        case kModelBvm: return L"Broadcast monitor: the sharpest lines and finest grille, RGB.";
        case kModelTrinitron: return L"Sony home TV: coarser grille, S-Video, slightly cool white.";
        case kModelConsumer: return L"Ordinary home TV: shadow mask, composite cable, soft lines and glow.";
        case kModelArcade: return L"Arcade cabinet monitor: coarse slot mask, RGB, strong glow and color.";
        case kModelPc: return L"Computer monitor: fine dot mask, faint lines, sharp color, cool white.";
        default: return L"Your own values: change any mask, signal or color setting.";
    }
}

Settings FactorySettings() {
    Settings s;
    ApplyModel(s, kModelPvm);
    return s;
}

bool ValidMaskSize(int size) { return std::find(std::begin(kMaskSizes), std::end(kMaskSizes), size) != std::end(kMaskSizes); }

int FitMask(int size, int screenHeight) {
    if (screenHeight <= 0) return size;
    const double want = (double)size * screenHeight / kMaskScreenHeight;
    return *std::min_element(std::begin(kMaskSizes), std::end(kMaskSizes),
                             [&](int a, int b) { return std::abs(a - want) < std::abs(b - want); });
}

double CableWidth(const Settings& s, double width, double lines) {
    return s.sourceWidth > 0 ? width : std::min(width, std::max(16.0, std::round(lines * 16.0 / 9.0)));
}

// Values follow the tubes they are named after, for a 4K screen: mask pitch in screen pixels from the tube's TVL,
// beam widths from how sharp its lines look, the cable it was usually fed with.
void ApplyModel(Settings& s, int model) {
    struct M {
        int mask, size; float strength, highlights, beamMin, beamMax, blur, glow; int cable; float ringing, gamma;
        float temperature; float saturation; int phosphors; float brightness;
    };
    static const M models[kModelCount] = {
        {},
        // PVM: ~600 TVL aperture grille, sharp thin lines, RGB
        {1, 3, 0.45f, 0.5f, 0.12f, 0.32f, 0.05f, 0.05f, 0, 0.00f, 2.4f, 6500, 1.00f, 1, 1.15f},
        // BVM: ~900 TVL, the finest grille and the thinnest lines, RGB
        {1, 2, 0.50f, 0.5f, 0.10f, 0.28f, 0.00f, 0.03f, 0, 0.00f, 2.4f, 6500, 1.00f, 1, 1.20f},
        // Trinitron TV: coarser grille, S-Video, a little ringing, slightly cool white
        {1, 4, 0.40f, 0.4f, 0.16f, 0.42f, 0.15f, 0.12f, 2, 0.15f, 2.4f, 8000, 1.05f, 1, 1.15f},
        // Home TV: shadow mask ~300 TVL, composite, soft wide lines, glow
        {3, 6, 0.35f, 0.3f, 0.20f, 0.50f, 0.25f, 0.18f, 3, 0.30f, 2.4f, 6500, 1.00f, 1, 1.20f},
        // Arcade monitor: coarse slot mask, RGB, strong glow and saturated color
        {2, 6, 0.40f, 0.4f, 0.18f, 0.48f, 0.10f, 0.20f, 0, 0.05f, 2.5f, 6500, 1.10f, 1, 1.20f},
        // PC monitor (VGA era, 0.23): fine 0.28 mm dot mask, a beam close to the line pitch at 31 kHz (faint lines),
        // RGB, little glow, the cool 9300 K white most computer monitors shipped with, sRGB-like phosphors
        {3, 3, 0.40f, 0.5f, 0.28f, 0.45f, 0.00f, 0.04f, 0, 0.00f, 2.4f, 9300, 1.00f, 0, 1.15f},
    };
    if (model <= kModelCustom || model >= kModelCount) { s.model = kModelCustom; return; }
    const M& m = models[model];
    s.model = model;
    s.baseModel = model;
    s.mask = m.mask; s.maskSize = m.size; s.maskBgr = false; s.maskSoft = false; s.maskStrength = m.strength; s.maskHighlights = m.highlights;
    s.scanStrength = 1.0f; s.beamMin = m.beamMin; s.beamMax = m.beamMax; s.blur = m.blur; s.glow = m.glow;
    s.cable = m.cable; s.ringing = m.ringing; s.gamma = m.gamma; s.temperature = m.temperature;
    s.saturation = m.saturation; s.phosphors = m.phosphors; s.brightness = m.brightness;
    if (s.modelShape) ApplyModelShape(s, model);
}

// Each tube's shape, the way it was built: Sony's Trinitron tubes (PVM, BVM, Trinitron TV) are cylinders, flat top to
// bottom, with good convergence on the studio monitors; ordinary TVs and arcade monitors are spherical.
void ApplyModelShape(Settings& s, int model) {
    struct Shape { float curve; int type; float convergence; int bezel; };
    static const Shape shapes[kModelCount] = {
        {0.00f, 0, 0.00f, 0},   // Custom: flat, no bezel
        {0.20f, 1, 0.10f, 2},   // PVM
        {0.15f, 1, 0.05f, 2},   // BVM
        {0.30f, 1, 0.25f, 1},   // Trinitron TV
        {0.40f, 0, 0.40f, 4},   // Home TV
        {0.30f, 0, 0.30f, 3},   // Arcade
        {0.20f, 0, 0.15f, 3},   // PC monitor: spherical, well converged, slim frame
    };
    const Shape& m = shapes[(model > kModelCustom && model < kModelCount) ? model : kModelCustom];
    s.curve = m.curve; s.curveType = m.type; s.convergence = m.convergence; s.bezel = m.bezel;
    s.cornerFocus = 0.0f;
}

void CopyPageValues(int page, const Settings& f, Settings& t) {
    switch (page) {
    case kPagePicture:
        t.sourceLines = f.sourceLines; t.autoLines = f.autoLines; t.interlaced = f.interlaced; t.sourceWidth = f.sourceWidth; t.decimateX = f.decimateX; t.lineAverage = f.lineAverage;
        t.aspect = f.aspect; t.evenLines = f.evenLines; t.scanStrength = f.scanStrength; t.beamMin = f.beamMin; t.beamMax = f.beamMax; t.hdrOutput = f.hdrOutput;
        t.hdrGame = f.hdrGame;
        break;
    case kPageScreen:
        t.mask = f.mask; t.maskSize = f.maskSize; t.maskBgr = f.maskBgr; t.maskStrength = f.maskStrength;
        t.maskHighlights = f.maskHighlights; t.maskSoft = f.maskSoft; t.verticalGame = f.verticalGame;
        break;
    case kPageSignal:
        t.cable = f.cable; t.ringing = f.ringing; t.blur = f.blur; t.glow = f.glow; t.ditherBlend = f.ditherBlend;
        t.composite = f.composite;
        break;
    case kPageColor:
        t.gamma = f.gamma; t.temperature = f.temperature; t.saturation = f.saturation; t.phosphors = f.phosphors;
        t.brightness = f.brightness; t.hdrWhite = f.hdrWhite;
        break;
    case kPageTube:
        t.curve = f.curve; t.curveType = f.curveType; t.convergence = f.convergence; t.cornerFocus = f.cornerFocus; t.blackLevel = f.blackLevel;
        t.videoLevels = f.videoLevels;
        break;
    case kPageBezel:
        t.bezel = f.bezel; t.bezelColor = f.bezelColor; t.bezelFit = f.bezelFit; t.bezelExtended = f.bezelExtended;
        t.bezelSize = f.bezelSize; t.bezelReflect = f.bezelReflect; t.bezelGlow = f.bezelGlow;
        break;
    default: break;
    }
}

int ShapeModel(const Settings& s) {
    if (s.model > kModelCustom && s.model < kModelCount) return s.model;
    if (s.baseModel > kModelCustom && s.baseModel < kModelCount) return s.baseModel;
    return kModelPvm;
}

const ResolutionChoice* ResolutionChoices(bool video, int* count) {
    static const ResolutionChoice games[] = {
        {144, 0, L"144p", L"Game Boy, Game Boy Color", false},
        {224, 0, L"224p", L"SNES, Mega Drive, arcade", false},
        {240, 0, L"240p", L"NES, PS1, N64, Saturn", false},
        {480, 0, L"480p", L"PS2, GameCube, Dreamcast, Xbox", false},
#ifdef PHOSPHOR_EXPERIMENTAL
        {480, 0, L"480i", L"The same on an older TV: it shimmers", false, true},
#endif
        {720, 0, L"720p", L"HD-era games", false},
        // The console's exact width (0.53): dither blending needs its dots, and a 4:3 picture has 299 at 224p.
        {224, 256, L"SNES 256 \u00d7 224", L"Exact dots, for dither blending", false},
        {224, 320, L"Mega Drive 320 \u00d7 224", L"Exact dots, for dither blending", false},
        {240, 256, L"NES 256 \u00d7 240", L"Exact dots, for dither blending", false},
        {400, 320, L"VGA 320 \u00d7 200", L"Most DOS games", true},
        {350, 640, L"EGA 640 \u00d7 350", L"Older DOS games", true},
        {400, 640, L"PC-98 640 \u00d7 400", L"Also DOS high-res and text modes", true},
        {200, 640, L"PC-88 640 \u00d7 200", L"Japanese 8-bit computers", true},
    };
    static const ResolutionChoice videos[] = {   // 240/480 for NTSC (US, Japan), 288/576 for PAL (Europe)
        {240, 0, L"240p", L"US and Japanese TVs (NTSC)", false},
        {288, 0, L"288p", L"European TVs (PAL)", false},
        {480, 0, L"480p", L"US and Japanese TVs (NTSC), most videos", false},
        {576, 0, L"576p", L"European TVs (PAL)", false},
    };
    *count = video ? (int)std::size(videos) : (int)std::size(games);
    return video ? videos : games;
}

bool FollowsLines(const Settings& s, bool video) { return kExperimentalBuild && !video && s.autoLines; }

int ResolutionIndex(const Settings& s, bool video) {
    if (FollowsLines(s, video)) return kResolutionAuto;
    int n = 0;
    const ResolutionChoice* c = ResolutionChoices(video, &n);
    for (int i = 0; i < n; ++i)
        if (c[i].lines == s.sourceLines && c[i].width == s.sourceWidth && c[i].interlaced == (kExperimentalBuild && !video && s.interlaced)) return i;
    return -1;
}

std::wstring ResolutionText(const Settings& s, bool video) {
    if (FollowsLines(s, video)) return L"Auto (" + std::to_wstring(s.sourceLines) + L"p)";
    int n = 0;
    const ResolutionChoice* c = ResolutionChoices(video, &n);
    const int i = ResolutionIndex(s, video);
    if (i >= 0) return c[i].label;
    const std::wstring lines = std::to_wstring(s.sourceLines);
    return s.sourceWidth > 0 ? std::to_wstring(s.sourceWidth) + L" \u00d7 " + lines : lines + L"p";
}

void ApplyResolution(Settings& s, bool video, int index) {
    int n = 0;
    const ResolutionChoice* c = ResolutionChoices(video, &n);
    if (index == kResolutionAuto) {   // from the lines set now on
        s.autoLines = true;
        s.interlaced = false;
    }
    if (index < 0 || index >= n) return;
    s.sourceLines = c[index].lines;
    s.sourceWidth = c[index].width;
    s.interlaced = c[index].interlaced;
    s.autoLines = false;
}

bool ApplyCustomResolution(Settings& s, const std::string& lines, const std::string& width) {
    // The number in t, 0 for none, -1 for anything else.
    const auto number = [](std::string t) {
        t.erase(std::remove(t.begin(), t.end(), ' '), t.end());
        if (t.empty()) return 0;
        return t.size() <= 4 && t.find_first_not_of("0123456789") == std::string::npos ? std::stoi(t) : -1;
    };
    const int h = number(lines), w = number(width);
    if (h < kCustomLinesMin || h > kCustomLinesMax || (w != 0 && (w < kCustomWidthMin || w > kCustomWidthMax))) return false;
    s.sourceLines = h;
    s.sourceWidth = w;
    s.interlaced = s.autoLines = false;
    return true;
}

void StepLines(Settings& s, int steps) {
    // A height outside the limits (typed into phosphor.ini) stays when the step leads further out.
    s.sourceLines = std::clamp(s.sourceLines + steps, std::min(kCustomLinesMin, s.sourceLines), std::max(kCustomLinesMax, s.sourceLines));
    s.interlaced = s.autoLines = false;
}

const wchar_t* BezelName(int bezel) {
    switch (bezel) {
        case 1: return L"Home TV";
        case 2: return L"PVM";
        case 3: return L"Slim";
        case 4: return L"Rounded";
        default: return L"Off";
    }
}

}  // namespace phosphor
