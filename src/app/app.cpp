// Phosphor app: picks the games Phosphor is on for and changes the filter's settings, live.
//
// Open it before or after starting a game. It finds the running game by itself: when the app opens or comes
// to the front, when another window comes to the front, and when the filter inside a game reports in.
// A timer looks again at a program in front that is still starting (OnFrontTimer). A running game with the filter
// sends a message once a second, which refreshes the status line.
//
// Vulkan games load the filter through the Vulkan loader (games.h). Direct3D 12 to 9 and OpenGL games on the
// list get phosphor_dx.dll (phosphor_dx32.dll for 32-bit games) from the app when it sees them (inject.h), so for
// those the app must be open while they run.
//
//   Phosphor.exe               open the app
//   Phosphor.exe --hdr-guard <pid>   started by Phosphor while it holds Windows HDR on (StartHdrGuard)
//   Phosphor.exe --uninstall   remove Phosphor's registration from Windows

#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <objidl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "../common/control.h"
#include "../common/edit.h"
#include "../common/look.h"
#include "../common/sample.h"
#include "../common/library.h"
#include "../common/mpv_shader.h"
#include "../common/preset.h"
#include "../common/report.h"
#include "../common/settings.h"
#include "../common/suggest.h"
#include "../common/system_dll.h"
#include "../common/uifont.h"
#include "../common/version.h"
#include "../layer/status.h"
#include "anticheat.h"
#include "detect.h"
#include "pc_info.h"
#include "windows_hdr.h"
#include "games.h"
#include "textsize.h"
#include "inject.h"
#include "install.h"
#include "dialog.h"
#include "draw.h"
#include "picker.h"
#include "tip.h"
#include "update.h"
#include "suggest_builtin.h"

#include <memory>

using namespace phosphor;

namespace {

const wchar_t* kClass = L"PhosphorMainWindow";
const wchar_t* kTitle = L"Phosphor " PHOSPHOR_FULL_VERSION_WSTRING;   // the version shows in the title bar
constexpr UINT kMsgProcessExit = WM_APP + 0x51;
constexpr UINT kMsgUpdate = WM_APP + 0x61;   // lParam: UpdateResult* from update.cpp
constexpr UINT kMsgQuit = WM_APP + 0x62;     // from Phosphor.exe --uninstall: quit (not just hide in the tray)

// ---------------------------------------------------------------- theme
// Dark (Flatline's palette, the default), Light, or follow Windows' app mode. SetTheme fills these.

namespace col {
COLORREF page, surface, hover, pressed, text, muted, disabled, border, divider, selected, accent, accentFill, onAccent,
    ok, warn, bad;
}  // namespace col

enum Theme { kThemeDark = 0, kThemeLight = 1, kThemeSystem = 2 };
int g_theme = kThemeDark;
bool g_dark = true;

bool WindowsUsesLightApps() {
    DWORD v = 0, size = sizeof(v);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS && v != 0;
}

void SetPalette(bool dark) {
    g_dark = dark;
    using namespace col;
    if (dark) {
        page = RGB(30, 33, 39); surface = RGB(40, 44, 52); hover = RGB(50, 55, 65); pressed = RGB(34, 38, 45);
        text = RGB(238, 241, 245); muted = RGB(166, 174, 187); disabled = RGB(122, 129, 140);   // 3.5:1 on surface
        border = RGB(118, 127, 141);   // 3:1 against page and surface
        divider = RGB(56, 61, 72); selected = RGB(58, 66, 82); accent = RGB(74, 166, 255);
        accentFill = RGB(36, 113, 204);   // white text on it: 4.9:1
        onAccent = RGB(255, 255, 255); ok = RGB(71, 201, 120); warn = RGB(245, 194, 66);
        bad = RGB(245, 120, 120);         // 5.2:1 on surface
    } else {
        page = RGB(243, 244, 247); surface = RGB(255, 255, 255); hover = RGB(232, 235, 240); pressed = RGB(220, 224, 230);
        text = RGB(24, 28, 34); muted = RGB(84, 91, 103);   // 6.6:1 on surface
        disabled = RGB(128, 134, 144);   // 3.6:1 on surface
        border = RGB(128, 136, 150);   // 3.6:1 against surface
        divider = RGB(220, 224, 231); selected = RGB(214, 226, 245); accent = RGB(0, 103, 201);
        accentFill = RGB(0, 103, 201);    // white text on it: 5.6:1
        onAccent = RGB(255, 255, 255); ok = RGB(22, 128, 62); warn = RGB(150, 98, 0);
        bad = RGB(190, 36, 36);
    }
}

// Popup menus (the tray menu) follow the theme through uxtheme's app mode (ordinal 135, Windows 10 1903 and later).
void SetMenuTheme(bool dark) {
    if (HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        using SetMode = int(WINAPI*)(int);
        using Flush = void(WINAPI*)();
        if (auto set = (SetMode)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(135))) set(dark ? 2 : 3);   // force dark / light
        if (auto flush = (Flush)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(136))) flush();
    }
}

void ApplyTheme(HWND hwnd) {
    SetPalette(g_theme == kThemeSystem ? !WindowsUsesLightApps() : g_theme != kThemeLight);
    SetMenuTheme(g_dark);
    {
        using namespace col;
        SetDialogPalette({g_dark, page, surface, hover, text, muted, border, divider, accent, accentFill, onAccent, ok, warn, bad, selected});
    }
    if (!hwnd) return;
    BOOL dark = g_dark;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    COLORREF caption = BehindDialog(hwnd, col::page);
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    InvalidateRect(hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- layout (in DIPs, scaled at paint time)

constexpr float kWidth = 720, kHeight = 604;   // the page at 100% text size, tabs included
constexpr float kMargin = 24;
constexpr float kNavH = 44;              // tab strip at the top, divider under it
constexpr float kButtonH = 32;
constexpr float kGrip = 16;              // resize grip in the bottom-right corner
constexpr float kMinZoom = 0.6f;   // dragging the window edge goes no lower (the smallest text size, 70%, is above it)
constexpr float kPad = 16;               // inside a card, its border included
constexpr float kLearnGap = 12;          // before "Learn more"

// Options, Shortcuts: two columns of cards
constexpr float kColW = (kWidth - 2 * kMargin - 16) / 2;   // 328
constexpr float kLeftX = kMargin;
constexpr float kRightX = kMargin + kColW + 16;            // 368

// Games and Videos: one card with the running game (or the switches) on top, a list, and a row of buttons.
constexpr float kListCardY = 16, kListCardH = 471;
constexpr float kInLeft = kMargin + 17, kInRight = kWidth - kMargin - kPad;   // 41, 680: what is in the rows
constexpr float kTopRowH = 72, kHeaderH = 45, kRowH = 44;
constexpr float kListButtonsY = kListCardY + kListCardH - 12 - kButtonH;   // 443
constexpr float kListEnd = kListButtonsY - 12;                             // 431, the line above the buttons
constexpr float kNameW = 216, kRowSwitchW = 68;                            // a row's columns
constexpr float kMiniW = 32;                                               // one profile in a row

// CRT filter: the models or presets on the left, the settings on the right, and under both the box that saves.
constexpr float kBarY = 496, kBarH = 48, kBarFoot = 64;   // kBarFoot: its height while the page scrolls under it
constexpr float kPanelY = 64, kPanelH = 420;
constexpr float kLookX = kMargin, kLookW = 240, kLookInX = kLookX + kPad, kLookInW = kLookW - 2 * kPad;   // 40, 208
constexpr float kItemH = 32, kLookListY = 112, kPresetListH = 192;
constexpr float kSampleY = 352, kSampleH = 58, kSampleInsetW = 64, kSampleGap = 6, kSampleNameH = 20;
constexpr float kSetX = kLookX + kLookW + 12, kSetW = kWidth - kMargin - kSetX;   // 276, 420
constexpr float kSetRowsY = 120, kSetRowH = 50;
// Names take 1 to 3 words and one column of controls starts right after the longest, on all six pages (EeK, 2026-12-29).
constexpr float kSetLabelX = kSetX + kPad, kSetCtrlX = kSetLabelX + 111, kSetCtrlW = kSetX + kSetW - kPad - kSetCtrlX;   // 292, 403, 277
constexpr float kSliderValueW = 52;
constexpr float kSliderW = kSetCtrlW - kSliderValueW;
constexpr float kFindW = 76;             // "Find" beside Resolution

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

// kRow: a line of a list. kItem: a CRT model or preset. kGroup: opens and closes presets. kFold: a line with an arrow.
enum Kind { kSwitch, kSegmented, kSlider, kButton, kRow, kTab, kKeyBox, kDropdown, kItem, kGroup, kFold, kLink, kCheck };
enum Style { kPlain, kPrimary, kDanger };

// The layout makes everything a page shows: what can be pressed (Widget), texts and shapes. Painting only draws them.
// layer: drawn and clicked in this order, the highest on top: the page, a group's heading that stays in view, the save
// box while the page scrolls under it. list: the scrolling list it is in, or -1.
struct Widget {
    int id;
    Kind kind;
    RECT rc;
    std::wstring text;
    bool enabled = true;
    bool on = false;                    // a switch or check box that is on, the selected row or item, an open group
    int style = kPlain;
    std::vector<std::wstring> labels;   // a segmented control's choices
    int selected = -1;
    bool tabs = false;                  // the choices are pages or lists, not a setting: gray with a blue line
    std::vector<float> edges;           // where each choice ends (0 to 1), when they aren't equally wide
    std::vector<bool> dots;             // a choice with a blue dot: a profile with unsaved changes
    std::wstring count;                 // at a group's right end
    int layer = 0, list = -1;
};
struct TextItem {
    RECT rc;
    std::wstring text;
    HFONT font;
    COLORREF color;
    UINT flags;
    int layer, list;
};
struct Shape {
    enum Type { Card, Line, Fill } type;
    RECT rc;
    int layer, list;
};

const wchar_t* kContentLabels[] = {L"3D", L"Pixel art"};
const wchar_t* kMaskLabels[] = {L"Off", L"Grille", L"Slot", L"Dot"};
const wchar_t* kMaskSizeLabels[] = {L"2 px", L"3 px", L"4 px", L"6 px", L"8 px"};
const wchar_t* kThemeLabels[] = {L"Dark", L"Light", L"Match Windows"};
const wchar_t* kChannelLabels[] = {L"Stable", L"Experimental"};
// Text size: the whole window scales. 100% is the Windows 11 type ramp: 14 px body text, 12 px captions.
// A slider with 5 stops, the default (100%) in the middle: 70, 85, 100 (default), 125, 150 (textsize.h).
const int* const kTextSizes = textsize::kStops;
constexpr int kTextSizeCount = textsize::kCount;
const wchar_t* kShapeNames[] = {L"Fill", L"4:3", L"16:9", L"Auto", L"Stretch to 4:3"};
const wchar_t* kShapeHints[] = {L"The picture fills the frame", L"Black bars at the sides (most emulators)", L"Black bars above and below",
                                L"Finds the black bars", L"For DOS and console games that look too wide or too narrow"};
constexpr int kShapeCount = 5;
const wchar_t* kPageLabels[] = {L"Picture", L"Screen", L"Signal", L"Color", L"Tube", L"Bezel"};
constexpr int kPageCount = 6;
const wchar_t* kCurveTypeLabels[] = {L"Round", L"Flat top"};
const wchar_t* kBezelColorLabels[] = {L"Black", L"Dark gray"};
// Bezel page, "Picture size" (0.31): the picture keeps its size, shrinks so the whole bezel shows, or keeps its size
// with the bezel filling the side bars (settings bezelFit, bezelExtended).
const wchar_t* kBezelFitLabels[] = {L"Full", L"Fit bezel", L"Fill bars"};
const wchar_t* kLevelLabels[] = {L"Full", L"Limited"};
const wchar_t* kCableNames[] = {L"RGB", L"Component", L"S-Video", L"Composite", L"RF (aerial)"};
// The Phosphors list in the order shown; kPhosphorOrder maps a list position to the saved value (0.24 added
// Japanese TVs as value 3, so older settings keep their meaning).
// Real composite (0.26): off, then the console timings (settings.h `composite`).
const wchar_t* kCompositeNames[] = {L"Off", L"PlayStation, Saturn, N64", L"NES and SNES", L"Mega Drive / Genesis"};
const wchar_t* kCompositeHints[] = {L"Plain soft color, the usual", L"Fine dots that crawl along edges",
                                    L"Rainbow stripes that slant and move", L"Steady rainbows; checkered shading blends"};
// HDR mode, in Experimental builds (0.44; settings.h hdrGame). The second and third are for 10-bit games Phosphor can't tell apart.
const wchar_t* kHdrNames[] = {L"Automatic", L"Game has its own HDR", L"Game is SDR", L"Screen copy"};
const wchar_t* kHdrHints[] = {L"SDR games shown in HDR, HDR games filtered",
                              L"Only if the Games tab asks: HDR is on in the game", L"Only if the Games tab asks: HDR is off in the game",
                              L"DirectX 9/10, OpenGL. Borderless only; adds lag, may stop G-SYNC."};
const wchar_t* kPhosphorNames[] = {L"Modern (sRGB)", L"US TVs", L"Japanese TVs", L"European TVs"};
constexpr int kPhosphorOrder[] = {0, 1, 3, 2};
int PhosphorPosition(int value) {
    for (int i = 0; i < 4; ++i)
        if (kPhosphorOrder[i] == value) return i;
    return 0;
}

enum SliderFormat { kPercent, kDecimal, kKelvin, kNits };
struct SliderDef {
    int id;
    float lo, hi;
    float Settings::*field;
    SliderFormat format = kPercent;
    float step = 0.01f;   // value grid when dragging
    float key = 0.05f;    // one arrow-key press
};
const SliderDef kSliders[] = {
    {W_SCAN, 0.f, 1.f, &Settings::scanStrength},
    {W_MASKSTR, 0.f, 1.f, &Settings::maskStrength},
    {W_HIGHLIGHT, 0.f, 1.f, &Settings::maskHighlights},
    {W_GLOW, 0.f, 0.5f, &Settings::glow},
    {W_RING, 0.f, 1.f, &Settings::ringing},
    {W_BLUR, 0.f, 1.f, &Settings::blur},
    {W_GAMMA, 1.8f, 2.8f, &Settings::gamma, kDecimal, 0.01f, 0.05f},
    {W_TEMP, 5000.f, 9300.f, &Settings::temperature, kKelvin, 100.f, 100.f},
    {W_SAT, 0.f, 2.f, &Settings::saturation},
    {W_BRIGHT, 0.5f, 1.5f, &Settings::brightness},
    {W_BLACK, 0.f, 0.1f, &Settings::blackLevel, kPercent, 0.005f, 0.005f},
    {W_CURVE, 0.f, 1.f, &Settings::curve},
    {W_CONVERGE, 0.f, 1.f, &Settings::convergence},
    {W_FOCUS, 0.f, 1.f, &Settings::cornerFocus},
    {W_HDR_WHITE, 80.f, 480.f, &Settings::hdrWhite, kNits, 1.f, 10.f},
    {W_BEZEL_SIZE, 0.5f, 1.5f, &Settings::bezelSize},
    {W_BEZEL_REFL, 0.f, 2.f, &Settings::bezelReflect},
    {W_BEZEL_GLOW, 0.f, 1.f, &Settings::bezelGlow},
};

// The settings pages.
constexpr int kPageRows = 6;
struct RowDef {
    int id;
    Kind kind;
    const wchar_t* label;
};
const RowDef kPages[kPageCount][kPageRows] = {
    {{W_LINES, kDropdown, L"Resolution"}, {W_CONTENT, kSegmented, L"Game type"}, {W_SHAPE, kDropdown, L"Shape"},
     {W_EVEN, kSwitch, L"Integer scaling"}, {W_SCAN, kSlider, L"Scanlines"},
     {W_HDR_MODE, kDropdown, L"HDR mode"}},
    {{W_MASK, kSegmented, L"Mask"}, {W_MASKSIZE, kSegmented, L"Mask size"}, {W_MASKSTR, kSlider, L"Mask strength"},
     {W_HIGHLIGHT, kSlider, L"Mask highlights"}, {W_MASK_SOFT, kSwitch, L"Soft stripes"},
     {W_TATE, kSwitch, L"Vertical game"}},
    {{W_CABLE, kDropdown, L"Cable"}, {W_RING, kSlider, L"Edge ringing"}, {W_BLUR, kSlider, L"Blur"},
     {W_GLOW, kSlider, L"Glow"}, {W_DITHER, kSwitch, L"Dither blending"},
     {W_COMPOSITE, kDropdown, L"Real composite"}},
    {{W_GAMMA, kSlider, L"CRT gamma"}, {W_TEMP, kSlider, L"White point"}, {W_SAT, kSlider, L"Saturation"},
     {W_PHOS, kDropdown, L"Phosphors"}, {W_BRIGHT, kSlider, L"Brightness"}, {W_HDR_WHITE, kSlider, L"HDR white"}},
    // Tube and Bezel (0.14): off until switched on, and kept apart from the look values above.
    {{W_CURVE, kSlider, L"Screen curve"}, {W_CURVETYPE, kSegmented, L"Curve shape"},
     {W_CONVERGE, kSlider, L"Color fringing"}, {W_FOCUS, kSlider, L"Corner softness"}, {W_BLACK, kSlider, L"Black level"},
     {W_LEVELS, kSegmented, L"Video levels"}},   // 0.53: next to Black level, was on the Signal page
    {{W_BEZEL, kDropdown, L"Style"}, {W_BEZEL_COLOR, kSegmented, L"Bezel color"},
     {W_BEZEL_EXT, kSegmented, L"Picture size"}, {W_BEZEL_SIZE, kSlider, L"Bezel width"},
     {W_BEZEL_REFL, kSlider, L"Reflection"}, {W_BEZEL_GLOW, kSlider, L"Edge glow"}},
};

const wchar_t* kBezelHints[] = {L"No frame", L"Thick frame, soft bevel", L"Studio monitor, thin and square",
                                L"Narrow frame", L"Older TV, round corners"};
const wchar_t* kCableHints[] = {L"Sharpest. Arcade boards, PVMs, SCART", L"YPbPr. PS2, GameCube, Xbox",
                                L"Sharp detail, softer color", L"Soft color, dot crawl", L"Softest, with echo and snow"};
const wchar_t* kPhosphorHints[] = {L"Today's screens", L"Softer reds and greens (SMPTE-C)", L"Bluish 9300 K white (NTSC-J)",
                                   L"PAL-region colors (EBU)"};
// A drop-down's choice: its name and a few words about it.
std::pair<const wchar_t*, const wchar_t*> ChoiceText(int id, int i) {
    switch (id) {
    case W_BEZEL: return {BezelName(i), kBezelHints[i]};
    case W_SHAPE: return {kShapeNames[i], kShapeHints[i]};
    case W_COMPOSITE: return {kCompositeNames[i], kCompositeHints[i]};
    case W_HDR_MODE: return {kHdrNames[i], kHdrHints[i]};
    case W_CABLE: return {kCableNames[i], kCableHints[i]};
    default: return {kPhosphorNames[i], kPhosphorHints[i]};
    }
}

// ---------------------------------------------------------------- state

HWND g_hwnd = nullptr;
HWND g_dialogOwner = nullptr;   // while Browse presets is open: its dialogs go over it (0.37)
HWND DialogOwner() { return g_dialogOwner ? g_dialogOwner : g_hwnd; }
UINT g_dpi = 96;
float DpiScale() { return g_dpi / 96.f; }
float g_scale = 1.f;
HFONT g_fontBody = nullptr, g_fontStrong = nullptr, g_fontSmall = nullptr, g_fontSection = nullptr;
ULONG_PTR g_gdiplusToken = 0;
HWINEVENTHOOK g_fgHook = nullptr;

GameList g_games;
GameList g_players(L"players.txt");   // 0.16: video players (Videos tab). Never treated as games.
bool g_videosOn = false;              // [app] videos: Options > General, "Videos tab" (off by default)
bool g_playersOn = true;              // [app] video_players: the Videos tab's "Video players" switch
bool PlayersActive() { return g_videosOn && g_playersOn; }
bool IsPlayer(const std::wstring& path) { return PlayersActive() && g_players.Contains(path); }
std::vector<std::wstring> g_seenPlayers;                 // known players seen running, not listed: suggestions
std::vector<std::pair<DWORD, uint64_t>> g_playerPids;    // player processes (pid, start): their events aren't a game's
// 0.22: apps the screen-copy filter is on for (browsers, Store apps), by exe name; and its switch.
GameList g_screenApps(L"screen_apps.txt");
// Its key keeps the "exp." name from the Experimental builds (0.22 to 0.39), so their setting carries over.
bool g_screenOn = false;              // [app] exp.screen_filter: the Videos tab's "Browsers and apps" switch
bool g_oldGames = false;              // [app] exp.old_games: Options, "DirectX 8 and older" (Experimental builds)
bool ScreenActive() { return g_videosOn && g_screenOn && !g_screenApps.Empty(); }
std::wstring g_screenExe;             // phosphor_screen.exe, empty if missing
HANDLE g_screenProc = nullptr;        // the running screen-copy filter

// Video players Phosphor knows by name: suggested on the Videos tab, and never taken for a game. dir: the usual
// install folder under Program Files (none for players that come as a zip). Store apps (Photos, Media Player)
// can't load Phosphor: they wait for the screen-copy filter.
struct KnownPlayer {
    const wchar_t* exe;
    const wchar_t* name;
    const wchar_t* dir;
};
const KnownPlayer kKnownPlayers[] = {
    {L"vlc.exe", L"VLC media player", L"VideoLAN\\VLC"},
    {L"mpv.exe", L"mpv", nullptr},
    {L"mpc-hc64.exe", L"MPC-HC", L"MPC-HC"},
    {L"mpc-hc.exe", L"MPC-HC", L"MPC-HC"},
    {L"mpc-be64.exe", L"MPC-BE", L"MPC-BE x64"},
    {L"mpc-be.exe", L"MPC-BE", L"MPC-BE"},
    {L"potplayermini64.exe", L"PotPlayer", L"DAUM\\PotPlayer"},
    {L"potplayermini.exe", L"PotPlayer", L"DAUM\\PotPlayer"},
    {L"kodi.exe", L"Kodi", L"Kodi"},
    {L"wmplayer.exe", L"Windows Media Player Legacy", nullptr},
};

// Apps the screen-copy filter is for (0.22): browsers (Phosphor never goes into them) and Store apps. dir: the
// usual install folder under Program Files; store: comes with Windows (listed by exe name, suggested always).
struct KnownScreenApp {
    const wchar_t* exe;
    const wchar_t* name;
    const wchar_t* dir;
    bool store;
};
const KnownScreenApp kKnownScreenApps[] = {
    {L"msedge.exe", L"Microsoft Edge", L"Microsoft\\Edge\\Application", false},
    {L"chrome.exe", L"Google Chrome", L"Google\\Chrome\\Application", false},
    {L"firefox.exe", L"Firefox", L"Mozilla Firefox", false},
    {L"brave.exe", L"Brave", L"BraveSoftware\\Brave-Browser\\Application", false},
    {L"opera.exe", L"Opera", nullptr, false},
    {L"vivaldi.exe", L"Vivaldi", nullptr, false},
    {L"Photos.exe", L"Photos", nullptr, true},
    {L"Microsoft.Media.Player.exe", L"Media Player", nullptr, true},
};
const KnownScreenApp* KnownScreenAppFor(const std::wstring& path) {
    const std::wstring n = FileName(path);
    for (const auto& k : kKnownScreenApps)
        if (_wcsicmp(n.c_str(), k.exe) == 0) return &k;
    return nullptr;
}
std::wstring g_manifest;
std::wstring g_loaderError;
std::wstring g_foreign;            // another loader settings file (Vulkan Configurator)

std::wstring g_dxModule;            // phosphor_dx.dll next to Phosphor.exe, empty if missing
std::wstring g_dxModule32;          // phosphor_dx32.dll, empty if it or phosphor_load32.exe is missing
std::wstring g_loader32;            // phosphor_load32.exe

// Loading the Direct3D/OpenGL module, per game process (pid and start time, so a reused pid starts fresh).
enum class DxState { None, Loading, Loaded, Failed };
struct DxEntry {
    uint64_t created = 0;
    ULONGLONG loaded = 0;   // when the module went in
    DxState state = DxState::None;
    DWORD error = 0;
};
std::vector<std::pair<DWORD, DxEntry>> g_dx;

HANDLE g_controlMap = nullptr;
ControlBlock* g_control = nullptr;

bool g_hasCurrent = false;
ProcInfo g_current;
HANDLE g_statusMap = nullptr;
const StatusBlock* g_status = nullptr;
HANDLE g_procHandle = nullptr;
HANDLE g_wait = nullptr;
StatusBlock g_lastStatus{};
bool g_statusValid = false;
ULONGLONG g_undrawnSince = 0;   // the running game has the filter on and hasn't shown it once since then (0: it has)
bool g_screenshotDemo = false;   // the screenshot build's made-up game stays; nothing is scanned

std::wstring g_section = L"default";   // settings section being edited: lower-case exe name or "default"
std::wstring g_sectionPath;            // path of the selected game (empty for defaults)
Profiles g_look;                       // that section's look: what is in use, saved and not saved yet
Settings& g_edit = g_look.live;
bool g_autosave = false;               // [app] autosave: Options > General
bool g_uninstalled = false;            // Phosphor removed itself: quit without writing anything
bool g_dirty = false;                  // slider moved, CommitEdit still owed (it also writes the settings copy)

// What the pages show, as the last Layout() left it.
std::vector<Widget> g_widgets;
std::vector<TextItem> g_texts;
std::vector<Shape> g_shapes;
// A name that belongs to a control: hovering it shows the control's tooltip, and clicking it flips a switch. Also the
// area of a tooltip without a control.
struct LabelZone {
    RECT rc;
    int id;
    std::wstring name;
    int layer, list;
};
std::vector<LabelZone> g_labels;
// The scrolling lists inside a page: where each one shows and how far it is scrolled.
enum { kGamesList, kVideosList, kPresetsList, kLists };
struct ListArea {
    bool shown = false;
    RECT view{};
    float content = 0, height = 0, pos = 0;   // 96 dpi units
} g_lists[kLists];
RECT g_foot{};                         // the save box while the page scrolls under it
int g_hover = W_NONE, g_pressed = W_NONE, g_focus = W_TAB_GAMES;
bool g_keyboardFocus = false;
int g_dragSlider = W_NONE;
int g_dragList = -1;                   // the list whose scroll thumb is being dragged
bool g_tracking = false;

// Games: how the list is sorted and what it shows ([app] games_sort, games_show).
enum { kSortPlayed, kSortName, kSortAdded };
enum { kShowAll, kShowOn, kShowOff };
int g_sort = kSortPlayed, g_show = kShowAll;
std::wstring g_videoSel;               // Videos: the selected player or app
// CRT filter, the left card: the list shown, 0 CRT models, 1 Presets, -1 the one what's in use is in; the open group of
// presets; and whether the list goes to the preset in use when it is drawn next.
int g_looks = -1;
const wchar_t* const kGroupInUse = L"*";
std::wstring g_openGroup = kGroupInUse;
bool g_showPreset = true;

float g_zoom = 1.f;                    // current size of the whole UI (text size, or what dragging the edge made it)
int g_textPreview = -1;                // text size stop under the thumb while it is dragged (applied on release)
int g_textSize = 100;                  // [app] text_size: the size Phosphor opens at, in percent
bool g_dragScroll = false;             // dragging the page's scroll thumb
int g_dragScrollFrom = 0;              // pointer offset inside the thumb
int g_tab = 0;                         // kTabGames and the others
// Update check state, shown on the button on the Games tab.
enum UpdateState { kUpdIdle, kUpdChecking, kUpdDownloading };
int g_updState = kUpdIdle;
std::wstring g_updVersion;             // a newer version was found: the button says "Update to ..."
bool g_updSwitch = false;              // it is the other channel's build, often the same version
std::wstring g_updText;                // the last check found nothing newer
int g_page = 0;                        // settings page: 0 Picture, 1 Screen, 2 Signal, 3 Color, 4 Tube, 5 Bezel
bool g_closeToTray = true;
ProcInfo g_hidden;                     // 0.55: the program just marked "Ignore", while its row stays
IgnoredApps g_ignored;                 // [app] not_games and not_ignored
bool g_oledCare = true;                // [app] oled_care: games shift the picture a pixel a minute
bool g_trayStart = true;               // started with Windows: go straight to the tray
bool g_trayAdded = false;
bool g_quitting = false;
int g_capture = W_NONE;                // shortcut box waiting for keys
std::wstring g_captureNote;            // "Already used for ..." under the shortcuts
Hotkeys g_hotkeys;
constexpr int kHotkeyCount = 11;   // the Shortcuts tab's, in order: 5 in its first column
const int kHotkeyIds[kHotkeyCount] = {W_KEY_SETTINGS, W_KEY_OVERLAY, W_KEY_TOGGLE, W_KEY_COMPARE, W_KEY_RELOAD, W_KEY_PROFILE, W_KEY_PRESET_PREV, W_KEY_PRESET_NEXT, W_KEY_MASK, W_KEY_MORE_LINES, W_KEY_FEWER_LINES};
unsigned* HotkeyFor(int id);
const wchar_t* HotkeyLabel(int id);
HoverTip g_tip;
UINT g_taskbarCreated = 0;
constexpr UINT kMsgTray = WM_APP + 0x53;
constexpr UINT_PTR kUndrawnTimer = 7;     // the same for a game whose picture comes but is never filtered
constexpr UINT_PTR kNoPictureTimer = 4;   // the card says so when a game shows no picture through the filter
constexpr UINT_PTR kLinesTimer = 9;       // 0.56: the shortcuts for the resolution rest, its file is still owed
constexpr UINT_PTR kAutoCheckTimer = 3;   // 0.39: once, a few seconds after start
constexpr UINT_PTR kFrontTimer = 6;       // looks again at the program in front (LookAtFront)
constexpr UINT_PTR kFindTimer = 5;        // "Find" got no answer: the game shows no new pictures
constexpr UINT kMsgAutoUpdate = WM_APP + 0x6A;   // lParam: UpdateResult* from the start-up check
constexpr UINT kMsgFound = WM_APP + 0x6D;        // look for the answer to "Find"
bool g_updNotice = false;              // a newer version was found: a dot on the Games tab until it is opened

int Px(float dip) { return (int)std::lround(dip * g_scale); }
RECT Rc(float x, float y, float w, float h) { return RECT{Px(x), Px(y), Px(x + w), Px(y + h)}; }
bool Inside(const RECT& r, int x, int y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
// Scrolling, for a page taller than the window (large text on a small screen): see the zoom section.
// The tab strip stays in place; the rest of the page scrolls under it.
int g_scrollY = 0;                     // pixels scrolled
int PageY(int clientY) { return clientY < Px(kNavH) ? clientY : clientY + g_scrollY; }
int ClientY(int pageY) { return pageY < Px(kNavH) ? pageY : pageY - g_scrollY; }
void ClampScroll();
int MaxScroll();
bool ScrollThumb(RECT* track, RECT* thumb);

std::wstring OwnDir() {
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring p(path);
    return p.substr(0, p.find_last_of(L"\\/"));
}

std::wstring Stem(const std::wstring& path) {
    std::wstring n = FileName(path);
    size_t dot = n.find_last_of(L'.');
    return dot == std::wstring::npos ? n : n.substr(0, dot);
}

std::wstring FileDescription(const std::wstring& path) {
    DWORD handle = 0;
    DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!size) return {};
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};
    struct Lang { WORD lang, cp; }* langs = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", (void**)&langs, &len) || len < sizeof(Lang)) return {};
    for (const wchar_t* key : {L"FileDescription", L"ProductName"}) {
        wchar_t q[128];
        std::swprintf(q, 128, L"\\StringFileInfo\\%04x%04x\\%ls", langs[0].lang, langs[0].cp, key);
        wchar_t* value = nullptr;
        UINT vlen = 0;
        if (VerQueryValueW(data.data(), q, (void**)&value, &vlen) && value && vlen > 1) {
            std::wstring v(value);
            if (v.size() >= 2 && v.size() <= 60) return v;
        }
    }
    return {};
}

// The name saved with the game, then the exe's own description, then the window title, then the file name.
std::wstring GameName(const std::wstring& path, const std::wstring& title) {
    std::wstring listed = g_games.NameOf(path);
    if (!listed.empty()) return listed;
    std::wstring d = FileDescription(path);
    if (!d.empty()) return d;
    if (!title.empty() && title.size() <= 60) return title;
    return Stem(path);
}

// ---------------------------------------------------------------- fonts

// px: the size at 100% text size, in pixels (the Windows 11 type ramp: body 14, captions 12, headings 16-20).
HFONT MakeFont(int px, int weight) { return MakeUiFont(std::max(2, (int)std::lround(px * g_scale)), weight); }

void MakeFonts() {
    for (HFONT* f : {&g_fontBody, &g_fontStrong, &g_fontSmall, &g_fontSection})
        if (*f) DeleteObject(*f), *f = nullptr;
    g_fontBody = MakeFont(14, FW_NORMAL);
    g_fontStrong = MakeFont(14, FW_SEMIBOLD);
    g_fontSmall = MakeFont(12, FW_NORMAL);
    g_fontSection = MakeFont(16, FW_SEMIBOLD);
}

// ---------------------------------------------------------------- control block (app -> layer)

void OpenControl() {
    g_controlMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(ControlBlock),
                                      ControlName().c_str());
    if (!g_controlMap) return;
    const bool existed = GetLastError() == ERROR_ALREADY_EXISTS;
    g_control = (ControlBlock*)MapViewOfFile(g_controlMap, FILE_MAP_WRITE, 0, 0, sizeof(ControlBlock));
    if (!g_control) return;
    if (!existed || g_control->magic != kControlMagic) {
        std::memset(g_control, 0, sizeof(*g_control));
        g_control->version = kControlVersion;
        __atomic_store_n(&g_control->magic, kControlMagic, __ATOMIC_RELEASE);
    }
}

void SetControlWindow(HWND w) {
    if (g_control) __atomic_store_n(&g_control->guiWindow, (uint64_t)(uintptr_t)w, __ATOMIC_RELEASE);
}

void PushTo(const std::string& exe, const Settings& s) {
    if (g_control) WriteControl(g_control, exe, s, g_hotkeys, g_oledCare);
}

// The video look, to players that have Phosphor loaded. Off while video players are switched off.
// Players and the screen-copy filter each apply their own switch to the on/off state (0.22).
void PlayerHdrOff();
void PushVideoLive(const Settings& v) {
    PushTo("video", v);
    if (!PlayersActive() || !v.hdrOutput) PlayerHdrOff();   // a paused player wouldn't tell
}

bool SelectedIsLive();
bool CurrentListed();
struct GameInfo;
const GameInfo& InfoOf(const std::wstring& section);
// ---------------------------------------------------------------- settings being edited

bool IsDefaults() { return g_section == L"default"; }
bool IsVideoSection() { return g_section == L"video"; }   // 0.16: the video look, shared by every listed player
bool IsShared() { return IsDefaults() || IsVideoSection(); }   // kept in phosphor.ini

Profiles LoadLook(const std::wstring& section) {
    return section == L"default" || section == L"video" ? LoadSharedProfiles(section) : LoadProfiles(section);
}
bool SaveLook(const std::wstring& section, const Profiles& p) {
    if (section != L"default" && section != L"video") return SaveProfiles(section, p);
    SaveSharedProfiles(section, p);
    return true;
}

// What a section's settings are now, unsaved changes included.
Settings SettingsOf(const std::wstring& section) { return section == g_section ? g_edit : LoadLook(section).live; }

// Sends a section's settings to running games.
void PushSection(const std::wstring& section, const Settings& s) {
    if (section == L"video") PushVideoLive(s);
    else PushTo(section == L"default" ? std::string() : SectionProgram(WideToUtf8(section)), s);
}
void PushLive() { PushSection(g_section, g_edit); }

// Values of a look that no CRT model set are kept for the session, so picking Manual again after trying a model brings
// them back.
std::map<std::wstring, Settings> g_customLook;

// What the games list shows about each game, until something changes.
struct GameInfo {
    std::wstring section;
    bool on = true;
    int active = 0, count = 0;       // the profile in use, and how many are saved
    bool has[kProfiles + 1] = {};
    std::wstring look[kProfiles + 1];   // "Sony PVM · 240p"
};
std::vector<GameInfo> g_infos;
void ForgetInfos() { g_infos.clear(); }

bool CommitEdit() {
    g_dirty = false;
    if (SavesItself(g_look, g_autosave)) g_look.AutoSave();
    ForgetInfos();
    return SaveLook(g_section, g_look);
}

// Applies a change: running games see it at once; the file is written now, or when a slider drag ends.
void ApplyEdit(bool writeNow) {
    g_dirty = !writeNow;
    if (writeNow) CommitEdit();
    else {
        ForgetInfos();
        if (IsShared()) WriteSettingsSection(g_section, g_edit);   // games read changed defaults from the file
    }
    PushLive();
}

