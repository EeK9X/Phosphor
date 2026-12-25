#include "install.h"

#include "../common/library.h"
#include "../common/preset.h"

#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "../common/settings.h"
#include "../common/suggest.h"
#include "../common/version.h"
#include "dialog.h"
#include "games.h"
#include "update.h"
#include "windows_hdr.h"

namespace phosphor {

namespace {

const wchar_t* kAppsKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Phosphor";
// Everything the zip holds. Uninstall deletes these and nothing else from Phosphor's folder.
const wchar_t* kAppFiles[] = {L"phosphor_layer.dll", L"phosphor_layer.json", L"phosphor_dx.dll", L"phosphor_dx32.dll",
                              L"phosphor_load32.exe", L"phosphor_screen.exe", L"README.txt", L"LICENSE.txt", L"THIRD-PARTY-NOTICES.txt"};
// Everything Phosphor writes to its data folder.
const wchar_t* kDataFiles[] = {L"phosphor.ini",           L"phosphor.ini.tmp",     L"games.txt",
                               L"games.txt.tmp",          L"phosphor.log",         L"vk_loader_settings.json",
                               L"vk_loader_settings.json.tmp", L"install.ini", L"install.ini.tmp", L"update.ini",
                               L"settings.pre-update.ini", L"settings.pre-update.games.txt",
                               L"players.txt", L"players.txt.tmp", L"settings.pre-update.players.txt",
                               L"screen_apps.txt", L"screen_apps.txt.tmp", L"settings.pre-update.screen_apps.txt"};
// What the settings copy holds.
const wchar_t* kKept[] = {L"phosphor.ini", L"games.txt", L"players.txt", L"screen_apps.txt"};

bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

bool IsDir(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    wchar_t* p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) out = p;
    CoTaskMemFree(p);
    return out;
}

const wchar_t* kBackupName = L"Phosphor Settings";
std::wstring RoamingBackup() { return KnownFolder(FOLDERID_RoamingAppData) + L"\\" + kBackupName; }
// Where Phosphor 0.6 to 0.8.0 put the copy by default.
std::wstring OldRoamingBackup() { return KnownFolder(FOLDERID_RoamingAppData) + L"\\Phosphor"; }
std::wstring DocumentsBackup() { return KnownFolder(FOLDERID_Documents) + L"\\Phosphor Backup"; }
std::wstring AppDir() { return Utf8ToWide(AppFolder()); }
std::wstring StandardDir() { return Utf8ToWide(StandardDataDir()); }
std::wstring PortableDir() { return Utf8ToWide(PortableDataDir()); }

bool SamePath(const std::wstring& a, const std::wstring& b) {
    auto trim = [](std::wstring s) {
        while (!s.empty() && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
        return s;
    };
    return _wcsicmp(trim(a).c_str(), trim(b).c_str()) == 0;
}

// "C:\Users\<you>\AppData\Roaming\Phosphor" -> "AppData\Roaming\Phosphor" (shorter for dialogs).
std::wstring Short(const std::wstring& path) {
    const std::wstring home = KnownFolder(FOLDERID_Profile);
    if (!home.empty() && path.size() > home.size() + 1 && _wcsnicmp(path.c_str(), home.c_str(), home.size()) == 0 &&
        path[home.size()] == L'\\')
        return path.substr(home.size() + 1);
    return path;
}

// ---------------------------------------------------------------- install.ini

struct InstallInfo {
    bool found = false;
    bool portable = true;
    std::wstring backup;
    bool keepOldCopy = false;
};

InstallInfo ReadInstall(const std::wstring& dataDir) {
    InstallInfo info;
    std::ifstream in((dataDir + L"\\install.ini").c_str(), std::ios::binary);
    if (!in) return info;
    info.found = true;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
        if (line.rfind("mode=", 0) == 0) info.portable = line.substr(5) != "standard";
        else if (line.rfind("backup=", 0) == 0) info.backup = Utf8ToWide(line.substr(7));
        else if (line == "keep_old_copy=1") info.keepOldCopy = true;
    }
    return info;
}

bool WriteInstall(const std::wstring& dataDir, bool portable, const std::wstring& backup, bool keepOldCopy = false) {
    return WriteFileUtf8(dataDir + L"\\install.ini",
                         "# How this Phosphor is set up. Written on first start; uninstall removes it.\r\n"
                         "mode=" + std::string(portable ? "portable" : "standard") + "\r\nbackup=" + WideToUtf8(backup) + "\r\n" +
                             (keepOldCopy ? "keep_old_copy=1\r\n" : ""));
}

bool HasSettings(const std::wstring& dir) { return !dir.empty() && Exists(dir + L"\\phosphor.ini"); }

// The settings copy's own folder inside one the person picked.
std::wstring BackupIn(std::wstring picked) {
    while (!picked.empty() && (picked.back() == L'\\' || picked.back() == L'/')) picked.pop_back();
    const std::wstring tail = std::wstring(L"\\") + kBackupName;
    if (picked.empty() || (picked.size() >= tail.size() && _wcsicmp(picked.c_str() + picked.size() - tail.size(), tail.c_str()) == 0))
        return picked;
    return picked + tail;
}

// A settings copy from an earlier install, in one of the places Phosphor saves them by default.
std::wstring FindBackup() {
    for (const std::wstring& d : {RoamingBackup(), OldRoamingBackup(), DocumentsBackup()})
        if (HasSettings(d)) return d;
    return {};
}

// Leaves a profiles folder on another computer out of settings that were just brought back. Returns that folder.
std::wstring DropRemoteProfiles(const std::wstring& ini) {
    std::string text, dropped;
    {
        std::ifstream in(ini.c_str(), std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), {});
    }
    const std::string kept = WithoutRemoteProfiles(text, dropped);
    if (dropped.empty()) return {};
    std::ofstream(ini.c_str(), std::ios::binary | std::ios::trunc) << kept;
    return Utf8ToWide(dropped);
}

