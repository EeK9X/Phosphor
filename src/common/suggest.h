#pragma once
// Preset suggestions (0.38): which console an emulator (or a retro game collection) is running, and the preset
// library's preset for it. Phosphor only suggests: the look changes when the person clicks "Try it".
//
// The list is data, never code: presets/suggest.txt in this repository. A copy is built into Phosphor.exe and the
// preset library publishes the same file (library.txt [data]), so "Get new presets..." brings newer lists without an
// app update. The newer of the two (by version) is used.
//
// File (UTF-8 text, LF or CRLF, 64 KB at most):
//   ; comment
//   [suggest]
//   format=1                 a higher number: this Phosphor skips the file (it keeps the list it has)
//   version=1                goes up with every change
//   legacy_api=pc_90s        optional: the console for DirectX 8 and DirectDraw programs no rule names
//   [consoles]
//   mega_drive=Sega Genesis|console-genesis-composite.phosphor
//                            id (a-z, 0-9, _) = name shown (40 characters) | preset file, or empty for none
//   [programs]
//   dolphin.exe=gamecube     program file name = console id, or "cores": the console comes from the loaded
//   duckstation*=playstation libretro core (RetroArch), and each console gets its own saved look
//   [cores]
//   genesis_plus_gx=mega_drive   libretro core (its file name before "_libretro.dll") = console id
//   [folders]
//   sega classics=mega_drive     a folder anywhere in the program's path = console id
// Names are lower case; a '*' at the end matches any ending. A line that names an unknown console, an id or name
// that isn't allowed, or a name listed twice makes the whole file unreadable (so a broken download is never half
// used). Unknown sections and keys are skipped, so later versions can add to the format.

#include <string>
#include <vector>

namespace phosphor {

constexpr int kSuggestFormat = 1;
constexpr size_t kSuggestMaxBytes = 64 * 1024;
constexpr size_t kSuggestMaxRules = 600;   // per section
constexpr size_t kSuggestNameMax = 40;     // characters of a console name
constexpr const char* kSuggestFile = "suggest.txt";
constexpr const char* kSuggestCores = "cores";

struct SuggestConsole {
    std::string id;       // "mega_drive"
    std::string name;     // "Sega Genesis"
    std::string preset;   // "console-genesis-composite.phosphor", or empty
};

struct SuggestRule {
    std::string pattern;   // lower case; '*' at the end = any ending
    std::string console;   // console id, or kSuggestCores in [programs]
};

enum class SuggestError { None, Empty, TooBig, NotList, NewerFormat, BadEntry };

struct SuggestList {
    SuggestError error = SuggestError::None;
    int format = 0;
    long version = 0;
    std::string legacyApi;   // console id or empty
    std::vector<SuggestConsole> consoles;
    std::vector<SuggestRule> programs, cores, folders;
    bool ok() const { return error == SuggestError::None; }
    const SuggestConsole* Find(const std::string& id) const;
};

SuggestList ParseSuggestList(const std::string& bytes);

// The list to use: the downloaded one when it is readable and newer than the built-in one.
const SuggestList& PickSuggestList(const SuggestList& builtIn, const SuggestList& downloaded);

// What a program is running.
struct SuggestFacts {
    std::string exePath;   // full path (any case, \ or /)
    std::string core;      // loaded libretro core: its file name before "_libretro.dll", or empty
    bool legacyApi = false;   // DirectX 8 or DirectDraw
};
struct SuggestMatch {
    const SuggestConsole* console = nullptr;   // null: nothing known
    bool perConsole = false;                   // a multi-system emulator (RetroArch): each console its own look
};
SuggestMatch MatchConsole(const SuggestList& list, const SuggestFacts& facts);

// The libretro core in a module name: "genesis_plus_gx_libretro.dll" -> "genesis_plus_gx" (any case), else empty.
std::string LibretroCore(const std::string& moduleName);

// Settings sections (0.38): a multi-system emulator's console has its own, "<program>@<console id>"
// ("retroarch.exe@mega_drive"). Split at the last '@' only when what follows is a console id (a-z, 0-9, _), so a
// program whose own name holds '@' stays one program.
std::string ConsoleSection(const std::string& program, const std::string& consoleId);
std::string SectionProgram(const std::string& section);
std::string SectionConsole(const std::string& section);   // empty for a program's own section

// The person's "Not now" list, phosphor.ini [app] suggest_off ("a.exe, b.exe@nes").
std::vector<std::string> ParseSectionList(const std::string& text);
std::string JoinSectionList(const std::vector<std::string>& list);

}  // namespace phosphor
