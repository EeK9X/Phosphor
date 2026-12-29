#pragma once
// Preset library (0.21): presets published by Phosphor's own repository, added when the person presses
// "Get new presets". 0.52: after that, the daily check and opening the presets list look for new ones too, unless
// "Check once a day at startup" is off. Nothing is added without a click.
//
// On the `builds` branch, next to latest.json:
//   presets/library.txt     the index (below)
//   presets/<file>.phosphor one preset each, in the canonical form WritePreset gives (so its SHA-256 is stable)
//
// Index (UTF-8 text, LF or CRLF):
//   ; Phosphor preset library
//   [library]
//   format=1                 a higher number: this Phosphor can't read it (update Phosphor)
//   version=3                goes up with every change; Phosphor refuses an index older than the one it last used
//   [presets]
//   sony-pvm-sharp.phosphor=<sha256 of the file, 64 lower-case hex digits>
//   [data]                   0.38: other files of the library, by name and SHA-256 (older versions skip the section)
//   suggest.txt=<sha256>     the preset suggestions list (suggest.h)
//
// Only data: a preset holds setting values, never a path, a command or shader code (see preset.h). File names are
// checked here and never come from a preset's own name. Downloads go to Presets\Downloaded, which only this feature
// writes; the person's own presets are never touched.
//
// Presets\Downloaded\library.ini (written by Phosphor) remembers the index version last used, the date of the last
// check, and the presets the person removed (so they aren't added again unless asked).

#include <map>
#include <string>
#include <vector>

namespace phosphor {

constexpr int kLibraryFormat = 1;
constexpr size_t kLibraryIndexMaxBytes = 64 * 1024;
constexpr size_t kLibraryMaxPresets = 100;
constexpr size_t kLibraryFileMax = 48;   // characters of a file name before ".phosphor"
constexpr const char* kLibraryIndexFile = "presets/library.txt";
constexpr const char* kLibraryFolder = "Downloaded";   // under the Presets folder
constexpr const char* kLibraryStateFile = "library.ini";

struct LibraryEntry {
    std::string file;     // "sony-pvm-sharp.phosphor"
    std::string sha256;   // lower-case hex
};

enum class LibraryError {
    None,
    Empty,         // nothing there
    TooBig,        // over kLibraryIndexMaxBytes or more than kLibraryMaxPresets presets
    NotLibrary,    // no [library] section with a format and a version
    NewerFormat,   // written for a newer Phosphor
    BadEntry,      // a file name or checksum that isn't allowed, or a file listed twice
};

struct LibraryIndex {
    LibraryError error = LibraryError::None;
    int format = 0;
    long version = 0;
    std::vector<LibraryEntry> presets;   // in the order listed
    std::vector<LibraryEntry> data;      // [data]: only names LibraryDataNameOk allows
    bool ok() const { return error == LibraryError::None; }
};

LibraryIndex ParseLibraryIndex(const std::string& bytes);
// A file name the library may use: 1..kLibraryFileMax characters of a-z, 0-9, '-' and '_' (starting with a letter
// or digit), then ".phosphor". Lower case only, so it is the same file on every file system.
bool LibraryFileNameOk(const std::string& file);

// A [data] file name this Phosphor knows: suggest.txt. Others are skipped (a later version's files).
bool LibraryDataNameOk(const std::string& file);

// What the person's copy remembers (Presets\Downloaded\library.ini).
struct LibraryState {
    long version = 0;                   // index version last used; 0 = never
    std::string checked;                // date of the last check, "2026-12-06"
    std::vector<std::string> removed;   // files the person removed
};
LibraryState ParseLibraryState(const std::string& text);
// The version to remember once an index's presets were added. One lower when some were left out because they need a
// newer Phosphor, so that Phosphor finds them after it is updated.
long LibraryVersionToKeep(long version, bool leftSomeOut);
std::string WriteLibraryState(const LibraryState& s);

// What a check would change, given the files already downloaded (file -> SHA-256 of its bytes).
struct LibraryPlan {
    std::vector<LibraryEntry> add;        // not downloaded yet
    std::vector<LibraryEntry> update;     // downloaded, but the library has a changed version
    std::vector<LibraryEntry> removed;    // in the library, but the person removed them
};
LibraryPlan PlanLibrary(const LibraryIndex& index, const std::map<std::string, std::string>& have,
                        const LibraryState& state);

}  // namespace phosphor