void ChangedEdit() {
    ApplyEdit(true);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// A CRT model, preset or "Reset <page>" changed g_edit from prev. Nothing happens when every value stayed the same.
void PickedEdit(const Settings& prev) {
    if (!SamePageValues(prev, g_edit)) ChangedEdit();
}

// A profile that was added and never changed goes back to the one before.
void LeaveEdit() {
    if (!g_look.shared && g_look.Empty() && !g_look.Changed()) {
        g_look.Leave();
        g_dirty = true;
        PushLive();
    }
    if (g_dirty) CommitEdit();
}

// The game that came up is selected from the main loop, never while a menu, dialog or panel waits for an answer: what
// is picked there is for the settings that were selected when it opened.
bool g_followGame = false;

// The CRT filter tab's list goes back to what is in use.
void ShowLookInUse() {
    g_looks = -1;
    g_openGroup = kGroupInUse;
    g_showPreset = true;
}

void Select(const std::wstring& section, const std::wstring& path) {
    g_followGame = false;
    if (section != g_section) {
        LeaveEdit();
        ShowLookInUse();
    } else if (g_dirty) CommitEdit();
    g_section = section;
    g_sectionPath = path;
    g_look = LoadLook(section);
    if (SelectedIsLive()) g_edit.enabledAtStart = g_lastStatus.filterOn != 0;   // follows the in-game shortcut
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void CannotSave() {
    ShowMessage(DialogOwner(), DlgIcon::Warning, L"Couldn't save this game's profiles",
                L"Phosphor can't write to its profiles folder. Choose another one in Options.", ProfilesDirW());
}

// Changes one section, selected or not: in the file, in the running game and on screen.
// push: false for what the game changed itself.
void ChangeLook(const std::wstring& section, const std::function<void(Profiles&)>& change, bool push = true) {
    if (section == g_section) {
        if (g_dirty) CommitEdit();
        change(g_look);
        if (!CommitEdit()) CannotSave();
        if (push) PushLive();
    } else {
        Profiles p = LoadLook(section);
        change(p);
        ForgetInfos();
        if (!SaveLook(section, p)) CannotSave();
        if (push) PushSection(section, p.live);
    }
    InvalidateRect(g_hwnd, nullptr, FALSE);
}
bool RunsNow(const std::wstring& section);
void TurnFilter(const std::wstring& section, bool on) {
    ChangeLook(section, [on](Profiles& p) { p.live.enabledAtStart = on; });
    if (RunsNow(section)) g_lastStatus.filterOn = on;   // what the switch shows, until the game says so itself
}
void UseProfile(const std::wstring& section, int profile) {
    ChangeLook(section, [profile](Profiles& p) { p.Use(profile); });
    if (section == g_section) ShowLookInUse();
}

std::wstring SectionFor(const std::wstring& path) { return Lower(FileName(path)); }

// ---------------------------------------------------------------- preset suggestions (0.38, suggest.h)

std::vector<std::string> g_suggestOff;   // [app] suggest_off: sections the person said "Not now" for
bool g_suggestOn = true;                 // [app] suggest_presets, a switch until 0.57

const SuggestList& Suggestions() {
    static const SuggestList list = ParseSuggestList(kSuggestBuiltin);
    return list;
}
SuggestMatch ConsoleOf(const ProcInfo& p) {
    SuggestFacts f;
    f.exePath = WideToUtf8(p.path);
    f.core = WideToUtf8(p.core);
    f.legacyApi = p.legacy;
    return MatchConsole(Suggestions(), f);
}

// The settings section a running program uses: its own, or in a multi-system emulator (RetroArch) the console's.
std::wstring SectionForProc(const ProcInfo& p) {
    const SuggestMatch m = ConsoleOf(p);
    if (m.perConsole && m.console) return Utf8ToWide(ConsoleSection(WideToUtf8(SectionFor(p.path)), m.console->id));
    return SectionFor(p.path);
}

// The console a section is for, or null ("retroarch.exe@nes" -> NES).
const SuggestConsole* SectionConsoleOf(const std::wstring& section) {
    const std::string id = SectionConsole(WideToUtf8(section));
    return id.empty() ? nullptr : Suggestions().Find(id);
}

// ---------------------------------------------------------------- game list -> Vulkan loader

void Resize();

void SyncScreenFilter();
void ApplyGames() {
    ForgetInfos();
    g_games.Save();
    g_players.Save();
    g_screenApps.Save();
    g_loaderError.clear();
    // Video players that use Vulkan (mpv can) get the layer the same way as games, while they are switched on.
    ApplyLoaderSettings(g_games, g_manifest, g_loaderError, PlayersActive() ? &g_players : nullptr);
    g_foreign = ForeignLoaderSettings();
    if (g_hwnd) Resize();
    SyncScreenFilter();   // old games
}

// ---------------------------------------------------------------- the running game

void NoteSeen();
void CloseStatus() {
    NoteSeen();
    g_undrawnSince = 0;
    if (g_status) UnmapViewOfFile(g_status);
    if (g_statusMap) CloseHandle(g_statusMap);
    g_status = nullptr;
    g_statusMap = nullptr;
    g_statusValid = false;
}

std::wstring StatusName(DWORD pid) { return L"Local\\PhosphorStatus-" + std::to_wstring(pid); }

bool OpenStatus(DWORD pid) {
    if (g_status) return true;
    g_statusMap = OpenFileMappingW(FILE_MAP_READ, FALSE, StatusName(pid).c_str());
    if (!g_statusMap) return false;
    g_status = (const StatusBlock*)MapViewOfFile(g_statusMap, FILE_MAP_READ, 0, 0, 0);
    if (!g_status || g_status->magic != 0x534F4850) {
        CloseStatus();
        return false;
    }
    return true;
}

void ReadStatus() {
    if (!g_status) {
        g_statusValid = false;
        return;
    }
    for (int attempt = 0; attempt < 8; ++attempt) {
        uint32_t before = __atomic_load_n(&g_status->sequence, __ATOMIC_ACQUIRE);
        if (before & 1u) continue;
        StatusBlock copy;
        std::memcpy(&copy, (const void*)g_status, sizeof(copy));
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&g_status->sequence, __ATOMIC_ACQUIRE) == before) {
            g_lastStatus = copy;
            if (g_lastStatus.version < 2) {   // older layer: fill the new fields from what it has
                g_lastStatus.filterOn = g_lastStatus.enabled;
                g_lastStatus.mask = -1;
                g_lastStatus.output = g_lastStatus.enabled ? 1 : 0;
            }
            if (g_lastStatus.version < 4) g_lastStatus.hdr = kHdrOff;
            if (g_lastStatus.version < 5) g_lastStatus.control = 0;
            g_statusValid = true;
            if (!g_lastStatus.filterOn || g_lastStatus.output != 0) g_undrawnSince = 0;
            else if (!g_undrawnSince) {
                g_undrawnSince = GetTickCount64();
                SetTimer(g_hwnd, kUndrawnTimer, kNotDrawnMs + 500, nullptr);   // no news comes from a game that shows nothing new
            }
            return;
        }
    }
}

// The game shown still runs the filter of an older Phosphor, from before an update, which this one can't reach.
bool OldFilterInGame() { return g_statusValid && g_lastStatus.control != kControlVersion; }

// ---- Windows HDR (0.31; windows_hdr.h): on while a filtered game with HDR output on runs.
std::wstring g_hdrScreen;     // the current game's screen (MonitorDeviceName) if Phosphor turned HDR on for it
DWORD g_hdrFor = 0;           // the process SyncWindowsHdr last acted on: the game or video player that has HDR on
constexpr DWORD kHdrRetry = ~0u;   // g_hdrFor: act again, also when nothing needs HDR
DWORD g_hdrPlayer = 0;        // a video player that has HDR on (0.51)
HANDLE g_hdrPlayerProc = nullptr, g_hdrPlayerWait = nullptr;
HANDLE g_colorThread = nullptr;   // while ColorThread runs, nothing else changes HDR
constexpr UINT kMsgColorsDone = WM_APP + 0x6C;
HANDLE g_hdrGuard = nullptr;  // Phosphor.exe --hdr-guard, while HDR is on because of Phosphor

constexpr wchar_t kSingleInstance[] = L"Local\\PhosphorApp";   // held while Phosphor is open

// Turns HDR off after a crash or "End task" (0.44): waits for this Phosphor to end, however it ends.
void StartHdrGuard() {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --hdr-guard " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return;
    CloseHandle(pi.hThread);
    g_hdrGuard = pi.hProcess;
}
void StopHdrGuard() {
    if (!g_hdrGuard) return;
    TerminateProcess(g_hdrGuard, 0);
    CloseHandle(g_hdrGuard);
    g_hdrGuard = nullptr;
}
// The guard itself. If Windows refuses (a screen that is off or being switched), it tries for 10 seconds; after that
// the next start of Phosphor does. A Phosphor that is open again looks after the note itself.
int RunHdrGuard(DWORD pid) {
    if (HANDLE app = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
        WaitForSingleObject(app, INFINITE);
        CloseHandle(app);
    }
    for (int i = 0; i < 10; ++i) {
        if (HANDLE open = OpenMutexW(SYNCHRONIZE, FALSE, kSingleInstance)) {
            CloseHandle(open);
            return 0;
        }
        // Not while Windows shuts down, which could leave the color setting off; the next start does it.
        if (RestoreHdrNote() && (GetSystemMetrics(SM_SHUTTINGDOWN) || RestoreColorNote())) return 0;
        Sleep(1000);
    }
    return 1;
}

// Turns HDR off on every screen Phosphor turned it on for, except the current game's. What Windows refuses is tried
// again when the screens change, by the guard and at the next start.
void RestoreWindowsHdr() {
    if (g_colorThread) return;   // changing now: kMsgColorsDone calls this again
    const bool hdrDone = RestoreHdrNote(g_hdrScreen);
    if (hdrDone && ColorNote().empty()) StopHdrGuard();
    else if (!g_hdrGuard) StartHdrGuard();
}

// On another thread, because the window would stand still meanwhile. lParam: the screens that are done.
DWORD WINAPI ColorThread(PVOID param) {
    std::unique_ptr<std::vector<std::wstring>> screens((std::vector<std::wstring>*)param);
    auto* done = new std::vector<std::wstring>;
    for (const auto& s : *screens)
        if (RefreshColors(s)) done->push_back(s);
    if (!PostMessageW(g_hwnd, kMsgColorsDone, 0, (LPARAM)done)) delete done;
    return 0;
}
// Tried when HDR goes off, when a game changes and at a start; what is left after that, the guard does when Phosphor ends.
void StartColorRefresh() {
    if (g_colorThread) return;
    auto screens = std::make_unique<std::vector<std::wstring>>(ColorNote());
    if (screens->empty()) return;
    g_colorThread = CreateThread(nullptr, 0, ColorThread, screens.get(), 0, nullptr);
    if (g_colorThread) screens.release();
}

// HDR that couldn't be turned off before, because its screen was away or ColorThread was busy.
void RetryWindowsHdr() {
    const size_t before = ColorNote().size();
    RestoreWindowsHdr();
    if (ColorNote().size() > before) StartColorRefresh();   // only then: the refresh changes the display too
}

bool HdrStateWanted(uint32_t hdr) { return hdr == kHdrActive || hdr == kHdrWaiting || hdr == kHdrGame || hdr == kHdrAsk; }

// Called when a game's or player's status changes and when it goes away. The game comes first; a video player has HDR
// while no game needs it. Acts only when that process changes, so one that runs costs nothing here.
void SyncWindowsHdr() {
    // kHdrNotThisGame: an SDR picture Phosphor can't make HDR. With HDR on, the game may offer its own HDR, which the
    // Experimental build filters.
    const uint32_t hdr = g_hasCurrent && g_statusValid ? g_lastStatus.hdr : kHdrOff;
    const bool game = HdrStateWanted(hdr) || (kExperimentalBuild && hdr == kHdrNotThisGame);
    const DWORD pid = game ? g_current.pid : g_hdrPlayer;
    if (pid == g_hdrFor || g_colorThread) return;
    g_hdrFor = pid;
    if (!pid) {
        g_hdrScreen.clear();
        RestoreWindowsHdr();
        StartColorRefresh();
        return;
    }
    HWND w = game && g_current.window ? g_current.window : MainWindowOf(pid);
    HMONITOR m = MonitorFromWindow(w, MONITOR_DEFAULTTOPRIMARY);
    g_hdrScreen = MonitorDeviceName(m);   // if HDR is still on there because of Phosphor, it stays on
    RestoreWindowsHdr();
    if (WindowsHdrOn(m) || !WindowsHdrSupported(m)) return StartColorRefresh();   // on already, or can't
    // The note first: a crash between the two is undone as well.
    AddToHdrNote(g_hdrScreen);
    if (SetWindowsHdr(m, true)) {
        if (!g_hdrGuard) StartHdrGuard();
    } else {
        RemoveFromHdrNote(g_hdrScreen);
    }
    StartColorRefresh();   // for another screen, whose game or player gave way to this one
}

VOID CALLBACK OnProcessExit(PVOID ctx, BOOLEAN);

void DropHdrPlayer() {
    if (g_hdrPlayerWait) UnregisterWait(g_hdrPlayerWait), g_hdrPlayerWait = nullptr;
    if (g_hdrPlayerProc) CloseHandle(g_hdrPlayerProc), g_hdrPlayerProc = nullptr;
    g_hdrPlayer = 0;
}

// The player closed or needs HDR no more, or the players or their HDR were turned off in Phosphor.
void PlayerHdrOff() {
    if (!g_hdrPlayer) return;
    DropHdrPlayer();
    SyncWindowsHdr();
}

// A video player's filter says something, once a second while it plays: does it need HDR? One player at a time.
void NotePlayerHdr(DWORD pid) {
    if (g_hdrPlayer && g_hdrPlayer != pid) return;
    uint32_t hdr = kHdrOff;
    if (HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, StatusName(pid).c_str())) {
        if (const auto* st = (const StatusBlock*)MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0)) {
            if (st->magic == 0x534F4850 && st->version >= 4) hdr = __atomic_load_n(&st->hdr, __ATOMIC_ACQUIRE);
            UnmapViewOfFile(st);
        }
        CloseHandle(map);
    }
    const bool wanted = PlayersActive() && HdrStateWanted(hdr);   // "Video players" off: Windows HDR goes back too
    if (wanted == (g_hdrPlayer != 0)) return;
    if (wanted && !LoadVideoSettings().hdrOutput) return;   // turned off a moment ago
    if (g_hdrPlayer) return PlayerHdrOff();
    g_hdrPlayerProc = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!g_hdrPlayerProc) return;   // nothing would turn HDR off when it closes
    if (!RegisterWaitForSingleObject(&g_hdrPlayerWait, g_hdrPlayerProc, OnProcessExit, (PVOID)(uintptr_t)pid, INFINITE,
                                     WT_EXECUTEONLYONCE)) {
        g_hdrPlayerWait = nullptr;
        DropHdrPlayer();
        return;
    }
    g_hdrPlayer = pid;
    SyncWindowsHdr();
}

VOID CALLBACK OnProcessExit(PVOID ctx, BOOLEAN) {
    PostMessageW(g_hwnd, kMsgProcessExit, (WPARAM)(uintptr_t)ctx, 0);
}

std::wstring g_consoleSent;   // the section whose look the current program shows

// "Find" beside Resolution (0.54): asks the running game to count the lines it draws (line_finder.h).
struct {
    uint32_t id = 0;          // the question, 0: none open
    uint32_t last = 0;
    uint64_t frames = 0;      // the game's, when last looked: they stand still in a paused game
    std::wstring section;     // whose Resolution it is for
    bool waiting = false;     // the person was told the game shows no new pictures
} g_find;

void ClearCurrent() {
    g_followGame = false;
    g_find.id = 0;
    if (g_wait) UnregisterWait(g_wait), g_wait = nullptr;
    if (g_procHandle) CloseHandle(g_procHandle), g_procHandle = nullptr;
    CloseStatus();
    g_hasCurrent = false;
    g_current = ProcInfo{};
    g_statusValid = false;
    g_consoleSent.clear();
    // So that a screen whose HDR couldn't be turned off before is tried again, whatever this game was. Not when a player
    // has HDR already: if the user turned Windows HDR off meanwhile, it stays off.
    if (!g_hdrPlayer || g_hdrFor != g_hdrPlayer) g_hdrFor = kHdrRetry;
    SyncWindowsHdr();
    SyncScreenFilter();
}

// A game started with a case variant of a listed path: list that variant too, so the loader matches it next time.
void AddCaseVariant() {
    if (!g_hasCurrent || !g_current.readable) return;
    if (g_games.Contains(g_current.path) && !g_games.ContainsExact(g_current.path)) {
        g_games.Add(g_current.path, {});
        ApplyGames();
    }
}

// Vulkan or OpenGL is in use: its driver is loaded, not just the API's DLL linked. Outranks Direct3D 12, which
// NVIDIA's driver loads to show Vulkan and OpenGL games through a DXGI swap chain.
bool VulkanInUse(const ProcInfo& p) { return p.vulkan && p.vulkanDriver; }
bool OpenGlInUse(const ProcInfo& p) { return p.opengl && p.openglDriver && !VulkanInUse(p); }

// The game gets the filter from Phosphor's Vulkan layer (games that draw with Vulkan, DXVK included).
bool VulkanLayerPath(const ProcInfo& p) { return p.vulkan && (VulkanInUse(p) || !p.d3d12); }

// DirectX 8 or older (or DirectDraw) with no translation layer (DXVK, dgVoodoo2) in the game's folder. Windows (and
// Wine) may run it on Direct3D 9 or OpenGL inside, which the module then tries, but the card points to a wrapper.
bool LegacyOnly(const ProcInfo& p) { return p.legacy && !p.wrapper && !p.d3d12 && !p.d3d11 && !p.d3d10; }

// Draws with nothing newer than Direct3D 8. Some newer games load ddraw.dll too, to ask about the graphics card.
bool OldGame(const ProcInfo& p) { return LegacyOnly(p) && !p.d3d9 && !OpenGlInUse(p) && !VulkanInUse(p); }

// An old game the screen copy may filter (Experimental, 0.43): Phosphor is on for it and never goes into it. Games
// with anti-cheat stay out, as everywhere.
bool OldGameCopy(const ProcInfo& p) {
    return kExperimentalBuild && g_oldGames && OldGame(p) && g_games.Contains(p.path) && p.antiCheat.empty() &&
           p.readable && !p.dxModule;
}

// HDR through a copy of the screen (Experimental, 0.55): the player picked it for this game, because Phosphor can't make
// DirectX 9, DirectX 10 and OpenGL games HDR from inside. Phosphor stays out of the game then, or it would be filtered twice.
bool WantsHdrCopy(const ProcInfo& p) {
    if (!kExperimentalBuild || !g_games.Contains(p.path)) return false;
    const Settings s = SettingsOf(SectionForProc(p));
    return s.hdrOutput && s.hdrGame == kHdrGameCopy;
}
bool HdrCopy(const ProcInfo& p) {
    return p.antiCheat.empty() && p.readable && !p.dxModule && !VulkanLayerPath(p) && WantsHdrCopy(p);
}
bool ScreenCopied(const ProcInfo& p) { return OldGameCopy(p) || HdrCopy(p); }

DxEntry* FindDx(const ProcInfo& p) {
    for (auto& [pid, e] : g_dx)
        if (pid == p.pid && e.created == p.created) return &e;
    return nullptr;
}

// Starts the Direct3D/OpenGL module in a listed game that isn't using Phosphor's Vulkan layer. Games that haven't
// loaded a graphics API yet get it too: it waits inside the game until Direct3D 9-12 or OpenGL shows up, and stays
// idle otherwise.
void StartDx(const ProcInfo& p);
void MaybeLoadDx(const ProcInfo& p) {
    const std::wstring& module = p.is32bit ? g_dxModule32 : g_dxModule;
    if (module.empty() || !g_games.Contains(p.path)) return;
    if (!p.antiCheat.empty() || !p.readable || p.dxModule || g_statusValid || ScreenCopied(p)) return;
    StartDx(p);
}

bool HasStatus(DWORD pid) {   // Phosphor is already in this process (its status block exists)
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, StatusName(pid).c_str());
    if (h) CloseHandle(h);
    return h != nullptr;
}

// 0.16: a video player is never the game the Games tab shows, listed or not (unless it was added as a game).
const KnownPlayer* KnownPlayerFor(const std::wstring& path) {
    const std::wstring n = FileName(path);
    for (const auto& k : kKnownPlayers)
        if (_wcsicmp(n.c_str(), k.exe) == 0) return &k;
    return nullptr;
}
bool IsPlayerApp(const std::wstring& path) {
    return !g_games.Contains(path) && (g_players.Contains(path) || KnownPlayerFor(path));
}

void RememberPlayerPid(const ProcInfo& p) {
    for (auto& [pid, created] : g_playerPids)
        if (pid == p.pid) {
            created = p.created;
            return;
        }
    if (g_playerPids.size() > 32) g_playerPids.erase(g_playerPids.begin());
    g_playerPids.emplace_back(p.pid, p.created);
}

bool IsPlayerPid(DWORD pid) {
    for (const auto& [id, created] : g_playerPids) {
        if (id != pid) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!h) return false;
        FILETIME c, e, k, u;
        const bool same = GetProcessTimes(h, &c, &e, &k, &u) &&
                          (((uint64_t)c.dwHighDateTime << 32) | c.dwLowDateTime) == created;
        CloseHandle(h);
        return same;   // a reused pid is a new process
    }
    return false;
}

void RefreshSuggestions();
void NoteSeenPlayer(const std::wstring& path) {
    if (!g_videosOn || g_players.Contains(path)) return;
    for (const auto& s : g_seenPlayers)
        if (_wcsicmp(s.c_str(), path.c_str()) == 0) return;
    if (g_seenPlayers.size() > 16) g_seenPlayers.erase(g_seenPlayers.begin());
    g_seenPlayers.push_back(path);
    RefreshSuggestions();
}

// Known players that are open right now, for the suggestions: ones opened before Phosphor started, or that were never
// brought to the front since, are found too.
void NoteRunningPlayers() {
    if (!g_videosOn) return;
    for (const auto& p : ListWindowProcesses())
        if (KnownPlayerFor(p.path) && !g_players.Contains(p.path) && !g_games.Contains(p.path)) NoteSeenPlayer(p.path);
}

// Starts the Direct3D/OpenGL module in a listed video player, the same way as in a game.
void MaybeLoadPlayer(const ProcInfo& p) {
    RememberPlayerPid(p);
    const std::wstring& module = p.is32bit ? g_dxModule32 : g_dxModule;
    if (module.empty() || !IsPlayer(p.path)) return;
    if (!p.antiCheat.empty() || !p.readable || p.dxModule || HasStatus(p.pid)) return;
    StartDx(p);
}

// Listed players that are already running (switched on, a player added).
void ScanPlayers() {
    if (!PlayersActive() || g_players.Empty()) return;
    for (const auto& p : ListWindowProcesses())
        if (IsPlayer(p.path)) MaybeLoadPlayer(p);
}

void StartDx(const ProcInfo& p) {
    const std::wstring& module = p.is32bit ? g_dxModule32 : g_dxModule;
    // The loader brings the layer. A game with Windows' Direct3D or OpenGL too gets the module as well: vulkan-1.dll may be
    // left from a try at Vulkan (Godot goes on to Direct3D 12 or OpenGL when the card has no Vulkan). The module stands
    // aside when the layer is in the game, and idles in one that shows its picture with Vulkan alone.
    const bool other = p.d3d12 || p.opengl || (!p.wrapper && (p.d3d11 || p.d3d10 || p.d3d9));
    // 32-bit games on DXVK get it too: it hooks DXVK's own Direct3D files, so the filter starts without a restart.
    if (p.vulkan && !other && !(p.is32bit && p.wrapper)) return;
    if (DxEntry* e = FindDx(p))
        if (e->state == DxState::Loading || e->state == DxState::Loaded) return;
    DxEntry entry;
    entry.created = p.created;
    entry.state = LoadDxModuleAsync(p.pid, module, p.is32bit ? g_loader32 : std::wstring(), g_hwnd) ? DxState::Loading
                                                                                                  : DxState::Failed;
    if (entry.state == DxState::Failed) entry.error = GetLastError();
    for (auto& [pid, e] : g_dx)
        if (pid == p.pid) {
            e = entry;
            return;
        }
    if (g_dx.size() > 64) g_dx.erase(g_dx.begin());
    g_dx.emplace_back(p.pid, entry);
}

void OnDxLoaded(DWORD pid, DWORD error) {
    for (auto& [id, e] : g_dx)
        if (id == pid && e.state == DxState::Loading) {
            e.state = error ? DxState::Failed : DxState::Loaded;
            e.error = error;
            e.loaded = GetTickCount64();
            if (!error) SetTimer(g_hwnd, kNoPictureTimer, kNoPictureMs + 500, nullptr);   // the card may have news by then
        }
    if (g_hasCurrent && g_current.pid == pid) {
        ProcInfo fresh;   // module list changed: refresh what the card says
        if (InspectProcess(pid, MainWindowOf(pid), fresh)) g_current = fresh;
        InvalidateRect(g_hwnd, nullptr, FALSE);
    }
}

void FollowGameSoon() {
    g_followGame = true;
    PostMessageW(g_hwnd, WM_NULL, 0, 0);   // wakes the main loop
}
void FollowGame() {
    if (!g_followGame || !g_hasCurrent) return;
    Select(SectionForProc(g_current), g_current.path);
    if (ConsoleOf(g_current).perConsole) PushLive();   // a pick for another console may have been sent since
}

// 0.38: a multi-system emulator (RetroArch) gets the look of the console it runs: that console's saved look, else the
// emulator's own. Sent when the console changes (the emulator's window title changes with its core), never per frame.
void SyncConsoleLook() {
    if (!g_hasCurrent || !ConsoleOf(g_current).perConsole) return;
    const std::wstring sec = SectionForProc(g_current);
    if (sec == g_consoleSent) return;
    const std::wstring program = SectionFor(g_current.path);
    // A console's own look (saved or unsaved) differs from the emulator's: send it, or send the emulator's look back
    // when the console shown until now had its own. The game starts with the emulator's look, so a console without
    // one needs nothing.
    auto own = [&](const std::wstring& s) { return !s.empty() && s != program && !(s == g_section ? g_look : LoadLook(s)).Nothing(); };
    if (g_games.Contains(g_current.path) && (own(sec) || own(g_consoleSent))) PushTo(WideToUtf8(program), SettingsOf(sec));
    g_consoleSent = sec;
    // The CRT filter tab follows when it shows this emulator.
    if (g_section != sec && SectionProgram(WideToUtf8(g_section)) == WideToUtf8(program)) FollowGameSoon();
}

// A listed game runs with anti-cheat that wasn't there when the Vulkan loader's list was made. Where the files around the
// game show it, the list leaves the game out from now on. Where only the running game does, the game leaves Phosphor's
// list, because a check before the next start wouldn't find it. Its look is kept.
void LeaveToAntiCheat(GameList& list, const ProcInfo& p) {
    if (!list.Contains(p.path) || !list.AntiCheatOf(p.path).empty()) return;
    ApplyGames();   // looks again
    if (!list.AntiCheatOf(p.path).empty()) return;
    list.Remove(p.path);
    ApplyGames();
}

