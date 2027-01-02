#pragma once
// Two ways to choose among many presets (0.37):
//   Browse presets: a window with the groups on the left, a list with small sample pictures, the selected preset with its
//   picture and buttons on the right, and the buttons that add presets on top. Looking never changes a game: Use does.
//   Filter Overlay: the main window steps aside and a small panel at the bottom left of the game's screen lists presets
//   or CRT models. Picking one applies it live, so the game shows it; Save saves the profile, Undo goes back.
//   Pointing at an item never applies it, and arrow keys apply only once the selection rests (no fast flashing).
//
// Both are modal, follow the app's dialog colors and the monitor's scale, and copy their text on WM_COPY (tests).
// Tests press buttons with WM_COMMAND and the ids below.

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace phosphor {

// One preset or CRT model in a list.
struct PickEntry {
    std::wstring key;           // the same after the list is read again (a preset's file)
    std::wstring title;         // in the list: a preset's name without its category
    std::wstring name;          // over the large picture: the full name
    std::wstring description;
    std::wstring byline;        // muted line under the name: "Console", "Custom · by A friend"
    bool own = false;           // one of the person's own: can be renamed and deleted
    bool inUse = false;
};
struct PickGroup {
    std::wstring name;          // "Custom", "TV", ...
    std::vector<int> entries;   // indexes into the entry list
};
// Fills out with an entry's sample picture: w x h pixels, top-down rows, 0x00RRGGBB.
using PickRender = std::function<void(int entry, int w, int h, std::vector<unsigned>& out)>;

// The buttons, also the action the host is asked for.
enum {
    kBrowseUse = 470, kBrowseAdd, kBrowseImport, kBrowsePaste, kBrowseExport, kBrowseCopy, kBrowseRename, kBrowseDelete,
    kBrowseDrop,           // a .phosphor file was dropped on the window
    kBrowseAll = 480,      // the "All" group; kBrowseAll + 1 + n: group n
    kBrowseFirst = 600,    // kBrowseFirst + entry: select that entry
};
constexpr int kBrowseUsed = -2;
struct BrowseHost {
    std::vector<PickEntry> entries;
    std::vector<PickGroup> groups;
    PickRender render;
    std::wstring footnote;    // "For <game>"
    // One of the actions above (not Use) over `window`. The list may change: the host then fills entries and groups
    // again and returns the entry to select. -1: as it was. kBrowseUsed: the preset is in use now, the window closes.
    std::function<int(HWND window, int action, int entry, const std::wstring& file)> act;
};
// Returns the entry to use, or -1. startGroup -1 = All.
int BrowsePresets(HWND owner, BrowseHost& host, int startGroup, int startEntry);

enum {
    kPickSave = 490, kPickUndo, kPickPresets, kPickModels, kPickPrevGroup, kPickNextGroup, kPickLeave,
    kPickFirst = 700,      // kPickFirst + n: pick the n-th item of the list shown (applies it)
};
struct PickerHost {
    std::wstring target;                  // "<game> · Profile 1"
    std::vector<PickEntry> presets;
    std::vector<PickGroup> groups;        // of presets
    std::vector<PickEntry> models;
    PickRender renderPreset, renderModel;
    std::function<void(bool model, int entry)> apply;   // live: the game shows it
    std::function<void()> undo;           // back to the look from before the panel opened
    std::function<bool(UINT vk)> closes;  // the shortcut that opened the panel was pressed in it
    std::function<bool(bool save)> backToGame;   // when the panel closes: the game comes to the front, owner behind it; false: no game
    HWND screenOf = nullptr;              // the panel opens on this window's screen (the game's), else the owner's
    bool startModels = false;
    int startGroup = 0, startEntry = -1;
};
enum class PickResult { Undone, Saved, Kept };   // Kept: closed for the main window, the look stays as it is
// Hides owner, shows the panel, and shows owner again when it closes.
PickResult FilterOverlay(HWND owner, PickerHost& host);
// Closes the panel and keeps the picks. toOwner: for when owner is shown again with the panel still open.
void ClosePicker(bool toOwner = true);
bool PickerOpen();
// In front of every other program, also of a game whose shortcut asked for it.
void BringToFront(HWND window);

}  // namespace phosphor
