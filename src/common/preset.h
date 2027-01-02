#pragma once
// Presets (0.20): a CRT look saved as one small text file, <name>.phosphor, that people can keep, export, paste and
// share. A preset holds only look values (scanlines, mask, signal, color, tube and bezel), never what belongs to one
// game (line count, picture shape, on/off), so it works in any game.
//
// File (UTF-8 text, written in one canonical form so a download list can check it by SHA-256):
//   ; Phosphor preset. ...
//   [preset]
//   format=1                  required; a higher number still loads the keys this version knows
//   name=...                  shown in the app (cleaned: no control or direction characters, 40 characters at most)
//   author=...                optional
//   description=...           optional, one line
//   made_with=0.20.0          the Phosphor version that wrote it
//   min_version=0.20.0        optional: an older Phosphor lists it but does not use it
//
//   [look]
//   crt_model=1 ...           the keys profiles use (see kPresetLookKeys); missing keys take Phosphor's factory
//                             values (the Sony PVM model). crt_model and model_shape only say what it was made from.
//   game_type=1               optional (0.31): 0 3D, 1 pixel art; the game's own Game type stays when it is missing
//
// Reading never trusts the file: it is parsed in memory (16 KB, 256 lines, 1 KB per line at most), every value is
// clamped to its setting's range, NaN and infinity are refused, and unknown keys are skipped. Nothing in a preset is
// a path, a command or shader code. The parser works on bytes, so the app's import and a download list share it.
//
// Folder: <Phosphor folder>\Presets (portable), %APPDATA%\Phosphor\Presets (standard), <data folder>\Presets with
// PHOSPHOR_CONFIG. Presets\Downloaded is kept for presets downloaded by a later version.

#include <string>
#include <vector>

#include "settings.h"

namespace phosphor {

constexpr int kPresetFormat = 1;
constexpr size_t kPresetMaxBytes = 16 * 1024;
constexpr size_t kPresetMaxLines = 256;
constexpr size_t kPresetMaxLine = 1024;
constexpr size_t kPresetNameMax = 40;          // characters
constexpr size_t kPresetAuthorMax = 40;
constexpr size_t kPresetDescriptionMax = 120;
constexpr const char* kPresetExtension = ".phosphor";

struct Preset {
    std::string name, author, description;   // UTF-8, cleaned
    std::string madeWith, minVersion;        // "0.20.0"; minVersion empty when any version can use it
    int format = kPresetFormat;
    Settings look;                           // look values; everything else stays at the factory values
    bool fitMask = false;                    // 0.55, from the preset library: FitMask sizes its mask for the screen
    int gameType = -1;                       // 0.31, game_type: 0 3D, 1 pixel art; -1 not in the file (kept as it is)
};

enum class PresetError {
    None,
    Empty,       // nothing there
    TooBig,      // over kPresetMaxBytes, too many lines or a line too long
    Binary,      // NUL bytes or not text
    NotPreset,   // no [preset] section with a format number
};

struct PresetRead {
    PresetError error = PresetError::None;
    Preset preset;
    bool newerFormat = false;    // written by a newer Phosphor: some of its values may be skipped
    bool needsNewer = false;     // min_version is above this Phosphor: list it, don't use it
    bool ok() const { return error == PresetError::None; }
};

// Reads a preset from the bytes of a file or the clipboard (UTF-8 with or without BOM, or UTF-16 with BOM; CRLF, LF
// or CR line ends). appVersion is this Phosphor's version ("0.20.0"). A preset without a name gets fallbackName.
PresetRead ReadPreset(const std::string& bytes, const std::string& appVersion, const std::string& fallbackName = "");
// The canonical text of a preset (LF line ends, no BOM, fixed key order, numbers in a fixed format).
std::string WritePreset(const Preset& p);
// A preset with this look and name, written by this version.
Preset MakePreset(const Settings& look, const std::string& name, const std::string& author, const std::string& description,
                  const std::string& appVersion);

// Text shown in the app or written to a file: valid UTF-8, no control, line-break or direction characters, spaces
// collapsed, at most maxChars characters.
std::string CleanPresetText(const std::string& utf8, size_t maxChars);
// A safe file name (without extension) for a preset name: characters Windows doesn't allow become "_", no leading or
// trailing dots or spaces, no reserved device names (CON, NUL, COM1...), never empty, never a path.
std::string PresetFileStem(const std::string& name);
// "Name (2)", "Name (3)"... for the n-th copy (n >= 2), still within kPresetNameMax characters.
std::string NumberedPresetName(const std::string& name, int n);
// A name that starts with a short category and ": " ("TV: Trinitron living room") splits into "TV" and the rest. The
// The Presets list and Browse presets group by it. A name without one gives an empty category and the whole name.
struct PresetNameParts {
    std::string category, title;
};
PresetNameParts SplitPresetName(const std::string& name);

// Puts a preset's look into s: the look values always; the tube and bezel values only when withShape ("Use the
// model's tube and bezel" is on). s.model becomes Custom. Line count, picture shape and on/off are kept.
void ApplyPresetLook(Settings& s, const Settings& look, bool withShape);
// Using a preset (0.31): its look, its game type when it has one, and with withShape the tube and bezel it carries,
// or, for a preset made without them (model_shape=0 and a flat screen), the tube and bezel of the model it was made
// from (crt_model). s.baseModel becomes that model.
void UsePresetOn(Settings& s, const Preset& p, bool withShape, int screenHeight = kMaskScreenHeight);
// The preset's look on a screen this tall: a library preset's mask is sized for it (FitMask).
Settings PresetLookOn(const Preset& p, int screenHeight);
// The settings have this preset's look, tube and bezel included when the settings use them. A library preset may have been
// picked for any of these screens: the game's, when it closes, isn't always the main one.
bool PresetInUse(const Settings& s, const Preset& p, const std::vector<int>& screenHeights);
// The preset's file sets the tube and bezel itself (made with "Tube and bezel" on, or a curve or bezel).
bool PresetCarriesShape(const Settings& look);
// The look of s equals the preset's, as written in a file (two decimals). withShape: the tube and bezel values too.
bool PresetLookEquals(const Settings& s, const Settings& look, bool withShape);
// The preset's tube or bezel differ from a flat screen without a bezel.
bool PresetHasShape(const Settings& look);

// -1, 0 or 1. "0.19.0" < "0.20.0" < "1.0.0". Missing parts count as 0.
int ComparePresetVersions(const std::string& a, const std::string& b);

std::string PresetsDir();

}  // namespace phosphor