void SetCurrent(const ProcInfo& p) {
    g_hidden = ProcInfo{};
    const bool same = g_hasCurrent && g_current.pid == p.pid;
    if (!same) {
        ClearCurrent();
        g_procHandle = OpenProcess(SYNCHRONIZE, FALSE, p.pid);
        if (g_procHandle)
            RegisterWaitForSingleObject(&g_wait, g_procHandle, OnProcessExit, (PVOID)(uintptr_t)p.pid, INFINITE,
                                        WT_EXECUTEONLYONCE);
    }
    g_current = p;
    g_hasCurrent = true;
    OpenStatus(p.pid);
    ReadStatus();
    AddCaseVariant();
    if (!p.antiCheat.empty()) {
        if (g_control) __atomic_store_n(&g_control->stayOutOf, p.pid, __ATOMIC_RELEASE);   // the filter may be in it already
        LeaveToAntiCheat(g_games, p);
        LeaveToAntiCheat(g_players, p);
    }
    MaybeLoadDx(p);
    SyncScreenFilter();
    if (!same) {
        // Edit the game that just came up, if Phosphor is on for it; otherwise keep the current selection.
        if (g_games.Contains(p.path)) {
            g_games.SetPlayed(p.path);
            g_games.Save();
            FollowGameSoon();
        }
    }
    SyncConsoleLook();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// How likely a process is the game the user means. 0 = not a game (game_filter.h).
int Score(const ProcInfo& p) {
    if (IsPlayerApp(p.path)) return 0;
    GameFacts f;
    f.filtered = HasStatus(p.pid);
    f.listed = g_games.Contains(p.path);
    if (p.small && !f.listed && !f.filtered) return 0;
    f.notGame = IsIgnoredProcess(p.path);
    f.vulkanOrD3D12 = p.vulkan || p.d3d12;
    f.otherApi = p.d3d11 || p.d3d10 || p.opengl || p.d3d9 || p.legacy;
    f.fullscreen = p.fullscreen;
    f.emulator = IsEmulator(p.path);
    f.evidence = p.evidence;
    return GameScore(f);
}

void Rescan() {
    if (g_screenshotDemo) return;
    if (g_hasCurrent) {
        ProcInfo fresh;
        if (InspectProcess(g_current.pid, MainWindowOf(g_current.pid), fresh) && Score(fresh) > 0) {
            SetCurrent(fresh);
            return;
        }
        ClearCurrent();   // gone, or ignored now
    }
    int best = 0;
    ProcInfo pick;
    for (const auto& p : ListWindowProcesses()) {
        if (IsPlayer(p.path)) MaybeLoadPlayer(p);
        int s = Score(p);
        if (s > best) best = s, pick = p;
    }
    if (best > 0 && g_hidden.path.empty()) SetCurrent(pick);   // the row of the one just ignored stays: a click on its box can be what brings Phosphor up
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// Nothing more to find out about this program: it can't be a game, or Phosphor is on for it and is in it or has to stay out.
bool Settled(const ProcInfo& p) {
    if (!g_games.Contains(p.path) && !IsPlayer(p.path)) return IsIgnoredProcess(p.path);
    const DxEntry* dx = FindDx(p);   // one that failed is tried again
    return p.dxModule || !p.antiCheat.empty() || HasStatus(p.pid) || (dx && dx->state == DxState::Loaded);
}

// Takes the program in front as the game, or as a player. False: look again later, it may still be starting.
bool LookAt(HWND w) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (!pid || pid == GetCurrentProcessId()) return true;
    const bool shown = g_hasCurrent && pid == g_current.pid;
    const bool realWindow = shown && w != g_current.window && !(AppSized(g_current.window) && IsAppWindow(g_current.window));   // after a splash
    if (shown && !realWindow) {
        if (Settled(g_current)) return true;
        w = g_current.window;   // not a dialog of it
    }
    if (!IsAppWindow(w)) return false;
    ProcInfo p;
    if (!InspectProcess(pid, w, p)) return false;
    if (shown && !p.readable && g_current.readable) return false;   // for a moment: the card keeps what it knows
    if (IsPlayerApp(p.path)) {   // 0.16: a video player comes up: Phosphor goes in if it's listed, never as the game
        if (IsPlayer(p.path)) MaybeLoadPlayer(p);
        else if (!g_players.Contains(p.path)) NoteSeenPlayer(p.path);
        return Settled(p);
    }
    // A game Phosphor is on for stays shown unless another one comes up; any other program shown gives way to the
    // program in front (Alt+Tab from the Xbox app to its game). Never-games (Notepad, browsers) never come up.
    if (shown || FollowForeground(g_hasCurrent ? Score(g_current) : 0, Score(p))) SetCurrent(p);
    return Settled(p);
}

// The program in front, looked at when it comes up and then 1, 2, 4, 8, 16, 32 and 64 seconds later, then once every 64 seconds,
// until it is settled.
// A game that is still starting can be kept off the screen, have no graphics API yet or not let its DLLs be listed; until
// 0.55.0 Phosphor looked once, and such a game got no filter until the player switched away and back.
struct {
    HWND window = nullptr;
    int seconds = 0;   // since it came up; -1: settled
} g_front;

void LookAtFront(HWND w) {
    g_front = {w, LookAt(w) ? -1 : 0};
}

void CALLBACK OnForeground(HWINEVENTHOOK, DWORD, HWND w, LONG idObject, LONG, DWORD, DWORD) {
    if (idObject == OBJID_WINDOW && w) LookAtFront(w);
}

void OnFrontTimer() {   // once a second
    const HWND w = GetForegroundWindow();
    if (!w) return;
    if (w != g_front.window) return LookAtFront(w);   // Windows didn't tell
    if (g_front.seconds < 0) return;
    const int s = ++g_front.seconds;
    if (((s & (s - 1)) == 0 || s % 64 == 0) && LookAt(w)) g_front.seconds = -1;
}

void StepPresetForGame(int dir);
void StepLinesForGame(int steps);

void OpenOverGame(DWORD pid);
void OverlayOverGame(DWORD pid);
void ShowAnswer();

void OnGameEvent(DWORD pid, int event) {
    if (event == kEventSettings) return OpenOverGame(pid);
    if (event == kEventOverlay) return OverlayOverGame(pid);
    if ((event & 0xffff) == kEventLines) {
        if (g_hasCurrent && pid == g_current.pid) StepLinesForGame(EventSteps(event));
        return;
    }
    if (g_hasCurrent && pid == g_current.pid && (event == kEventPresetNext || event == kEventPresetPrev)) {
        StepPresetForGame(event == kEventPresetNext ? 1 : -1);
        return;
    }
    if (event == kEventNextProfile) {
        if (!CurrentListed() || pid != g_current.pid) return;
        const std::wstring section = SectionForProc(g_current);
        const Profiles p = section == g_section ? g_look : LoadLook(section);
        if (p.Next() != p.active) UseProfile(section, p.Next());
        return;
    }
    if (g_hasCurrent && pid == g_current.pid) {
        // The screen copy starts with the saved settings: send what the app shows, unsaved changes too.
        if (event == kEventStarted && ScreenCopied(g_current)) PushTo(WideToUtf8(SectionFor(g_current.path)), SettingsOf(SectionForProc(g_current)));
        OpenStatus(pid);
        ReadStatus();
        // 0.38: RetroArch's title names its core ("RetroArch Genesis Plus GX 1.7.4"); a new title, a new console.
        if (event == kEventTick && g_current.window && ConsoleOf(g_current).perConsole) {
            wchar_t title[256] = {};
            GetWindowTextW(g_current.window, title, 256);
            ProcInfo fresh;
            if (g_current.title != title && InspectProcess(pid, g_current.window, fresh)) {
                g_current = fresh;
                SyncConsoleLook();
            }
        }
        if (event == kEventHotkey && g_statusValid && !OldFilterInGame() && CurrentListed()) {
            // Ctrl+F10 is the game's Filter switch, and Ctrl+F11 its mask.
            ChangeLook(SectionForProc(g_current), [](Profiles& p) {
                p.live.enabledAtStart = g_lastStatus.filterOn != 0;
                if (g_lastStatus.mask < 0 || g_lastStatus.mask > 3 || g_lastStatus.mask == p.live.mask) return;
                p.live.mask = g_lastStatus.mask;
                p.live.model = kModelCustom;
            }, false);
        }
        if (event == kEventFound) ShowAnswer();
        SyncWindowsHdr();
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    }
    if (IsPlayerPid(pid)) {   // a video player's filter: not a game
        NotePlayerHdr(pid);
        return;
    }
    // Keep showing the game already shown, also while a listed one that just came up has no filter yet.
    if (event == kEventTick && g_hasCurrent && (g_statusValid || g_games.Contains(g_current.path))) return;
    ProcInfo p;
    if (!InspectProcess(pid, MainWindowOf(pid), p)) return;
    if (IsPlayerApp(p.path)) {
        RememberPlayerPid(p);
        NotePlayerHdr(pid);
        return;
    }
    SetCurrent(p);
}
// ---------------------------------------------------------------- what the game card says

// The graphics API a game uses, as the card names it. Empty when none of the known ones is loaded.
std::wstring ApiName(const ProcInfo& p) {
    if (LegacyOnly(p)) return L"DirectX 8 or older";
    if (p.legacy && p.wrapper && !VulkanLayerPath(p)) return L"DirectX 8, translated";
    if (VulkanInUse(p)) return L"Vulkan";
    if (OpenGlInUse(p)) return L"OpenGL";
    if (p.d3d12) return L"DirectX 12";
    if (VulkanLayerPath(p)) return L"Vulkan";
    if (p.d3d11) return L"DirectX 11";
    if (p.d3d10) return L"DirectX 10";
    if (p.opengl) return L"OpenGL";
    if (p.d3d9) return L"DirectX 9";
    if (p.vulkan) return L"Vulkan";
    return L"";
}

std::wstring ApiName(uint32_t api) {
    switch (api) {
    case kApiVulkan: return L"Vulkan";
    case kApiD3D12: return L"DirectX 12";
    case kApiD3D11: return L"DirectX 11";
    case kApiD3D10: return L"DirectX 10";
    case kApiOpenGL: return L"OpenGL";
    case kApiD3D9: return L"DirectX 9";
    default: return L"";
    }
}

// The module filters this game (Direct3D 9-12 or OpenGL).
bool ModuleApi(const ProcInfo& p) { return !VulkanInUse(p) && (p.d3d12 || p.d3d11 || p.d3d10 || p.opengl || p.d3d9); }

struct CardView {
    std::wstring name, status;
    std::wstring tip;                  // the status line's tooltip
    COLORREF color = col::text;        // of the status
    bool warning = false;              // the status starts with "Warning:"
    bool canToggle = false;            // there is a program, and its switch works
    bool report = false;               // the filter has a problem: "Learn more" and "Save report"
    bool fine = false;                 // the filter shows
};

std::wstring Ms(float ms) {
    wchar_t buf[64];
    std::swprintf(buf, 64, L"%.2f ms per frame", ms);
    return buf;
}

CardView BuildCard() {
    CardView v;
    v.color = col::text;
    if (!g_hasCurrent && g_hidden.path.empty()) {
        v.name = L"No game running";
        v.status = L"Start a game and Phosphor finds it";
        v.tip = L"Keep Phosphor open while you play, in its window or the tray.";
        v.color = col::muted;
        return v;
    }
    const ProcInfo& p = g_hidden.path.empty() ? g_current : g_hidden;
    v.name = GameName(p.path, p.title);
    const bool listed = g_games.Contains(p.path), copied = ScreenCopied(p);
    std::wstring api = g_statusValid && g_lastStatus.version >= 3 && !copied ? ApiName(g_lastStatus.api) : ApiName(p);
    if (copied && !api.empty()) api += L", screen copy";
    const std::wstring running = api.empty() ? L"Running" : L"Running \u00b7 " + api, exe = FileName(p.path);
    v.status = running;
    v.tip = exe + L".";
    if (!g_hidden.path.empty()) return v;
    auto say = [&](COLORREF color, const std::wstring& status, const std::wstring& tip, bool report = false) {
        v.color = color;
        v.status = status;
        v.tip = tip;
        v.report = report;
    };

    if (!p.antiCheat.empty()) {
        say(col::bad, L"The filter stays out: this game has anti-cheat", p.antiCheat + L" found. It can treat a filter as cheating.");
        return v;
    }
    if (!p.readable && !g_statusValid) {
        say(col::bad, L"Phosphor can't look inside this game", L"It runs as administrator or is protected.");
        return v;
    }
    v.canToggle = true;
    if (!listed) {
        if (g_statusValid && g_lastStatus.filterOn) {
            say(col::warn, L"Removed, the filter stays until the game closes", exe + L".");
        } else {
            v.warning = true;
            v.status = L"Warning: may trigger anti-cheat in online games";
            v.tip = exe + (api.empty() ? L", running." : L", running with " + api + L".");
        }
        return v;
    }
    if (g_statusValid) {
        const StatusBlock& st = g_lastStatus;
        const bool dx12 = st.api == kApiD3D11 || st.api == kApiD3D12;
        if (OldFilterInGame()) {
            say(col::warn, L"Restart the game to use the new filter", L"It still has the filter from before the update.");
        } else if (st.output == 2) {
            // The Experimental build filters HDR games (DirectX 11 and 12) once HDR is on in Phosphor.
            if (st.api == kApiD3D9) say(col::warn, L"Phosphor can't filter this picture format", L"The game draws in a format the filter doesn't know.", true);
            else if (!kExperimentalBuild || !dx12) say(col::warn, L"Turn off HDR in the game to filter it", L"This game is in HDR.");
            else if (st.hdr == kHdrAsk)
                say(col::warn, L"Pick an HDR mode on the CRT filter tab", L"Phosphor can't tell if this game has its own HDR. HDR mode is on the Picture page.");
            else if (st.hdr == kHdrOff) say(col::warn, L"Turn on HDR on the CRT filter tab", L"HDR is on in this game, and the filter needs it too.");
            else say(col::warn, L"Phosphor can't filter this game's HDR format", L"Turn off HDR in the game to filter it.", true);
        } else if (st.filterOn && !st.enabled && st.output == 1 && st.frames > 0) {
            // On, set up before, but the last frames passed through: the pass is rebuilding or gave up.
            say(col::warn, L"The filter isn't showing right now",
                L"Phosphor tries again by itself." +
                    (g_hotkeys.reload ? L" " + Utf8ToWide(HotkeyName(g_hotkeys.reload)) + L" in the game restarts it." : std::wstring()),
                true);
        } else if (st.filterOn && st.output == kOutputCantDraw) {
            say(col::bad, L"The filter can't draw in this game", L"Save a report to get help.", true);
        } else if (st.filterOn && st.output == 0) {
            // Not for a screen copy: it may stand still on a still picture.
            if (!copied && NothingDrawn(true, 0, GetTickCount64() - g_undrawnSince))
                say(col::text, L"The filter hasn't shown yet", L"If it stays that way, save a report to get help.", true);
            else v.status = L"Starting the filter";
        } else if (st.filterOn) {
            v.fine = true;
            if (st.output == 1 && st.gpuMs >= 0) v.tip = exe + L". The filter takes " + Ms(st.gpuMs) + L".";
            const std::wstring note = ScreenTextFixNote(ScreenTextFixRunning(), p.fullscreen);
            if (!note.empty()) say(col::warn, L"Pause OLEDTextFix while you play", note);
            else if (st.hdr == kHdrActive || st.hdr == kHdrGame) v.status += L" \u00b7 HDR on";
            else if (st.hdr == kHdrRestart || (kExperimentalBuild && !copied && st.version >= 3 && st.api != kApiVulkan && WantsHdrCopy(p)))
                say(col::warn, L"Restart the game to show it in HDR", v.tip);
            else if (st.hdr == kHdrWaiting && copied) say(col::text, L"HDR starts once Windows HDR is on", L"It has to be on for the game's screen.");
            else if (st.hdr == kHdrWaiting) say(col::text, L"HDR starts when the picture changes size", L"Press Alt+Enter twice in the game if it doesn't.");
            else if (st.hdr == kHdrNotThisGame)
                say(col::text, running + L" \u00b7 HDR not possible", kExperimentalBuild ? L"If the game has its own HDR, turn that on." : L"Phosphor can't show this game in HDR.");
            else if (st.hdr == kHdrUnsupported)
                say(col::text, running + L" \u00b7 HDR not possible", kExperimentalBuild ? L"Pick Screen copy as the HDR mode on the CRT filter tab." : L"HDR needs a DirectX 11 or 12 game.");
        }
        return v;
    }
    if (!InfoOf(SectionForProc(p)).on) return v;   // nothing to say about a filter that is off
    if (VulkanLayerPath(p)) {
        if (p.created < g_games.AddedTime(p.path) || !g_games.ContainsExact(p.path))
            say(col::warn, L"Restart the game to load the filter", L"Vulkan games load it when they start.");
        else if (!g_foreign.empty()) say(col::bad, L"Vulkan Configurator is blocking Phosphor", L"Close it, then restart the game.");
        else say(col::bad, L"The filter didn't load", L"The game may bring an old Vulkan loader. Save a report to get help.", true);
        return v;
    }
    const DxEntry* dx = FindDx(p);
    if (dx && dx->state == DxState::Failed) {
        std::wstring why = DxLoadError(dx->error);
        why[0] = towupper(why[0]);
        say(col::bad, L"The filter couldn't start in this game", why + L".", true);
    } else if ((p.is32bit ? g_dxModule32 : g_dxModule).empty()) {
        say(col::bad, L"Some of Phosphor's files are missing", L"Unzip everything from the download into one folder, then start Phosphor again.");
    } else if (copied) {
        say(col::text, L"The filter starts in full screen", L"It starts when the game is in front and fills the screen.");
    } else if (LegacyOnly(p)) {
        if (kExperimentalBuild && OldGame(p) && g_oldGames && p.dxModule) say(col::warn, L"Restart the game to start the filter", exe + L".");
        else
            say(col::warn, L"This game needs DXVK or dgVoodoo2",
                kExperimentalBuild && OldGame(p) && !g_oldGames ? L"It uses DirectX 8 or older. Or turn on DirectX 8 and older in Options."
                                                                : L"It uses DirectX 8 or older, which the filter can't draw in.", true);
    } else if (ModuleApi(p) && dx && dx->state == DxState::Loaded && NoPictureComes(false, GetTickCount64() - dx->loaded)) {
        say(col::warn, L"No picture from this game yet", L"If you can see the game, restart it with Phosphor open.", true);
    } else if (ModuleApi(p)) {
        v.status = L"Starting the filter";
    } else {
        say(col::text, L"Waiting for the game to start", exe + L". The filter works with Vulkan, OpenGL and DirectX 9 to 12.");
    }
    return v;
}

// ---------------------------------------------------------------- Save report (0.56; report.h)

struct SeenGame {
    std::wstring path, section;
    ReportGame about;
};
std::vector<SeenGame> g_seen;   // the games since Phosphor was opened, the newest last

// Keeps what the Games tab says about the running game, for a report made after it closed.
void NoteSeen() {
    if (!g_hasCurrent || g_screenshotDemo) return;
    ReadStatus();   // the last frames bring no news; the block stays readable after the game has closed
    if (!g_statusValid && !g_games.Contains(g_current.path)) return;
    const ProcInfo& p = g_current;
    const CardView card = BuildCard();
    SeenGame s{p.path, SectionForProc(p), {}};
    s.about.name = WideToUtf8(card.name);
    s.about.exe = WideToUtf8(FileName(p.path));
    s.about.card = WideToUtf8(card.status + (card.report ? L". " + card.tip : std::wstring()));
    const std::wstring api = g_statusValid ? ApiName(g_lastStatus.api) : ApiName(p);
    s.about.facts.push_back(WideToUtf8(api.empty() ? L"No graphics API found" : api) + (p.is32bit ? ", 32-bit" : ", 64-bit") +
                            (p.fullscreen ? ", full screen" : ", in a window") + (p.wrapper ? ", graphics files of its own" : ""));
    if (g_statusValid) {
        const StatusBlock& st = g_lastStatus;
        s.about.facts.push_back("Pictures: " + std::to_string(st.frames) + ", output " + std::to_string(st.output) + ", drawing " +
                                std::to_string(st.enabled) + ", HDR " + std::to_string(st.hdr) + ", lines " + std::to_string(st.sourceLines));
    }
    g_seen.erase(std::remove_if(g_seen.begin(), g_seen.end(), [&](const SeenGame& o) { return o.path == p.path; }), g_seen.end());
    if (g_seen.size() >= 10) g_seen.erase(g_seen.begin());
    g_seen.push_back(s);
}

void SaveReport() {
    if (g_dirty) CommitEdit();
    NoteSeen();
    const auto file = [](const std::wstring& path) {
        std::string text;
        ReadFileBytes(path, text);
        return text;
    };
    const auto utf8 = [](const std::vector<std::wstring>& list) {
        std::vector<std::string> out;
        for (const auto& s : list) out.push_back(WideToUtf8(s));
        return out;
    };
    ReportInfo r;
    SYSTEMTIME t{};
    GetLocalTime(&t);
    char made[32];
    std::snprintf(made, sizeof(made), "%04d-%02d-%02d %02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    r.made = made;
    r.version = std::string(PHOSPHOR_VERSION_STRING) + (kExperimentalBuild ? " Experimental" : " Stable");
    r.system = WideToUtf8(WindowsText());
    r.cards = utf8(GraphicsCards());
    r.screens = utf8(Screens());
    r.hide = utf8(OwnerNames());
    for (auto it = g_seen.rbegin(); it != g_seen.rend(); ++it) {
        ReportGame g = it->about;
        g.running = g_hasCurrent && g_current.path == it->path;
        g.settings = IniSection(file(ProfilesDirW() + L"\\" + it->section + L".ini"), "profile");
        const std::wstring program = Utf8ToWide(SectionProgram(WideToUtf8(it->section)));
        if (g.settings.empty() && program != it->section) {   // a console with no look of its own has the emulator's
            g.settings = IniSection(file(ProfilesDirW() + L"\\" + program + L".ini"), "profile");
            if (!g.settings.empty()) g.facts.push_back("It uses the emulator's settings.");
        }
        if (const Profiles p = LoadLook(it->section); p.NeedsSave()) g.facts.push_back("It has changes that aren't saved.");
        r.games.push_back(g);
    }
    const std::string ini = file(DataDirW() + L"\\phosphor.ini");
    r.defaults = IniSection(ini, "default");
    r.shortcuts = IniSection(ini, "hotkeys");
    r.log = file(DataDirW() + L"\\phosphor.log");

    std::string text;
    for (char c : ReportText(r)) {
        if (c == '\n') text += '\r';
        text += c;
    }
    const std::wstring path = DataDirW() + L"\\" + Utf8ToWide(kReportFile);
    if (!WriteFileUtf8(path, text)) {
        ShowMessage(g_hwnd, DlgIcon::Error, L"Couldn't save the report", L"Phosphor can't write to its Data folder. Free some space or move Phosphor, then try again.");
        return;
    }
    // The folder opens with the file selected, ready to drag into a message.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    PIDLIST_ABSOLUTE item = nullptr;
    const bool shown = SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &item, 0, nullptr)) && SUCCEEDED(SHOpenFolderAndSelectItems(item, 0, nullptr, 0));
    CoTaskMemFree(item);
    if (SUCCEEDED(com)) CoUninitialize();
    if (!shown) ShellExecuteW(g_hwnd, L"open", DataDirW().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
// ---------------------------------------------------------------- settings shown (live values when the game runs)

// The filter in the game shown answers, and it has these settings.
bool RunsNow(const std::wstring& section) {
    return g_hasCurrent && g_statusValid && !OldFilterInGame() && CurrentListed() && section == SectionForProc(g_current);
}
bool SelectedIsLive() { return RunsNow(g_section); }
// The game whose settings the CRT filter tab shows is the one running now.
bool SelectedIsRunning() { return g_hasCurrent && g_section == SectionForProc(g_current); }

// The name of the look a section has: its preset or CRT model.
std::wstring LookName(const Settings& s);

const GameInfo& InfoOf(const std::wstring& section) {
    for (const auto& i : g_infos)
        if (i.section == section) return i;
    const Profiles p = section == g_section ? g_look : LoadLook(section);
    GameInfo i;
    i.section = section;
    i.on = p.live.enabledAtStart;
    i.active = p.active;
    i.count = p.Count();
    for (int n = 0; n <= kProfiles; ++n) {
        i.has[n] = p.has[n];
        if (n == p.active && (n || p.Changed())) i.look[n] = LookName(p.live) + L" \u00b7 " + ResolutionText(p.live, false);
        else if (n && p.has[n]) i.look[n] = LookName(p.saved[n]) + L" \u00b7 " + ResolutionText(p.saved[n], false);
    }
    g_infos.push_back(i);
    return g_infos.back();
}

// A game's Filter switch: what the filter says while the game runs, else what is saved.
bool FilterOnFor(const std::wstring& section) {
    return RunsNow(section) ? g_lastStatus.filterOn != 0 : InfoOf(section).on;
}

int ShownMask() {
    if (SelectedIsLive() && g_lastStatus.mask >= 0 && g_lastStatus.mask <= 3) return g_lastStatus.mask;
    return g_edit.mask;
}

// Settings that do nothing right now are hidden, not dimmed (0.52): without a mask, a bezel or a curve. So are the ones
// about games in the video look; the rows under them move up (0.16).
bool RowShown(int id) {
    // Real composite: only for the cables that carried composite video (0.26).
    if (id == W_COMPOSITE) return g_edit.cable == 3 || g_edit.cable == 4;
    if (id == W_HDR_WHITE || id == W_HDR_MODE) return kExperimentalBuild && g_edit.hdrOutput;
    if (id == W_MASKSIZE || id == W_MASKSTR || id == W_HIGHLIGHT) return ShownMask() != 0;
    if (id == W_MASK_SOFT) return ShownMask() == 1;   // grille only (other masks look the same)
    if (id == W_BEZEL_EXT || id == W_BEZEL_COLOR || id == W_BEZEL_SIZE || id == W_BEZEL_REFL || id == W_BEZEL_GLOW) return g_edit.bezel != 0;
    if (id == W_CURVETYPE) return g_edit.curve > 0.0f;
    return !(IsVideoSection() && (id == W_CONTENT || id == W_EVEN || id == W_TATE || id == W_LEVELS || id == W_DITHER));
}

const SliderDef* SliderFor(int id) {
    for (const auto& s : kSliders)
        if (s.id == id) return &s;
    return nullptr;
}

int MaskSizeIndex() {
    for (int i = 0; i < (int)std::size(kMaskSizes); ++i)
        if (g_edit.maskSize == kMaskSizes[i]) return i;
    return 1;
}

int TextSizeIndex() { return textsize::IndexOf(g_textSize); }

// The profiles a control offers: the saved ones, and with all also Default and the next unused one ("Add").
std::vector<int> ProfileChoices(const bool (&has)[kProfiles + 1], int active, bool all) {
    std::vector<int> out;
    if (all) out.push_back(0);
    bool free = false;
    for (int n = 1; n <= kProfiles; ++n) {
        if (has[n] || (all && n == active)) out.push_back(n);
        else if (all && !free) out.push_back(n);
        free = free || !has[n];
    }
    return out;
}
int SegmentIndex(int id) {
    switch (id) {
    case W_CONTENT: return g_edit.decimateX ? 1 : 0;
    case W_MASK: return ShownMask();
    case W_MASKSIZE: return MaskSizeIndex();
    case W_CURVETYPE: return g_edit.curveType == 1 ? 1 : 0;
    case W_BEZEL_COLOR: return g_edit.bezelColor == 1 ? 1 : 0;
    case W_BEZEL_EXT: return g_edit.bezelExtended ? 2 : g_edit.bezelFit ? 1 : 0;
    case W_LEVELS: return g_edit.videoLevels == 1 ? 1 : 0;
    case W_UPD_CHANNEL: return ExperimentalChannel() ? 1 : 0;
    default: return -1;
    }
}

std::vector<std::wstring> SegmentLabels(int id) {
    auto list = [](const auto& names) { return std::vector<std::wstring>(std::begin(names), std::end(names)); };
    switch (id) {
    case W_CONTENT: return list(kContentLabels);
    case W_MASK: return list(kMaskLabels);
    case W_MASKSIZE: return list(kMaskSizeLabels);
    case W_CURVETYPE: return list(kCurveTypeLabels);
    case W_BEZEL_COLOR: return list(kBezelColorLabels);
    case W_BEZEL_EXT: return list(kBezelFitLabels);
    case W_LEVELS: return list(kLevelLabels);
    case W_OPT_THEME: return list(kThemeLabels);
    case W_UPD_CHANNEL: return list(kChannelLabels);
    default: return {};
    }
}
bool SwitchOn(int id) {
    switch (id) {
    case W_EVEN: return g_edit.evenLines;
    case W_TATE: return g_edit.verticalGame;
    case W_DITHER: return g_edit.ditherBlend;
    case W_MASK_SOFT: return g_edit.maskSoft;
    case W_OPT_CLOSE: return g_closeToTray;
    case W_OPT_OLED: return g_oledCare;
    case W_OPT_VIDEOS: return g_videosOn;
    case W_OPT_AUTOSAVE: return g_autosave;
    case W_OPT_OLDGAMES: return g_oldGames;
    case W_OPT_STARTUP: return StartsWithWindows();
    default: return false;
    }
}

// Values picked from a list, or stepped through with the arrow keys.
int ResolutionCount() {
    int n = 0;
    ResolutionChoices(IsVideoSection(), &n);
    return n;
}
int StepperCount(int id) {
    return id == W_LINES ? ResolutionCount() : id == W_CABLE || id == W_BEZEL ? 5
         : id == W_COMPOSITE ? 4 : id == W_HDR_MODE ? (IsVideoSection() ? 3 : 4) : id == W_SHAPE ? kShapeCount : kPhosphorsCount;
}
int StepperIndex(int id) {
    return id == W_HDR_MODE ? std::clamp(g_edit.hdrGame, 0, StepperCount(id) - 1)
         : id == W_LINES ? ResolutionIndex(g_edit, IsVideoSection())   // -1: Custom
         : id == W_CABLE ? std::clamp(g_edit.cable, 0, 4)
         : id == W_SHAPE ? std::clamp(g_edit.aspect, 0, kShapeCount - 1)
         : id == W_BEZEL ? std::clamp(g_edit.bezel, 0, 4) : id == W_COMPOSITE ? std::clamp(g_edit.composite, 0, 3)
         : PhosphorPosition(g_edit.phosphors);
}
// The lines the filter draws in the game being edited, as it reports them: Auto follows the game (0.57). 0: not running.
int LiveLines() {
    return FollowsLines(g_edit, IsVideoSection()) && g_hasCurrent && g_statusValid && g_section == SectionForProc(g_current) ? (int)g_lastStatus.sourceLines : 0;
}
std::wstring StepperText(int id) {
    if (id == W_LINES) {
        Settings shown = g_edit;
        if (const int lines = LiveLines()) shown.sourceLines = lines;
        return ResolutionText(shown, IsVideoSection());
    }
    return ChoiceText(id, StepperIndex(id)).first;
}

// Controls that change how the tube looks: touching one makes the CRT model "Manual".
bool IsLookControl(int id) {
    return id == W_SCAN || id == W_MASK || id == W_MASKSIZE || id == W_MASKSTR || id == W_HIGHLIGHT || id == W_MASK_SOFT || id == W_GLOW ||
           id == W_CABLE || id == W_RING || id == W_BLUR || id == W_GAMMA || id == W_TEMP || id == W_SAT || id == W_PHOS ||
           id == W_BRIGHT;   // not the tube and bezel: they are kept apart from the model's look
}

// ---------------------------------------------------------------- what the lists hold

struct GameRow {
    std::wstring path;   // empty for the defaults row
    std::wstring name;
};

std::wstring EntryName(const GameEntry& e) { return e.name.empty() ? GameName(e.path, L"") : e.name; }
bool IsCurrent(const std::wstring& path) { return g_hasCurrent && _wcsicmp(path.c_str(), g_current.path.c_str()) == 0; }
bool CurrentListed() { return g_hasCurrent && g_games.Contains(g_current.path); }

// The list on the Games tab: the default settings, then the games, sorted and filtered as the person chose. The running
// game isn't repeated: it is above the list.
std::vector<GameRow> Rows() {
    std::vector<GameRow> rows{{L"", L"Default settings"}};
    auto games = g_games.Distinct();
    std::stable_sort(games.begin(), games.end(), [](const GameEntry& a, const GameEntry& b) {
        if (g_sort == kSortPlayed && a.played != b.played) return a.played > b.played;
        if (g_sort != kSortName && a.added != b.added) return a.added > b.added;
        return _wcsicmp(EntryName(a).c_str(), EntryName(b).c_str()) < 0;
    });
    for (const auto& e : games) {
        if (IsCurrent(e.path)) continue;
        if (g_show != kShowAll && (e.antiCheat.empty() && InfoOf(SectionFor(e.path)).on) != (g_show == kShowOn)) continue;
        rows.push_back({e.path, EntryName(e)});
    }
    return rows;
}
// Every game by name, for the list of "Settings for".
std::vector<GameRow> AllRows() {
    std::vector<GameRow> rows{{L"", L"Default settings"}};
    for (const auto& e : g_games.Distinct()) rows.push_back({e.path, EntryName(e)});
    std::stable_sort(rows.begin() + 1, rows.end(), [](const GameRow& a, const GameRow& b) { return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0; });
    return rows;
}

// The selected one of these rows: 0 the default settings, -1 none of them.
int SelectedRow(const std::vector<GameRow>& rows) {
    if (IsDefaults()) return 0;
    for (int i = 1; i < (int)rows.size(); ++i)   // games can share a file name
        if (_wcsicmp(rows[i].path.c_str(), g_sectionPath.c_str()) == 0) return i;
    for (int i = 1; i < (int)rows.size(); ++i)
        if (Utf8ToWide(SectionProgram(WideToUtf8(g_section))) == SectionFor(rows[i].path)) return i;
    return -1;
}

const int kModelOrder[] = {kModelPvm, kModelBvm, kModelTrinitron, kModelConsumer, kModelArcade, kModelPc, kModelCustom};
constexpr int kModelSlots = 7;

// Tabs: g_tab 0 Games, 1 CRT filter, 2 Options, 3 Shortcuts, 4 Videos (shown while Options > "Videos tab" is on).
constexpr int kTabGames = 0, kTabFilter = 1, kTabOptions = 2, kTabKeys = 3, kTabVideos = 4;
std::vector<int> VisibleTabs() {
    std::vector<int> tabs{kTabGames, kTabFilter, kTabKeys, kTabOptions};
    if (g_videosOn) tabs.insert(tabs.begin() + 1, kTabVideos);
    return tabs;
}
int TabWidget(int tab) { return W_TAB_GAMES + tab; }
const wchar_t* TabName(int tab) {
    static const wchar_t* names[] = {L"Games", L"CRT filter", L"Options", L"Shortcuts", L"Videos"};
    return names[tab];
}

constexpr const wchar_t* kSupportUrl = L"https://ko-fi.com/eek9x";
constexpr const wchar_t* kSourceUrl = L"https://github.com/" PHOSPHOR_REPO;
constexpr const wchar_t* kGuideUrl = L"https://github.com/" PHOSPHOR_REPO L"/blob/main/docs/GUIDE.md";

// The height of the screen the mask is sized for (0.55): the running game's, else the main one. A screen turned on its
// side counts by its short side, the height of the games shown on it.
int MaskScreen() {
    if (g_screenshotDemo) return kMaskScreenHeight;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromWindow(g_hasCurrent ? g_current.window : nullptr, MONITOR_DEFAULTTOPRIMARY), &mi)) return kMaskScreenHeight;
    return std::min(mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top);
}
// Every screen's height, for what may have been picked for a game on another one.
std::vector<int> MaskScreens() {
    std::vector<int> all{MaskScreen()};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR, HDC, LPRECT r, LPARAM to) -> BOOL {
        ((std::vector<int>*)to)->push_back(std::min(r->right - r->left, r->bottom - r->top));
        return TRUE;
    }, (LPARAM)&all);
    return all;
}
Settings FitToScreen(Settings s) {
    s.maskSize = FitMask(s.maskSize, MaskScreen());
    return s;
}
void UseModel(Settings& s, int m) {
    ApplyModel(s, m);
    s.maskSize = FitMask(s.maskSize, MaskScreen());
}

// ---- the sample picture (0.18)

std::map<std::wstring, GameTypeBefore> g_gameTypeBefore;   // per section
void PickResolution(Settings& s, int m) {
    if (m != kModelCustom && !IsVideoSection()) ModelResolution(s, m, g_gameTypeBefore[g_section]);
}

// The settings that picking a model would give (Manual: the values it would bring back).
Settings ModelSettings(int m) {
    Settings s = g_edit;
    if (m == g_edit.model) return s;
    if (m == kModelCustom) {
        const auto it = g_customLook.find(g_section);
        if (it != g_customLook.end()) CopyLook(it->second, s);
        s.model = kModelCustom;
    } else UseModel(s, m);
    if (m != kModelCustom && !IsVideoSection()) {
        GameTypeBefore before = g_gameTypeBefore[g_section];   // a copy: samples only look
        ModelResolution(s, m, before);
    }
    return s;
}

struct SampleBitmap {
    Settings look;
    int w = 0, h = 0, insetW = 0;
    double ppl = 0, cols = 0;
    std::vector<uint32_t> main;
    SampleInset inset;
};
// Drawn once per look and size and kept (newest last): painting only copies them. Freed when Phosphor is minimized.
std::vector<SampleBitmap> g_samples;
constexpr size_t kMaxSamples = 8;
void FreeSamples() { std::vector<SampleBitmap>().swap(g_samples); }

// Screen pixels per game line on the screen Phosphor is on, and the game picture's width in pixels.
void SampleScale(const Settings& s, double& ppl, double& cols) {
    MONITORINFO mi{sizeof(mi)};
    double mw = 3840, mh = 2160;
    if (GetMonitorInfoW(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
        mw = std::max(1L, mi.rcMonitor.right - mi.rcMonitor.left);
        mh = std::max(1L, mi.rcMonitor.bottom - mi.rcMonitor.top);
    }
    const double lines = std::clamp(s.sourceLines, 16, 2160);
    ppl = mh / lines;
    if (s.evenLines) ppl = std::max(1.0, std::floor(ppl));
    cols = s.sourceWidth > 0 ? (double)s.sourceWidth   // a PC mode's own width (0.23)
                             : lines * (s.aspect == 1 || s.aspect == 4 ? 4.0 / 3.0 : s.aspect == 2 ? 16.0 / 9.0 : mw / mh);
}

const SampleBitmap* SampleFor(const Settings& s, int w, int h, int insetW) {
    double ppl, cols;
    SampleScale(s, ppl, cols);
    auto same = [&](const SampleBitmap& b) {
        return b.w == w && b.h == h && b.insetW == insetW && b.ppl == ppl && b.cols == cols && SameLook(b.look, s) && b.look.blackLevel == s.blackLevel && b.look.composite == s.composite && b.look.ditherBlend == s.ditherBlend &&
               b.look.sourceLines == s.sourceLines && b.look.decimateX == s.decimateX;
    };
    for (const auto& b : g_samples)
        if (same(b)) return &b;
    // While a slider is dragged the picture keeps the last one drawn at this size and is drawn again on release.
    if (g_dragSlider != W_NONE)
        for (auto it = g_samples.rbegin(); it != g_samples.rend(); ++it)
            if (it->w == w && it->h == h && it->insetW == insetW) return &*it;
    if (g_samples.size() >= kMaxSamples) g_samples.erase(g_samples.begin());
    SampleBitmap b;
    b.look = s;
    b.w = w; b.h = h; b.insetW = insetW; b.ppl = ppl; b.cols = cols;
    SampleView view;
    view.width = w; view.height = h; view.pixelsPerLine = ppl; view.gameColumns = cols;
    RenderSample(s, view, b.main);
    b.inset = MakeSampleInset(b.main, w, h, insetW);
    g_samples.push_back(std::move(b));
    return &g_samples.back();
}

// ---------------------------------------------------------------- Videos tab (0.16)

// Players suggested under the list: known players installed in Program Files, or seen running this session.
struct Suggestion {
    std::wstring path, name;
    bool running = false;
    bool screen = false;   // 0.22: for the screen-copy filter (a browser or Store app)
    bool store = false;    // comes with Windows
};
std::vector<Suggestion> g_suggest;

void RefreshSuggestions() {
    g_suggest.clear();
    if (!g_videosOn) return;
    const auto listed = g_players.Distinct();
    auto add = [&](const std::wstring& path, const KnownPlayer& k, bool running) {
        if (g_games.Contains(path)) return;
        for (const auto& e : listed) {
            const KnownPlayer* lk = KnownPlayerFor(e.path);
            if (_wcsicmp(FileName(e.path).c_str(), FileName(path).c_str()) == 0 || (lk && wcscmp(lk->name, k.name) == 0)) return;
        }
        for (const auto& s : g_suggest)
            if (s.name == k.name) return;
        g_suggest.push_back({path, k.name, running});
    };
    for (const auto& p : g_seenPlayers)
        if (const KnownPlayer* k = KnownPlayerFor(p)) add(p, *k, true);
    wchar_t root[MAX_PATH];
    for (const wchar_t* var : {L"ProgramW6432", L"ProgramFiles", L"ProgramFiles(x86)"}) {
        const DWORD n = GetEnvironmentVariableW(var, root, MAX_PATH);
        if (!n || n >= MAX_PATH) continue;
        for (const auto& k : kKnownPlayers) {
            if (!k.dir) continue;
            const std::wstring dir = std::wstring(root) + L"\\" + k.dir + L"\\";
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW((dir + k.exe).c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) continue;
            FindClose(h);
            add(dir + fd.cFileName, k, false);   // the file's own spelling: Vulkan matches paths case by case
        }
    }
    // Browsers and Store apps, for the screen copy: installed browsers, then Photos and Media Player.
    const auto screenListed = g_screenApps.Distinct();
    auto addScreen = [&](const std::wstring& path, const KnownScreenApp& k) {
        for (const auto& e : screenListed)
            if (_wcsicmp(FileName(e.path).c_str(), k.exe) == 0) return;
        for (const auto& s : g_suggest)
            if (s.name == k.name) return;
        g_suggest.push_back({path, k.name, false, true, k.store});
    };
    for (const wchar_t* var : {L"ProgramW6432", L"ProgramFiles", L"ProgramFiles(x86)", L"LOCALAPPDATA"}) {
        const DWORD n = GetEnvironmentVariableW(var, root, MAX_PATH);
        if (!n || n >= MAX_PATH) continue;
        for (const auto& k : kKnownScreenApps) {
            if (!k.dir) continue;
            const std::wstring path = std::wstring(root) + L"\\" + k.dir + L"\\" + k.exe;
            if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) addScreen(path, k);
        }
    }
    for (const auto& k : kKnownScreenApps)
        if (k.store) addScreen(k.exe, k);
}

// The list: players added (with a Remove button), then suggestions (with an Add button).

std::string ReadBytes(const std::wstring& path);
// ---------------------------------------------------------------- presets (0.20)
// The presets that come with Phosphor (library.h), and the person's own, one <name>.phosphor file each in the Presets
// folder (preset.h). Nothing watches the folder: it is read again whenever a window with presets opens or one changes.

struct PresetEntry {
    std::wstring path;   // the file; of a built-in one only its name
    Preset p;
    bool own = false;    // one of the person's: it can be renamed and deleted
};
std::vector<PresetEntry> g_presets;
bool g_presetsRead = false;
// The preset whose look the edited settings have (cached for painting): -1 none.
struct { bool valid = false; Settings look; int index = -1; std::vector<int> screens; } g_activePreset;

std::wstring PresetsDirW() { return Utf8ToWide(PresetsDir()); }

void ReadPresets() {
    g_presets.clear();
    g_presetsRead = true;
    g_activePreset.valid = false;
    ForgetInfos();
    const std::vector<std::string> removed = RemovedPresets(ReadBytes(LibraryDir() + L"\\" + Utf8ToWide(kLibraryStateFile)));
    for (const BuiltInPreset& b : BuiltInPresets())
        if (std::find(removed.begin(), removed.end(), b.file) == removed.end()) g_presets.push_back({Utf8ToWide(b.file), b.preset, false});
    for (const std::wstring& dir : {PresetsDirW(), LibraryDir()}) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*.phosphor").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            if (fd.nFileSizeHigh || fd.nFileSizeLow > kPresetMaxBytes * 2) continue;
            if (dir == LibraryDir() && FindBuiltInPreset(WideToUtf8(Lower(fd.cFileName)))) continue;
            const std::wstring path = dir + L"\\" + fd.cFileName;
            const PresetRead r = ReadPreset(ReadBytes(path), PHOSPHOR_VERSION_STRING, WideToUtf8(Stem(path)));
            if (r.ok()) g_presets.push_back({path, r.preset, true});
        } while (FindNextFileW(h, &fd) && g_presets.size() < 500);
        FindClose(h);
    }
    std::stable_sort(g_presets.begin(), g_presets.end(), [](const PresetEntry& a, const PresetEntry& b) {
        if (a.own != b.own) return a.own;
        return _wcsicmp(Utf8ToWide(a.p.name).c_str(), Utf8ToWide(b.p.name).c_str()) < 0;
    });
}

const std::vector<PresetEntry>& Presets() {
    if (!g_presetsRead) ReadPresets();
    return g_presets;
}

int PresetOf(const Settings& s, const std::vector<int>& screens) {
    if (s.model != kModelCustom) return -1;
    const auto& list = Presets();
    for (int i = 0; i < (int)list.size(); ++i)
        if (PresetInUse(s, list[i].p, screens)) return i;
    return -1;
}

// The preset the edited settings match, or -1.
int ActivePreset() {
    if (g_edit.model != kModelCustom) return -1;
    Presets();
    const std::vector<int> screens = MaskScreens();
    if (!g_activePreset.valid || g_activePreset.screens != screens || !SamePageValues(g_activePreset.look, g_edit))
        g_activePreset = {true, g_edit, PresetOf(g_edit, screens), screens};
    return g_activePreset.index;
}

// A built-in preset's name without its category, which its group shows.
std::wstring PresetTitle(const PresetEntry& e) { return Utf8ToWide(e.own ? e.p.name : SplitPresetName(e.p.name).title); }

std::wstring LookName(const Settings& s) {
    const int preset = PresetOf(s, MaskScreens());
    return preset >= 0 ? PresetTitle(Presets()[preset]) : std::wstring(ModelName(std::clamp(s.model, 0, kModelCount - 1)));
}

// The presets by group (0.37): the person's own ("Custom"), then the others by the category their name starts with
// ("TV: ..."), in name order.
struct PresetGroup {
    std::wstring name;
    std::vector<int> items;   // indexes into Presets()
};
const wchar_t* const kOwnGroup = L"Custom";
std::vector<PresetGroup> PresetGroups() {
    std::vector<PresetGroup> out;
    const auto& list = Presets();
    for (int i = 0; i < (int)list.size(); ++i) {
        const std::wstring name = list[i].own ? std::wstring(kOwnGroup) : Utf8ToWide(SplitPresetName(list[i].p.name).category);
        auto it = std::find_if(out.begin(), out.end(), [&](const PresetGroup& g) { return g.name == name; });
        if (it == out.end()) out.push_back({name, {i}});
        else it->items.push_back(i);
    }
    return out;
}
std::wstring GroupOf(int preset) {
    for (const PresetGroup& g : PresetGroups())
        if (std::find(g.items.begin(), g.items.end(), preset) != g.items.end()) return g.name;
    return {};
}

// The preset for the console an emulator runs (0.38), when it should be suggested: Phosphor is on for the game and shows
// its filter, nothing was changed or saved for the game (or, in RetroArch, the console) yet, and the person hasn't said
// "Not now" for it.
struct PresetSuggestion {
    int preset = -1;                 // index in Presets(); -1: nothing to suggest
    std::wstring section, console;   // where Try it puts the preset
};
PresetSuggestion CurrentSuggestion(const CardView& card) {
    PresetSuggestion v;
    if (!g_suggestOn || !CurrentListed() || !card.fine) return v;
    const SuggestMatch m = ConsoleOf(g_current);
    if (!m.console || m.console->preset.empty()) return v;
    v.section = SectionForProc(g_current);
    v.console = Utf8ToWide(m.console->name);
    if (!(v.section == g_section ? g_look : LoadLook(v.section)).Nothing()) return v;
    if (std::find(g_suggestOff.begin(), g_suggestOff.end(), WideToUtf8(v.section)) != g_suggestOff.end()) return v;
    const auto& list = Presets();
    for (int i = 0; i < (int)list.size(); ++i)
        if (!list[i].own && WideToUtf8(list[i].path) == m.console->preset) v.preset = i;
    return v;
}

bool UpdateReady() { return !g_updVersion.empty() && g_updState == kUpdIdle; }
std::wstring UpdateButtonText() {
    if (g_updState == kUpdChecking) return L"Checking";
    if (g_updState == kUpdDownloading) return L"Downloading";
    if (!g_updVersion.empty() && g_updSwitch) return kExperimentalBuild ? L"Back to Stable" : L"Get Experimental";
    if (!g_updVersion.empty()) return L"Update to " + g_updVersion;
    return !g_updText.empty() ? L"Up to date" : L"Check for updates";
}

int ClientH();
std::wstring SelectedName();
// ---------------------------------------------------------------- layout

// The Vulkan warning, above everything else on the page.
constexpr float kBannerH = 40;
bool BannerShown() { return !g_foreign.empty() || !g_loaderError.empty(); }
float BodyY() { return kNavH + (BannerShown() ? kBannerH + 8 : 0); }
float ContentHeight() { return kHeight + BodyY() - kNavH; }

CardView g_card;             // the Games tab's top row
PresetSuggestion g_offer;    // the preset suggested there

const Widget* Find(int id) {
    for (const auto& w : g_widgets)
        if (w.id == id) return &w;
    return nullptr;
}

RECT GripRect() {
    RECT c;
    GetClientRect(g_hwnd, &c);
    return RECT{c.right - Px(kGrip), c.bottom - Px(kGrip), c.right, c.bottom};
}

// Where the next things go: positions are from the top of the page under the tabs (and under the warning).
struct {
    int layer = 0, list = -1;
    float up = 0;   // how far they are moved up, scrolled in a list
} g_put;

