#include "library.h"

#include <algorithm>
#include <set>

#include "text.h"

namespace phosphor {

namespace {

bool Hex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

}  // namespace

bool LibraryFileNameOk(const std::string& file) {
    static const std::string ext = ".phosphor";
    if (file.size() <= ext.size() || file.compare(file.size() - ext.size(), ext.size(), ext) != 0) return false;
    const std::string stem = file.substr(0, file.size() - ext.size());
    if (stem.empty() || stem.size() > kLibraryFileMax) return false;
    for (size_t i = 0; i < stem.size(); ++i) {
        const char c = stem[i];
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!alnum && (i == 0 || (c != '-' && c != '_'))) return false;
    }
    // Windows device names (con.phosphor opens the console).
    static const char* reserved[] = {"con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "com5", "com6", "com7",
                                     "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};
    for (const char* r : reserved)
        if (stem == r) return false;
    return true;
}

bool LibraryDataNameOk(const std::string& file) { return file == "suggest.txt"; }

LibraryIndex ParseLibraryIndex(const std::string& bytes) {
    LibraryIndex x;
    if (bytes.empty()) { x.error = LibraryError::Empty; return x; }
    if (bytes.size() > kLibraryIndexMaxBytes) { x.error = LibraryError::TooBig; return x; }
    if (bytes.find('\0') != std::string::npos) { x.error = LibraryError::NotLibrary; return x; }
    std::string section;
    bool hasFormat = false, hasVersion = false;
    std::set<std::string> seen;
    for (const std::string& line : Lines(bytes)) {
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            section = line;
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = Trim(line.substr(0, eq)), value = Trim(line.substr(eq + 1));
        if (section == "[library]") {
            long n = 0;
            if (key == "format" && ParseCount(value, n)) x.format = (int)std::min(n, 1000000L), hasFormat = true;
            else if (key == "version" && ParseCount(value, n)) x.version = n, hasVersion = true;
        } else if (section == "[presets]") {
            if (!LibraryFileNameOk(key) || !Hex64(value) || !seen.insert(key).second) {
                x.error = LibraryError::BadEntry;
                return x;
            }
            if (x.presets.size() >= kLibraryMaxPresets) {
                x.error = LibraryError::TooBig;
                return x;
            }
            x.presets.push_back({key, value});
        } else if (section == "[data]") {
            if (!LibraryDataNameOk(key)) continue;   // a later version's file
            if (!Hex64(value) || !seen.insert(key).second) {
                x.error = LibraryError::BadEntry;
                return x;
            }
            x.data.push_back({key, value});
        }
    }
    if (!hasFormat || !hasVersion || x.format < 1) {
        x.error = LibraryError::NotLibrary;
        x.presets.clear();
        x.data.clear();
        return x;
    }
    if (x.format > kLibraryFormat) {
        x.error = LibraryError::NewerFormat;
        x.presets.clear();
        x.data.clear();
    }
    return x;
}

LibraryState ParseLibraryState(const std::string& text) {
    LibraryState s;
    if (text.size() > kLibraryIndexMaxBytes) return s;
    for (const std::string& line : Lines(text)) {
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == ';' || eq == std::string::npos) continue;
        const std::string key = Trim(line.substr(0, eq)), value = Trim(line.substr(eq + 1));
        long n = 0;
        if (key == "version" && ParseCount(value, n)) s.version = n;
        else if (key == "checked" && value.size() == 10) s.checked = value;
        else if (key == "removed" && LibraryFileNameOk(value) &&
                 std::find(s.removed.begin(), s.removed.end(), value) == s.removed.end() && s.removed.size() < kLibraryMaxPresets)
            s.removed.push_back(value);
    }
    return s;
}

std::string WriteLibraryState(const LibraryState& s) {
    std::string out = "; Phosphor preset library: what was downloaded last. Written by Phosphor.\n[library]\n";
    out += "version=" + std::to_string(s.version) + "\n";
    if (!s.checked.empty()) out += "checked=" + s.checked + "\n";
    for (const auto& r : s.removed)
        if (LibraryFileNameOk(r)) out += "removed=" + r + "\n";
    return out;
}

long LibraryVersionToKeep(long version, bool leftSomeOut) { return leftSomeOut && version > 1 ? version - 1 : version; }

LibraryPlan PlanLibrary(const LibraryIndex& index, const std::map<std::string, std::string>& have, const LibraryState& state) {
    LibraryPlan plan;
    for (const auto& e : index.presets) {
        const auto it = have.find(e.file);
        if (it != have.end()) {
            if (it->second != e.sha256) plan.update.push_back(e);
        } else if (std::find(state.removed.begin(), state.removed.end(), e.file) != state.removed.end()) {
            plan.removed.push_back(e);
        } else {
            plan.add.push_back(e);
        }
    }
    return plan;
}

}  // namespace phosphor