// Copies one file. A power cut leaves the old file or the new one, and an unchanged file isn't written again.
bool CopyOver(const std::wstring& from, const std::wstring& to) {
    std::string text, there;
    if (!ReadFileBytes(from, text)) return false;
    return (ReadFileBytes(to, there) && there == text) || WriteFileUtf8(to, text);
}

// A blank file is damaged: it never replaces a copy.
bool CopyKept(const std::wstring& from, const std::wstring& to) {
    if (SamePath(from, to)) return true;
    if (!IsDir(to) && SHCreateDirectoryExW(nullptr, to.c_str(), nullptr) != ERROR_SUCCESS && !IsDir(to)) return false;
    bool ok = true;
    for (const wchar_t* name : kKept) {
        const std::wstring src = from + L"\\" + name, dst = to + L"\\" + name;
        if (Exists(src) && !IsBlankFile(src)) ok = CopyOver(src, dst) && ok;
    }
    return ok;
}

enum class Kind { Profile, Preset };

// The game profiles or presets in a folder (file names). Another program's file with the same ending is told apart by its
// content: Phosphor's hold their section, or the comment a new profile starts with.
std::vector<std::wstring> OwnFiles(const std::wstring& dir, Kind kind) {
    const std::wstring ending = kind == Kind::Profile ? L".ini" : L".phosphor";
    const std::string section = kind == Kind::Profile ? "[profile]" : "[preset]";
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return names;
    do {
        const std::wstring name = fd.cFileName;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || name.size() <= ending.size() ||
            _wcsicmp(name.c_str() + name.size() - ending.size(), ending.c_str()) != 0)
            continue;
        std::ifstream in((dir + L"\\" + name).c_str(), std::ios::binary);
        bool own = false;
        for (std::string line; !own && std::getline(in, line);) {
            if (kind == Kind::Profile && line.rfind("; Phosphor profile for ", 0) == 0) own = true;
            const size_t start = line.find('['), end = line.find(']');   // a byte order mark may come first
            if (start != std::string::npos && start <= 3 && end != std::string::npos && end > start &&
                _stricmp(line.substr(start, end - start + 1).c_str(), section.c_str()) == 0)
                own = true;
        }
        if (own) names.push_back(name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return names;
}

// Copies the game profiles or presets of one folder into another. It never deletes: see ForgetInBackup.
bool CopyOwn(const std::wstring& from, const std::wstring& to, Kind kind, bool replace = true) {
    if (from.empty() || to.empty() || SamePath(from, to)) return true;
    const std::vector<std::wstring> names = OwnFiles(from, kind);
    if (!names.empty() && !IsDir(to) && SHCreateDirectoryExW(nullptr, to.c_str(), nullptr) != ERROR_SUCCESS && !IsDir(to))
        return false;
    bool ok = true;
    for (const auto& n : names) {
        const std::wstring dst = to + L"\\" + n;
        if (!replace && Exists(dst)) continue;   // never overwrite profiles already in a folder the person picked
        ok = CopyOver(from + L"\\" + n, dst) && ok;
    }
    return ok;
}

// Deletes a folder's game profiles or presets, then the folder if nothing else is in it.
void DeleteOwn(const std::wstring& dir, Kind kind) {
    for (const auto& n : OwnFiles(dir, kind)) DeleteFileW((dir + L"\\" + n).c_str());
    RemoveDirectoryW(dir.c_str());
}

// The presets of a Presets folder and of its Downloaded folder, then the folders if empty.
void DeletePresetsIn(const std::wstring& dir) {
    for (const char* file : {kLibraryStateFile, kSuggestFile}) DeleteFileW((dir + L"\\Downloaded\\" + Utf8ToWide(file)).c_str());
    DeleteOwn(dir + L"\\Downloaded", Kind::Preset);
    DeleteOwn(dir, Kind::Preset);
}

// Copies the settings, game profiles and presets of one settings copy into another.
bool CopyBackup(const std::wstring& from, const std::wstring& to) {
    return CopyKept(from, to) && CopyOwn(from + L"\\Profiles", to + L"\\Profiles", Kind::Profile) &&
           CopyOwn(from + L"\\Presets", to + L"\\Presets", Kind::Preset);
}

// Deletes the settings copy's files, then the folder if nothing else is in it.
void DeleteKept(const std::wstring& dir) {
    DeleteOwn(dir + L"\\Profiles", Kind::Profile);
    DeletePresetsIn(dir + L"\\Presets");
    for (const wchar_t* name : kKept) DeleteFileW((dir + L"\\" + name).c_str());
    RemoveDirectoryW(dir.c_str());
}

// False while the copy's drive isn't connected. A copy whose folder was deleted counts as reachable: it is made again.
bool Reachable(const std::wstring& backup) { return IsDir(backup) || IsDir(backup.substr(0, backup.find_last_of(L'\\') + 1)); }

// Moves a settings copy the person didn't want back to "Phosphor Settings (old)" beside it, so a new copy can take its
// place. False when that failed: the old copy is still where it was.
bool SetAside(const std::wstring& dir) {
    std::wstring to = dir + L" (old)";
    for (int n = 2; Exists(to); ++n) to = dir + L" (old " + std::to_wstring(n) + L")";
    if (!CopyBackup(dir, to)) {
        DeleteKept(to);
        return false;
    }
    DeleteKept(dir);
    return true;
}

// Says that settings just brought back kept their game profiles on another computer (DropRemoteProfiles).
void TellRemoteProfiles(const std::wstring& remote) {
    if (!remote.empty())
        ShowMessage(nullptr, DlgIcon::Info, L"Your profiles are now on this PC",
                    L"The settings you brought back kept game profiles on another computer. To use that folder "
                    L"again, choose it in Options.", remote);
}

// Up to 0.46 the settings copy sat loose in the folder the person picked: it moves into a folder of its own there. Where
// that can't be done now (a drive that isn't connected), the next start tries again.
std::wstring MovedBackup(const std::wstring& data, const InstallInfo& info) {
    const std::wstring& saved = info.backup;
    for (const std::wstring& own : {RoamingBackup(), OldRoamingBackup(), DocumentsBackup()})
        if (SamePath(saved, own)) return saved;
    const std::wstring to = BackupIn(saved);
    if (SamePath(saved, to) || !IsDir(saved)) return to;
    const bool move = HasSettings(saved);
    // An earlier try may have left part of the copy there, or another PC its own: only what's missing is added then.
    if (move && !(HasSettings(to) ? CopyOwn(saved + L"\\Profiles", to + L"\\Profiles", Kind::Profile, false) &&
                                        CopyOwn(saved + L"\\Presets", to + L"\\Presets", Kind::Preset, false)
                                  : CopyBackup(saved, to)))
        return to;
    if (WriteInstall(data, info.portable, to, info.keepOldCopy) && move) DeleteKept(saved);
    return to;
}

std::wstring PickFolder(HWND owner, const wchar_t* title, const std::wstring& start) {
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::wstring out;
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dlg->SetTitle(title);
        IShellItem* folder = nullptr;
        if (!start.empty() && IsDir(start) &&
            SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
            dlg->SetFolder(folder);
            folder->Release();
        }
        if (SUCCEEDED(dlg->Show(owner))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                wchar_t* p = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) out = p;
                CoTaskMemFree(p);
                item->Release();
            }
        }
        dlg->Release();
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return out;
}

