#include "report.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace phosphor {
namespace {

char Low(char c) { return (char)std::tolower((unsigned char)c); }
bool Slash(char c) { return c == '\\' || c == '/'; }
bool WordByte(char c) { return std::isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 0x80; }

bool SameHere(const std::string& text, size_t at, const std::string& what) {
    if (at + what.size() > text.size()) return false;
    for (size_t i = 0; i < what.size(); ++i)
        if (Low(text[at + i]) != Low(what[i])) return false;
    return true;
}

// A path starts here: "C:\", "C:/", "\\server" or, on Linux, "/home/", "/run/", "/mnt/" and the like.
bool PathStart(const std::string& t, size_t i) {
    const bool wordBefore = i > 0 && WordByte(t[i - 1]);
    if (i + 2 < t.size() && std::isalpha((unsigned char)t[i]) && t[i + 1] == ':' && Slash(t[i + 2])) return !wordBefore;
    if (i + 2 < t.size() && t[i] == '\\' && t[i + 1] == '\\' && WordByte(t[i + 2])) return true;
    if (t[i] == '~' && i + 1 < t.size() && t[i + 1] == '/') return !wordBefore;
    const bool afterScheme = i >= 3 && t.compare(i - 3, 3, "://") == 0;   // file:///home/
    if (t[i] != '/' || wordBefore || (!afterScheme && i > 0 && (Slash(t[i - 1]) || t[i - 1] == ':'))) return false;
    size_t end = i + 1;
    while (end < t.size() && (WordByte(t[end]) || t[end] == '.' || t[end] == '-')) ++end;
    return end > i + 1 && end < t.size() && t[end] == '/';
}

// Where a file's name ends in s, or npos: folder names can hold dots too, so only endings Phosphor writes about count.
size_t FileEnd(const std::string& s) {
    size_t best = std::string::npos;
    for (const char* e : {".exe", ".dll", ".ini", ".txt", ".log", ".json", ".phosphor", ".glsl", ".conf", ".so", ".tmp", ".zip"}) {
        const size_t n = std::strlen(e);
        for (size_t i = 0; i + n <= s.size(); ++i)
            if (SameHere(s, i, e) && (i + n == s.size() || !WordByte(s[i + n]))) {
                best = std::min(best, i + n);
                break;
            }
    }
    return best;
}

std::string HidePaths(const std::string& t) {
    std::string out;
    for (size_t i = 0; i < t.size();) {
        if (!PathStart(t, i)) {
            out += t[i++];
            continue;
        }
        // Names may hold spaces, so nothing says for sure where a path ends: it is taken as far as it can go, to a
        // character no name has, or to the next path.
        size_t end = i + 2, slash = i + 1;
        while (end < t.size() && !std::strchr("\"<>|*?\r\n\t", t[end]) && !(end > i + 2 && PathStart(t, end) && !Slash(t[end]))) {
            if (Slash(t[end])) slash = end;
            ++end;
        }
        const std::string last = t.substr(slash + 1, end - slash - 1);
        const size_t file = FileEnd(last);
        out += file == std::string::npos ? "<folder>" : last;
        i = end;
    }
    return out;
}

void Lines(std::string& out, const std::string& text, const char* before) {
    for (size_t i = 0; i < text.size();) {
        size_t end = text.find('\n', i);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(i, end - i);
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) out += before + line + "\n";
        i = end + 1;
    }
}

}  // namespace

std::string HidePersonal(const std::string& text, const std::vector<std::string>& hide) {
    std::string t = HidePaths(text);
    std::vector<std::string> names = hide;   // the longest first: a name can be part of the computer's
    std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
    for (const std::string& name : names) {
        if (name.size() < 2) continue;
        std::string out;
        for (size_t i = 0; i < t.size();) {
            const size_t end = i + name.size();
            if (SameHere(t, i, name) && (i == 0 || !WordByte(t[i - 1])) && (end >= t.size() || !WordByte(t[end]))) {
                out += "<name>";
                i = end;
            } else {
                out += t[i++];
            }
        }
        t = out;
    }
    return t;
}

// A filtered game writes what the filter costs every 10 seconds, which would push out the lines that explain a problem: only
// each game's last one stays.
std::string OneCostLine(const std::string& log) {
    std::vector<std::string> lines;
    for (size_t i = 0; i < log.size();) {
        const size_t end = std::min(log.find('\n', i), log.size() - 1) + 1;
        lines.push_back(log.substr(i, end - i));
        i = end;
    }
    std::string out;
    std::vector<std::string> had;
    for (size_t i = lines.size(); i-- > 0;) {
        const size_t cost = lines[i].find("] Filter cost: ");
        if (cost == std::string::npos) continue;
        const std::string game = lines[i].substr(0, cost);
        if (std::find(had.begin(), had.end(), game) != had.end()) lines[i].clear();
        else had.push_back(game);
    }
    for (const auto& line : lines) out += line;
    return out;
}

std::string LogEnd(const std::string& log, size_t bytes) {
    if (log.size() <= bytes) return log;
    const size_t line = log.find('\n', log.size() - bytes);
    return line == std::string::npos ? std::string() : log.substr(line + 1);
}

std::string IniSection(const std::string& ini, const std::string& section) {
    std::string out;
    bool in = false;
    for (size_t i = 0; i < ini.size();) {
        size_t end = ini.find('\n', i);
        if (end == std::string::npos) end = ini.size();
        std::string line = ini.substr(i, end - i);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty() && line[0] == '[') in = line.size() == section.size() + 2 && line.back() == ']' && SameHere(line, 1, section);
        else if (in && !line.empty() && line[0] != ';') out += line + "\n";
        i = end + 1;
    }
    return out;
}

std::string ReportText(const ReportInfo& r) {
    std::string out = "Phosphor report, " + r.made + "\n"
                      "Folder names are left out. Phosphor hasn't sent this anywhere.\n\n"
                      "Phosphor: " + r.version + "\n"
                      "System: " + r.system + "\n";
    for (const auto& c : r.cards) out += "Graphics card: " + c + "\n";
    for (const auto& s : r.screens) out += "Screen: " + s + "\n";

    out += "\n== Games ==\n";
    if (r.games.empty()) out += "None since Phosphor was opened.\n";
    for (const auto& g : r.games) {
        out += g.name + " (" + g.exe + "), " + (g.running ? "running" : "closed") + "\n";
        out += "  Games tab: " + g.card + "\n";
        for (const auto& f : g.facts) out += "  " + f + "\n";
        if (g.settings.empty()) out += "  Settings: the default ones\n";
        else {
            out += "  Settings:\n";
            Lines(out, g.settings, "    ");
        }
    }
    out += "\n== Default settings ==\n";
    if (r.defaults.empty()) out += "Unchanged.\n";
    Lines(out, r.defaults, "");
    if (!r.shortcuts.empty()) {
        out += "\n== Shortcuts ==\n";
        Lines(out, r.shortcuts, "");
    }
    out += "\n== Log ==\n";
    const std::string log = LogEnd(OneCostLine(r.log), kReportLogBytes);
    if (log.empty()) out += "Empty.\n";
    Lines(out, log, "");
    return HidePersonal(out, r.hide);
}

}  // namespace phosphor
