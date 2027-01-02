#pragma once
// The games Phosphor is on for, and how the Vulkan loader learns about them.
//
// The list lives in %LOCALAPPDATA%\Phosphor\games.txt. From it the app writes a Vulkan loader settings file
// (vk_loader_settings.json, same folder) that turns the Phosphor layer on for exactly those exe paths, and
// registers that file under HKCU\SOFTWARE\Khronos\Vulkan\LoaderSettings. The loader reads it when a game
// creates its Vulkan instance, so the layer loads into listed games however they are started (Steam, a
// shortcut, an emulator frontend) and into nothing else. No admin rights, nothing in the game's folder.

#include <cstdint>
#include <string>
#include <vector>

#include "../common/profiles.h"

namespace phosphor {

struct GameEntry {
    std::wstring path;     // exactly as the game's process reports it (the loader compares case-sensitively)
    uint64_t added = 0;    // FILETIME when it was added
    uint64_t played = 0;   // FILETIME when it was last seen running (0.58), 0: not since then
    std::wstring name;     // what the app shows: the game's window title, or its file description
    std::wstring antiCheat;   // found next to the game (CheckAntiCheat), not saved
};

class GameList {
public:
    // fileName: games.txt for games, players.txt for video players (0.16), in the data folder.
    explicit GameList(const wchar_t* fileName = L"games.txt") : file_(fileName) {}
    void Load();
    bool Save() const;
    // One entry per game (case variants of the same path are folded together), in the order added.
    std::vector<GameEntry> Distinct() const;
    std::vector<std::wstring> AllPaths() const;
    bool Contains(const std::wstring& path) const;        // any case
    bool ContainsExact(const std::wstring& path) const;
    void SetPlayed(const std::wstring& path);              // now
    uint64_t AddedTime(const std::wstring& path) const;   // newest variant, 0 if absent
    bool Add(const std::wstring& path, const std::wstring& name);   // false if this exact path was already listed
    std::wstring NameOf(const std::wstring& path) const;   // any case; empty if unknown
    void SetName(const std::wstring& path, const std::wstring& name);
    void Remove(const std::wstring& path);                 // every case variant
    bool SharesFileName(const std::wstring& path) const;   // another listed game has it too, so they share a profile
    void CheckAntiCheat();                                 // looks around each game's exe again
    std::wstring AntiCheatOf(const std::wstring& path) const;   // what that found, or empty
    bool Empty() const { return entries_.empty(); }

private:
    std::wstring File() const;
    std::wstring file_;
    std::vector<GameEntry> entries_;
};

std::wstring Lower(std::wstring s);
std::wstring FileName(const std::wstring& path);   // "C:\a\b.exe" -> "b.exe"
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
std::wstring DataDirW();

// Writes the loader settings file and registers it, or removes both when the list is empty.
// extra: more exe paths that get the layer (video players, 0.16), or null.
// Checks each game for anti-cheat first and leaves those with it out.
bool ApplyLoaderSettings(GameList& games, const std::wstring& manifestPath, std::wstring& error, GameList* extra = nullptr);
// Another program's loader settings file (Vulkan Configurator) that the loader may use instead of Phosphor's.
std::wstring ForeignLoaderSettings();
// Removes Phosphor 0.1's implicit-layer registration (it loaded through an environment variable).
void RemoveOldRegistration();
// Removes Phosphor's loader settings registration and file (uninstall).
void UnregisterAll();
// Removes the loader settings registration and file kept in one data folder (an older standard-mode folder).
void UnregisterLoaderSettingsIn(const std::wstring& dataDir);

// A whole small file. Written so that a power cut leaves the old file or the new one, never an empty one.
bool ReadFileBytes(const std::wstring& path, std::string& out);
bool WriteFileUtf8(const std::wstring& path, const std::string& text);
// Empty, or only zeros and line ends: what a power cut can leave of a settings file.
bool IsBlankFile(const std::wstring& path);
// Settings file writes. section = lower-case exe name, or "default". WriteSettingsSection leaves the settings copy as it is.
void WriteSettingsSection(const std::wstring& section, const Settings& s);
void SaveSettingsSection(const std::wstring& section, const Settings& s);
void DeleteSettingsSection(const std::wstring& section);
// A game's profiles (exe = lower-case file name): Profiles\<exe>.ini, see profiles.h. Saving removes the file of a game
// that has nothing of its own.
Profiles LoadProfiles(const std::wstring& exe);
bool SaveProfiles(const std::wstring& exe, const Profiles& p);
// The default settings ("default") or the video look ("video").
Profiles LoadSharedProfiles(const std::wstring& section);
void SaveSharedProfiles(const std::wstring& section, const Profiles& p);
void DeleteProfile(const std::wstring& exe);
// 0.38: the consoles of a multi-system emulator that have a file ("retroarch.exe@nes" and so on).
std::vector<std::wstring> ConsoleSections(const std::wstring& program);
bool HasProfile(const std::wstring& exe);
std::wstring ProfilesDirW();
// Moves 0.6's per-game sections of phosphor.ini into profile files.
void MigrateOldSections();
// App preferences, phosphor.ini [app] (and [paths], [hotkeys]); an empty value deletes the key.
std::wstring ReadAppValue(const wchar_t* key, const wchar_t* fallback);
void WriteAppValue(const wchar_t* section, const wchar_t* key, const std::wstring& value);
// Start with Windows: HKCU\...\Run\Phosphor = "<Phosphor.exe>" --startup
bool StartsWithWindows();
void SetStartWithWindows(bool on);
bool EnsureSettingsFile();   // true when it was missing (the first start)

}  // namespace phosphor
