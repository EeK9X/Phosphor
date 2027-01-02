#include "library.h"

#include <algorithm>

#include "presets_builtin.h"
#include "text.h"
#include "version.h"

namespace phosphor {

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

const std::vector<BuiltInPreset>& BuiltInPresets() {
    static const std::vector<BuiltInPreset> list = [] {
        std::vector<BuiltInPreset> out;
        for (const auto& [file, text] : kPresetsBuiltin) {
            const PresetRead r = ReadPreset(text, PHOSPHOR_VERSION_STRING);
            if (!r.ok()) continue;   // never: a unit test reads each one
            out.push_back({file, r.preset});
            out.back().preset.fitMask = true;
        }
        return out;
    }();
    return list;
}

const BuiltInPreset* FindBuiltInPreset(const std::string& file) {
    for (const auto& p : BuiltInPresets())
        if (p.file == file) return &p;
    return nullptr;
}

std::vector<std::string> RemovedPresets(const std::string& libraryIni) {
    std::vector<std::string> out;
    for (const std::string& line : Lines(libraryIni)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos || Trim(line.substr(0, eq)) != "removed") continue;
        const std::string file = Trim(line.substr(eq + 1));
        if (LibraryFileNameOk(file)) out.push_back(file);
    }
    return out;
}

}  // namespace phosphor