// ---------------------------------------------------------------- first start

struct FirstRun {
    std::wstring restore;   // settings copy to bring back, or empty
};

constexpr int kLinkPick = 401, kLinkFresh = 402;

// The note and links under the first question: where saved settings come back from, if anywhere.
void SetRestoreLines(const FirstRun& fr, DlgSpec& d) {
    if (fr.restore.empty()) {
        d.note.clear();
        d.links = {{kLinkPick, L"Bring back settings saved by an earlier Phosphor…"}};
    } else {
        d.note = L"Your saved settings come back from " + Short(fr.restore) + L".";
        d.links = {{kLinkPick, L"Use another folder…"}, {kLinkFresh, L"Don't restore"}};
    }
}

bool OnFirstRunLink(FirstRun& fr, HWND dialog, int id, DlgSpec& d) {
    if (id == kLinkFresh) {
        fr.restore.clear();
    } else {
        std::wstring dir = PickFolder(dialog, L"Choose the folder with your saved Phosphor settings",
                                      fr.restore.empty() ? KnownFolder(FOLDERID_Documents) : fr.restore);
        if (dir.empty()) return false;
        if (HasSettings(BackupIn(dir))) dir = BackupIn(dir);   // the folder picked for the copy
        if (!HasSettings(dir)) {
            ShowMessage(dialog, DlgIcon::Warning, L"No Phosphor settings there",
                        L"That folder has no phosphor.ini. Choose the folder that has it.");
            return false;
        }
        fr.restore = dir;
    }
    SetRestoreLines(fr, d);
    return false;
}

