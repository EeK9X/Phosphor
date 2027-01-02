#pragma once
// Linux: what the settings window keeps in the data folder. The same files as on Windows: phosphor.ini, Profiles/<exe>.ini
// and games.txt, which here lists games that were started with Phosphor.

#include <string>
#include <utility>
#include <vector>

#include "../common/profiles.h"
#include "link.h"

namespace phosphor::linux_store {

// Sets values in one section of an ini file and leaves every other line as it is. An empty value takes the key out.
// The file is replaced in one step, so a game never reads half of it. False when it can't be written.
bool WriteIni(const std::string& path, const std::string& section, const std::vector<std::pair<std::string, std::string>>& values);
bool SetAppValue(const std::string& section, const std::string& key, const std::string& value);   // in phosphor.ini

// A game's profiles (profiles.h); exe: its file name, in any case, "" for the default settings. Saving removes the file
// of a game that has nothing of its own.
Profiles LoadProfiles(const std::string& exe);
bool SaveProfiles(const std::string& exe, const Profiles& p);
bool HasProfile(const std::string& exe);
void DeleteProfile(const std::string& exe);

struct ListedGame {
    std::string exe;    // its file name
    std::string name;   // what the window shows
    bool windows = false;
    long long added = 0, played = 0;   // Unix time (0.58), 0: not known
};
std::vector<ListedGame> LoadGames();
bool SaveGames(const std::vector<ListedGame>& games);
// A list entry for a game that ran: its name from Steam's files, else its file's.
ListedGame Describe(const linux_link::GameBlock& block);

}  // namespace phosphor::linux_store
