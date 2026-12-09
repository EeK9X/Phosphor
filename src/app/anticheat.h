#pragma once
// Anti-cheat detection, by name only (same signs as Flatline):
//   - the game's executable (online games whose anti-cheat leaves no files),
//   - modules loaded in the game process,
//   - files and folders next to the game and up to three folders above it.
// Phosphor adds a layer to the game's Vulkan calls, which anti-cheat can treat as cheating, so such games are refused.

#include <string>
#include <vector>

namespace phosphor {

// Returns the anti-cheat's name ("Easy Anti-Cheat"), or empty when none is found. Names are compared without case.
std::wstring DetectAntiCheat(const std::wstring& exeName, const std::vector<std::wstring>& loadedModules,
                             const std::vector<std::wstring>& nearbyEntries);

}  // namespace phosphor