// Second first-start question: whether to keep a copy of the settings outside Phosphor's folder, and where.
// Returns false if the person goes back; `place` is empty for no copy.
bool AskCopyPlace(std::wstring& restoring, std::wstring& place) {
    for (;;) {
        DlgSpec d;
        d.heading = L"Keep a copy of your settings?";
        d.text = L"It survives if Phosphor's folder is deleted, and stays up to date.";
        d.choices = {
            {300, L"No copy", L"Everything stays in Phosphor's folder."},
            {301, L"Copy to my Windows account", L"AppData\\Roaming\\Phosphor Settings. Found again on its own.", true},
            {302, L"Copy to a folder…", L"Such as a synced or backed-up folder."},
        };
        if (!restoring.empty()) d.note = L"Your saved settings come back either way.";
        else if (HasSettings(RoamingBackup())) d.note = L"An older copy in your Windows account is kept as Phosphor Settings (old).";
        d.buttons = {{IDCANCEL, L"Back"}};
        d.defaultId = restoring.empty() ? 300 : 301;
        const int pressed = ShowDialog(nullptr, d);
        if (pressed == IDCANCEL) return false;
        if (pressed == 300) return place.clear(), true;
        if (pressed == 301) return place = RoamingBackup(), true;
        std::wstring dir = PickFolder(nullptr, L"Choose a folder for the copy of your Phosphor settings",
                                      restoring.empty() ? KnownFolder(FOLDERID_Documents) : restoring);
        if (dir.empty()) continue;
        place = BackupIn(dir);
        for (const std::wstring& older : {place, dir}) {   // dir: a copy from 0.46 or older
            if (!HasSettings(older) || SamePath(older, restoring)) continue;
            DlgSpec q;
            q.heading = L"Bring back the settings in that folder?";
            q.text = L"An earlier Phosphor left a copy of its settings there.";
            q.choices = {{310, L"Bring them back", L"Your settings, game profiles and presets.", true},
                         {311, L"Start fresh", L"The old copy is kept as Phosphor Settings (old)."}};
            q.buttons = {{IDCANCEL, L"Back"}};
            q.defaultId = 310;
            const int answer = ShowDialog(nullptr, q);
            if (answer == IDCANCEL) place.clear();
            else if (answer == 310) restoring = older;
            break;
        }
        if (!place.empty()) return true;
    }
}

