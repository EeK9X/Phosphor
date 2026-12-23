#include "game_info.h"

#include <dirent.h>
#include <limits.h>
#include <unistd.h>

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>

#include "../app/anticheat.h"

namespace phosphor::linux_game {
namespace {

// Steam numbers of games with Valve Anti-Cheat that run on Linux: they leave no files, and their Linux programs have
// names of their own (hl2_linux). The same list as Flatline's (Steam store, December 2026).
const char* const kValveAntiCheatApps[] = {
    "10", "20", "30", "40", "50", "60", "70", "80", "240", "300", "320", "360", "440", "500", "550", "570", "730",
    "4000", "17500", "17520", "222880", "224260", "1422450"};

std::string Lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool IsWindowsExe(const std::string& path) {
    return path.size() > 4 && Lower(path.substr(path.size() - 4)) == ".exe";
}

// The names looked for are plain ASCII, so other bytes only have to stay different from them.
std::wstring Widen(const std::string& s) {
    std::wstring out;
    for (unsigned char c : s) out += (wchar_t)c;
    return out;
}

// The files mapped into this process. Each has several lines in a row.
std::vector<std::string> MappedFiles() {
    std::vector<std::string> out;
    std::ifstream maps("/proc/self/maps");
    for (std::string line; std::getline(maps, line);) {
        const size_t slash = line.find('/');
        if (slash == std::string::npos) continue;
        std::string file = line.substr(slash);
        if (out.empty() || out.back() != file) out.push_back(std::move(file));
    }
    return out;
}

}  // namespace

std::string ProcExe() {
    char buf[PATH_MAX] = {};
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    return n > 0 ? std::string(buf, (size_t)n) : std::string();
}

std::string FileName(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string PickGamePath(const std::string& procExe, const std::string& argv0, const std::vector<std::string>& mapped) {
    // wine, wine64, wine-preloader, wine64-preloader, also under another build's name (wine-staging)
    if (FileName(procExe).rfind("wine", 0) != 0) return procExe;
    std::string first;
    for (const std::string& file : mapped) {
        if (!IsWindowsExe(file)) continue;
        if (Lower(FileName(file)) == Lower(FileName(argv0))) return file;
        if (first.empty()) first = file;
    }
    return first;   // started under another name than its file's
}

std::string GameArgument(const std::vector<std::string>& args) {
    std::string file;
    for (auto it = args.rbegin(); it != args.rend(); ++it) {
        if (it->empty() || (*it)[0] != '/' || access(it->c_str(), F_OK) != 0) continue;
        if (IsWindowsExe(*it)) return *it;
        if (file.empty()) file = *it;
    }
    return file;
}

std::string GamePath() {
    std::string argv0;
    std::ifstream in("/proc/self/cmdline", std::ios::binary);
    std::getline(in, argv0, '\0');
    return PickGamePath(ProcExe(), argv0, MappedFiles());
}

bool IsHelper(const std::string& fileName) {
    return fileName == "gamescope" || fileName == "gamescope-wl" || fileName == "steamwebhelper";
}

std::string AntiCheatOf(const std::string& gamePath, const std::string& steamAppId, const std::vector<std::string>& modules) {
    for (const char* id : kValveAntiCheatApps)
        if (steamAppId == id) return "Valve Anti-Cheat";
    std::vector<std::wstring> loaded, nearby;
    for (const std::string& m : modules) loaded.push_back(Widen(FileName(m)));
    char real[PATH_MAX];
    std::string dir = realpath(gamePath.c_str(), real) ? real : gamePath;   // links would hide the folders above
    for (int level = 0; level < 4; ++level) {
        const size_t slash = dir.find_last_of('/');
        if (slash == std::string::npos || slash == 0) break;
        dir.resize(slash);
        if (FileName(dir) == "common") break;   // Steam's folder of every game: the others say nothing about this one
        if (DIR* d = opendir(dir.c_str())) {
            int count = 0;
            while (const dirent* e = readdir(d)) {
                if (++count > 4000) break;
                nearby.push_back(Widen(e->d_name));
            }
            closedir(d);
        }
    }
    // The list has Windows names; the Linux program usually has the same one without .exe ("cs2").
    std::string name = FileName(gamePath);
    if (!IsWindowsExe(name)) name += ".exe";
    std::string out;
    for (wchar_t c : DetectAntiCheat(Widen(name), loaded, nearby)) out += (char)c;   // ASCII names
    return out;
}

std::string AntiCheatHere() {
    const std::string game = GamePath();
    if (game.empty()) return "a file Phosphor can't check for anti-cheat";
    const char* id = std::getenv("SteamAppId");
    return AntiCheatOf(game, id ? id : "", MappedFiles());
}

}  // namespace phosphor::linux_game
