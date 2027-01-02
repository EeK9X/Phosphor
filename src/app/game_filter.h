#pragma once
// Which programs the Games tab treats as games (0.31). Same rules as Flatline's (its src/core/game_filter, same
// author, GPL-3.0), so both apps agree on what is a game:
//   1. Games the person switched Phosphor on for (games.txt) are always games.
//   2. Ignored apps are never shown or filtered: the built-in list (Windows apps, launchers, chat, tools, office
//      apps) minus what the person unchecked, plus what they added. Browsers and media apps aren't on it, because
//      people filter them on the Videos tab, but they never come up as the game. Programs in the Windows folder neither.
//   3. Anything else is judged by its graphics API and signs of a game (where it is installed, game SDKs, engines,
//      upscalers, gamepad and game-audio libraries).
// Pure logic (no Windows calls), so it is unit tested on Linux.

#include <cstdint>
#include <string>
#include <vector>

namespace phosphor {

struct BlockCategory {
    const wchar_t* name;               // "Chat and calls"
    std::vector<const wchar_t*> apps;  // lower-case file names
};
const std::vector<BlockCategory>& BuiltInIgnored();
// The category of a built-in entry ("Chat and calls"), or null. exe may be a path; case is ignored.
const wchar_t* IgnoredCategory(const std::wstring& exe);

// "Ignored apps" (0.58, before: "Not a game"). Both lists hold lower-case file names.
struct IgnoredApps {
    std::vector<std::wstring> added;       // phosphor.ini [app] not_games
    std::vector<std::wstring> unchecked;   // [app] not_ignored: built-in ones the person doesn't want ignored
    bool Ignores(const std::wstring& exe) const;
    void Set(const std::wstring& exe, bool ignore);
    bool NeverAPlayer(const std::wstring& exe) const;   // for the Videos tab
    // Ignored, a browser or media app, or run from the Windows folder (windowsFolder may be empty).
    bool NeverTheGame(const std::wstring& exePath, const std::wstring& windowsFolder) const;
};

// Emulators: always look like games, although they load no game library.
bool IsEmulator(const std::wstring& exe);

// How sure Phosphor is that a program is a game, from where it is installed and the DLLs it has loaded.
//   Strong: a game-store folder (Steam, Epic, GOG, Xbox, EA, Ubisoft, Riot, Amazon...), a game SDK (Steam, Epic
//           Online Services, GOG Galaxy, Xbox GDK, Discord), an engine (Unity, Unreal), an upscaler (DLSS, FSR, XeSS).
//   Weak:   gamepad or game-audio libraries (XInput, DirectInput 8, GameInput, SDL, FMOD, OpenAL, Bink, PhysX).
//           Browsers and chat apps load XInput too, so it takes two different ones (else None).
enum class GameEvidence { None, Weak, Strong };
GameEvidence FindGameEvidence(const std::wstring& exePath, const std::vector<std::wstring>& modules);

// Lower-case file names, from "a.exe, b.exe" (commas, semicolons or line breaks).
std::vector<std::wstring> SplitNameList(const std::wstring& list);
std::wstring JoinNameList(const std::vector<std::wstring>& names);
// How likely a running program is the game the person means, for the Games tab. 0 = not a game.
//   4  Phosphor's filter is in it        3  Phosphor is on for it (listed)
//   2  Vulkan, Direct3D 12, full screen, an emulator, or a strong sign of a game
//   1  another graphics API (Direct3D 9-11, OpenGL)
struct GameFacts {
    bool filtered = false, listed = false, notGame = false;
    bool vulkanOrD3D12 = false, otherApi = false, fullscreen = false, emulator = false;
    GameEvidence evidence = GameEvidence::None;
};
int GameScore(const GameFacts& f);

// The game shown changes to the program that came to the front when Phosphor is on for that program (score 3 and up),
// even if a game with the filter is still open behind it, or when the game shown is not on: so Alt+Tab from one
// unlisted program to another follows the person.
bool FollowForeground(int shownScore, int newScore);

// The filter is in a game but no picture has come by, for the game card. The first seconds are normal: games start slowly.
constexpr uint64_t kNoPictureMs = 15000;
// The filter is on in the game and hasn't drawn once: normal for a moment, then the card says so (0.56).
constexpr uint64_t kNotDrawnMs = 5000;
inline bool NothingDrawn(bool filterOn, uint32_t output, uint64_t msSinceSeen) { return filterOn && output == 0 && msSinceSeen >= kNotDrawnMs; }
inline bool NoPictureComes(bool statusSeen, uint64_t msSinceLoaded) { return !statusSeen && msSinceLoaded >= kNoPictureMs; }


}  // namespace phosphor