// Moves settings from an earlier standard-mode folder (Phosphor 0.2 to 0.5) into the portable folder, then removes
// that folder and its registry value, so nothing stays outside.
void MoveOldSettingsInto(const std::wstring& portable, bool copySettings) {
    const std::wstring old = StandardDir();
    if (copySettings) CopyKept(old, portable);
    UnregisterLoaderSettingsIn(old);
    for (const wchar_t* name : kDataFiles) DeleteFileW((old + L"\\" + name).c_str());
    RemoveDirectoryW(old.c_str());
}

}  // namespace

bool FirstRunSetup() {
    if (std::getenv("PHOSPHOR_CONFIG")) return true;   // tests: the settings path is given
    if (IsPortable()) {
        const std::wstring dir = PortableDir();
        if (!ReadInstall(dir).found) WriteInstall(dir, true, {});
        return true;
    }
    if (ReadInstall(StandardDir()).found) return true;

    const bool oldSettings = HasSettings(StandardDir());   // from Phosphor 0.2 to 0.5
    FirstRun fr;
    fr.restore = FindBackup();
    for (;;) {
        DlgSpec d;
        d.heading = L"How should Phosphor keep its settings?";
        if (oldSettings) d.text = L"Settings from an earlier Phosphor come along either way.";
        d.choices = {
            {101, L"Portable", L"Everything stays in this folder. Keep Phosphor open while you play.", true},
            {102, L"Standard", L"Settings in AppData and an Apps list entry."},
        };
        SetRestoreLines(fr, d);
        d.onLink = [&fr](HWND dialog, int id, DlgSpec& spec) { return OnFirstRunLink(fr, dialog, id, spec); };
        d.buttons = {{IDCANCEL, L"Cancel"}};
        d.defaultId = 101;
        const int pressed = ShowDialog(nullptr, d);
        if (pressed == IDCANCEL) return false;

        const bool portable = pressed == 101;
        std::wstring backup;
        if (!AskCopyPlace(fr.restore, backup)) continue;   // went back: ask the first question again
        const std::wstring dir = portable ? PortableDir() : StandardDir();
        if (!CreateDirectoryW(dir.c_str(), nullptr) && !IsDir(dir)) {
            ShowMessage(nullptr, DlgIcon::Warning, L"Phosphor can't write here",
                        L"Move Phosphor's folder somewhere you can write to, such as Documents, or choose Standard.",
                        dir);
            continue;
        }
        // A copy that isn't coming back stays, under another name.
        if (HasSettings(backup) && !SamePath(backup, fr.restore) && !SetAside(backup)) {
            RemoveDirectoryW(dir.c_str());
            ShowMessage(nullptr, DlgIcon::Warning, L"Couldn't keep the older copy",
                        L"Phosphor can't write to that folder. The copy there is unchanged. Choose another folder, or No copy.",
                        backup);
            continue;
        }
        if (!fr.restore.empty() && !CopyKept(fr.restore, dir)) {
            if (portable) for (const wchar_t* name : kKept) DeleteFileW((dir + L"\\" + name).c_str());
            RemoveDirectoryW(dir.c_str());
            ShowMessage(nullptr, DlgIcon::Warning, L"Couldn't bring your settings back",
                        L"Phosphor can't read them right now. They are unchanged. Try again, or choose Don't restore.", fr.restore);
            continue;
        }
        if (portable && oldSettings) MoveOldSettingsInto(dir, fr.restore.empty());
        if (!fr.restore.empty()) {
            const std::wstring remote = DropRemoteProfiles(dir + L"\\phosphor.ini");
            CopyOwn(fr.restore + L"\\Profiles", Utf8ToWide(DefaultProfilesDir()), Kind::Profile);
            CopyOwn(fr.restore + L"\\Presets", Utf8ToWide(PresetsDir()), Kind::Preset);
            TellRemoteProfiles(remote);
        }
        WriteInstall(dir, portable, backup);
        MirrorBackup();
        return true;
    }
}

