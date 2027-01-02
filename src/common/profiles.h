#pragma once
// Saved profiles and unsaved changes (0.58), shared by the Windows app and the Linux window.
//
// A game uses the default settings or one of its own three profiles. A change shows in the game at once and stays
// "Not saved yet" until it is saved or undone, also while Phosphor is closed.
//
// A game's file, Profiles\<exe>.ini, missing for a game that uses the default settings and has nothing of its own:
//   [game]       profile=0 (Default) to 3: the one in use. before=: the one to go back to from a profile that isn't saved.
//                enabled_at_start: the game's Filter switch, whatever profile is in use.
//   [profile]    the look the filter draws (the only part it reads, with enabled_at_start): the profile in use with its
//                unsaved changes. Missing while the game uses the default settings as they are.
//   [saved 1]    to [saved 3]: the profiles as last saved.
//   [unsaved 0]  to [unsaved 3]: unsaved changes of the ones that aren't in use.
// A file from before 0.58 has [profile] alone: that is profile 1, saved.
//
// The default settings and the video look are [default] and [video] in phosphor.ini, with [default saved] and
// [video saved] beside them while there are unsaved changes.
#include <string>

#include "settings.h"

namespace phosphor {

constexpr int kProfiles = 3;

// Every value of a look is the same (not the Filter switch).
bool SameProfile(const Settings& a, const Settings& b);

struct Profiles {
    bool shared = false;                 // the default settings or the video look: one look, always profile 1
    int active = 0;                      // 0 Default, 1 to 3
    int before = 0;                      // while `active` isn't saved yet: the one it was started from
    Settings live;                       // the look now; live.enabledAtStart is the Filter switch
    bool has[kProfiles + 1] = {true, false, false, false};
    Settings saved[kProfiles + 1];       // [0] the default settings
    bool parked[kProfiles + 1] = {};
    Settings unsaved[kProfiles + 1];     // changes of a profile that isn't in use

    bool Empty() const { return !has[active]; }   // "Add" was pressed and nothing saved yet
    bool Changed() const;                // not as last saved
    bool CanUndo() const { return Changed() || hasBase_; }
    bool NeedsSave() const { return Empty() || Changed(); }
    int FreeSlot() const;                // the first unused profile, or 0
    int Count() const;                   // saved profiles
    int SaveSlot() const { return active ? active : FreeSlot(); }   // where Save goes; 0: all three are in use

    void Use(int profile);               // keeps unsaved changes; an unused one starts from the look now
    void Leave();                        // an unused profile without changes goes back to the one before
    void Save(int profile);              // the look now becomes that profile, and the one in use
    void AutoSave();                     // with Autosave, after each change: saves it, and Undo still goes back
    void Undo();
    void SetDefaults(const Settings& defaults);   // they changed: a game on Default follows
    // The next one for the shortcut: the saved profiles in turn, with Default when there is only one.
    int Next() const;
    bool Nothing() const;                // a game that needs no file (besides its Filter switch)

private:
    Settings started_;                   // the look an unused profile was started from
    Settings base_;                      // the look before the changes Autosave saved
    bool hasBase_ = false;
};

// defaults: what Default means for this game: the default settings, or for a console in RetroArch the emulator's look.
Profiles ParseProfiles(const std::string& text, const Settings& defaults);
std::string ProfilesText(const Profiles& p, const std::string& exe, const char* lineEnd);
// The default settings or the video look: live, and as last saved.
Profiles SharedProfiles(const Settings& live, const Settings& saved);

// What the box under the settings shows.
struct SaveBar {
    const wchar_t* status = L"";   // "Saved", "Not saved yet" or nothing
    bool waiting = false;          // not saved: the status in the ordinary text color, Save blue
    bool canUndo = false;
    bool showSave = true;          // not with Autosave, where there is nothing to press
    bool canSave = false;
    std::wstring save;             // "Save profile 2", "Save"
};
SaveBar SaveBarFor(const Profiles& p, bool autosave);
// A change to this one saves itself. Changes on Default, and a profile not saved yet, wait for Save.
bool SavesItself(const Profiles& p, bool autosave);

}  // namespace phosphor
