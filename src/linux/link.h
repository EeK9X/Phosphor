#pragma once
// Linux: how the settings window and running games talk, through small memory-mapped files in <data folder>/Running.
//   control-<version>   the window writes a game's new settings here (control.h), every game reads them
//   <pid>-<exe>         one per game: its status (status.h) and what the window needs to name it
// A game keeps its file locked while it runs, so a file without a lock is from a game that has ended. That also works
// when Steam's container gives the game other process numbers. The space is reserved first: writing to a mapped file on
// a full disk would end the game.

#include <cstddef>
#include <string>
#include <vector>

#include "../common/control.h"
#include "../layer/status.h"

namespace phosphor::linux_link {

constexpr uint32_t kLinkVersion = 5;

struct GameBlock {
    StatusBlock status;
    alignas(8) uint32_t linkVersion;   // aligned: the same place in 32-bit games and the 64-bit window
    uint32_t presetPrev, presetNext;   // how often the preset shortcuts were pressed: the window applies the preset
    uint32_t openSettings;             // the same for the shortcut that opens the window (0.54)
    int32_t lineSteps;                 // all steps of the shortcuts for more or fewer lines, added up (0.56)
    uint32_t nextProfile;              // how often the shortcut for the next profile was pressed (0.58)
    char exe[256];                     // the file name its profile goes by
    char path[1024];
    char steamApp[16];                 // Steam's number for the game, or empty
    char antiCheat[64];                // set: the filter stays out of this game because of it
};
static_assert(offsetof(GameBlock, linkVersion) == 96 && sizeof(GameBlock) == 1480, "32-bit and 64-bit must agree");
static_assert(offsetof(ControlBlock, settings) == 152 && offsetof(ControlBlock, hotkeyToggle) == 152 + sizeof(LiveSettings));

// ---- in games and the launcher
// Makes this process's file. status.pid stays 0 until the game shows its first picture. Null when the folder can't be written.
// keepOverExec: the lock lives on in the program this process becomes (the launcher).
GameBlock* OpenGame(const std::string& exe, const std::string& path, const std::string& antiCheat, bool keepOverExec = false);
// The control block for reading, null when there is none.
const ControlBlock* OpenControl();

// ---- in the launcher and the window
// The control block, made when it isn't there yet. The launcher calls it, so every game finds one.
ControlBlock* MakeControl();

// ---- in the window
struct Game {
    std::string file;      // its file in the folder
    bool running = false;
    GameBlock block{};     // a copy
};
// Every game that runs or has run since the last Forget.
std::vector<Game> Games();
// Deletes the file of a game that has ended.
void Forget(const Game& g);

}  // namespace phosphor::linux_link