RECT At(float x, float y, float w, float h) { return Rc(x, BodyY() + y - g_put.up, w, h); }
Widget& Add(int id, Kind kind, const RECT& rc, const std::wstring& text = {}) {
    Widget w{id, kind, rc, text};
    w.layer = g_put.layer;
    w.list = g_put.list;
    g_widgets.push_back(w);
    return g_widgets.back();
}
void Say(const std::wstring& text, const RECT& rc, HFONT font = nullptr, COLORREF color = CLR_INVALID, UINT align = DT_LEFT) {
    g_texts.push_back({rc, text, font ? font : g_fontBody, color == CLR_INVALID ? col::text : color,
                       DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | align, g_put.layer, g_put.list});
}
void Put(Shape::Type type, const RECT& rc) { g_shapes.push_back({type, rc, g_put.layer, g_put.list}); }
void Line(float x0, float x1, float y) { Put(Shape::Line, At(x0, y, x1 - x0, 0)); }
// The name in front of a control, or with no name the area of a tooltip.
void AddLabel(const RECT& rc, int id, const wchar_t* name = L"") {
    g_labels.push_back({rc, id, name, g_put.layer, g_put.list});
    if (*name) Say(name, rc);
}
// How wide a text is, at 100%.
float WidthOf(const std::wstring& s, HFONT font = nullptr) {
    HDC dc = GetDC(g_hwnd);
    const SIZE size = TextSize(dc, font ? font : g_fontBody, s);
    ReleaseDC(g_hwnd, dc);
    return (size.cx + 1) / g_scale;
}
void Heading(const std::wstring& s, float x, float y, float w) { Say(s, At(x, y, w, 24), g_fontSection); }
// Buttons of the same width side by side, 8 apart.
void ButtonRow(float x, float w, float y, std::initializer_list<std::pair<int, const wchar_t*>> buttons) {
    const float each = (w - 8 * (buttons.size() - 1)) / buttons.size();
    for (const auto& [id, text] : buttons) {
        Add(id, kButton, At(x, y, each, kButtonH), text);
        x += each + 8;
    }
}
Widget& AddSwitch(int id, float x, float y, bool on) {   // y: of its row's 32 high controls
    Widget& w = Add(id, kSwitch, At(x, y + 4, 44, 24));
    w.on = on;
    return w;
}
// A box and its name. Returns where the name ends.
float AddCheck(int id, float x, float y, const wchar_t* name, bool on) {
    Add(id, kCheck, At(x, y + 7, 18, 18)).on = on;
    const float w = WidthOf(name);
    AddLabel(At(x + 26, y, w, 32), id, name);
    return x + 26 + w;
}
// "Learn more", 12 after what it is about.
void AddLearn(int id, float x, float y, float h) { Add(id, kLink, At(x, y, WidthOf(L"Learn more"), h), L"Learn more"); }

// The list area for the rows that follow; they are added with their place in the whole list, from y.
void BeginList(int list, const RECT& view, float top, float height, float content) {
    ListArea& l = g_lists[list];
    l.shown = true;
    l.view = view;
    l.height = height;
    l.content = content;
    l.pos = std::clamp(l.pos, 0.f, std::max(0.f, content - height));
    g_put = {0, list, l.pos - top};
}
void EndList() { g_put = {}; }
bool InView(const RECT& rc) { return g_put.list < 0 || (rc.bottom > g_lists[g_put.list].view.top && rc.top < g_lists[g_put.list].view.bottom); }

// The saved profiles of a game in its row: 1, 2, 3.
void AddMiniProfiles(int id, float x, float y, const GameInfo& info) {
    const auto choices = ProfileChoices(info.has, info.active, false);
    Widget& w = Add(id, kSegmented, At(x, y, kMiniW * choices.size() + 6, kButtonH));
    for (int i = 0; i < (int)choices.size(); ++i) {
        w.labels.push_back(std::to_wstring(choices[i]));
        if (choices[i] == info.active) w.selected = i;
    }
}

// The top row: the running game, or what was just marked "Ignore".
void LayoutNow() {
    g_card = BuildCard();
    g_offer = CurrentSuggestion(g_card);
    constexpr float y = kListCardY + 1, top = y + 12, mid = y + 20;   // the name's line, and a control in the middle
    const bool listed = CurrentListed(), program = g_hasCurrent || !g_hidden.path.empty();
    const std::wstring section = g_hasCurrent ? SectionForProc(g_current) : std::wstring();
    if (listed) Add(W_NOW, kRow, At(kMargin + 1, y, kWidth - 2 * kMargin - 2, kTopRowH - 1), g_card.name).on = g_section == section;

    float right = kInRight;
    if (g_offer.preset >= 0) {
        right = kInRight - 2 * 84 - 8;
        ButtonRow(right, 2 * 84 + 8, mid, {{W_TRY, L"Try it"}, {W_NOT_NOW, L"Not now"}});
    } else if (g_card.report) {
        right = kInRight - 132;
        Add(W_REPORT, kButton, At(right, mid, 132, kButtonH), L"Save report");
    } else if (listed && InfoOf(section).count > 1) {
        right = kInRight - kMiniW * InfoOf(section).count - 6;
        AddMiniProfiles(W_NOW_PROFILE, right, mid, InfoOf(section));
    }
    right -= right < kInRight ? 12 : 0;

    const bool ignore = program && !listed, toggle = g_hasCurrent && (listed || g_card.canToggle);
    const float after = (toggle ? 14 + 44 : 0) + (ignore ? 14 + 26 + WidthOf(L"Ignore") : 0);
    float x = kInLeft + std::min(WidthOf(g_card.name, g_fontSection), right - kInLeft - after);
    Say(g_card.name, At(kInLeft, top, x - kInLeft, 28), g_fontSection);
    if (toggle) {
        Widget& w = AddSwitch(W_NOW_ON, x + 14, top - 2, listed && g_card.canToggle && FilterOnFor(section));
        w.enabled = g_card.canToggle;
        x += 14 + 44;
    }
    if (ignore) AddCheck(W_IGNORE, x + 14, top - 2, L"Ignore", !g_hasCurrent);

    std::wstring status = g_card.status;
    if (g_offer.preset >= 0) status = L"Suggested for " + g_offer.console + L": " + PresetTitle(Presets()[g_offer.preset]);
    constexpr float line = top + 28;
    x = kInLeft;
    if (g_card.warning) {   // only the word itself in yellow
        const size_t word = status.find(L' ');
        const float w = WidthOf(status.substr(0, word + 1));
        Say(status.substr(0, word), At(x, line, w, 20), nullptr, col::warn);
        status = status.substr(word + 1);
        x += w;
    }
    const float learn = g_card.report ? kLearnGap + WidthOf(L"Learn more") : 0;
    const float w = std::min(WidthOf(status), right - x - learn);
    Say(status, At(x, line, w, 20), nullptr, g_offer.preset >= 0 ? col::text : g_card.color);
    AddLabel(At(kInLeft, line, x + w - kInLeft, 20), W_NOW_STATUS);
    if (g_card.report) AddLearn(W_LEARN_START, x + w + kLearnGap, line, 20);
}

const wchar_t* kSortNames[] = {L"Last played", L"A to Z", L"Date added"};
const wchar_t* kShowNames[] = {L"All games", L"On", L"Off"};

void LayoutGames() {
    Put(Shape::Card, At(kMargin, kListCardY, kWidth - 2 * kMargin, kListCardH));
    LayoutNow();
    constexpr float left = kMargin + 1, width = kWidth - 2 * kMargin - 2, buttons = kMargin + 12;   // 36 to 684
    constexpr float header = kListCardY + 1 + kTopRowH, defaults = header + kHeaderH, listY = defaults + kRowH + 1;
    Line(left, left + width, header - 1);
    const size_t all = g_games.Distinct().size() - (CurrentListed() ? 1 : 0);
    Heading((g_hasCurrent || !g_hidden.path.empty() ? L"Other games (" : L"Your games (") + std::to_wstring(all) + L")", kInLeft, header + 12, 340);
    Add(W_SORT, kDropdown, At(kWidth - buttons - 272, header + 8, 272, kButtonH),
        std::wstring(L"Sort by: ") + kSortNames[g_sort] + (g_show == kShowAll ? L"" : std::wstring(L" \u00b7 Show: ") + kShowNames[g_show]));

    const auto rows = Rows();
    const int selected = SelectedRow(rows);
    auto row = [&](int i, float y) {
        Widget& w = Add(W_ROW + i, kRow, At(left, y, width, kRowH), rows[i].name);
        w.on = i == selected;
        if (!InView(w.rc)) return;
        const float x = kInLeft + kNameW;
        Say(rows[i].name, At(kInLeft, y, i ? kNameW - 12 : 400, kRowH));
        if (!i) return;
        const std::wstring section = SectionFor(rows[i].path);
        const bool barred = !g_games.AntiCheatOf(rows[i].path).empty();
        AddSwitch(W_ROW_ON + i, x, y + 6, !barred && InfoOf(section).on).enabled = !barred;
        const GameInfo& info = InfoOf(section);
        Say(barred ? L"Anti-cheat found" : info.look[info.active].empty() ? L"Default" : info.look[info.active],
            At(x + kRowSwitchW, y, kNameW - 16, kRowH), nullptr, col::muted);
        if (info.count > 1) AddMiniProfiles(W_ROW_PROFILE + i, x + kRowSwitchW + kNameW, y + 6, info);
    };
    row(0, defaults);
    Line(left, left + width, listY - 1);
    BeginList(kGamesList, At(left, listY, width, kListEnd - listY), listY, kListEnd - listY, kRowH * (rows.size() - 1));
    for (int i = 1; i < (int)rows.size(); ++i) row(i, kRowH * (i - 1));
    EndList();
    if (rows.size() == 1) Say(all ? L"No games match" : L"No games yet", At(kInLeft, listY, 400, kRowH), nullptr, col::muted);

    Line(left, left + width, kListEnd);
    ButtonRow(buttons, kWidth - 2 * buttons, kListButtonsY, {{W_ADD, L"Add a game"}, {W_REMOVE, L"Remove"}, {W_OPEN_CRT, L"CRT settings"}, {W_IGNORED, L"Ignored apps"}});
    for (auto& w : g_widgets)
        if (w.id == W_REMOVE) w.enabled = !IsShared();
    Widget& update = Add(W_UPDATE, kButton, At(kMargin, 503, kWidth - 2 * kMargin, kButtonH), UpdateButtonText());
    update.enabled = g_updState == kUpdIdle;
    update.style = UpdateReady() ? kPrimary : kPlain;
}

// ---------------------------------------------------------------- Videos tab (0.16)

// The list: the players and apps added, then suggestions, each with an Add button.
struct PlayerRow {
    std::wstring path, name, detail;
};
std::vector<PlayerRow> PlayerRows() {
    std::vector<PlayerRow> rows;
    for (const auto& e : g_players.Distinct()) rows.push_back({e.path, e.name.empty() ? Stem(e.path) : e.name, FileName(e.path)});
    for (const auto& e : g_screenApps.Distinct()) rows.push_back({e.path, e.name.empty() ? Stem(e.path) : e.name, L"Full screen only"});
    return rows;
}

void LayoutVideos() {
    Put(Shape::Card, At(kMargin, kListCardY, kWidth - 2 * kMargin, kListCardH));
    constexpr float y = kListCardY + 1, left = kMargin + 1, width = kWidth - 2 * kMargin - 2, buttons = kMargin + 12;
    AddLabel(At(kInLeft, y + 20, 52, 32), W_VID_PLAYERS, L"Players");
    AddSwitch(W_VID_PLAYERS, kInLeft + 60, y + 20, g_playersOn);
    AddLabel(At(201, y + 20, 130, 32), W_VID_SCREEN, L"Browsers and apps");
    AddSwitch(W_VID_SCREEN, 339, y + 20, g_screenOn);
    constexpr float header = y + kTopRowH, listY = header + kHeaderH;
    Line(left, left + width, header - 1);
    const auto rows = PlayerRows();
    Heading(L"Players and apps (" + std::to_wstring(rows.size()) + L")", kInLeft, header + 12, 400);

    const float suggested = rows.size() * kRowH;
    BeginList(kVideosList, At(left, listY, width, kListEnd - listY), listY, kListEnd - listY,
              suggested + (g_suggest.empty() ? 0 : kRowH * (g_suggest.size() + 1)));
    for (int i = 0; i < (int)rows.size(); ++i) {
        const float at = i * kRowH;
        Add(W_VID_ROW + i, kRow, At(left, at, width, kRowH), rows[i].name).on = rows[i].path == g_videoSel;
        Say(rows[i].name, At(kInLeft, at, kNameW - 12, kRowH));
        Say(rows[i].detail, At(kInLeft + kNameW, at, 300, kRowH), nullptr, col::muted);
    }
    if (!g_suggest.empty()) {
        Say(L"Suggested", At(kInLeft, suggested, 300, kRowH), nullptr, col::muted);
        for (int i = 0; i < (int)g_suggest.size(); ++i) {
            const Suggestion& s = g_suggest[i];
            const float at = suggested + (i + 1) * kRowH;
            Say(s.name, At(kInLeft, at, kNameW - 12, kRowH));
            Say(s.screen ? L"Full screen only" : s.running ? L"Open now" : L"Installed", At(kInLeft + kNameW, at, 300, kRowH), nullptr, col::muted);
            Add(W_VID_SUGGEST + i, kButton, At(kInRight - 84, at + 6, 84, kButtonH), L"Add");
        }
    }
    EndList();
    if (rows.empty() && g_suggest.empty()) Say(L"No players yet", At(kInLeft, listY, 400, kRowH), nullptr, col::muted);

    Line(left, left + width, kListEnd);
    ButtonRow(buttons, kWidth - 2 * buttons, kListButtonsY, {{W_VID_ADD, L"Add a player"}, {W_VID_REMOVE, L"Remove"}, {W_VID_LOOK, L"CRT settings"}});
    const bool selected = std::any_of(rows.begin(), rows.end(), [](const PlayerRow& r) { return r.path == g_videoSel; });
    for (auto& w : g_widgets)
        if (w.id == W_VID_REMOVE) w.enabled = selected;
    Add(W_VID_MPV, kButton, At(kMargin, 503, kWidth - 2 * kMargin, kButtonH), L"Export look for mpv");
    if (g_screenExe.empty())
        Say(L"phosphor_screen.exe is missing, so browsers and apps can't be filtered", At(kMargin, 536, kWidth - 2 * kMargin, 20), g_fontSmall, col::muted);
}

// ---------------------------------------------------------------- CRT filter tab

bool FindShown() { return SelectedIsLive() && !IsShared() && g_lastStatus.output == 1 && g_lastStatus.filterOn; }
bool PresetsShown() { return g_looks >= 0 ? g_looks == 1 : ActivePreset() >= 0; }

// The preset list: what is suggested for the running console, then the groups, one of them open.
void LayoutPresets() {
    const auto& list = Presets();
    const auto groups = PresetGroups();
    const int active = ActivePreset();
    const int suggested = g_offer.preset >= 0 && g_offer.section == g_section ? g_offer.preset : -1;
    std::wstring open = g_openGroup;
    if (open == kGroupInUse) open = active >= 0 ? GroupOf(active) : suggested >= 0 || groups.empty() ? std::wstring() : groups.front().name;

    const float top = suggested >= 0 ? 2 * kItemH + 11 : 0;
    float content = top, shown = -1, openY = 0, openEnd = 0;
    for (const auto& g : groups) {
        content += kItemH;
        if (g.name != open) continue;
        openY = content - kItemH;
        for (int i : g.items) {
            if (i == active) shown = content;
            content += kItemH;
        }
        openEnd = content;
    }
    ListArea& area = g_lists[kPresetsList];
    if (g_showPreset) {   // the one in use in view, or the group that was just opened at the top
        area.pos = g_openGroup != kGroupInUse ? openY : shown + kItemH > kPresetListH ? shown - 2 * kItemH : 0;
        g_showPreset = false;
    }
    BeginList(kPresetsList, At(kLookX + 1, kLookListY, kLookW - 2, kPresetListH), kLookListY, kPresetListH, content);
    auto item = [&](int id, int i, float y) { Add(id, kItem, At(32, y, 224, kItemH), PresetTitle(list[i])).on = i == active; };
    if (suggested >= 0) {
        Say(L"Suggested for " + g_offer.console, At(kLookInX, 0, kLookInW, kItemH), nullptr, col::muted);
        item(W_SUGGESTED, suggested, kItemH);
        Line(kLookInX, kLookInX + kLookInW, 2 * kItemH + 5);
    }
    float y = top;
    for (int n = 0; n < (int)groups.size(); ++n) {
        const PresetGroup& g = groups[n];
        const bool isOpen = g.name == open;
        float at = y;
        if (isOpen && area.pos > openY) {   // its heading stays in view
            at = std::min(area.pos, openEnd - kItemH);
            g_put.layer = 1;
        }
        Widget& w = Add(W_PRESET_GROUP + n, kGroup, At(32, at, 224, kItemH), g.name);
        w.on = isOpen;
        w.count = std::to_wstring(g.items.size());
        w.selected = !isOpen && std::find(g.items.begin(), g.items.end(), active) != g.items.end() ? 1 : -1;   // holds the one in use
        g_put.layer = 0;
        y += kItemH;
        if (!isOpen) continue;
        for (int i : g.items) item(W_PRESET + i, i, y), y += kItemH;
    }
    EndList();
}

void LayoutLook() {
    Put(Shape::Card, At(kLookX, kPanelY, kLookW, kPanelH));
    const bool presets = PresetsShown();
    Widget& lists = Add(W_LOOKS, kSegmented, At(kLookInX, 74, kLookInW, kButtonH));
    lists.labels = {L"CRT models", L"Presets"};
    lists.selected = presets;
    lists.tabs = true;
    if (presets) {
        LayoutPresets();
        Add(W_BROWSE, kButton, At(kLookInX, 312, kLookInW, kButtonH), L"Browse all");
    } else {
        const bool none = ActivePreset() >= 0;
        for (int i = 0; i < kModelSlots; ++i)
            Add(W_MODEL + kModelOrder[i], kItem, At(32, kLookListY + i * kItemH, 224, kItemH), ModelName(kModelOrder[i])).on =
                !none && g_edit.model == kModelOrder[i];
    }
    AddLabel(At(kLookInX, kSampleY, kLookInW, kSampleH), W_SAMPLE);
    AddLabel(At(kLookInX, 415, 156, 32), W_HDR, L"HDR");
    AddSwitch(W_HDR, kLookInX + kLookInW - 44, 415, g_edit.hdrOutput);
    AddLabel(At(kLookInX, 447, 156, 32), W_MODEL_SHAPE, L"Tube and bezel");
    AddSwitch(W_MODEL_SHAPE, kLookInX + kLookInW - 44, 447, g_edit.modelShape);
}

// The box that saves: under both columns, or fixed at the bottom of the window while the page scrolls.
void LayoutSaveBar() {
    const int view = ClientH();
    const bool fixed = MaxScroll() > 0;
    if (fixed) {
        g_foot = RECT{0, g_scrollY + view - Px(kBarFoot), Px(kWidth), g_scrollY + view};
        g_put = {2, -1, BodyY() + kBarY + kBarH / 2 - (g_foot.top / g_scale + kBarFoot / 2)};
        Put(Shape::Fill, g_foot);
    } else Put(Shape::Card, At(kMargin, kBarY, kWidth - 2 * kMargin, kBarH));
    constexpr float y = kBarY + 8;
    if (g_look.shared) {
        Add(W_RESET, kButton, At(kLookInX, y, 148, kButtonH), L"Reset to defaults");
    } else {
        Say(L"Profile", At(kLookInX, y, 50, kButtonH));
        const auto choices = ProfileChoices(g_look.has, g_look.active, true);
        const float w = 68 + 48 * (choices.size() - 1);
        Widget& s = Add(W_PROFILE, kSegmented, At(kLookInX + 58, y, w, kButtonH));
        for (int i = 0; i < (int)choices.size(); ++i) {
            const int n = choices[i];
            const bool unused = !g_look.has[n] && n != g_look.active;
            s.labels.push_back(!n ? L"Default" : unused ? L"Add" : std::to_wstring(n));
            s.edges.push_back((68 + 48 * i) / w);
            s.dots.push_back(n != g_look.active && !unused && g_look.parked[n]);
            if (n == g_look.active) s.selected = i;
        }
    }
    const SaveBar bar = SaveBarFor(g_look, g_autosave);
    Say(bar.status, At(328, y, 100, kButtonH), nullptr, bar.waiting ? col::text : col::muted, DT_RIGHT);
    Add(W_UNDO, kButton, At(440, y, bar.showSave ? 116 : 240, kButtonH), L"Undo changes").enabled = bar.canUndo;
    if (bar.showSave) {
        Widget& save = Add(W_SAVE, kButton, At(564, y, 116, kButtonH), bar.save);
        save.enabled = bar.canSave;
        save.style = bar.waiting ? kPrimary : kPlain;
    }
    g_put = {};
}

int SegmentIndex(int id);
std::vector<std::wstring> SegmentLabels(int id);
bool SwitchOn(int id);

void LayoutFilter() {
    g_card = BuildCard();
    g_offer = CurrentSuggestion(g_card);
    Say(L"Settings for", At(kMargin, 16, 88, 36), nullptr, col::muted);
    Add(W_GAME_PICK, kDropdown, At(kMargin + 92, 18, 284, kButtonH), SelectedName() + (SelectedIsRunning() ? L" (running)" : L""));
    if (!IsShared()) {
        const bool barred = !g_games.AntiCheatOf(g_sectionPath).empty();
        AddSwitch(W_FILTER, 414, 18, !barred && FilterOnFor(g_section)).enabled = !barred;
    }
    Add(W_OVERLAY, kButton, At(kWidth - kMargin - 136, 18, 136, kButtonH), L"Filter Overlay").enabled = SelectedIsLive();
    LayoutLook();

    Put(Shape::Card, At(kSetX, kPanelY, kSetW, kPanelH));
    Widget& pages = Add(W_PAGE, kSegmented, At(kSetLabelX, 74, kSetW - 2 * kPad, kButtonH));
    pages.labels.assign(std::begin(kPageLabels), std::end(kPageLabels));
    pages.selected = g_page;
    pages.tabs = true;
    float y = kSetRowsY;
    for (const RowDef& r : kPages[g_page]) {
        if (!r.id || !RowShown(r.id)) continue;
        if (y > kSetRowsY) Line(kSetLabelX, kSetX + kSetW - kPad, y);
        const float at = y + (kSetRowH - kButtonH) / 2;
        AddLabel(At(kSetLabelX, y, kSetCtrlX - kSetLabelX - 8, kSetRowH), r.id, r.label);
        if (r.kind == kSwitch) {
            AddSwitch(r.id, kSetCtrlX, at, SwitchOn(r.id));
            if (r.id == W_DITHER) AddLearn(W_LEARN_DITHER, kSetCtrlX + 44 + kLearnGap, at, kButtonH);
        } else if (r.kind == kSlider) {
            Add(r.id, kSlider, At(kSetCtrlX, at, kSliderW, kButtonH));
        } else if (r.kind == kSegmented) {
            Widget& w = Add(r.id, kSegmented, At(kSetCtrlX, at, kSetCtrlW, kButtonH));
            w.labels = SegmentLabels(r.id);
            w.selected = SegmentIndex(r.id);
        } else {
            const bool find = r.id == W_LINES && FindShown();
            const float beside = find ? 8 + kFindW : r.id == W_HDR_MODE ? kLearnGap + WidthOf(L"Learn more") : 0;
            Add(r.id, kDropdown, At(kSetCtrlX, at, kSetCtrlW - beside, kButtonH), StepperText(r.id));
            if (find)
                Add(W_FIND, kButton, At(kSetCtrlX + kSetCtrlW - kFindW, at, kFindW, kButtonH), g_find.id ? L"Looking" : L"Find").enabled =
                    !g_find.id || g_find.waiting;   // waiting: a press asks again
            else if (beside) AddLearn(W_LEARN_HDR, kSetCtrlX + kSetCtrlW - beside + kLearnGap, at, kButtonH);
        }
        y += kSetRowH;
    }
    Add(W_PAGE_RESET, kButton, At(kSetX + kSetW - kPad - 132, 442, 132, kButtonH), std::wstring(L"Reset ") + kPageLabels[g_page]);
    LayoutSaveBar();
}

// ---------------------------------------------------------------- Shortcuts and Options

void LayoutKeys() {
    constexpr float labelW = 122;
    auto column = [&](const wchar_t* heading, float x, int first, int last) {
        Put(Shape::Card, At(x, 16, kColW, 308));
        Heading(heading, x + kPad, 29, kColW - 2 * kPad);
        for (int i = first; i < last; ++i) {
            const int id = kHotkeyIds[i];
            const float y = 61 + (i - first) * 42;
            AddLabel(At(x + kPad, y, labelW - 8, 42), id, HotkeyLabel(id));
            Widget& w = Add(id, kKeyBox, At(x + kPad + labelW, y + 5, kColW - 2 * kPad - labelW, kButtonH));
            w.on = g_capture == id;
            w.text = w.on ? L"Press keys" : *HotkeyFor(id) ? Utf8ToWide(HotkeyName(*HotkeyFor(id))) : L"Not set";
        }
    };
    column(L"Phosphor", kLeftX, 0, 5);
    column(L"Look", kRightX, 5, kHotkeyCount);
    if (!g_captureNote.empty()) Say(g_captureNote, At(kMargin, 520, 500, kButtonH), nullptr, col::warn);
    else if (g_capture != W_NONE) Say(L"Press new keys. Backspace clears, Esc cancels.", At(kMargin, 520, 500, kButtonH), nullptr, col::muted);
    Add(W_KEY_RESET, kButton, At(kWidth - kMargin - 144, 520, 144, kButtonH), L"Reset shortcuts").enabled =
        HotkeyValues(g_hotkeys) != HotkeyValues(Hotkeys{});
}

void LayoutOptions() {
    constexpr float lx = kLeftX + kPad, rx = kRightX + kPad, cw = kColW - 2 * kPad, row = kExperimentalBuild ? 36 : 40;
    auto card = [](const wchar_t* heading, float x, float y, float h) {
        Put(Shape::Card, At(x, y, kColW, h));
        Heading(heading, x + kPad, y + 13, kColW - 2 * kPad);
    };
    card(L"General", kLeftX, 16, 308);
    float y = 57;
    auto onOff = [&](int id, const wchar_t* name) {   // a list of only names and switches: at the right edge
        AddLabel(At(lx, y, cw - 44 - 8, row), id, name);
        AddSwitch(id, lx + cw - 44, y + (row - 32) / 2, SwitchOn(id));
        y += row;
    };
    onOff(W_OPT_CLOSE, L"Close to tray");
    onOff(W_OPT_OLED, L"OLED pixel shift");
    onOff(W_OPT_VIDEOS, L"Videos tab");
    onOff(W_OPT_AUTOSAVE, L"Autosave");
    if (kExperimentalBuild) onOff(W_OPT_OLDGAMES, L"DirectX 8 and older");
    // Last, so that "Start in the tray", shown while Start with Windows is on, moves no other row.
    onOff(W_OPT_STARTUP, L"Start with Windows");
    if (StartsWithWindows()) AddCheck(W_OPT_TRAYSTART, lx + 24, y + (row - 32) / 2, L"Start in the tray", g_trayStart);

    card(L"Appearance", kLeftX, 336, 168);
    constexpr float ax = lx + 66, aw = cw - 66;
    AddLabel(At(lx, 381, 58, kButtonH), W_OPT_THEME, L"Theme");
    Widget& theme = Add(W_OPT_THEME, kSegmented, At(ax, 381, aw, kButtonH));
    theme.labels = SegmentLabels(W_OPT_THEME);
    theme.selected = g_theme;
    theme.edges = {0.25f, 0.5f, 1};   // "Match Windows" needs half of the row
    AddLabel(At(lx, 421, 58, kButtonH), W_OPT_TEXTSIZE, L"Text size");
    Add(W_OPT_TEXTSIZE, kSlider, At(ax, 421, aw - kSliderValueW, kButtonH));
    AddLabel(At(lx, 461, 58, kButtonH), W_WIN_RESET, L"Window");
    Add(W_WIN_RESET, kButton, At(ax, 461, aw, kButtonH), L"Reset size");

    card(L"Updates", kRightX, 16, 132);
    AddLabel(At(rx, 57, 106, 40), W_UPD_CHANNEL, L"Channel");
    Widget& channel = Add(W_UPD_CHANNEL, kSegmented, At(rx + 114, 61, cw - 114, kButtonH));
    channel.labels = SegmentLabels(W_UPD_CHANNEL);
    channel.selected = SegmentIndex(W_UPD_CHANNEL);
    channel.edges = {0.4f, 1};
    channel.enabled = g_updState == kUpdIdle;
    AddLabel(At(rx, 97, 106, 40), W_UPD_AUTO, L"Check at startup");
    AddSwitch(W_UPD_AUTO, rx + 114, 101, AutoCheckEnabled());

    card(L"Game profiles", kRightX, 160, 100);
    ButtonRow(rx, cw, 205, {{W_PROF_OPEN, L"Open folder"}, {W_PROF_CHANGE, L"Change"}});

    card(L"About", kRightX, 272, 232);
    const std::wstring version = L"Phosphor " PHOSPHOR_FULL_VERSION_WSTRING;
    const float versionW = WidthOf(version);
    Say(version, At(rx, 311, versionW, 20));
    Say(L"\u00a9 2026 EeK9X", At(rx + versionW + 8, 311, cw - versionW - 8, 20), nullptr, col::muted);
    AddLabel(At(rx, 311, versionW + 8 + WidthOf(L"\u00a9 2026 EeK9X"), 20), W_ABOUT);
    float x = rx;
    for (const auto& [id, text] : {std::pair<int, const wchar_t*>{W_GUIDE, L"Guide"}, {W_SOURCE, L"Source code"}, {W_LICENSE, L"License"}}) {
        const float w = WidthOf(text);
        Add(id, kLink, At(x, 335, w, 36), text);
        x += w + 24;
    }
    Add(W_REPORT, kButton, At(rx, 377, cw, kButtonH), L"Save report");
    Add(W_SUPPORT, kButton, At(rx, 417, cw, kButtonH), L"Support me on Ko-fi");
    Line(rx, rx + cw, 461);
    Add(W_CREDITS, kFold, At(rx, 462, cw, 40), L"Credits");
    Add(W_UNINSTALL, kButton, At(kWidth - kMargin - 112, 520, 112, kButtonH), L"Uninstall").style = kDanger;
}

// ---------------------------------------------------------------- one page at a time

#ifdef PHOSPHOR_LAYOUT_CHECK
std::wstring TipText(int id, int segment);
#endif
void Layout() {
    g_widgets.clear();
    g_labels.clear();
    g_texts.clear();
    g_shapes.clear();
    for (auto& l : g_lists) l.shown = false;
    g_foot = RECT{};
    g_put = {};
    float tabX = 28;
    for (int t : VisibleTabs()) {
        const float w = t == kTabKeys ? 88 : 84;
        Add(TabWidget(t), kTab, Rc(tabX, 0, w, kNavH), TabName(t)).on = t == g_tab;
        tabX += w + 8;
    }
    if (g_tab == kTabGames) LayoutGames();
    else if (g_tab == kTabFilter) LayoutFilter();
    else if (g_tab == kTabOptions) LayoutOptions();
    else if (g_tab == kTabKeys) LayoutKeys();
    else LayoutVideos();
    if (g_focus != W_NONE && !Find(g_focus)) g_focus = TabWidget(g_tab);   // the focused control went away
#ifdef PHOSPHOR_LAYOUT_CHECK   // tests/text_check.h
    std::vector<RECT> boxes;
    g_switchBoxes.clear();
    for (const auto& w : g_widgets) {
        if (w.kind == kSwitch) g_switchBoxes.push_back(w.rc);
        if ((w.kind == kSegmented || w.kind == kButton || w.kind == kKeyBox || w.kind == kDropdown) && !w.layer && w.list < 0) boxes.push_back(w.rc);
        CheckWords(TipText(w.id, 0), 20, L"a tooltip");
    }
    const std::wstring where = L"tab " + std::to_wstring(g_tab);
    CheckGaps(boxes, g_scale, where);
    boxes.clear();
    for (const auto& w : g_widgets)
        if (w.kind == kButton && w.list < 0) boxes.push_back(w.rc);
    CheckButtonRow(boxes, g_scale, where);
    std::vector<NamedControl> named;
    for (const auto& l : g_labels) {
        const Widget* w = l.name.empty() ? nullptr : Find(l.id);
        if (!w || w->kind == kCheck) continue;   // a check box comes before its name
        if (w->kind == kSwitch && std::count_if(g_widgets.begin(), g_widgets.end(), [&](const Widget& o) {
                return o.kind == kSwitch && o.rc.left == w->rc.left; }) > 1 && w->rc.left - l.rc.left < 450 * g_scale &&
            std::none_of(g_widgets.begin(), g_widgets.end(), [&](const Widget& o) {
                return o.kind != kSwitch && o.kind != kCheck && o.kind != kTab && o.rc.left == w->rc.left; }) && g_tab != kTabVideos)
            continue;   // a list of only names and switches has them at its right edge
        named.push_back({l.name, l.rc.left, w->rc.left});
        for (const auto& page : kPages)   // the CRT filter's pages share one column, whichever is open
            if (std::any_of(std::begin(page), std::end(page), [&](const RowDef& r) { return r.id == l.id; }))
                for (const auto& other : kPages)
                    for (const RowDef& r : other)
                        if (r.id) named.push_back({r.label, l.rc.left, w->rc.left});
    }
    CheckColumns(named, g_fontBody, g_scale, where);
#endif
}

// What is on top at a point: the save box over the page, a group's heading over its list, a control over its row.
bool Shown(const RECT& rc, int layer, int list, int x, int y) {
    if (!Inside(rc, x, y) || (!layer && Inside(g_foot, x, y)) || (layer == 1 && Inside(g_foot, x, y))) return false;
    return list < 0 || Inside(g_lists[list].view, x, y);
}
int HitTest(int x, int y) {
    const Widget* best = nullptr;
    for (const auto& w : g_widgets)
        if (Shown(w.rc, w.layer, w.list, x, y) && (!best || w.layer > best->layer || (w.layer == best->layer && best->kind == kRow))) best = &w;
    return best ? best->id : W_NONE;
}

// ---------------------------------------------------------------- drawing

void FillRound(gp::Graphics& g, const RECT& r, float radius, COLORREF fill, COLORREF border = CLR_INVALID) {
    phosphor::FillRound(g, r, radius, fill, border, g_scale);
}

void FillCircle(gp::Graphics& g, float cx, float cy, float r, COLORREF c) {
    gp::SolidBrush brush(Gc(c));
    g.FillEllipse(&brush, cx - r, cy - r, r * 2, r * 2);
}

constexpr UINT kLine = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;

bool Hot(int id) { return g_hover == id && g_pressed == W_NONE; }

POINT PointerOnPage() {
    POINT p;
    GetCursorPos(&p);
    ScreenToClient(g_hwnd, &p);
    p.y = PageY(p.y);
    return p;
}

RECT SegmentRect(const Widget& w, int i) {
    auto edge = [&](int k) {
        const float part = !k ? 0 : w.edges.empty() ? (float)k / w.labels.size() : w.edges[k - 1];
        return w.rc.left + (LONG)std::lround((w.rc.right - w.rc.left) * part);
    };
    return RECT{edge(i), w.rc.top, edge(i + 1), w.rc.bottom};
}
int SegmentAt(const Widget& w, int x) {
    int i = 0;
    while (i + 1 < (int)w.labels.size() && x >= SegmentRect(w, i).right) ++i;
    return i;
}

// The stop shown: the one being dragged to, else the saved one.
int TextSizeShown() { return g_textPreview >= 0 ? g_textPreview : TextSizeIndex(); }

// 100% scale: a 4 px track, a 20 px thumb around a 12 px accent center.
constexpr float kThumbR = 10.f;
float SliderFraction(int id) {
    if (id == W_OPT_TEXTSIZE) return (float)TextSizeShown() / (kTextSizeCount - 1);
    const SliderDef* s = SliderFor(id);
    return s ? std::clamp((g_edit.*s->field - s->lo) / (s->hi - s->lo), 0.f, 1.f) : 0;
}
// Brightness, saturation, white point, and the bezel's own width and reflection have a tick at their neutral value.
const std::pair<int, float> kNeutral[] = {{W_BRIGHT, 1.0f}, {W_SAT, 1.0f}, {W_TEMP, 6500.f}, {W_BEZEL_SIZE, 1.0f}, {W_BEZEL_REFL, 1.0f}, {W_HDR_WHITE, 203.f}};

void DrawSlider(gp::Graphics& g, const Widget& w) {
    const float cy = (w.rc.top + w.rc.bottom) / 2.f, r = kThumbR * g_scale, th = 4 * g_scale;
    const float x0 = w.rc.left + r, x1 = w.rc.right - r, x = x0 + (x1 - x0) * SliderFraction(w.id);
    for (const auto& [id, neutral] : kNeutral)
        if (id == w.id) {
            const SliderDef* s = SliderFor(id);
            const float at = x0 + (x1 - x0) * (neutral - s->lo) / (s->hi - s->lo);
            gp::Pen pen(Gc(col::muted), std::max(1.f, 1.5f * g_scale));
            g.DrawLine(&pen, at, cy - 12 * g_scale, at, cy + 12 * g_scale);
        }
    const RECT track{w.rc.left, (int)(cy - th / 2), w.rc.right, (int)(cy + th / 2 + 0.5f)};   // from edge to edge, like the boxes above
    FillRound(g, track, th / 2, col::border);
    if ((int)x > track.left) FillRound(g, RECT{track.left, track.top, (int)x, track.bottom}, th / 2, col::accent);
    const float tr = g_hover == w.id || g_dragSlider == w.id ? r + g_scale : r;
    FillCircle(g, x, cy, tr, col::border);
    FillCircle(g, x, cy, tr - 1.5f * g_scale, col::surface);
    FillCircle(g, x, cy, 6.f * g_scale, col::accent);
}

std::wstring SliderValueText(int id) {
    wchar_t buf[16];
    const SliderDef* s = SliderFor(id);
    const float v = s ? g_edit.*s->field : kTextSizes[TextSizeShown()] / 100.f;
    if (s && s->format == kDecimal) std::swprintf(buf, 16, L"%.2f", v);
    else if (s && s->format == kKelvin) std::swprintf(buf, 16, L"%d K", (int)std::lround(v));
    else if (s && s->format == kNits) std::swprintf(buf, 16, L"%d nits", (int)std::lround(v));
    else std::swprintf(buf, 16, L"%d%%", (int)std::lround(v * 100.f));
    return buf;
}

void HLine(gp::Graphics& g, float x0, float x1, float y) {
    gp::Pen pen(Gc(col::divider), std::max(1.f, g_scale));
    g.DrawLine(&pen, (float)Px(x0), (float)Px(y), (float)Px(x1), (float)Px(y));
}

// A chevron: down (drop-downs, open groups) or right.
void Chevron(gp::Graphics& g, float cx, float cy, bool down, COLORREF c) {
    const float a = 4 * g_scale;
    gp::Pen pen(Gc(c), 1.5f * g_scale);
    if (down) {
        g.DrawLine(&pen, cx - a, cy - a / 2, cx, cy + a / 2);
        g.DrawLine(&pen, cx, cy + a / 2, cx + a, cy - a / 2);
    } else {
        g.DrawLine(&pen, cx - a / 2, cy - a, cx + a / 2, cy);
        g.DrawLine(&pen, cx + a / 2, cy, cx - a / 2, cy + a);
    }
}

