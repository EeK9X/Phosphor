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
        SetDialogPalette({g_dark, page, surface, hover, text, muted, border, divider, accent, accentFill, onAccent, ok, warn, bad});
    }
    if (!hwnd) return;
    BOOL dark = g_dark;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    COLORREF caption = BehindDialog(hwnd, col::page);
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    InvalidateRect(hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- layout (in DIPs, scaled at paint time)

constexpr float kWidth = 720;
constexpr float kMargin = 24;
constexpr float kNavH = 44;              // tab strip at the top, divider under it
constexpr float kButtonH = 32;
constexpr float kGrip = 16;              // resize grip in the bottom-right corner
constexpr float kMinZoom = 0.6f;   // dragging the window edge goes no lower (the smallest text size, 70%, is above it)
constexpr float kBannerH = 40;
constexpr float kUninstallW = 112;
constexpr float kFooterBase = 560;       // divider above the footer (plus the banner when one shows)
constexpr float kBodyBottom = 548;       // cards end here
constexpr float kPad = 16;               // inside a card

// Games tab
constexpr float kCardY = 60, kCardH = 104;
constexpr float kListLabelY = 180;
constexpr float kListY = 206;
constexpr float kRowH = 44;              // game list rows
constexpr int kVisibleRows = 7;
constexpr float kGameButtonsY = kListY + kRowH * kVisibleRows + 16;   // 530; no footer on this tab
// Videos tab (0.22): a taller top card (two switches), and a footer under the buttons.
constexpr float kVidCardH = 148;
constexpr float kVidListLabelY = kCardY + kVidCardH + 20;   // 228
constexpr float kVidListY = kVidListLabelY + 26;            // 254
constexpr int kVisibleVidRows = 5;
constexpr float kVidButtonsY = 486;
static_assert(kVidListY + kRowH * kVisibleVidRows + 12 <= kVidButtonsY, "Videos list must end above the buttons");

// CRT filter tab: the model card on the left, the settings card on the right
constexpr float kCtxY = 60, kCtxH = 36;  // "Settings for" bar
constexpr float kGamePickW = 284, kPickOverX = kMargin + 92 + kGamePickW + 12, kPickOverW = 148;   // 412 to 560, where the Filter label starts
constexpr float kPanelY = 108;
constexpr float kModelX = kMargin, kModelW = 240;
constexpr float kModelRowY = 148, kModelRowH = 24;   // 24 since 0.23: seven rows in the space six had
// Under the list: the shown model's name (with "Not selected" or Undo), its description, and the sample picture (0.18)
constexpr float kModelInfoY = 342, kModelDescY = 362, kModelDescH = 36;
constexpr float kPresetsLinkW = 72;   // "Presets" and its chevron, right of the "CRT model" title (0.20)
constexpr float kSampleY = 404, kSampleH = 76, kSampleInsetW = 64, kSampleGap = 6;
constexpr float kSetX = kModelX + kModelW + 12, kSetW = kWidth - kMargin - kSetX;   // 276, 420
constexpr float kSetRowsY = 168, kSetRowH = 50;
// Names take 1 to 3 words and one column of controls starts right after the longest, on all six pages (EeK, 2026-12-29).
constexpr float kSetLabelX = kSetX + kPad, kSetCtrlX = kSetLabelX + 111, kSetCtrlW = kSetX + kSetW - kPad - kSetCtrlX;   // 292, 403, 277
constexpr float kSliderW = kSetCtrlW - 52;   // value text in the last 44
constexpr float kSetActionsY = 500;
constexpr float kModelShapeY = 496;   // the model card's "Tube and bezel" switch row
constexpr float kPageResetW = 120;   // "Reset page" link (0.31)

// Options and About: two columns of cards
constexpr float kColW = (kWidth - 2 * kMargin - 16) / 2;   // 328
constexpr float kLeftX = kMargin;
constexpr float kRightX = kMargin + kColW + 16;            // 368

enum WidgetId : int {
    W_NONE = -1,
    W_GAME_TOGGLE = 1,
    W_FILTER,
    W_LINES,
    W_CONTENT,
    W_MASK,
    W_SCAN,
    W_MASKSTR,
    W_BLUR,
    W_BRIGHT,
    W_RESET,
    W_SAVE,
    W_ADD,
    W_UNINSTALL,
    W_TAB_GAMES,       // the four tabs, in order
    W_TAB_FILTER,
    W_TAB_OPTIONS,
    W_TAB_ABOUT,
    W_UPD_CHECK,       // Games tab (About until 0.50)
    W_BROWSE,         // 0.52: Games tab, "Browse presets (44)" or "Get 2 new presets"
    W_UPD_CHANNEL,     // About tab. 0.22: Update channel, Stable or Experimental
    W_UPD_AUTO,        // 0.39: check for a newer version when Phosphor starts, at most once a day
    W_SOURCE,          // public release: link to the GitHub project (was the token's Paste button)
    W_CREDITS,         // 0.51: opens and closes the credits
    W_NOTICES,         // 0.51: THIRD-PARTY-NOTICES.txt
    W_LICENSE,
    W_SUPPORT,         // 0.15: opens the Ko-fi page
    W_OPT_CLOSE,       // Options tab
    W_OPT_STARTUP,
    W_OPT_TRAYSTART,
    W_OPT_THEME,
    W_KEY_TOGGLE,
    W_KEY_MASK,
    W_KEY_RELOAD,
    W_KEY_PRESET_PREV,
    W_KEY_PRESET_NEXT,
    W_KEY_COMPARE,     // 0.43: hold to compare
    W_KEY_RESET,
    W_PROF_OPEN,
    W_PROF_CHANGE,
    W_MODEL,           // 0.8: CRT model, settings pages and their controls
    W_PAGE,
    W_SHAPE,
    W_EVEN,
    W_MASKSIZE,
    W_HIGHLIGHT,
    W_GLOW,
    W_CABLE,
    W_RING,
    W_GAMMA,
    W_TEMP,
    W_SAT,
    W_PHOS,
    W_OPEN_CRT,        // 0.9: Games tab buttons, the game picker on the CRT filter tab
    W_EDIT,
    W_REMOVE_SEL,
    W_GAME_PICK,
    W_CURVE,           // 0.10: screen curve, OLED pixel shift
    W_OPT_OLED,
    W_OPT_TEXTSIZE,    // 0.11: text size (the window's size when Phosphor opens)
    W_WIN_RESET,       // 0.12: Options > Appearance, puts the window back to its default size
    W_HIDDEN,          // Games tab, "Hidden programs (3)": the "Not a game" list (0.31; a button in Options before 0.55)
    W_CURVETYPE,       // 0.14: Tube and Bezel pages, the model's tube and bezel switch
    W_CONVERGE,
    W_BEZEL,
    W_BEZEL_EXT,
    W_BEZEL_SIZE,
    W_BEZEL_REFL,
    W_BEZEL_GLOW,
    W_MODEL_SHAPE,
    W_REPORT,          // 0.56: Games tab, "Save report"
    W_GUIDE,           // 0.51: the guide's section for the open tab, right of the tabs
    W_TAB_VIDEOS,      // 0.16: the Videos tab (shown while Options > "Videos tab" is on) and its controls
    W_OPT_VIDEOS,
    W_OPT_OLDGAMES,    // 0.43, Experimental builds: old games through the screen copy
    W_VID_ON,
    W_VID_LOOK,
    W_VID_ADD,
    W_MODEL_UNDO,      // 0.18: "Undo" after picking a CRT model
    W_MODEL_SAMPLE,    // 0.18: the CRT model's sample picture (tooltip only, not a control)
    W_VID_MPV,         // 0.17: Export for mpv...
    W_VID_SCREEN,      // 0.22: Browsers and apps (screen copy)
    W_TATE,            // Truer CRT: vertical game (Screen), video levels and black level (Tube)
    W_LEVELS,
    W_BLACK,
    W_COMPOSITE,       // 0.26: real composite (Signal page, composite and RF cables)
    W_PRESETS,         // 0.20: "Presets" menu on the CRT model card
    W_HDR,             // 0.25: HDR output; Picture page since 0.31
    W_HDR_WHITE,       // 0.44, Experimental builds: normal white of games in their own HDR (Color page)
    W_FOCUS,           // 0.44: corner focus (Tube page)
    W_NOT_GAME,        // 0.31: Games tab, "Not a game" for the program shown
    W_BEZEL_COLOR,     // 0.31: Bezel page, black or dark gray plastic
    W_PAGE_RESET,      // 0.31: "Reset page" under each settings page
    W_DITHER,          // 0.53: Signal page, dither blending
    W_MASK_SOFT,       // 0.35: Screen page, soft stripes (aperture grille)
    W_SUGGEST_TRY,     // 0.38: Games tab, the suggested preset's "Try it" (or "Get it")
    W_SUGGEST_NOT,     // 0.38: Games tab, "Not now" for the suggestion
    W_PICK_OVER,       // 0.46: CRT filter tab, "Pick over the game" (was in the Presets menu)
    W_KEY_MORE_LINES,  // 0.56: Options, the shortcuts for the resolution
    W_KEY_FEWER_LINES,
    W_KEY_SETTINGS,    // 0.54: Options, the shortcut that opens Phosphor over the game
    W_FIND,            // 0.54: Picture page, "Find" beside Resolution
    W_ROW = 1000,      // + row index (0 = defaults)
    W_REMOVE = 1200,   // + row index
    W_MODEL_ROW = 1300,   // + model (CRT model list)
    W_VID_REMOVE = 1400,  // + listed player (Videos tab)
    W_VID_SUGGEST = 1500, // + suggested player (Videos tab)
};
static_assert(W_FIND < W_ROW);   // the last of the single ones: a row with the same number would act as both

enum Kind { kSwitch, kSegmented, kSlider, kButton, kRow, kRemove, kTab, kKeyBox, kDropdown, kModelRow, kLink, kCheck };

struct Widget {
    int id;
    Kind kind;
    RECT rc;
    bool enabled = true;
    int segments = 0;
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
// The HDR row in Experimental builds (0.44). The last two are for 10-bit games Phosphor can't tell apart.
const wchar_t* kHdrNames[] = {L"Off", L"On", L"On, HDR game", L"On, SDR game", L"On, screen copy"};
const wchar_t* kHdrHints[] = {L"The filter leaves games in HDR alone", L"SDR games shown in HDR, HDR games filtered",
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
    const wchar_t* label;
    float lo, hi;
    float Settings::*field;
    SliderFormat format = kPercent;
    float step = 0.01f;   // value grid when dragging
    float key = 0.05f;    // one arrow-key press
};
const SliderDef kSliders[] = {
    {W_SCAN, L"Scanlines", 0.f, 1.f, &Settings::scanStrength},
    {W_MASKSTR, L"Mask strength", 0.f, 1.f, &Settings::maskStrength},
    {W_HIGHLIGHT, L"Bright areas", 0.f, 1.f, &Settings::maskHighlights},
    {W_GLOW, L"Glow", 0.f, 0.5f, &Settings::glow},
    {W_RING, L"Edge halos", 0.f, 1.f, &Settings::ringing},
    {W_BLUR, L"Blur", 0.f, 1.f, &Settings::blur},
    {W_GAMMA, L"Tube gamma", 1.8f, 2.8f, &Settings::gamma, kDecimal, 0.01f, 0.05f},
    {W_TEMP, L"White point", 5000.f, 9300.f, &Settings::temperature, kKelvin, 100.f, 100.f},
    {W_SAT, L"Saturation", 0.f, 2.f, &Settings::saturation},
    {W_BRIGHT, L"Brightness", 0.5f, 1.5f, &Settings::brightness},
    {W_BLACK, L"Black level", 0.f, 0.1f, &Settings::blackLevel, kPercent, 0.005f, 0.005f},
    {W_CURVE, L"Screen curve", 0.f, 1.f, &Settings::curve},
    {W_CONVERGE, L"Color fringing", 0.f, 1.f, &Settings::convergence},
    {W_FOCUS, L"Corner softness", 0.f, 1.f, &Settings::cornerFocus},
    {W_HDR_WHITE, L"HDR white", 80.f, 480.f, &Settings::hdrWhite, kNits, 1.f, 10.f},
    {W_BEZEL_SIZE, L"Bezel width", 0.5f, 1.5f, &Settings::bezelSize},
    {W_BEZEL_REFL, L"Reflection", 0.f, 2.f, &Settings::bezelReflect},
    {W_BEZEL_GLOW, L"Edge glow", 0.f, 1.f, &Settings::bezelGlow},
};

// The settings column: Filter, CRT model and the page tabs, then the open page's rows.
constexpr int kPageRows = 6;
struct RowDef {
    int id;
    Kind kind;
    int segments;
    const wchar_t* label;
};
const RowDef kPages[kPageCount][kPageRows] = {
    {{W_LINES, kDropdown, 0, L"Resolution"}, {W_CONTENT, kSegmented, 2, L"Game type"}, {W_SHAPE, kDropdown, 0, L"Shape"},
     {W_EVEN, kSwitch, 0, L"Integer scaling"}, {W_SCAN, kSlider, 0, L"Scanlines"},
     {W_HDR, kExperimentalBuild ? kDropdown : kSwitch, 0, L"HDR"}},   // 0.31: was on the Tube page
    {{W_MASK, kSegmented, 4, L"Mask"}, {W_MASKSIZE, kSegmented, 5, L"Mask size"}, {W_MASKSTR, kSlider, 0, L"Mask strength"},
     {W_HIGHLIGHT, kSlider, 0, L"Mask highlights"}, {W_MASK_SOFT, kSwitch, 0, L"Soft stripes"},
     {W_TATE, kSwitch, 0, L"Vertical game"}},
    {{W_CABLE, kDropdown, 0, L"Cable"}, {W_RING, kSlider, 0, L"Edge ringing"}, {W_BLUR, kSlider, 0, L"Blur"},
     {W_GLOW, kSlider, 0, L"Glow"}, {W_DITHER, kSwitch, 0, L"Dither blending"},
     {W_COMPOSITE, kDropdown, 0, L"Real composite"}},
    {{W_GAMMA, kSlider, 0, L"CRT gamma"}, {W_TEMP, kSlider, 0, L"White point"}, {W_SAT, kSlider, 0, L"Saturation"},
     {W_PHOS, kDropdown, 0, L"Phosphors"}, {W_BRIGHT, kSlider, 0, L"Brightness"}, {W_HDR_WHITE, kSlider, 0, L"HDR white"}},
    // Tube and Bezel (0.14): off until switched on, and kept apart from the look values above.
    {{W_CURVE, kSlider, 0, L"Screen curve"}, {W_CURVETYPE, kSegmented, 2, L"Curve shape"},
     {W_CONVERGE, kSlider, 0, L"Color fringing"}, {W_FOCUS, kSlider, 0, L"Corner softness"}, {W_BLACK, kSlider, 0, L"Black level"},
     {W_LEVELS, kSegmented, 2, L"Video levels"}},   // 0.53: next to Black level, was on the Signal page
    {{W_BEZEL, kDropdown, 0, L"Bezel"}, {W_BEZEL_COLOR, kSegmented, 2, L"Bezel color"},
     {W_BEZEL_EXT, kSegmented, 3, L"Picture size"}, {W_BEZEL_SIZE, kSlider, 0, L"Bezel width"},
     {W_BEZEL_REFL, kSlider, 0, L"Reflection"}, {W_BEZEL_GLOW, kSlider, 0, L"Edge glow"}},
};

// ---------------------------------------------------------------- state

HWND g_hwnd = nullptr;
HWND g_dialogOwner = nullptr;   // while Browse presets is open: its dialogs go over it (0.37)
HWND DialogOwner() { return g_dialogOwner ? g_dialogOwner : g_hwnd; }
UINT g_dpi = 96;
// The layout was drawn for 12 px body text; the body is 14 px now, so everything scales by this on top of DPI.
constexpr float kUiBase = 14.f / 12.f;
float DpiScale() { return g_dpi / 96.f * kUiBase; }
float g_scale = 1.f;
HFONT g_fontBody = nullptr, g_fontStrong = nullptr, g_fontSmall = nullptr, g_fontSection = nullptr,
      g_fontName = nullptr, g_fontTitle = nullptr;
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
int g_vidScroll = 0;                                     // Videos tab list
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
Settings g_edit;
bool g_uninstalled = false;            // Phosphor removed itself: quit without writing anything
bool g_dirty = false;                  // slider moved, CommitEdit still owed (it also writes the settings copy)

std::vector<Widget> g_widgets;
int g_hover = W_NONE, g_pressed = W_NONE, g_focus = W_FILTER;
bool g_keyboardFocus = false;
int g_dragSlider = W_NONE;
int g_listScroll = 0;
bool g_tracking = false;

float g_zoom = 1.f;                    // current size of the whole UI (text size, or what dragging the edge made it)
int g_textPreview = -1;                // text size stop under the thumb while it is dragged (applied on release)
int g_textSize = 100;                  // [app] text_size: the size Phosphor opens at, in percent
bool g_dragScroll = false;             // dragging the page's scroll thumb
int g_dragScrollFrom = 0;              // pointer offset inside the thumb
int g_tab = 0;                         // 0 Games, 1 CRT filter, 2 Options, 3 About
// Update check state, shown on the button on the Games tab.
enum UpdateState { kUpdIdle, kUpdChecking, kUpdDownloading };
int g_updState = kUpdIdle;
std::wstring g_updVersion;             // a newer version was found: the button says "Update to ..."
bool g_updSwitch = false;              // it is the other channel's build, often the same version
std::wstring g_updText;                // the last check found nothing newer: what About says
int g_presetsNew = 0;                  // new or changed presets in the library, until they are added
bool g_presetsOnlyUpdates = false;     // all of them are newer versions of presets already here
bool g_creditsOpen = false;
int g_page = 0;                        // settings page: 0 Picture, 1 Screen, 2 Signal, 3 Color, 4 Tube, 5 Bezel
// Changes to a game that has no profile yet: live in the game, not saved. Kept until the game or the app closes.
std::vector<std::pair<std::wstring, Settings>> g_pending;
bool g_closeToTray = true;
ProcInfo g_hidden;                     // 0.55: the program just marked "Not a game", while its card offers Undo
std::wstring g_notGames;               // [app] not_games: programs the person marked "Not a game" (0.31)
bool g_oledCare = true;                // [app] oled_care: games shift the picture a pixel a minute
bool g_trayStart = true;               // started with Windows: go straight to the tray
bool g_trayAdded = false;
bool g_quitting = false;
int g_capture = W_NONE;                // shortcut box waiting for keys
std::wstring g_captureNote;            // "Already used for ..." under the shortcuts
Hotkeys g_hotkeys;
constexpr int kHotkeyCount = 9;   // the in-game shortcuts in Options, in order
const int kHotkeyIds[kHotkeyCount] = {W_KEY_SETTINGS, W_KEY_TOGGLE, W_KEY_COMPARE, W_KEY_MORE_LINES, W_KEY_FEWER_LINES, W_KEY_MASK, W_KEY_PRESET_PREV, W_KEY_PRESET_NEXT, W_KEY_RELOAD};
unsigned* HotkeyFor(int id);
const wchar_t* HotkeyLabel(int id);
HWND g_tip = nullptr;                  // tooltip window
int g_tipFor = W_NONE;                 // what the tooltip (shown or waiting) is about
UINT g_taskbarCreated = 0;
constexpr UINT kMsgTray = WM_APP + 0x53;
constexpr UINT_PTR kTipTimer = 1;
constexpr UINT_PTR kTipHideTimer = 2;
constexpr UINT_PTR kUndrawnTimer = 7;     // the same for a game whose picture comes but is never filtered
constexpr UINT_PTR kNoPictureTimer = 4;   // the card says so when a game shows no picture through the filter
constexpr UINT_PTR kLinesTimer = 9;       // 0.56: the shortcuts for the resolution rest, its file is still owed
constexpr UINT_PTR kAutoCheckTimer = 3;   // 0.39: once, a few seconds after start
constexpr UINT_PTR kFrontTimer = 6;       // looks again at the program in front (LookAtFront)
constexpr UINT_PTR kFindTimer = 5;        // "Find" got no answer: the game shows no new pictures
constexpr UINT kMsgAutoUpdate = WM_APP + 0x6A;   // lParam: UpdateResult* from the start-up check
constexpr UINT kMsgFound = WM_APP + 0x6D;        // look for the answer to "Find"
constexpr UINT kMsgLibrary = WM_APP + 0x63;      // lParam: LibraryResult* from update.cpp, asked for by the person
constexpr UINT kMsgLibraryQuiet = WM_APP + 0x6B; // the same from the start-up check or the open presets list
bool g_updNotice = false;              // a newer version or new presets were found: a dot on the Games tab until it is opened
RECT g_tipAnchor{};                    // the control (and label) the tooltip is about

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
HFONT MakeFont(int px, int weight) { return MakeUiFont(std::max(2, (int)std::lround(px * g_scale / kUiBase)), weight); }

void MakeFonts() {
    for (HFONT* f : {&g_fontBody, &g_fontStrong, &g_fontSmall, &g_fontSection, &g_fontName, &g_fontTitle})
        if (*f) DeleteObject(*f), *f = nullptr;
    g_fontBody = MakeFont(14, FW_NORMAL);
    g_fontStrong = MakeFont(14, FW_SEMIBOLD);
    g_fontSmall = MakeFont(12, FW_NORMAL);
    g_fontSection = MakeFont(16, FW_SEMIBOLD);   // card and section headings
    g_fontName = MakeFont(18, FW_SEMIBOLD);
    g_fontTitle = MakeFont(20, FW_SEMIBOLD);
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

bool IsVideoSection();
// Sends the settings being edited to running games.
void PushLive() {
    if (IsVideoSection()) PushVideoLive(g_edit);
    else PushTo(g_section == L"default" ? std::string() : SectionProgram(WideToUtf8(g_section)), g_edit);
}

// ---------------------------------------------------------------- settings being edited

bool SelectedIsLive();

bool IsDefaults() { return g_section == L"default"; }
bool IsVideoSection() { return g_section == L"video"; }   // 0.16: the video look, shared by every listed player
bool IsShared() { return IsDefaults() || IsVideoSection(); }   // kept in phosphor.ini, saves automatically
bool g_hasProfile = false;             // the selected game has a profile (cached: checked on select, save, reset)

Settings* Pending(const std::wstring& section) {
    for (auto& [sec, st] : g_pending)
        if (sec == section) return &st;
    return nullptr;
}

// What a section's settings are now: unsaved changes first, else its file.
Settings SettingsOf(const std::wstring& section) {
    if (const Settings* p = Pending(section)) return *p;
    return LoadSettings(WideToUtf8(section));
}

void DropPending(const std::wstring& section) {
    g_pending.erase(std::remove_if(g_pending.begin(), g_pending.end(), [&](const auto& p) { return p.first == section; }),
                    g_pending.end());
}

// Undo after a CRT model, a preset or "Reset <page>" (0.18): what the settings were before the first of them in a row.
// Any other change, or picking other settings, ends it. Custom values are kept per settings for the session, so
// picking Custom again after trying a model brings them back.
struct ModelUndo {
    bool on = false;
    std::wstring section;
    Settings before;
} g_undo;
std::map<std::wstring, Settings> g_customLook;

// g_edit has just changed from prev by one of those. Nothing to undo once every value is back where the row started.
void KeepUndo(const Settings& prev) {
    if (!g_undo.on || g_undo.section != g_section) g_undo = {true, g_section, prev};
    g_undo.on = !SamePageValues(g_undo.before, g_edit);
}

void LoadEdit() {
    g_undo.on = false;
    g_hasProfile = !IsShared() && HasProfile(g_section);
    if (const Settings* p = IsShared() || g_hasProfile ? nullptr : Pending(g_section)) g_edit = *p;
    else if (IsVideoSection()) g_edit = LoadVideoSettings();
    else g_edit = LoadSettings(IsDefaults() ? std::string() : WideToUtf8(g_section));
    g_dirty = false;
}

// Defaults and games with a profile save to their file; a game without a profile keeps the change unsaved.
void CommitEdit() {
    if (IsShared()) SaveSettingsSection(g_section, g_edit);
    else if (g_hasProfile) SaveProfile(g_section, g_edit);
    else if (Settings* p = Pending(g_section)) *p = g_edit;
    else g_pending.emplace_back(g_section, g_edit);
    g_dirty = false;
}

std::vector<std::pair<std::wstring, std::wstring>> g_summaries;   // game list: section -> "Model · 240p · filter on"
void ForgetSummaries() { g_summaries.clear(); }

// Applies a change: running games see it at once; the file is written now, or when a slider drag ends.
void ApplyEdit(bool writeNow, bool keepUndo = false) {
    if (!keepUndo) g_undo.on = false;
    ForgetSummaries();
    g_dirty = !writeNow && (IsShared() || g_hasProfile);
    if (!g_dirty) CommitEdit();
    else if (IsShared()) WriteSettingsSection(g_section, g_edit);   // games read changed defaults from the file
    PushLive();
}

void ChangedEdit() {
    ApplyEdit(true);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// A CRT model, preset or "Reset <page>" changed g_edit from prev. Nothing happens when every value stayed the same.
void PickedEdit(const Settings& prev) {
    if (SamePageValues(prev, g_edit)) return;
    KeepUndo(prev);
    ApplyEdit(true, true);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// The game that came up is selected from the main loop, never while a menu, dialog or panel waits for an answer: what
// is picked there is for the settings that were selected when it opened.
bool g_followGame = false;

void Select(const std::wstring& section, const std::wstring& path) {
    g_followGame = false;
    if (g_dirty) CommitEdit();
    g_section = section;
    g_sectionPath = path;
    LoadEdit();
    if (SelectedIsLive()) g_edit.enabledAtStart = g_lastStatus.filterOn != 0;   // follows the in-game shortcut
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// The selected game gets its own profile from what is shown now. False: it couldn't be written, and stays "Not saved yet".
bool SaveProfileOfGame() {
    ForgetSummaries();
    SaveProfile(g_section, g_edit);
    g_hasProfile = HasProfile(g_section);
    if (g_hasProfile) DropPending(g_section);
    g_dirty = false;
    return g_hasProfile;
}

// The save button.
void SaveForGame() {
    if (IsShared()) return;
    if (!SaveProfileOfGame())
        ShowMessage(g_hwnd, DlgIcon::Warning, L"Couldn't save this game's settings",
                    L"Phosphor can't write to its profiles folder. Choose another one in Options.", ProfilesDirW());
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

std::wstring SectionFor(const std::wstring& path) { return Lower(FileName(path)); }

// ---------------------------------------------------------------- preset suggestions (0.38, suggest.h)

SuggestList g_suggestBuiltIn, g_suggestDownloaded;
bool g_suggestRead = false;
bool g_suggestOn = true;                 // [app] suggest_presets: the Presets menu's "Suggest presets for emulators"
std::vector<std::string> g_suggestOff;   // [app] suggest_off: sections the person said "Not now" for

std::string ReadBytes(const std::wstring& path);
// The list in use: the one built into Phosphor.exe, or a newer one the preset library brought.
const SuggestList& Suggestions() {
    if (!g_suggestRead) {
        g_suggestRead = true;
        g_suggestBuiltIn = ParseSuggestList(kSuggestBuiltin);
        const std::wstring file = LibraryDir() + L"\\" + Utf8ToWide(kSuggestFile);
        WIN32_FILE_ATTRIBUTE_DATA a{};
        g_suggestDownloaded = GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &a) && !a.nFileSizeHigh &&
                                      a.nFileSizeLow <= kSuggestMaxBytes
                                  ? ParseSuggestList(ReadBytes(file))
                                  : SuggestList{};
    }
    return PickSuggestList(g_suggestBuiltIn, g_suggestDownloaded);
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
    ForgetSummaries();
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
    auto own = [&](const std::wstring& s) { return !s.empty() && s != program && (HasProfile(s) || Pending(s)); };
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
        if (g_games.Contains(p.path)) FollowGameSoon();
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
        ClearCurrent();   // gone, or marked "Not a game"
    }
    int best = 0;
    ProcInfo pick;
    for (const auto& p : ListWindowProcesses()) {
        if (IsPlayer(p.path)) MaybeLoadPlayer(p);
        int s = Score(p);
        if (s > best) best = s, pick = p;
    }
    if (best > 0 && g_hidden.path.empty()) SetCurrent(pick);   // Undo stays in place: the click on it can be what brings Phosphor up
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
void ShowAnswer();

void OnGameEvent(DWORD pid, int event) {
    if (event == kEventSettings) return OpenOverGame(pid);
    if ((event & 0xffff) == kEventLines) {
        if (g_hasCurrent && pid == g_current.pid) StepLinesForGame(EventSteps(event));
        return;
    }
    if (g_hasCurrent && pid == g_current.pid && (event == kEventPresetNext || event == kEventPresetPrev)) {
        StepPresetForGame(event == kEventPresetNext ? 1 : -1);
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
        if (event == kEventHotkey && g_section == SectionForProc(g_current) && g_statusValid) {
            // Follow Ctrl+F10 / Ctrl+F11 so the next change in the app doesn't undo them.
            g_edit.enabledAtStart = g_lastStatus.filterOn != 0;
            if (g_lastStatus.mask >= 0 && g_lastStatus.mask <= 3) g_edit.mask = g_lastStatus.mask;
            CommitEdit();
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

const wchar_t* kSupportedApis = L"Vulkan, OpenGL and DirectX 9 to 12";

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

// DirectX 8 and older: a wrapper such as dgVoodoo2 turns them into DirectX 11, which Phosphor filters.
const wchar_t* kLegacyHelp = L"DirectX 8 and older games need DXVK or dgVoodoo2 first. README.txt shows how.";
std::wstring LegacyHelp(const ProcInfo& p) {
    if (!kExperimentalBuild || !OldGame(p)) return kLegacyHelp;
    if (!g_oldGames) return std::wstring(kLegacyHelp) + L" Or turn on DirectX 8 and older in Options.";
    if (p.dxModule) return L"Restart the game to start the filter.";   // the module went in before the switch was on
    return L"Turn on \u201cUse Phosphor\u201d to filter it through a screen copy.";
}

struct CardView {
    COLORREF dot = CLR_INVALID;
    std::wstring name, detail, status;
    COLORREF statusColor = col::muted;
    bool toggleVisible = false, toggleEnabled = false, toggleOn = false;
};

std::wstring Ms(float ms) {
    wchar_t buf[64];
    std::swprintf(buf, 64, L"%.2f ms per frame", ms);
    return buf;
}

CardView BuildCard() {
    CardView v;
    if (!g_hidden.path.empty()) {   // just marked "Not a game": its button undoes it
        v.name = GameName(g_hidden.path, g_hidden.title);
        v.detail = FileName(g_hidden.path);
        v.dot = col::muted;
        v.status = L"Hidden. Phosphor won't show it again.";
        return v;
    }
    if (!g_hasCurrent) {
        v.name = L"No game running";
        v.detail = L"Start a game and Phosphor finds it. Keep Phosphor open while you play.";
        return v;
    }
    const ProcInfo& p = g_current;
    v.name = GameName(p.path, p.title);
    v.detail = FileName(p.path);
    const bool listed = g_games.Contains(p.path);
    v.toggleVisible = true;
    v.toggleOn = listed;
    v.toggleEnabled = true;

    if (!p.antiCheat.empty()) {
        v.dot = col::bad;
        v.status = p.antiCheat + L" found. Phosphor stays out of games with anti-cheat.";
        v.statusColor = col::bad;
        v.toggleEnabled = listed;   // only to switch it off
        return v;
    }
    if (g_statusValid) {
        const StatusBlock& st = g_lastStatus;
        const bool copied = ScreenCopied(p);   // the status comes from phosphor_screen.exe, which draws with DirectX 11
        const std::wstring api = copied ? ApiName(p) + L", screen copy" : ApiName(st.api);
        if (st.version >= 3 && !api.empty()) v.detail += L"   \u00b7   " + api;
        const bool dx = st.version >= 3 && st.api != kApiVulkan;
        if (!listed) {
            v.dot = col::warn;
            v.status = L"Removed. The filter stays until the game closes.";
            v.statusColor = col::warn;
        } else if (OldFilterInGame()) {
            v.dot = col::warn;
            v.status = L"This game still has the filter from before the update. Restart the game to use the new one.";
            v.statusColor = col::warn;
        } else if (st.output == 2) {
            v.dot = col::warn;
            // The Experimental build filters HDR games (DirectX 11 and 12) once HDR is on in Phosphor.
            const bool dx = st.api == kApiD3D11 || st.api == kApiD3D12;
            v.status = st.api == kApiD3D9
                           ? L"Phosphor can't filter this game's picture format."
                       : !kExperimentalBuild || !dx
                           ? L"This game is in HDR. Turn its HDR off to filter it."
                       : st.hdr == kHdrAsk
                           ? L"Phosphor can't tell if this game is in HDR. Pick \"On, HDR game\" or \"On, SDR game\" under CRT filter, Picture, HDR."
                       : st.hdr == kHdrOff
                           ? L"HDR is on in this game. To filter it, turn on HDR under CRT filter, Picture (experimental)."
                           : L"This game's HDR format isn't one Phosphor can filter.";
            v.statusColor = col::warn;
        } else if (st.filterOn && !st.enabled && st.output == 1 && st.frames > 0) {
            // On, set up before, but the last frames passed through: the pass is rebuilding or gave up.
            v.dot = col::warn;
            v.status = L"The filter isn't showing right now. Phosphor retries by itself" +
                       (g_hotkeys.reload ? L"; press " + Utf8ToWide(HotkeyName(g_hotkeys.reload)) + L" in game to restart it." : L".");
            v.statusColor = col::warn;
        } else if (st.filterOn && st.output == kOutputCantDraw) {
            v.dot = col::bad;
            v.status = L"The filter can't draw in this game. Use Save report below to get help.";
            v.statusColor = col::bad;
        } else if (!st.filterOn) {
            v.dot = col::muted;
            v.status = L"Filter off. Turn it on with the switch on the right" +
                       (g_hotkeys.toggle ? L", or press " + Utf8ToWide(HotkeyName(g_hotkeys.toggle)) + L" in game." : L".");
        } else if (st.output == 0) {
            // Not for a screen copy: it may stand still on a still picture.
            const bool late = !copied && NothingDrawn(true, 0, GetTickCount64() - g_undrawnSince);
            v.dot = late ? col::warn : col::muted;
            v.status = late ? L"The filter hasn't shown in this game yet. If it stays that way, use Save report below."
                            : L"Starting the filter\u2026";
            if (late) v.statusColor = col::warn;
        } else {
            v.dot = col::ok;
            v.status = L"Filter on.";
            v.statusColor = col::ok;
            if (st.output == 1 && st.gpuMs >= 0) v.status = L"Filter on (" + Ms(st.gpuMs) + L").";
            if (st.hdr == kHdrActive) v.status += copied ? L" HDR on, through a screen copy." : L" HDR on.";
            else if (kExperimentalBuild && !copied && dx && WantsHdrCopy(p)) v.status += L" Restart the game to show it in HDR.";
            else if (st.hdr == kHdrWaiting && copied) v.status += L" HDR starts once Windows HDR is on for this screen.";
            else if (st.hdr == kHdrWaiting)
                v.status += L" HDR starts when the game resizes its picture: press Alt+Enter twice if it doesn't.";
            else if (st.hdr == kHdrGame) v.status += L" The game's own HDR (experimental).";
            else if (st.hdr == kHdrNotThisGame)
                v.status += kExperimentalBuild ? L" Phosphor can't show this game in HDR. If the game has its own HDR, turn that on."
                                               : L" Phosphor can't show this game in HDR.";
            else if (st.hdr == kHdrRestart) v.status += L" Restart the game to show it in HDR.";
            else if (st.hdr == kHdrUnsupported)
                v.status += kExperimentalBuild ? L" For HDR in this game, pick \"On, screen copy\" under CRT filter, Picture, HDR."
                                               : L" HDR works in DirectX 11 and 12 games only.";
            if (dx) v.status += L" Keep Phosphor open while you play.";
            const std::wstring note = ScreenTextFixNote(ScreenTextFixRunning(), p.fullscreen);
            if (!note.empty()) {
                v.dot = col::warn;
                v.status += L" " + note;
                v.statusColor = col::warn;
            }
        }
        return v;
    }
    if (!p.readable) {
        v.dot = col::bad;
        v.status = L"Phosphor can't look inside this game. It runs as administrator or is protected.";
        v.statusColor = col::bad;
        v.toggleEnabled = listed;
        return v;
    }
    const bool vulkanPath = VulkanLayerPath(p);
    if (!ApiName(p).empty()) v.detail += L"   \u00b7   " + ApiName(p);
    if (listed) {
        const DxEntry* dx = FindDx(p);
        if (vulkanPath) {
            const uint64_t added = g_games.AddedTime(p.path);
            if (p.created < added || !g_games.ContainsExact(p.path)) {
                v.dot = col::warn;
                v.status = L"Restart the game to load the filter.";
                v.statusColor = col::warn;
            } else {
                v.dot = col::bad;
                v.status = g_foreign.empty()
                    ? L"The filter didn't load. The game may ship an old Vulkan loader. Save report below has the details."
                    : L"Vulkan Configurator is blocking Phosphor. Close it, then restart the game.";
                v.statusColor = col::bad;
            }
        } else if (dx && dx->state == DxState::Failed) {
            v.dot = col::bad;
            v.status = L"Phosphor couldn't start in this game: " + DxLoadError(dx->error) + L".";
            v.statusColor = col::bad;
        } else if ((p.is32bit ? g_dxModule32 : g_dxModule).empty()) {
            v.dot = col::bad;
            v.status = L"Some Phosphor files are missing. Unzip everything from the download into one folder, then "
                       L"start Phosphor again.";
            v.statusColor = col::bad;
        } else if (ScreenCopied(p)) {
            v.dot = col::muted;
            v.status = L"The filter starts when the game is in front and fills the screen.";
        } else if (LegacyOnly(p)) {
            v.dot = col::muted;
            v.status = LegacyHelp(p);
        } else if (ModuleApi(p) && dx && dx->state == DxState::Loaded && NoPictureComes(false, GetTickCount64() - dx->loaded)) {
            v.dot = col::warn;
            v.status = L"No picture from this game yet. If you can see the game, restart it with Phosphor open.";
            v.statusColor = col::warn;
        } else if (ModuleApi(p)) {
            v.dot = col::muted;
            v.status = L"Starting the filter\u2026";
        } else {
            v.dot = col::muted;
            v.status = L"Waiting for the game to start\u2026";
        }
        return v;
    }
    v.dot = col::muted;
    if (vulkanPath)
        v.status = L"Turn on \u201cUse Phosphor\u201d, then restart the game.";
    else if (LegacyOnly(p))
        v.status = LegacyHelp(p);
    else if (ModuleApi(p))
        v.status = L"Turn on \u201cUse Phosphor\u201d to start the filter.";
    else
        v.status = L"Turn on \u201cUse Phosphor\u201d to try the filter. It works with " +
                   std::wstring(kSupportedApis) + L" games.";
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
    s.about.card = WideToUtf8(card.status);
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
        if (Pending(it->section)) g.facts.push_back("It also has changes that aren't saved.");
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

bool SelectedIsLive() {
    return g_hasCurrent && g_statusValid && !OldFilterInGame() && g_section == SectionForProc(g_current) && g_games.Contains(g_current.path);
}

bool ShownFilterOn() { return SelectedIsLive() ? g_lastStatus.filterOn != 0 : g_edit.enabledAtStart; }
int ShownMask() {
    if (SelectedIsLive() && g_lastStatus.mask >= 0 && g_lastStatus.mask <= 3) return g_lastStatus.mask;
    return g_edit.mask;
}

// Rows that are about games only (Game type, Integer scaling) are left out of the video look; the rows under them
// move up (0.16).
bool RowShown(int id) {
    // Real composite: only for the cables that carried composite video (0.26).
    if (id == W_COMPOSITE) return g_edit.cable == 3 || g_edit.cable == 4;
    if (id == W_HDR_WHITE) return kExperimentalBuild && g_edit.hdrOutput;
    // Settings that do nothing right now are hidden, not dimmed (0.52): without a mask, a bezel or a curve.
    if (id == W_MASKSIZE || id == W_MASKSTR || id == W_HIGHLIGHT) return g_edit.mask != 0;
    if (id == W_MASK_SOFT) return g_edit.mask == 1;   // grille only (other masks look the same)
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

// Selected segment of a segmented control (-1: none).
int TextSizeIndex() {
    return textsize::IndexOf(g_textSize);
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
    case W_PAGE: return g_page;
    case W_OPT_THEME: return g_theme;
    case W_UPD_CHANNEL: return ExperimentalChannel() ? 1 : 0;
    default: return -1;
    }
}

const wchar_t* const* SegmentLabels(int id) {
    switch (id) {
    case W_CONTENT: return kContentLabels;
    case W_MASK: return kMaskLabels;
    case W_MASKSIZE: return kMaskSizeLabels;
    case W_CURVETYPE: return kCurveTypeLabels;
    case W_BEZEL_COLOR: return kBezelColorLabels;
    case W_BEZEL_EXT: return kBezelFitLabels;
    case W_LEVELS: return kLevelLabels;
    case W_PAGE: return kPageLabels;
    case W_OPT_THEME: return kThemeLabels;
    case W_UPD_CHANNEL: return kChannelLabels;
    default: return nullptr;
    }
}

// Steppers: a value picked with arrows on either side.
int ResolutionCount() {
    int n = 0;
    ResolutionChoices(IsVideoSection(), &n);
    return n;
}
int StepperCount(int id) {
    return id == W_MODEL ? kModelCount : id == W_LINES ? ResolutionCount() : id == W_CABLE || id == W_BEZEL ? 5
         : id == W_COMPOSITE ? 4 : id == W_HDR ? (IsVideoSection() ? 4 : 5) : id == W_SHAPE ? kShapeCount : kPhosphorsCount;
}
int HdrChoice() { return g_edit.hdrOutput ? 1 + std::clamp(g_edit.hdrGame, 0, kHdrGameCopy) : 0; }
int StepperIndex(int id) {
    if (id == W_HDR) return HdrChoice();
    return id == W_MODEL ? std::clamp(g_edit.model, 0, kModelCount - 1)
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
    if (id == W_COMPOSITE) return kCompositeNames[std::clamp(g_edit.composite, 0, 3)];
    if (id == W_HDR) return kHdrNames[HdrChoice()];
    if (id == W_SHAPE) return kShapeNames[StepperIndex(id)];
    const int i = StepperIndex(id);
    return id == W_MODEL ? ModelName(i) : id == W_CABLE ? kCableNames[i] : id == W_BEZEL ? BezelName(i) : kPhosphorNames[i];
}

// Controls that change how the tube looks: touching one makes the CRT model "Custom".
bool IsLookControl(int id) {
    return id == W_SCAN || id == W_MASK || id == W_MASKSIZE || id == W_MASKSTR || id == W_HIGHLIGHT || id == W_MASK_SOFT || id == W_GLOW ||
           id == W_CABLE || id == W_RING || id == W_BLUR || id == W_GAMMA || id == W_TEMP || id == W_SAT || id == W_PHOS ||
           id == W_BRIGHT;   // not the tube and bezel: they are kept apart from the model's look
}

// ---------------------------------------------------------------- layout

struct GameRow {
    std::wstring path;   // empty for the defaults row
    std::wstring name;
};

std::vector<GameRow> Rows() {
    std::vector<GameRow> rows;
    rows.push_back({L"", L"Default settings"});
    for (const auto& e : g_games.Distinct()) rows.push_back({e.path, e.name.empty() ? GameName(e.path, L"") : e.name});
    return rows;
}

// The Vulkan warning, 10 lower on the Games tab: its buttons end where the other tabs have the footer.
float BannerY() { return kFooterBase + (g_tab == 0 ? 10 : 0); }
float FooterY() { return kFooterBase + ((g_foreign.empty() && g_loaderError.empty()) ? 0 : kBannerH + 8); }
float ContentHeight() { return FooterY() + 44; }

RECT ListRect() { return Rc(kMargin, kListY, kWidth - 2 * kMargin, kRowH * kVisibleRows); }
RECT VidListRect() { return Rc(kMargin, kVidListY, kWidth - 2 * kMargin, kRowH * kVisibleVidRows); }

const Widget* Find(int id);

RECT GripRect() {
    RECT c;
    GetClientRect(g_hwnd, &c);
    return RECT{c.right - Px(kGrip), c.bottom - Px(kGrip), c.right, c.bottom};
}

// Labels that belong to a control: hovering one shows the control's tooltip, clicking one flips a switch. A name is
// drawn there too (PaintNames).
struct LabelZone {
    RECT rc;
    int id;
    const wchar_t* name;
};
std::vector<LabelZone> g_labels;
void AddLabel(float x, float y, float w, float h, int id, const wchar_t* name = nullptr) { g_labels.push_back({Rc(x, y, w, h), id, name}); }

// The selected row of the game list (0 = default settings, -1 = a running game that isn't listed).
int SelectedRow() {
    if (IsDefaults()) return 0;
    const auto rows = Rows();
    for (int i = 1; i < (int)rows.size(); ++i)   // games can share a file name
        if (_wcsicmp(rows[i].path.c_str(), g_sectionPath.c_str()) == 0) return i;
    for (int i = 1; i < (int)rows.size(); ++i)
        if (Utf8ToWide(SectionProgram(WideToUtf8(g_section))) == SectionFor(rows[i].path)) return i;
    return -1;
}

// Model list order: the five tubes, then Custom.
const int kModelOrder[] = {kModelPvm, kModelBvm, kModelTrinitron, kModelConsumer, kModelArcade, kModelPc, kModelCustom};
constexpr int kModelSlots = 7, kCustomSlot = kModelSlots - 1;   // Custom last, set apart by a line above and below
float ModelRowTop(int slot) { return kModelRowY + slot * kModelRowH + (slot == kCustomSlot ? 10 : 0); }

// Tabs: g_tab 0 Games, 1 CRT filter, 2 Options, 3 About, 4 Videos. Videos sits after Games and shows only while
// Options > "Videos tab" is on (0.16).
constexpr int kTabVideos = 4;
std::vector<int> VisibleTabs() { return g_videosOn ? std::vector<int>{0, kTabVideos, 1, 2, 3} : std::vector<int>{0, 1, 2, 3}; }
int TabWidget(int tab) { return tab == kTabVideos ? W_TAB_VIDEOS : W_TAB_GAMES + tab; }
const wchar_t* TabName(int tab) {
    static const wchar_t* names[] = {L"Games", L"CRT filter", L"Options", L"About", L"Videos"};
    return names[tab];
}
float TabWidth(int tab) {
    static const float widths[] = {80, 100, 88, 76, 84};
    return widths[tab];
}

// The guide on GitHub (docs/GUIDE.md): the headings there are the tabs' names.
std::wstring GuideUrl(int tab) {
    static const wchar_t* sections[] = {L"games", L"crt-filter", L"options", L"about", L"videos"};
    return std::wstring(L"https://github.com/" PHOSPHOR_REPO L"/blob/main/docs/GUIDE.md#") + sections[tab];
}

struct PresetSuggestion {
    bool show = false;
    std::wstring text;      // "Suggested for Sega Genesis: Genesis, composite"
    std::wstring section;   // where Try it puts the preset
    int preset = -1;        // index in Presets(); -1: not downloaded yet ("Get it")
};
PresetSuggestion CurrentSuggestion(const CardView& card);
constexpr float kSuggestNotW = 64, kSuggestTryW = 56;   // "Not now" and "Try it" / "Get it" links

constexpr float kHiddenLinkW = 160;
constexpr float kCardCtrlW = 144;
constexpr float kCardCtrlX = kWidth - kMargin - kPad - kCardCtrlW;   // Games and Videos, the top card: its switches and buttons start here

void LayoutGames() {
    const CardView card = BuildCard();
    if (card.toggleVisible) {
        Widget w{W_GAME_TOGGLE, kSwitch, Rc(kCardCtrlX, kCardY + 16, 44, 24)};
        w.enabled = card.toggleEnabled;
        g_widgets.push_back(w);
        AddLabel(kCardCtrlX - 14 - 96, kCardY + 12, 96, 32, W_GAME_TOGGLE);
        if (g_hasCurrent && g_games.Contains(g_current.path))
            g_widgets.push_back({W_OPEN_CRT, kButton, Rc(kCardCtrlX, kCardY + kCardH - 16 - kButtonH, kCardCtrlW, kButtonH)});
        else if (g_hasCurrent)   // 0.31: the program shown isn't a game: never show it again
            g_widgets.push_back({W_NOT_GAME, kButton, Rc(kCardCtrlX, kCardY + kCardH - 16 - kButtonH, kCardCtrlW, kButtonH)});
        // 0.38: the suggested preset's links, at the right end of the line under the status
        if (CurrentSuggestion(card).show) {
            const float right = kWidth - kMargin - kPad - 156;
            g_widgets.push_back({W_SUGGEST_NOT, kLink, Rc(right - kSuggestNotW, kCardY + 80, kSuggestNotW, 24)});
            g_widgets.push_back({W_SUGGEST_TRY, kLink, Rc(right - kSuggestNotW - 8 - kSuggestTryW, kCardY + 80, kSuggestTryW, 24)});
        }
    }
    if (!g_hidden.path.empty())
        g_widgets.push_back({W_NOT_GAME, kButton, Rc(kCardCtrlX, kCardY + kCardH - 16 - kButtonH, kCardCtrlW, kButtonH)});
    if (!g_notGames.empty()) g_widgets.push_back({W_HIDDEN, kLink, Rc(kWidth - kMargin - 88 - 16 - kHiddenLinkW, kListLabelY - 6, kHiddenLinkW, 26)});
    g_widgets.push_back({W_REPORT, kLink, Rc(kWidth - kMargin - 88, kListLabelY - 6, 88, 26)});
    const auto rows = Rows();
    const int maxScroll = std::max(0, (int)rows.size() - kVisibleRows);
    g_listScroll = std::clamp(g_listScroll, 0, maxScroll);
    for (int i = 0; i < kVisibleRows && i + g_listScroll < (int)rows.size(); ++i)
        g_widgets.push_back({W_ROW + i + g_listScroll, kRow, Rc(kMargin, kListY + i * kRowH, kWidth - 2 * kMargin, kRowH)});
    // Three buttons for the games and two for Phosphor, each group half of the row and its buttons equally wide.
    constexpr float half = (kWidth - 2 * kMargin - 16) / 2, third = (half - 2 * 8) / 3, two = (half - 8) / 2, right = kMargin + half + 16;
    g_widgets.push_back({W_ADD, kButton, Rc(kMargin, kGameButtonsY, third, kButtonH)});
    Widget remove{W_REMOVE_SEL, kButton, Rc(kMargin + third + 8, kGameButtonsY, third, kButtonH)};
    remove.enabled = SelectedRow() > 0;
    g_widgets.push_back(remove);
    g_widgets.push_back({W_EDIT, kButton, Rc(kMargin + 2 * (third + 8), kGameButtonsY, third, kButtonH)});
    Widget update{W_UPD_CHECK, kButton, Rc(right, kGameButtonsY, two, kButtonH)};
    update.enabled = g_updState == kUpdIdle;
    g_widgets.push_back(update);
    g_widgets.push_back({W_BROWSE, kButton, Rc(right + two + 8, kGameButtonsY, two, kButtonH)});
}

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

// ---- CRT model sample picture (0.18)

int ShownModel();
bool UndoShown() { return g_undo.on && g_undo.section == g_section && ShownModel() == g_edit.model; }
float UndoLinkW() { return 48; }

std::map<std::wstring, GameTypeBefore> g_gameTypeBefore;   // per section
void PickResolution(Settings& s, int m) {
    if (m != kModelCustom && !IsVideoSection()) ModelResolution(s, m, g_gameTypeBefore[g_section]);
}

// The settings a model's sample shows: the values in use for the selected model; for another model, the values
// picking it would give (Custom: the custom values it would bring back).
Settings SampleSettings(int m) {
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

const SampleBitmap* SampleFor(int m, int w, int h, int insetW) {
    const Settings s = SampleSettings(m);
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

constexpr float kFindW = 76;   // "Find" beside Resolution
bool FindShown() { return SelectedIsLive() && !IsShared() && g_lastStatus.output == 1 && g_lastStatus.filterOn; }

void LayoutFilter() {
    g_widgets.push_back({W_GAME_PICK, kDropdown, Rc(kMargin + 92, kCtxY, kGamePickW, kCtxH)});
    g_widgets.push_back({W_PICK_OVER, kButton, Rc(kPickOverX, kCtxY, kPickOverW, kCtxH)});
    g_widgets.push_back({W_FILTER, kSwitch, Rc(kWidth - kMargin - 28 - 8 - 44, kCtxY + 6, 44, 24)});
    AddLabel(kWidth - kMargin - 28 - 8 - 44 - 14 - 28, kCtxY, 28, kCtxH, W_FILTER, L"Filter");
    for (int slot = 0; slot < kModelSlots; ++slot)
        g_widgets.push_back({W_MODEL_ROW + kModelOrder[slot], kModelRow,
                             Rc(kModelX + 8, ModelRowTop(slot), kModelW - 16, kModelRowH)});
    // Undo after picking a model: a link at the right of the name line, while no other model is being pointed at.
    if (UndoShown()) {
        const float w = UndoLinkW();
        g_widgets.push_back({W_MODEL_UNDO, kLink, Rc(kModelX + kModelW - kPad - w, kModelInfoY - 3, w, 26)});
    }
    AddLabel(kModelX + kPad, kSampleY, kModelW - 2 * kPad, kSampleH, W_MODEL_SAMPLE);
    // Presets (0.20): a menu link at the right of the card's title.
    g_widgets.push_back({W_PRESETS, kLink, Rc(kModelX + kModelW - kPad - kPresetsLinkW, kPanelY + 10, kPresetsLinkW, 26)});
    // The model's tube and bezel: a switch at the foot of the model card (off: a model never changes them).
    g_widgets.push_back({W_MODEL_SHAPE, kSwitch, Rc(kModelX + kPad + 108, kModelShapeY + 8, 44, 24)});
    AddLabel(kModelX + kPad, kModelShapeY, 100, 40, W_MODEL_SHAPE, L"Tube and bezel");
    {
        Widget w{W_PAGE, kSegmented, Rc(kSetLabelX, kPanelY + 12, kSetW - 2 * kPad, 32)};
        w.segments = kPageCount;
        g_widgets.push_back(w);
    }
    float y = kSetRowsY;
    for (const RowDef& r : kPages[g_page]) {
        if (!r.id) break;
        if (!RowShown(r.id)) continue;
        const float h = r.kind == kSwitch ? 24 : 32;
        const bool find = r.id == W_LINES && FindShown();
        const float w = r.kind == kSwitch ? 44 : r.kind == kSlider ? kSliderW : find ? kSetCtrlW - 8 - kFindW : kSetCtrlW;
        Widget wd{r.id, r.kind, Rc(kSetCtrlX, y + (kSetRowH - h) / 2, w, h)};
        wd.segments = r.segments;
        g_widgets.push_back(wd);
        if (find) {
            Widget b{W_FIND, kButton, Rc(kSetCtrlX + w + 8, y + (kSetRowH - kButtonH) / 2, kFindW, kButtonH)};
            b.enabled = !g_find.id || g_find.waiting;   // waiting: a press asks again
            g_widgets.push_back(b);
        }
        AddLabel(kSetLabelX, y, kSetCtrlX - kSetLabelX - 8, kSetRowH, r.id, r.label);
        y += kSetRowH;
    }
    // 0.31: "Reset page", right-aligned under the last row (above the footer's line).
    const float right = kSetX + kSetW - kPad;
    g_widgets.push_back({W_PAGE_RESET, kLink, Rc(right - kPageResetW, kSetRowsY + kPageRows * kSetRowH - 2, kPageResetW, 22)});
    // Card footer: a note on the left, actions on the right. A game without its own settings always shows Discard
    // next to Save (0.31; dimmed while there is nothing to discard).
    if (IsShared() || g_hasProfile) {
        g_widgets.push_back({W_RESET, kButton, Rc(right - 156, kSetActionsY, 156, kButtonH)});
    } else {
        constexpr float two = (kSetCtrlW - 8) / 2;   // both in the column of the controls above
        g_widgets.push_back({W_SAVE, kButton, Rc(right - two, kSetActionsY, two, kButtonH)});
        Widget discard{W_RESET, kButton, Rc(kSetCtrlX, kSetActionsY, two, kButtonH)};
        discard.enabled = Pending(g_section) != nullptr;
        g_widgets.push_back(discard);
    }
}

// Options: General and In-game shortcuts on top, Appearance and Game profiles under them.
// In each card the controls start in one column, right after its longest name (EeK, 2026-12-29).
constexpr float kUpperCardH = 308;      // General
// Options, General: five rows, six in Experimental builds ("DirectX 8 and older").
constexpr float kOptRowH = kExperimentalBuild ? 36 : 40;
constexpr float kOptRowsY = kExperimentalBuild ? 100 : 111;   // level with the shortcuts beside them, when there is room
// The top of a row, or of a control of that height in its middle.
constexpr float OptRowY(int row, float h = kOptRowH) { return kOptRowsY + row * kOptRowH + (kOptRowH - h) / 2; }
constexpr int kOptStartupRow = kExperimentalBuild ? 4 : 3;
constexpr float kOptCtrlX = 134, kKeyCtrlX = 120, kLookCtrlX = 66;   // the columns, from a card's left edge inside: General, In-game shortcuts, Appearance
constexpr float kKeyRowsY = 110, kKeyRowH = 36, kKeyBoxH = 28;     // Options, the in-game shortcuts: 8 between the boxes
constexpr float kKeyCardH = kKeyRowsY - 60 + kHotkeyCount * kKeyRowH + 8;   // In-game shortcuts
constexpr float kLowerY = 60 + kUpperCardH + 12;    // Appearance
constexpr float kLowerCardH = 168, kLowerRowsY = kLowerY + 40;
constexpr float kProfY = 60 + kKeyCardH + 12, kProfCardH = kLowerY + kLowerCardH - kProfY;   // Game profiles, down to where Appearance ends
void LayoutOptions() {
    constexpr float lx = kLeftX + kPad, rx = kRightX + kPad, cw = kColW - 2 * kPad;
    auto onOff = [&](int id, int row, const wchar_t* name) {
        g_widgets.push_back({id, kSwitch, Rc(lx + kOptCtrlX, OptRowY(row, 24), 44, 24)});
        AddLabel(lx, OptRowY(row), kOptCtrlX - 8, kOptRowH, id, name);
    };
    onOff(W_OPT_CLOSE, 0, L"Close to tray");
    onOff(W_OPT_OLED, 1, L"OLED pixel shift");
    onOff(W_OPT_VIDEOS, 2, L"Videos tab");
    if (kExperimentalBuild) onOff(W_OPT_OLDGAMES, 3, L"DirectX 8 and older");
    // Last, so that "Start in the tray", shown while Start with Windows is on, moves no other row.
    onOff(W_OPT_STARTUP, kOptStartupRow, L"Start with Windows");
    if (StartsWithWindows()) {   // an option of the switch above it: a check box
        g_widgets.push_back({W_OPT_TRAYSTART, kCheck, Rc(lx + 24, OptRowY(kOptStartupRow + 1, 18), 18, 18)});
        AddLabel(lx + 24 + 18 + 8, OptRowY(kOptStartupRow + 1), 120, kOptRowH, W_OPT_TRAYSTART, L"Start in the tray");
    }

    // Nine shortcuts, rows kKeyRowH apart; Reset is a link on the heading's line.
    for (int i = 0; i < kHotkeyCount; ++i) {
        g_widgets.push_back({kHotkeyIds[i], kKeyBox, Rc(rx + kKeyCtrlX, kKeyRowsY + i * kKeyRowH + (kKeyRowH - kKeyBoxH) / 2, cw - kKeyCtrlX, kKeyBoxH)});
        AddLabel(rx, kKeyRowsY + i * kKeyRowH, kKeyCtrlX - 8, kKeyRowH, kHotkeyIds[i], HotkeyLabel(kHotkeyIds[i]));
    }
    g_widgets.push_back({W_KEY_RESET, kLink, Rc(rx + cw - 136, 68, 136, 28)});

    Widget theme{W_OPT_THEME, kSegmented, Rc(lx + kLookCtrlX, kLowerRowsY, cw - kLookCtrlX, kButtonH)};
    theme.segments = 3;
    g_widgets.push_back(theme);
    AddLabel(lx, kLowerRowsY, kLookCtrlX - 8, kButtonH, W_OPT_THEME, L"Theme");
    g_widgets.push_back({W_OPT_TEXTSIZE, kSlider, Rc(lx + kLookCtrlX, kLowerRowsY + 40, cw - kLookCtrlX - 52, kButtonH)});
    AddLabel(lx, kLowerRowsY + 40, kLookCtrlX - 8, kButtonH, W_OPT_TEXTSIZE, L"Text size");
    g_widgets.push_back({W_WIN_RESET, kButton, Rc(lx + kLookCtrlX, kLowerRowsY + 80, cw - kLookCtrlX, kButtonH)});   // 0.12
    AddLabel(lx, kLowerRowsY + 80, kLookCtrlX - 8, kButtonH, W_WIN_RESET, L"Window");

    g_widgets.push_back({W_PROF_OPEN, kButton, Rc(rx, kProfY + 46, (cw - 8) / 2, kButtonH)});
    g_widgets.push_back({W_PROF_CHANGE, kButton, Rc(rx + (cw + 8) / 2, kProfY + 46, (cw - 8) / 2, kButtonH)});
    g_widgets.push_back({W_UNINSTALL, kButton, Rc(kWidth - kMargin - kUninstallW, FooterY() + 6, kUninstallW, kButtonH)});
}

constexpr const wchar_t* kSupportUrl = L"https://ko-fi.com/eek9x";
constexpr const wchar_t* kSourceUrl = L"https://github.com/" PHOSPHOR_REPO;

// About: who made Phosphor and the credits on the left, updates on the right.
constexpr float kAboutH = 250;
constexpr float kCreditsY = 60 + kAboutH - 44;      // the line that opens the credits
constexpr float kCreditsH = 76;                     // what opening them adds to the card
void LayoutAbout() {
    const float cw = kColW - 2 * kPad;
    g_widgets.push_back({W_SOURCE, kLink, Rc(kLeftX + kPad, 152, 92, 26)});
    g_widgets.push_back({W_LICENSE, kLink, Rc(kLeftX + kPad + 100, 152, 60, 26)});
    g_widgets.push_back({W_SUPPORT, kButton, Rc(kLeftX + kPad, 196, 180, kButtonH)});
    g_widgets.push_back({W_CREDITS, kLink, Rc(kLeftX + kPad, kCreditsY + 4, cw, 32)});
    if (g_creditsOpen) g_widgets.push_back({W_NOTICES, kLink, Rc(kLeftX + kPad, kCreditsY + 82, 140, 26)});
    Widget ch{W_UPD_CHANNEL, kSegmented, Rc(kRightX + kPad + 114, 108, cw - 114, kButtonH)};
    ch.segments = 2;
    ch.enabled = g_updState == kUpdIdle;
    g_widgets.push_back(ch);
    AddLabel(kRightX + kPad, 108, 106, kButtonH, W_UPD_CHANNEL, L"Update channel");
    g_widgets.push_back({W_UPD_AUTO, kSwitch, Rc(kRightX + kPad + 114, 156, 44, 24)});
    AddLabel(kRightX + kPad, 148, 106, 40, W_UPD_AUTO, L"Check at startup");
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
struct PlayerRow {
    std::wstring path, name, detail;
    int button;   // W_VID_REMOVE + i or W_VID_SUGGEST + i
};
std::vector<PlayerRow> PlayerRows() {
    std::vector<PlayerRow> rows;
    const auto listed = g_players.Distinct();
    for (int i = 0; i < (int)listed.size(); ++i)
        rows.push_back({listed[i].path, listed[i].name.empty() ? Stem(listed[i].path) : listed[i].name, FileName(listed[i].path),
                        W_VID_REMOVE + i});
    const auto screen = g_screenApps.Distinct();   // 0.22: after the players, in the same Remove range
    for (int i = 0; i < (int)screen.size(); ++i)
        rows.push_back({screen[i].path, screen[i].name.empty() ? Stem(screen[i].path) : screen[i].name,
                        g_screenOn ? L"Full screen only" : L"Full screen only \u00b7 its switch is off",
                        W_VID_REMOVE + (int)listed.size() + i});
    for (int i = 0; i < (int)g_suggest.size(); ++i) {
        const Suggestion& g = g_suggest[i];
        const wchar_t* detail = g.screen ? (g.store ? L"Suggested \u00b7 full screen only \u00b7 comes with Windows"
                                                    : L"Suggested \u00b7 full screen only \u00b7 installed")
                                         : g.running ? L"Suggested \u00b7 open now" : L"Suggested \u00b7 installed";
        rows.push_back({g.path, g.name, detail, W_VID_SUGGEST + i});
    }
    return rows;
}

// The Videos tab's top card: three rows on the right, names first, controls in one column.
constexpr float kVidNameX = kCardCtrlX - 14 - 118;
constexpr float VidRowY(int row) { return kCardY + 18 + row * 40; }   // each 32 high

void LayoutVideos() {
    g_widgets.push_back({W_VID_ON, kSwitch, Rc(kCardCtrlX, VidRowY(0) + 4, 44, 24)});
    AddLabel(kVidNameX, VidRowY(0), 124, 32, W_VID_ON, L"Video players");
    g_widgets.push_back({W_VID_SCREEN, kSwitch, Rc(kCardCtrlX, VidRowY(1) + 4, 44, 24)});
    AddLabel(kVidNameX, VidRowY(1), 124, 32, W_VID_SCREEN, L"Browsers and apps");
    g_widgets.push_back({W_VID_LOOK, kButton, Rc(kCardCtrlX, VidRowY(2), kCardCtrlW, kButtonH)});
    AddLabel(kVidNameX, VidRowY(2), 124, 32, W_VID_LOOK, L"Video look");
    const auto rows = PlayerRows();
    g_vidScroll = std::clamp(g_vidScroll, 0, std::max(0, (int)rows.size() - kVisibleVidRows));
    for (int i = 0; i < kVisibleVidRows && i + g_vidScroll < (int)rows.size(); ++i)
        g_widgets.push_back({rows[i + g_vidScroll].button, kButton,
                             Rc(kWidth - kMargin - kPad - 88, kVidListY + i * kRowH + (kRowH - kButtonH) / 2, 88, kButtonH)});
    g_widgets.push_back({W_VID_ADD, kButton, Rc(kMargin, kVidButtonsY, (kWidth - 2 * kMargin - 8) / 2, kButtonH)});
    g_widgets.push_back({W_VID_MPV, kButton, Rc((kWidth + 8) / 2, kVidButtonsY, (kWidth - 2 * kMargin - 8) / 2, kButtonH)});
}

#ifdef PHOSPHOR_LAYOUT_CHECK
const wchar_t* TipText(int id);
#endif
void Layout() {
    g_widgets.clear();
    g_labels.clear();
    float tabX = 16;
    for (int t : VisibleTabs()) {
        g_widgets.push_back({TabWidget(t), kTab, Rc(tabX, 0, TabWidth(t), kNavH)});
        tabX += TabWidth(t) + 4;
    }
    g_widgets.push_back({W_GUIDE, kTab, Rc(kWidth - kMargin - 52, 0, 52, kNavH)});   // kTab: it stays in place when the page scrolls
    if (g_tab == 0) LayoutGames();
    else if (g_tab == 1) LayoutFilter();
    else if (g_tab == 2) LayoutOptions();
    else if (g_tab == kTabVideos) LayoutVideos();
    else LayoutAbout();
    if (g_focus != W_NONE && !Find(g_focus)) g_focus = TabWidget(g_tab);   // the focused control went away
#ifdef PHOSPHOR_LAYOUT_CHECK   // tests/text_check.h
    std::vector<RECT> boxes;
    for (const auto& w : g_widgets) {
        if (w.kind == kSegmented || w.kind == kButton || w.kind == kKeyBox || w.kind == kDropdown) boxes.push_back(w.rc);
        if (const wchar_t* tip = TipText(w.id)) CheckWords(tip, 20, L"a tooltip");
    }
    const std::wstring where = L"tab " + std::to_wstring(g_tab);
    CheckGaps(boxes, g_scale, where);
    boxes.clear();
    for (const auto& w : g_widgets)
        if (w.kind == kButton) boxes.push_back(w.rc);
    CheckButtonRow(boxes, g_scale, where);
    std::vector<NamedControl> named;
    for (const auto& l : g_labels) {
        const Widget* w = l.name ? Find(l.id) : nullptr;
        if (!w || w->kind == kCheck) continue;   // a check box comes before its name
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

const Widget* Find(int id) {
    for (const auto& w : g_widgets)
        if (w.id == id) return &w;
    return nullptr;
}

int HitTest(int x, int y) {
    // Remove buttons sit on top of their rows: check them first.
    for (const auto& w : g_widgets)
        if (w.kind == kRemove && Inside(w.rc, x, y)) return w.id;
    for (const auto& w : g_widgets)
        if (w.kind != kRemove && Inside(w.rc, x, y)) return w.id;
    return W_NONE;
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

void DrawSwitch(gp::Graphics& g, const Widget& w, bool on) {
    const RECT& r = w.rc;
    const float h = (float)(r.bottom - r.top);
    COLORREF fill = on ? col::accentFill : (Hot(w.id) ? col::hover : col::surface);
    COLORREF border = on ? col::accentFill : col::border;
    if (!w.enabled) fill = col::surface, border = col::divider;
    FillRound(g, r, h / 2, fill, border);
    const float knob = h / 2 - 4 * g_scale;
    const float cx = on ? r.right - h / 2 : r.left + h / 2;
    FillCircle(g, cx, r.top + h / 2, knob, !w.enabled ? col::disabled : on ? col::onAccent : col::muted);
}

// One choice of a segmented control. All equally wide, but Theme's "Match Windows" gets half of its narrow row.
RECT SegmentRect(const Widget& w, int i) {
    auto edge = [&](int k) {
        const float part = w.id == W_OPT_THEME ? (k == 3 ? 1 : k / 4.f) : (float)k / w.segments;
        return w.rc.left + (LONG)std::lround((w.rc.right - w.rc.left) * part);
    };
    return RECT{edge(i), w.rc.top, edge(i + 1), w.rc.bottom};
}

void DrawSegmentedShapes(gp::Graphics& g, const Widget& w, int selected) {
    FillRound(g, w.rc, 6 * g_scale, col::surface, w.enabled ? col::border : col::divider);
    const int n = w.segments;
    POINT cursor;
    GetCursorPos(&cursor);
    ScreenToClient(g_hwnd, &cursor);
    cursor.y = PageY(cursor.y);
    for (int i = 0; i < n; ++i) {
        const RECT s = SegmentRect(w, i);
        if (i == selected) {
            RECT in{s.left + Px(3), s.top + Px(3), s.right - Px(3), s.bottom - Px(3)};
            FillRound(g, in, 4 * g_scale, w.enabled ? col::accentFill : col::selected);
        } else if (w.enabled && g_hover == w.id && Inside(s, cursor.x, cursor.y)) {
            RECT in{s.left + Px(3), s.top + Px(3), s.right - Px(3), s.bottom - Px(3)};
            FillRound(g, in, 4 * g_scale, col::hover);
        }
    }
}

void DrawSegmentedText(HDC dc, const Widget& w, const wchar_t* const* labels, int selected) {
    for (int i = 0; i < w.segments; ++i) {
        const RECT s = SegmentRect(w, i);
        Text(dc, labels[i], s, i == selected ? g_fontStrong : g_fontBody,
             !w.enabled ? col::disabled : i == selected ? col::onAccent : col::text, kLine | DT_CENTER);
    }
}

float SliderFraction(const SliderDef& s) { return std::clamp((g_edit.*s.field - s.lo) / (s.hi - s.lo), 0.f, 1.f); }

void DrawSliderShapes(gp::Graphics& g, const Widget& w, const SliderDef& s) {
    const float cy = (w.rc.top + w.rc.bottom) / 2.f;
    const float r = 8 * g_scale;
    const float x0 = w.rc.left + r, x1 = w.rc.right - r;
    const float x = x0 + (x1 - x0) * SliderFraction(s);
    const float th = 4 * g_scale;
    RECT track{w.rc.left, (int)(cy - th / 2), w.rc.right, (int)(cy + th / 2 + 0.5f)};   // from edge to edge, like the boxes above
    FillRound(g, track, th / 2, col::border);
    RECT fill{track.left, track.top, (int)x, track.bottom};
    if (fill.right > fill.left) FillRound(g, fill, th / 2, col::accent);
    const bool hot = g_hover == w.id || g_dragSlider == w.id;
    const float tr = hot ? r + g_scale : r;
    FillCircle(g, x, cy, tr, col::border);
    FillCircle(g, x, cy, tr - 1.5f * g_scale, RGB(255, 255, 255));
}

// The stop shown: the one being dragged to, else the saved one.
int TextSizeShown() { return g_textPreview >= 0 ? g_textPreview : TextSizeIndex(); }

// Text size: a plain track (accent up to the thumb, no dots at the 5 stops) and a thumb on the chosen stop.
// 100% scale: 4 px track, 20 px thumb around a 12 px accent center.
constexpr float kTextThumbR = 10.f;
void DrawTextSizeSlider(gp::Graphics& g, const Widget& w) {
    const float cy = (w.rc.top + w.rc.bottom) / 2.f;
    const float r = kTextThumbR * g_scale;
    const float x0 = w.rc.left + r, x1 = w.rc.right - r;
    const int idx = TextSizeShown();
    const float x = x0 + (x1 - x0) * idx / (kTextSizeCount - 1);
    const float th = 4 * g_scale;
    RECT track{w.rc.left, (int)(cy - th / 2), w.rc.right, (int)(cy + th / 2 + 0.5f)};   // from edge to edge, like the boxes above
    FillRound(g, track, th / 2, col::border);
    RECT fill{track.left, track.top, (int)x, track.bottom};
    if (fill.right > fill.left) FillRound(g, fill, th / 2, col::accent);
    const bool hot = g_hover == w.id || g_dragSlider == w.id;
    const float tr = hot ? r + g_scale : r;
    FillCircle(g, x, cy, tr, col::border);
    FillCircle(g, x, cy, tr - 1.5f * g_scale, col::surface);
    FillCircle(g, x, cy, 6.f * g_scale, col::accent);
}

std::wstring SliderValueText(const SliderDef& s) {
    wchar_t buf[16];
    const float v = g_edit.*s.field;
    if (s.format == kDecimal) std::swprintf(buf, 16, L"%.2f", v);
    else if (s.format == kKelvin) std::swprintf(buf, 16, L"%d K", (int)std::lround(v));
    else if (s.format == kNits) std::swprintf(buf, 16, L"%d nits", (int)std::lround(v));
    else std::swprintf(buf, 16, L"%d%%", (int)std::lround(v * 100.f));
    return buf;
}

// The game whose settings the CRT filter tab shows is the one running now.
bool SelectedIsRunning() { return g_hasCurrent && _wcsicmp(g_sectionPath.c_str(), g_current.path.c_str()) == 0; }

void DrawButtonShape(gp::Graphics& g, const Widget& w, bool primary) {
    COLORREF fill = g_pressed == w.id ? col::pressed : Hot(w.id) ? col::hover : col::surface;
    if (primary) fill = g_pressed == w.id ? RGB(30, 96, 176) : Hot(w.id) ? RGB(46, 128, 222) : col::accentFill;
    if (!w.enabled) fill = col::surface;
    FillRound(g, w.rc, 6 * g_scale, fill, primary && w.enabled ? fill : w.enabled ? col::border : col::divider);
}

std::wstring HotkeyText(unsigned code) {
    std::string n = HotkeyName(code);
    return n.empty() ? std::wstring(L"None") : Utf8ToWide(n);
}

// The path with its middle replaced by "..." when it doesn't fit.
std::wstring FitPath(HDC dc, const std::wstring& path, int width) {
    SIZE sz;
    GetTextExtentPoint32W(dc, path.c_str(), (int)path.size(), &sz);
    if (sz.cx <= width) return path;
    for (size_t cut = 4; cut < path.size(); ++cut) {
        const size_t keepL = (path.size() - cut) / 2, keepR = path.size() - cut - keepL;
        std::wstring t = path.substr(0, keepL) + L"…" + path.substr(path.size() - keepR);
        GetTextExtentPoint32W(dc, t.c_str(), (int)t.size(), &sz);
        if (sz.cx <= width) return t;
    }
    return L"…";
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

// A card: one step lighter than the page, a hairline border.
void Card(gp::Graphics& g, float x, float y, float w, float h) { FillRound(g, Rc(x, y, w, h), 8 * g_scale, col::surface, col::divider); }

void HLine(gp::Graphics& g, float x0, float x1, float y) {
    gp::Pen pen(Gc(col::divider), std::max(1.f, g_scale));
    g.DrawLine(&pen, (float)Px(x0), (float)Px(y), (float)Px(x1), (float)Px(y));
}

void Heading(HDC dc, const wchar_t* s, float x, float y, float w) { Text(dc, s, Rc(x, y, w, 22), g_fontSection, col::text, kLine); }

// A chevron: down (dropdowns) or right (list rows).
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

void DrawDropdownShape(gp::Graphics& g, const Widget& w) {
    FillRound(g, w.rc, 6 * g_scale, Hot(w.id) || g_pressed == w.id ? col::hover : col::surface, col::border);
    Chevron(g, w.rc.right - 18 * g_scale, (w.rc.top + w.rc.bottom) / 2.f, true, col::text);
}

std::wstring DropdownText(int id);

void DrawDropdownText(HDC dc, const Widget& w) {
    RECT t{w.rc.left + Px(12), w.rc.top, w.rc.right - Px(34), w.rc.bottom};
    Text(dc, DropdownText(w.id), t, g_fontBody, col::text, kLine);
}

// Key caps in the footer: "[Ctrl+F10] Filter on/off   [Ctrl+F6] Hold to compare ...". Unset ones, and those that
// don't fit because the person picked longer keys, are left out.
void PaintKeyHints(HDC dc, gp::Graphics* g, float y) {
    const bool player = g_tab == kTabVideos || (g_tab == 1 && IsVideoSection());
    const wchar_t* where = player ? L"In a player" : L"In a game";
    const unsigned codes[] = {g_hotkeys.settings, g_hotkeys.toggle, g_hotkeys.compare, g_hotkeys.mask, g_hotkeys.reload};
    const wchar_t* names[] = {L"Open settings", L"Filter on/off", L"Hold to compare", L"Next mask", L"Reload settings"};
    int x = Px(kMargin);
    Text(dc, where, RECT{x, Px(y), x + Px(80), Px(y + 32)}, g_fontBody, col::muted, kLine);
    x += TextSize(dc, g_fontBody, where).cx + Px(16);
    for (int i = 0; i < 5; ++i) {
        if (!codes[i]) continue;
        const std::wstring key = HotkeyText(codes[i]);
        const SIZE ks = TextSize(dc, g_fontSmall, key), ns = TextSize(dc, g_fontBody, names[i]);
        RECT cap{x, Px(y + 5), x + ks.cx + Px(14), Px(y + 27)};
        if (cap.right + Px(8) + ns.cx > Px(kWidth - kMargin)) break;
        if (g) FillRound(*g, cap, 4 * g_scale, col::surface, col::border);
        else Text(dc, key, cap, g_fontSmall, col::text, kLine | DT_CENTER);
        x = cap.right + Px(8);
        if (!g) Text(dc, names[i], RECT{x, Px(y), x + ns.cx + Px(2), Px(y + 32)}, g_fontBody, col::muted, kLine);
        x += ns.cx + Px(18);
    }
}

// ---------------------------------------------------------------- Games tab

std::wstring RowSummary(const std::vector<GameRow>& rows, int index) {
    if (index == 0) return L"For games without their own settings";
    if (!g_games.AntiCheatOf(rows[index].path).empty()) return L"Anti-cheat found, filter off";
    const std::wstring sec = SectionFor(rows[index].path);
    for (const auto& [k, v] : g_summaries)
        if (k == sec) return v;
    std::wstring v = L"Uses default settings";
    if (HasProfile(sec)) {
        const Settings st = LoadSettings(WideToUtf8(sec));
        v = std::wstring(ModelName(std::clamp(st.model, 0, kModelCount - 1))) + L" \u00b7 " + ResolutionText(st, false) +
            L" \u00b7 " + (st.enabledAtStart ? L"filter on" : L"filter off");
    }
    g_summaries.push_back({sec, v});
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

// Browse presets, or what the daily check found. The count is what the list shows.
size_t PresetTotal();
std::wstring PresetsButtonText() {
    if (g_presetsNew > 0)
        return (g_presetsOnlyUpdates ? L"Update " : L"Get ") + std::to_wstring(g_presetsNew) + (g_presetsOnlyUpdates ? L" preset" : L" new preset") +
               (g_presetsNew == 1 ? L"" : L"s");
    const size_t n = PresetTotal();
    return n ? L"Browse presets (" + std::to_wstring(n) + L")" : std::wstring(L"Get presets");
}

// A check box: an option under a switch.
void DrawCheck(gp::Graphics& g, const Widget& w, bool on) {
    FillRound(g, w.rc, 4 * g_scale, on ? col::accentFill : Hot(w.id) ? col::hover : col::surface, on ? col::accentFill : col::border);
    if (!on) return;
    gp::Pen pen(Gc(col::onAccent), 2 * g_scale);
    const float x = (float)w.rc.left, y = (float)w.rc.top, s = g_scale;
    const gp::PointF tick[] = {{x + 4.5f * s, y + 9.5f * s}, {x + 7.5f * s, y + 12.5f * s}, {x + 13.5f * s, y + 5.5f * s}};
    g.DrawLines(&pen, tick, 3);
}

bool SwitchOn(int id) {
    switch (id) {
    case W_FILTER: return ShownFilterOn();
    case W_EVEN: return g_edit.evenLines;
    case W_TATE: return g_edit.verticalGame;
    case W_MASK_SOFT: return g_edit.maskSoft;
    case W_DITHER: return g_edit.ditherBlend;
    case W_HDR: return g_edit.hdrOutput;
    case W_MODEL_SHAPE: return g_edit.modelShape;
    case W_OPT_CLOSE: return g_closeToTray;
    case W_OPT_OLED: return g_oledCare;
    case W_OPT_VIDEOS: return g_videosOn;
    case W_OPT_OLDGAMES: return g_oldGames;
    case W_OPT_STARTUP: return StartsWithWindows();
    case W_UPD_AUTO: return AutoCheckEnabled();
    case W_VID_ON: return g_playersOn;
    case W_VID_SCREEN: return g_screenOn;
    default: return false;
    }
}

void PaintSwitches(gp::Graphics& g, const CardView& card) {
    for (const auto& w : g_widgets)
        if (w.kind == kSwitch) DrawSwitch(g, w, w.id == W_GAME_TOGGLE ? card.toggleOn : SwitchOn(w.id));
}

// The names in front of the controls, and On or Off after each switch.
void PaintNames(HDC dc, const CardView& card) {
    for (const auto& l : g_labels)
        if (l.name) Text(dc, l.name, l.rc, g_fontBody, col::text, kLine);
    for (const auto& w : g_widgets)
        if (w.kind == kSwitch)
            Text(dc, (w.id == W_GAME_TOGGLE ? card.toggleOn : SwitchOn(w.id)) ? L"On" : L"Off",
                 RECT{w.rc.right + Px(8), w.rc.top, w.rc.right + Px(36), w.rc.bottom}, g_fontBody, w.enabled ? col::muted : col::disabled, kLine);
}

void PaintGamesShapes(gp::Graphics& g, const CardView& card) {
    Card(g, kMargin, kCardY, kWidth - 2 * kMargin, kCardH);
    if (card.dot != CLR_INVALID) FillCircle(g, Px(kMargin + kPad + 5), Px(kCardY + 16 + 13), 5 * g_scale, card.dot);
    if (const Widget* w = Find(W_OPEN_CRT)) DrawButtonShape(g, *w, false);
    if (const Widget* w = Find(W_NOT_GAME)) DrawButtonShape(g, *w, false);

    const auto rows = Rows();
    const int sel = SelectedRow();
    Card(g, kMargin, kListY, kWidth - 2 * kMargin, kRowH * kVisibleRows);
    for (const auto& w : g_widgets) {
        if (w.kind != kRow) continue;
        const int index = w.id - W_ROW;
        if (index == sel || Hot(w.id)) {
            RECT in{w.rc.left + Px(4), w.rc.top + Px(3), w.rc.right - Px(4), w.rc.bottom - Px(3)};
            FillRound(g, in, 6 * g_scale, index == sel ? col::selected : col::hover);
        }
        if (index == sel) {
            RECT bar{w.rc.left + Px(4), w.rc.top + Px(10), w.rc.left + Px(8), w.rc.bottom - Px(10)};
            FillRound(g, bar, 2 * g_scale, col::accent);
        }
        Chevron(g, w.rc.right - 20 * g_scale, (w.rc.top + w.rc.bottom) / 2.f, false, col::muted);
        if (index == 0 && rows.size() > 1) {
            gp::Pen pen(Gc(col::divider), std::max(1.f, g_scale));
            g.DrawLine(&pen, (float)w.rc.left + Px(12), (float)w.rc.bottom, (float)w.rc.right - Px(12), (float)w.rc.bottom);
        }
    }
    if ((int)rows.size() > kVisibleRows) {   // scroll bar
        const RECT lr = ListRect();
        const float trackH = (float)(lr.bottom - lr.top) - 12 * g_scale;
        const float thumbH = trackH * kVisibleRows / rows.size();
        const float top = lr.top + 6 * g_scale + (trackH - thumbH) * g_listScroll / std::max(1, (int)rows.size() - kVisibleRows);
        RECT bar{lr.right - Px(6), (int)top, lr.right - Px(3), (int)(top + thumbH)};
        FillRound(g, bar, 1.5f * g_scale, col::border);
    }
    // Blue only for something new.
    for (int id : {W_ADD, W_REMOVE_SEL, W_EDIT, W_UPD_CHECK, W_BROWSE})
        if (const Widget* w = Find(id)) DrawButtonShape(g, *w, (id == W_UPD_CHECK && UpdateReady()) || (id == W_BROWSE && g_presetsNew > 0));
}

// A text link in r, underlined on hover and, with focusLine, while it has the focus.
void Link(HDC dc, int id, const RECT& r, const wchar_t* link, bool right, bool focusLine = false) {
    Text(dc, link, r, g_fontBody, col::accent, kLine | (right ? DT_RIGHT : DT_LEFT));
    if (!Hot(id) && !(focusLine && g_focus == id)) return;
    const SIZE sz = TextSize(dc, g_fontBody, link);
    const int base = (r.top + r.bottom) / 2 + sz.cy / 2, w = right ? sz.cx : std::min(sz.cx, r.right - r.left);
    const int x = right ? r.right - w : r.left;
    Fill(dc, RECT{x, base, x + w, base + std::max(1, Px(1))}, col::accent);
}


void PaintGamesText(HDC dc, const CardView& card) {
    const float textX = card.dot != CLR_INVALID ? kMargin + kPad + 18 : kMargin + kPad;
    const float rightEdge = Find(W_GAME_TOGGLE) ? kWidth - kMargin - kPad - 260 : kWidth - kMargin - kPad;
    Text(dc, card.name, Rc(textX, kCardY + 16, rightEdge - textX, 26), g_fontName, col::text, kLine);
    Text(dc, card.detail, Rc(textX, kCardY + 42, rightEdge - textX, 20), g_fontBody, col::muted, kLine);
    const float statusRight = Find(W_OPEN_CRT) || Find(W_NOT_GAME) ? kWidth - kMargin - kPad - 156 : kWidth - kMargin - kPad;
    if (const Widget* tryIt = Find(W_SUGGEST_TRY)) {
        // 0.38: status on one line, the suggestion under it (the links at its right end)
        Text(dc, card.status, Rc(textX, kCardY + 60, statusRight - textX, 20), g_fontBody, card.statusColor,
             kLine | DT_END_ELLIPSIS);
        const PresetSuggestion sug = CurrentSuggestion(card);
        RECT t = Rc(textX, kCardY + 80, 0, 24);
        t.right = tryIt->rc.left - Px(8);
        Text(dc, sug.text, t, g_fontBody, col::text, kLine | DT_END_ELLIPSIS);
        for (const int id : {W_SUGGEST_TRY, W_SUGGEST_NOT}) {
            const Widget* w = Find(id);
            if (!w) continue;
            const wchar_t* link = id == W_SUGGEST_NOT ? L"Not now" : sug.preset < 0 ? L"Get it" : L"Try it";
            Link(dc, id, w->rc, link, true);
        }
    } else {
        Text(dc, card.status, Rc(textX, kCardY + 66, statusRight - textX, 36), g_fontBody, card.statusColor,
             DT_WORDBREAK | DT_END_ELLIPSIS);
    }
    if (Find(W_GAME_TOGGLE))
        Text(dc, L"Use Phosphor", Rc(kCardCtrlX - 14 - 96, kCardY + 12, 96, 32), g_fontStrong,
             card.toggleEnabled ? col::text : col::disabled, kLine | DT_RIGHT);
    if (const Widget* w = Find(W_OPEN_CRT)) Text(dc, L"CRT settings", w->rc, g_fontBody, col::text, kLine | DT_CENTER);
    if (const Widget* w = Find(W_NOT_GAME)) Text(dc, g_hidden.path.empty() ? L"Not a game" : L"Undo", w->rc, g_fontBody, col::text, kLine | DT_CENTER);

    Heading(dc, L"Your games", kMargin, kListLabelY - 4, 300);
    if (const Widget* w = Find(W_HIDDEN))
        Link(dc, W_HIDDEN, w->rc, (L"Hidden programs (" + std::to_wstring(SplitNameList(g_notGames).size()) + L")").c_str(), true);
    if (const Widget* w = Find(W_REPORT)) Link(dc, w->id, w->rc, L"Save report", true, true);
    const auto rows = Rows();
    for (const auto& w : g_widgets) {
        if (w.kind != kRow) continue;
        const int index = w.id - W_ROW;
        const bool running = index > 0 && g_hasCurrent && _wcsicmp(rows[index].path.c_str(), g_current.path.c_str()) == 0;
        RECT name{w.rc.left + Px(16), w.rc.top, w.rc.left + Px(300), w.rc.bottom};
        Text(dc, rows[index].name, name, index == 0 ? g_fontStrong : g_fontBody, col::text, kLine);
        RECT sum{w.rc.left + Px(312), w.rc.top, w.rc.left + Px(536), w.rc.bottom};
        Text(dc, RowSummary(rows, index), sum, g_fontBody, col::muted, kLine);
        if (running) {
            const bool restart = OldFilterInGame() || (!g_statusValid && VulkanLayerPath(g_current));
            RECT st{w.rc.left + Px(540), w.rc.top, w.rc.right - Px(36), w.rc.bottom};
            Text(dc, restart ? L"Restart" : L"Running", st, g_fontBody, restart ? col::warn : g_statusValid ? col::ok : col::muted,
                 kLine | DT_RIGHT);
        }
    }
    if (rows.size() == 1)
        Text(dc, L"No games yet. Start a game, or click Add a game.", Rc(kMargin, kListY + kRowH, kWidth - 2 * kMargin, kRowH * (kVisibleRows - 1)),
             g_fontBody, col::muted, kLine | DT_CENTER);
    if (const Widget* w = Find(W_ADD)) Text(dc, L"Add a game", w->rc, g_fontBody, col::text, kLine | DT_CENTER);
    if (const Widget* w = Find(W_REMOVE_SEL)) Text(dc, L"Remove", w->rc, g_fontBody, w->enabled ? col::text : col::disabled, kLine | DT_CENTER);
    if (const Widget* w = Find(W_UPD_CHECK))
        Text(dc, UpdateButtonText(), w->rc, UpdateReady() ? g_fontStrong : g_fontBody,
             UpdateReady() ? col::onAccent : w->enabled ? col::text : col::disabled, kLine | DT_CENTER);
    if (const Widget* w = Find(W_BROWSE))
        Text(dc, PresetsButtonText(), w->rc, g_presetsNew > 0 ? g_fontStrong : g_fontBody, g_presetsNew > 0 ? col::onAccent : col::text, kLine | DT_CENTER);
    if (const Widget* w = Find(W_EDIT)) Text(dc, L"CRT settings", w->rc, g_fontBody, col::text, kLine | DT_CENTER);
}

// ---------------------------------------------------------------- CRT filter tab

int ShownModel() {   // the description follows the row under the pointer, else the selected model
    if (g_hover >= W_MODEL_ROW && g_hover < W_MODEL_ROW + kModelCount) return g_hover - W_MODEL_ROW;
    return std::clamp(g_edit.model, 0, kModelCount - 1);
}

// The sample picture under the description: actual size on the left, enlarged 4 times on the right, each in a
// thin frame. Drawn once per look (SampleFor), so painting only copies pixels.
void PaintSample(HDC dc, int m) {
    const int x0 = Px(kModelX + kPad), y0 = Px(kSampleY), x1 = Px(kModelX + kModelW - kPad), y1 = Px(kSampleY + kSampleH);
    const int insetW = Px(kSampleInsetW), gap = Px(kSampleGap), h = y1 - y0, mainW = x1 - x0 - insetW - gap;
    if (mainW < 8 || h < 8) return;
    const SampleBitmap* b = SampleFor(m, mainW, h, insetW);
    if (!b) return;
    DrawPixels(dc, x0, y0, mainW, h, b->main);
    DrawPixels(dc, x1 - insetW, y0, insetW, h, b->inset.px);
    const int t = std::max(1, Px(1));
    const RECT inset{x1 - insetW, y0, x1, y1};
    for (const RECT& r : {RECT{x0, y0, x0 + mainW, y1}, inset}) Frame(dc, RECT{r.left - t, r.top - t, r.right + t, r.bottom + t}, t, col::border);
    const SampleInset& in = b->inset;
    DrawInsetMarks(dc, RECT{x0 + in.x, y0 + in.y, x0 + in.x + in.w, y0 + in.y + in.h}, inset, g_fontSmall, g_scale);
}

void PaintFilterShapes(gp::Graphics& g) {
    if (const Widget* w = Find(W_GAME_PICK)) DrawDropdownShape(g, *w);
    if (const Widget* w = Find(W_PICK_OVER)) DrawButtonShape(g, *w, SelectedIsRunning());   // blue while its game runs

    // model card
    Card(g, kModelX, kPanelY, kModelW, kBodyBottom - kPanelY);
    for (const auto& w : g_widgets) {
        if (w.kind != kModelRow) continue;
        const int m = w.id - W_MODEL_ROW;
        const bool sel = g_edit.model == m;
        // pointing at a row: a lighter fill than the selected row's, so only one row looks chosen
        const COLORREF half = RGB((GetRValue(col::surface) + GetRValue(col::hover)) / 2, (GetGValue(col::surface) + GetGValue(col::hover)) / 2,
                                  (GetBValue(col::surface) + GetBValue(col::hover)) / 2);
        if (sel || Hot(w.id)) FillRound(g, w.rc, 6 * g_scale, sel ? col::selected : half);
        if (sel) FillRound(g, RECT{w.rc.left, w.rc.top + Px(6), w.rc.left + Px(3), w.rc.bottom - Px(6)}, 1.5f * g_scale, col::accent);
        const float cx = w.rc.left + 16 * g_scale, cy = (w.rc.top + w.rc.bottom) / 2.f;
        FillCircle(g, cx, cy, 7 * g_scale, sel ? col::accent : col::border);
        FillCircle(g, cx, cy, 5.5f * g_scale, sel ? col::accent : sel ? col::selected : (Hot(w.id) ? col::hover : col::surface));
        if (sel) FillCircle(g, cx, cy, 2.5f * g_scale, col::onAccent);
    }
    if (const Widget* w = Find(W_PRESETS)) {
        Chevron(g, w->rc.right - 6 * g_scale, (w->rc.top + w->rc.bottom) / 2.f + 1 * g_scale, true, col::accent);
    }
    HLine(g, kModelX + kPad, kModelX + kModelW - kPad, ModelRowTop(kCustomSlot) - 5);
    HLine(g, kModelX + kPad, kModelX + kModelW - kPad, ModelRowTop(kCustomSlot) + kModelRowH + 10);
    HLine(g, kModelX + kPad, kModelX + kModelW - kPad, kModelShapeY - 6);

    // settings card
    Card(g, kSetX, kPanelY, kSetW, kBodyBottom - kPanelY);
    if (const Widget* w = Find(W_PAGE)) DrawSegmentedShapes(g, *w, g_page);
    int rows = 0;
    for (const RowDef& r : kPages[g_page]) rows += r.id && RowShown(r.id) ? 1 : 0;
    for (int i = 1; i < rows; ++i) HLine(g, kSetLabelX, kSetX + kSetW - kPad, kSetRowsY + i * kSetRowH);
    HLine(g, kSetLabelX, kSetX + kSetW - kPad, kSetActionsY - 12);
    // a tick at the neutral value of brightness (100%), saturation (100%), white point (6500 K), and the bezel's own
    // width and reflection (100%)
    for (const auto& [id, neutral] : {std::pair<int, float>{W_BRIGHT, 1.0f}, {W_SAT, 1.0f}, {W_TEMP, 6500.f},
                                                     {W_BEZEL_SIZE, 1.0f}, {W_BEZEL_REFL, 1.0f}, {W_HDR_WHITE, 203.f}})
        if (const Widget* w = Find(id))
            if (const SliderDef* s = SliderFor(id)) {
                const float r = 8 * g_scale, x0 = w->rc.left + r, x1 = w->rc.right - r;
                const float x = x0 + (x1 - x0) * (neutral - s->lo) / (s->hi - s->lo), cy = (w->rc.top + w->rc.bottom) / 2.f;
                gp::Pen pen(Gc(col::muted), std::max(1.f, 1.5f * g_scale));
                g.DrawLine(&pen, x, cy - 12 * g_scale, x, cy + 12 * g_scale);
            }
    for (const auto& w : g_widgets) {
        if (const SliderDef* s = SliderFor(w.id)) DrawSliderShapes(g, w, *s);
        else if (w.kind == kSegmented && w.id != W_PAGE && SegmentLabels(w.id)) DrawSegmentedShapes(g, w, SegmentIndex(w.id));
        else if (w.kind == kDropdown && w.id != W_GAME_PICK) DrawDropdownShape(g, w);
    }
    if (const Widget* w = Find(W_RESET)) DrawButtonShape(g, *w, false);
    if (const Widget* w = Find(W_SAVE)) DrawButtonShape(g, *w, true);
    if (const Widget* w = Find(W_FIND)) DrawButtonShape(g, *w, false);
}

struct PresetEntry;
const std::vector<PresetEntry>& Presets();
int ActivePreset();
std::wstring PresetName(int i);
const Preset& PresetAt(int i);

void PaintFilterText(HDC dc) {
    Text(dc, L"Settings for", Rc(kMargin, kCtxY, 88, kCtxH), g_fontBody, col::muted, kLine);
    if (const Widget* w = Find(W_GAME_PICK)) DrawDropdownText(dc, *w);
    if (const Widget* w = Find(W_PICK_OVER))
        Text(dc, L"Pick over the game", w->rc, g_fontStrong, SelectedIsRunning() ? col::onAccent : col::text, kLine | DT_CENTER);

    Heading(dc, L"CRT model", kModelX + kPad, kPanelY + 12, kModelW - 2 * kPad - kPresetsLinkW - 4);
    if (const Widget* w = Find(W_PRESETS)) {   // "Presets" link with a chevron, underlined on hover
        RECT r = w->rc;
        r.right -= Px(16);
        Link(dc, w->id, r, L"Presets", true, true);
    }
    // A saved preset in use shows its name on the Custom row and under the list (0.20).
    const int preset = ActivePreset();
    const std::wstring presetName = preset >= 0 ? PresetName(preset) : std::wstring();
    auto modelLabel = [&](int model) { return model == kModelCustom && preset >= 0 ? presetName : std::wstring(ModelName(model)); };
    for (const auto& w : g_widgets) {
        if (w.kind != kModelRow) continue;
        const int m = w.id - W_MODEL_ROW;
        RECT t{w.rc.left + Px(32), w.rc.top, w.rc.right - Px(8), w.rc.bottom};
        Text(dc, modelLabel(m), t, g_edit.model == m ? g_fontStrong : g_fontBody, col::text, kLine | DT_END_ELLIPSIS);
    }
    const int m = ShownModel();
    const float dx = kModelX + kPad, dw = kModelW - 2 * kPad, dy = kModelInfoY;
    const std::wstring shownName = modelLabel(m);
    Text(dc, shownName, Rc(dx, dy, dw - (Find(W_MODEL_UNDO) ? UndoLinkW() + 8 : 0), 20), g_fontStrong, col::text,
         kLine | DT_END_ELLIPSIS);
    if (m != g_edit.model) {   // pointing at another model: its name, description and sample, but it isn't in use
        const wchar_t* pill = L"Not selected";
        const SIZE sz = TextSize(dc, g_fontStrong, ModelName(m)), ps = TextSize(dc, g_fontSmall, pill);
        RECT tag{Px(dx) + sz.cx + Px(8), Px(dy + 1), Px(dx) + sz.cx + Px(8 + 16) + ps.cx, Px(dy + 19)};
        HPEN pen = CreatePen(PS_SOLID, std::max(1, Px(1)), col::muted);
        HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, tag.left, tag.top, tag.right, tag.bottom, Px(8), Px(8));
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(pen);
        Text(dc, pill, tag, g_fontSmall, col::muted, kLine | DT_CENTER);
    }
    if (const Widget* w = Find(W_MODEL_UNDO)) Link(dc, w->id, w->rc, L"Undo", true, true);
    std::wstring desc = m == kModelCustom ? L"Your own values: change any mask, signal or color setting." : ModelDescription(m);
    if (m == kModelCustom && preset >= 0) {
        desc = Utf8ToWide(PresetAt(preset).description);
        if (desc.empty()) desc = L"Saved preset. Changing a setting switches to Custom.";
    }
    Text(dc, desc, Rc(dx, kModelDescY, dw, kModelDescH), g_fontBody, col::text, DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL);
    PaintSample(dc, m);
    if (const Widget* w = Find(W_PAGE)) DrawSegmentedText(dc, *w, kPageLabels, g_page);
    float y = kSetRowsY;
    for (const RowDef& r : kPages[g_page]) {
        if (!r.id) break;
        if (!RowShown(r.id)) continue;
        if (const SliderDef* s = SliderFor(r.id))
            Text(dc, SliderValueText(*s), Rc(kSetCtrlX + kSliderW + 8, y, kSetCtrlW - kSliderW - 8, kSetRowH), g_fontBody,
                 col::text, kLine | DT_RIGHT);
        y += kSetRowH;
    }
    for (const auto& w : g_widgets) {
        if (w.kind == kSegmented && w.id != W_PAGE && SegmentLabels(w.id)) DrawSegmentedText(dc, w, SegmentLabels(w.id), SegmentIndex(w.id));
        else if (w.kind == kDropdown && w.id != W_GAME_PICK) DrawDropdownText(dc, w);
    }
    const wchar_t* note = IsVideoSection()     ? L"Used by every video player on the Videos tab. Saves automatically."
                          : IsDefaults()       ? L"Used by games without their own settings. Saves automatically."
                          : g_hasProfile       ? L"Saves automatically for this game."
                          : Pending(g_section) ? L"Not saved yet."
                                               : L"Using the default settings.";
    float noteRight = kSetX + kSetW - kPad - 12;
    for (int id : {W_RESET, W_SAVE})
        if (const Widget* w = Find(id)) noteRight = std::min(noteRight, w->rc.left / g_scale - 12);
    Text(dc, note, Rc(kSetLabelX, kSetActionsY - 2, noteRight - kSetLabelX, 36), g_fontSmall,
         Pending(g_section) && !IsDefaults() ? col::warn : col::muted, DT_WORDBREAK);
    if (const Widget* w = Find(W_RESET))
        Text(dc, IsShared() ? L"Factory reset" : g_hasProfile ? L"Use defaults" : L"Discard", w->rc, g_fontBody,
             w->enabled ? col::text : col::disabled, kLine | DT_CENTER);
    if (const Widget* w = Find(W_FIND))
        Text(dc, g_find.id ? L"Looking" : L"Find", w->rc, g_fontBody, w->enabled ? col::text : col::disabled, kLine | DT_CENTER);
    if (const Widget* w = Find(W_PAGE_RESET)) {
        const std::wstring link = std::wstring(L"Reset ") + kPageLabels[g_page];
        Text(dc, link, w->rc, g_fontSmall, col::accent, kLine | DT_RIGHT);
    }
    if (const Widget* w = Find(W_SAVE)) Text(dc, L"Save for this game", w->rc, g_fontStrong, col::onAccent, kLine | DT_CENTER);
}

// ---------------------------------------------------------------- Options tab

void PaintOptionsShapes(gp::Graphics& g) {
    Card(g, kLeftX, 60, kColW, kUpperCardH);
    Card(g, kRightX, 60, kColW, kKeyCardH);
    Card(g, kLeftX, kLowerY, kColW, kLowerCardH);
    Card(g, kRightX, kProfY, kColW, kProfCardH);
    for (const auto& w : g_widgets) {
        switch (w.id) {
        case W_OPT_THEME: DrawSegmentedShapes(g, w, g_theme); break;
        case W_OPT_TEXTSIZE: DrawTextSizeSlider(g, w); break;
        case W_OPT_TRAYSTART: DrawCheck(g, w, g_trayStart); break;
        default:
            if (w.kind == kButton) DrawButtonShape(g, w, false);
            if (w.kind == kKeyBox) {
                const bool cap = g_capture == w.id;
                FillRound(g, w.rc, 6 * g_scale, cap ? col::selected : Hot(w.id) ? col::hover : col::page,
                          cap ? col::accent : col::border);
            }
        }
    }
}

void PaintOptionsText(HDC dc) {
    const float lx = kLeftX + kPad, rx = kRightX + kPad, cw = kColW - 2 * kPad;
    Heading(dc, L"General", lx, 72, cw);
    if (const Widget* w = Find(W_OPT_OLDGAMES))   // after its On or Off
        Text(dc, L"(experimental)", RECT{w->rc.right + Px(10 + 26), w->rc.top, Px(lx + cw), w->rc.bottom}, g_fontBody, col::muted, kLine);

    Heading(dc, L"In-game shortcuts", rx, 72, cw);
    const std::wstring note = !g_captureNote.empty() ? g_captureNote : L"Click a box, then press new keys, or Backspace to clear.";
    Text(dc, note, Rc(rx, 92, cw, 20), g_fontSmall, g_captureNote.empty() ? col::muted : col::warn, kLine);
    for (int i = 0; i < kHotkeyCount; ++i) {
        if (const Widget* w = Find(kHotkeyIds[i])) {
            const bool cap = g_capture == kHotkeyIds[i];
            Text(dc, cap ? L"Press keys" : *HotkeyFor(kHotkeyIds[i]) ? HotkeyText(*HotkeyFor(kHotkeyIds[i])) : L"Not set", w->rc, cap ? g_fontBody : g_fontStrong,
                 col::text, kLine | DT_CENTER);
        }
    }
    if (const Widget* w = Find(W_KEY_RESET)) Link(dc, w->id, w->rc, L"Reset shortcuts", true);

    Heading(dc, L"Appearance", lx, kLowerY + 12, cw);
    if (const Widget* w = Find(W_OPT_THEME)) DrawSegmentedText(dc, *w, kThemeLabels, g_theme);
    if (const Widget* w = Find(W_OPT_TEXTSIZE)) {
        wchar_t buf[16];
        std::swprintf(buf, 16, L"%d%%", kTextSizes[TextSizeShown()]);
        Text(dc, buf, RECT{w->rc.right + Px(8), w->rc.top, Px(lx + cw), w->rc.bottom}, g_fontBody, col::text, kLine | DT_RIGHT);
    }
    if (const Widget* w = Find(W_WIN_RESET)) Text(dc, L"Reset size", w->rc, g_fontBody, col::text, kLine | DT_CENTER);

    Heading(dc, L"Game profiles", rx, kProfY + 12, cw);
    SelectObject(dc, g_fontSmall);
    constexpr float pathX = 112;   // after the heading, on its line
    Text(dc, FitPath(dc, g_screenshotDemo ? std::wstring(L"C:\\Games\\Phosphor\\Profiles") : ProfilesDirW(), Px(cw - pathX)), Rc(rx + pathX, kProfY + 12, cw - pathX, 24), g_fontSmall, col::muted, kLine | DT_RIGHT);
    if (const Widget* w = Find(W_PROF_OPEN)) Text(dc, L"Open folder", w->rc, g_fontBody, col::text, kLine | DT_CENTER);
    if (const Widget* w = Find(W_PROF_CHANGE)) Text(dc, L"Change", w->rc, g_fontBody, col::text, kLine | DT_CENTER);

    Text(dc, IsPortable() ? L"Portable: everything stays in Phosphor's folder." : L"Standard install.",
         Rc(kMargin, FooterY() + 6, kWidth - 2 * kMargin - kUninstallW - 12, kButtonH), g_fontBody, col::muted, kLine);
    if (const Widget* w = Find(W_UNINSTALL)) Text(dc, L"Uninstall", w->rc, g_fontBody, col::bad, kLine | DT_CENTER);
}

// ---------------------------------------------------------------- About tab

void PaintVideosShapes(gp::Graphics& g) {
    Card(g, kMargin, kCardY, kWidth - 2 * kMargin, kVidCardH);
    if (const Widget* w = Find(W_VID_LOOK)) DrawButtonShape(g, *w, false);
    Card(g, kMargin, kVidListY, kWidth - 2 * kMargin, kRowH * kVisibleVidRows);
    const auto rows = PlayerRows();
    const int shown = std::min(kVisibleVidRows, (int)rows.size() - g_vidScroll);
    for (int i = 1; i < shown; ++i) HLine(g, kMargin + 12, kWidth - kMargin - 12, kVidListY + i * kRowH);
    if ((int)rows.size() > kVisibleVidRows) {   // scroll bar
        const RECT lr = VidListRect();
        const float trackH = (float)(lr.bottom - lr.top) - 12 * g_scale;
        const float thumbH = trackH * kVisibleVidRows / rows.size();
        const float top = lr.top + 6 * g_scale + (trackH - thumbH) * g_vidScroll / std::max(1, (int)rows.size() - kVisibleVidRows);
        RECT bar{lr.right - Px(6), (int)top, lr.right - Px(3), (int)(top + thumbH)};
        FillRound(g, bar, 1.5f * g_scale, col::border);
    }
    for (const auto& w : g_widgets)
        if (w.id >= W_VID_REMOVE && w.id < W_VID_SUGGEST + 100) DrawButtonShape(g, w, false);
    if (const Widget* w = Find(W_VID_ADD)) DrawButtonShape(g, *w, true);
    if (const Widget* w = Find(W_VID_MPV)) DrawButtonShape(g, *w, false);
}

void PaintVideosText(HDC dc) {
    const float x = kMargin + kPad;
    Text(dc, L"Videos", Rc(x, kCardY + 16, 300, 26), g_fontName, col::text, kLine);
    Text(dc, L"Browsers and Store apps are filtered in full screen only. Copy-protected videos aren't filtered.",
         Rc(x, kCardY + 46, kVidNameX - 24 - x, kVidCardH - 46 - 12), g_fontBody, col::muted, DT_WORDBREAK | DT_END_ELLIPSIS);
    if (const Widget* w = Find(W_VID_LOOK)) Text(dc, L"Edit", w->rc, g_fontBody, col::text, kLine | DT_CENTER);

    Heading(dc, L"Your video players and apps", kMargin, kVidListLabelY - 4, 400);
    const auto rows = PlayerRows();
    for (int i = 0; i < kVisibleVidRows && i + g_vidScroll < (int)rows.size(); ++i) {
        const PlayerRow& r = rows[i + g_vidScroll];
        const float y = kVidListY + i * kRowH;
        const bool suggested = r.button >= W_VID_SUGGEST;
        Text(dc, r.name, Rc(kMargin + 16, y, 240, kRowH), g_fontBody, col::text, kLine | DT_END_ELLIPSIS);
        // Only "Suggested" is in the accent color; the rest of the tag is plain gray (blue text reads as a link).
        RECT tag = Rc(kMargin + 264, y, kWidth - 2 * kMargin - 264 - 112, kRowH);
        std::wstring rest = r.detail;
        if (suggested && rest.rfind(L"Suggested", 0) == 0) {
            Text(dc, L"Suggested", tag, g_fontBody, col::accent, kLine);
            tag.left += TextSize(dc, g_fontBody, L"Suggested").cx;
            rest = rest.substr(9);
        }
        Text(dc, rest, tag, g_fontBody, col::muted, kLine | DT_END_ELLIPSIS);
        if (const Widget* w = Find(r.button)) Text(dc, suggested ? L"Add" : L"Remove", w->rc, g_fontBody, col::text, kLine | DT_CENTER);
    }
    if (rows.empty())
        Text(dc, L"Nothing listed yet. Click Add a player and pick its .exe file (for example vlc.exe).",
             Rc(kMargin, kVidListY, kWidth - 2 * kMargin, kRowH * kVisibleVidRows), g_fontBody, col::muted, kLine | DT_CENTER);
    if (const Widget* w = Find(W_VID_ADD)) Text(dc, L"Add a player", w->rc, g_fontStrong, col::onAccent, kLine | DT_CENTER);
    if (const Widget* w = Find(W_VID_MPV)) Text(dc, L"Export look for mpv", w->rc, g_fontBody, col::text, kLine | DT_CENTER);
    if (g_screenExe.empty())
        Text(dc, L"Browsers and Store apps: phosphor_screen.exe is missing from Phosphor's folder.", Rc(kMargin, kVidButtonsY + kButtonH + 4, kWidth - 2 * kMargin, 24), g_fontSmall, col::muted,
         kLine);
}

void PaintAboutShapes(gp::Graphics& g) {
    Card(g, kLeftX, 60, kColW, kAboutH + (g_creditsOpen ? kCreditsH : 0));
    Card(g, kRightX, 60, kColW, kAboutH + (g_creditsOpen ? kCreditsH : 0));
    HLine(g, kLeftX + kPad, kLeftX + kColW - kPad, kCreditsY - 4);
    for (const auto& w : g_widgets)
        if (w.kind == kButton) DrawButtonShape(g, w, false);
        else if (w.kind == kSegmented) DrawSegmentedShapes(g, w, SegmentIndex(w.id));
        else if (w.id == W_CREDITS)
            Chevron(g, w.rc.right - 8 * g_scale, (w.rc.top + w.rc.bottom) / 2.f, g_creditsOpen, Hot(w.id) ? col::text : col::muted);
}

void PaintAboutText(HDC dc) {
    const float lx = kLeftX + kPad, rx = kRightX + kPad, cw = kColW - 2 * kPad;
    Text(dc, L"Phosphor", Rc(lx, 67, cw, 32), g_fontName, col::text, kLine);
    Text(dc, L"Version " PHOSPHOR_FULL_VERSION_WSTRING, Rc(lx, 100, cw, 22), g_fontBody, col::text, kLine);
    Text(dc, L"\u00a9 2026 EeK9X", Rc(lx, 124, cw, 22), g_fontBody, col::muted, kLine);
    if (const Widget* w = Find(W_SOURCE)) Link(dc, w->id, w->rc, L"Source code", false);
    if (const Widget* w = Find(W_LICENSE)) Link(dc, w->id, w->rc, L"License", false);
    if (const Widget* w = Find(W_SUPPORT)) Text(dc, L"Support me on Ko-fi", w->rc, g_fontBody, col::text, kLine | DT_CENTER);
    if (const Widget* w = Find(W_CREDITS)) Text(dc, L"Credits", w->rc, g_fontBody, col::text, kLine);
    if (g_creditsOpen)
        Text(dc, L"MinHook by Tsuda\u00a0Kageyu\nHacker Disassembler Engine by Vyacheslav\u00a0Patkov", Rc(lx, kCreditsY + 40, cw, 40),
             g_fontBody, col::muted, DT_WORDBREAK);
    if (const Widget* w = Find(W_NOTICES)) Link(dc, w->id, w->rc, L"Third-party licenses", false);

    Heading(dc, L"Updates", rx, 72, cw);
    if (const Widget* w = Find(W_UPD_CHANNEL)) DrawSegmentedText(dc, *w, kChannelLabels, SegmentIndex(W_UPD_CHANNEL));
    // What a change of channel led to; the button itself is on the Games tab.
    const std::wstring note = g_updState != kUpdIdle ? UpdateButtonText()
                              : g_updVersion.empty() ? g_updText
                              : g_updSwitch ? std::wstring(kExperimentalBuild ? L"The Stable" : L"The Experimental") + L" build is ready to install on the Games tab."
                                            : L"Phosphor " + g_updVersion + L" is available on the Games tab.";
    Text(dc, note, Rc(rx, 196, cw, 80), g_fontBody, col::muted, DT_WORDBREAK);
}

// ---------------------------------------------------------------- paint

void PaintFocusRing(gp::Graphics& g, bool tabs) {
    if (!g_keyboardFocus) return;
    if (const Widget* w = Find(g_focus); w && tabs == (w->kind == kTab)) {
        const float radius = w->kind == kSwitch ? (w->rc.bottom - w->rc.top) / 2.f : 6 * g_scale;
        phosphor::FocusRing(g, w->rc, radius, col::accent, g_scale);
    }
}

// The tabs at the top, on the page's background.
void PaintStrip(HDC dc, int width, int height) {
    {
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        gp::SolidBrush pageBrush(Gc(col::page));
        g.FillRectangle(&pageBrush, 0, 0, width, height);
        // accent underline under the open tab, a divider under the strip
        HLine(g, 0, kWidth, kNavH);
        for (int i : VisibleTabs())
            if (const Widget* w = Find(TabWidget(i))) {
                const bool open = i == g_tab;
                if (Hot(w->id) && !open) {
                    RECT in{w->rc.left, w->rc.top + Px(6), w->rc.right, w->rc.bottom - Px(6)};
                    FillRound(g, in, 6 * g_scale, col::hover);
                }
                if (open) {
                    RECT bar{w->rc.left + Px(12), w->rc.bottom - Px(3), w->rc.right - Px(12), w->rc.bottom};
                    FillRound(g, bar, 1.5f * g_scale, col::accent);
                }
            }
        PaintFocusRing(g, true);
    }
    for (int i : VisibleTabs())
        if (const Widget* w = Find(TabWidget(i)))
            Text(dc, TabName(i), w->rc, g_tab == i ? g_fontStrong : g_fontBody, g_tab == i ? col::text : col::muted, kLine | DT_CENTER);

    if (const Widget* w = Find(W_GUIDE)) Link(dc, w->id, w->rc, L"Guide", true);

    if (g_updNotice)   // a newer version was found at start: a small dot after "Games", where the button is
        if (const Widget* w = Find(W_TAB_GAMES)) {
            const int r = Px(4), cx = w->rc.right - Px(10), cy = w->rc.top + Px(18);
            HBRUSH b = CreateSolidBrush(col::accent);
            HGDIOBJ oldB = SelectObject(dc, b), oldP = SelectObject(dc, GetStockObject(NULL_PEN));
            Ellipse(dc, cx - r, cy - r, cx + r, cy + r);
            SelectObject(dc, oldP);
            SelectObject(dc, oldB);
            DeleteObject(b);
        }
}

void PaintPage(HDC dc, int width, int height) {
    const CardView card = g_tab == 0 ? BuildCard() : CardView{};
    const bool banner = !g_foreign.empty() || !g_loaderError.empty();
    const float footerY = FooterY();
    const bool footer = g_tab != 0 && g_tab != 3, hints = g_tab == 1 || g_tab == kTabVideos;

    PaintStrip(dc, width, height);
    {
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        if (g_tab == 0) PaintGamesShapes(g, card);
        else if (g_tab == 1) PaintFilterShapes(g);
        else if (g_tab == 2) PaintOptionsShapes(g);
        else if (g_tab == kTabVideos) PaintVideosShapes(g);
        else PaintAboutShapes(g);
        PaintSwitches(g, card);

        if (banner) {
            FillRound(g, Rc(kMargin, BannerY(), kWidth - 2 * kMargin, kBannerH), 8 * g_scale, g_dark ? RGB(58, 50, 30) : RGB(255, 243, 214));
            FillCircle(g, Px(kMargin + 16 + 4), Px(BannerY() + kBannerH / 2), 4 * g_scale, col::warn);
        }
        if (footer) HLine(g, kMargin, kWidth - kMargin, footerY - 6);
        if (hints) PaintKeyHints(dc, &g, footerY + 6);
        PaintFocusRing(g, false);
    }

    if (g_tab == 0) PaintGamesText(dc, card);
    else if (g_tab == 1) PaintFilterText(dc);
    else if (g_tab == 2) PaintOptionsText(dc);
    else if (g_tab == kTabVideos) PaintVideosText(dc);
    else PaintAboutText(dc);
    PaintNames(dc, card);
    if (hints) PaintKeyHints(dc, nullptr, footerY + 6);

    if (banner) {
        const std::wstring msg = !g_loaderError.empty() ? g_loaderError
                                                        : L"Vulkan Configurator is blocking Phosphor. Close it, then restart your game.";
        Text(dc, msg, Rc(kMargin + 32, BannerY(), kWidth - 2 * kMargin - 48, kBannerH), g_fontBody, col::warn, kLine);
    }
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

// ---------------------------------------------------------------- actions

void SetSliderFromX(int id, int x) {
    if (id == W_OPT_TEXTSIZE) {   // snaps to a stop; applied when the mouse is released (the window resizes)
        if (const Widget* tw = Find(id)) {
            const float r = kTextThumbR * g_scale, x0 = tw->rc.left + r, x1 = tw->rc.right - r;
            const float f = std::clamp((x - x0) / std::max(1.f, x1 - x0), 0.f, 1.f);
            g_textPreview = textsize::StopAt(f);
            InvalidateRect(g_hwnd, nullptr, FALSE);
        }
        return;
    }
    const Widget* w = Find(id);
    const SliderDef* s = SliderFor(id);
    if (!w || !s) return;
    const float r = 8 * g_scale;
    const float x0 = w->rc.left + r, x1 = w->rc.right - r;
    float f = std::clamp((x - x0) / std::max(1.f, x1 - x0), 0.f, 1.f);
    float v = s->lo + f * (s->hi - s->lo);
    v = std::round(v / s->step) * s->step;
    if (v != g_edit.*s->field) {
        // What a slider can change outside its own row. The sample picture waits for the end of the drag.
        auto around = [] {
            return std::make_tuple(g_edit.model, ActivePreset(), UndoShown(), RowShown(W_CURVETYPE), Pending(g_section) != nullptr);
        };
        const auto before = around();
        const RECT row{w->rc.left - Px(3), w->rc.top - g_scrollY, Px(kSetCtrlX + kSetCtrlW), w->rc.bottom - g_scrollY};
        g_edit.*s->field = v;
        if (IsLookControl(id)) g_edit.model = kModelCustom;
        ApplyEdit(false);
        InvalidateRect(g_hwnd, around() == before ? &row : nullptr, FALSE);
    }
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
    float v = std::clamp(g_edit.*s->field + dir * s->key, s->lo, s->hi);
    g_edit.*s->field = std::round(v / s->step) * s->step;
    if (IsLookControl(id)) g_edit.model = kModelCustom;
    ChangedEdit();
}

void ResetWindowSize();

void SetChannel(bool experimental);
void SetAutoCheck(bool on);

void SetSegment(int id, int index) {
    switch (id) {
    case W_UPD_CHANNEL:
        SetChannel(index == 1);
        return;
    case W_OPT_THEME:
        g_theme = index;
        WriteAppValue(L"app", L"theme", std::to_wstring(index));
        ApplyTheme(g_hwnd);
        return;
    case W_OPT_TEXTSIZE:
        SetTextSize(kTextSizes[std::clamp(index, 0, kTextSizeCount - 1)]);
        return;
    case W_PAGE:
        g_page = index;
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    case W_CONTENT:
        g_edit.decimateX = index == 1;
        g_edit.lineAverage = index == 0;
        break;
    case W_BEZEL_COLOR:
        g_edit.bezelColor = index;
        break;
    case W_BEZEL_EXT:
        g_edit.bezelFit = index == 1;
        g_edit.bezelExtended = index == 2;
        break;
    case W_CURVETYPE:
        g_edit.curveType = index;
        break;
    case W_MASK: g_edit.mask = index; break;
    case W_MASKSIZE: g_edit.maskSize = kMaskSizes[index]; break;
    case W_LEVELS: g_edit.videoLevels = index == 1 ? 1 : 0; break;
    default: return;
    }
    if (IsLookControl(id)) g_edit.model = kModelCustom;
    ChangedEdit();
}

std::wstring SelectedName();
void HideTip();

// Cable and Phosphors: a value from a short list (arrow keys step through it, the dropdown picks it).
void SetChoice(int id, int index) {
    const int n = StepperCount(id);
    if (id != W_LINES || index != kResolutionAuto) index = std::clamp(index, 0, n - 1);
    if (index == StepperIndex(id)) return;
    if (id == W_LINES) {   // the game's resolution is not part of the model's look either
        ApplyResolution(g_edit, IsVideoSection(), index);
        ChangedEdit();
        return;
    }
    if (id == W_COMPOSITE) {   // like the black level, the models leave it as it is
        g_edit.composite = index;
        ChangedEdit();
        return;
    }
    if (id == W_HDR) {
        g_edit.hdrOutput = index > 0;
        g_edit.hdrGame = std::max(0, index - 1);
        ChangedEdit();
        if (kExperimentalBuild) SyncScreenFilter();   // the screen copy starts or stops
        return;
    }
    if (id == W_SHAPE) {
        g_edit.aspect = index;
        ChangedEdit();
        return;
    }
    if (id == W_BEZEL) {   // the bezel is not part of the model's look
        g_edit.bezel = index;
        ChangedEdit();
        return;
    }
    if (id == W_CABLE) g_edit.cable = index;
    else SetPhosphors(g_edit, kPhosphorOrder[index]);
    g_edit.model = kModelCustom;
    ChangedEdit();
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

// Picking a CRT model sets every look value from it. "Custom" keeps the values, or brings back the custom values
// these settings had before a model was picked (this session). The first pick of a row can be undone.
void PickModel(int m) {
    const Settings prev = g_edit;
    if (g_edit.model == kModelCustom && m != kModelCustom) g_customLook[g_section] = g_edit;
    if (m == kModelCustom) {
        if (g_edit.model != kModelCustom) {
            const auto it = g_customLook.find(g_section);
            if (it != g_customLook.end()) CopyLook(it->second, g_edit);
        }
        g_edit.model = kModelCustom;
    } else UseModel(g_edit, m);
    PickResolution(g_edit, m);   // Undo puts the old Resolution back with the old model
    PickedEdit(prev);
}

void UndoModel() {
    if (!g_undo.on || g_undo.section != g_section) return;
    const bool enabled = g_edit.enabledAtStart;   // the filter switch is not part of the pick
    g_edit = g_undo.before;
    g_edit.enabledAtStart = enabled;
    g_undo.on = false;
    ChangedEdit();
}

// Dropdowns open a themed popup menu under the control.
const wchar_t* kBezelHints[] = {L"No frame", L"Thick frame, soft bevel", L"Studio monitor, thin and square",
                                L"Narrow frame", L"Older TV, round corners"};
const wchar_t* kCableHints[] = {L"Sharpest. Arcade boards, PVMs, SCART", L"YPbPr. PS2, GameCube, Xbox",
                                L"Sharp detail, softer color", L"Soft color, dot crawl", L"Softest, with echo and snow"};
const wchar_t* kPhosphorHints[] = {L"Today's screens", L"Softer reds and greens (SMPTE-C)", L"Bluish 9300 K white (NTSC-J)",
                                   L"PAL-region colors (EBU)"};

std::wstring DropdownText(int id) {
    if (id == W_GAME_PICK) {
        if (IsDefaults()) return L"Default settings";
        if (IsVideoSection()) return L"Video players";
        std::wstring name = SelectedName();
        if (SelectedIsRunning()) name += L"  (running)";
        return name;
    }
    return StepperText(id);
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
    DestroyMenu(menu);   // destroys submenus with it
    return pick;
}

constexpr int kPickVideo = 9000;   // the game picker's "Video players" item
constexpr int kPickCustom = 9001, kPickAuto = 9002;  // the Resolution list's "Custom" and "Auto"
void OpenDropdown(int id) {
    const Widget* w = Find(id);
    if (!w) return;
    HMENU menu = CreatePopupMenu();
    std::vector<std::wstring> items;
    const auto rows = Rows();
    if (id == W_GAME_PICK) {
        const int sel = SelectedRow();
        for (int i = 0; i < (int)rows.size(); ++i) {
            std::wstring t = rows[i].name;
            if (i > 0 && g_hasCurrent && _wcsicmp(rows[i].path.c_str(), g_current.path.c_str()) == 0) t += L"\tRunning";
            AppendMenuW(menu, MF_STRING | (i == sel ? MF_CHECKED : 0), 1 + i, t.c_str());
            if (i == 0 && g_videosOn)   // 0.16: the video look, under the defaults
                AppendMenuW(menu, MF_STRING | (IsVideoSection() ? MF_CHECKED : 0), kPickVideo, L"Video players");
            if (i == 0 && rows.size() > 1) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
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
            const std::wstring t = (id == W_BEZEL ? std::wstring(BezelName(i)) + L"\t" + kBezelHints[i]
                                    : id == W_SHAPE ? std::wstring(kShapeNames[i]) + L"\t" + kShapeHints[i]
                                    : id == W_COMPOSITE ? std::wstring(kCompositeNames[i]) + L"\t" + kCompositeHints[i]
                                    : id == W_HDR ? std::wstring(kHdrNames[i]) + L"\t" + kHdrHints[i]
                                    : std::wstring(id == W_CABLE ? kCableNames[i] : kPhosphorNames[i]) + L"\t" +
                                          (id == W_CABLE ? kCableHints[i] : kPhosphorHints[i]));
            AppendMenuW(menu, MF_STRING | (i == cur ? MF_CHECKED : 0), 1 + i, t.c_str());
        }
    }
    const bool right = id == W_LINES || id == W_SHAPE || id == W_COMPOSITE || id == W_HDR;   // lists wider than their box grow to the left (0.23)
    const int pick = PickFromList(menu, *w, right);
    if (pick <= 0) return;
    if (id == W_GAME_PICK) {
        const int index = pick - 1;
        if (pick == kPickVideo) Select(L"video", L"");
        else if (index == 0) Select(L"default", L"");
        else Select(SectionFor(rows[index].path), rows[index].path);
    } else if (pick == kPickCustom) {
        CustomResolutionDialog();
    } else if (pick == kPickAuto) {
        SetChoice(id, kResolutionAuto);
    } else {
        SetChoice(id, pick - 1);
    }
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void ToggleCurrentGame() {
    if (!g_hasCurrent) return;
    if (g_games.Contains(g_current.path)) {
        g_games.Remove(g_current.path);
    } else {
        if (!g_current.antiCheat.empty() || !g_current.readable) return;
        g_games.Add(g_current.path, GameName(g_current.path, g_current.title));
        ApplyGames();
        Select(SectionFor(g_current.path), g_current.path);
        MaybeLoadDx(g_current);   // Direct3D and OpenGL: starts right away, no restart
        return;
    }
    ApplyGames();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// 0.31: "Not a game" and "Hidden programs" (Games tab): phosphor.ini [app] not_games.
void SetNotGame(const std::wstring& path, bool notGame) {
    if (!notGame && _wcsicmp(FileName(path).c_str(), FileName(g_hidden.path).c_str()) == 0) g_hidden = ProcInfo{};
    g_notGames = WithName(g_notGames, path, notGame);
    WriteAppValue(L"app", L"not_games", g_notGames);
    SetNotGameList(g_notGames);
}

// The card stays on the program and its button turns into Undo, until another game comes up or the tab is left.
void MarkCurrentNotGame() {
    if (!g_hidden.path.empty()) {
        const std::wstring path = g_hidden.path;   // SetNotGame clears it
        SetNotGame(path, false);
        Rescan();
        return;
    }
    if (!g_hasCurrent || g_games.Contains(g_current.path)) return;
    SetNotGame(g_current.path, true);
    const ProcInfo hidden = g_current;
    ClearCurrent();
    g_hidden = hidden;
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void NotGamesDialog() {
    DlgSpec spec;
    spec.heading = L"Hidden programs";
    auto fill = [](DlgSpec& sp) {
        const auto names = SplitNameList(g_notGames);
        sp.text = names.empty() ? L"Nothing is hidden."
                                : L"Phosphor never shows these as the game. Click one to show it again.";
        if (names.size() > 12)   // the dialog has room for 12: the rest come up as these are removed
            sp.text += L" Showing 12 of " + std::to_wstring(names.size()) + L".";
        sp.choices.clear();
        for (size_t i = 0; i < names.size() && i < 12; ++i)
            sp.choices.push_back({1000 + (int)i, names[i], L""});
        sp.note = L"Browsers, launchers and chat apps are never shown.";
    };
    fill(spec);
    spec.buttons = {{IDOK, L"Close", kDlgPrimary}};
    spec.cancelId = IDOK;
    spec.onButton = [&fill](HWND, int id, DlgSpec& sp) {
        const auto names = SplitNameList(g_notGames);
        if (id < 1000 || id - 1000 >= (int)names.size()) return true;
        SetNotGame(names[id - 1000], false);
        fill(sp);
        Rescan();
        return false;
    };
    ShowDialog(g_hwnd, spec);
}

void AddGameDialog() {
    wchar_t file[32768] = {};
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"Games (*.exe)\0*.exe\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 32768;
    ofn.lpstrTitle = L"Add a game to Phosphor";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (!GetOpenFileNameW(&ofn)) return;
    std::wstring path = file;
    if (g_players.Contains(path)) {
        if (g_videosOn) {
            ShowMessage(g_hwnd, DlgIcon::Info, L"This is one of your video players",
                        L"Remove it on the Videos tab first, then add it here as a game.");
            return;
        }
        g_players.Remove(path);   // the Videos tab is off: the game list wins
    }
    std::wstring ac = DetectAntiCheat(path, {}, NearbyEntries(path));
    if (!ac.empty()) {
        ShowMessage(g_hwnd, DlgIcon::Warning, L"This game has anti-cheat",
                    ac + L" is next to it. Anti-cheat can treat a filter as cheating, so Phosphor stays out of this game.");
        return;
    }
    std::wstring name = FileDescription(path);
    g_games.Add(path, name.empty() ? Stem(path) : name);
    SetNotGame(path, false);   // added on purpose: it is a game
    ApplyGames();
    Select(SectionFor(path), path);
    const auto rows = Rows();
    g_listScroll = std::max(0, (int)rows.size() - kVisibleRows);
}

bool Confirm(const std::wstring& title, const std::wstring& body, const wchar_t* action);

void RemoveRow(int index) {
    const auto rows = Rows();
    if (index <= 0 || index >= (int)rows.size()) return;
    const std::wstring path = rows[index].path;
    const bool shared = g_games.SharesFileName(path);   // the other game with this file name uses the same settings
    if (!Confirm(L"Remove " + rows[index].name + L"?",
                 shared ? L"Phosphor stops loading in this game. Its settings stay: another game with the same file name uses them."
                        : L"Phosphor stops loading in this game and deletes its settings.",
                 L"Remove"))
        return;
    g_games.Remove(path);
    if (!shared) {
        DeleteProfile(SectionFor(path));
        DeleteConsoleProfiles(SectionFor(path));   // 0.38: RetroArch's console looks go with it
        DropPending(SectionFor(path));
        if (SectionProgram(WideToUtf8(g_section)) == WideToUtf8(SectionFor(path))) {
            g_section = SectionFor(path);
            LoadEdit();
        }
    }
    ApplyGames();
    if (g_section == SectionFor(path) && !(g_hasCurrent && _wcsicmp(g_current.path.c_str(), path.c_str()) == 0))
        Select(L"default", L"");
    if (g_focus == W_REMOVE + index) g_focus = W_ADD;
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- video players (Videos tab)

// The players list changed, or a switch: the Vulkan loader list, players' live state, and running players.
void ApplyPlayers() {
    if (g_dirty) CommitEdit();
    SyncScreenFilter();
    ApplyGames();
    PushVideoLive(IsVideoSection() ? g_edit : LoadVideoSettings());
    ScanPlayers();
    RefreshSuggestions();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void AddScreenApp(const std::wstring& path, std::wstring name);
void AddPlayer(const std::wstring& path, std::wstring name) {
    if (const KnownScreenApp* k = KnownScreenAppFor(path)) {   // a browser or Store app
        AddScreenApp(path, k->name);
        return;
    }
    if (NeverAPlayer(path)) {
        ShowMessage(g_hwnd, DlgIcon::Info, L"Phosphor can't filter this app",
                    L"It isn't a video player. Browsers, Photos and Media Player are under Browsers and apps.");
        return;
    }
    if (g_games.Contains(path)) {
        ShowMessage(g_hwnd, DlgIcon::Info, L"This app is in Your games",
                    L"Remove it on the Games tab first, then add it here to give it the video look.");
        return;
    }
    if (name.empty()) name = FileDescription(path);
    if (name.empty()) name = Stem(path);
    g_players.Add(path, name);
    ApplyPlayers();
    g_vidScroll = std::max(0, (int)g_players.Distinct().size() - kVisibleVidRows);
}

void AddPlayerDialog() {
    wchar_t file[32768] = {};
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"Programs (*.exe)\0*.exe\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 32768;
    ofn.lpstrTitle = L"Add a video player to Phosphor";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (!GetOpenFileNameW(&ofn)) return;
    const KnownPlayer* k = KnownPlayerFor(file);
    AddPlayer(file, k ? k->name : L"");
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
    std::string text = MpvShader(LoadVideoSettings(), PHOSPHOR_VERSION_STRING);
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

// ---------------------------------------------------------------- presets (0.20)
// Saved looks, one <name>.phosphor file each in the Presets folder (see src/common/preset.h). The list is read when
// the CRT filter tab first needs it and again whenever the Presets menu opens or a preset is saved, imported,
// renamed or deleted. Nothing watches the folder.

void SetTab(int tab);

struct PresetEntry {
    std::wstring path;   // file
    Preset p;
    bool downloaded = false;   // from the preset library (Presets\Downloaded): used and shared, not renamed (0.21)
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
    // The person's own presets, then the downloaded ones (0.21), each sorted by name.
    for (const bool downloaded : {false, true}) {
        const std::wstring dir = downloaded ? LibraryDir() : PresetsDirW();
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*.phosphor").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            if (fd.nFileSizeHigh || fd.nFileSizeLow > kPresetMaxBytes * 2) continue;
            const std::wstring path = dir + L"\\" + fd.cFileName;
            std::wstring stem = fd.cFileName;
            stem.resize(stem.size() - wcslen(L".phosphor"));
            const PresetRead r = ReadPreset(ReadBytes(path), PHOSPHOR_VERSION_STRING, WideToUtf8(stem));
            if (!r.ok() || (downloaded && r.needsNewer)) continue;
            g_presets.push_back({path, r.preset, downloaded});
            g_presets.back().p.fitMask = downloaded;
        } while (FindNextFileW(h, &fd) && g_presets.size() < 500);
        FindClose(h);
    }
    std::stable_sort(g_presets.begin(), g_presets.end(), [](const PresetEntry& a, const PresetEntry& b) {
        if (a.downloaded != b.downloaded) return !a.downloaded;
        return _wcsicmp(Utf8ToWide(a.p.name).c_str(), Utf8ToWide(b.p.name).c_str()) < 0;
    });
}

const std::vector<PresetEntry>& Presets() {
    if (!g_presetsRead) ReadPresets();
    return g_presets;
}

size_t PresetTotal() { return g_screenshotDemo ? 44 : Presets().size(); }

// The saved preset the edited settings match (only while the CRT model is Custom), or -1.
int ActivePreset() {
    if (g_edit.model != kModelCustom) return -1;
    const auto& list = Presets();
    const std::vector<int> screens = MaskScreens();
    if (g_activePreset.valid && g_activePreset.screens == screens && SameSettings(g_activePreset.look, g_edit, true) &&
        g_activePreset.look.bezelSize == g_edit.bezelSize && g_activePreset.look.bezelReflect == g_edit.bezelReflect &&
        g_activePreset.look.bezelGlow == g_edit.bezelGlow && g_activePreset.look.bezelExtended == g_edit.bezelExtended &&
        g_activePreset.look.bezelColor == g_edit.bezelColor && g_activePreset.look.bezelFit == g_edit.bezelFit &&
        g_activePreset.look.modelShape == g_edit.modelShape)
        return g_activePreset.index;
    int found = -1;
    for (int i = 0; i < (int)list.size() && found < 0; ++i)
        if (PresetInUse(g_edit, list[i].p, screens)) found = i;
    g_activePreset = {true, g_edit, found, screens};
    return found;
}

std::wstring PresetName(int i) { return Utf8ToWide(Presets()[i].p.name); }
const Preset& PresetAt(int i) { return Presets()[i].p; }

// The presets by group (0.37): the person's own ("Yours"), then the downloaded ones by the category their name starts
// with ("TV: ..."), in name order; downloaded ones without a category last, under "Other".
struct PresetGroup {
    std::wstring name;
    bool yours = false;
    std::vector<int> items;   // indexes into Presets()
};
std::vector<PresetGroup> PresetGroups() {
    std::vector<PresetGroup> out;
    PresetGroup other{L"Other", false, {}};
    const auto& list = Presets();
    for (int i = 0; i < (int)list.size(); ++i) {
        if (!list[i].downloaded) {
            if (out.empty() || !out.front().yours) out.insert(out.begin(), PresetGroup{L"Yours", true, {}});
            out.front().items.push_back(i);
            continue;
        }
        const std::wstring cat = Utf8ToWide(SplitPresetName(list[i].p.name).category);
        if (cat.empty()) {
            other.items.push_back(i);
            continue;
        }
        auto it = std::find_if(out.begin(), out.end(), [&](const PresetGroup& g) { return !g.yours && g.name == cat; });
        if (it == out.end()) out.push_back({cat, false, {i}});
        else it->items.push_back(i);
    }
    if (!other.items.empty()) out.push_back(other);
    return out;
}

// Uses a preset on the settings being edited, like picking a CRT model (Undo goes back).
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
        if (list[i].downloaded) continue;   // downloaded presets live apart: same names are fine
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
    const int pick = ShowDialog(g_hwnd, d);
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
        ShowMessage(g_hwnd, DlgIcon::Error, L"Couldn't save the preset",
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
// "Save these settings as a preset...": a name, an optional description and author.
void SavePresetDialog() {
    if (g_dirty) CommitEdit();
    if (g_presetAuthor.empty()) g_presetAuthor = ReadAppValue(L"preset_author", L"");
    const int active = ActivePreset();
    std::wstring name = active >= 0 ? PresetName(active)
                        : g_edit.model != kModelCustom ? L"My " + std::wstring(ModelName(g_edit.model))
                                                       : std::wstring(L"My preset");
    DlgSpec d;
    d.heading = L"Save preset";
    d.text = L"Use this look on other games, or share it. Resolution and Shape aren't saved.";
    d.fields = {{kSaveName, L"Name", L"", name, (int)kPresetNameMax},
                {kSaveDesc, L"Description", L"Optional", active >= 0 ? Utf8ToWide(Presets()[active].p.description) : L"",
                 (int)kPresetDescriptionMax},
                {kSaveAuthor, L"Author", L"Optional", g_presetAuthor, (int)kPresetAuthorMax}};
    d.buttons = {{kSaveOk, L"Save", kDlgPrimary}, {IDCANCEL, L"Cancel"}};
    d.defaultId = kSaveOk;
    d.onButton = HasPresetName;
    if (ShowDialog(g_hwnd, d) != kSaveOk) return;
    Preset p = MakePreset(g_edit, WideToUtf8(d.fields[0].value), WideToUtf8(d.fields[2].value), WideToUtf8(d.fields[1].value),
                          PHOSPHOR_VERSION_STRING);
    if (IsVideoSection()) p.gameType = -1;   // a preset from the video look leaves games' Game type alone
    g_presetAuthor = Utf8ToWide(p.author);
    WriteAppValue(L"app", L"preset_author", g_presetAuthor);
    std::wstring replace;
    if (!ResolvePresetName(p, replace)) return;
    StorePreset(p, replace);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

std::wstring PresetByline(const Preset& p) {
    std::wstring s;
    if (!p.author.empty()) s = L"By " + Utf8ToWide(p.author);
    if (!p.madeWith.empty()) s += (s.empty() ? L"Made with Phosphor " : L" · made with Phosphor ") + Utf8ToWide(p.madeWith);
    return s;
}

enum { kImportUse = 430, kImportAdd };
// Shows what a preset file or pasted text holds and adds it. False when it isn't a preset (said so already).
bool ImportPresetBytes(const std::string& bytes, const std::wstring& fallbackName, bool fromClipboard) {
    const PresetRead r = ReadPreset(bytes, PHOSPHOR_VERSION_STRING, WideToUtf8(fallbackName));
    if (!r.ok()) {
        if (fromClipboard)
            ShowMessage(g_hwnd, DlgIcon::Warning, L"The clipboard doesn't have a Phosphor preset",
                        L"Copy the whole preset text, from its first line to its last, then try again.");
        else if (r.error == PresetError::TooBig)
            ShowMessage(g_hwnd, DlgIcon::Warning, L"This file is too big to be a preset",
                        L"A Phosphor preset is a small text file, a few hundred bytes.", fallbackName);
        else
            ShowMessage(g_hwnd, DlgIcon::Warning, L"This isn't a Phosphor preset",
                        L"It may be damaged. Get the file again, or choose another one.", fallbackName);
        return false;
    }
    Preset p = r.preset;
    if (r.needsNewer) {
        ShowMessage(g_hwnd, DlgIcon::Info, L"This preset needs a newer Phosphor",
                    L"“" + Utf8ToWide(p.name) + L"” needs Phosphor " + Utf8ToWide(p.minVersion) +
                        L" or newer. Update Phosphor on the Games tab, then import it again.");
        return true;
    }
    DlgSpec d;
    d.heading = L"Import “" + Utf8ToWide(p.name) + L"”?";
    d.text = (p.description.empty() ? std::wstring(L"A preset of CRT settings.") : Utf8ToWide(p.description)) +
             L"\n\n\u201cAdd and use\u201d uses it on: " + SelectedName() + L".";
    d.renderImage = PresetSampleRenderer(p);
    d.imageW = 208;
    d.imageH = 76;
    std::wstring note = PresetByline(p);
    if (r.newerFormat)
        note += (note.empty() ? L"" : L"\n") + std::wstring(L"Made with a newer Phosphor, so some settings are skipped.");
    if (PresetHasShape(p.look) && !g_edit.modelShape)
        note += (note.empty() ? L"" : L"\n") +
                std::wstring(L"Has its own tube and bezel, shown while \u201cTube and bezel\u201d is on.");
    d.note = note;
    d.buttons = {{kImportUse, L"Add and use", kDlgPrimary}, {kImportAdd, L"Add to presets"}, {IDCANCEL, L"Cancel"}};
    d.defaultId = kImportUse;
    const int pick = ShowDialog(g_hwnd, d);
    if (pick != kImportUse && pick != kImportAdd) return true;
    // An identical preset is already there: nothing to add.
    const int same = FindPresetNamed(p.name);
    if (same >= 0 && Presets()[same].p.name == p.name && Presets()[same].p.description == p.description &&
        Presets()[same].p.author == p.author && PresetLookEquals(Presets()[same].p.look, p.look, true)) {
        if (pick == kImportUse) UsePreset(Presets()[same].p);
        return true;
    }
    std::wstring replace;
    if (!ResolvePresetName(p, replace)) return true;
    if (!StorePreset(p, replace)) return true;
    if (pick == kImportUse) UsePreset(p);
    InvalidateRect(g_hwnd, nullptr, FALSE);
    return true;
}

std::wstring FileStem(const std::wstring& path) {
    std::wstring n = FileName(path);
    const size_t dot = n.find_last_of(L'.');
    return dot == std::wstring::npos ? n : n.substr(0, dot);
}

void ImportPresetFile(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        ShowMessage(g_hwnd, DlgIcon::Warning, L"Couldn't open the file", L"Phosphor can't read this file. Close other programs that use it, then try again.", path);
        return;
    }
    if (fa.nFileSizeHigh || fa.nFileSizeLow > kPresetMaxBytes * 2) {
        ShowMessage(g_hwnd, DlgIcon::Warning, L"This file is too big to be a preset",
                    L"A Phosphor preset is a small text file, a few hundred bytes.", path);
        return;
    }
    ImportPresetBytes(ReadBytes(path), FileStem(path), false);
}

void ImportPresetDialog() {
    wchar_t file[32768] = {};
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"Phosphor presets (*.phosphor)\0*.phosphor\0Text files (*.txt)\0*.txt\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 32768;
    ofn.lpstrTitle = L"Import a Phosphor preset";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (!GetOpenFileNameW(&ofn)) return;
    ImportPresetFile(file);
}

void PastePreset() {
    std::wstring text;
    if (OpenClipboard(g_hwnd)) {
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (const wchar_t* p = (const wchar_t*)GlobalLock(h)) {
                const size_t n = wcsnlen(p, kPresetMaxBytes + 1);
                text.assign(p, n);
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
    }
    if (text.size() > kPresetMaxBytes) text.clear();   // far too long for a preset
    ImportPresetBytes(WideToUtf8(text), L"", true);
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

bool RenamePreset(const PresetEntry& e, std::wstring& newPath) {
    DlgSpec d;
    d.heading = L"Rename preset";
    d.fields = {{kSaveName, L"Name", L"", Utf8ToWide(e.p.name), (int)kPresetNameMax}};
    d.buttons = {{kSaveOk, L"Rename", kDlgPrimary}, {IDCANCEL, L"Cancel"}};
    d.defaultId = kSaveOk;
    d.onButton = HasPresetName;
    if (ShowDialog(DialogOwner(), d) != kSaveOk) return false;
    Preset p = e.p;
    p.name = CleanPresetText(WideToUtf8(d.fields[0].value), kPresetNameMax);
    if (p.name == e.p.name) return false;
    std::wstring replace;
    if (!ResolvePresetName(p, replace, e.path)) return false;
    const std::wstring path = replace.empty() ? PresetPathFor(p.name) : replace;
    if (!WritePresetFile(path, p)) {
        ShowMessage(DialogOwner(), DlgIcon::Error, L"Couldn't rename the preset", L"Phosphor can't write to its presets folder. Check that it isn't read-only.",
                    PresetsDirW());
        ReadPresets();
        return false;
    }
    if (_wcsicmp(path.c_str(), e.path.c_str()) != 0) {
        DeleteFileW(e.path.c_str());
        ForgetInBackup(e.path);
    }
    MirrorBackup();
    ReadPresets();
    newPath = path;
    return true;
}

enum { kPresetDelete = 440, kPresetRename, kPresetCopy, kPresetExport, kPresetUse };
// One preset (Browse presets, More...): its sample and what can be done with it.
bool PresetDetails(std::wstring path) {   // true: the preset was used (close the list too)
    for (;;) {
        const auto& list = Presets();
        auto it = std::find_if(list.begin(), list.end(), [&](const PresetEntry& e) { return e.path == path; });
        if (it == list.end()) return false;
        const PresetEntry e = *it;
        DlgSpec d;
        d.heading = Utf8ToWide(e.p.name);
        d.text = Utf8ToWide(e.p.description);
        d.renderImage = PresetSampleRenderer(e.p);
        d.imageW = 208;
        d.imageH = 76;
        d.note = PresetByline(e.p);
        // Footer: the main actions; links under the text: sharing and renaming, and the way back to the list.
        d.buttons = {{kPresetUse, L"Use", kDlgPrimary}, {kPresetExport, L"Export"}, {IDCANCEL, L"Back"}};
        if (e.downloaded) {   // from the preset library: kept as published, so no Rename; Remove instead of Delete
            d.links = {{kPresetCopy, L"Copy as text"}, {kPresetDelete, L"Remove"}};
            d.note = (d.note.empty() ? L"" : d.note + L"\n\n") +
                     std::wstring(L"Downloaded. To change it, use it, then save your own version.");
        } else {
            d.links = {{kPresetCopy, L"Copy as text"}, {kPresetRename, L"Rename"}, {kPresetDelete, L"Delete"}};
        }
        d.cancelId = IDCANCEL;
        d.defaultId = kPresetUse;
        d.onLink = [&e](HWND, int id, DlgSpec& s) {
            if (id != kPresetCopy) return true;
            const bool ok = CopyToClipboard(g_hwnd, PresetClipboardText(e.p));
            const std::wstring by = PresetByline(e.p);
            s.note = (by.empty() ? L"" : by + L"\n") +
                     (ok ? std::wstring(L"Copied. Others add it with Presets, Paste preset from clipboard.")
                         : std::wstring(L"Couldn't copy: another app is using the clipboard. Try again."));
            return false;
        };
        const int pick = ShowDialog(DialogOwner(), d);
        if (pick == kPresetUse) {
            UsePreset(e.p);
            return true;
        }
        if (pick == kPresetExport) ExportPreset(e);
        else if (pick == kPresetRename) {
            std::wstring renamed;
            if (RenamePreset(e, renamed)) path = renamed;
        } else if (pick == kPresetDelete && e.downloaded) {
            if (Confirm(L"Remove \u201c" + Utf8ToWide(e.p.name) + L"\u201d?",
                        L"Get new presets won't add it again unless you ask. Your own presets are not changed.", L"Remove")) {
                if (!RemoveLibraryPreset(e.path))
                    ShowMessage(DialogOwner(), DlgIcon::Error, L"Couldn't remove the preset",
                                L"Phosphor can't write to its presets folder. Check that it isn't read-only.", LibraryDir());
                MirrorBackup();
                ReadPresets();
                InvalidateRect(g_hwnd, nullptr, FALSE);
                return false;
            }
        } else if (pick == kPresetDelete) {
            if (Confirm(L"Delete “" + Utf8ToWide(e.p.name) + L"”?", L"This can't be undone. Export it first to keep a copy.",
                        L"Delete")) {
                DeleteFileW(e.path.c_str());
                ForgetInBackup(e.path);
                MirrorBackup();
                ReadPresets();
                InvalidateRect(g_hwnd, nullptr, FALSE);
                return false;
            }
        } else return false;
    }
}

// Browse presets (0.37, replaces the paged "Manage presets" list, which ran off a 4K screen at 300%): groups, search,
// small sample pictures and a large one. Nothing changes until Use; More... opens the preset's own dialog (export, copy,
// rename, remove or delete).
void FillBrowse(BrowseHost& h) {
    ReadPresets();
    const auto& list = Presets();
    const int active = ActivePreset();
    h.entries.clear();
    for (int i = 0; i < (int)list.size(); ++i) {
        const auto& e = list[i];
        PickEntry p;
        p.key = e.path;
        p.name = Utf8ToWide(e.p.name);
        p.title = e.downloaded ? Utf8ToWide(SplitPresetName(e.p.name).title) : p.name;
        p.description = Utf8ToWide(e.p.description);
        p.byline = e.downloaded ? L"Downloaded" : L"Your preset";
        if (!e.p.author.empty()) p.byline += L" \u00b7 by " + Utf8ToWide(e.p.author);
        p.inUse = i == active;
        h.entries.push_back(p);
    }
    h.groups.clear();
    for (const PresetGroup& g : PresetGroups()) h.groups.push_back({g.name, g.items});
}

BrowseHost* g_browse = nullptr;   // the presets list while it is open

// After a look for new presets.
std::wstring BrowseFootnote() {
    return L"Use applies the preset to " + SelectedName() + L". " +
           (g_presetsNew ? PresetsButtonText() + L" on the Games tab." : std::wstring(L"No new presets, checked just now."));
}

void BrowsePresetsWindow(bool yours) {
    BrowseHost h;
    FillBrowse(h);
    h.render = [](int e, int w, int hh, std::vector<unsigned>& out) {
        if (e < (int)Presets().size()) PresetSampleRenderer(Presets()[e].p)(w, hh, out);
    };
    h.footnote = L"Use applies the preset to " + SelectedName() + L".";
    const std::wstring checked = LibraryLastChecked();
    if (!checked.empty()) h.footnote += L" Preset library last checked " + checked + L".";
    if (g_presetsNew) h.footnote = BrowseFootnote();
    else if (QuietLibraryCheckWanted()) StartQuietLibraryCheck(g_hwnd, kMsgLibraryQuiet);
    g_browse = &h;
    bool used = false;
    h.more = [&h, &used](HWND window, int e) {
        const HWND was = g_dialogOwner;
        g_dialogOwner = window;
        used = PresetDetails(Presets()[e].path);
        g_dialogOwner = was;
        if (!used) FillBrowse(h);
        return used;
    };
    h.openFolder = [] {
        SHCreateDirectoryExW(nullptr, PresetsDirW().c_str(), nullptr);
        ShellExecuteW(g_hwnd, L"open", PresetsDirW().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    };
    int startGroup = -1;
    if (yours && !h.groups.empty() && h.groups.front().name == L"Yours") startGroup = 0;
    const int pick = BrowsePresets(g_hwnd, h, startGroup, ActivePreset());
    g_browse = nullptr;
    if (pick >= 0 && pick < (int)Presets().size()) {
        UsePreset(Presets()[pick].p);
        used = true;
    }
    if (used && g_tab == 0) SetTab(1);   // the look, Undo and "Save for this game" are there
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// Pick over the game (0.37): the window steps aside for a small panel at the bottom left of the game's screen. Picks
// apply live (like picking a model on the card); Undo puts back the look from before the panel opened.
bool BackToGame();
void PickOverGameWindow() {
    if (g_dirty) CommitEdit();
    PickerHost h;
    h.target = SelectedName();
    BrowseHost b;
    FillBrowse(b);
    h.presets = b.entries;
    h.groups = b.groups;
    std::vector<int> models;
    for (int m = 0; m < kModelCount; ++m) {
        if (m == kModelCustom) continue;
        models.push_back(m);
        PickEntry e;
        e.title = e.name = ModelName(m);
        e.description = ModelDescription(m);
        h.models.push_back(e);
    }
    h.renderPreset = [](int e, int w, int hh, std::vector<unsigned>& out) {
        if (e < (int)Presets().size()) PresetSampleRenderer(Presets()[e].p)(w, hh, out);
    };
    h.renderModel = [models](int e, int w, int hh, std::vector<unsigned>& out) {
        Settings s = g_edit;
        UseModel(s, models[e]);
        SampleRendererFor(s)(w, hh, out);
    };
    h.apply = [models](bool model, int e) {
        if (model) PickModel(models[e]);
        else if (e < (int)Presets().size()) UsePreset(Presets()[e].p);
    };
    const Settings before = g_edit;
    h.undo = [before] {
        const bool enabled = g_edit.enabledAtStart;   // the filter switch is not part of the picks
        g_edit = before;
        g_edit.enabledAtStart = enabled;
        ChangedEdit();
    };
    if (SelectedIsRunning()) h.screenOf = g_current.window ? g_current.window : MainWindowOf(g_current.pid);
    // Opens where the look in use is: its preset's group, else its model.
    const int active = ActivePreset();
    if (active >= 0) {
        h.startEntry = active;
        for (size_t g = 0; g < h.groups.size(); ++g)
            if (std::find(h.groups[g].entries.begin(), h.groups[g].entries.end(), active) != h.groups[g].entries.end())
                h.startGroup = (int)g;
    } else if (g_edit.model != kModelCustom) {
        h.startModels = true;
        h.startEntry = (int)(std::find(models.begin(), models.end(), g_edit.model) - models.begin());
    }
    HideTip();
    bool unsaved = false;
    h.backToGame = [&unsaved](bool kept) {
        if (!SelectedIsRunning()) return false;
        if (kept && Pending(g_section)) unsaved = !SaveProfileOfGame();   // "Not saved yet" would be out of sight
        return !unsaved && BackToGame();
    };
    PickOverGame(g_hwnd, h);
    if (unsaved) SaveForGame();   // tries again, and says why it can't
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// For the shortcuts that change the settings of the game in front: selects it, so the change is saved for it like one on
// its card. False: not now.
bool SelectGameInFront() {
    if (!g_hasCurrent) return false;
    const std::wstring section = SectionForProc(g_current);   // RetroArch: the look of the console it runs
    if (g_section == section) return true;
    if (!IsWindowEnabled(g_hwnd)) return false;   // a dialog or panel is open for other settings
    Select(section, g_current.path);
    g_edit.mask = ShownMask();   // the one picked with Ctrl+F11 stays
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

// The in-game preset shortcuts (0.37, Ctrl+F7 / Ctrl+F8): the previous or next preset in the Presets menu's order, on
// the game in front.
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
}

// The ids are kept from older versions for the UI tests: Manage (9103) opens Browse presets now, More (9104) opens it
// at the person's own presets.
enum { kMenuSave = 9100, kMenuImport, kMenuPaste, kMenuBrowse, kMenuMore, kMenuLibrary, kMenuSuggest = 9107, kMenuFirst = 9200 };
void PresetCommand(int pick);
constexpr int kMenuPresets = 10;   // the person's own presets shown in the menu; the rest are in Browse presets

std::wstring MenuText(const std::wstring& t) {   // "&" shows as itself, not as an underline
    std::wstring safe;
    for (wchar_t c : t) safe += c == L'&' ? L"&&" : std::wstring(1, c);
    return safe;
}

void OpenPresetsMenu() {
    const Widget* w = Find(W_PRESETS);
    if (!w) return;
    if (g_dirty) CommitEdit();
    ReadPresets();
    const auto& list = Presets();
    const int active = ActivePreset();
    HMENU menu = CreatePopupMenu();
    std::vector<HMENU> subs;
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 1, (L"Use on: " + SelectedName()).c_str());
    if (list.empty()) AppendMenuW(menu, MF_STRING | MF_GRAYED, 2, L"No presets yet");
    // The person's own presets (up to kMenuPresets), then the downloaded ones in one submenu per category (0.37: one
    // level only, as Windows' menu guidance asks; 44 presets in one list ran off a 4K screen at 300%).
    const auto groups = PresetGroups();
    bool own = false, more = false;
    for (const PresetGroup& g : groups) {
        if (g.yours) {
            own = true;
            for (size_t k = 0; k < g.items.size(); ++k) {
                if ((int)k == kMenuPresets) {
                    more = true;
                    break;
                }
                const int i = g.items[k];
                AppendMenuW(menu, MF_STRING | (i == active ? MF_CHECKED : 0), kMenuFirst + i, MenuText(PresetName(i)).c_str());
            }
            if (more) AppendMenuW(menu, MF_STRING, kMenuMore, L"More of your presets");
            continue;
        }
        if (subs.empty()) {
            if (own) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | MF_GRAYED, 3, L"Downloaded");
        }
        HMENU sub = CreatePopupMenu();
        subs.push_back(sub);
        bool holdsActive = false;
        for (int i : g.items) {
            holdsActive |= i == active;
            AppendMenuW(sub, MF_STRING | (i == active ? MF_CHECKED : 0), kMenuFirst + i,
                        MenuText(Utf8ToWide(SplitPresetName(list[i].p.name).title)).c_str());
        }
        // The count sits at the right, where Windows puts shortcuts.
        AppendMenuW(menu, MF_POPUP | (holdsActive ? MF_CHECKED : 0), (UINT_PTR)sub,
                    (MenuText(g.name) + L"\t" + std::to_wstring(g.items.size())).c_str());
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (list.empty() ? MF_GRAYED : 0), kMenuBrowse, L"Browse presets");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuSave, L"Save these settings as a preset");
    AppendMenuW(menu, MF_STRING, kMenuImport, L"Import preset from file");
    AppendMenuW(menu, MF_STRING, kMenuPaste, L"Paste preset from clipboard");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuLibrary, L"Get new presets");
    AppendMenuW(menu, MF_STRING | (g_suggestOn ? MF_CHECKED : 0), kMenuSuggest, L"Suggest presets for emulators");   // 0.38
    PresetCommand(PickFromList(menu, *w, true));
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- preset library (0.21)
// "Get new presets", when pressed: a small "Checking" dialog stays up (with Cancel) until the worker in
// update.cpp posts kMsgLibrary; then the result: which presets are new, Add them / Not now.

enum { kLibraryAdd = 471, kLibraryBringBack };
bool g_libraryChecking = false;
std::unique_ptr<LibraryResult> g_libraryResult;

BOOL CALLBACK CloseLibraryProgress(HWND h, LPARAM) {
    wchar_t cls[32];
    if (GetClassNameW(h, cls, 32) && wcscmp(cls, L"PhosphorDialog") == 0)
        PostMessageW(h, WM_CLOSE, 0, 0);   // closes the "Checking" dialog; the result is already stored
    return TRUE;
}

void OnLibraryResult(LibraryResult* r) {
    if (!g_libraryChecking) {   // canceled: the answer came too late
        delete r;
        return;
    }
    g_libraryResult.reset(r);
    EnumThreadWindows(GetCurrentThreadId(), CloseLibraryProgress, 0);
}

std::wstring PresetCount(size_t n, const wchar_t* what) {
    return std::to_wstring(n) + L" " + what + (n == 1 ? L"" : L"s");
}

void CountNewPresets(const LibraryResult& r) {
    int fresh = 0, updated = 0;
    for (const auto& i : r.items) {
        if (i.removed || !LibraryItemWaiting(i)) continue;
        ++(i.update ? updated : fresh);
    }
    g_presetsNew = fresh + updated;
    g_presetsOnlyUpdates = !fresh;
}

void ShowLibraryResult(const LibraryResult& r) {
    if (!r.ok) {
        ShowMessage(g_hwnd, DlgIcon::Warning, L"Couldn't get new presets", r.message, L"Nothing was changed.");
        return;
    }
    std::vector<LibraryItem> fresh, updated, removed;
    for (const auto& i : r.items) (i.removed ? removed : i.update ? updated : fresh).push_back(i);
    bool bringBack = false;
    auto names = [](const std::vector<LibraryItem>& list) {
        std::vector<std::wstring> out;
        for (size_t i = 0; i < list.size() && i < 5; ++i) out.push_back(Utf8ToWide(list[i].preset.name));
        if (list.size() > 5) out.push_back(L"and " + std::to_wstring(list.size() - 5) + L" more");
        return out;
    };
    const std::wstring newer = r.needsNewer
        ? PresetCount((size_t)r.needsNewer, L"more preset") + (r.needsNewer == 1 ? L" needs" : L" need") +
              L" a newer Phosphor. Update it on the Games tab."
        : L"";
    const std::wstring own = L"Presets only hold settings. Your own are never changed.";
    DlgSpec d;
    std::vector<LibraryItem> chosen;
    if (fresh.empty() && updated.empty()) {
        d.icon = DlgIcon::Info;
        d.heading = L"No new presets right now";
        d.text = L"You have every preset in Phosphor's library." + (newer.empty() ? L"" : L"\n\n" + newer);
        d.buttons = {{IDOK, L"Close", kDlgPrimary}};
        d.cancelId = IDOK;
        if (!removed.empty()) d.links = {{kLibraryBringBack, L"Bring back " + PresetCount(removed.size(), L"preset") + L" you removed"}};
        if (ShowDialog(g_hwnd, d) != kLibraryBringBack) return;
        chosen = removed;
        bringBack = true;
    } else {
        d.icon = DlgIcon::Info;
        d.heading = fresh.empty() ? L"Updated presets available" : PresetCount(fresh.size(), L"new preset") + L" available";
        d.items = names(fresh.empty() ? updated : fresh);
        std::wstring text = fresh.empty() ? L"Newer versions of presets you downloaded:"
                                          : L"From Phosphor's preset library:";
        d.text = text;
        std::wstring after;
        if (!fresh.empty() && !updated.empty())
            after = PresetCount(updated.size(), L"downloaded preset") + (updated.size() == 1 ? L" has" : L" have") + L" a newer version too.";
        if (!newer.empty()) after += (after.empty() ? L"" : L" ") + newer;
        d.note = (after.empty() ? L"" : after + L"\n\n") + own;
        const std::wstring add = fresh.empty() ? (updated.size() == 1 ? L"Update it" : L"Update them")
                                               : L"Add " + PresetCount(fresh.size(), L"preset");
        d.buttons = {{kLibraryAdd, add, kDlgPrimary}, {IDCANCEL, L"Not now"}};
        d.defaultId = kLibraryAdd;
        if (!removed.empty()) {
            d.links = {{kLibraryBringBack, L"Also bring back " + PresetCount(removed.size(), L"preset") + L" you removed"}};
            d.onLink = [&](HWND, int id, DlgSpec& sp) {
                if (id != kLibraryBringBack) return true;
                bringBack = true;
                std::vector<LibraryItem> all = fresh;
                all.insert(all.end(), removed.begin(), removed.end());
                if (!fresh.empty()) sp.items = names(all);
                sp.links.clear();
                sp.note = L"Removed presets come back too.\n\n" + sp.note;
                if (!fresh.empty()) sp.buttons[0].label = L"Add " + PresetCount(all.size(), L"preset");
                return false;
            };
        }
        if (ShowDialog(g_hwnd, d) != kLibraryAdd) return;
        chosen = fresh;
        chosen.insert(chosen.end(), updated.begin(), updated.end());
        if (bringBack) chosen.insert(chosen.end(), removed.begin(), removed.end());
    }
    const bool ok = SaveLibraryPresets(r, chosen);
    MirrorBackup();
    ReadPresets();
    if (ok) CountNewPresets(r);
    InvalidateRect(g_hwnd, nullptr, FALSE);
    if (!ok) {
        ShowMessage(g_hwnd, DlgIcon::Error, L"Couldn't save the presets", L"Phosphor can't write to its presets folder. Check that it isn't read-only.",
                    LibraryDir());
        return;
    }
    BrowsePresetsWindow(false);   // they are in it, marked Downloaded
}

// The daily check, or a look while the presets list opens: the button turns blue when there is something new. Silent
// when it failed.
void OnQuietLibraryResult(LibraryResult* r) {
    std::unique_ptr<LibraryResult> owned(r);
    if (!r->ok) return;
    CountNewPresets(*r);
    if (g_presetsNew && g_tab != 0) g_updNotice = true;
    if (g_browse) {
        g_browse->footnote = BrowseFootnote();
        InvalidateRect(g_browse->window, nullptr, FALSE);
    }
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void GetNewPresets() {
    if (g_libraryChecking) return;
    g_libraryChecking = true;
    g_libraryResult.reset();
    StartPresetLibraryCheck(g_hwnd, kMsgLibrary);
    DlgSpec d;
    d.heading = L"Getting new presets";
    d.text = L"Checking Phosphor's preset library…";
    d.buttons = {{IDCANCEL, L"Cancel"}};
    d.cancelId = IDCANCEL;
    ShowDialog(g_hwnd, d);
    g_libraryChecking = false;
    if (!g_libraryResult) return;   // canceled before the answer came
    std::unique_ptr<LibraryResult> r = std::move(g_libraryResult);
    if (r->suggestUpdated) g_suggestRead = false;   // 0.38: a newer suggestions list came with it
    if (r->ok) CountNewPresets(*r);
    ShowLibraryResult(*r);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void PresetsButton() {
    if (IsVideoSection()) Select(L"default", L"");   // still selected from the CRT filter tab; no row here shows it
    if (g_presetsNew > 0 || !PresetTotal()) return GetNewPresets();
    BrowsePresetsWindow(false);
}

// ---------------------------------------------------------------- preset suggestion on the game card (0.38)

// The library preset for the console the game shown runs, when it should be suggested: the person wants
// suggestions, Phosphor is on for the game, the filter runs without a problem to report, the game (or, in RetroArch,
// the console) has no look of its own or unsaved changes yet, and the person hasn't said "Not now" for it.
PresetSuggestion CurrentSuggestion(const CardView& card) {
    PresetSuggestion v;
    if (!g_suggestOn || !g_hasCurrent || !g_games.Contains(g_current.path) || card.dot != col::ok) return v;
    const SuggestMatch m = ConsoleOf(g_current);
    if (!m.console || m.console->preset.empty()) return v;
    const std::wstring sec = SectionForProc(g_current);
    if (HasProfile(sec) || Pending(sec)) return v;
    if (std::find(g_suggestOff.begin(), g_suggestOff.end(), WideToUtf8(sec)) != g_suggestOff.end()) return v;
    if (!g_presetsRead) ReadPresets();
    const auto& list = Presets();
    for (int i = 0; i < (int)list.size(); ++i)
        if (list[i].downloaded && _wcsicmp(FileName(list[i].path).c_str(), Utf8ToWide(m.console->preset).c_str()) == 0)
            v.preset = i;
    std::wstring presetName = v.preset >= 0 ? Utf8ToWide(SplitPresetName(list[v.preset].p.name).title) : L"";
    if (presetName.empty()) {   // not downloaded yet: name it from the file ("console-genesis-composite")
        presetName = Utf8ToWide(m.console->preset.substr(0, m.console->preset.size() - 9));
        std::replace(presetName.begin(), presetName.end(), L'-', L' ');
    }
    v.show = true;
    v.section = sec;
    v.text = L"Suggested for " + Utf8ToWide(m.console->name) + L": " + presetName;
    return v;
}

// "Try it": the preset goes on this game's (or console's) settings like a pick in the Presets menu, so it shows in
// the game at once, Undo on the CRT model card takes it back, and "Save for this game" keeps it. "Get it" first
// downloads the preset library (the person chooses what to add), then tries it when the preset came.
void TrySuggestion() {
    PresetSuggestion v = CurrentSuggestion(BuildCard());
    if (!v.show) return;
    if (v.preset < 0) {
        GetNewPresets();
        ReadPresets();
        v = CurrentSuggestion(BuildCard());
        if (!v.show || v.preset < 0) return;
    }
    const Preset p = Presets()[v.preset].p;
    Select(v.section, g_current.path);
    SetTab(1);
    UsePreset(p);
}

void DismissSuggestion() {
    const PresetSuggestion v = CurrentSuggestion(BuildCard());
    if (!v.show) return;
    g_suggestOff.push_back(WideToUtf8(v.section));
    WriteAppValue(L"app", L"suggest_off", Utf8ToWide(JoinSectionList(g_suggestOff)));
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void PresetCommand(int pick) {
    if (g_dirty) CommitEdit();
    const auto& list = Presets();
    if (pick >= kMenuFirst && pick < kMenuFirst + (int)list.size()) UsePreset(list[pick - kMenuFirst].p);
    else if (pick == kMenuSave) SavePresetDialog();
    else if (pick == kMenuImport) ImportPresetDialog();
    else if (pick == kMenuPaste) PastePreset();
    else if (pick == kMenuBrowse) BrowsePresetsWindow(false);
    else if (pick == kMenuLibrary) GetNewPresets();
    else if (pick == kMenuMore) BrowsePresetsWindow(true);
    else if (pick == kMenuSuggest) {   // 0.38: on brings back the suggestions the person said "Not now" for too
        g_suggestOn = !g_suggestOn;
        WriteAppValue(L"app", L"suggest_presets", g_suggestOn ? L"1" : L"0");
        if (g_suggestOn) {
            g_suggestOff.clear();
            WriteAppValue(L"app", L"suggest_off", L"");
        }
    }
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
    std::vector<std::wstring> presets;
    for (const auto& f : files) {
        const std::wstring l = Lower(f);
        if (l.size() > 9 && l.compare(l.size() - 9, 9, L".phosphor") == 0) presets.push_back(f);
        else other = true;
    }
    if (!presets.empty() && g_tab != 1) SetTab(1);
    for (const auto& f : presets) ImportPresetFile(f);
    if (other)
        ShowMessage(g_hwnd, DlgIcon::Info, L"Only presets can be dropped here",
                    L"These are .phosphor files. To add a game, use Add a game on the Games tab.");
}

void RemovePlayer(int index) {   // index into the list: players, then screen-copy apps
    const auto listed = g_players.Distinct();
    const auto screen = g_screenApps.Distinct();
    if (index < 0 || index >= (int)(listed.size() + screen.size())) return;
    if (index < (int)listed.size()) g_players.Remove(listed[index].path);
    else g_screenApps.Remove(screen[index - listed.size()].path);
    ApplyPlayers();
    if (!Find(g_focus)) g_focus = W_VID_ADD;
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
    g_vidScroll = std::max(0, (int)(g_players.Distinct().size() + g_screenApps.Distinct().size()) - kVisibleVidRows);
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

// A question with a named action button (red: it deletes something); Cancel is the default.
bool Confirm(const std::wstring& title, const std::wstring& body, const wchar_t* action) {
    DlgSpec d;
    d.heading = title;
    d.text = body;
    d.buttons = {{100, action, kDlgDanger}, {IDCANCEL, L"Cancel"}};
    d.defaultId = IDCANCEL;
    return ShowDialog(DialogOwner(), d) == 100;
}

std::wstring SelectedName() {
    if (IsDefaults()) return L"Default settings";
    if (IsVideoSection()) return L"Video players";
    std::wstring name = g_sectionPath.empty() ? g_section : GameName(g_sectionPath, L"");
    if (const SuggestConsole* c = SectionConsoleOf(g_section)) name += L": " + Utf8ToWide(c->name);   // 0.38
    return name;
}

void ResetSettings() {
    ForgetSummaries();
    if (IsDefaults()) {
        if (!Confirm(L"Reset default settings?", L"Games with their own settings are not affected.", L"Reset")) return;
        g_edit = FitToScreen(FactorySettings());
        ChangedEdit();
        return;
    }
    if (IsVideoSection()) {
        if (!Confirm(L"Reset the video look?", L"Video players go back to the original look. Games aren't affected.", L"Reset"))
            return;
        g_edit = FitToScreen(VideoFactorySettings());
        ChangedEdit();
        return;
    }
    if (g_hasProfile && !Confirm(L"Use default settings for " + SelectedName() + L"?",
                                 L"This game's own settings will be deleted.", L"Reset"))
        return;
    DeleteProfile(g_section);
    DropPending(g_section);
    LoadEdit();
    if (SelectedIsLive()) g_edit.enabledAtStart = g_lastStatus.filterOn != 0;
    PushLive();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// "Reset <page>" (0.31): the open page's values go back to the default settings (a game), or to how Phosphor came
// (the default settings, the video look). Undo (on the model card) brings them back.
void ResetPage() {
    const Settings base = IsDefaults() ? FitToScreen(FactorySettings()) : IsVideoSection() ? FitToScreen(VideoFactorySettings()) : LoadSettings("");
    const Settings prev = g_edit;
    ResetPageValues(g_edit, g_page, base);
    PickedEdit(prev);
}

void SaveHotkeys() {
    for (const auto& [key, value] : HotkeyValues(g_hotkeys)) WriteAppValue(L"hotkeys", Utf8ToWide(key).c_str(), Utf8ToWide(value));
    PushLive();   // running games pick them up at once
}

unsigned* HotkeyFor(int id) {
    switch (id) {
    case W_KEY_SETTINGS: return &g_hotkeys.settings;
    case W_KEY_TOGGLE: return &g_hotkeys.toggle;
    case W_KEY_MASK: return &g_hotkeys.mask;
    case W_KEY_RELOAD: return &g_hotkeys.reload;
    case W_KEY_PRESET_PREV: return &g_hotkeys.presetPrev;
    case W_KEY_PRESET_NEXT: return &g_hotkeys.presetNext;
    case W_KEY_COMPARE: return &g_hotkeys.compare;
    case W_KEY_MORE_LINES: return &g_hotkeys.moreLines;
    case W_KEY_FEWER_LINES: return &g_hotkeys.fewerLines;
    }
    return nullptr;
}

const wchar_t* HotkeyLabel(int id) {
    switch (id) {
    case W_KEY_SETTINGS: return L"Open settings";
    case W_KEY_TOGGLE: return L"Filter on/off";
    case W_KEY_MASK: return L"Next mask";
    case W_KEY_RELOAD: return L"Reload settings";
    case W_KEY_PRESET_PREV: return L"Previous preset";
    case W_KEY_COMPARE: return L"Hold to compare";
    case W_KEY_MORE_LINES: return L"More lines";
    case W_KEY_FEWER_LINES: return L"Fewer lines";
    }
    return L"Next preset";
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

void ChangeProfilesFolder();
void CheckForUpdates();
void PresetsButton();
void AddTray();
void RemoveTray();

void Activate(int id, int x) {
    const Widget* w = Find(id);
    if (!w || !w->enabled) return;
    HideTip();
    if (!HotkeyFor(id)) g_capture = W_NONE;
    if (id >= W_TAB_GAMES && id <= W_TAB_ABOUT) SetTab(id - W_TAB_GAMES);
    else if (id == W_TAB_VIDEOS) SetTab(kTabVideos);
    else if (id == W_VID_ON) {
        g_playersOn = !g_playersOn;
        WriteAppValue(L"app", L"video_players", g_playersOn ? L"1" : L"0");
        ApplyPlayers();
    } else if (id == W_VID_SCREEN) {
        g_screenOn = !g_screenOn;
        WriteAppValue(L"app", L"exp.screen_filter", g_screenOn ? L"1" : L"0");
        ApplyPlayers();
    } else if (id == W_VID_LOOK) {
        Select(L"video", L"");
        SetTab(1);
    } else if (id == W_VID_ADD) AddPlayerDialog();
    else if (id == W_VID_MPV) ExportForMpv();
    else if (id >= W_VID_SUGGEST && id < W_VID_SUGGEST + 100) {
        const int i = id - W_VID_SUGGEST;
        if (i < (int)g_suggest.size()) {
            const Suggestion g = g_suggest[i];
            if (g.screen) AddScreenApp(g.path, g.name);
            else AddPlayer(g.path, g.name);
        }
    } else if (id >= W_VID_REMOVE && id < W_VID_REMOVE + 100) RemovePlayer(id - W_VID_REMOVE);
    else if (id == W_OPT_OLDGAMES) {
        g_oldGames = !g_oldGames;
        WriteAppValue(L"app", L"exp.old_games", g_oldGames ? L"1" : L"0");
        SyncScreenFilter();
    }
    else if (id == W_OPT_VIDEOS) {
        g_videosOn = !g_videosOn;
        WriteAppValue(L"app", L"videos", g_videosOn ? L"1" : L"0");
        if (!g_videosOn && IsVideoSection()) Select(L"default", L"");
        ApplyPlayers();
    } else if (id == W_NOT_GAME) {
        MarkCurrentNotGame();
    } else if (id == W_OPEN_CRT) {
        Select(SectionForProc(g_current), g_current.path);
        SetTab(1);
    } else if (id == W_SUGGEST_TRY) {
        TrySuggestion();
    } else if (id == W_SUGGEST_NOT) {
        DismissSuggestion();
    } else if (id == W_EDIT) SetTab(1);
    else if (id == W_REMOVE_SEL) RemoveRow(SelectedRow());
    else if (w->kind == kDropdown) OpenDropdown(id);
    else if (w->kind == kModelRow) PickModel(id - W_MODEL_ROW);
    else if (id == W_MODEL_UNDO) UndoModel();
    else if (id == W_PRESETS) OpenPresetsMenu();
    else if (id == W_PICK_OVER) PickOverGameWindow();
    else if (id == W_FIND) FindLines();
    else if (id == W_UPD_CHECK) CheckForUpdates();
    else if (id == W_BROWSE) PresetsButton();
    else if (id == W_REPORT) SaveReport();
    else if (id == W_UPD_AUTO) SetAutoCheck(!AutoCheckEnabled());
    else if (id == W_SOURCE) ShellExecuteW(g_hwnd, L"open", kSourceUrl, nullptr, nullptr, SW_SHOWNORMAL);
    else if (id == W_SUPPORT) ShellExecuteW(g_hwnd, L"open", kSupportUrl, nullptr, nullptr, SW_SHOWNORMAL);
    else if (id == W_GUIDE) ShellExecuteW(g_hwnd, L"open", GuideUrl(g_tab).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    else if (id == W_CREDITS) g_creditsOpen = !g_creditsOpen;
    else if (id == W_LICENSE || id == W_NOTICES) {
        const std::wstring file = OwnDir() + (id == W_LICENSE ? L"\\LICENSE.txt" : L"\\THIRD-PARTY-NOTICES.txt");
        if ((INT_PTR)ShellExecuteW(g_hwnd, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32)
            ShowMessage(g_hwnd, DlgIcon::Warning, L"Couldn't open the file", L"Open it from Phosphor's folder instead.", file);
    }
    else if (id == W_OPT_CLOSE) {
        g_closeToTray = !g_closeToTray;
        WriteAppValue(L"app", L"close_to_tray", g_closeToTray ? L"1" : L"0");
        if (g_closeToTray) AddTray();
        else RemoveTray();
    } else if (id == W_OPT_STARTUP) SetStartWithWindows(!StartsWithWindows());
    else if (id == W_OPT_TRAYSTART) {
        g_trayStart = !g_trayStart;
        WriteAppValue(L"app", L"start_in_tray", g_trayStart ? L"1" : L"0");
    } else if (id == W_HIDDEN) {
        NotGamesDialog();
    } else if (id == W_OPT_OLED) {
        g_oledCare = !g_oledCare;
        WriteAppValue(L"app", L"oled_care", g_oledCare ? L"1" : L"0");
        PushLive();
    } else if (HotkeyFor(id)) {
        g_capture = g_capture == id ? W_NONE : id;
        g_captureNote.clear();
    } else if (id == W_KEY_RESET) {
        g_hotkeys = Hotkeys{};
        g_captureNote.clear();
        SaveHotkeys();
    } else if (id == W_PROF_OPEN) {
        SHCreateDirectoryExW(nullptr, ProfilesDirW().c_str(), nullptr);
        ShellExecuteW(g_hwnd, L"open", ProfilesDirW().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else if (id == W_PROF_CHANGE) ChangeProfilesFolder();
    else if (id == W_SAVE) SaveForGame();
    else if (id == W_GAME_TOGGLE) ToggleCurrentGame();
    else if (id == W_FILTER) {
        g_edit.enabledAtStart = !ShownFilterOn();
        ChangedEdit();
    } else if (id == W_EVEN) {
        g_edit.evenLines = !g_edit.evenLines;
        ChangedEdit();
    } else if (id == W_TATE) {
        g_edit.verticalGame = !g_edit.verticalGame;
        ChangedEdit();
    } else if (id == W_DITHER) {   // about the game, like Real composite: the model stays
        g_edit.ditherBlend = !g_edit.ditherBlend;
        ChangedEdit();
    } else if (id == W_MASK_SOFT) {
        g_edit.maskSoft = !g_edit.maskSoft;
        g_edit.model = kModelCustom;   // a look value: the CRT models leave it off
        ChangedEdit();
    } else if (id == W_HDR && w->kind == kSwitch) {
        g_edit.hdrOutput = !g_edit.hdrOutput;
        ChangedEdit();
    } else if (id == W_MODEL_SHAPE) {
        // On: the selected model's curve, misconvergence and bezel come in now. Off: they go (flat, no bezel).
        // A model's values changed by hand (Custom) still bring the tube of the model they came from (0.31).
        g_edit.modelShape = !g_edit.modelShape;
        ApplyModelShape(g_edit, g_edit.modelShape ? ShapeModel(g_edit) : kModelCustom);
        ChangedEdit();
    } else if (w->kind == kSegmented) {
        int index = 0;
        while (index + 1 < w->segments && x >= SegmentRect(*w, index).right) ++index;
        SetSegment(id, index);
    } else if (id == W_ADD) AddGameDialog();
    else if (id == W_RESET) {
        if (w->enabled) ResetSettings();
    } else if (id == W_PAGE_RESET) ResetPage();
    else if (id == W_UNINSTALL) UninstallFromApp();
    else if (id == W_WIN_RESET) ResetWindowSize();
    else if (w->kind == kRow) {
        const auto rows = Rows();
        const int index = id - W_ROW;
        if (index == 0) Select(L"default", L"");
        else Select(SectionFor(rows[index].path), rows[index].path);
    }
}

void ChangeProfilesFolder() {
    const std::wstring old = ProfilesDirW();
    const std::wstring dir = ChooseFolder(g_hwnd, L"Choose a folder for your game profiles", old);
    if (dir.empty() || _wcsicmp(dir.c_str(), old.c_str()) == 0) return;
    if (!CopyProfilesInto(old, dir)) {
        ShowMessage(g_hwnd, DlgIcon::Warning, L"Couldn't move your profiles",
                    L"Phosphor can't copy them to that folder. Nothing was changed.", dir);
        return;
    }
    const std::wstring def = Utf8ToWide(DefaultProfilesDir());
    WriteAppValue(L"paths", L"profiles", _wcsicmp(dir.c_str(), def.c_str()) == 0 ? std::wstring() : dir);
    if (g_dirty) CommitEdit();
    LoadEdit();
    PushLive();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void SetTab(int tab) {
    if (g_dirty) CommitEdit();
    if (tab != g_tab && !g_hidden.path.empty()) {
        g_hidden = ProcInfo{};
        Rescan();   // the next most likely game, if any
    }
    g_tab = tab;
    if (tab == 0) g_updNotice = false;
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

// Check at startup (About): a switch, on by default. Turning it off keeps the last check's date.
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

// Update channel (About): Experimental asks first. A new channel is checked at once; installing still asks.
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
    g_updNotice = g_presetsNew > 0 && g_tab != 0;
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

// The game's shortcut: Phosphor's window comes up over it, on the CRT filter tab with that game selected.
void OpenOverGame(DWORD pid) {
    HWND front = GetForegroundWindow();
    if (front == g_hwnd) return;
    const bool over = g_over.game != nullptr;
    g_over.game = front ? GetAncestor(front, GA_ROOT) : nullptr;
    if (PickerOpen()) g_over.before = over ? g_over.before : SW_SHOW;   // as it was before the panel hid it
    else g_over.before = !IsWindowVisible(g_hwnd) ? SW_HIDE : IsIconic(g_hwnd) ? SW_MINIMIZE : SW_SHOW;
    if (IsWindowEnabled(g_hwnd)) {   // else a dialog is open: it comes up as it is
        if (g_hasCurrent && pid == g_current.pid && g_games.Contains(g_current.path)) {
            Select(SectionForProc(g_current), g_current.path);
            SetTab(1);
        } else if (IsPlayerPid(pid) || (g_videosOn && !(g_hasCurrent && pid == g_current.pid))) {
            Select(L"video", L"");
            SetTab(1);
        }
    }
    g_over.topmost = g_over.game && (GetWindowLongPtrW(g_over.game, GWL_EXSTYLE) & WS_EX_TOPMOST);
    ShowWindow(g_hwnd, IsIconic(g_hwnd) ? SW_RESTORE : SW_SHOW);
    if (g_over.topmost) SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    HWND window = GetLastActivePopup(g_hwnd);
    BringWindowToTop(window);
    if (!SetForegroundWindow(window) || GetForegroundWindow() != window) {
        // Windows keeps the game in front when the shortcut came through the screen copy, which isn't the program in
        // front: as part of the game's input, Phosphor may.
        const DWORD thread = g_over.game ? GetWindowThreadProcessId(g_over.game, nullptr) : 0;
        if (thread && AttachThreadInput(GetCurrentThreadId(), thread, TRUE)) {
            BringWindowToTop(window);
            SetForegroundWindow(window);
            AttachThreadInput(GetCurrentThreadId(), thread, FALSE);
        }
    }
}

// The same shortcut in Phosphor's window, or the end of Pick over the game: back to the game, and Phosphor's window as it was.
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
    else if (!IsWindowVisible(g_hwnd))   // Pick over the game hid it. Right behind a topmost game it would become topmost too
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

// Tooltips: plain sentences that wrap by themselves (no line breaks inside). An optional title goes before a "\n".
// One or two short sentences; what needs more goes in docs/GUIDE.md.
const wchar_t* TipText(int id) {
    if (id >= W_VID_REMOVE && id < W_VID_SUGGEST) return L"An open player keeps the filter until closed.";
    switch (id) {
    case W_GAME_PICK: return L"Which settings you're editing.";
    case W_LINES:
        if (IsVideoSection()) return L"480p for most videos; 288p/576p for European TV.";
        return L"The console's line count. 3D: upscale in the emulator.";
    case W_FIND: return L"Detects the game's resolution.";
    case W_CONTENT: return L"3D smooths edges; Pixel art stays crisp.";
    case W_MASK: return L"The tube's color pattern\nGrille: Trinitron, PVM. Slot: arcade. Dot: home TVs.";
    case W_MASKSIZE: return L"Pixels per color group. Models and presets pick it for you.";
    case W_SCAN: return L"Darkness between lines.";
    case W_MASKSTR: return L"Higher: more CRT, darker.";
    case W_HIGHLIGHT: return L"Higher keeps the pattern visible in whites.";
    case W_HDR:
        return kExperimentalBuild ? L"Brighter picture under the mask. DirectX 11/12 and Vulkan only. Switches Windows HDR."
                                  : L"Brighter picture under the mask. DirectX 11/12 only. Switches Windows HDR.";
    case W_MASK_SOFT: return L"Keeps stripes visible in brights. Grille only.";
    case W_TATE: return L"Vertical scanlines, for vertical arcade games.";
    case W_COMPOSITE: return L"Composite-cable rainbows and blending. Pick the console.";
    case W_DITHER: return L"Makes dithering look see-through. Set exact Resolution first.";
    case W_LEVELS: return L"Limited only if blacks look gray.";
    case W_BLACK: return L"Lifts black for very dark games.";
    case W_GLOW: return L"Glow around bright areas.";
    case W_BLUR: return L"Analog-style horizontal blur.";
    case W_BRIGHT: return L"Offsets darkening from scanlines and mask.";
    case W_CURVETYPE: return L"Round: most TVs. Flat top: Trinitron, PVM, BVM.";
    case W_CONVERGE: return L"Color fringing toward the corners.";
    case W_FOCUS: return L"Softer corners.";
    case W_HDR_WHITE: return L"HDR games: match the game's paper white.";
    case W_BEZEL: return L"A reflective frame around the picture.";
    case W_BEZEL_COLOR: return L"Black: pixels off on OLED. Dark gray: faint light.";
    case W_BEZEL_EXT: return L"Picture size\nFull: bezel if room. Fit: shrink picture. Fill: side bars.";
    case W_BEZEL_GLOW: return L"Picture glow on the inner border.";
    case W_MODEL_SHAPE: return L"Use the model's curve and bezel.";
    case W_SHAPE: return L"Auto skips black bars. 4:3 fixes stretched games.";
    case W_EVEN: return L"Equal scanlines; picture may shrink slightly.";
    case W_CABLE: return L"RGB is sharpest; Composite and RF softest.";
    case W_RING: return L"Halos along sharp edges.";
    case W_GAMMA: return L"Higher: deeper shadows. 2.20: unchanged. CRTs: about 2.4.";
    case W_TEMP: return L"6500 K: standard. 9300 K: bluer, Japanese TVs.";
    case W_PHOS: return L"Regional TV colors. Japanese also sets 9300 K.";
    case W_GAME_TOGGLE: return L"Off: game is left alone.";
    case W_SUGGEST_TRY:
        return CurrentSuggestion(BuildCard()).preset < 0 ? L"Downloads the preset library, then tries this one."
                                                         : L"Undo is on the CRT filter tab.";
    case W_SUGGEST_NOT: return L"No more suggestions for this game.";
    case W_NOT_GAME: return g_hidden.path.empty() ? L"Hides it from the Games tab. Undoable." : nullptr;
    case W_REMOVE_SEL: return L"Removes the game and its settings.";
    case W_RESET:
        if (IsVideoSection()) return L"Original video look.";
        return IsDefaults()   ? L"Original defaults. Games with own settings keep them."
               : g_hasProfile ? L"Deletes this game's settings; uses defaults."
                              : L"Discards unsaved changes.";
    case W_SAVE: return L"Saves for this game; later changes auto-save.";
    case W_PAGE_RESET: return L"Resets this page only. Undoable.";
    case W_OPT_CLOSE: return L"Off: closing quits, and running games lose the filter.";
    case W_OPT_STARTUP: return L"Turn off before deleting Phosphor's folder.";
    case W_OPT_VIDEOS: return L"Filter video players too.";
    case W_OPT_OLDGAMES: return L"Full screen only. Not with anti-cheat.";
    case W_VID_LOOK: return L"Shared by all players, separate from games.";
    case W_VID_SCREEN: return L"Filters a screen copy; loads into nothing.";
    case W_VID_MPV: return L"Shader for mpv without Phosphor. Re-export after changes.";
    case W_VID_ADD: return L"Choose the player's .exe.";
    case W_OPT_OLED: return L"Shifts pixels against OLED burn-in. Some screens already do.";
    case W_CURVE: return L"0% is flat.";
    case W_OPT_THEME: return L"Match Windows follows Windows.";
    case W_PICK_OVER: return L"Try looks live over the game.";
    case W_PRESETS: return L"Save and share looks. Drop .phosphor files here.";
    case W_MODEL_UNDO: {
        static std::wstring tip;
        tip = L"Back to " + std::wstring(ModelName(g_undo.before.model)) + L" and the values you had.";
        return tip.c_str();
    }
    case W_MODEL_SAMPLE: return L"Sample: actual size left, 4x right.";
    case W_WIN_RESET: return L"Default window size.";
    case W_OPT_TEXTSIZE: return L"Also changes the window's opening size.";
    case W_KEY_TOGGLE: case W_KEY_MASK: case W_KEY_RELOAD: return L"Click, then press keys.";
    case W_KEY_PRESET_PREV: case W_KEY_PRESET_NEXT: return L"Click, press keys. Needs Phosphor open.";
    case W_KEY_MORE_LINES: case W_KEY_FEWER_LINES: return L"Click, press keys. In game: one line per press, hold to speed up.";
    case W_KEY_SETTINGS: return L"Opens over the game; press again to return.";
    case W_KEY_COMPARE: return L"Click, press keys. Hold in game to compare.";
    case W_BROWSE: return g_presetsNew > 0 ? L"Preview new presets before adding." : L"Ready-made looks. Use applies to the selected game.";
    case W_REPORT: return L"Game not filtered? Saves a text file to send for help. Phosphor sends nothing.";
    case W_UPD_AUTO: return L"Daily GitHub check for updates, presets (sees your IP). Installs nothing.";
    case W_UPD_CHANNEL: return L"Experimental: early features that may break.";
    case W_SOURCE: return L"Opens the GitHub page.";
    case W_SUPPORT: return L"Opens ko-fi.com/eek9x.";
    case W_PROF_CHANGE: return L"Copies profiles to a new folder.";
    case W_GUIDE: return L"Opens the guide.";
    default: return nullptr;
    }
}

// What a point is about, for the tooltip: a control, or the label that belongs to it. `anchor` gets the area the tooltip
// must not cover.
int TipTarget(int x, int y, RECT* anchor = nullptr) {
    const int hit = HitTest(x, y);
    if (hit != W_NONE && TipText(hit)) {
        if (anchor) *anchor = Find(hit)->rc;
        return hit;
    }
    for (const auto& l : g_labels)
        if (Inside(l.rc, x, y) && TipText(l.id)) {
            if (anchor) {
                *anchor = l.rc;
                if (const Widget* w = Find(l.id)) UnionRect(anchor, anchor, &w->rc);
            }
            return l.id;
        }
    return W_NONE;
}

// A label that switches its control when clicked.
int LabelSwitch(int x, int y) {
    for (const auto& l : g_labels)
        if (Inside(l.rc, x, y))
            if (const Widget* w = Find(l.id))
                if ((w->kind == kSwitch || w->kind == kCheck) && w->enabled) return l.id;
    return W_NONE;
}

void SplitTip(const std::wstring& s, std::wstring& title, std::wstring& body) {
    const size_t nl = s.find(L'\n');
    if (nl == std::wstring::npos) title.clear(), body = s;
    else title = s.substr(0, nl), body = s.substr(nl + 1);
}

constexpr float kTipW = 320, kTipPadX = 12, kTipPadY = 9;

LRESULT CALLBACK TipProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r;
        GetClientRect(hwnd, &r);
        Fill(dc, r, g_dark ? col::hover : col::surface);
        HPEN edge = CreatePen(PS_SOLID, 1, col::border);
        HGDIOBJ op = SelectObject(dc, edge), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, r.left, r.top, r.right, r.bottom, Px(12), Px(12));
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(edge);
        wchar_t text[1024];
        GetWindowTextW(hwnd, text, 1024);
        std::wstring title, body;
        SplitTip(text, title, body);
        SetBkMode(dc, TRANSPARENT);
        RECT t{r.left + Px(kTipPadX), r.top + Px(kTipPadY), r.right - Px(kTipPadX), r.bottom - Px(kTipPadY)};
        if (!title.empty()) {
            RECT m = t;
            SelectObject(dc, g_fontStrong);
            DrawTextW(dc, title.c_str(), -1, &m, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
            Text(dc, title, t, g_fontStrong, col::text, DT_LEFT | DT_WORDBREAK);
            t.top = m.bottom + Px(4);
        }
        Text(dc, body, t, g_fontBody, col::text, DT_LEFT | DT_WORDBREAK);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void HideTip() {
    KillTimer(g_hwnd, kTipTimer);
    KillTimer(g_hwnd, kTipHideTimer);
    if (g_tip) ShowWindow(g_tip, SW_HIDE);
}

void ShowTip() {
    {   // only if the pointer is still over the same thing (the page may have changed under it)
        POINT c;
        GetCursorPos(&c);
        ScreenToClient(g_hwnd, &c);
        RECT a{};
        if (TipTarget(c.x, PageY(c.y), &a) != g_tipFor) return;
        g_tipAnchor = a;
    }
    const wchar_t* text = TipText(g_tipFor);
    if (!text) return;
    if (!g_tip) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = TipProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"PhosphorTip";
        RegisterClassExW(&wc);
        g_tip = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"PhosphorTip", L"", WS_POPUP, 0, 0, 10, 10,
                                g_hwnd, nullptr, wc.hInstance, nullptr);
    }
    SetWindowTextW(g_tip, text);
    std::wstring title, body;
    SplitTip(text, title, body);
    HDC dc = GetDC(g_tip);
    const int inner = Px(kTipW - 2 * kTipPadX);
    RECT mb{0, 0, inner, 0}, mt{0, 0, inner, 0};
    SelectObject(dc, g_fontBody);
    DrawTextW(dc, body.c_str(), -1, &mb, DT_CALCRECT | DT_LEFT | DT_NOPREFIX | DT_WORDBREAK);
    int h = mb.bottom, w = mb.right;
    if (!title.empty()) {
        SelectObject(dc, g_fontStrong);
        DrawTextW(dc, title.c_str(), -1, &mt, DT_CALCRECT | DT_LEFT | DT_NOPREFIX | DT_WORDBREAK);
        h += mt.bottom + Px(4);
        w = std::max(w, (int)mt.right);
    }
    ReleaseDC(g_tip, dc);
    w += Px(2 * kTipPadX) + 2;
    h += Px(2 * kTipPadY) + 2;
    // Under the control (never over it), kept inside Phosphor's window; above it when there's no room below.
    RECT a = g_tipAnchor;
    a.top = ClientY(a.top);   // page to client coordinates
    a.bottom = ClientY(a.bottom);
    MapWindowPoints(g_hwnd, nullptr, reinterpret_cast<POINT*>(&a), 2);
    RECT win;
    GetWindowRect(g_hwnd, &win);
    POINT pt;
    GetCursorPos(&pt);
    int x = std::clamp((int)pt.x - Px(16), (int)win.left + Px(8), std::max((int)win.left + Px(8), (int)win.right - w - Px(8)));
    int y = a.bottom + Px(6);
    if (y + h > win.bottom - Px(4)) y = a.top - Px(6) - h;
    SetWindowRgn(g_tip, CreateRoundRectRgn(0, 0, w + 1, h + 1, Px(12), Px(12)), FALSE);   // rounded, radius 6
    SetWindowPos(g_tip, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_tip, nullptr, TRUE);
    SetTimer(g_hwnd, kTipHideTimer, 12000, nullptr);
}

// The pointer moved: start the half-second wait for a new target, or hide the tooltip.
void TrackTip(int x, int y) {
    RECT anchor{};
    const int target = (g_pressed != W_NONE || g_dragSlider != W_NONE) ? W_NONE : TipTarget(x, y, &anchor);
    if (target == g_tipFor) return;
    HideTip();
    g_tipFor = target;
    g_tipAnchor = anchor;
    if (target != W_NONE) SetTimer(g_hwnd, kTipTimer, 500, nullptr);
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
    const int view = ClientH(), margin = Px(8);
    if (w->rc.top < Px(kNavH)) return;   // a tab: always in view
    if (w->rc.top - margin < g_scrollY + Px(kNavH)) ScrollTo(w->rc.top - margin - Px(kNavH));
    else if (w->rc.bottom + margin > g_scrollY + view) ScrollTo(w->rc.bottom + margin - view);
}

void ApplyZoom(float zoom) {
    g_zoom = std::clamp(zoom, kMinZoom, 4.f);
    g_scale = DpiScale() * g_zoom;
    MakeFonts();
}

// Lists (games, CRT models) are one stop each: the selected row, else the first. Arrows move inside them.
std::vector<int> FocusOrder() {
    std::vector<int> out;
    const int selRow = W_ROW + std::max(0, SelectedRow());
    const int selModel = W_MODEL_ROW + std::clamp(g_edit.model, 0, kModelCount - 1);
    bool rowsAdded = false, modelsAdded = false;
    for (const auto& w : g_widgets) {
        if (!w.enabled) continue;
        if (w.kind == kRow) {
            if (!rowsAdded) out.push_back(g_focus >= W_ROW && g_focus < W_REMOVE && Find(g_focus) ? g_focus : Find(selRow) ? selRow : w.id);
            rowsAdded = true;
        } else if (w.kind == kModelRow) {
            if (!modelsAdded) out.push_back(selModel);
            modelsAdded = true;
        } else {
            out.push_back(w.id);
        }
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
    auto it = std::find(order.begin(), order.end(), g_focus);
    int i = it == order.end() ? (dir > 0 ? -1 : 0) : (int)(it - order.begin());
    i = (i + dir + (int)order.size()) % (int)order.size();
    g_focus = order[i];
    g_keyboardFocus = true;
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void KeyAdjust(int dir) {
    const Widget* w = Find(g_focus);
    if (!w) return;
    if (w->kind == kSlider) StepSlider(w->id, dir);
    else if (w->kind == kDropdown && w->id != W_GAME_PICK) StepValue(w->id, dir);
    else if (w->kind == kDropdown) {
        const int n = (int)Rows().size(), next = std::clamp(std::max(0, SelectedRow()) + dir, 0, n - 1);
        const auto rows = Rows();
        if (next == 0) Select(L"default", L"");
        else Select(SectionFor(rows[next].path), rows[next].path);
    } else if (w->kind == kModelRow) {
        int slot = 0;
        for (int i = 0; i < kModelSlots; ++i)
            if (kModelOrder[i] == w->id - W_MODEL_ROW) slot = i;
        slot = std::clamp(slot + dir, 0, kModelSlots - 1);
        PickModel(kModelOrder[slot]);
        g_focus = W_MODEL_ROW + kModelOrder[slot];
    }
    else if (w->kind == kSegmented) {
        int current = SegmentIndex(w->id);
        int next = std::clamp(current + dir, 0, w->segments - 1);
        if (current < 0) next = dir > 0 ? 0 : w->segments - 1;
        SetSegment(w->id, next);
    } else if (w->kind == kRow) {
        int index = w->id - W_ROW + dir;
        const int count = (int)Rows().size();
        if (index < 0 || index >= count) return;
        if (index < g_listScroll) g_listScroll = index;
        if (index >= g_listScroll + kVisibleRows) g_listScroll = index - kVisibleRows + 1;
        Layout();
        g_focus = W_ROW + index;
        Activate(g_focus, 0);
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
    if (g_tip) HideTip();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// Options > Window, Reset size: back to the default size for the text size, keeping the top-left corner.
void ResetWindowSize() { SetTextSize(g_textSize); }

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
    case WM_COMMAND:   // the Presets menu's commands, also sent by UI tests (the menu itself is modal)
        if (lp == 0 && g_tab == 1 && LOWORD(wp) >= kMenuSave && LOWORD(wp) < kMenuFirst + kMenuPresets) {
            PresetCommand(LOWORD(wp));
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        break;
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
            if (g_updState == kUpdIdle) StartAutoUpdateCheck(hwnd, kMsgAutoUpdate, kMsgLibraryQuiet);
        } else if (wp == kTipTimer) {
            KillTimer(hwnd, kTipTimer);
            ShowTip();
        } else if (wp == kTipHideTimer) {
            HideTip();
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
    case WM_SHOWWINDOW:   // from the tray, by the shortcut or by starting Phosphor again, with the panel of Pick over the game open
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
        TrackTip(x, y);
        int hit = HitTest(x, y);
        if (hit != g_hover || (Find(hit) && Find(hit)->kind == kSegmented)) {
            g_hover = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_tracking = false;
        HideTip();
        g_tipFor = W_NONE;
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
        int hit = HitTest(x, y);
        if (hit == W_NONE) hit = LabelSwitch(x, y);
        const Widget* w = Find(hit);
        if (!w || !w->enabled) return 0;
        if (hit == g_closedList.id && (LONG)((DWORD)GetMessageTime() - g_closedList.at) <= 0) return 0;   // the press that closed its list
        if (msg == WM_LBUTTONDBLCLK && hit == W_NOT_GAME) return 0;   // its second click would undo the first
        if (msg == WM_LBUTTONDBLCLK && w->kind == kRow) {
            Activate(hit, x);
            SetTab(1);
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
        if (g_tab == kTabVideos && Inside(VidListRect(), pt.x, pt.y) && (int)PlayerRows().size() > kVisibleVidRows) {
            g_vidScroll += GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1;
            Layout();
            g_hover = HitTest(pt.x, pt.y);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (g_tab == 0 && Inside(ListRect(), pt.x, pt.y) && (int)Rows().size() > kVisibleRows) {
            g_listScroll += GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1;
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
                if (w->kind == kSegmented) {
                    SetSegment(w->id, (std::max(0, SegmentIndex(w->id)) + 1) % w->segments);
                }
                else Activate(g_focus, 0);
                g_keyboardFocus = true;
            }
            return 0;
        case VK_LEFT:
        case VK_DOWN:
            g_keyboardFocus = true;
            KeyAdjust(-1 * (wp == VK_DOWN && Find(g_focus) && (Find(g_focus)->kind == kRow || Find(g_focus)->kind == kModelRow || Find(g_focus)->kind == kDropdown) ? -1 : 1));
            return 0;
        case VK_RIGHT:
        case VK_UP:
            g_keyboardFocus = true;
            KeyAdjust(wp == VK_UP && Find(g_focus) && (Find(g_focus)->kind == kRow || Find(g_focus)->kind == kModelRow || Find(g_focus)->kind == kDropdown) ? -1 : 1);
            return 0;
        case VK_DELETE:
            if (const Widget* w = Find(g_focus))
                if (w->kind == kRow && w->id > W_ROW) RemoveRow(w->id - W_ROW);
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
    case kMsgLibrary:
        OnLibraryResult(reinterpret_cast<LibraryResult*>(lp));
        return 0;
    case kMsgLibraryQuiet:
        OnQuietLibraryResult(reinterpret_cast<LibraryResult*>(lp));
        return 0;
    case kMsgProcessExit:
        if ((DWORD)wp == g_hdrPlayer) PlayerHdrOff();
        if (g_hasCurrent && (DWORD)wp == g_current.pid) {
            // Unsaved changes for that game end with it.
            const std::wstring sec = SectionFor(g_current.path);
            if (g_section == sec && !g_hasProfile) {
                DropPending(sec);
                LoadEdit();
            } else {
                DropPending(sec);
            }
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
// `Phosphor.exe --screenshot-demo games|videos|filter|options|about` opens the normal window on that tab with made-up
// games and a made-up running game. It touches nothing outside its own folder: no Vulkan loader setting, Apps entry,
// tray icon, foreground hook, process scan, game module or update check.
int ScreenshotDemoTab(int argc, wchar_t** argv) {
    if (argc < 3 || _wcsicmp(argv[1], L"--screenshot-demo") != 0) return -1;
    const wchar_t* names[] = {L"games", L"filter", L"options", L"about", L"videos"};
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
        SaveProfile(SectionFor(g.path), st);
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
    g_notGames = ReadAppValue(L"not_games", L"");
    g_suggestOn = ReadAppValue(L"suggest_presets", L"1") != L"0";   // 0.38
    g_suggestOff = ParseSectionList(WideToUtf8(ReadAppValue(L"suggest_off", L"")));
    // Windows HDR that Phosphor turned on before it ended without turning it off again (a crash): off now.
    RestoreWindowsHdr();
    SetNotGameList(g_notGames);
    g_videosOn = ReadAppValue(L"videos", L"0") == L"1";
    g_playersOn = ReadAppValue(L"video_players", L"1") != L"0";
    g_screenOn = ReadAppValue(L"exp.screen_filter", L"0") == L"1";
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
    LoadEdit();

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
    if (!PlayersActive() && !g_players.Empty()) PushVideoLive(LoadVideoSettings());   // players stay off on reopen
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
