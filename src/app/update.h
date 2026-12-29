// Update check and install. The check runs when the person presses a button on the Games tab, and (0.39, can be turned
// off) once a day when Phosphor starts. Nothing downloads or installs without the person's click.
//
// The channel is the `builds` branch of Phosphor's GitHub repository: latest.json names the newest version, its notes,
// the portable zip and the zip's SHA-256. Both are read through GitHub's contents API of the public repository, with no
// account or token. When the API says its hourly limit is reached, they come from raw.githubusercontent.com instead.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "../common/preset.h"

namespace phosphor {

struct UpdateResult {
    enum Kind { kUpToDate, kNewer, kError, kReady } kind = kError;
    std::wstring version;   // newest version (kNewer, kReady)
    std::wstring notes;     // its release notes
    std::wstring message;   // kError: one plain sentence; kUpToDate: "Phosphor 0.8.1 is up to date."
    std::wstring zip;       // file name of the portable zip
    std::string sha256;     // lower-case hex; when empty, the download is refused
    std::wstring newDir;    // kReady: the unpacked new files
    bool experimental = false;   // the offered build is the Experimental one
    bool channelSwitch = false;  // it's the other channel's build (offered whatever its version)
    // 0.32: the Experimental channel was chosen but has no build (no experimental features right now), so this result
    // is Stable's: `experimental` is false, and channelSwitch means "Go back to Stable" for the Experimental app.
    bool noExperimental = false;
};

// Both run on a worker thread and post `msg` to `hwnd` with a heap UpdateResult* in lParam (the receiver deletes it).
void StartUpdateCheck(HWND hwnd, UINT msg);
// 0.39: the start-up check. On by default; at most one a day; it only notes that a newer version exists and never
// downloads or installs. Settings live in update.ini: AutoCheck=0 (off) and LastCheck=<unix seconds of the last answer>.
bool AutoCheckEnabled();
bool SetAutoCheckEnabled(bool on);
long long LastAutoCheck();   // 0 when never
// Whether a start-up check is due: on, and never done, a day ago, or the clock went back past the last one.
bool AutoCheckDue(bool enabled, long long last, long long now);
// Whether a check result deserves a notice: a newer build on the person's own channel (not an offer to switch channel).
bool AutoNoticeWanted(const UpdateResult& r);
// Milliseconds to wait after start (10000; tests may shorten it with PHOSPHOR_TEST_AUTO_CHECK_DELAY_MS).
unsigned AutoCheckDelayMs();
// Starts the check on a low-priority worker thread when one is due (same message and result as StartUpdateCheck, with
// shorter timeouts); returns false, doing nothing, when it is off, not due yet, or PHOSPHOR_TEST_NO_AUTO_CHECK is set.
// 0.52: once it got an answer, it also looks for new presets (QuietLibraryCheckWanted) and posts `libraryMsg`.
bool StartAutoUpdateCheck(HWND hwnd, UINT msg, UINT libraryMsg);

// Downloads, verifies and unpacks `newer` (a kNewer result) into Data\update\new, and backs up the settings.
void StartUpdateDownload(HWND hwnd, UINT msg, const UpdateResult& newer);

// Swaps the unpacked files in (the old ones are renamed *.old) and starts the new Phosphor.exe with /updated <pid>.
// On any failure it puts the old files back and returns false with a message. On success the caller exits.
bool InstallUpdate(const UpdateResult& ready, std::wstring& error);

// At start: removes what an earlier update left (*.old files that are free now, Data\update). Returns true when this
// start follows an update (/updated on the command line).
void CleanUpAfterUpdate();
// Deletes the downloaded update in Data\update (what Phosphor put there), if one was started and not finished.
void ClearUpdateDir();

// Earlier builds kept a GitHub access token in update.ini (Token=, TokenEnc=) for the then-private repository. Each
// update or preset check removes a leftover one and keeps every other line.
void ForgetOldToken();

// Update channels: Stable (latest.json, the default) or Experimental (latest-experimental.json), kept in update.ini.
const wchar_t* ChannelFile(bool experimental);
bool ExperimentalChannel();
bool SetExperimentalChannel(bool on);
// Whether a check offers `latest` to a build of `current`: newer on the same channel, or any version of the other channel.
bool OffersInstall(const std::wstring& latest, const std::wstring& current, bool buildExperimental, bool wantExperimental);

// 0.32: Experimental is published only while experimental features exist, and then each publish matches Stable's version.
// The channel is empty when its file is missing or older than Stable's (left over from before the last Stable publish).
bool ExperimentalChannelEmpty(bool haveExperimental, const std::wstring& experimentalVersion, const std::wstring& stableVersion);
// What a check says when the Experimental channel is empty: it gives Stable.
const wchar_t* NoExperimentalText();

// ---------------------------------------------------------------- preset library (0.21)
// "Get new presets": reads presets/library.txt on the builds branch (see src/common/library.h), downloads the
// presets that are new or changed, checks each against its SHA-256 and reads it with ReadPreset. Nothing is written:
// the app saves the items the person agrees to with SaveLibraryPresets.
struct LibraryItem {
    std::string file;      // "sony-pvm.phosphor" (checked name)
    std::string bytes;     // exactly as downloaded (its SHA-256 matched)
    Preset preset;
    bool update = false;   // replaces a downloaded preset with a changed version
    bool removed = false;  // the person removed it earlier
};
struct LibraryResult {
    bool ok = false;
    std::wstring message;              // !ok: one plain sentence
    long version = 0;                  // index version
    std::vector<LibraryItem> items;    // new, changed and removed presets this Phosphor can use
    int needsNewer = 0;                // presets that need a newer Phosphor (not downloaded)
    bool suggestUpdated = false;       // 0.38: a newer suggestions list was saved (Presets\Downloaded\suggest.txt)
};
// Runs on a worker thread and posts `msg` to `hwnd` with a heap LibraryResult* in lParam (the receiver deletes it).
void StartPresetLibraryCheck(HWND hwnd, UINT msg);
// 0.52: the same without being asked (the daily check, opening the presets list). It saves nothing but the date and
// leaves removed presets and the suggestions list alone. When the library didn't change it reads one small file.
void StartQuietLibraryCheck(HWND hwnd, UINT msg);
// Only for people who added presets from the library before, and while "Check once a day at startup" is on.
bool QuietLibraryCheckWanted();
// Not added yet, and not removed by the person. A check's answer can be older than what they did meanwhile.
bool LibraryItemWaiting(const LibraryItem& item);
// Writes the chosen items into Presets\Downloaded (temporary file, then moved into place) and remembers the index
// version, today's date and which removed presets came back. False when the folder can't be written.
bool SaveLibraryPresets(const LibraryResult& r, const std::vector<LibraryItem>& chosen);
// Presets\Downloaded and its library.ini.
std::wstring LibraryDir();
// Forget a downloaded preset: deletes the file and remembers it as removed, so a check doesn't add it again.
bool RemoveLibraryPreset(const std::wstring& path);
// Date of the last check (as the person's Windows writes long dates), or empty.
std::wstring LibraryLastChecked();

// -1, 0, 1: numeric comparison of dotted versions ("0.10.0" > "0.9.2").
int CompareVersions(const std::wstring& a, const std::wstring& b);

}  // namespace phosphor
