#include "store.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>

#include "../common/preset.h"
#include "game_info.h"

namespace phosphor::linux_store {
namespace {

std::string Lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string Trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

std::string Read(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

bool Replace(const std::string& path, const std::string& text) {
    const std::string temp = path + ".tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    if (out && std::rename(temp.c_str(), path.c_str()) == 0) return true;
    unlink(temp.c_str());
    return false;
}

std::string ListPath() { return DataDir() + "/games.txt"; }

}  // namespace

bool WriteIni(const std::string& path, const std::string& section, const std::vector<std::pair<std::string, std::string>>& values) {
    std::vector<std::string> lines;
    std::istringstream in(Read(path));
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    auto isHeader = [](const std::string& line) { return line.size() > 1 && line.front() == '[' && line.back() == ']'; };
    size_t begin = 0;
    while (begin < lines.size() && Lower(Trim(lines[begin])) != "[" + Lower(section) + "]") ++begin;
    if (begin == lines.size()) lines.push_back("[" + section + "]");
    for (const auto& [key, value] : values) {
        size_t end = begin + 1, at = 0;
        for (; end < lines.size() && !isHeader(Trim(lines[end])); ++end) {
            const std::string line = Trim(lines[end]);
            const size_t eq = line.find('=');
            if (eq != std::string::npos && line[0] != ';' && line[0] != '#' && Lower(Trim(line.substr(0, eq))) == key) at = end;
        }
        if (at && value.empty()) {
            lines.erase(lines.begin() + at);
        } else if (at) {
            lines[at] = key + "=" + value;
        } else if (!value.empty()) {
            while (end > begin + 1 && Trim(lines[end - 1]).empty()) --end;   // before the empty lines above the next section
            lines.insert(lines.begin() + end, key + "=" + value);
        }
    }
    std::string text;
    for (const std::string& line : lines) text += line + "\n";
    return Replace(path, text);
}

bool SetAppValue(const std::string& section, const std::string& key, const std::string& value) {
    return WriteIni(SettingsPath(), section, {{key, value}});
}

bool SaveDefaults(const Settings& s) { return WriteIni(SettingsPath(), "default", SettingsValues(s)); }

bool SaveProfile(const std::string& exe, const Settings& s) {
    mkdir(ProfilesDir().c_str(), 0755);
    const std::string path = ProfilePath(exe);
    if (!HasProfile(exe) && !Replace(path, "; Phosphor profile for " + Lower(exe) + ". Missing values come from [default] in phosphor.ini.\n"))
        return false;
    return WriteIni(path, "profile", SettingsValues(s));
}

bool HasProfile(const std::string& exe) { return access(ProfilePath(exe).c_str(), F_OK) == 0; }
void DeleteProfile(const std::string& exe) { unlink(ProfilePath(exe).c_str()); }

std::vector<ListedGame> LoadGames() {
    std::vector<ListedGame> out;
    std::istringstream in(Read(ListPath()));
    for (std::string line; std::getline(in, line);) {
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1);
        if (line.empty() || line[0] == '#' || b == std::string::npos) continue;
        ListedGame g{linux_game::FileName(line.substr(0, a)), line.substr(a + 1, b - a - 1), line.substr(b + 1) == "windows"};
        const bool known = std::any_of(out.begin(), out.end(), [&](const ListedGame& o) { return Lower(o.exe) == Lower(g.exe); });
        if (!g.exe.empty() && !known) out.push_back(std::move(g));
    }
    return out;
}

bool SaveGames(const std::vector<ListedGame>& games) {
    std::string text = "# Games started with Phosphor: file name <tab> name <tab> windows or linux. Edit in the Phosphor window.\n";
    for (const ListedGame& g : games) text += g.exe + "\t" + g.name + "\t" + (g.windows ? "windows" : "linux") + "\n";
    return Replace(ListPath(), text);
}

ListedGame Describe(const linux_link::GameBlock& block) {
    ListedGame g;
    // A file name may hold a tab or a line end, which would break the list; the name shown gets cleaned of them.
    g.exe = linux_game::FileName(block.exe);
    if (g.exe.find_first_of("\t\r\n") != std::string::npos) g.exe.clear();
    const std::string lower = Lower(g.exe), path = block.path, app = block.steamApp;
    g.windows = lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".exe") == 0;
    // Steam keeps <library>/steamapps/appmanifest_<number>.acf next to the "common" folder with its games.
    const size_t common = path.find("/steamapps/common/");
    if (common != std::string::npos && !app.empty() && app.find_first_not_of("0123456789") == std::string::npos) {
        const std::string text = Read(path.substr(0, common) + "/steamapps/appmanifest_" + app + ".acf");
        const size_t key = text.find("\"name\""), from = key == std::string::npos ? key : text.find('"', key + 6);
        const size_t to = from == std::string::npos ? from : text.find('"', from + 1);
        if (to != std::string::npos) g.name = CleanPresetText(text.substr(from + 1, to - from - 1), 80);
    }
    if (g.name.empty()) g.name = CleanPresetText(g.windows ? g.exe.substr(0, g.exe.size() - 4) : g.exe, 80);
    return g;
}

}  // namespace phosphor::linux_store
