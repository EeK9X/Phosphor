#pragma once
// Rules for changing settings that the Windows app and the Linux window share.
#include "settings.h"

namespace phosphor {

// Look values: what a CRT model sets (mask, beam, signal, color), plus what changes how the sample looks.
bool SameLook(const Settings& a, const Settings& b);
// shape: also the tube and bezel values a model sets when "Tube and bezel" is on.
bool SameSettings(const Settings& a, const Settings& b, bool shape);
// Every value the settings pages show: a model pick, preset or page reset that changes none of them does nothing.
bool SamePageValues(const Settings& a, const Settings& b);
void CopyLook(const Settings& from, Settings& to);

// A PC monitor shows a PC mode: picking it for a game still on a TV line count moves the game to VGA 320 x 200, the
// usual DOS mode, drawn as pixel art. Picking a TV model for a game on a PC mode moves it back to 240p if Phosphor doesn't know its earlier resolution (0.23). Both are
// part of the pick, so Undo reverts them. The video look keeps its TV line counts: don't call it there. Leaving the PC
// monitor for a TV model puts the Game type (0.31) and the resolution (0.53) back as they were before it (Game type is unchanged if
// Phosphor doesn't know, as after a restart).
struct GameTypeBefore {
    bool known = false, pixelArt = false;
    int lines = 0, width = 0;
    bool interlaced = false, autoLines = false;
};
void ModelResolution(Settings& s, int model, GameTypeBefore& before);

// Japanese TVs came with a bluish 9300 K white: picking them moves White point there, and leaving them brings back the
// white point from before (this session; else the 6500 K standard) if it is still 9300 K.
void SetPhosphors(Settings& s, int phosphors);

// "Find" beside Resolution (0.54): what the game's answer says, and using it. A picture between black bars also needs a
// Shape that finds the bars: Auto, unless it is already Auto or Stretch to 4:3.
struct FoundLines {
    int lines = 0, finer = 0;   // lines 0: it couldn't tell
    bool bars = false;
    int width = 0;              // 0: the picture's shape gives it, or it couldn't tell (0.57)
};
std::string FoundSize(const FoundLines& f);      // "217 lines", or "256 \u00d7 224" with a width of its own
bool FoundNeedsAuto(const Settings& s, const FoundLines& f);
std::string FoundText(const Settings& s, const FoundLines& f);
void UseFound(Settings& s, const FoundLines& f);

// "Reset <page>": the page's values from `base`; the model follows when the look is `base`'s again.
void ResetPageValues(Settings& s, int page, const Settings& base);

}  // namespace phosphor
