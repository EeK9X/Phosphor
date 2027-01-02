// The main window's controls by number, and how the UI tests (tests/uidrive.cpp) find them wherever the layout puts them.
#pragma once

#include <windows.h>

namespace phosphor {

enum WidgetId : int {
    W_NONE = -1,
    W_TAB_GAMES = 1,   // the tabs: W_TAB_GAMES + g_tab
    W_TAB_FILTER,
    W_TAB_OPTIONS,
    W_TAB_KEYS,
    W_TAB_VIDEOS,

    W_NOW,             // Games: the running game's row, its switch and profiles
    W_NOW_ON,
    W_NOW_PROFILE,
    W_NOW_STATUS,      // tooltip only
    W_IGNORE,
    W_REPORT,
    W_LEARN_START,
    W_TRY,             // the suggested preset
    W_NOT_NOW,
    W_SORT,
    W_ADD,
    W_REMOVE,
    W_OPEN_CRT,
    W_IGNORED,
    W_UPDATE,

    W_VID_PLAYERS,     // Videos
    W_VID_SCREEN,
    W_VID_ADD,
    W_VID_REMOVE,
    W_VID_LOOK,
    W_VID_MPV,

    W_GAME_PICK,       // CRT filter
    W_FILTER,
    W_OVERLAY,
    W_LOOKS,           // CRT models | Presets
    W_BROWSE,
    W_SAMPLE,          // tooltip only
    W_HDR,
    W_MODEL_SHAPE,
    W_PAGE,
    W_LINES,
    W_FIND,
    W_CONTENT,
    W_SHAPE,
    W_EVEN,
    W_SCAN,
    W_HDR_MODE,
    W_LEARN_HDR,
    W_MASK,
    W_MASKSIZE,
    W_MASKSTR,
    W_HIGHLIGHT,
    W_MASK_SOFT,
    W_TATE,
    W_CABLE,
    W_RING,
    W_BLUR,
    W_GLOW,
    W_DITHER,
    W_LEARN_DITHER,
    W_COMPOSITE,
    W_GAMMA,
    W_TEMP,
    W_SAT,
    W_PHOS,
    W_BRIGHT,
    W_HDR_WHITE,
    W_CURVE,
    W_CURVETYPE,
    W_CONVERGE,
    W_FOCUS,
    W_BLACK,
    W_LEVELS,
    W_BEZEL,
    W_BEZEL_COLOR,
    W_BEZEL_EXT,
    W_BEZEL_SIZE,
    W_BEZEL_REFL,
    W_BEZEL_GLOW,
    W_PAGE_RESET,
    W_PROFILE,
    W_RESET,
    W_UNDO,
    W_SAVE,

    W_KEY_SETTINGS,    // Shortcuts
    W_KEY_OVERLAY,
    W_KEY_TOGGLE,
    W_KEY_COMPARE,
    W_KEY_RELOAD,
    W_KEY_PROFILE,
    W_KEY_PRESET_PREV,
    W_KEY_PRESET_NEXT,
    W_KEY_MASK,
    W_KEY_MORE_LINES,
    W_KEY_FEWER_LINES,
    W_KEY_RESET,

    W_OPT_CLOSE,       // Options
    W_OPT_OLED,
    W_OPT_VIDEOS,
    W_OPT_AUTOSAVE,
    W_OPT_OLDGAMES,
    W_OPT_STARTUP,
    W_OPT_TRAYSTART,
    W_OPT_THEME,
    W_OPT_TEXTSIZE,
    W_WIN_RESET,
    W_UPD_CHANNEL,
    W_UPD_AUTO,
    W_PROF_OPEN,
    W_PROF_CHANGE,
    W_ABOUT,           // tooltip only
    W_GUIDE,
    W_SOURCE,
    W_LICENSE,
    W_SUPPORT,
    W_CREDITS,
    W_UNINSTALL,

    W_ROW = 1000,          // + index in Rows() (0 = the default settings)
    W_ROW_ON = 2000,
    W_ROW_PROFILE = 3000,
    W_VID_ROW = 4000,      // + listed player or app
    W_VID_SUGGEST = 4200,  // + suggested one
    W_MODEL = 4400,        // + CRT model
    W_PRESET_GROUP = 4500, // + index in PresetGroups()
    W_SUGGESTED = 4599,    // the suggested preset, above the groups
    W_PRESET = 5000,       // + index in Presets()
};

// Sent to the main window: wParam is a WidgetId, lParam what to tell about it. 0 when the page doesn't show it.
//   0: bits: 1 shown, 2 enabled, 4 on; from bit 8 its selected choice, counted from 1
//   1: its left and right edge, 2: its top and bottom, 3 and up: the left and right edge of its choice 0, 1 and so on
// Client pixels, two in one value (MAKELONG).
constexpr UINT kMsgWidget = WM_APP + 0x70;

}  // namespace phosphor
