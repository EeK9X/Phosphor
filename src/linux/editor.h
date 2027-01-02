#pragma once
// The settings window without its looks: which game is selected, its profiles, the running game, the game list and the
// presets. Every change is sent to the running game and written at once, as "not saved yet" until it is saved or
// undone (profiles.h). No Qt here, so it's tested on its own.

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "../common/control.h"
#include "../common/edit.h"
#include "../common/library.h"
#include "../common/preset.h"
#include "link.h"
#include "store.h"

namespace phosphor::linux_app {

struct PresetEntry {
    std::string path;          // a built-in one: its file name
    Preset preset;
    bool builtIn = false;      // used and exported, not renamed or deleted
};
struct PresetGroup {
    std::string name;          // "Custom" (the person's own), a category, or "Other"
    std::vector<int> items;    // indexes into Presets()
};

class Editor {
public:
    Editor();

    // ---- games
    // Looks at the Running folder: new games join the list, shortcuts pressed in the game are followed. True when
    // something shown changed.
    bool Poll();
    const std::vector<linux_store::ListedGame>& Games() const { return games_; }
    bool HasRunning() const { return running_; }
    const linux_link::GameBlock& Running() const { return block_; }              // while HasRunning
    const linux_store::ListedGame& RunningGame() const { return runningGame_; }
    bool IsRunning(const std::string& exe) const;
    bool FilterOn(const std::string& exe) const;       // as the running game reports it, else its saved setting
    void SetFilter(const std::string& exe, bool on);
    Settings SettingsOf(const std::string& exe) const;
    Profiles BookOf(const std::string& exe) const;     // its profiles
    void Remove(const std::string& exe);               // off the list, with its look

    // ---- the settings being edited; exe "" = the default settings
    void Select(const std::string& exe);
    const std::string& Selected() const { return exe_; }
    bool IsSelected(const std::string& exe) const;     // in any case
    std::string SelectedName() const;
    const Settings& Look() const { return look_; }
    const Profiles& Book() const { return book_; }     // the selected game's profiles; the default settings' one
    SaveBar Bar() const { return SaveBarFor(book_, autosave_); }
    void UseProfile(int profile);                      // 0 Default; an unused one starts from the look now
    void SaveProfile(int profile);
    bool Autosave() const { return autosave_; }
    void SetAutosave(bool on);
    // look: the value belongs to the CRT model, so changing it makes the model Manual.
    // save false: while a slider moves. The game sees it at once, the file is written on release.
    void Change(const Settings& s, bool look, bool save = true);
    void FitDefaults();   // the first start: the look new games get, sized for this screen
    void PickModel(int model);
    Settings Sample(int model) const;                  // what picking a model would give, for its sample picture
    void ResetPage(int page);
    void ResetDefaults();                              // "Reset to defaults": Phosphor's original look
    void Undo();                                       // back to what was last saved

    // "Find" beside Resolution: only while the selected game runs with its filter on.
    bool CanFind() const;
    uint32_t AskLines();                               // the question's number, 0 when it can't be asked
    bool Found(uint32_t id, FoundLines& answer) const; // true once the game answered it
    // The game's "Open settings" shortcut was pressed since the last call.
    bool TakeOpenSettings() { return std::exchange(openSettings_, false); }

    // ---- presets
    std::vector<int> screens;                          // every screen's height: which preset is in use
    int screenHeight = kMaskScreenHeight;              // 0.55: models and library presets size their mask for it
    void ReadPresets();
    const std::vector<PresetEntry>& Presets() const { return presets_; }
    std::vector<PresetGroup> Groups() const;
    int PresetOf(const Settings& s) const;             // the preset this look equals, or -1
    int ActivePreset() const { return PresetOf(look_); }
    void UsePreset(const Preset& p);
    // The person's own preset with this name or file, or -1.
    int FindPreset(const std::string& name) const;
    std::string FreeName(const std::string& name) const;   // "Name (2)" when "Name" is taken
    bool Store(const Preset& p);                       // replaces the one with the same name
    bool Rename(int index, const std::string& name);
    bool Delete(int index);

    // ---- options
    const Hotkeys& Keys() const { return keys_; }
    void SetKeys(const Hotkeys& keys);
    bool OledCare() const { return oledCare_; }
    void SetOledCare(bool on);

    bool SaveFailed() const { return saveFailed_; }   // the data folder can't be written

private:
    Settings Factory() const;                          // FactorySettings with the mask sized for this screen
    void Write();
    void Changed();                                    // after a change: Autosave, the file and the game
    void Send(const std::string& exe, const Settings& s);
    void StepPreset(int steps);

    ControlBlock* control_ = nullptr;
    std::vector<linux_store::ListedGame> games_;
    bool running_ = false, openSettings_ = false;
    uint32_t asked_ = 0;
    std::string runningFile_;
    linux_link::GameBlock block_{};
    linux_store::ListedGame runningGame_;

    std::string exe_;
    Profiles book_;
    Settings& look_ = book_.live;
    bool autosave_ = false, saveFailed_ = false;
    std::map<std::string, Settings> custom_;           // Manual values from before a model was picked, by game
    std::map<std::string, GameTypeBefore> gameType_;
    std::vector<PresetEntry> presets_;
    Hotkeys keys_;
    bool oledCare_ = true;
};

}  // namespace phosphor::linux_app