void DrawShape(gp::Graphics& g, const Shape& s) {
    if (s.type == Shape::Card) {   // one step lighter than the page, a hairline border
        FillRound(g, s.rc, 8 * g_scale, col::surface, col::divider);
        return;
    }
    if (s.type == Shape::Fill) {
        gp::SolidBrush brush(Gc(col::surface));
        g.FillRectangle(&brush, (INT)s.rc.left, (INT)s.rc.top, (INT)(s.rc.right - s.rc.left), (INT)(s.rc.bottom - s.rc.top));
    }
    gp::Pen pen(Gc(col::divider), std::max(1.f, g_scale));
    g.DrawLine(&pen, (float)s.rc.left, (float)s.rc.top, (float)s.rc.right, (float)s.rc.top);
}

void DrawWidget(gp::Graphics& g, const Widget& w) {
    const RECT& r = w.rc;
    const float cy = (r.top + r.bottom) / 2.f;
    const bool hot = Hot(w.id) && w.enabled;
    switch (w.kind) {
    case kSwitch: {
        const float h = (float)(r.bottom - r.top);
        const COLORREF fill = !w.enabled ? col::surface : w.on ? col::accentFill : hot ? col::hover : col::surface;
        FillRound(g, r, h / 2, fill, !w.enabled ? col::divider : w.on ? col::accentFill : col::border);
        FillCircle(g, w.on ? r.right - h / 2 : r.left + h / 2, r.top + h / 2, h / 2 - 4 * g_scale,
                   !w.enabled ? col::disabled : w.on ? col::onAccent : col::muted);
        break;
    }
    case kSegmented: {
        FillRound(g, r, 6 * g_scale, col::surface, w.enabled ? col::border : col::divider);
        const POINT at = PointerOnPage();
        for (int i = 0; i < (int)w.labels.size(); ++i) {
            const RECT s = SegmentRect(w, i), in{s.left + Px(3), s.top + Px(3), s.right - Px(3), s.bottom - Px(3)};
            if (i == w.selected && w.tabs) FillPageTab(g, in, col::selected, col::accent, g_scale);
            else if (i == w.selected) FillRound(g, in, 4 * g_scale, w.enabled ? col::accentFill : col::selected);
            else if (w.enabled && g_hover == w.id && Inside(s, at.x, at.y)) FillRound(g, in, 4 * g_scale, col::hover);
            if (i < (int)w.dots.size() && w.dots[i]) FillCircle(g, s.right - 8 * g_scale, cy, 2.5f * g_scale, col::accent);
        }
        break;
    }
    case kSlider: DrawSlider(g, w); break;
    case kButton: {
        COLORREF fill = g_pressed == w.id ? col::pressed : hot ? col::hover : col::surface;
        if (w.style == kPrimary) fill = g_pressed == w.id ? RGB(30, 96, 176) : hot ? RGB(46, 128, 222) : col::accentFill;
        if (!w.enabled) fill = col::surface;
        FillRound(g, r, 6 * g_scale, fill, !w.enabled ? col::divider : w.style == kPrimary ? fill : col::border);
        break;
    }
    case kRow:
        if (w.on || hot) FillRound(g, RECT{r.left + Px(4), r.top + Px(3), r.right - Px(4), r.bottom - Px(3)}, 6 * g_scale, w.on ? col::selected : col::hover);
        if (w.on) FillRound(g, RECT{r.left + Px(4), r.top + Px(10), r.left + Px(7), r.bottom - Px(10)}, 1.5f * g_scale, col::accent);
        break;
    case kKeyBox:
        FillRound(g, r, 6 * g_scale, w.on ? col::selected : hot ? col::hover : col::page, w.on ? col::accent : col::border);
        break;
    case kDropdown:
        FillRound(g, r, 6 * g_scale, hot || g_pressed == w.id ? col::hover : col::surface, col::border);
        Chevron(g, r.right - 18 * g_scale, cy, true, col::text);
        break;
    case kItem: {
        // pointing at one: a lighter fill than the selected one's, so only one looks chosen
        if (w.on || hot) FillRound(g, r, 6 * g_scale, w.on ? col::selected : Mix(col::surface, col::hover, 0.5f));
        const float cx = r.left + 16 * g_scale;
        FillCircle(g, cx, cy, 7 * g_scale, w.on ? col::accent : col::border);
        FillCircle(g, cx, cy, (w.on ? 2.5f : 5.5f) * g_scale, w.on ? RGB(255, 255, 255) : col::surface);
        break;
    }
    case kGroup: {
        if (w.layer) {   // over the list
            gp::SolidBrush brush(Gc(col::surface));
            g.FillRectangle(&brush, (INT)r.left, (INT)r.top, (INT)(r.right - r.left), (INT)(r.bottom - r.top));
        }
        if (hot) FillRound(g, r, 6 * g_scale, col::hover);
        Chevron(g, r.left + 16 * g_scale, cy, w.on, col::muted);
        break;
    }
    case kFold: Chevron(g, r.right - 8 * g_scale, cy, false, hot ? col::text : col::muted); break;
    case kCheck: {
        FillRound(g, r, 4 * g_scale, w.on ? col::accentFill : hot ? col::hover : col::surface, w.on ? col::accentFill : col::border);
        if (!w.on) break;
        gp::Pen pen(Gc(col::onAccent), 2 * g_scale);
        const float x = (float)r.left, y = (float)r.top, s = g_scale;
        const gp::PointF tick[] = {{x + 4.5f * s, y + 9.5f * s}, {x + 7.5f * s, y + 12.5f * s}, {x + 13.5f * s, y + 5.5f * s}};
        g.DrawLines(&pen, tick, 3);
        break;
    }
    case kTab: case kLink: break;
    }
}

void WriteWidget(HDC dc, const Widget& w) {
    RECT r = w.rc;
    const COLORREF plain = w.enabled ? col::text : col::disabled;
    switch (w.kind) {
    case kSegmented:
        for (int i = 0; i < (int)w.labels.size(); ++i)
            Text(dc, w.labels[i], SegmentRect(w, i), i == w.selected ? g_fontStrong : g_fontBody,
                 w.enabled && i == w.selected && !w.tabs ? col::onAccent : plain, kLine | DT_CENTER);
        break;
    case kSlider:
        Text(dc, SliderValueText(w.id), RECT{r.right + Px(4), r.top, r.right + Px(kSliderValueW), r.bottom}, g_fontBody, col::text, kLine | DT_RIGHT);
        break;
    case kButton:
        Text(dc, w.text, r, w.style == kPrimary && w.enabled ? g_fontStrong : g_fontBody,
             !w.enabled ? col::disabled : w.style == kPrimary ? col::onAccent : w.style == kDanger ? col::bad : col::text, kLine | DT_CENTER);
        break;
    case kKeyBox: Text(dc, w.text, r, w.on ? g_fontBody : g_fontStrong, col::text, kLine | DT_CENTER); break;
    case kDropdown: Text(dc, w.text, RECT{r.left + Px(12), r.top, r.right - Px(30), r.bottom}, g_fontBody, plain, kLine); break;
    case kItem: Text(dc, w.text, RECT{r.left + Px(32), r.top, r.right - Px(4), r.bottom}, w.on ? g_fontStrong : g_fontBody, col::text, kLine); break;
    case kGroup:
        Text(dc, w.text, RECT{r.left + Px(32), r.top, r.right - Px(40), r.bottom}, w.selected > 0 ? g_fontStrong : g_fontBody, col::text, kLine);
        Text(dc, w.count, RECT{r.right - Px(40), r.top, r.right - Px(8), r.bottom}, g_fontBody, col::muted, kLine | DT_RIGHT);
        break;
    case kFold: Text(dc, w.text, r, g_fontBody, col::text, kLine); break;
    case kLink: {
        Text(dc, w.text, r, g_fontBody, col::accent, kLine);
        if (!Hot(w.id)) break;   // underlined under the pointer
        const int base = (r.top + r.bottom) / 2 + TextSize(dc, g_fontBody, w.text).cy / 2;
        Fill(dc, RECT{r.left, base, r.right, base + std::max(1, Px(1))}, col::accent);
        break;
    }
    default: break;
    }
}

// The sample picture on the CRT filter tab: actual size on the left, enlarged 4 times on the right, each in a thin
// frame. Drawn once per look (SampleFor), so painting only copies pixels. It shows the look in use, or the model or
// preset under the pointer; a name on it says so when the list beside it doesn't.
void PaintSample(HDC dc) {
    Settings look = g_edit;
    std::wstring name;
    const auto& presets = Presets();
    const int preset = g_hover == W_SUGGESTED ? g_offer.preset : g_hover >= W_PRESET && g_hover < W_PRESET + (int)presets.size() ? g_hover - W_PRESET : -1;
    if (preset >= 0 && preset != ActivePreset()) {
        Preset p = presets[preset].p;
        if (IsVideoSection()) p.gameType = -1;
        UsePresetOn(look, p, look.modelShape, MaskScreen());
        name = PresetTitle(presets[preset]);
    } else if (g_hover >= W_MODEL && g_hover < W_MODEL + kModelCount && (g_hover - W_MODEL != g_edit.model || ActivePreset() >= 0)) {
        look = ModelSettings(g_hover - W_MODEL);
        name = ModelName(g_hover - W_MODEL);
    } else if (PresetsShown() != (ActivePreset() >= 0)) name = LookName(g_edit);

    const RECT r = At(kLookInX, kSampleY, kLookInW, kSampleH);
    const int insetW = Px(kSampleInsetW), h = r.bottom - r.top, mainW = r.right - r.left - insetW - Px(kSampleGap);
    if (mainW < 8 || h < 8) return;
    const SampleBitmap* b = SampleFor(look, mainW, h, insetW);
    DrawPixels(dc, r.left, r.top, mainW, h, b->main);
    DrawPixels(dc, r.right - insetW, r.top, insetW, h, b->inset.px);
    const int t = std::max(1, Px(1));
    const RECT inset{r.right - insetW, r.top, r.right, r.bottom};
    for (const RECT& f : {RECT{r.left, r.top, r.left + mainW, r.bottom}, inset}) Frame(dc, RECT{f.left - t, f.top - t, f.right + t, f.bottom + t}, t, col::border);
    const SampleInset& in = b->inset;
    DrawInsetMarks(dc, RECT{r.left + in.x, r.top + in.y, r.left + in.x + in.w, r.top + in.y + in.h}, inset, g_fontSmall, g_scale);
    if (name.empty()) return;
    const RECT strip{r.left, r.bottom - Px(kSampleNameH), r.left + mainW, r.bottom};
    Fill(dc, strip, RGB(20, 22, 26));   // on the picture, so the same in both themes
    Text(dc, name, RECT{strip.left + Px(6), strip.top, strip.right - Px(4), strip.bottom}, g_fontSmall, RGB(235, 238, 242), kLine);
}

void PaintFocusRing(gp::Graphics& g, bool strip) {
    if (!g_keyboardFocus) return;
    const Widget* w = Find(g_focus);
    if (!w || (w->kind == kTab) != strip) return;
    phosphor::FocusRing(g, w->rc, w->kind == kSwitch ? (w->rc.bottom - w->rc.top) / 2.f : 6 * g_scale, col::accent, g_scale);
}

// A list's scroll thumb, over its right edge.
bool ListThumb(int list, RECT* thumb) {
    const ListArea& l = g_lists[list];
    if (!l.shown || l.content <= l.height) return false;
    const float track = (l.view.bottom - l.view.top) - 8 * g_scale, h = std::max(24 * g_scale, track * l.height / l.content);
    const float top = l.view.top + 4 * g_scale + (track - h) * l.pos / (l.content - l.height);
    *thumb = RECT{l.view.right - Px(6), (int)top, l.view.right - Px(2), (int)(top + h)};
    return true;
}

// Everything of one layer and list, clipped to the list.
void PaintLayer(HDC dc, int layer, int list) {
    const int saved = SaveDC(dc);
    if (list >= 0) IntersectClipRect(dc, g_lists[list].view.left, g_lists[list].view.top, g_lists[list].view.right, g_lists[list].view.bottom);
    {
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        for (const auto& s : g_shapes)
            if (s.layer == layer && s.list == list) DrawShape(g, s);
        for (const auto& w : g_widgets)
            if (w.layer == layer && w.list == list && w.kind != kTab) DrawWidget(g, w);
    }
    for (const auto& w : g_widgets)
        if (w.layer == layer && w.list == list && w.kind != kTab) WriteWidget(dc, w);
    for (const auto& t : g_texts)
        if (t.layer == layer && t.list == list) Text(dc, t.text, t.rc, t.font, t.color, t.flags);
    if (const Widget* w = Find(g_focus); w && w->layer == layer && w->list == list) {
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        PaintFocusRing(g, false);
    }
    RestoreDC(dc, saved);
}

// The tabs at the top, on the page's background.
void PaintStrip(HDC dc, int width, int height) {
    {
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        gp::SolidBrush pageBrush(Gc(col::page));
        g.FillRectangle(&pageBrush, 0, 0, width, height);
        HLine(g, 0, kWidth, kNavH);
        for (const auto& w : g_widgets)   // the open tab: an accent line under it
            if (w.kind == kTab && w.on) FillRound(g, RECT{w.rc.left, w.rc.bottom - Px(3), w.rc.right, w.rc.bottom}, 1.5f * g_scale, col::accent);
        PaintFocusRing(g, true);
        if (g_updNotice)   // a newer version was found at start: a small dot after "Games", where the button is
            if (const Widget* w = Find(W_TAB_GAMES)) FillCircle(g, w->rc.right - 10 * g_scale, 18 * g_scale, 4 * g_scale, col::accent);
    }
    for (const auto& w : g_widgets)
        if (w.kind == kTab) Text(dc, w.text, w.rc, w.on ? g_fontStrong : g_fontBody, w.on || Hot(w.id) ? col::text : col::muted, kLine | DT_CENTER);
}

void PaintPage(HDC dc, int width, int height) {
    PaintStrip(dc, width, height);
    if (BannerShown()) {
        const RECT r = Rc(kMargin, kNavH + 12, kWidth - 2 * kMargin, kBannerH);
        {
            gp::Graphics g(dc);
            g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
            FillRound(g, r, 8 * g_scale, g_dark ? RGB(58, 50, 30) : RGB(255, 243, 214));
        }
        Text(dc, !g_loaderError.empty() ? g_loaderError : L"Vulkan Configurator is blocking Phosphor. Close it, then restart your game.",
             RECT{r.left + Px(kPad), r.top, r.right - Px(kPad), r.bottom}, g_fontBody, col::warn, kLine);
    }
    PaintLayer(dc, 0, -1);
    if (g_tab == kTabFilter) PaintSample(dc);
    for (int i = 0; i < kLists; ++i) {
        if (!g_lists[i].shown) continue;
        PaintLayer(dc, 0, i);
        PaintLayer(dc, 1, i);
        RECT thumb;
        if (!ListThumb(i, &thumb)) continue;
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        FillRound(g, thumb, 2 * g_scale, g_dragList == i ? col::text : col::border);
    }
    if (!IsRectEmpty(&g_foot)) PaintLayer(dc, 2, -1);
}

void DrawGrip(gp::Graphics& g) {
    const RECT r = GripRect();
    POINT cur;
    GetCursorPos(&cur);
    ScreenToClient(g_hwnd, &cur);
    const COLORREF c = Inside(r, cur.x, cur.y) ? col::text : col::muted;
    // three diagonal rows of dots (3, 2, 1), 4 DIP in from the corner
    const float step = 4 * g_scale, dot = 1.1f * g_scale;
    const float x0 = r.right - 4 * g_scale, y0 = r.bottom - 4 * g_scale;
    for (int row = 0; row < 3; ++row)
        for (int i = 0; i <= row; ++i) FillCircle(g, x0 - (row - i) * step, y0 - i * step, dot, c);
}

// Draws the part of the window that changed, in a buffer of that size: a step of a slider redraws one row.
void Paint(HDC target, const RECT& client, const RECT& dirty) {
    const int width = client.right, view = client.bottom;
    ClampScroll();
    const int height = std::max(view, Px(ContentHeight())), strip = std::min(view, Px(kNavH) + 1);
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, dirty.right - dirty.left, dirty.bottom - dirty.top);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    SetBkMode(dc, TRANSPARENT);

    Layout();
    if (g_scrollY > 0 && dirty.bottom > strip) {   // the page, scrolled, up to the tab strip, which stays in place
        SetViewportOrgEx(dc, -dirty.left, -dirty.top - g_scrollY, nullptr);
        IntersectClipRect(dc, 0, strip + g_scrollY, width, view + g_scrollY);
        PaintPage(dc, width, height);
        SelectClipRgn(dc, nullptr);
    }
    SetViewportOrgEx(dc, -dirty.left, -dirty.top, nullptr);
    if (g_scrollY == 0) {
        PaintPage(dc, width, height);
    } else if (dirty.top < strip) {
        IntersectClipRect(dc, 0, 0, width, strip);
        PaintStrip(dc, width, strip);
        SelectClipRgn(dc, nullptr);
    }
    {   // what stays in place over the page: the scroll thumb and the resize grip
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        RECT track{}, thumb{};
        if (ScrollThumb(&track, &thumb)) {
            POINT cur;
            GetCursorPos(&cur);
            ScreenToClient(g_hwnd, &cur);
            const bool hot = g_dragScroll || Inside(track, cur.x, cur.y);
            if (hot) thumb.left -= Px(2);   // 6 DIP under the pointer
            FillRound(g, thumb, (thumb.right - thumb.left) / 2.f, hot ? col::text : col::muted);
        }
        DrawGrip(g);
    }
    DimBehindDialog(g_hwnd, dc, dirty);
    BitBlt(target, dirty.left, dirty.top, dirty.right - dirty.left, dirty.bottom - dirty.top, dc, dirty.left, dirty.top, SRCCOPY);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void HideTip();
// ---------------------------------------------------------------- actions

void SetSliderFromX(int id, int x) {
    const Widget* w = Find(id);
    if (!w) return;
    const float r = kThumbR * g_scale, x0 = w->rc.left + r, x1 = w->rc.right - r;
    const float f = std::clamp((x - x0) / std::max(1.f, x1 - x0), 0.f, 1.f);
    if (id == W_OPT_TEXTSIZE) {   // snaps to a stop; applied when the mouse is released (the window resizes)
        g_textPreview = textsize::StopAt(f);
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    }
    const SliderDef* s = SliderFor(id);
    if (!s) return;
    const float v = std::round((s->lo + f * (s->hi - s->lo)) / s->step) * s->step;
    if (v == g_edit.*s->field) return;
    // What a slider can change outside its own row. The sample picture waits for the end of the drag.
    auto around = [] {
        const SaveBar bar = SaveBarFor(g_look, g_autosave);
        return std::make_tuple(g_edit.model, ActivePreset(), RowShown(W_CURVETYPE), bar.waiting, bar.canUndo);
    };
    const auto before = around();
    const RECT row{w->rc.left - Px(3), ClientY(w->rc.top), Px(kSetCtrlX + kSetCtrlW), ClientY(w->rc.bottom)};
    g_edit.*s->field = v;
    if (IsLookControl(id)) g_edit.model = kModelCustom;
    ApplyEdit(false);
    InvalidateRect(g_hwnd, around() == before ? &row : nullptr, FALSE);
}

void SetTextSize(int percent);

void StepSlider(int id, int dir) {
    if (id == W_OPT_TEXTSIZE) {
        const int next = std::clamp(TextSizeIndex() + dir, 0, kTextSizeCount - 1);
        if (next != TextSizeIndex()) SetTextSize(kTextSizes[next]);
        return;
    }
    const SliderDef* s = SliderFor(id);
    if (!s) return;
    const float v = std::clamp(g_edit.*s->field + dir * s->key, s->lo, s->hi);
    g_edit.*s->field = std::round(v / s->step) * s->step;
    if (IsLookControl(id)) g_edit.model = kModelCustom;
    ChangedEdit();
}

void SetChannel(bool experimental);
std::wstring RowSection(int index) {
    const auto rows = Rows();
    return index > 0 && index < (int)rows.size() ? SectionFor(rows[index].path) : std::wstring();
}

// A profile button in a row, on top or in the save box was pressed.
void PickProfile(const std::wstring& section, int choice, bool all) {
    const Profiles p = section == g_section ? g_look : LoadLook(section);
    const auto choices = ProfileChoices(p.has, p.active, all);
    if (choice >= 0 && choice < (int)choices.size() && choices[choice] != p.active) UseProfile(section, choices[choice]);
}

void SetSegment(int id, int index) {
    if (id >= W_ROW_PROFILE && id < W_VID_ROW) {
        if (const std::wstring section = RowSection(id - W_ROW_PROFILE); !section.empty()) PickProfile(section, index, false);
        return;
    }
    switch (id) {
    case W_NOW_PROFILE: return PickProfile(SectionForProc(g_current), index, false);
    case W_PROFILE: return PickProfile(g_section, index, true);
    case W_LOOKS:
        g_looks = index;
        g_openGroup = kGroupInUse;
        g_showPreset = true;
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    case W_UPD_CHANNEL: return SetChannel(index == 1);
    case W_OPT_THEME:
        g_theme = index;
        WriteAppValue(L"app", L"theme", std::to_wstring(index));
        ApplyTheme(g_hwnd);
        return;
    case W_PAGE:
        g_page = index;
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    case W_CONTENT:
        g_edit.decimateX = index == 1;
        g_edit.lineAverage = index == 0;
        break;
    case W_BEZEL_COLOR: g_edit.bezelColor = index; break;
    case W_BEZEL_EXT:
        g_edit.bezelFit = index == 1;
        g_edit.bezelExtended = index == 2;
        break;
    case W_CURVETYPE: g_edit.curveType = index; break;
    case W_MASK: g_edit.mask = index; break;
    case W_MASKSIZE: g_edit.maskSize = kMaskSizes[index]; break;
    case W_LEVELS: g_edit.videoLevels = index == 1 ? 1 : 0; break;
    default: return;
    }
    if (IsLookControl(id)) g_edit.model = kModelCustom;
    ChangedEdit();
}

// A value from a short list (arrow keys step through it, the drop-down picks it).
void SetChoice(int id, int index) {
    const int n = StepperCount(id);
    if (id != W_LINES || index != kResolutionAuto) index = std::clamp(index, 0, n - 1);
    if (index == StepperIndex(id)) return;
    switch (id) {
    // These belong to the game or the screen, so the CRT model stays.
    case W_LINES: ApplyResolution(g_edit, IsVideoSection(), index); break;
    case W_COMPOSITE: g_edit.composite = index; break;
    case W_HDR_MODE: g_edit.hdrGame = index; break;
    case W_SHAPE: g_edit.aspect = index; break;
    case W_BEZEL: g_edit.bezel = index; break;
    case W_CABLE: g_edit.cable = index, g_edit.model = kModelCustom; break;
    default: SetPhosphors(g_edit, kPhosphorOrder[index]), g_edit.model = kModelCustom;
    }
    ChangedEdit();
    if (id == W_HDR_MODE) SyncScreenFilter();   // the screen copy starts or stops
}
void StepValue(int id, int dir) {
    int now = StepperIndex(id);
    if (id == W_LINES && kExperimentalBuild && !IsVideoSection()) {   // Auto comes before the first choice
        if (now == kResolutionAuto && dir < 0) return;
        if (now == 0 && dir < 0) return SetChoice(id, kResolutionAuto);
        if (now == kResolutionAuto) now = -1;
    }
    SetChoice(id, now + dir);
}

// Picking a CRT model sets every look value from it. "Manual" keeps the values, or brings back the ones these settings
// had before a model was picked (this session).
void PickModel(int m) {
    const Settings prev = g_edit;
    if (g_edit.model == kModelCustom && m != kModelCustom) g_customLook[g_section] = g_edit;
    if (m == kModelCustom) {
        if (g_edit.model != kModelCustom || ActivePreset() >= 0) {
            const auto it = g_customLook.find(g_section);
            if (it != g_customLook.end()) CopyLook(it->second, g_edit);
        }
        g_edit.model = kModelCustom;
    } else UseModel(g_edit, m);
    PickResolution(g_edit, m);
    PickedEdit(prev);
}

// A list under a button (id) closes when that button is pressed again. Windows hands the press that closed the list on to
// the window, where it must not open the list once more.
struct {
    int id = W_NONE;
    DWORD at = 0;
} g_closedList;

// Shows a list under w, lined up with its right or left edge, and returns what was picked (0: nothing).
int PickFromList(HMENU menu, const Widget& w, bool right) {
    POINT pt{right ? w.rc.right : w.rc.left, ClientY(w.rc.bottom) + Px(2)};
    ClientToScreen(g_hwnd, &pt);
    HideTip();
    const int id = w.id;   // the widgets may be laid out again meanwhile
    const int pick = (int)TrackPopupMenu(menu, TPM_RETURNCMD | (right ? TPM_RIGHTALIGN : TPM_LEFTALIGN) | TPM_TOPALIGN | TPM_NONOTIFY, pt.x, pt.y, 0, g_hwnd, nullptr);
    g_closedList = {id, GetTickCount()};
    DestroyMenu(menu);
    return pick;
}
std::wstring MenuText(const std::wstring& t) {   // "&" shows as itself, not as an underline
    std::wstring safe;
    for (wchar_t c : t) safe += c == L'&' ? L"&&" : std::wstring(1, c);
    return safe;
}

// Resolution > Custom (0.52): any size within what the filter can draw.
enum { kResLines = 440, kResWidth, kResUse };
void CustomResolutionDialog() {
    DlgSpec d;
    d.heading = L"Custom resolution";
    d.text = L"The size the game draws in, before your screen or emulator enlarges it.";
    const int lines = std::clamp(g_edit.sourceLines, kCustomLinesMin, kCustomLinesMax);   // phosphor.ini may hold more
    const int width = g_edit.sourceWidth ? std::clamp(g_edit.sourceWidth, kCustomWidthMin, kCustomWidthMax) : 0;
    d.fields = {{kResLines, L"Height", std::to_wstring(kCustomLinesMin) + L" to " + std::to_wstring(kCustomLinesMax) + L" lines", std::to_wstring(lines), 4},
                {kResWidth, L"Width", std::to_wstring(kCustomWidthMin) + L" to " + std::to_wstring(kCustomWidthMax), width ? std::to_wstring(width) : L"", 4}};
    d.note = L"Without a width, it follows the picture's shape.";
    d.buttons = {{kResUse, L"Use", kDlgPrimary}, {IDCANCEL, L"Cancel"}};
    d.defaultId = kResUse;
    Settings typed = g_edit;
    d.onButton = [&typed](HWND, int, DlgSpec& s) {
        if (ApplyCustomResolution(typed, WideToUtf8(s.fields[0].value), WideToUtf8(s.fields[1].value))) return true;
        s.error = L"Type whole numbers within the limits. Width can stay empty.";
        return false;
    };
    const std::wstring section = g_section;
    if (ShowDialog(g_hwnd, d) != kResUse || g_section != section) return;   // another game was picked meanwhile
    g_edit.sourceLines = typed.sourceLines;
    g_edit.sourceWidth = typed.sourceWidth;
    g_edit.interlaced = g_edit.autoLines = false;
    ChangedEdit();
}

// The answer to "Find", or why there is none.
enum { kFindUse = 445 };
void ShowFound() {
    const std::wstring section = g_find.section;
    const FoundLines found{(int)g_lastStatus.findLines, (int)g_lastStatus.findFiner, g_lastStatus.findBars != 0, (int)g_lastStatus.findWidth};
    g_find.id = 0;
    InvalidateRect(g_hwnd, nullptr, FALSE);
    if (g_section != section || !IsWindowEnabled(g_hwnd)) return;   // other settings, or a dialog, came up meanwhile
    if (!found.lines) {
        ShowMessage(g_hwnd, DlgIcon::None, L"Couldn't tell the resolution",
                    L"The game may smooth its picture. Try again in a busier scene, or pick the console's resolution from the list.");
        return;
    }
    const std::wstring size = Utf8ToWide(FoundSize(found));
    DlgSpec d;
    d.heading = L"This game draws " + size;
    d.text = Utf8ToWide(FoundText(g_edit, found));
    d.buttons = {{kFindUse, L"Use " + size, kDlgPrimary}, {IDCANCEL, L"Cancel"}};
    d.defaultId = kFindUse;
    if (ShowDialog(g_hwnd, d) != kFindUse || g_section != section) return;
    UseFound(g_edit, found);
    ChangedEdit();
}

void FindLines() {
    if (!g_control || !FindShown()) return;
    g_find.id = g_find.last = std::max(g_find.last + 1, (uint32_t)GetTickCount() | 1u);   // never one a game has answered
    g_find.section = g_section;
    g_find.waiting = false;
    g_find.frames = g_lastStatus.frames;
    AskLines(g_control, g_lastStatus.pid, g_find.id);
    SetTimer(g_hwnd, kFindTimer, 4000, nullptr);
}

// An answer that comes while the person is in the game waits until they are back.
void ShowAnswer() {
    if (g_find.id && g_statusValid && g_lastStatus.findId == g_find.id && GetForegroundWindow() == g_hwnd) {
        KillTimer(g_hwnd, kFindTimer);
        ShowFound();
    }
}

void NothingFoundYet() {
    KillTimer(g_hwnd, kFindTimer);
    if (!g_find.id || g_find.waiting || GetForegroundWindow() != g_hwnd || !IsWindowEnabled(g_hwnd)) return;
    ReadStatus();
    if (g_statusValid && g_lastStatus.findId == g_find.id) return ShowAnswer();
    if (g_lastStatus.frames != g_find.frames) {   // a slow game
        g_find.frames = g_lastStatus.frames;
        SetTimer(g_hwnd, kFindTimer, 4000, nullptr);
        return;
    }
    g_find.waiting = true;
    ShowMessage(g_hwnd, DlgIcon::None, L"The game is paused",
                L"It shows no new pictures while Phosphor is in front. Play for a few seconds, then come back for the answer.");
}

constexpr int kPickVideo = 9000;   // the game picker's "Video players" item
constexpr int kPickCustom = 9001, kPickAuto = 9002;  // the Resolution list's "Custom" and "Auto"
constexpr int kPickShow = 10;      // the sort list's second part: kPickShow + kShowAll, kShowOn, kShowOff

