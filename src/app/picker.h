#pragma once
// Two ways to choose among many presets (0.37):
//   Browse presets: a window with the groups on the left, a search box, a list with small sample pictures and a large
//   picture of the selected preset. Nothing changes until Use (looking never changes a game).
//   Pick over the game: the main window steps aside and a small panel at the bottom left of the game's screen lists
//   presets or CRT models. Picking one applies it live, so the game shows it; Keep keeps it, Undo goes back.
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
    std::wstring byline;        // small line under the name: "Downloaded · by Phosphor", "Your preset"
    bool inUse = false;
};
struct PickGroup {
    std::wstring name;          // "Yours", "TV", ...
    std::vector<int> entries;   // indexes into the entry list
};
// Fills out with an entry's sample picture: w x h pixels, top-down rows, 0x00RRGGBB.
using PickRender = std::function<void(int entry, int w, int h, std::vector<unsigned>& out)>;

enum {
    kBrowseUse = 470, kBrowseMore, kBrowseFolder,
    kBrowseAll = 480,      // the "All" group; kBrowseAll + 1 + n: group n
    kBrowseFirst = 600,    // kBrowseFirst + entry: select that entry
};
struct BrowseHost {
    std::vector<PickEntry> entries;
    std::vector<PickGroup> groups;
    PickRender render;
    std::wstring footnote;    // under the list: which game Use applies to, and what a look for new presets found
    HWND window = nullptr;    // while the list is open, to repaint a changed footnote
    // More...: the preset's own dialog (export, copy, rename, remove) over `window`. True when the preset was used
    // there (Browse closes). The list may change: the host then fills entries and groups again.
    std::function<bool(HWND window, int entry)> more;
    std::function<void()> openFolder;
};
// Returns the entry to use, or -1. startGroup -1 = All.
int BrowsePresets(HWND owner, BrowseHost& host, int startGroup, int startEntry);

enum {
    kPickKeep = 490, kPickUndo, kPickPresets, kPickModels, kPickPrevGroup, kPickNextGroup,
    kPickFirst = 700,      // kPickFirst + n: pick the n-th item of the list shown (applies it)
};
struct PickerHost {
    std::wstring target;                  // the game or app the picks apply to
    std::vector<PickEntry> presets;
    std::vector<PickGroup> groups;        // of presets
    std::vector<PickEntry> models;
    PickRender renderPreset, renderModel;
    std::function<void(bool model, int entry)> apply;   // live: the game shows it
    std::function<void()> undo;           // back to the look from before the panel opened
    std::function<bool(bool kept)> backToGame;   // when the panel closes: the game comes to the front, owner behind it; false: no game
    HWND screenOf = nullptr;              // the panel opens on this window's screen (the game's), else the owner's
    bool startModels = false;
    int startGroup = 0, startEntry = -1;
};
// Hides owner, shows the panel, and shows owner again when it closes. True: kept; false: undone.
bool PickOverGame(HWND owner, PickerHost& host);
// For when owner is shown again with the panel still open: closes it, keeps the picks and lets owner come to the front.
void ClosePicker();
bool PickerOpen();

}  // namespace phosphor
