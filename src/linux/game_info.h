#pragma once
// Linux: which game this process is, and whether it shows signs of anti-cheat. Windows games run through Wine or
// Proton, where /proc/self/exe is Wine itself, so the game is the .exe file Wine has mapped.

#include <string>
#include <vector>

namespace phosphor::linux_game {

// This process's program file, empty if it can't be read.
std::string ProcExe();
// This process's game: its file, or empty when it is a Windows game whose file can't be told.
std::string GamePath();
// The same from given values (tests): /proc/self/exe, the first entry of /proc/self/cmdline, and the mapped files.
std::string PickGamePath(const std::string& procExe, const std::string& argv0, const std::vector<std::string>& mapped);
// The game among a launch line's arguments: the last Windows program, else the last file, else empty.
std::string GameArgument(const std::vector<std::string>& args);
// The part after the last / or backslash.
std::string FileName(const std::string& path);
// Programs around a game that draw with Vulkan themselves (gamescope): the filter would be drawn twice.
bool IsHelper(const std::string& fileName);

// The anti-cheat a game uses, empty when none is found: by the game's name or Steam number (Steam sets SteamAppId for
// what it starts), files in its folder and up to three above, or the libraries loaded in the process.
std::string AntiCheatOf(const std::string& gamePath, const std::string& steamAppId, const std::vector<std::string>& modules = {});
// The same for this process. A game whose file can't be told counts as one with anti-cheat.
std::string AntiCheatHere();

}  // namespace phosphor::linux_game