void UpdateAppsEntry() {
    if (std::getenv("PHOSPHOR_CONFIG")) return;
    if (IsPortable()) {
        RegDeleteTreeW(HKEY_CURRENT_USER, kAppsKey);
        return;
    }
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kAppsKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    const std::wstring dir = AppDir();
    const std::wstring exe = dir + L"\\Phosphor.exe";
    auto str = [&](const wchar_t* name, const std::wstring& v) {
        RegSetValueExW(key, name, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    };
    auto num = [&](const wchar_t* name, DWORD v) { RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE*)&v, sizeof(v)); };
    str(L"DisplayName", L"Phosphor");
    str(L"DisplayVersion", L"" PHOSPHOR_VERSION_STRING);
    str(L"DisplayIcon", exe);
    str(L"InstallLocation", dir);
    str(L"UninstallString", L"\"" + exe + L"\" --uninstall");
    num(L"NoModify", 1);
    num(L"NoRepair", 1);
    num(L"EstimatedSize", 8 * 1024);   // KB
    RegCloseKey(key);
}

std::wstring BackupDir() {
    if (std::getenv("PHOSPHOR_CONFIG")) return {};
    const InstallInfo info = ReadInstall(DataDirW());
    return info.backup.empty() ? info.backup : MovedBackup(DataDirW(), info);
}

void MirrorBackup() {
    const std::wstring backup = BackupDir();
    if (backup.empty()) return;
    if (const InstallInfo info = ReadInstall(DataDirW()); info.keepOldCopy) {
        if (!Reachable(backup) || (HasSettings(backup) && !SetAside(backup))) return;
        WriteInstall(DataDirW(), info.portable, info.backup);
    }
    CopyKept(DataDirW(), backup);
    CopyOwn(ProfilesDirW(), backup + L"\\Profiles", Kind::Profile);
    CopyOwn(Utf8ToWide(PresetsDir()), backup + L"\\Presets", Kind::Preset);
}

void RepairFromBackup() {
    const std::wstring data = DataDirW(), backup = BackupDir();
    if (backup.empty()) return;
    auto lost = [](const std::wstring& file) { return !Exists(file) || IsBlankFile(file); };
    auto repair = [&](const std::wstring& file, const std::wstring& copy) {
        return lost(file) && !lost(copy) && CopyOver(copy, file);
    };
    if (!Reachable(backup)) {
        const InstallInfo info = ReadInstall(data);
        bool any = lost(data + L"\\phosphor.ini");
        for (const wchar_t* name : kKept) any = any || IsBlankFile(data + L"\\" + name);
        if (any) WriteInstall(data, info.portable, info.backup, true);
        return;
    }
    if (ReadInstall(data).keepOldCopy) return;   // that copy is older than what is here
    std::wstring remote;
    for (const wchar_t* name : kKept)
        if (repair(data + L"\\" + name, backup + L"\\" + name) && name == kKept[0]) remote = DropRemoteProfiles(data + L"\\" + name);
    const std::wstring profiles = ProfilesDirW();
    if (!remote.empty()) CopyOwn(backup + L"\\Profiles", profiles, Kind::Profile, false);
    for (const auto& n : OwnFiles(backup + L"\\Profiles", Kind::Profile))
        if (Exists(profiles + L"\\" + n)) repair(profiles + L"\\" + n, backup + L"\\Profiles\\" + n);
    TellRemoteProfiles(remote);
}

// The copy only gets files deleted that were deleted in Phosphor. Comparing the folders instead would empty it when the
// profiles folder's drive isn't connected, or when two PCs share it.
void ForgetInBackup(const std::wstring& file) {
    const std::wstring backup = BackupDir();
    if (backup.empty()) return;
    const size_t slash = file.find_last_of(L'\\');
    if (slash == std::wstring::npos) return;
    const std::wstring dir = file.substr(0, slash);
    for (const auto& [from, to] : {std::pair{ProfilesDirW(), backup + L"\\Profiles"}, std::pair{Utf8ToWide(PresetsDir()), backup + L"\\Presets"}})
        if (SamePath(dir, from) && !SamePath(from, to)) DeleteFileW((to + file.substr(slash)).c_str());
}

bool IsOldProgramFile(const std::wstring& name) {
    // An update names them <file>.old, or <file>.<number>.old when that one is still in use.
    auto isOwn = [&name](const std::wstring& file) {
        if (name.size() < file.size() + 4 || _wcsnicmp(name.c_str(), file.c_str(), file.size()) != 0) return false;
        const std::wstring tail = name.substr(file.size());
        return _wcsicmp(tail.c_str(), L".old") == 0 ||
               (tail.size() == 6 && tail[0] == L'.' && tail[1] >= L'1' && tail[1] <= L'9' && _wcsicmp(tail.c_str() + 2, L".old") == 0);
    };
    if (isOwn(L"Phosphor.exe")) return true;
    for (const wchar_t* file : kAppFiles)
        if (isOwn(file)) return true;
    return false;
}

