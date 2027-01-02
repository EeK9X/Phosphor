#pragma once
// Settings file: phosphor.ini
//   Windows, portable (a Data folder next to Phosphor's files): <Phosphor folder>\Data\phosphor.ini
//   Windows, standard: %LOCALAPPDATA%\Phosphor\phosphor.ini
//   Linux (test builds): $XDG_CONFIG_HOME/phosphor/phosphor.ini or ~/.config/phosphor/phosphor.ini
//   PHOSPHOR_CONFIG overrides the path on both.
//
// [default] applies to every game. A section named after a game's exe ([conker.exe]) overrides it for that game.

#include <string>
#include <utility>
#include <vector>

namespace phosphor {

constexpr int kHdrGameCopy = 3;   // Settings::hdrGame: HDR through a copy of the screen

struct Settings {
    bool  enabledAtStart = true;
    int   model = 0;             // CRT model preset the values came from (shown by the app): 0 custom, see kModels
    int   baseModel = 0;         // 0.31: the last CRT model picked, kept when the values are changed (model becomes
                                 // Custom): "Tube and bezel" uses its tube. 0 = unknown
    int   sourceLines = 480;     // the game's original line count (240, 480, ...)
    bool  interlaced = false;    // 480i (0.45, Experimental): every other line each frame; needs 400 lines or more
    bool  autoLines = false;     // Resolution: Auto (0.57, Experimental): the lines follow the game, sourceLines until they are found
    int   sourceWidth = 0;       // 0 = derive from the picture's aspect ratio
    int   aspect = 0;            // picture shape: 0 fills the frame, 1 = 4:3 in the middle (side bars), 2 = 16:9,
                                 // 3 = auto: finds black bars around the picture (0.16), 4 = auto, shown as 4:3 (0.43)
    bool  evenLines = false;     // every line gets the same number of screen rows (the picture may shrink a little)
    bool  decimateX = false;     // snap to the source pixel grid horizontally (pixel art)
    bool  lineAverage = true;    // average rows inside a line (3D rendered above the line count)
    float scanStrength = 1.0f;
    float beamMin = 0.16f;       // beam width for black, in line heights
    float beamMax = 0.42f;       // beam width for white
    int   mask = 1;              // 0 off, 1 aperture grille, 2 slot mask, 3 shadow (dot) mask
    int   maskSize = 3;          // screen pixels per color group, one of kMaskSizes
    bool  maskBgr = false;       // blue-green-red order
    float maskStrength = 0.30f;
    float maskHighlights = 0.0f; // 0 = mask fades where it would clip, 1 = full mask in highlights
    bool  maskSoft = false;      // 0.35: grille only; light spread into the dark stripes falls off smoothly from each
                                 // lit stripe instead of filling them evenly
    float blur = 0.20f;
    float glow = 0.0f;
    int   cable = 0;             // 0 RGB, 1 component, 2 S-Video, 3 composite, 4 RF
    float ringing = 0.0f;
    float gamma = 2.2f;          // tube gamma; 2.2 leaves the game's contrast as it is
    float temperature = 6500.0f; // white point, kelvin
    float saturation = 1.0f;
    int   phosphors = 0;         // 0 modern (sRGB), 1 SMPTE-C (US TVs), 2 EBU (European TVs), 3 NTSC-J (Japanese TVs, 0.24)
    float brightness = 1.0f;
    float blackLevel = 0.0f;     // 0..0.1: the tube's brightness knob lifts black (0 = true black; not set by models)
    int   videoLevels = 0;       // 0 full range (PC), 1 limited range 16..235 (video): stretched to full range
    bool  verticalGame = false;  // TATE: a vertical arcade game shown upright, lines run up and down
    bool  hdrOutput = false;     // 0.25: HDR output for SDR Direct3D 11 and 12 games (src/dx/hdr_output.cpp)
    // Games that run in their own HDR (0.44, Experimental, with hdrOutput on): what a 10-bit game's picture is when Phosphor
    // can't tell (0 not said, 1 HDR10, 2 SDR), and how bright the game shows normal white, in nits. 3 (kHdrGameCopy, 0.55,
    // Experimental): Phosphor stays out of the game and shows it in HDR through a copy of the screen.
    int   hdrGame = 0;
    float hdrWhite = 203.0f;     // 80..480
    // Real composite (0.26): the composite and RF cables are modulated onto
    // a color subcarrier and decoded like a TV, which makes rainbows, dot crawl and blends dithering. 0 off (blur only),
    // 1 most consoles (PS1, Saturn, N64), 2 NES and SNES, 3 Mega Drive / Genesis: how the subcarrier's phase moves from
    // line to line and frame to frame. phosphor.ini exp.composite (the name is from the Experimental builds,
    // 0.26 to 0.39, so their setting carries over).
    int   composite = 0;
    bool  ditherBlend = false;   // 0.53: checkerboards and every-other-dot columns become the color they stood for
    // Tube and bezel (0.14): all off by default, kept apart from the look values, and set by a CRT model only when
    // modelShape is on.
    float curve = 0.0f;          // screen curve 0..1: 0 = flat glass, square corners; more bulges the picture and rounds its corners
    int   curveType = 0;         // 0 spherical (most TVs), 1 cylindrical (Trinitron: curved across, flat top to bottom)
    float convergence = 0.0f;    // corner misconvergence 0..1
    float cornerFocus = 0.0f;    // 0..1: the beam widens toward the corners (0.44)
    int   bezel = 0;             // 0 off, 1 home TV, 2 PVM, 3 slim, 4 rounded
    float bezelSize = 1.0f;      // 0.5..1.5, the style's own width = 1
    float bezelReflect = 1.0f;   // 0..2, reflection of the picture on the bezel
    float bezelGlow = 0.3f;      // 0..1, the picture's edge lighting the border inside the bezel
    bool  bezelExtended = false; // the bezel reaches the screen's edges and fills the side bars
    int   bezelColor = 0;        // 0.31: 0 black plastic (pure black away from the picture's light), 1 dark gray (before 0.31)
    bool  bezelFit = false;      // 0.31: the picture shrinks so the whole bezel shows (before 0.31 always); off: the
                                 // picture keeps its size and the bezel uses the room around it
    bool  modelShape = false;    // choosing a CRT model also sets its curve, misconvergence and bezel
};

// CRT model presets. Apply sets every look value (not the source lines or picture shape) from a model, and the tube
// and bezel values only when s.modelShape is on (ApplyModelShape).
enum Model { kModelCustom = 0, kModelPvm, kModelBvm, kModelTrinitron, kModelConsumer, kModelArcade, kModelPc, kModelCount };
const wchar_t* ModelName(int model);
const wchar_t* ModelDescription(int model);
// What Phosphor comes with (and "Reset to factory settings" goes back to): the Sony PVM model. Keys missing from a
// settings file keep the plain values above, so files from older versions look as they did.
Settings FactorySettings();
void ApplyModel(Settings& s, int model);
// Mask sizes, in screen pixels. The models and the preset library are tuned on a screen 2160 pixels tall (4K); FitMask
// gives the size that looks the same on another screen (0.55): 3 px at 4K is 2 px at 1440p and 4 px at 2880.
constexpr int kMaskSizes[] = {2, 3, 4, 6, 8};
constexpr int kMaskScreenHeight = 2160;
bool ValidMaskSize(int size);
int FitMask(int size, int screenHeight);
// The picture's width a cable's blur and echo are worked out from: at most 16:9 (0.55), or a wider screen would smear more
// the wider it is. A width the person set is kept.
double CableWidth(const Settings& s, double width, double lines);
void ApplyModelShape(Settings& s, int model);   // the model's curve, misconvergence and bezel; Custom: all off
// The model whose tube and bezel "Tube and bezel" brings: the model, else the last one picked, else the
// factory model (settings from before 0.31 changed to Custom).
int ShapeModel(const Settings& s);
const wchar_t* BezelName(int bezel);

// The Resolution choices (0.23): TV line counts, then PC monitor modes. A PC mode also fixes the width, so pixel art
// lands on the real pixel grid. VGA's 320 x 200 was drawn twice on a 31 kHz monitor (400 lines), so it is 400 lines of
// 320 pixels. The video look has TV line counts only.
struct ResolutionChoice {
    int lines, width;          // width 0 = follow the picture's shape
    const wchar_t* label;      // shown in the dropdown
    const wchar_t* hint;       // shown after it in the menu
    bool pc;                   // a PC monitor mode (listed after a separator)
    bool interlaced = false;   // 480i (Experimental build)
};
const ResolutionChoice* ResolutionChoices(bool video, int* count);
constexpr int kResolutionAuto = -2;
int ResolutionIndex(const Settings& s, bool video);       // -1 when the values match no choice, or kResolutionAuto
std::wstring ResolutionText(const Settings& s, bool video);   // the choice's label, else "<lines>p" or "<width> x <lines>"
void ApplyResolution(Settings& s, bool video, int index);
// Resolution: Auto. Only the Experimental build's filter follows a game, and only in games (not in videos).
bool FollowsLines(const Settings& s, bool video);
// "Custom", under the choices (0.52). The upper limits are the filter's signal texture (runtime.h).
constexpr int kCustomLinesMin = 120, kCustomLinesMax = 768, kCustomWidthMin = 160, kCustomWidthMax = 1280;
// What was typed: whole numbers, an empty width follows the picture's shape. Outside the limits: false, s unchanged.
bool ApplyCustomResolution(Settings& s, const std::string& lines, const std::string& width);
// The in-game shortcuts (0.56): so many lines more or fewer from any choice, within the limits. The width stays.
void StepLines(Settings& s, int steps);

// The CRT filter tab's pages (0.31, each has a "Reset page" link): copies the values one page shows from `from`.
enum SettingsPage { kPagePicture = 0, kPageScreen, kPageSignal, kPageColor, kPageTube, kPageBezel, kSettingsPages };
void CopyPageValues(int page, const Settings& from, Settings& to);

// Sets one value from a settings file (key in lower case), clamped to its range. Unknown keys and values that are not
// plain numbers are ignored.
void ApplySettingValue(Settings& s, const std::string& key, const std::string& value);

// Every value as a settings file holds it, in the file's order. An empty value: the key is taken out of the file.
std::vector<std::pair<std::string, std::string>> SettingsValues(const Settings& s);

// Path of the settings file (created with defaults by the app).
std::string SettingsPath();
// Folder that holds the settings file and the log.
std::string DataDir();
#ifdef _WIN32
std::string AppFolder();         // folder of Phosphor's files (of the module this runs in)
std::string PortableDataDir();   // <AppFolder>\Data
std::string StandardDataDir();   // %LOCALAPPDATA%\Phosphor
bool IsPortable();               // the Data folder exists
#endif
// Game profiles: one file per game, <exe name>.ini with a [profile] section, in the Profiles folder:
//   portable: <Phosphor folder>\Profiles     standard: %APPDATA%\Phosphor\Profiles (roaming)
//   or the folder set in phosphor.ini [paths] profiles = <folder> (so several Phosphor versions can share one).
std::string ProfilesDir();
// Settings text brought back from a copy, without a [paths] profiles= that isn't a folder on a drive of this PC
// (X:\...): a network address there would have Phosphor contact that computer. `dropped` gets the folder left out.
std::string WithoutRemoteProfiles(const std::string& text, std::string& dropped);
std::string DefaultProfilesDir();
std::string ProfilePath(const std::string& exeName);
// Video players (0.16, the Videos tab): one shared look in phosphor.ini [video], over VideoFactorySettings (the
// Trinitron TV model, 480 lines, Auto shape). The players are listed in <data folder>\players.txt (the same format
// as games.txt).
Settings VideoFactorySettings();
// Screen-copy filter (0.22): phosphor_screen.exe filters the apps in screen_apps.txt (browsers, Store apps) by copying
// the screen, while Options > "Videos tab" and Videos > "Browsers and apps" are on
// ([app] videos=1, exp.screen_filter=1). It draws the [video] look.
constexpr const char* kScreenExe = "phosphor_screen.exe";
std::string ScreenAppsPath();
bool IsScreenApp(const std::string& exeName);
bool ScreenFilterActive();
Settings LoadVideoSettings();
std::string VideoPlayersPath();
bool IsVideoPlayer(const std::string& exeName);   // exe name (any case) is on the players list
// [app] videos=1 (Options, "Videos tab") and video_players is not 0 (the Videos tab's switch).
// While either is off, a listed player that still has Phosphor loaded keeps the filter off.
bool VideoPlayersActive();
// Reads [video] for a listed video player. Otherwise reads [default], then the game's profile (or, from Phosphor 0.6 and older, a [<exe>] section in phosphor.ini).
Settings LoadSettings(const std::string& exeName);
// The default settings or the video look as last saved (0.58: [default saved] and [video saved], only there while the
// look has unsaved changes).
Settings LoadSavedShared(bool video);

// In-game keyboard shortcuts, phosphor.ini [hotkeys]: toggle, mask, reload, preset_prev, preset_next, compare, settings, more_lines,
// fewer_lines, overlay, next_profile = e.g. "Ctrl+F10",
// or "none" for one the person cleared. A shortcut is packed as key code | modifiers << 16 (kModCtrl, kModAlt, kModShift); 0 = none.
constexpr unsigned kModCtrl = 1, kModAlt = 2, kModShift = 4;
struct Hotkeys {
    unsigned toggle = 0x79 | (kModCtrl << 16);   // Ctrl+F10
    unsigned mask = 0x7A | (kModCtrl << 16);     // Ctrl+F11
    unsigned reload = 0x78 | (kModCtrl << 16);   // Ctrl+F9
    // 0.37: the previous or next preset, in the Presets menu's order (the app applies it; it must be open)
    unsigned presetPrev = 0x76 | (kModCtrl << 16);   // Ctrl+F7
    unsigned presetNext = 0x77 | (kModCtrl << 16);   // Ctrl+F8
    unsigned compare = 0x75 | (kModCtrl << 16);      // Ctrl+F6 (0.43): shows the game without the filter while held
    unsigned settings = 0x74 | (kModCtrl << 16);     // Ctrl+F5 (0.54): opens Phosphor over the game, or goes back to it
    // 0.56: the resolution one line up or down, faster while held (the app applies it; it must be open)
    unsigned moreLines = 0xBB | (kModCtrl << 16);    // Ctrl+=, the + key on every keyboard
    unsigned fewerLines = 0xBD | (kModCtrl << 16);   // Ctrl+-
    // 0.58 (the app does both; it must be open)
    unsigned overlay = 0x7B | (kModCtrl << 16);      // Ctrl+F12: Filter Overlay over the game, or closes it
    unsigned nextProfile = 0x72 | (kModCtrl << 16);  // Ctrl+F3: the game's next profile
};
// A new shortcut's default never takes keys already given to another one: it stays unset then.
Hotkeys LoadHotkeys();
std::string HotkeyName(unsigned code);   // "Ctrl+F10"; empty for 0
// The [hotkeys] keys and values as they are saved.
std::vector<std::pair<std::string, std::string>> HotkeyValues(const Hotkeys& h);
unsigned ParseHotkey(const std::string& text);   // 0 if not understood
// Reads one value from phosphor.ini ("" if missing). section and key in lower case.
std::string ReadIniValue(const std::string& section, const std::string& key);
// Text of a default settings file, with comments.
const char* DefaultSettingsText();

}  // namespace phosphor
