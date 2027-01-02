#pragma once
// Control block: how the Phosphor app talks to the layer inside running games.
//
// Windows: a named shared-memory block (ControlName) created by Phosphor.exe. The name holds the layout version: a game
// that runs through an update keeps the old block alive, and the new app and new games must not end up in it.
// The app writes a game's settings here whenever they change (sliders apply while they move), then bumps
// `generation`. The layer reads `generation` once per present (one memory read) and copies the settings
// when it changes, so there is no file access in the game's present path.
// Linux: the same block in a file both map (src/linux/link.h); guiWindow stays 0.
// `guiWindow` is the app's window: the layer posts kMsgGameEvent to it when it starts, once a second
// while it runs, and after a hotkey, so the app updates without polling.

#include <cstdint>
#include <cstring>
#include <string>

#include "settings.h"

namespace phosphor {

constexpr uint32_t kControlMagic = 0x54434850;   // 'PHCT'
constexpr uint32_t kControlVersion = 19;
inline std::wstring ControlName() { return L"Local\\PhosphorControl-" + std::to_wstring(kControlVersion); }
constexpr unsigned kMsgGameEvent = 0x8000 + 0x50;   // WM_APP + 0x50; wParam = game pid, lParam = GameEvent
// App -> phosphor_screen.exe's window: wParam = the old game to filter through the screen copy, 0 for none (0.43).
constexpr unsigned kMsgScreenGame = 0x8000 + 0x51;

// kEventPresetPrev / kEventPresetNext (0.37): the in-game preset shortcuts; the app applies the preset.
// kEventSettings (0.54): the shortcut that opens the app over the game. kEventFound: the answer to findId is in the status block.
enum GameEvent : int { kEventStarted = 1, kEventTick = 2, kEventHotkey = 3, kEventPresetPrev = 5, kEventPresetNext = 6, kEventSettings = 7, kEventFound = 8, kEventLines = 9, kEventOverlay = 10, kEventNextProfile = 11 };
// kEventOverlay, kEventNextProfile (0.58): the shortcuts for Filter Overlay and the game's next profile.
// kEventLines (0.56): the shortcuts for more or fewer lines; how many goes with it, above the event's number.
inline int LinesEvent(int steps) { return kEventLines | (int)((unsigned)steps << 16); }
inline int EventSteps(int event) { return event >> 16; }

struct LiveSettings {             // fixed-size copy of phosphor::Settings
    uint32_t enabled;
    int32_t  model;
    int32_t  sourceLines;
    int32_t  sourceWidth;
    int32_t  aspect;
    uint32_t evenLines;
    uint32_t decimateX;
    uint32_t lineAverage;
    float    scanStrength;
    float    beamMin;
    float    beamMax;
    int32_t  mask;
    int32_t  maskSize;
    uint32_t maskBgr;
    float    maskStrength;
    float    maskHighlights;
    float    blur;
    float    glow;
    int32_t  cable;
    float    ringing;
    float    gamma;
    float    temperature;
    float    saturation;
    int32_t  phosphors;
    float    brightness;
    float    curve;               // version 4
    int32_t  curveType;           // version 5: tube and bezel
    float    convergence;
    int32_t  bezel;
    float    bezelSize;
    float    bezelReflect;
    float    bezelGlow;
    uint32_t bezelExtended;
    uint32_t modelShape;
    float    blackLevel;          // version 6: black level, video levels, vertical game
    int32_t  videoLevels;
    uint32_t verticalGame;
    uint32_t hdrOutput;           // version 7: HDR output
    int32_t  composite;           // version 8: real composite
    int32_t  baseModel;           // version 9: model the values came from, bezel color, picture fits the bezel
    int32_t  bezelColor;
    uint32_t bezelFit;
    uint32_t maskSoft;            // version 10: soft grille stripes in highlights
    int32_t  hdrGame;             // version 13: games in their own HDR, corner focus
    float    hdrWhite;
    float    cornerFocus;
    uint32_t interlaced;          // version 14: 480i
    uint32_t ditherBlend;         // version 15: dither blending
    uint32_t autoLines;           // version 18: the lines follow the game
};

// Settings <-> LiveSettings (the app writes, the game reads).
inline LiveSettings ToLive(const Settings& s) {
    LiveSettings l{};
    l.enabled = s.enabledAtStart; l.model = s.model; l.sourceLines = s.sourceLines; l.sourceWidth = s.sourceWidth;
    l.aspect = s.aspect; l.evenLines = s.evenLines; l.decimateX = s.decimateX; l.lineAverage = s.lineAverage;
    l.scanStrength = s.scanStrength; l.beamMin = s.beamMin; l.beamMax = s.beamMax; l.mask = s.mask;
    l.maskSize = s.maskSize; l.maskBgr = s.maskBgr; l.maskStrength = s.maskStrength; l.maskHighlights = s.maskHighlights;
    l.blur = s.blur; l.glow = s.glow; l.cable = s.cable; l.ringing = s.ringing; l.gamma = s.gamma;
    l.temperature = s.temperature; l.saturation = s.saturation; l.phosphors = s.phosphors; l.brightness = s.brightness;
    l.curve = s.curve; l.curveType = s.curveType; l.convergence = s.convergence; l.bezel = s.bezel;
    l.bezelSize = s.bezelSize; l.bezelReflect = s.bezelReflect; l.bezelGlow = s.bezelGlow;
    l.bezelExtended = s.bezelExtended; l.modelShape = s.modelShape;
    l.blackLevel = s.blackLevel; l.videoLevels = s.videoLevels; l.verticalGame = s.verticalGame; l.hdrOutput = s.hdrOutput;
    l.composite = s.composite;
    l.baseModel = s.baseModel; l.bezelColor = s.bezelColor; l.bezelFit = s.bezelFit;
    l.maskSoft = s.maskSoft;
    l.hdrGame = s.hdrGame; l.hdrWhite = s.hdrWhite; l.cornerFocus = s.cornerFocus;
    l.interlaced = s.interlaced;
    l.ditherBlend = s.ditherBlend;
    l.autoLines = s.autoLines;
    return l;
}
inline Settings FromLive(const LiveSettings& l) {
    Settings s;
    s.enabledAtStart = l.enabled != 0; s.model = l.model; s.sourceLines = l.sourceLines; s.sourceWidth = l.sourceWidth;
    s.aspect = l.aspect; s.evenLines = l.evenLines != 0; s.decimateX = l.decimateX != 0; s.lineAverage = l.lineAverage != 0;
    s.scanStrength = l.scanStrength; s.beamMin = l.beamMin; s.beamMax = l.beamMax; s.mask = l.mask;
    s.maskSize = l.maskSize; s.maskBgr = l.maskBgr != 0; s.maskStrength = l.maskStrength; s.maskHighlights = l.maskHighlights;
    s.blur = l.blur; s.glow = l.glow; s.cable = l.cable; s.ringing = l.ringing; s.gamma = l.gamma;
    s.temperature = l.temperature; s.saturation = l.saturation; s.phosphors = l.phosphors; s.brightness = l.brightness;
    s.curve = l.curve; s.curveType = l.curveType; s.convergence = l.convergence; s.bezel = l.bezel;
    s.bezelSize = l.bezelSize; s.bezelReflect = l.bezelReflect; s.bezelGlow = l.bezelGlow;
    s.bezelExtended = l.bezelExtended != 0; s.modelShape = l.modelShape != 0;
    s.blackLevel = l.blackLevel; s.videoLevels = l.videoLevels; s.verticalGame = l.verticalGame != 0; s.hdrOutput = l.hdrOutput != 0;
    s.composite = l.composite;
    s.baseModel = l.baseModel; s.bezelColor = l.bezelColor; s.bezelFit = l.bezelFit != 0;
    s.maskSoft = l.maskSoft != 0;
    s.hdrGame = l.hdrGame; s.hdrWhite = l.hdrWhite; s.cornerFocus = l.cornerFocus;
    s.interlaced = l.interlaced != 0;
    s.ditherBlend = l.ditherBlend != 0;
    s.autoLines = l.autoLines != 0;
    return s;
}

struct ControlBlock {
    uint32_t magic;
    uint32_t version;
    uint64_t guiWindow;           // HWND of Phosphor.exe, 0 when it is closed
    uint32_t sequence;            // odd while the app writes; see status.h for the same scheme
    uint32_t generation;          // bumped after every change
    char     exe[128];            // lower-case exe name the settings are for; empty = defaults changed (re-read the file)
    LiveSettings settings;
    // version 2: in-game shortcuts (settings.h Hotkeys packing), sent with every change
    uint32_t hotkeyToggle;
    uint32_t hotkeyMask;
    uint32_t hotkeyReload;
    // version 4: OLED pixel shift (phosphor.ini [app] oled_care), the same for every game
    uint32_t oledCare;
    // 0.48: the process number of a game the app found anti-cheat in. The filter stops there until the game ends.
    // (Version 8 to 0.47: another use, in blocks with another name.)
    uint32_t stayOutOf;
    // version 11: the preset shortcuts (0 = none)
    uint32_t hotkeyPresetPrev;
    uint32_t hotkeyPresetNext;
    uint32_t hotkeyCompare;       // version 12: hold to see the game without the filter
    // version 16: opens the app over the game; "Find" next to Resolution: a new number asks the game findPid to look
    uint32_t hotkeySettings;
    uint32_t findPid;
    uint32_t findId;
    uint32_t hotkeyMoreLines, hotkeyFewerLines;   // version 17: the resolution's lines
    uint32_t hotkeyOverlay, hotkeyNextProfile;    // version 19
};

// Asks a running game how many lines it draws. id: any number not used before; the answer carries it (status.h).
inline void AskLines(ControlBlock* c, uint32_t pid, uint32_t id) {
    c->findPid = pid;
    __atomic_store_n(&c->findId, id, __ATOMIC_RELEASE);
}

// Sends settings to running games: exe = a game's lower-case file name, "video" for every listed video player, or
// empty for the defaults (they go through the settings file, written first).
inline void WriteControl(ControlBlock* c, const std::string& exe, const Settings& s, const Hotkeys& keys, bool oledCare) {
    __atomic_fetch_add(&c->sequence, 1u, __ATOMIC_ACQ_REL);
    std::memset(c->exe, 0, sizeof(c->exe));
    std::strncpy(c->exe, exe.c_str(), sizeof(c->exe) - 1);
    c->settings = ToLive(s);
    c->hotkeyToggle = keys.toggle;
    c->hotkeyMask = keys.mask;
    c->hotkeyReload = keys.reload;
    c->hotkeyPresetPrev = keys.presetPrev;
    c->hotkeyPresetNext = keys.presetNext;
    c->hotkeyCompare = keys.compare;
    c->hotkeySettings = keys.settings;
    c->hotkeyMoreLines = keys.moreLines;
    c->hotkeyFewerLines = keys.fewerLines;
    c->hotkeyOverlay = keys.overlay;
    c->hotkeyNextProfile = keys.nextProfile;
    c->oledCare = oledCare ? 1u : 0u;
    __atomic_fetch_add(&c->sequence, 1u, __ATOMIC_ACQ_REL);
    __atomic_fetch_add(&c->generation, 1u, __ATOMIC_ACQ_REL);
}

}  // namespace phosphor