// ---------------------------------------------------------------- uninstall

namespace {

// cmd treats % specially even inside quotes.
std::wstring CmdQuote(const std::wstring& s) {
    std::wstring out = L"\"";
    for (wchar_t c : s) {
        if (c == L'%') out += L"%%";
        else out += c;
    }
    return out + L"\"";
}

// Writes a small script next to Phosphor.exe and starts it hidden. It waits for Phosphor.exe to close (and for a game
// to let go of a Phosphor DLL, for up to ten minutes), deletes what is left, deletes itself, then the folder if empty.
bool StartCleanup(const std::vector<std::wstring>& files, const std::vector<std::wstring>& dirs) {
    const std::wstring dir = AppDir();
    const std::wstring script = dir + L"\\phosphor_uninstall.cmd";
    std::wstring s = L"@echo off\r\nset n=0\r\n:again\r\n";
    for (const auto& f : files) s += L"del /f /q " + CmdQuote(f) + L" >nul 2>&1\r\n";
    for (const auto& f : files) s += L"if exist " + CmdQuote(f) + L" goto wait\r\n";
    s += L"goto done\r\n:wait\r\nset /a n+=1\r\nif %n% geq 300 goto done\r\nping -n 3 127.0.0.1 >nul\r\ngoto again\r\n:done\r\n";
    for (const auto& d : dirs) s += L"rd " + CmdQuote(d) + L" >nul 2>&1\r\n";
    s += L"cd /d " + CmdQuote(dir + L"\\..") + L"\r\n";
    // A second cmd removes the folder once this script is gone (cmd keeps a running script open on some systems).
    s += L"start \"\" /b cmd /d /c \"ping -n 3 127.0.0.1 >nul & rd " + CmdQuote(dir) + L" >nul 2>&1\" & del /f /q \"%~f0\"\r\n";
    {
        // The script is plain ASCII except for paths: write it in the console's code page so cmd reads them right.
        const UINT cp = GetOEMCP();
        int n = WideCharToMultiByte(cp, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
        std::string bytes(n, '\0');
        WideCharToMultiByte(cp, 0, s.c_str(), (int)s.size(), bytes.data(), n, nullptr, nullptr);
        std::ofstream out(script.c_str(), std::ios::binary | std::ios::trunc);
        out << bytes;
        if (!out) return false;
    }
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\cmd.exe\" /d /c \"\"" + script + L"\"\"";
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring parent = dir + L"\\..";
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        parent.c_str(), &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

}  // namespace

bool Uninstall(HWND owner) {
    const std::wstring data = DataDirW();
    const std::wstring backup = BackupDir();
    const std::wstring keepAt = !backup.empty() ? backup : RoamingBackup();

    DlgSpec d;
    d.icon = DlgIcon::Warning;
    d.heading = L"Uninstall Phosphor?";
    d.text = L"Close your games first. Phosphor removes its files and everything it added to Windows.";
    d.choices = {
        {201, L"Uninstall and keep my settings", L"Saved to " + Short(keepAt) + L"."},
        {202, L"Uninstall and keep my settings in a folder…", L"You choose the folder next."},
        {203, L"Uninstall and delete everything",
         backup.empty() ? std::wstring(L"Removes all settings, game profiles and presets.")
                        : L"Also deletes the copy in " + Short(backup) + L".",
         false, true},
    };
    d.buttons = {{IDCANCEL, L"Cancel"}};
    d.defaultId = IDCANCEL;

    std::wstring kept;
    for (;;) {
        const int pressed = ShowDialog(owner, d);
        if (pressed == IDCANCEL) return false;
        if (pressed == 203) break;
        std::wstring dest = keepAt;
        if (pressed == 202) {
            dest = PickFolder(owner, L"Choose a folder for your Phosphor settings", KnownFolder(FOLDERID_Documents));
            if (dest.empty()) continue;
            dest = BackupIn(dest);
        }
        if (!CopyKept(data, dest) || !CopyOwn(ProfilesDirW(), dest + L"\\Profiles", Kind::Profile) ||
            !CopyOwn(Utf8ToWide(PresetsDir()), dest + L"\\Presets", Kind::Preset)) {
            ShowMessage(owner, DlgIcon::Warning, L"Couldn't save your settings",
                        L"Phosphor can't write to that folder. Nothing was removed. Choose another folder.", dest);
            continue;
        }
        kept = dest;
        break;
    }
    // Windows HDR that Phosphor turned on and Windows wouldn't turn off yet: a last try, before its note goes.
    bool hdrOff = RestoreHdrNote();
    for (int i = 0; i < 5 && !hdrOff; ++i) {
        Sleep(1000);
        hdrOff = RestoreHdrNote();
    }
    if (kept.empty() && !backup.empty()) DeleteKept(backup);
    // A copy kept somewhere other than the old backup: the old one is out of date, so remove it.
    if (!kept.empty() && !backup.empty() && !SamePath(kept, backup)) DeleteKept(backup);

    // Windows settings: the Vulkan loader value (and 0.1's), the Apps entry, starting with Windows.
    UnregisterAll();
    SetStartWithWindows(false);
    // Game profiles in Phosphor's own place (a folder the person picked is theirs: left alone).
    const std::wstring profiles = ProfilesDirW();
    if (SamePath(profiles, Utf8ToWide(DefaultProfilesDir())) && !(!kept.empty() && SamePath(kept + L"\\Profiles", profiles)))
        DeleteOwn(profiles, Kind::Profile);
    // Presets (0.20): always in Phosphor's own place.
    {
        const std::wstring presets = Utf8ToWide(PresetsDir());
        if (!(!kept.empty() && SamePath(kept + L"\\Presets", presets))) DeletePresetsIn(presets);
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, kAppsKey);

    // Files: delete what can go now; what a game still holds, and Phosphor.exe, go once they're free.
    std::vector<std::wstring> later;
    for (const wchar_t* name : kDataFiles) {
        const std::wstring f = data + L"\\" + name;
        if (Exists(f) && !DeleteFileW(f.c_str())) later.push_back(f);
    }
    ClearUpdateDir();
    RemoveDirectoryW(data.c_str());
    const std::wstring dir = AppDir();
    bool inUse = false;
    for (const wchar_t* name : kAppFiles) {
        const std::wstring f = dir + L"\\" + name;
        if (Exists(f) && !DeleteFileW(f.c_str())) {
            later.push_back(f);
            inUse = true;
        }
    }
    // Files an update renamed (*.old): a game may still hold one.
    {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*.old").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!IsOldProgramFile(fd.cFileName)) continue;
                const std::wstring f = dir + L"\\" + fd.cFileName;
                if (!DeleteFileW(f.c_str())) later.push_back(f), inUse = true;
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    later.push_back(dir + L"\\Phosphor.exe");
    const bool started = StartCleanup(later, {data});

    DlgSpec done;
    done.icon = DlgIcon::Success;
    done.heading = L"Phosphor is uninstalled";
    if (!kept.empty()) {
        done.text = L"Your settings are in " + Short(kept) + L".";
        done.note = SamePath(kept, RoamingBackup()) || SamePath(kept, DocumentsBackup())
                        ? L"If you set Phosphor up again, it offers to bring them back."
                        : L"If you set Phosphor up again, choose \u201cBring back settings\u201d on its first start.";
    } else {
        done.text = L"Nothing of Phosphor's is kept.";
    }
    if (!hdrOff)
        done.text += L"\n\nPhosphor couldn't turn HDR back off on a screen, maybe because it is off. If it still shows HDR, "
                     L"press Win+Alt+B there.";
    if (!started) done.text += L"\n\nDelete Phosphor's folder yourself to finish: " + dir;
    else if (inUse) done.text += L"\n\nA game still has Phosphor loaded. Its last files go when you close that game.";
    ShowDialog(owner, done);
    return true;
}

std::wstring ChooseFolder(HWND owner, const wchar_t* title, const std::wstring& start) {
    return PickFolder(owner, title, start);
}

bool CopyProfilesInto(const std::wstring& from, const std::wstring& to) { return CopyOwn(from, to, Kind::Profile, false); }

}  // namespace phosphor
