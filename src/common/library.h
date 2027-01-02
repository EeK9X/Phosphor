#pragma once
// The presets that come with Phosphor (presets/*.phosphor, built into the program; new ones come with app updates since 0.58).
//
// 0.21 to 0.57 downloaded them to Presets\\Downloaded instead. A file there with the name of a built-in preset is left
// alone and not shown; any other is treated as one of the person's own. Its library.ini names the ones they removed,
// which stay out of every list.

#include <string>
#include <vector>

#include "preset.h"

namespace phosphor {

constexpr size_t kLibraryFileMax = 48;   // characters of a file name before ".phosphor"
constexpr const char* kLibraryFolder = "Downloaded";   // under the Presets folder
constexpr const char* kLibraryStateFile = "library.ini";

// A file name the presets may have: 1..kLibraryFileMax characters of a-z, 0-9, '-' and '_' (starting with a letter
// or digit), then ".phosphor". Lower case only, so it is the same file on every file system.
bool LibraryFileNameOk(const std::string& file);

struct BuiltInPreset {
    std::string file;   // "sony-pvm-sharp.phosphor"
    Preset preset;      // fitMask is set: its mask is sized for the screen
};
const std::vector<BuiltInPreset>& BuiltInPresets();   // in file name order
const BuiltInPreset* FindBuiltInPreset(const std::string& file);

// The files library.ini names as removed.
std::vector<std::string> RemovedPresets(const std::string& libraryIni);

}  // namespace phosphor
