#include "suggest.h"

#include <algorithm>
#include <cstdlib>
#include <set>

#include "library.h"

namespace phosphor {

namespace {

std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

std::string Lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

bool IdOk(const std::string& id) {
    if (id.empty() || id.size() > 32) return false;
    for (char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}

// A program, core or folder name: lower-case letters, digits, space and . _ - + ! & ' ( ), an optional '*' at the end.
bool PatternOk(const std::string& p) {
    if (p.empty() || p.size() > 80 || p == "*") return false;
    for (size_t i = 0; i < p.size(); ++i) {
        const char c = p[i];
        if (c == '*') {
            if (i + 1 != p.size()) return false;
            continue;
        }
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' || c == '_' || c == '-' ||
                        c == '+' || c == '!' || c == '&' || c == '\'' || c == '(' || c == ')';
        if (!ok) return false;
    }
    return true;
}

// Printable text without control characters, at most kSuggestNameMax characters (UTF-8 continuation bytes don't count).
bool NameOk(const std::string& n) {
    if (n.empty()) return false;
    size_t chars = 0;
    for (unsigned char c : n) {
        if (c < 0x20 || c == 0x7F || c == '|') return false;
        if ((c & 0xC0) != 0x80) ++chars;
    }
    return chars <= kSuggestNameMax;
}

bool Matches(const std::string& pattern, const std::string& name) {
    if (!pattern.empty() && pattern.back() == '*')
        return name.compare(0, pattern.size() - 1, pattern, 0, pattern.size() - 1) == 0;
    return name == pattern;
}

const SuggestRule* FindRule(const std::vector<SuggestRule>& rules, const std::string& name) {
    // An exact name wins over a '*' one, whatever the order.
    const SuggestRule* wild = nullptr;
    for (const auto& r : rules) {
        if (r.pattern == name) return &r;
        if (!wild && r.pattern.back() == '*' && Matches(r.pattern, name)) wild = &r;
    }
    return wild;
}

bool ParseCount(const std::string& s, long& out) {
    if (s.empty() || s.size() > 10) return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    out = std::strtol(s.c_str(), nullptr, 10);
    return out >= 0;
}

}  // namespace

const SuggestConsole* SuggestList::Find(const std::string& id) const {
    for (const auto& c : consoles)
        if (c.id == id) return &c;
    return nullptr;
}

SuggestList ParseSuggestList(const std::string& bytes) {
    SuggestList x;
    auto fail = [&](SuggestError e) {
        SuggestList bad;
        bad.error = e;
        bad.format = x.format;
        bad.version = x.version;
        return bad;
    };
    if (bytes.empty()) return fail(SuggestError::Empty);
    if (bytes.size() > kSuggestMaxBytes) return fail(SuggestError::TooBig);
    if (bytes.find('\0') != std::string::npos) return fail(SuggestError::NotList);
    std::string section;
    bool hasFormat = false, hasVersion = false;
    std::set<std::string> seen[3];
    std::vector<std::string> lines;
    {
        size_t at = bytes.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        while (at <= bytes.size()) {
            size_t nl = bytes.find('\n', at);
            if (nl == std::string::npos) nl = bytes.size();
            lines.push_back(Trim(bytes.substr(at, nl - at)));
            at = nl + 1;
        }
    }
    for (const std::string& line : lines) {
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            section = line;
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = Trim(line.substr(0, eq)), value = Trim(line.substr(eq + 1));
        if (section == "[suggest]") {
            long n = 0;
            if (key == "format" && ParseCount(value, n)) x.format = (int)std::min(n, 1000000L), hasFormat = true;
            else if (key == "version" && ParseCount(value, n)) x.version = n, hasVersion = true;
            else if (key == "legacy_api") x.legacyApi = value;
        } else if (section == "[consoles]") {
            const size_t bar = value.find('|');
            SuggestConsole c;
            c.id = key;
            c.name = Trim(value.substr(0, bar));
            c.preset = bar == std::string::npos ? std::string() : Trim(value.substr(bar + 1));
            if (!IdOk(c.id) || !NameOk(c.name) || (!c.preset.empty() && !LibraryFileNameOk(c.preset)) || x.Find(c.id) ||
                c.id == kSuggestCores)
                return fail(SuggestError::BadEntry);
            if (x.consoles.size() >= kSuggestMaxRules) return fail(SuggestError::TooBig);
            x.consoles.push_back(c);
        } else {
            const int which = section == "[programs]" ? 0 : section == "[cores]" ? 1 : section == "[folders]" ? 2 : -1;
            if (which < 0) continue;   // a later version's section
            std::vector<SuggestRule>& rules = which == 0 ? x.programs : which == 1 ? x.cores : x.folders;
            if (!PatternOk(key) || !seen[which].insert(key).second || !IdOk(value) || (which != 0 && value == kSuggestCores))
                return fail(SuggestError::BadEntry);
            if (rules.size() >= kSuggestMaxRules) return fail(SuggestError::TooBig);
            rules.push_back({key, value});
        }
    }
    if (!hasFormat || !hasVersion || x.format < 1) return fail(SuggestError::NotList);
    if (x.format > kSuggestFormat) return fail(SuggestError::NewerFormat);
    // Every rule names a known console (checked once all consoles are read, so the order of sections doesn't matter).
    for (const auto* rules : {&x.programs, &x.cores, &x.folders})
        for (const auto& r : *rules)
            if (r.console != kSuggestCores && !x.Find(r.console)) return fail(SuggestError::BadEntry);
    if (!x.legacyApi.empty() && !x.Find(x.legacyApi)) return fail(SuggestError::BadEntry);
    return x;
}

const SuggestList& PickSuggestList(const SuggestList& builtIn, const SuggestList& downloaded) {
    if (downloaded.ok() && (!builtIn.ok() || downloaded.version > builtIn.version)) return downloaded;
    return builtIn;
}

SuggestMatch MatchConsole(const SuggestList& list, const SuggestFacts& facts) {
    SuggestMatch m;
    if (!list.ok()) return m;
    std::string path = Lower(facts.exePath);
    std::replace(path.begin(), path.end(), '/', '\\');
    const size_t slash = path.find_last_of('\\');
    const std::string exe = slash == std::string::npos ? path : path.substr(slash + 1);
    if (const SuggestRule* r = FindRule(list.programs, exe)) {
        if (r->console == kSuggestCores) {
            m.perConsole = true;
            if (const SuggestRule* c = facts.core.empty() ? nullptr : FindRule(list.cores, Lower(facts.core)))
                m.console = list.Find(c->console);
        } else {
            m.console = list.Find(r->console);
        }
        return m;
    }
    // A folder in the path (Steam keeps each game in steamapps\common\<its name>); the program's own name doesn't count.
    if (slash != std::string::npos) {
        size_t start = 0;
        while (start < slash) {
            size_t end = path.find('\\', start);
            if (end == std::string::npos || end > slash) end = slash;
            const std::string folder = path.substr(start, end - start);
            if (!folder.empty())
                if (const SuggestRule* r = FindRule(list.folders, folder)) {
                    m.console = list.Find(r->console);
                    return m;
                }
            start = end + 1;
        }
    }
    if (facts.legacyApi && !list.legacyApi.empty()) m.console = list.Find(list.legacyApi);
    return m;
}

std::string LibretroCore(const std::string& moduleName) {
    static const std::string end = "_libretro.dll";
    const std::string m = Lower(moduleName);
    if (m.size() <= end.size() || m.compare(m.size() - end.size(), end.size(), end) != 0) return {};
    return m.substr(0, m.size() - end.size());
}

std::string ConsoleSection(const std::string& program, const std::string& consoleId) {
    return Lower(program) + "@" + consoleId;
}

std::string SectionConsole(const std::string& section) {
    const size_t at = section.find_last_of('@');
    if (at == std::string::npos || at == 0) return {};
    const std::string id = section.substr(at + 1);
    return IdOk(id) ? id : std::string();
}

std::string SectionProgram(const std::string& section) {
    const std::string console = SectionConsole(section);
    return console.empty() ? section : section.substr(0, section.size() - console.size() - 1);
}

std::vector<std::string> ParseSectionList(const std::string& text) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at <= text.size()) {
        size_t comma = text.find(',', at);
        if (comma == std::string::npos) comma = text.size();
        const std::string item = Lower(Trim(text.substr(at, comma - at)));
        if (!item.empty() && std::find(out.begin(), out.end(), item) == out.end()) out.push_back(item);
        at = comma + 1;
    }
    return out;
}

std::string JoinSectionList(const std::vector<std::string>& list) {
    std::string out;
    for (const auto& s : list) {
        if (s.empty() || s.find(',') != std::string::npos) continue;
        if (!out.empty()) out += ", ";
        out += s;
    }
    return out;
}

}  // namespace phosphor