// Games: how the list is sorted, and what it shows.
void OpenSort() {
    const Widget* w = Find(W_SORT);
    if (!w) return;
    HMENU menu = CreatePopupMenu();
    for (int i = 0; i < 3; ++i) AppendMenuW(menu, MF_STRING | (i == g_sort ? MF_CHECKED : 0), 1 + i, kSortNames[i]);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 9, L"Show");
    for (int i = 0; i < 3; ++i) AppendMenuW(menu, MF_STRING | (i == g_show ? MF_CHECKED : 0), kPickShow + i, kShowNames[i]);
    const int pick = PickFromList(menu, *w, true);
    if (pick >= kPickShow) g_show = pick - kPickShow;
    else if (pick > 0) g_sort = pick - 1;
    else return;
    g_lists[kGamesList].pos = 0;
    WriteAppValue(L"app", L"games_sort", std::to_wstring(g_sort));
    WriteAppValue(L"app", L"games_show", std::to_wstring(g_show));
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void OpenDropdown(int id) {
    const Widget* w = Find(id);
    if (!w) return;
    HMENU menu = CreatePopupMenu();
    const auto rows = AllRows();
    if (id == W_GAME_PICK) {
        const int sel = IsVideoSection() ? -1 : SelectedRow(rows);
        for (int i = 0; i < (int)rows.size(); ++i) {
            AppendMenuW(menu, MF_STRING | (i == sel ? MF_CHECKED : 0), 1 + i, (MenuText(rows[i].name) + (i && IsCurrent(rows[i].path) ? L"\tRunning" : L"")).c_str());
            if (i) continue;
            if (g_videosOn) AppendMenuW(menu, MF_STRING | (IsVideoSection() ? MF_CHECKED : 0), kPickVideo, L"Video players");
            if (rows.size() > 1) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
    } else if (id == W_LINES) {   // TV line counts, consoles with their exact width (0.53) and PC monitor modes (0.23), under lines
        int n = 0;
        const ResolutionChoice* c = ResolutionChoices(IsVideoSection(), &n);
        const int cur = StepperIndex(id);
        if (kExperimentalBuild && !IsVideoSection()) {   // 0.57
            AppendMenuW(menu, MF_STRING | (cur == kResolutionAuto ? MF_CHECKED : 0), kPickAuto, L"Auto\tFollows the game while you play");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        for (int i = 0; i < n; ++i) {
            if (i > 0 && (c[i].pc != c[i - 1].pc || (c[i].width != 0) != (c[i - 1].width != 0))) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            const std::wstring t = std::wstring(c[i].label) + L"\t" + c[i].hint;
            AppendMenuW(menu, MF_STRING | (i == cur ? MF_CHECKED : 0), 1 + i, t.c_str());
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        const std::wstring own = L"Custom\t" + (cur == -1 ? StepperText(id) : std::wstring(L"Type a height and width"));
        AppendMenuW(menu, MF_STRING | (cur == -1 ? MF_CHECKED : 0), kPickCustom, own.c_str());
    } else {
        const int n = StepperCount(id), cur = StepperIndex(id);
        for (int i = 0; i < n; ++i) {
            const auto [name, hint] = ChoiceText(id, i);
            AppendMenuW(menu, MF_STRING | (i == cur ? MF_CHECKED : 0), 1 + i, (std::wstring(name) + L"\t" + hint).c_str());
        }
    }
    const bool right = id == W_LINES || id == W_SHAPE || id == W_COMPOSITE || id == W_HDR_MODE;   // lists wider than their box grow to the left (0.23)
    const int pick = PickFromList(menu, *w, right);
    if (pick <= 0) return;
    if (id != W_GAME_PICK) {
        if (pick == kPickCustom) CustomResolutionDialog();
        else SetChoice(id, pick == kPickAuto ? kResolutionAuto : pick - 1);
    } else if (pick == kPickVideo) Select(L"video", L"");
    else if (pick == 1) Select(L"default", L"");
    else Select(SectionFor(rows[pick - 1].path), rows[pick - 1].path);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- games

void SetIgnored(const std::wstring& path, bool ignore) {
    g_ignored.Set(path, ignore);
    WriteAppValue(L"app", L"not_games", JoinNameList(g_ignored.added));
    WriteAppValue(L"app", L"not_ignored", JoinNameList(g_ignored.unchecked));
    SetIgnoredApps(g_ignored);
}

// "Ignore" beside a program's name. The row stays on it, so the box can be unchecked again, until another game comes up
// or the tab is left.
void ToggleIgnore() {
    if (!g_hasCurrent) {
        const std::wstring path = g_hidden.path;
        g_hidden = ProcInfo{};
        SetIgnored(path, false);
        Rescan();
        return;
    }
    if (g_games.Contains(g_current.path)) return;
    SetIgnored(g_current.path, true);
    const ProcInfo hidden = g_current;
    ClearCurrent();
    g_hidden = hidden;
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// A program file picked by the person, or nothing.
std::wstring PickExe(const wchar_t* title, const wchar_t* filter) {
    std::vector<wchar_t> file(32768);
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = DialogOwner();
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file.data();
    ofn.nMaxFile = (DWORD)file.size();
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    return GetOpenFileNameW(&ofn) ? std::wstring(file.data()) : std::wstring();
}

enum { kIgnoredAdd = 450, kIgnoredOwn = 1000, kIgnoredGroup = 2000, kIgnoredApp = 3000 };
void IgnoredAppsDialog() {
    std::vector<std::wstring> own = g_ignored.added;   // one unchecked here stays until the window closes
    std::vector<bool> open(BuiltInIgnored().size());
    auto fill = [&](DlgSpec& d) {
        d.rows.clear();
        if (!own.empty()) d.rows.push_back({DlgRow::Heading, 0, L"Added by you"});
        for (size_t i = 0; i < own.size(); ++i) d.rows.push_back({DlgRow::Check, kIgnoredOwn + (int)i, own[i], g_ignored.Ignores(own[i])});
        d.rows.push_back({DlgRow::Heading, 0, L"Built in"});
        for (size_t g = 0; g < open.size(); ++g) {
            const auto& apps = BuiltInIgnored()[g].apps;
            const size_t on = std::count_if(apps.begin(), apps.end(), [](const wchar_t* a) { return g_ignored.Ignores(a); });
            d.rows.push_back({DlgRow::Group, kIgnoredGroup + (int)g, BuiltInIgnored()[g].name, open[g], false,
                              (on < apps.size() ? std::to_wstring(on) + L" of " : L"") + std::to_wstring(apps.size())});
            for (size_t i = 0; open[g] && i < apps.size(); ++i)
                d.rows.push_back({DlgRow::Check, kIgnoredApp + (int)(g * 100 + i), apps[i], g_ignored.Ignores(apps[i]), true});
        }
    };
    DlgSpec d;
    d.heading = L"Ignored apps";
    d.headingTip = L"Phosphor never shows or filters these apps.";
    d.buttons = {{kIgnoredAdd, L"Add app", kDlgNormal, true}, {IDOK, L"Done", kDlgPrimary}};
    d.defaultId = d.cancelId = IDOK;
    d.onRow = [&](int id, DlgSpec& s) {
        if (id >= kIgnoredGroup && id < kIgnoredApp) open[id - kIgnoredGroup] = !open[id - kIgnoredGroup];
        else {
            const std::wstring name = id < kIgnoredGroup ? own[id - kIgnoredOwn] : BuiltInIgnored()[(id - kIgnoredApp) / 100].apps[(id - kIgnoredApp) % 100];
            SetIgnored(name, !g_ignored.Ignores(name));
        }
        fill(s);
    };
    d.onButton = [&](HWND window, int id, DlgSpec& s) {
        if (id != kIgnoredAdd) return true;
        const HWND was = g_dialogOwner;
        g_dialogOwner = window;
        const std::wstring path = PickExe(L"Add an app to ignore", L"Programs (*.exe)\0*.exe\0");
        if (path.empty()) {
        } else if (g_games.Contains(path)) {
            ShowMessage(window, DlgIcon::Info, L"This app is in your games", L"Remove it on the Games tab first, then add it here.");
        } else {
            SetIgnored(path, true);
            const std::wstring name = SectionFor(path);
            if (!IgnoredCategory(name) && std::find(own.begin(), own.end(), name) == own.end()) own.push_back(name);
        }
        g_dialogOwner = was;
        fill(s);
        return false;
    };
    fill(d);
    ShowDialog(g_hwnd, d);
    g_hidden = ProcInfo{};
    Rescan();
}

// The list is scrolled to the selected row when it is drawn next.
void ShowSelectedRow() {
    const auto rows = Rows();
    const int i = SelectedRow(rows);
    ListArea& l = g_lists[kGamesList];
    if (i > 0 && l.height > 0) l.pos = std::clamp(l.pos, i * kRowH - l.height, (i - 1) * kRowH);
}

// The Filter switch of a program that isn't on the list yet, and "Add a game".
void AddGame(const std::wstring& path, const std::wstring& name) {
    g_games.Add(path, name);
    SetIgnored(path, false);   // added on purpose: it is a game
    if (IsCurrent(path)) g_games.SetPlayed(path);
    ApplyGames();
    const std::wstring section = IsCurrent(path) ? SectionForProc(g_current) : SectionFor(path);
    TurnFilter(section, true);   // also when its settings from before say off, or it was removed while it ran
    Select(section, path);
    ShowSelectedRow();
}

void AddGameDialog() {
    const std::wstring path = PickExe(L"Add a game to Phosphor", L"Games (*.exe)\0*.exe\0");
    if (path.empty()) return;
    if (g_players.Contains(path)) {
        if (g_videosOn) {
            ShowMessage(g_hwnd, DlgIcon::Info, L"This is one of your video players",
                        L"Remove it on the Videos tab first, then add it here as a game.");
            return;
        }
        g_players.Remove(path);   // the Videos tab is off: the game list wins
    }
    const std::wstring ac = DetectAntiCheat(path, {}, NearbyEntries(path));
    if (!ac.empty()) {
        ShowMessage(g_hwnd, DlgIcon::Warning, L"This game has anti-cheat",
                    ac + L" is next to it. Anti-cheat can treat a filter as cheating, so Phosphor stays out of this game.");
        return;
    }
    const std::wstring name = FileDescription(path);
    AddGame(path, name.empty() ? Stem(path) : name);
    Rescan();
}

// The running program's switch.
void ToggleCurrent() {
    if (!g_hasCurrent || !g_current.antiCheat.empty()) return;
    const std::wstring section = SectionForProc(g_current);
    if (CurrentListed()) return TurnFilter(section, !FilterOnFor(section));
    if (!g_current.readable && !g_statusValid) return;
    AddGame(g_current.path, GameName(g_current.path, g_current.title));
    MaybeLoadDx(g_current);   // Direct3D and OpenGL: starts right away, no restart
}

// A question with a named action button (red: it deletes something); Cancel is the default.
bool Confirm(const std::wstring& title, const std::wstring& body, const wchar_t* action) {
    DlgSpec d;
    d.heading = title;
    d.text = body;
    d.buttons = {{100, action, kDlgDanger}, {IDCANCEL, L"Cancel"}};
    d.defaultId = IDCANCEL;
    return ShowDialog(DialogOwner(), d) == 100;
}

// "Remove": the selected game leaves the list, and its profiles go with it.
void RemoveGame() {
    if (IsShared() || g_sectionPath.empty()) return;
    const std::wstring path = g_sectionPath, program = SectionFor(path), name = GameName(path, L"");
    const bool shared = g_games.SharesFileName(path);   // the other game with this file name uses the same profiles
    const int saved = std::max(InfoOf(program).count, InfoOf(g_section).count);
    if (!Confirm(L"Remove " + name + L"?",
                 L"Phosphor stops filtering it" +
                     (shared ? std::wstring(L". Its profiles stay: another game with the same file name uses them.")
                      : !saved ? std::wstring(L".")
                      : saved == 1 ? std::wstring(L" and deletes its saved profile.")
                                   : L" and deletes its " + std::to_wstring(saved) + L" saved profiles."),
                 L"Remove"))
        return;
    if (IsCurrent(path)) {   // the filter in it stays loaded until it closes, so it is turned off
        Settings off = SettingsOf(SectionForProc(g_current));
        off.enabledAtStart = false;
        PushTo(WideToUtf8(program), off);
    }
    g_dirty = false;
    Select(L"default", L"");
    g_games.Remove(path);
    if (!shared) {
        DeleteProfile(program);
        DeleteConsoleProfiles(program);   // 0.38: RetroArch's console looks go with it
    }
    ApplyGames();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- saving (the box at the bottom of the CRT filter tab)

// All three profiles are in use: which one to write over. 0: none.
int PickProfileToReplace() {
    DlgSpec d;
    d.heading = L"Replace which profile?";
    d.text = L"All three are in use.";
    for (int n = 1; n <= kProfiles; ++n)
        d.choices.push_back({100 + n, L"Profile " + std::to_wstring(n), LookName(g_look.saved[n]) + L" \u00b7 " + ResolutionText(g_look.saved[n], false)});
    d.buttons = {{IDCANCEL, L"Cancel"}};
    const int pick = ShowDialog(g_hwnd, d);
    return pick > 100 ? pick - 100 : 0;
}

void SaveLookNow() {
    if (g_dirty) CommitEdit();
    const std::wstring section = g_section;
    const int profile = g_look.shared ? 1 : g_look.SaveSlot() ? g_look.SaveSlot() : PickProfileToReplace();
    if (!profile || section != g_section) return;
    const Profiles before = g_look;
    g_look.Save(profile);
    if (!CommitEdit()) {
        g_look = before;
        CannotSave();
    }
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void UndoLook() {
    if (g_dirty) CommitEdit();
    g_look.Undo();
    ShowLookInUse();
    ChangedEdit();
    if (kExperimentalBuild) SyncScreenFilter();
}

std::wstring SelectedName() {
    if (IsDefaults()) return L"Default settings";
    if (IsVideoSection()) return L"Video players";
    std::wstring name = g_sectionPath.empty() ? g_section : GameName(g_sectionPath, L"");
    if (const SuggestConsole* c = SectionConsoleOf(g_section)) name += L": " + Utf8ToWide(c->name);   // 0.38
    return name;
}

// "Reset to defaults", for the default settings and the video look. It saves at once.
void ResetSettings() {
    if (!(IsDefaults() ? Confirm(L"Reset the default settings?",
                                 L"Games set to Default go back to Phosphor's original look. Profiles and presets stay as they are.", L"Reset")
                       : Confirm(L"Reset the video look?",
                                 L"Video players go back to Phosphor's original look. Your games and presets stay as they are.", L"Reset")))
        return;
    g_edit = FitToScreen(IsDefaults() ? FactorySettings() : VideoFactorySettings());
    g_look.Save(1);
    ShowLookInUse();
    ChangedEdit();
}

// "Reset <page>" (0.31): the open page's values go back to the default settings (a game), or to how Phosphor came
// (the default settings, the video look).
void ResetPage() {
    const Settings prev = g_edit;
    ResetPageValues(g_edit, g_page, IsDefaults() ? FitToScreen(FactorySettings()) : IsVideoSection() ? FitToScreen(VideoFactorySettings()) : g_look.saved[0]);
    PickedEdit(prev);
}

// ---------------------------------------------------------------- video players (Videos tab)

// The players list changed, or a switch: the Vulkan loader list, players' live state, and running players.
void ApplyPlayers() {
    if (g_dirty) CommitEdit();
    SyncScreenFilter();
    ApplyGames();
    PushVideoLive(SettingsOf(L"video"));
    ScanPlayers();
    RefreshSuggestions();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void AddScreenApp(const std::wstring& path, std::wstring name);
// Selects a player that was just added and brings it into view.
void ShowPlayer(const std::wstring& path) {
    g_videoSel = path;
    const auto rows = PlayerRows();
    for (int i = 0; i < (int)rows.size(); ++i)
        if (rows[i].path == path) g_lists[kVideosList].pos = std::max(0.f, (i + 1) * kRowH - g_lists[kVideosList].height);
}
void AddPlayer(const std::wstring& path, std::wstring name) {
    if (const KnownScreenApp* k = KnownScreenAppFor(path)) {   // a browser or Store app
        AddScreenApp(path, k->name);
        return;
    }
    if (g_ignored.NeverAPlayer(path)) {
        ShowMessage(g_hwnd, DlgIcon::Info, L"Phosphor can't filter this app",
                    L"It isn't a video player. Browsers, Photos and Media Player are under Browsers and apps.");
        return;
    }
    if (g_games.Contains(path)) {
        ShowMessage(g_hwnd, DlgIcon::Info, L"This app is in your games",
                    L"Remove it on the Games tab first, then add it here to give it the video look.");
        return;
    }
    if (name.empty()) name = FileDescription(path);
    if (name.empty()) name = Stem(path);
    g_players.Add(path, name);
    ApplyPlayers();
    ShowPlayer(path);
}

void AddPlayerDialog() {
    const std::wstring path = PickExe(L"Add a video player to Phosphor", L"Programs (*.exe)\0*.exe\0");
    if (path.empty()) return;
    const KnownPlayer* k = KnownPlayerFor(path);
    AddPlayer(path, k ? k->name : L"");
}

// "Remove" on the Videos tab: the selected player or app.
void RemovePlayer() {
    g_players.Remove(g_videoSel);
    g_screenApps.Remove(g_videoSel);
    g_videoSel.clear();
    ApplyPlayers();
}

// ---------------------------------------------------------------- Export for mpv (0.17)

bool IsDir(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
std::wstring ParentDir(const std::wstring& p) {
    const size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? std::wstring() : p.substr(0, s);
}
// mpv's own settings folder: %APPDATA%\mpv (made when mpv is installed or first set up), or empty.
std::wstring MpvConfigDir() {
    wchar_t buf[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    if (!n || n >= MAX_PATH) return {};
    const std::wstring dir = std::wstring(buf) + L"\\mpv";
    return IsDir(dir) ? dir : std::wstring();
}

bool WriteBytes(const std::wstring& path, const std::string& bytes, bool append) {
    HANDLE f = CreateFileW(path.c_str(), append ? FILE_APPEND_DATA : GENERIC_WRITE, 0, nullptr, append ? OPEN_ALWAYS : CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD done = 0;
    const bool ok = WriteFile(f, bytes.data(), (DWORD)bytes.size(), &done, nullptr) && done == bytes.size();
    CloseHandle(f);
    return ok;
}
std::string ReadBytes(const std::wstring& path) {
    std::string out;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return out;
    char buf[65536];
    DWORD got = 0;
    while (ReadFile(f, buf, sizeof(buf), &got, nullptr) && got) out.append(buf, got);
    CloseHandle(f);
    return out;
}

// Saves the video look as an mpv user shader. When it goes into a "shaders" folder next to an mpv.conf (or into
// %APPDATA%\mpv\shaders), Phosphor offers to add the line that loads it to that mpv.conf; it's always on the clipboard too.
void ExportForMpv() {
    if (g_dirty) CommitEdit();
    const std::wstring mpvDir = MpvConfigDir();
    std::wstring startDir = mpvDir.empty() ? std::wstring() : (IsDir(mpvDir + L"\\shaders") ? mpvDir + L"\\shaders" : mpvDir);
    wchar_t file[32768] = {};
    wcscpy(file, Utf8ToWide(kMpvShaderFile).c_str());
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"mpv shader (*.glsl)\0*.glsl\0";
    ofn.lpstrDefExt = L"glsl";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 32768;
    ofn.lpstrInitialDir = startDir.empty() ? nullptr : startDir.c_str();
    ofn.lpstrTitle = L"Export the video look for mpv";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (!GetSaveFileNameW(&ofn)) return;
    const std::wstring path = file;
    std::string text = MpvShader(SettingsOf(L"video"), PHOSPHOR_VERSION_STRING);
    std::string crlf;
    for (char c : text) {
        if (c == '\n') crlf += '\r';
        crlf += c;
    }
    if (!WriteBytes(path, crlf, false)) {
        ShowMessage(g_hwnd, DlgIcon::Error, L"Couldn't save the shader",
                    L"Phosphor couldn't write " + path + L". Pick a folder you can write to and try again.");
        return;
    }

    // The mpv.conf line: ~~/shaders/<file> when it's in mpv's own shaders folder, otherwise the full path.
    const std::wstring dir = ParentDir(path), name = FileName(path);
    const bool inShaders = _wcsicmp(FileName(dir).c_str(), L"shaders") == 0;
    const std::wstring confDir = inShaders ? ParentDir(dir) : std::wstring();
    const bool mpvFolder = inShaders && ((!mpvDir.empty() && _wcsicmp(confDir.c_str(), mpvDir.c_str()) == 0) ||
                                         GetFileAttributesW((confDir + L"\\mpv.conf").c_str()) != INVALID_FILE_ATTRIBUTES ||
                                         _wcsicmp(FileName(confDir).c_str(), L"portable_config") == 0);
    std::wstring shaderRef = mpvFolder ? L"~~/shaders/" + name : path;
    std::replace(shaderRef.begin(), shaderRef.end(), L'\\', L'/');
    const std::wstring line = L"glsl-shaders-append=\"" + shaderRef + L"\"";
    CopyToClipboard(g_hwnd, line);

    bool mpvListed = false;   // then the filter draws the look in mpv too
    for (const auto& e : g_players.Distinct())
        if (_wcsicmp(FileName(e.path).c_str(), L"mpv.exe") == 0) mpvListed = true;
    const std::wstring conf = mpvFolder ? confDir + L"\\mpv.conf" : std::wstring();
    const bool confExists = !conf.empty() && GetFileAttributesW(conf.c_str()) != INVALID_FILE_ATTRIBUTES;
    const std::string existing = confExists ? ReadBytes(conf) : std::string();
    const bool already = confExists && existing.find(WideToUtf8(shaderRef)) != std::string::npos;

    DlgSpec spec;
    spec.icon = DlgIcon::Success;
    spec.heading = L"Saved the video look for mpv";
    if (mpvListed && g_playersOn)
        spec.text = L"mpv is in your list of players. Remove it there, or the CRT look is drawn twice.";
    spec.listTitle = L"Add this line to mpv.conf (it's on the clipboard):";
    spec.items = {line};
    const std::wstring after = L"mpv then draws the look itself. Export again after changing it.";
    if (already) {
        spec.listTitle = L"mpv.conf already has this line:";
        spec.note = L"Restart mpv to see the new look. " + after;
        spec.buttons = {{IDOK, L"Close", kDlgPrimary}};
        spec.cancelId = IDOK;
    } else if (!conf.empty()) {
        spec.note = (confExists ? L"Phosphor can add it for you, at the end of " : L"Phosphor can create mpv.conf with this line: ") +
                    conf + L". " + after;
        spec.buttons = {{1, confExists ? L"Add to mpv.conf" : L"Create mpv.conf", kDlgPrimary}, {IDCANCEL, L"Not now"}};
    } else {
        spec.note = L"Paste it into mpv.conf in mpv's settings folder. " + after;
        spec.buttons = {{IDOK, L"Close", kDlgPrimary}};
        spec.cancelId = IDOK;
    }
    if (ShowDialog(g_hwnd, spec) != 1) return;
    std::string add = (existing.empty() || existing.back() == '\n') ? std::string() : std::string("\r\n");
    add += "# Phosphor's CRT look (remove this line to turn it off)\r\n" + WideToUtf8(line) + "\r\n";
    if (WriteBytes(conf, add, true))
        ShowMessage(g_hwnd, DlgIcon::Success, L"Added to mpv.conf",
                    L"Restart mpv to see the CRT look. To turn it off, delete the two Phosphor lines at the end of mpv.conf.");
    else
        ShowMessage(g_hwnd, DlgIcon::Error, L"Couldn't change mpv.conf",
                    L"Phosphor couldn't write " + conf + L". Open it in Notepad and paste the line from the clipboard at the end.");
}

// ---------------------------------------------------------------- presets: using, adding, sharing

void SetTab(int tab);

// Uses a preset on the settings being edited, like picking a CRT model.
void UsePreset(const Preset& p) {
    const Settings prev = g_edit;
    if (g_edit.model == kModelCustom && ActivePreset() < 0) g_customLook[g_section] = g_edit;
    Preset use = p;
    if (IsVideoSection()) use.gameType = -1;   // videos have no Game type (its row is hidden there)
    UsePresetOn(g_edit, use, g_edit.modelShape, MaskScreen());
    PickedEdit(prev);
}

// The sample picture of a preset for dialogs: the CRT model sample at the dialog's scale.
std::function<void(int, int, std::vector<unsigned>&)> SampleRendererFor(const Settings& s);
std::function<void(int, int, std::vector<unsigned>&)> PresetSampleRenderer(const Preset& p) {
    Settings s = g_edit;   // the selected game's line count and picture shape
    ApplyPresetLook(s, PresetLookOn(p, MaskScreen()), false);
    return SampleRendererFor(s);
}
std::function<void(int, int, std::vector<unsigned>&)> SampleRendererFor(const Settings& s) {
    return [s](int w, int h, std::vector<unsigned>& out) {
        double ppl, cols;
        SampleScale(s, ppl, cols);
        SampleView view;
        view.width = w; view.height = h; view.pixelsPerLine = ppl; view.gameColumns = cols;
        std::vector<uint32_t> px;
        RenderSample(s, view, px);
        out.assign(px.begin(), px.end());
    };
}

// The file a preset name is saved to, and whether a preset with this name (any case) or file already exists.
std::wstring PresetPathFor(const std::string& name) {
    return PresetsDirW() + L"\\" + Utf8ToWide(PresetFileStem(name)) + L".phosphor";
}
int FindPresetNamed(const std::string& name, const std::wstring& except = L"") {
    const std::wstring w = Utf8ToWide(name), file = PresetPathFor(name);
    const auto& list = Presets();
    for (int i = 0; i < (int)list.size(); ++i) {
        if (!list[i].own) continue;   // the built-in ones live apart: same names are fine
        if (!except.empty() && _wcsicmp(list[i].path.c_str(), except.c_str()) == 0) continue;
        if (_wcsicmp(Utf8ToWide(list[i].p.name).c_str(), w.c_str()) == 0 || _wcsicmp(list[i].path.c_str(), file.c_str()) == 0)
            return i;
    }
    return -1;
}
bool PresetFileTaken(const std::string& name, const std::wstring& except) {
    const std::wstring file = PresetPathFor(name);
    if (!except.empty() && _wcsicmp(file.c_str(), except.c_str()) == 0) return false;
    return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES || FindPresetNamed(name, except) >= 0;
}

// Writes a preset file (a temporary file first, then moved over the old one). The final path stays in the folder.
bool WritePresetFile(const std::wstring& path, const Preset& p) {
    const std::wstring dir = PresetsDirW();
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    if (_wcsnicmp(path.c_str(), (dir + L"\\").c_str(), dir.size() + 1) != 0 || path.find(L'\\', dir.size() + 1) != std::wstring::npos)
        return false;
    const std::wstring tmp = path + L".tmp";
    if (!WriteBytes(tmp, WritePreset(p), false)) return false;
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    MirrorBackup();
    return true;
}

enum { kClashReplace = 410, kClashKeep = 411 };
// A preset with this name exists: Replace, Keep both (the new one gets "Name (2)"), or Cancel. Returns the name to
// save under and the file to replace (empty: a new file), or false when canceled.
bool ResolvePresetName(Preset& p, std::wstring& replace, const std::wstring& except = L"") {
    replace.clear();
    if (!PresetFileTaken(p.name, except)) return true;
    DlgSpec d;
    d.icon = DlgIcon::Warning;
    d.heading = L"A preset named “" + Utf8ToWide(p.name) + L"” already exists";
    d.text = L"Replace it, or keep both and save this one with a number after its name.";
    d.buttons = {{kClashReplace, L"Replace", kDlgDanger}, {kClashKeep, L"Keep both", kDlgPrimary}, {IDCANCEL, L"Cancel"}};
    d.defaultId = kClashKeep;
    const int pick = ShowDialog(DialogOwner(), d);
    if (pick == kClashReplace) {
        const int i = FindPresetNamed(p.name, except);
        replace = i >= 0 ? Presets()[i].path : PresetPathFor(p.name);
        return true;
    }
    if (pick != kClashKeep) return false;
    for (int n = 2; n < 1000; ++n) {
        const std::string candidate = NumberedPresetName(p.name, n);
        if (!PresetFileTaken(candidate, except)) {
            p.name = candidate;
            return true;
        }
    }
    return false;
}

// Saves a preset as a new file (or over `replace`), then reads the list again.
bool StorePreset(const Preset& p, const std::wstring& replace) {
    const std::wstring path = replace.empty() ? PresetPathFor(p.name) : replace;
    const bool ok = WritePresetFile(path, p);
    // Replacing a preset whose file had another name (made by an older name rule): the new file wins.
    ReadPresets();
    if (!ok)
        ShowMessage(DialogOwner(), DlgIcon::Error, L"Couldn't save the preset",
                    L"Phosphor can't write to its presets folder. Check that it isn't read-only.", PresetsDirW());
    return ok;
}

bool HasPresetName(HWND, int, DlgSpec& d) {
    if (!CleanPresetText(WideToUtf8(d.fields[0].value), kPresetNameMax).empty()) return true;
    d.error = L"Type a name for the preset.";
    return false;
}

std::wstring g_presetAuthor;   // remembered for the next preset ([app] preset_author)

enum { kSaveName = 420, kSaveDesc, kSaveAuthor, kSaveOk };
// "Add current look": a name, an optional description and author. Returns the preset's file, empty if none was added.
std::wstring AddLookDialog() {
    if (g_presetAuthor.empty()) g_presetAuthor = ReadAppValue(L"preset_author", L"");
    DlgSpec d;
    d.heading = L"Add current look";
    d.fields = {{kSaveName, L"Name", L"", L"My " + LookName(g_edit), (int)kPresetNameMax},
                {kSaveDesc, L"Description", L"Optional", L"", (int)kPresetDescriptionMax},
                {kSaveAuthor, L"Author", L"Optional", g_presetAuthor, (int)kPresetAuthorMax}};
    d.buttons = {{kSaveOk, L"Add", kDlgPrimary}, {IDCANCEL, L"Cancel"}};
    d.defaultId = kSaveOk;
    d.onButton = HasPresetName;
    if (ShowDialog(DialogOwner(), d) != kSaveOk) return {};
    Preset p = MakePreset(g_edit, WideToUtf8(d.fields[0].value), WideToUtf8(d.fields[2].value), WideToUtf8(d.fields[1].value),
                          PHOSPHOR_VERSION_STRING);
    if (IsVideoSection()) p.gameType = -1;   // a preset from the video look leaves games' Game type alone
    g_presetAuthor = Utf8ToWide(p.author);
    WriteAppValue(L"app", L"preset_author", g_presetAuthor);
    std::wstring replace;
    if (!ResolvePresetName(p, replace) || !StorePreset(p, replace)) return {};
    UsePreset(p);
    return replace.empty() ? PresetPathFor(p.name) : replace;
}

enum { kImportUse = 430, kImportAdd };
struct Imported {
    std::wstring path;   // empty: nothing was added
    bool used = false;
};
// Shows what a preset file or pasted text holds and adds it.
Imported ImportPresetBytes(const std::string& bytes, const std::wstring& fallbackName, bool fromClipboard) {
    const PresetRead r = ReadPreset(bytes, PHOSPHOR_VERSION_STRING, WideToUtf8(fallbackName));
    if (!r.ok()) {
        if (fromClipboard)
            ShowMessage(DialogOwner(), DlgIcon::Warning, L"The clipboard doesn't have a Phosphor preset",
                        L"Copy the whole preset text, from its first line to its last, then try again.");
        else if (r.error == PresetError::TooBig)
            ShowMessage(DialogOwner(), DlgIcon::Warning, L"This file is too big to be a preset",
                        L"A Phosphor preset is a small text file, a few hundred bytes.", fallbackName);
        else
            ShowMessage(DialogOwner(), DlgIcon::Warning, L"This isn't a Phosphor preset",
                        L"It may be damaged. Get the file again, or choose another one.", fallbackName);
        return {};
    }
    Preset p = r.preset;
    const std::wstring name = Utf8ToWide(p.name);
    if (r.needsNewer) {
        ShowMessage(DialogOwner(), DlgIcon::Info, L"This preset needs a newer Phosphor",
                    L"\u201c" + name + L"\u201d needs Phosphor " + Utf8ToWide(p.minVersion) +
                        L" or newer. Update Phosphor on the Games tab, then import it again.");
        return {};
    }
    DlgSpec d;
    d.heading = L"Add " + name + L"?";
    d.text = p.description.empty() ? std::wstring(L"A preset of CRT settings.") : Utf8ToWide(p.description);
    d.renderImage = PresetSampleRenderer(p);
    d.imageW = 208;
    d.imageH = 115;
    if (!p.author.empty()) d.note = L"By " + Utf8ToWide(p.author);
    if (r.newerFormat) d.note += (d.note.empty() ? L"" : L"\n") + std::wstring(L"Made with a newer Phosphor, so some settings are skipped.");
    d.buttons = {{kImportUse, L"Add and use", kDlgPrimary}, {kImportAdd, L"Add"}, {IDCANCEL, L"Cancel"}};
    d.defaultId = kImportUse;
    const int pick = ShowDialog(DialogOwner(), d);
    if (pick != kImportUse && pick != kImportAdd) return {};
    Imported done{{}, pick == kImportUse};
    // An identical preset is already there: nothing to add.
    const int same = FindPresetNamed(p.name);
    if (same >= 0 && Presets()[same].p.name == p.name && Presets()[same].p.description == p.description &&
        Presets()[same].p.author == p.author && PresetLookEquals(Presets()[same].p.look, p.look, true)) {
        done.path = Presets()[same].path;
    } else {
        std::wstring replace;
        if (!ResolvePresetName(p, replace) || !StorePreset(p, replace)) return {};
        done.path = replace.empty() ? PresetPathFor(p.name) : replace;
    }
    if (done.used) UsePreset(p);
    return done;
}

Imported ImportPresetFile(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        ShowMessage(DialogOwner(), DlgIcon::Warning, L"Couldn't open the file", L"Phosphor can't read this file. Close other programs that use it, then try again.", path);
        return {};
    }
    if (fa.nFileSizeHigh || fa.nFileSizeLow > kPresetMaxBytes * 2) {
        ShowMessage(DialogOwner(), DlgIcon::Warning, L"This file is too big to be a preset",
                    L"A Phosphor preset is a small text file, a few hundred bytes.", path);
        return {};
    }
    return ImportPresetBytes(ReadBytes(path), Stem(path), false);
}

Imported PastePreset() {
    std::wstring text;
    if (OpenClipboard(g_hwnd)) {
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (const wchar_t* p = (const wchar_t*)GlobalLock(h)) {
                text.assign(p, wcsnlen(p, kPresetMaxBytes + 1));
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
    }
    if (text.size() > kPresetMaxBytes) text.clear();   // far too long for a preset
    return ImportPresetBytes(WideToUtf8(text), L"", true);
}

// The preset as text with Windows line ends, for pasting into a chat or forum post.
std::wstring PresetClipboardText(const Preset& p) {
    std::wstring w;
    for (wchar_t c : Utf8ToWide(WritePreset(p))) {
        if (c == L'\n') w += L'\r';
        w += c;
    }
    return w;
}

void ExportPreset(const PresetEntry& e) {
    wchar_t file[32768] = {};
    wcsncpy(file, (Utf8ToWide(PresetFileStem(e.p.name)) + L".phosphor").c_str(), 32767);
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = DialogOwner();
    ofn.lpstrFilter = L"Phosphor preset (*.phosphor)\0*.phosphor\0";
    ofn.lpstrDefExt = L"phosphor";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 32768;
    ofn.lpstrTitle = L"Export the preset";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (!GetSaveFileNameW(&ofn)) return;
    if (!WriteBytes(file, WritePreset(e.p), false))
        ShowMessage(DialogOwner(), DlgIcon::Error, L"Couldn't save the preset", L"Phosphor can't write to that folder. Choose another one.", file);
}

// Returns where the renamed preset is, or nothing.
std::wstring RenamePreset(const PresetEntry& e) {
    DlgSpec d;
    d.heading = L"Rename preset";
    d.fields = {{kSaveName, L"Name", L"", Utf8ToWide(e.p.name), (int)kPresetNameMax}};
    d.buttons = {{kSaveOk, L"Rename", kDlgPrimary}, {IDCANCEL, L"Cancel"}};
    d.defaultId = kSaveOk;
    d.onButton = HasPresetName;
    if (ShowDialog(DialogOwner(), d) != kSaveOk) return {};
    Preset p = e.p;
    p.name = CleanPresetText(WideToUtf8(d.fields[0].value), kPresetNameMax);
    if (p.name == e.p.name) return {};
    std::wstring replace;
    if (!ResolvePresetName(p, replace, e.path)) return {};
    const std::wstring path = replace.empty() ? PresetPathFor(p.name) : replace;
    if (!StorePreset(p, replace)) return {};
    if (_wcsicmp(path.c_str(), e.path.c_str()) != 0) {
        DeleteFileW(e.path.c_str());
        ForgetInBackup(e.path);
        MirrorBackup();
        ReadPresets();
    }
    return path;
}

bool DeletePreset(const PresetEntry& e) {
    if (!Confirm(L"Delete " + Utf8ToWide(e.p.name) + L"?", L"This can't be undone. Export it first to keep a copy.", L"Delete preset")) return false;
    if (!DeleteFileW(e.path.c_str()))
        ShowMessage(DialogOwner(), DlgIcon::Error, L"Couldn't delete the preset", L"Phosphor can't write to its presets folder. Check that it isn't read-only.", e.path);
    ForgetInBackup(e.path);
    MirrorBackup();
    ReadPresets();
    return true;
}

// The presets and their groups, for Browse presets and the Filter Overlay.
void FillPresets(std::vector<PickEntry>& entries, std::vector<PickGroup>& groups) {
    const auto& list = Presets();
    const int active = ActivePreset();
    entries.assign(list.size(), {});
    groups.clear();
    for (const PresetGroup& g : PresetGroups()) {
        groups.push_back({g.name, g.items});
        for (int i : g.items) {
            const Preset& p = list[i].p;
            entries[i] = {list[i].path, PresetTitle(list[i]), list[i].own ? Utf8ToWide(p.name) : PresetTitle(list[i]), Utf8ToWide(p.description),
                          g.name + (p.author.empty() || !list[i].own ? L"" : L" \u00b7 by " + Utf8ToWide(p.author)), list[i].own, i == active};
        }
    }
}
void RenderPreset(int i, int w, int h, std::vector<unsigned>& out) {
    if (i < (int)Presets().size()) PresetSampleRenderer(Presets()[i].p)(w, h, out);
}
int PresetAt(const std::wstring& path) {
    const auto& list = Presets();
    for (int i = 0; i < (int)list.size(); ++i)
        if (_wcsicmp(list[i].path.c_str(), path.c_str()) == 0) return i;
    return -1;
}

// "Browse all": every preset with its picture, and the buttons to add and share them. Nothing changes until Use.
void BrowsePresetsWindow() {
    if (g_dirty) CommitEdit();
    ReadPresets();
    BrowseHost h;
    FillPresets(h.entries, h.groups);
    h.render = RenderPreset;
    h.footnote = L"For " + (IsDefaults() ? std::wstring(L"your default settings") : IsVideoSection() ? std::wstring(L"your video players") : SelectedName());
    h.act = [&h](HWND window, int action, int entry, const std::wstring& file) {
        const HWND was = g_dialogOwner;
        g_dialogOwner = window;
        std::wstring path;   // the entry to select
        bool used = false;
        const PresetEntry e = entry >= 0 && entry < (int)Presets().size() ? Presets()[entry] : PresetEntry{};
        auto add = [&](const Imported& i) { path = i.path, used = i.used; };
        switch (action) {
        case kBrowseAdd: path = AddLookDialog(); break;
        case kBrowseImport:
            if (const std::wstring from = PickExe(L"Import a Phosphor preset", L"Phosphor presets (*.phosphor)\0*.phosphor\0Text files (*.txt)\0*.txt\0"); !from.empty())
                add(ImportPresetFile(from));
            break;
        case kBrowseDrop: add(ImportPresetFile(file)); break;
        case kBrowsePaste: add(PastePreset()); break;
        case kBrowseExport: ExportPreset(e); break;
        case kBrowseCopy:
            if (!CopyToClipboard(window, PresetClipboardText(e.p)))
                ShowMessage(window, DlgIcon::Warning, L"Couldn't copy", L"Another app is using the clipboard. Try again.");
            break;
        case kBrowseRename: path = RenamePreset(e); break;
        case kBrowseDelete: DeletePreset(e); break;
        }
        g_dialogOwner = was;
        FillPresets(h.entries, h.groups);
        return used ? kBrowseUsed : path.empty() ? -1 : PresetAt(path);
    };
    const int pick = BrowsePresets(g_hwnd, h, -1, ActivePreset());
    if (pick >= 0 && pick < (int)Presets().size()) UsePreset(Presets()[pick].p);
    ShowLookInUse();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// Filter Overlay (0.37): the window steps aside for a small panel at the bottom left of the game's screen. Picks apply
// live. Undo puts back everything from before the panel opened; Save saves the profile.
bool BackToGame();
void ShowFromTray();
void OpenFilterOverlay() {
    if (g_dirty) CommitEdit();
    ReadPresets();
    PickerHost h;
    h.target = SelectedName() + L" \u00b7 " + (g_look.active ? L"Profile " + std::to_wstring(g_look.active) : std::wstring(L"Default settings"));
    FillPresets(h.presets, h.groups);
    std::vector<int> models;
    for (int m : kModelOrder) {
        if (m == kModelCustom) continue;
        models.push_back(m);
        PickEntry e;
        e.title = e.name = ModelName(m);
        e.description = ModelDescription(m);
        h.models.push_back(e);
    }
    h.renderPreset = RenderPreset;
    h.renderModel = [models](int e, int w, int hh, std::vector<unsigned>& out) { SampleRendererFor(ModelSettings(models[e]))(w, hh, out); };
    h.apply = [models](bool model, int e) {
        if (model) PickModel(models[e]);
        else if (e < (int)Presets().size()) UsePreset(Presets()[e].p);
    };
    h.undo = [before = g_look] {
        const bool on = g_edit.enabledAtStart;   // the Filter switch is not part of the picks
        g_look = before;
        g_edit.enabledAtStart = on;
        ChangedEdit();
    };
    if (SelectedIsRunning()) h.screenOf = g_current.window ? g_current.window : MainWindowOf(g_current.pid);
    // Opens where the look in use is: its preset's group, else its model.
    const int active = ActivePreset();
    if (active >= 0) {
        h.startEntry = active;
        for (size_t g = 0; g < h.groups.size(); ++g)
            if (std::find(h.groups[g].entries.begin(), h.groups[g].entries.end(), active) != h.groups[g].entries.end()) h.startGroup = (int)g;
    } else if (g_edit.model != kModelCustom) {
        h.startModels = true;
        h.startEntry = (int)(std::find(models.begin(), models.end(), g_edit.model) - models.begin());
    }
    HideTip();
    // Not while all three profiles are in use and one has to make room: that question is in Phosphor's window.
    h.backToGame = [] { return SelectedIsRunning() && (g_look.SaveSlot() || !g_look.NeedsSave()) && BackToGame(); };
    const PickResult result = FilterOverlay(g_hwnd, h);
    if (result == PickResult::Saved && g_look.NeedsSave()) {
        if (!g_look.SaveSlot()) ShowFromTray();
        SaveLookNow();
    }
    ShowLookInUse();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// For the shortcuts that change the settings of the game in front: selects it, so the window shows what changes. False: not now.
bool SelectGameInFront() {
    if (!CurrentListed()) return false;
    const std::wstring section = SectionForProc(g_current);   // RetroArch: the look of the console it runs
    if (g_section == section) return true;
    if (!IsWindowEnabled(g_hwnd)) return false;   // a dialog or panel is open for other settings
    Select(section, g_current.path);
    return true;
}

// The shortcuts for more or fewer lines (0.56). They repeat while held, so the file is written once they rest.
void StepLinesForGame(int steps) {
    if (!SelectGameInFront()) return;
    ReadStatus();
    if (const int lines = LiveLines()) g_edit.sourceLines = lines;   // Auto: on from the lines it found
    StepLines(g_edit, steps);
    ApplyEdit(false);
    SetTimer(g_hwnd, kLinesTimer, 500, nullptr);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// The in-game preset shortcuts (0.37, Ctrl+F7 / Ctrl+F8): the previous or next preset in the list's order, on the game
// in front.
void StepPresetForGame(int dir) {
    if (!SelectGameInFront()) return;
    ReadPresets();
    std::vector<int> order;
    for (const PresetGroup& g : PresetGroups()) order.insert(order.end(), g.items.begin(), g.items.end());
    if (order.empty()) return;
    const int n = (int)order.size();
    const auto it = std::find(order.begin(), order.end(), ActivePreset());
    const int at = it == order.end() ? (dir > 0 ? -1 : 0) : (int)(it - order.begin());
    UsePreset(Presets()[order[((at + dir) % n + n) % n]].p);
    ShowLookInUse();
}

// "Try it" on the Games tab: the suggested preset goes on this game's (or console's) settings. It isn't saved yet.
void TrySuggestion() {
    const PresetSuggestion v = CurrentSuggestion(BuildCard());
    if (v.preset < 0) return;
    const Preset p = Presets()[v.preset].p;
    Select(v.section, g_current.path);
    SetTab(kTabFilter);
    UsePreset(p);
}

void DismissSuggestion() {
    const PresetSuggestion v = CurrentSuggestion(BuildCard());
    if (v.preset < 0) return;
    g_suggestOff.push_back(WideToUtf8(v.section));
    WriteAppValue(L"app", L"suggest_off", Utf8ToWide(JoinSectionList(g_suggestOff)));
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// Files dropped on the window: presets are imported (one question each), anything else is explained.
void DropFiles(HDROP drop) {
    std::vector<std::wstring> files;
    const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < n && i < 20; ++i) {
        const UINT len = DragQueryFileW(drop, i, nullptr, 0);
        std::wstring f(len, L'\0');
        DragQueryFileW(drop, i, f.data(), len + 1);
        files.push_back(f);
    }
    DragFinish(drop);
    bool other = false;
    for (const auto& f : files) {
        const std::wstring l = Lower(f);
        if (l.size() <= 9 || l.compare(l.size() - 9, 9, L".phosphor") != 0) {
            other = true;
            continue;
        }
        if (g_tab != kTabFilter) SetTab(kTabFilter);
        if (const Imported i = ImportPresetFile(f); !i.path.empty() && !i.used) {   // added, not in use: show where it is
            g_looks = 1;
            g_openGroup = kOwnGroup;
            g_showPreset = true;
        }
    }
    if (other)
        ShowMessage(g_hwnd, DlgIcon::Info, L"Only presets can be dropped here",
                    L"These are .phosphor files. To add a game, use Add a game on the Games tab.");
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- screen-copy filter (0.22)

// A browser or Store app for the screen copy. Store apps are listed by exe name (their folder changes with
// every app update). Listing never switches the screen copy on: that's the Videos tab's switch.
void AddScreenApp(const std::wstring& path, std::wstring name) {
    const KnownScreenApp* k = KnownScreenAppFor(path);
    const std::wstring entry = k && k->store ? std::wstring(k->exe) : path;
    if (name.empty()) name = k ? k->name : Stem(path);
    g_screenApps.Add(entry, name);
    ApplyPlayers();
    ShowPlayer(entry);
}

DWORD g_screenGame;   // the old game phosphor_screen.exe was told to filter
bool ScreenFilterRunning() { return g_screenProc && WaitForSingleObject(g_screenProc, 0) == WAIT_TIMEOUT; }

// Stops phosphor_screen.exe: asks it to close, then ends it if it hasn't after 2 seconds.
void StopScreenFilter() {
    if (HWND w = FindWindowExW(HWND_MESSAGE, nullptr, L"PhosphorScreenCopy", nullptr)) PostMessageW(w, WM_CLOSE, 0, 0);
    if (!g_screenProc) return;
    if (WaitForSingleObject(g_screenProc, 2000) == WAIT_TIMEOUT) TerminateProcess(g_screenProc, 0);
    CloseHandle(g_screenProc);
    g_screenProc = nullptr;
    g_screenGame = 0;
}

// Runs phosphor_screen.exe while the screen copy is on and has apps, or an old game needs it, and only then. It quits with Phosphor.
void SyncScreenFilter() {
    const DWORD game = g_hasCurrent && ScreenCopied(g_current) ? g_current.pid : 0;
    if (g_screenGame && !game && g_hasCurrent && g_current.pid == g_screenGame) {   // switched off: the filter is gone at once
        CloseStatus();
        g_statusValid = false;
    }
    const bool want = (ScreenActive() || game) && !g_screenExe.empty() && !g_uninstalled && !g_quitting;
    if (want == ScreenFilterRunning()) {
        if (!want || game == g_screenGame) return;
        // No window yet: phosphor_screen.exe is still starting, and the next look at the game sends it.
        if (HWND w = FindWindowExW(HWND_MESSAGE, nullptr, L"PhosphorScreenCopy", nullptr))
            if (PostMessageW(w, kMsgScreenGame, game, 0)) g_screenGame = game;
        return;
    }
    if (!want) {
        StopScreenFilter();
        return;
    }
    if (g_screenProc) {
        CloseHandle(g_screenProc);
        g_screenProc = nullptr;
    }
    std::wstring cmd = L"\"" + g_screenExe + L"\" --parent " + std::to_wstring(GetCurrentProcessId());
    if (game) cmd += L" --game " + std::to_wstring(game);
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(g_screenExe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        g_screenProc = pi.hProcess;
        g_screenGame = game;
    }
}

void UninstallFromApp() {
    if (g_dirty) CommitEdit();   // keep the latest settings if they're kept
    StopScreenFilter();
    g_hdrFor = 0;   // Windows HDR off now, while its note can still be read and cleared
    g_hdrScreen.clear();
    RestoreWindowsHdr();
    if (!Uninstall(g_hwnd)) {
        StartColorRefresh();
        SyncWindowsHdr();
        SyncScreenFilter();
        return;
    }
    StopHdrGuard();
    g_uninstalled = true;
    DestroyWindow(g_hwnd);
}

void SaveHotkeys() {
    for (const auto& [key, value] : HotkeyValues(g_hotkeys)) WriteAppValue(L"hotkeys", Utf8ToWide(key).c_str(), Utf8ToWide(value));
    PushLive();   // running games pick them up at once
}

struct Shortcut {
    int id;
    unsigned Hotkeys::*key;
    const wchar_t* name;
};
const Shortcut kShortcuts[kHotkeyCount] = {
    {W_KEY_SETTINGS, &Hotkeys::settings, L"Open settings"}, {W_KEY_OVERLAY, &Hotkeys::overlay, L"Filter Overlay"},
    {W_KEY_TOGGLE, &Hotkeys::toggle, L"Filter on/off"}, {W_KEY_COMPARE, &Hotkeys::compare, L"Hold to compare"},
    {W_KEY_RELOAD, &Hotkeys::reload, L"Reload settings"}, {W_KEY_PROFILE, &Hotkeys::nextProfile, L"Next profile"},
    {W_KEY_PRESET_PREV, &Hotkeys::presetPrev, L"Previous preset"}, {W_KEY_PRESET_NEXT, &Hotkeys::presetNext, L"Next preset"},
    {W_KEY_MASK, &Hotkeys::mask, L"Next mask"}, {W_KEY_MORE_LINES, &Hotkeys::moreLines, L"More lines"},
    {W_KEY_FEWER_LINES, &Hotkeys::fewerLines, L"Fewer lines"}};
unsigned* HotkeyFor(int id) {
    for (const Shortcut& s : kShortcuts)
        if (s.id == id) return &(g_hotkeys.*s.key);
    return nullptr;
}
const wchar_t* HotkeyLabel(int id) {
    for (const Shortcut& s : kShortcuts)
        if (s.id == id) return s.name;
    return L"";
}

// A key went down while a shortcut box waits. True when the key was used.
bool CaptureKey(UINT vk) {
    if (g_capture == W_NONE) return false;
    if (vk == VK_ESCAPE) {
        g_capture = W_NONE;
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return true;
    }
    if (vk == VK_CONTROL || vk == VK_MENU || vk == VK_SHIFT || vk == VK_LWIN || vk == VK_RWIN || vk == VK_LCONTROL ||
        vk == VK_RCONTROL || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LSHIFT || vk == VK_RSHIFT)
        return true;   // wait for the key that goes with them
    unsigned mods = 0;
    if (GetKeyState(VK_CONTROL) < 0) mods |= kModCtrl;
    if (GetKeyState(VK_MENU) < 0) mods |= kModAlt;
    if (GetKeyState(VK_SHIFT) < 0) mods |= kModShift;
    const bool clear = !mods && (vk == VK_BACK || vk == VK_DELETE);
    const unsigned code = clear ? 0 : vk | (mods << 16);
    g_captureNote.clear();
    for (int other : kHotkeyIds)
        if (code && other != g_capture && *HotkeyFor(other) == code) {
            g_captureNote = std::wstring(L"Already used for ") + HotkeyLabel(other);
            g_capture = W_NONE;
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return true;
        }
    *HotkeyFor(g_capture) = code;
    g_capture = W_NONE;
    SaveHotkeys();
    InvalidateRect(g_hwnd, nullptr, FALSE);
    return true;
}

// A file that comes with Phosphor.
void OpenOwnFile(HWND owner, const wchar_t* name) {
    const std::wstring file = OwnDir() + L"\\" + name;
    if ((INT_PTR)ShellExecuteW(owner, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32)
        ShowMessage(owner, DlgIcon::Warning, L"Couldn't open the file", L"Open it from Phosphor's folder instead.", file);
}
// The code Phosphor includes.
void CreditsDialog() {
    DlgSpec d;
    d.heading = L"Credits";
    d.text = L"MinHook by Tsuda Kageyu\n\nHacker Disassembler Engine by Vyacheslav Patkov";
    d.links = {{1, L"Third-party licenses"}};
    d.buttons = {{IDOK, L"Close", kDlgPrimary}};
    d.cancelId = IDOK;
    d.onLink = [](HWND window, int, DlgSpec&) {
        OpenOwnFile(window, L"THIRD-PARTY-NOTICES.txt");
        return false;
    };
    ShowDialog(g_hwnd, d);
}

void OpenWeb(const std::wstring& url) { ShellExecuteW(g_hwnd, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

void ChangeProfilesFolder();
void CheckForUpdates();
void SetAutoCheck(bool on);
void AddTray();
void RemoveTray();

// A switch of Phosphor itself, kept in phosphor.ini.
void FlipApp(bool& value, const wchar_t* key) {
    value = !value;
    WriteAppValue(L"app", key, value ? L"1" : L"0");
}

// A game's row: index in Rows().
void SelectRow(int index) {
    const auto rows = Rows();
    if (index == 0) Select(L"default", L"");
    else if (index > 0 && index < (int)rows.size()) Select(SectionFor(rows[index].path), rows[index].path);
}

void Activate(int id, int x) {
    const Widget* w = Find(id);
    if (!w || !w->enabled) return;
    HideTip();
    if (!HotkeyFor(id)) g_capture = W_NONE;
    if (w->kind == kTab) return SetTab(id - W_TAB_GAMES);
    if (w->kind == kSegmented) return SetSegment(id, SegmentAt(*w, x));
    if (w->kind == kDropdown) return id == W_SORT ? OpenSort() : OpenDropdown(id);
    if (HotkeyFor(id)) {
        g_capture = g_capture == id ? W_NONE : id;
        g_captureNote.clear();
        return;
    }
    if (id >= W_PRESET) {
        if (id - W_PRESET < (int)Presets().size()) UsePreset(Presets()[id - W_PRESET].p);
        return;
    }
    if (id >= W_PRESET_GROUP && id != W_SUGGESTED) {
        const auto groups = PresetGroups();
        if (id - W_PRESET_GROUP >= (int)groups.size()) return;
        g_openGroup = w->on ? std::wstring() : groups[id - W_PRESET_GROUP].name;
        g_showPreset = !w->on;
        return;
    }
    if (id >= W_MODEL && id < W_MODEL + kModelCount) return PickModel(id - W_MODEL);
    if (id >= W_VID_SUGGEST && id < W_MODEL) {
        if (id - W_VID_SUGGEST >= (int)g_suggest.size()) return;
        const Suggestion g = g_suggest[id - W_VID_SUGGEST];
        return g.screen ? AddScreenApp(g.path, g.name) : AddPlayer(g.path, g.name);
    }
    if (id >= W_VID_ROW && id < W_VID_SUGGEST) {
        const auto rows = PlayerRows();
        if (id - W_VID_ROW < (int)rows.size()) g_videoSel = rows[id - W_VID_ROW].path;
        return;
    }
    if (id >= W_ROW_ON && id < W_ROW_PROFILE) {
        if (const std::wstring section = RowSection(id - W_ROW_ON); !section.empty()) TurnFilter(section, !FilterOnFor(section));
        return;
    }
    if (id >= W_ROW && id < W_ROW_ON) return SelectRow(id - W_ROW);

    auto flip = [](bool Settings::*field) {
        g_edit.*field = !(g_edit.*field);
        ChangedEdit();
    };
    switch (id) {
    case W_NOW: return Select(SectionForProc(g_current), g_current.path);
    case W_NOW_ON: return ToggleCurrent();
    case W_IGNORE: return ToggleIgnore();
    case W_REPORT: return SaveReport();
    case W_LEARN_START: return OpenWeb(std::wstring(kGuideUrl) + L"#if-the-filter-doesnt-start");
    case W_LEARN_HDR: return OpenWeb(std::wstring(kGuideUrl) + L"#hdr");
    case W_LEARN_DITHER: return OpenWeb(std::wstring(kGuideUrl) + L"#dither-blending");
    case W_TRY: return TrySuggestion();
    case W_NOT_NOW: return DismissSuggestion();
    case W_SUGGESTED:
        if (g_offer.preset >= 0) UsePreset(Presets()[g_offer.preset].p);
        return;
    case W_ADD: return AddGameDialog();
    case W_REMOVE: return RemoveGame();
    case W_OPEN_CRT: return SetTab(kTabFilter);
    case W_IGNORED: return IgnoredAppsDialog();
    case W_UPDATE: return CheckForUpdates();

    case W_VID_PLAYERS:
        FlipApp(g_playersOn, L"video_players");
        return ApplyPlayers();
    case W_VID_SCREEN:
        FlipApp(g_screenOn, L"exp.screen_filter");
        return ApplyPlayers();
    case W_VID_ADD: return AddPlayerDialog();
    case W_VID_REMOVE: return RemovePlayer();
    case W_VID_LOOK:
        Select(L"video", L"");
        return SetTab(kTabFilter);
    case W_VID_MPV: return ExportForMpv();

    case W_FILTER: return TurnFilter(g_section, !FilterOnFor(g_section));
    case W_OVERLAY: return OpenFilterOverlay();
    case W_BROWSE: return BrowsePresetsWindow();
    case W_FIND: return FindLines();
    case W_HDR:
        flip(&Settings::hdrOutput);
        if (kExperimentalBuild) SyncScreenFilter();   // the screen copy starts or stops
        return;
    case W_MODEL_SHAPE:
        // On: the selected model's curve, misconvergence and bezel come in now. Off: they go (flat, no bezel).
        // A model's values changed by hand (Manual) still bring the tube of the model they came from (0.31).
        g_edit.modelShape = !g_edit.modelShape;
        ApplyModelShape(g_edit, g_edit.modelShape ? ShapeModel(g_edit) : kModelCustom);
        return ChangedEdit();
    case W_EVEN: return flip(&Settings::evenLines);
    case W_TATE: return flip(&Settings::verticalGame);
    case W_DITHER: return flip(&Settings::ditherBlend);   // about the game, like Real composite: the model stays
    case W_MASK_SOFT:
        g_edit.model = kModelCustom;   // a look value: the CRT models leave it off
        return flip(&Settings::maskSoft);
    case W_PAGE_RESET: return ResetPage();
    case W_RESET: return ResetSettings();
    case W_UNDO: return UndoLook();
    case W_SAVE: return SaveLookNow();

    case W_KEY_RESET:
        g_hotkeys = Hotkeys{};
        g_captureNote.clear();
        return SaveHotkeys();

    case W_OPT_CLOSE:
        FlipApp(g_closeToTray, L"close_to_tray");
        return g_closeToTray ? AddTray() : RemoveTray();
    case W_OPT_OLED:
        FlipApp(g_oledCare, L"oled_care");
        return PushLive();
    case W_OPT_VIDEOS:
        FlipApp(g_videosOn, L"videos");
        if (!g_videosOn && IsVideoSection()) Select(L"default", L"");
        return ApplyPlayers();
    case W_OPT_AUTOSAVE: return FlipApp(g_autosave, L"autosave");
    case W_OPT_OLDGAMES:
        FlipApp(g_oldGames, L"exp.old_games");
        return SyncScreenFilter();
    case W_OPT_STARTUP: return SetStartWithWindows(!StartsWithWindows());
    case W_OPT_TRAYSTART: return FlipApp(g_trayStart, L"start_in_tray");
    case W_WIN_RESET: return SetTextSize(g_textSize);   // the default size for the text size
    case W_UPD_AUTO: return SetAutoCheck(!AutoCheckEnabled());
    case W_PROF_OPEN:
        SHCreateDirectoryExW(nullptr, ProfilesDirW().c_str(), nullptr);
        return OpenWeb(ProfilesDirW());
    case W_PROF_CHANGE: return ChangeProfilesFolder();
    case W_GUIDE: return OpenWeb(kGuideUrl);
    case W_SOURCE: return OpenWeb(kSourceUrl);
    case W_SUPPORT: return OpenWeb(kSupportUrl);
    case W_LICENSE: return OpenOwnFile(g_hwnd, L"LICENSE.txt");
    case W_CREDITS: return CreditsDialog();
    case W_UNINSTALL: return UninstallFromApp();
    default: return;
    }
}

void ChangeProfilesFolder() {
    const std::wstring old = ProfilesDirW();
    const std::wstring dir = ChooseFolder(g_hwnd, L"Choose a folder for your game profiles", old);
    if (dir.empty() || _wcsicmp(dir.c_str(), old.c_str()) == 0) return;
    if (g_dirty) CommitEdit();
    if (!CopyProfilesInto(old, dir)) {
        ShowMessage(g_hwnd, DlgIcon::Warning, L"Couldn't move your profiles",
                    L"Phosphor can't copy them to that folder. Nothing was changed.", dir);
        return;
    }
    const std::wstring def = Utf8ToWide(DefaultProfilesDir());
    WriteAppValue(L"paths", L"profiles", _wcsicmp(dir.c_str(), def.c_str()) == 0 ? std::wstring() : dir);
    ForgetInfos();
    g_look = LoadLook(g_section);
    PushLive();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void SetTab(int tab) {
    if (g_dirty) CommitEdit();
    if (tab != g_tab && !g_hidden.path.empty()) {
        g_hidden = ProcInfo{};
        Rescan();   // the next most likely game, if any
    }
    if (tab != g_tab) g_scrollY = 0;
    g_tab = tab;
    if (tab == kTabGames) {
        g_updNotice = false;
        if (IsVideoSection()) Select(L"default", L"");   // no row here shows it
        ShowSelectedRow();
    }
    if (tab == kTabFilter) ShowLookInUse();
    g_capture = W_NONE;
    g_captureNote.clear();
    HideTip();
    g_focus = TabWidget(tab);
    if (tab == kTabVideos) {
        NoteRunningPlayers();
        RefreshSuggestions();
    }
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- updates (the button on the Games tab)

// Release notes as list items: one per line, without a leading "- ". At most six.
std::vector<std::wstring> NoteItems(const std::wstring& notes) {
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start < notes.size()) {
        size_t end = notes.find(L'\n', start);
        std::wstring line = notes.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        start = end == std::wstring::npos ? notes.size() : end + 1;
        while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
        size_t i = 0;
        while (i < line.size() && (line[i] == L' ' || line[i] == L'-' || line[i] == L'*' || line[i] == L'\u2022')) ++i;
        line = line.substr(i);
        if (!line.empty()) out.push_back(line);
    }
    if (out.size() > 6) {
        out.resize(5);
        out.push_back(L"More in the README.");
    }
    if (out.empty()) out.push_back(L"Fixes and improvements.");
    return out;
}

void CheckForUpdates() {
    if (g_updState != kUpdIdle) return;
    g_updState = kUpdChecking;
    g_updText.clear();
    StartUpdateCheck(g_hwnd, kMsgUpdate);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// Check at startup (Options): a switch, on by default. Turning it off keeps the last check's date.
void SetAutoCheck(bool on) {
    if (!SetAutoCheckEnabled(on))
        ShowMessage(g_hwnd, DlgIcon::Warning, L"Couldn't save this", L"Phosphor can't write to its Data folder. Check that it isn't read-only.");
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// The check at start (0.39) found its answer: only a newer version on the person's own channel shows anything, on the
// button and as a dot on its tab. No dialog, no sound, nothing downloaded. Everything else stays silent.
void OnAutoUpdateResult(UpdateResult* r) {
    std::unique_ptr<UpdateResult> owned(r);
    if (g_updState != kUpdIdle || !AutoNoticeWanted(*r)) return;   // the person is already using the button
    g_updNotice = g_tab != 0;
    g_updVersion = r->version;
    g_updSwitch = false;
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// Update channel (Options): Experimental asks first. A new channel is checked at once; installing still asks.
void SetChannel(bool experimental) {
    if (experimental == ExperimentalChannel() || g_updState != kUpdIdle) return;
    if (experimental) {
        DlgSpec d;
        d.icon = DlgIcon::Warning;
        d.heading = L"Use Experimental builds?";
        d.text = L"You get new features early, and they may not work. You can go back to Stable at any time.";
        d.buttons = {{IDOK, L"Use Experimental", kDlgPrimary}, {IDCANCEL, L"Cancel"}};
        d.defaultId = IDCANCEL;
        if (ShowDialog(g_hwnd, d) != IDOK) return;
    }
    if (!SetExperimentalChannel(experimental)) {
        ShowMessage(g_hwnd, DlgIcon::Warning, L"Couldn't save this", L"Phosphor can't write to its Data folder. Check that it isn't read-only.");
        return;
    }
    g_updVersion.clear();   // the other channel's
    g_updNotice = false;
    CheckForUpdates();
}

// A check, download or install that failed.
void UpdateFailed(const std::wstring& message) {
    InvalidateRect(g_hwnd, nullptr, FALSE);
    ShowMessage(g_hwnd, DlgIcon::Warning, L"Couldn't update", message);
}

void OnUpdateResult(UpdateResult* r) {
    std::unique_ptr<UpdateResult> owned(r);
    g_updState = kUpdIdle;
    switch (r->kind) {
    case UpdateResult::kUpToDate:
        g_updVersion.clear();
        g_updText = r->message;
        break;
    case UpdateResult::kError: UpdateFailed(r->message); break;
    case UpdateResult::kNewer: {
        DlgSpec d;
        d.icon = DlgIcon::Info;
        const std::wstring offered = r->version + (r->experimental ? L" Experimental" : L"");
        d.heading = r->channelSwitch ? (r->experimental ? L"Switch to Phosphor " + offered : L"Go back to Stable " + r->version)
                                     : L"Phosphor " + offered + L" is available";
        d.text = L"You have " PHOSPHOR_FULL_VERSION_WSTRING L".";
        if (r->channelSwitch && r->experimental)
            d.text = std::wstring(L"You have ") + PHOSPHOR_VERSION_WSTRING L" (Stable). This installs the Experimental build" +
                     (r->version == PHOSPHOR_VERSION_WSTRING ? L" of the same version" : L"") +
                     L", which adds features that are still being tested.";
        if (r->channelSwitch && !r->experimental) d.text += L" Experimental features are turned off first.";
        if (r->noExperimental) d.text += std::wstring(L" ") + NoExperimentalText();   // 0.32
        d.listTitle = L"What's new";
        d.items = NoteItems(r->notes);
        d.note = L"Phosphor restarts to finish. Settings are kept; restart running games afterward.";
        d.buttons = {{IDOK, r->channelSwitch ? L"Install" : L"Install update", kDlgPrimary}, {IDCANCEL, L"Not now"}};
        d.defaultId = IDOK;
        g_updVersion = r->version;   // stays on the button after "Not now" or a failed download
        g_updSwitch = r->channelSwitch;
        if (ShowDialog(g_hwnd, d) != IDOK) break;
        g_updState = kUpdDownloading;
        StartUpdateDownload(g_hwnd, kMsgUpdate, *r);
        break;
    }
    case UpdateResult::kReady: {
        if (g_dirty) CommitEdit();
        std::wstring error;
        StopScreenFilter();   // its exe is replaced too
        if (InstallUpdate(*r, error)) {
            g_quitting = true;
            PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
            return;
        }
        UpdateFailed(error);
        break;
    }
    }
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- tray

void AddTray() {
    if (g_trayAdded) return;
    NOTIFYICONDATAW n{sizeof(n)};
    n.hWnd = g_hwnd;
    n.uID = 1;
    n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    n.uCallbackMessage = kMsgTray;
    n.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                GetSystemMetrics(SM_CYSMICON), 0);
    wcscpy_s(n.szTip, L"Phosphor " PHOSPHOR_FULL_VERSION_WSTRING);
    g_trayAdded = Shell_NotifyIconW(NIM_ADD, &n) != FALSE;
}

void RemoveTray() {
    if (!g_trayAdded) return;
    NOTIFYICONDATAW n{sizeof(n)};
    n.hWnd = g_hwnd;
    n.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &n);
    g_trayAdded = false;
}

void ShowFromTray() {
    ShowWindow(g_hwnd, IsIconic(g_hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(g_hwnd);
}

// ---------------------------------------------------------------- the "Open settings" shortcut (0.54)

struct {
    HWND game = nullptr;      // the window Phosphor came up over
    int before = SW_SHOW;     // how Phosphor's window was: SW_SHOW, SW_HIDE (in the tray) or SW_MINIMIZE
    bool topmost = false;     // over a game that is topmost itself
    bool keyDown = false;     // the shortcut went down in Phosphor's window
} g_over;

void LeaveGameScreen() {
    g_over.game = nullptr;
    if (!g_over.topmost) return;
    g_over.topmost = false;
    SetWindowPos(g_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// Remembers the window in front and how Phosphor's own was, for BackToGame. False: Phosphor is in front itself.
bool NoteGameInFront() {
    HWND front = GetForegroundWindow();
    if (front == g_hwnd) return false;
    const bool over = g_over.game != nullptr;
    g_over.game = front ? GetAncestor(front, GA_ROOT) : nullptr;
    if (PickerOpen()) g_over.before = over ? g_over.before : SW_SHOW;   // as it was before the panel hid it
    else g_over.before = !IsWindowVisible(g_hwnd) ? SW_HIDE : IsIconic(g_hwnd) ? SW_MINIMIZE : SW_SHOW;
    return true;
}

// The game's shortcut for Filter Overlay: the panel comes up over it, or goes away.
void OverlayOverGame(DWORD pid) {
    if (PickerOpen()) return ClosePicker(false);
    if (!CurrentListed() || pid != g_current.pid || !g_statusValid || !SelectGameInFront()) return;
    if (IsWindowEnabled(g_hwnd) && SelectedIsLive() && NoteGameInFront()) OpenFilterOverlay();
}

// The game's shortcut: Phosphor's window comes up over it, on the CRT filter tab with that game selected.
void OpenOverGame(DWORD pid) {
    if (!NoteGameInFront()) return;
    if (IsWindowEnabled(g_hwnd)) {   // else a dialog is open: it comes up as it is
        if (g_hasCurrent && pid == g_current.pid && g_games.Contains(g_current.path)) {
            Select(SectionForProc(g_current), g_current.path);
            SetTab(kTabFilter);
        } else if (IsPlayerPid(pid) || (g_videosOn && !(g_hasCurrent && pid == g_current.pid))) {
            Select(L"video", L"");
            SetTab(kTabFilter);
        }
    }
    g_over.topmost = g_over.game && (GetWindowLongPtrW(g_over.game, GWL_EXSTYLE) & WS_EX_TOPMOST);
    ShowWindow(g_hwnd, IsIconic(g_hwnd) ? SW_RESTORE : SW_SHOW);
    if (g_over.topmost) SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    HWND window = GetLastActivePopup(g_hwnd);
    BringToFront(window);
}

// The same shortcut in Phosphor's window, or the end of the Filter Overlay: back to the game, and Phosphor's window as it was.
bool BackToGame() {
    HWND game = IsWindow(g_over.game) ? g_over.game : g_hasCurrent ? MainWindowOf(g_current.pid) : nullptr;
    if (!game) return false;
    if (g_dirty) CommitEdit();
    HideTip();
    const int before = g_over.game ? g_over.before : SW_SHOW;
    LeaveGameScreen();
    if (IsIconic(game)) ShowWindowAsync(game, SW_RESTORE);
    SetForegroundWindow(game);
    if (before != SW_SHOW) ShowWindow(g_hwnd, before == SW_MINIMIZE ? SW_SHOWMINNOACTIVE : before);
    else if (!IsWindowVisible(g_hwnd))   // The Filter Overlay hid it. Right behind a topmost game it would become topmost too
        SetWindowPos(g_hwnd, GetWindowLongPtrW(game, GWL_EXSTYLE) & WS_EX_TOPMOST ? HWND_NOTOPMOST : game, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return true;
}

// Back when the key comes up: a game that sees it still down would open Phosphor again. Repeats don't count: they are
// the press that opened this window.
bool SettingsKeyDown(UINT vk, LPARAM lp) {
    unsigned mods = 0;
    if (GetKeyState(VK_CONTROL) < 0) mods |= kModCtrl;
    if (GetKeyState(VK_MENU) < 0) mods |= kModAlt;
    if (GetKeyState(VK_SHIFT) < 0) mods |= kModShift;
    if (!g_hotkeys.settings || (vk | mods << 16) != g_hotkeys.settings) return false;
    if (!(lp & (1 << 30))) g_over.keyDown = true;
    return true;
}
bool SettingsKeyUp(UINT vk) {
    if (!g_over.keyDown || vk != (g_hotkeys.settings & 0xFFFF)) return false;
    g_over.keyDown = false;
    BackToGame();
    return true;
}

void TrayMenu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Open Phosphor");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 2, L"Quit Phosphor");
    SetMenuDefaultItem(m, 1, FALSE);
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);   // so the menu closes when clicking elsewhere
    const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, g_hwnd, nullptr);
    DestroyMenu(m);
    if (cmd == 1) ShowFromTray();
    else if (cmd == 2) {
        g_quitting = true;
        PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    }
}

// ---------------------------------------------------------------- tooltips

bool Cut(const std::wstring& text, float width, HFONT font = nullptr) { return WidthOf(text, font) > width; }
std::wstring Sentence(std::wstring s) { return s.empty() || s.back() == L'.' ? s : s + L"."; }

// What a profile button does.
std::wstring ProfileTip(const std::wstring& section, int choice, bool all) {
    const GameInfo& info = InfoOf(section);
    const auto choices = ProfileChoices(info.has, info.active, all);
    if (choice < 0 || choice >= (int)choices.size()) return {};
    const int n = choices[choice];
    if (!n) return L"Uses the default settings. Saved profiles are kept.";
    if (!info.has[n]) return L"Starts profile " + std::to_wstring(n) + L" from the look you see.";
    std::wstring look = info.look[n];
    if (const size_t dot = look.find(L" \u00b7 "); dot != std::wstring::npos) look.replace(dot, 3, L", ");
    return L"Profile " + std::to_wstring(n) + L": " + look + L".";
}

// One or two short sentences; what needs more goes in docs/GUIDE.md. segment: the choice of a segmented control.
std::wstring TipText(int id, int segment) {
    if (id >= W_PRESET) return id - W_PRESET < (int)Presets().size() ? Sentence(Utf8ToWide(Presets()[id - W_PRESET].p.description)) : std::wstring();
    if (id == W_SUGGESTED) return g_offer.preset >= 0 ? TipText(W_PRESET + g_offer.preset, 0) : std::wstring();
    if (id >= W_PRESET_GROUP) return {};
    if (id >= W_MODEL) return id - W_MODEL < kModelCount ? Sentence(ModelDescription(id - W_MODEL)) : std::wstring();
    if (id >= W_VID_ROW) return {};
    if (id >= W_ROW_PROFILE) return ProfileTip(RowSection(id - W_ROW_PROFILE), segment, false);
    if (id >= W_ROW_ON) return TipText(W_FILTER, 0);
    if (id == W_ROW) return L"Used by games set to Default.";
    if (id > W_ROW) {   // only what the row cuts off
        const auto rows = Rows();
        if (id - W_ROW >= (int)rows.size()) return {};
        const GameRow& r = rows[id - W_ROW];
        if (Cut(r.name, kNameW - 12)) return Sentence(r.name);
        const std::wstring section = SectionFor(r.path);
        const GameInfo& info = InfoOf(section);
        return Cut(info.look[info.active], kNameW - 16) ? Sentence(info.look[info.active]) : std::wstring();
    }
    switch (id) {
    case W_NOW: return Cut(g_card.name, 360, g_fontSection) ? Sentence(g_card.name) : std::wstring();
    case W_NOW_ON:
        if (!CurrentListed()) return L"Adds the game and turns the filter on.";
        [[fallthrough]];
    case W_FILTER:
        return L"Turns the filter on or off." + (g_hotkeys.toggle ? L" In the game: " + Utf8ToWide(HotkeyName(g_hotkeys.toggle)) + L"." : std::wstring());
    case W_NOW_PROFILE: return g_hasCurrent ? ProfileTip(SectionForProc(g_current), segment, false) : std::wstring();
    case W_PROFILE: return ProfileTip(g_section, segment, true);
    case W_NOW_STATUS: return g_card.tip;
    case W_IGNORE: return L"Phosphor stops showing this app and never filters it.";
    case W_REPORT:
        return g_tab == kTabOptions ? L"Game not filtered? Saves a text file and opens its folder. Sends nothing."
                                    : L"Saves a text file for help and opens its folder. Sends nothing.";
    case W_TRY: return L"Switches this game to the preset. Save to keep it.";
    case W_NOT_NOW: return L"Phosphor won't suggest it for " + g_offer.console + L" again.";
    case W_SORT: return L"Sorts and filters the list.";
    case W_ADD: return L"For a game that isn't running: pick its .exe file.";
    case W_OPEN_CRT: return L"Opens the selected game's look. Or double-click the game.";
    case W_UPDATE: return L"New versions bring new presets too.";

    case W_VID_PLAYERS: return L"Copy-protected videos aren't filtered.";
    case W_VID_SCREEN: return L"Full screen only. Filters a copy of the screen, so nothing is loaded into the app.";
    case W_VID_LOOK: return L"One look for all players, separate from games.";
    case W_VID_MPV: return L"A shader for mpv without Phosphor. Export again after changes.";

    case W_OVERLAY: return L"Opens a small panel over the game to try presets and CRT models.";
    case W_BROWSE: return L"All presets with pictures. Add, import or share your own there.";
    case W_SAMPLE: return L"Sample: actual size left, 4x right.";
    case W_HDR: return L"Brighter picture under the mask. Turns Windows HDR on with the game and off after it.";
    case W_MODEL_SHAPE: return L"Uses the model's curve and bezel.";
    case W_PAGE_RESET: return L"Only this page's settings.";
    case W_UNDO: return L"Back to what you last saved.";
    case W_LINES: return IsVideoSection() ? L"480p for most videos, 288p or 576p for European TV." : L"The console's line count. 3D: upscale in the emulator.";
    case W_FIND: return L"Detects the game's resolution.";
    case W_CONTENT: return L"3D smooths edges; Pixel art stays crisp.";
    case W_SHAPE: return L"Auto skips black bars. 4:3 fixes stretched games.";
    case W_EVEN: return L"Equal scanlines; the picture may shrink slightly.";
    case W_SCAN: return L"Darkness between lines.";
    case W_HDR_MODE: return L"Automatic suits most games. The Games tab says when to pick another.";
    case W_MASK: return L"The tube's color pattern. Grille: Trinitron, PVM. Slot: arcade. Dot: home TVs.";
    case W_MASKSIZE: return L"Pixels per color group. Models and presets pick it for you.";
    case W_MASKSTR: return L"Higher: more CRT, darker.";
    case W_HIGHLIGHT: return L"Higher keeps the pattern visible in whites.";
    case W_MASK_SOFT: return L"Keeps stripes visible in brights. Grille only.";
    case W_TATE: return L"Vertical scanlines, for vertical arcade games.";
    case W_CABLE: return L"RGB is sharpest; Composite and RF softest.";
    case W_RING: return L"Halos along sharp edges.";
    case W_BLUR: return L"Analog-style horizontal blur.";
    case W_GLOW: return L"Glow around bright areas.";
    case W_DITHER: return L"Makes dithering look see-through. Set the exact Resolution first.";
    case W_COMPOSITE: return L"Composite-cable rainbows and blending. Pick the console.";
    case W_GAMMA: return L"Higher: deeper shadows. 2.20: unchanged. CRTs: about 2.4.";
    case W_TEMP: return L"6500 K: standard. 9300 K: bluer, Japanese TVs.";
    case W_PHOS: return L"Regional TV colors. Japanese also sets 9300 K.";
    case W_BRIGHT: return L"Offsets darkening from scanlines and mask.";
    case W_HDR_WHITE: return L"HDR games: match the game's paper white.";
    case W_CURVE: return L"0% is flat.";
    case W_CURVETYPE: return L"Round: most TVs. Flat top: Trinitron, PVM, BVM.";
    case W_CONVERGE: return L"Color fringing toward the corners.";
    case W_FOCUS: return L"Softer corners.";
    case W_BLACK: return L"Lifts black for very dark games.";
    case W_LEVELS: return L"Limited only if blacks look gray.";
    case W_BEZEL: return L"A reflective frame around the picture.";
    case W_BEZEL_COLOR: return L"Black: pixels off on OLED. Dark gray: faint light.";
    case W_BEZEL_EXT: return L"Full: bezel if there's room. Fit bezel: smaller picture. Fill bars: bezel over the side bars.";
    case W_BEZEL_GLOW: return L"Picture glow on the inner border.";

    case W_OPT_CLOSE: return L"Off: closing quits, and running games lose the filter.";
    case W_OPT_OLED: return L"Shifts pixels against OLED burn-in. Some screens already do.";
    case W_OPT_VIDEOS: return L"Filter video players, browsers and apps too.";
    case W_OPT_AUTOSAVE: return L"Changes to saved profiles and the default settings save by themselves.";
    case W_OPT_OLDGAMES: return L"Experimental. Full screen only. Games with anti-cheat are left alone.";
    case W_OPT_STARTUP: return L"Turn off before deleting Phosphor's folder.";
    case W_OPT_TEXTSIZE: return L"Also changes the window's opening size.";
    case W_UPD_CHANNEL: return L"Experimental: early features that may break.";
    case W_UPD_AUTO: return L"Checks GitHub daily for updates. GitHub sees your IP address. Installs nothing.";
    case W_PROF_OPEN: return Sentence(g_screenshotDemo ? std::wstring(L"C:\\Games\\Phosphor\\Profiles") : ProfilesDirW());
    case W_PROF_CHANGE: return L"Copies the profiles to a folder you pick.";
    case W_ABOUT: return IsPortable() ? L"Portable: everything stays in Phosphor's folder." : L"";
    default: return HotkeyFor(id) ? L"Click, then press new keys." : std::wstring();
    }
}

// What a point is about: a control, or the name or area that belongs to it. A segmented control has a tooltip for each
// choice, or one for all.
void TrackTip(int x, int y) {
    if (g_pressed != W_NONE || g_dragSlider != W_NONE || g_dragList >= 0) return g_tip.Hide(g_hwnd);
    int id = HitTest(x, y);
    RECT at{};
    int segment = 0;
    std::wstring text;
    if (const Widget* w = Find(id)) {
        at = w->rc;
        const bool profiles = id == W_PROFILE || id == W_NOW_PROFILE || (id >= W_ROW_PROFILE && id < W_VID_ROW);
        if (profiles) at = SegmentRect(*w, segment = SegmentAt(*w, x));
        text = TipText(id, segment);
    }
    for (const auto& l : g_labels) {
        if (!text.empty()) break;
        if (!Shown(l.rc, l.layer, l.list, x, y)) continue;
        id = l.id;
        at = l.rc;
        if (const Widget* w = Find(l.id)) UnionRect(&at, &at, &w->rc);
        text = TipText(l.id, 0);
    }
    at.top = ClientY(at.top);
    at.bottom = ClientY(at.bottom);
    g_tip.Move(g_hwnd, text.empty() ? -1 : id * 8 + segment, at, text);
}

// A name that flips its switch or check box when clicked.
int LabelSwitch(int x, int y) {
    for (const auto& l : g_labels)
        if (Shown(l.rc, l.layer, l.list, x, y))
            if (const Widget* w = Find(l.id))
                if ((w->kind == kSwitch || w->kind == kCheck) && w->enabled) return l.id;
    return W_NONE;
}

// After a click or key: the tooltip goes, and comes back only for something else.
void HideTip() {
    const int about = g_tip.target;
    g_tip.Hide(g_hwnd);
    g_tip.target = about;
}

// ---------------------------------------------------------------- zoom (the window's size)

// The window frame's size around the client area, in pixels.
SIZE FrameExtra() {
    RECT frame{0, 0, 100, 100};
    AdjustWindowRectExForDpi(&frame, (DWORD)GetWindowLongW(g_hwnd, GWL_STYLE), FALSE, 0, g_dpi);
    return SIZE{frame.right - frame.left - 100, frame.bottom - frame.top - 100};
}

RECT WorkArea() {
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcWork;
}

// Largest zoom whose width fits the work area. A page taller than the screen scrolls instead, so large
// text works on any screen (a 4K screen at 300% is 1280 x 720 DIPs).
float FitZoom() {
    const RECT wa = WorkArea();
    const float zw = ((wa.right - wa.left) - FrameExtra().cx) / (kWidth * DpiScale());
    return std::max(kMinZoom, zw);
}

// Tallest client area the work area leaves, in pixels.
int MaxClientH() {
    const RECT wa = WorkArea();
    return std::max(Px(120), (int)(wa.bottom - wa.top - FrameExtra().cy));
}

int ClientH() {
    RECT c{};
    GetClientRect(g_hwnd, &c);
    return c.bottom;
}

int MaxScroll() { return std::max(0, Px(ContentHeight()) - ClientH()); }

void ClampScroll() { g_scrollY = std::clamp(g_scrollY, 0, MaxScroll()); }

// The scroll thumb at the right edge when the page is taller than the window (client pixels).
bool ScrollThumb(RECT* track, RECT* thumb) {
    const int view = ClientH(), content = Px(ContentHeight());
    if (content <= view || view <= 0) return false;
    RECT c{};
    GetClientRect(g_hwnd, &c);
    *track = RECT{c.right - Px(10), Px(kNavH) + Px(4), c.right - Px(2), c.bottom - Px(kGrip) - Px(2)};
    const int trackH = track->bottom - track->top;
    const int thumbH = std::max(Px(24), trackH * view / content);
    const int top = track->top + (trackH - thumbH) * g_scrollY / std::max(1, content - view);
    *thumb = RECT{track->right - Px(6), top, track->right - Px(2), top + thumbH};   // 4 DIP wide
    return true;
}

void ScrollTo(int y) {
    const int before = g_scrollY;
    g_scrollY = y;
    ClampScroll();
    if (g_scrollY != before) InvalidateRect(g_hwnd, nullptr, FALSE);
}

// Keyboard focus moved: bring the focused control into view.
void ScrollFocusIntoView() {
    const Widget* w = Find(g_focus);
    if (!w || MaxScroll() == 0) return;
    const int view = ClientH() - (g_foot.bottom - g_foot.top), margin = Px(8);
    if (w->kind == kTab || w->layer == 2) return;   // always in view
    if (w->rc.top - margin < g_scrollY + Px(kNavH)) ScrollTo(w->rc.top - margin - Px(kNavH));
    else if (w->rc.bottom + margin > g_scrollY + view) ScrollTo(w->rc.bottom + margin - view);
}

void ApplyZoom(float zoom) {
    g_zoom = std::clamp(zoom, kMinZoom, 4.f);
    g_scale = DpiScale() * g_zoom;
    MakeFonts();
}

// ---- lists inside a page

// The list under a point moves by so much. False: there is none, or it is at its end.
bool ScrollListAt(int x, int y, float by) {
    for (ListArea& l : g_lists) {
        if (!l.shown || !Inside(l.view, x, y) || Inside(g_foot, x, y)) continue;
        const float pos = std::clamp(l.pos + by, 0.f, std::max(0.f, l.content - l.height));
        if (pos == l.pos) return false;
        l.pos = pos;
        return true;
    }
    return false;
}

float g_dragListFrom = 0;   // how far into the thumb it was taken, in pixels
void DragList(int y) {
    ListArea& l = g_lists[g_dragList];
    RECT thumb;
    if (!ListThumb(g_dragList, &thumb)) return;
    const float track = (l.view.bottom - l.view.top) - 8 * g_scale - (thumb.bottom - thumb.top);
    l.pos = std::clamp((y - g_dragListFrom - l.view.top - 4 * g_scale) / std::max(1.f, track), 0.f, 1.f) * (l.content - l.height);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}
bool PressListThumb(int x, int y) {
    for (int i = 0; i < kLists; ++i) {
        RECT thumb;
        if (!ListThumb(i, &thumb) || Inside(g_foot, x, y)) continue;
        InflateRect(&thumb, Px(4), 0);   // easier to hit than it looks
        if (!Inside(thumb, x, y)) continue;
        g_dragList = i;
        g_dragListFrom = (float)(y - thumb.top);
        SetCapture(g_hwnd);
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return true;
    }
    return false;
}

// Brings a control of a list into view.
void ShowInList(const Widget& w) {
    if (w.list < 0) return;
    ListArea& l = g_lists[w.list];
    const float top = (w.rc.top - l.view.top) / g_scale, bottom = (w.rc.bottom - l.view.top) / g_scale;
    const float over = w.list == kPresetsList && w.kind == kItem ? kItemH : 0;   // under the open group's heading
    if (top < over) l.pos += top - over;
    else if (bottom > l.height) l.pos += bottom - l.height;
}

// ---- the keyboard

// The Tab key's stops. Rows and items are one stop together (the focused one, else the selected one, else the first), and
// arrows move inside them. A row's switch and profiles come after it, for the selected row alone.
std::vector<int> FocusOrder() {
    auto entry = [](const Widget& w) { return w.kind == kRow || w.kind == kItem || w.kind == kGroup; };
    const Widget *focused = nullptr, *selected = nullptr, *first = nullptr;
    for (const auto& w : g_widgets) {
        if (!entry(w) || w.id == W_NOW) continue;
        if (!first) first = &w;
        if (w.id == g_focus) focused = &w;
        if (w.on && w.kind != kGroup) selected = &w;
    }
    const Widget* stop = focused ? focused : selected ? selected : first;
    std::vector<int> out;
    for (const auto& w : g_widgets) {
        if (!w.enabled) continue;
        if (w.id >= W_ROW_ON && w.id < W_VID_ROW) {
            const int row = w.id < W_ROW_PROFILE ? w.id - W_ROW_ON : w.id - W_ROW_PROFILE;
            if (stop && stop->id == W_ROW + row) out.push_back(w.id);
        } else if (!entry(w) || w.id == W_NOW || &w == stop) out.push_back(w.id);
    }
    return out;
}

void MoveFocus(int dir) {
    const auto order = FocusOrder();
    if (order.empty()) return;
    if (!g_keyboardFocus && Find(g_focus)) {   // first Tab: show where focus already is
        g_keyboardFocus = true;
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    }
    const auto it = std::find(order.begin(), order.end(), g_focus);
    int i = it == order.end() ? (dir > 0 ? -1 : 0) : (int)(it - order.begin());
    i = (i + dir + (int)order.size()) % (int)order.size();
    g_focus = order[i];
    if (const Widget* w = Find(g_focus)) ShowInList(*w);
    g_keyboardFocus = true;
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// The down arrow goes to the next one of these; for other controls it lowers the value.
bool DownIsNext() {
    const Widget* w = Find(g_focus);
    return w && (w->kind == kRow || w->kind == kItem || w->kind == kGroup || w->kind == kDropdown);
}

void KeyAdjust(int dir) {
    const Widget* w = Find(g_focus);
    if (!w || !w->enabled) return;
    const int id = w->id;
    if (w->kind == kSlider) StepSlider(id, dir);
    else if (w->kind == kSegmented) {
        const int n = (int)w->labels.size(), next = w->selected < 0 ? (dir > 0 ? 0 : n - 1) : std::clamp(w->selected + dir, 0, n - 1);
        if (next != w->selected && w->labels[next] != L"Add") SetSegment(id, next);   // adding a profile takes Enter or a click
    } else if (id == W_GAME_PICK) {
        const auto rows = AllRows();
        const int next = std::clamp(std::max(0, SelectedRow(rows)) + dir, 0, (int)rows.size() - 1);
        if (next == 0) Select(L"default", L"");
        else Select(SectionFor(rows[next].path), rows[next].path);
    } else if (w->kind == kDropdown && id != W_SORT) StepValue(id, dir);
    else if (w->kind == kRow || w->kind == kItem || w->kind == kGroup) {
        // The next row or item. A game or CRT model is picked at once; a preset waits for Enter.
        const Widget* next = nullptr;
        bool seen = false;
        for (const auto& o : g_widgets) {
            if (o.kind != kRow && o.kind != kItem && o.kind != kGroup) continue;
            if (o.id == id) {
                seen = true;
                if (dir < 0) break;
            } else if (dir < 0 || seen) {
                next = &o;
                if (dir > 0) break;
            }
        }
        if (!next || !seen) return;
        g_focus = next->id;
        const Widget target = *next;
        ShowInList(target);
        if (target.kind == kRow || (target.id >= W_MODEL && target.id < W_PRESET_GROUP)) Activate(target.id, 0);
        InvalidateRect(g_hwnd, nullptr, FALSE);
    }
}

// ---------------------------------------------------------------- window

// Client size for the current zoom: the whole page, or as tall as the screen allows (then the page scrolls).
// suggested: the position to keep (DPI change, text size change); nullptr centers the window.
void SizeWindow(HWND hwnd, const RECT* suggested) {
    RECT r{0, 0, Px(kWidth), std::min(Px(ContentHeight()), MaxClientH())};
    const DWORD style = (DWORD)GetWindowLongW(hwnd, GWL_STYLE);
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, g_dpi);
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (suggested) {
        const RECT wa = WorkArea();
        const int x = std::clamp((int)suggested->left, (int)wa.left, std::max((int)wa.left, (int)wa.right - w));
        const int y = std::clamp((int)suggested->top, (int)wa.top, std::max((int)wa.top, (int)wa.bottom - h));
        SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        ClampScroll();
        return;
    }
    // Center on the monitor the window is on, inside its work area.
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& wa = mi.rcWork;
    int x = wa.left + std::max(0L, ((wa.right - wa.left) - w) / 2);
    int y = wa.top + std::max(0L, ((wa.bottom - wa.top) - h) / 2);
    SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    ClampScroll();
}

// The zoom Phosphor opens at: the text size, made smaller only if the screen is too narrow for it.
float OpeningZoom() { return std::min(g_textSize / 100.f, FitZoom()); }

// Options > Text size: the new size applies at once, and the window keeps its top-left corner.
void SetTextSize(int percent) {
    g_textSize = percent;
    WriteAppValue(L"app", L"text_size", std::to_wstring(percent));
    ApplyZoom(OpeningZoom());
    RECT r{};
    GetWindowRect(g_hwnd, &r);
    SizeWindow(g_hwnd, &r);
    HideTip();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void UpdateDpi(HWND hwnd) {
    g_dpi = GetDpiForWindow(hwnd);
    if (!g_dpi) g_dpi = 96;
    ApplyZoom(g_zoom);
}

// The page's height changed (a banner came or went), or the window was activated: fit the window to it again.
void Resize() {
    RECT client;
    GetClientRect(g_hwnd, &client);
    if (g_zoom > FitZoom()) ApplyZoom(FitZoom());
    if (client.bottom != std::min(Px(ContentHeight()), MaxClientH()) || client.right != Px(kWidth)) {
        RECT r{};
        GetWindowRect(g_hwnd, &r);
        SizeWindow(g_hwnd, &r);
    }
}

// Dragging an edge or the grip: the window keeps the UI's shape, and the UI scales to fill it.
void OnSizing(WPARAM edge, RECT* r) {
    RECT frame{0, 0, 100, 100};
    AdjustWindowRectExForDpi(&frame, (DWORD)GetWindowLongW(g_hwnd, GWL_STYLE), FALSE, 0, g_dpi);
    const int extraW = frame.right - frame.left - 100, extraH = frame.bottom - frame.top - 100;
    const float base = DpiScale();
    const float zw = (r->right - r->left - extraW) / (kWidth * base);
    const float zh = (r->bottom - r->top - extraH) / (ContentHeight() * base);
    const bool vertical = edge == WMSZ_TOP || edge == WMSZ_BOTTOM;
    const bool scrolling = Px(ContentHeight()) > MaxClientH();   // already as tall as the screen: the height says nothing
    float z = vertical ? (scrolling ? g_zoom : zh) : (edge == WMSZ_LEFT || edge == WMSZ_RIGHT || scrolling) ? zw : std::max(zw, zh);
    z = std::clamp(z, kMinZoom, FitZoom());
    const int w = (int)std::lround(kWidth * base * z) + extraW;
    const int h = std::min((int)std::lround(ContentHeight() * base * z), MaxClientH()) + extraH;
    if (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT) r->left = r->right - w;
    else r->right = r->left + w;
    if (edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT) r->top = r->bottom - h;
    else r->bottom = r->top + h;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_hwnd = hwnd;
        ApplyTheme(hwnd);
        UpdateDpi(hwnd);
        DragAcceptFiles(hwnd, TRUE);   // 0.20: drop .phosphor preset files to import them
        return 0;
    }
    case WM_DROPFILES:
        DropFiles((HDROP)wp);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_SETTINGCHANGE:
        if (g_theme == kThemeSystem && lp && std::wcscmp((const wchar_t*)lp, L"ImmersiveColorSet") == 0) ApplyTheme(hwnd);
        break;
    case WM_DPICHANGED: {
        g_dpi = HIWORD(wp);
        ApplyZoom(g_zoom);
        SizeWindow(hwnd, reinterpret_cast<RECT*>(lp));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZING:
        OnSizing(wp, reinterpret_cast<RECT*>(lp));
        return TRUE;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) FreeSamples();   // drawn again when Phosphor is shown
        if (wp != SIZE_MINIMIZED && LOWORD(lp) > 0) {
            const float z = LOWORD(lp) / (kWidth * DpiScale());
            if (std::fabs(z - g_zoom) > 0.001f) ApplyZoom(z);
            ClampScroll();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    // The size you drag the window to lasts until Phosphor closes; it always opens at the text size (Options).
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
        RECT r{0, 0, (int)std::lround(kWidth * DpiScale() * kMinZoom),
               std::min((int)std::lround(ContentHeight() * DpiScale() * kMinZoom), MaxClientH())};
        AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongW(hwnd, GWL_STYLE), FALSE, 0, g_dpi);
        mm->ptMinTrackSize = {r.right - r.left, r.bottom - r.top};
        return 0;
    }
    case WM_NCHITTEST: {
        LRESULT hit = DefWindowProcW(hwnd, msg, wp, lp);
        if (hit == HTCLIENT) {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            if (Inside(GripRect(), pt.x, pt.y)) return HTBOTTOMRIGHT;
        }
        return hit;
    }
    case WM_NCMOUSEMOVE:
        { const RECT gr = GripRect(); InvalidateRect(hwnd, &gr, FALSE); }   // the grip lights up under the pointer
        break;
    case WM_TIMER:
        if (wp == kLinesTimer) {
            KillTimer(hwnd, kLinesTimer);
            if (g_dirty) CommitEdit();
            return 0;
        }
        if (wp == kAutoCheckTimer) {
            KillTimer(hwnd, kAutoCheckTimer);
            if (g_updState == kUpdIdle) StartAutoUpdateCheck(hwnd, kMsgAutoUpdate);
        } else if (wp == kHoverTipTimer) {
            g_tip.Show(hwnd, g_scale);
        } else if (wp == kFrontTimer) {
            OnFrontTimer();
        } else if (wp == kFindTimer) {
            NothingFoundYet();
        } else if (wp == kUndrawnTimer) {
            KillTimer(hwnd, kUndrawnTimer);
            ReadStatus();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == kNoPictureTimer) {
            KillTimer(hwnd, kNoPictureTimer);
            ProcInfo fresh;   // the graphics DLLs may have come after the module
            if (g_hasCurrent && !g_statusValid && InspectProcess(g_current.pid, MainWindowOf(g_current.pid), fresh)) g_current = fresh;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT client;
        GetClientRect(hwnd, &client);
        if (!IsRectEmpty(&ps.rcPaint)) Paint(dc, client, ps.rcPaint);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SHOWWINDOW:   // from the tray, by the shortcut or by starting Phosphor again, with the Filter Overlay open
        if (wp) ClosePicker();
        break;
    case WM_ENABLE:   // a dialog opened or closed over this window
        ApplyTheme(hwnd);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE) {
            g_foreign = ForeignLoaderSettings();
            Rescan();
            Resize();
            if (g_find.id) PostMessageW(hwnd, kMsgFound, 0, 0);   // once the window is in front
        } else if (!lp) LeaveGameScreen();   // another program's window comes to the front
        return 0;
    case kMsgFound:
        ReadStatus();
        ShowAnswer();
        if (g_find.id && !g_find.waiting) SetTimer(hwnd, kFindTimer, 4000, nullptr);   // it stops while Phosphor isn't in front
        return 0;
    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lp), y = PageY(GET_Y_LPARAM(lp));
        if (!g_tracking) {
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&t);
            g_tracking = true;
        }
        if (g_dragScroll) {
            RECT track{}, thumb{};
            if (ScrollThumb(&track, &thumb)) {
                const int trackH = track.bottom - track.top, thumbH = thumb.bottom - thumb.top;
                const int top = GET_Y_LPARAM(lp) - g_dragScrollFrom - track.top;
                ScrollTo((int)std::lround((double)top * MaxScroll() / std::max(1, trackH - thumbH)));
            }
            return 0;
        }
        if (g_dragSlider != W_NONE) {
            SetSliderFromX(g_dragSlider, x);
            return 0;
        }
        if (g_dragList >= 0) {
            DragList(y);
            return 0;
        }
        TrackTip(x, y);
        const int hit = HitTest(x, y);
        if (hit != g_hover || (Find(hit) && Find(hit)->kind == kSegmented)) {
            g_hover = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_tracking = false;
        g_tip.Hide(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        if (g_hover != W_NONE) {
            g_hover = W_NONE;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        const int x = GET_X_LPARAM(lp), y = PageY(GET_Y_LPARAM(lp));
        g_keyboardFocus = false;
        HideTip();
        {
            RECT track{}, thumb{};
            if (ScrollThumb(&track, &thumb) && Inside(track, x, GET_Y_LPARAM(lp))) {
                const int cy = GET_Y_LPARAM(lp);
                if (cy < thumb.top) ScrollTo(g_scrollY - ClientH() * 9 / 10);          // page up
                else if (cy >= thumb.bottom) ScrollTo(g_scrollY + ClientH() * 9 / 10);  // page down
                else {
                    g_dragScroll = true;
                    g_dragScrollFrom = cy - thumb.top;
                    SetCapture(hwnd);
                }
                return 0;
            }
        }
        if (PressListThumb(x, y)) return 0;
        int hit = HitTest(x, y);
        if (const Widget* over = Find(hit); !over || over->kind == kRow)   // a name flips its switch, a row under it or not
            if (const int named = LabelSwitch(x, y); named != W_NONE) hit = named;
        const Widget* w = Find(hit);
        if (!w || !w->enabled) return 0;
        if (hit == g_closedList.id && (LONG)((DWORD)GetMessageTime() - g_closedList.at) <= 0) return 0;   // the press that closed its list
        if (msg == WM_LBUTTONDBLCLK && w->kind == kRow && g_tab == kTabGames) {
            Activate(hit, x);
            SetTab(kTabFilter);
            return 0;
        }
        SetCapture(hwnd);
        g_pressed = hit;
        g_focus = hit;
        if (w->kind == kSlider) {
            g_dragSlider = hit;
            SetSliderFromX(hit, x);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        const int x = GET_X_LPARAM(lp), y = PageY(GET_Y_LPARAM(lp));
        if (g_dragScroll) {
            g_dragScroll = false;
            ReleaseCapture();
            return 0;
        }
        if (g_dragList >= 0) {
            g_dragList = -1;
            ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        const int pressed = g_pressed;   // read first: ReleaseCapture sends WM_CAPTURECHANGED, which clears it
        const int dragged = g_dragSlider;
        g_pressed = W_NONE;
        g_dragSlider = W_NONE;
        ReleaseCapture();
        if (dragged == W_OPT_TEXTSIZE) {
            const int stop = g_textPreview;
            g_textPreview = -1;
            if (stop >= 0 && kTextSizes[stop] != g_textSize) SetTextSize(kTextSizes[stop]);
        } else if (dragged != W_NONE) {
            if (g_dirty) CommitEdit();
        } else if (pressed != W_NONE && (HitTest(x, y) == pressed || LabelSwitch(x, y) == pressed)) {
            Activate(pressed, x);
        }
        g_hover = HitTest(x, y);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_CAPTURECHANGED:
        g_dragScroll = false;
        g_dragList = -1;
        if (g_dragSlider != W_NONE) {
            g_dragSlider = W_NONE;
            g_textPreview = -1;
            if (g_dirty) CommitEdit();
        }
        g_pressed = W_NONE;
        return 0;
    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &pt);
        pt.y = PageY(pt.y);
        if (ScrollListAt(pt.x, pt.y, -GET_WHEEL_DELTA_WPARAM(wp) * kRowH / WHEEL_DELTA)) {
            HideTip();
            Layout();
            g_hover = HitTest(pt.x, pt.y);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (MaxScroll() > 0) {
            HideTip();
            ScrollTo(g_scrollY - GET_WHEEL_DELTA_WPARAM(wp) * Px(48) / WHEEL_DELTA);
        }
        return 0;
    }
    case WM_SYSKEYDOWN:
        if (CaptureKey((UINT)wp)) return 0;   // Alt and F10 combinations for a shortcut
        if (SettingsKeyDown((UINT)wp, lp)) return 0;
        break;
    case WM_SYSKEYUP:
    case WM_KEYUP:
        if (SettingsKeyUp((UINT)wp)) return 0;
        break;
    case WM_SYSCHAR:
        if (g_capture != W_NONE) return 0;
        break;
    case WM_KEYDOWN:
        HideTip();
        if (CaptureKey((UINT)wp)) return 0;
        if (SettingsKeyDown((UINT)wp, lp)) return 0;
        if (wp == VK_TAB && GetKeyState(VK_CONTROL) < 0) {   // Ctrl+Tab switches tabs
            const auto tabs = VisibleTabs();
            const int n = (int)tabs.size();
            const int at = (int)(std::find(tabs.begin(), tabs.end(), g_tab) - tabs.begin()) % n;
            SetTab(tabs[(at + (GetKeyState(VK_SHIFT) < 0 ? n - 1 : 1)) % n]);
            return 0;
        }
        switch (wp) {
        case VK_TAB: MoveFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); ScrollFocusIntoView(); return 0;
        case VK_PRIOR: ScrollTo(g_scrollY - ClientH() * 9 / 10); return 0;
        case VK_NEXT: ScrollTo(g_scrollY + ClientH() * 9 / 10); return 0;
        case VK_SPACE:
        case VK_RETURN:
            if (const Widget* w = Find(g_focus)) {
                if (w->kind == kSegmented) SetSegment(w->id, (std::max(0, w->selected) + 1) % (int)w->labels.size());
                else Activate(g_focus, 0);
                g_keyboardFocus = true;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case VK_LEFT:
        case VK_DOWN:
            g_keyboardFocus = true;
            KeyAdjust(wp == VK_DOWN && DownIsNext() ? 1 : -1);
            return 0;
        case VK_RIGHT:
        case VK_UP:
            g_keyboardFocus = true;
            KeyAdjust(wp == VK_UP && DownIsNext() ? -1 : 1);
            return 0;
        case VK_DELETE:
            if (const Widget* w = Find(g_focus))
                if (w->kind == kRow) Activate(g_tab == kTabVideos ? W_VID_REMOVE : W_REMOVE, 0);
            return 0;
        }
        break;
    case kMsgGameEvent:
        OnGameEvent((DWORD)wp, (int)lp);
        return 0;
    case kMsgDxLoaded:
        OnDxLoaded((DWORD)wp, (DWORD)lp);
        return 0;
    case kMsgTray:
        if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK) ShowFromTray();
        else if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) TrayMenu();
        return 0;
    case kMsgQuit:
        g_quitting = true;
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return 0;
    case kMsgAutoUpdate:
        OnAutoUpdateResult(reinterpret_cast<UpdateResult*>(lp));
        return 0;
    case kMsgUpdate:
        OnUpdateResult(reinterpret_cast<UpdateResult*>(lp));
        return 0;
    case kMsgProcessExit:
        if ((DWORD)wp == g_hdrPlayer) PlayerHdrOff();
        if (g_hasCurrent && (DWORD)wp == g_current.pid) {
            ClearCurrent();
            Rescan();
        }
        return 0;
    case WM_CLOSE:
        if (g_dirty && !g_uninstalled) CommitEdit();
        if (g_closeToTray && !g_quitting && !g_uninstalled && !g_screenshotDemo) {   // the screenshot build adds no tray icon
            HideTip();
            AddTray();
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case kMsgColorsDone: {
        std::unique_ptr<std::vector<std::wstring>> done((std::vector<std::wstring>*)lp);
        for (const auto& s : *done) RemoveFromColorNote(s);
        CloseHandle(g_colorThread);
        g_colorThread = nullptr;
        RetryWindowsHdr();
        SyncWindowsHdr();   // a game or player that came or went meanwhile
        return 0;
    }
    case WM_DISPLAYCHANGE:
        RetryWindowsHdr();
        break;
    case WM_ENDSESSION:
        // Windows is signing out or shutting down: the process ends as soon as this returns, so the message loop's
        // clean-up never runs. Unregister here, or Vulkan games would load the filter after the next start.
        if (wp) {
            g_quitting = true;
            SetControlWindow(nullptr);
            if (!g_uninstalled) UnregisterAll();
            // No color refresh: a shutdown could cut it in half, and Windows sets the colors up again at the next sign-in.
            if (g_colorThread) WaitForSingleObject(g_colorThread, 4000);
            RestoreHdrNote(L"", false);
            if (g_dirty && !g_uninstalled) CommitEdit();   // last: a settings copy on a slow drive may not finish in time
        }
        return 0;
    case WM_DESTROY:
        g_quitting = true;   // nothing below starts the screen copy again
        StopScreenFilter();
        RemoveTray();
        SetControlWindow(nullptr);
        if (g_fgHook) UnhookWinEvent(g_fgHook);
        ClearCurrent();
        PostQuitMessage(0);
        return 0;
    }
    if (msg == g_taskbarCreated && g_taskbarCreated) {   // Explorer restarted: the tray icon is gone
        g_trayAdded = false;
        if (g_closeToTray) AddTray();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- screenshot build (README pictures)

#ifndef PHOSPHOR_SCREENSHOTS
#define PHOSPHOR_SCREENSHOTS 0
#endif
#if PHOSPHOR_SCREENSHOTS
// Screenshot build only (./build.sh screenshots; build.sh fails if a packed Phosphor.exe holds "--screenshot-demo"):
// `Phosphor.exe --screenshot-demo games|videos|filter|shortcuts|options` opens the normal window on that tab with made-up
// games and a made-up running game. It touches nothing outside its own folder: no Vulkan loader setting, Apps entry,
// tray icon, foreground hook, process scan, game module or update check.
int ScreenshotDemoTab(int argc, wchar_t** argv) {
    if (argc < 3 || _wcsicmp(argv[1], L"--screenshot-demo") != 0) return -1;
    const wchar_t* names[] = {L"games", L"filter", L"options", L"shortcuts", L"videos"};
    for (int i = 0; i < 5; ++i)
        if (_wcsicmp(argv[2], names[i]) == 0) return i;
    return -1;
}

void ShowScreenshotDemo(int tab) {
    g_screenshotDemo = true;
    struct Sample { const wchar_t* path; const wchar_t* name; int model; int lines; bool on; };
    const Sample games[] = {
        {L"C:\\Games\\Pixel Knight Saga\\PixelKnight.exe", L"Pixel Knight Saga", kModelPvm, 240, true},
        {L"C:\\Games\\Neon Drift\\NeonDrift.exe", L"Neon Drift", kModelArcade, 240, true},
        {L"C:\\Games\\Moonbase Tactics\\Moonbase.exe", L"Moonbase Tactics", kModelPc, 480, true},
        {L"C:\\Games\\Starfall Racer\\StarfallRacer.exe", L"Starfall Racer", kModelTrinitron, 240, false},
        {L"C:\\Games\\Harbor Lights\\HarborLights.exe", L"Harbor Lights", kModelConsumer, 240, true},
    };
    for (const Sample& g : games) {
        g_games.Add(g.path, g.name);
        Settings st;
        ApplyModel(st, g.model);
        st.model = g.model;
        st.sourceLines = g.lines;
        st.enabledAtStart = g.on;
        Profiles p = LoadProfiles(SectionFor(g.path));
        p.live = st;
        p.Save(1);
        SaveProfiles(SectionFor(g.path), p);
    }
    if (tab == kTabVideos) {
        g_videosOn = true;
        g_players.Add(L"C:\\Program Files\\mpv\\mpv.exe", L"mpv");
        g_players.Add(L"C:\\Program Files\\MPC-HC\\mpc-hc64.exe", L"MPC-HC");
    }
    // The first game runs with the filter on, in Direct3D 11.
    g_current = ProcInfo{};
    g_current.pid = 1;
    g_current.path = games[0].path;
    g_current.title = games[0].name;
    g_current.readable = g_current.d3d11 = g_current.dxModule = g_current.fullscreen = true;
    g_hasCurrent = true;
    g_lastStatus = StatusBlock{};
    g_lastStatus.magic = 0x534F4850;
    g_lastStatus.version = 6;
    g_lastStatus.control = kControlVersion;
    g_lastStatus.enabled = g_lastStatus.filterOn = g_lastStatus.output = 1;
    g_lastStatus.mask = 1;
    g_lastStatus.gpuMs = 0.18f;
    g_lastStatus.sourceLines = 240;
    g_lastStatus.frames = 36000;
    g_lastStatus.api = kApiD3D11;
    g_lastStatus.hdr = kHdrOff;
    g_statusValid = true;
    Select(SectionFor(games[0].path), games[0].path);
    g_tab = tab;
    Resize();
}
#else
int ScreenshotDemoTab(int, wchar_t**) { return -1; }
void ShowScreenshotDemo(int) {}
#endif

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show) {
    UseSystemDllsOnly();
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const bool atStartup = argc >= 2 && _wcsicmp(argv[1], L"--startup") == 0;
    if (argc >= 3 && _wcsicmp(argv[1], L"--hdr-guard") == 0) return RunHdrGuard((DWORD)_wtoi(argv[2]));
    if (argc >= 2 && _wcsicmp(argv[1], L"--uninstall") == 0) {   // Windows' Apps list, or by hand
        if (HWND other = FindWindowW(kClass, nullptr)) {   // close a running Phosphor first: it holds its files
            DWORD pid = 0;
            GetWindowThreadProcessId(other, &pid);
            HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
            PostMessageW(other, kMsgQuit, 0, 0);
            if (proc) WaitForSingleObject(proc, 10000), CloseHandle(proc);
        }
        g_theme = std::clamp(_wtoi(ReadAppValue(L"theme", L"0").c_str()), 0, 2);
        ApplyTheme(nullptr);
        RepairFromBackup();   // so that "keep my settings" keeps them after a power cut
        Uninstall(nullptr);
        return 0;
    }
    // Started by the update of an older Phosphor: wait for it to close first (it holds the single-instance lock).
    bool updated = false;
    if (argc >= 3 && _wcsicmp(argv[1], L"/updated") == 0) {
        updated = true;
        if (HANDLE old = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)_wtoi(argv[2]))) {
            WaitForSingleObject(old, 20000);
            CloseHandle(old);
        }
    }
    const int demoTab = ScreenshotDemoTab(argc, argv);   // -1 except in the screenshot build
    const bool demo = demoTab >= 0;
    LocalFree(argv);

    HANDLE single = CreateMutexW(nullptr, FALSE, kSingleInstance);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(kClass, nullptr)) {
            if (!atStartup) {
                ShowWindow(other, IsIconic(other) ? SW_RESTORE : SW_SHOW);
                SetForegroundWindow(other);
            }
        }
        return 0;
    }

    const std::wstring dir = OwnDir();
    g_manifest = dir + L"\\phosphor_layer.json";
    if (GetFileAttributesW(g_manifest.c_str()) == INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW((dir + L"\\phosphor_layer.dll").c_str()) == INVALID_FILE_ATTRIBUTES) {
        ShowMessage(nullptr, DlgIcon::Error, L"Phosphor is missing files",
                    L"Keep all the files from the zip together in one folder.", L"Missing: phosphor_layer.json or phosphor_layer.dll");
        return 1;
    }
    auto present = [&](const wchar_t* name) {
        return GetFileAttributesW((dir + L"\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES;
    };
    if (present(L"phosphor_dx.dll")) g_dxModule = dir + L"\\phosphor_dx.dll";
    if (present(L"phosphor_screen.exe")) g_screenExe = dir + L"\\phosphor_screen.exe";
    if (present(L"phosphor_dx32.dll") && present(L"phosphor_load32.exe")) {
        g_dxModule32 = dir + L"\\phosphor_dx32.dll";
        g_loader32 = dir + L"\\phosphor_load32.exe";
    }
    if (demo) CreateDirectoryW((dir + L"\\Data").c_str(), nullptr);   // portable, no first-run questions
    if (!FirstRunSetup()) return 0;
    CleanUpAfterUpdate();   // files an earlier update left: *.old, Data\update
    RepairFromBackup();
    if (EnsureSettingsFile()) {   // the first start: the looks Phosphor comes with, sized for this screen
        WriteAppValue(L"default", L"mask_size", std::to_wstring(FitToScreen(FactorySettings()).maskSize));
        WriteAppValue(L"video", L"mask_size", std::to_wstring(FitToScreen(VideoFactorySettings()).maskSize));
    }
    MigrateOldSections();
    g_hotkeys = LoadHotkeys();
    g_closeToTray = ReadAppValue(L"close_to_tray", L"1") != L"0";
    g_trayStart = ReadAppValue(L"start_in_tray", L"1") != L"0";
    g_oledCare = ReadAppValue(L"oled_care", L"1") != L"0";
    // 0.31 removed "Filter after Phosphor quits": its value goes, and the Vulkan loader setting is always removed on exit.
    if (!ReadAppValue(L"filter_when_closed", L"").empty()) WriteAppValue(L"app", L"filter_when_closed", L"");
    g_ignored = {SplitNameList(ReadAppValue(L"not_games", L"")), SplitNameList(ReadAppValue(L"not_ignored", L""))};
    g_autosave = ReadAppValue(L"autosave", L"0") == L"1";
    g_sort = std::clamp(_wtoi(ReadAppValue(L"games_sort", L"0").c_str()), 0, 2);
    g_show = std::clamp(_wtoi(ReadAppValue(L"games_show", L"0").c_str()), 0, 2);
    g_suggestOn = ReadAppValue(L"suggest_presets", L"1") != L"0";   // 0.38
    g_suggestOff = ParseSectionList(WideToUtf8(ReadAppValue(L"suggest_off", L"")));
    // Windows HDR that Phosphor turned on before it ended without turning it off again (a crash): off now.
    RestoreWindowsHdr();
    SetIgnoredApps(g_ignored);
    g_videosOn = ReadAppValue(L"videos", L"0") == L"1";
    g_playersOn = ReadAppValue(L"video_players", L"1") != L"0";
    g_screenOn = ReadAppValue(L"exp.screen_filter", L"0") == L"1";
    // The video look had a Filter switch of its own until 0.57: one that is off turns off what it filtered.
    if (Profiles video = LoadLook(L"video"); !video.live.enabledAtStart) {
        video.live.enabledAtStart = true;
        SaveLook(L"video", video);
        g_playersOn = g_screenOn = false;
        WriteAppValue(L"app", L"video_players", L"0");
        WriteAppValue(L"app", L"exp.screen_filter", L"0");
    }
    g_oldGames = ReadAppValue(L"exp.old_games", L"0") == L"1";
    g_theme = std::clamp(_wtoi(ReadAppValue(L"theme", L"0").c_str()), 0, 2);
    ApplyTheme(nullptr);
    // Phosphor always opens at its text size: a size dragged last time is not kept (0.11).
    g_textSize = _wtoi(ReadAppValue(L"text_size", L"100").c_str());
    g_textSize = textsize::Normalize(g_textSize);   // 175% and 200% (older versions) open as 150%
    g_zoom = g_textSize / 100.f;
    if (!ReadAppValue(L"zoom", L"").empty()) WriteAppValue(L"app", L"zoom", L"");   // the old saved window size
    if (!demo) {
        RemoveOldRegistration();
        UpdateAppsEntry();
    }
    g_games.Load();
    g_players.Load();
    g_screenApps.Load();
    if (!demo) ApplyGames();   // also refreshes the layer path if this folder moved
    OpenControl();
    g_look = LoadLook(g_section);

    gp::GdiplusStartupInput gsi;
    gp::GdiplusStartup(&g_gdiplusToken, &gsi, nullptr);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    wc.hIconSm = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), 0);
    wc.hbrBackground = CreateSolidBrush(col::page);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);

    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    HWND hwnd = CreateWindowExW(0, kClass, kTitle, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME,
                                CW_USEDEFAULT, CW_USEDEFAULT, 400, 300, nullptr, nullptr, instance, nullptr);
    if (!hwnd) return 1;
    ApplyZoom(OpeningZoom());
    SizeWindow(hwnd, nullptr);
    if (demo) {
        ShowScreenshotDemo(demoTab);
        ShowWindow(hwnd, show);
        UpdateWindow(hwnd);
        MSG m;
        while (GetMessageW(&m, nullptr, 0, 0)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        return 0;
    }
    SetControlWindow(hwnd);
    PushLive();   // running games get the current shortcuts
    if (!PlayersActive() && !g_players.Empty()) PushVideoLive(SettingsOf(L"video"));   // players stay off on reopen
    g_fgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnForeground, 0, 0,
                               WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    SetTimer(hwnd, kFrontTimer, 1000, nullptr);
    Rescan();
    FollowGame();
    ScanPlayers();
    RefreshSuggestions();
    SyncScreenFilter();   // 0.22: only while the screen copy is on
    if (g_closeToTray) AddTray();
    if (atStartup && g_trayStart && g_trayAdded) {
        // started with Windows: stay in the tray
    } else {
        ShowWindow(hwnd, show);
        UpdateWindow(hwnd);
    }
    StartColorRefresh();   // left by a crash; it reports to the window
    SetTimer(hwnd, kAutoCheckTimer, AutoCheckDelayMs(), nullptr);   // one look at the newest version, once a day (0.39)
    if (updated) {
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        ShowMessage(hwnd, DlgIcon::Success, L"Phosphor is updated to " PHOSPHOR_FULL_VERSION_WSTRING,
                    L"Restart running games to use the new filter.");
    }

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
        FollowGame();
    }
    gp::GdiplusShutdown(g_gdiplusToken);
    // The Vulkan loader setting lives only while the app is open.
    if (!g_uninstalled) UnregisterAll();
    g_hdrScreen.clear();
    if (!g_uninstalled) RestoreWindowsHdr();   // Windows HDR goes back off if Phosphor turned it on
    if (g_control) UnmapViewOfFile(g_control);
    if (g_controlMap) CloseHandle(g_controlMap);
    CloseHandle(single);
    return 0;
}
