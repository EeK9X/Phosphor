#include "editor.h"

#include <strings.h>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "../common/text.h"
#include "../common/version.h"

namespace phosphor::linux_app {
namespace {

namespace fs = std::filesystem;
using linux_store::ListedGame;

bool Same(const std::string& a, const std::string& b) { return strcasecmp(a.c_str(), b.c_str()) == 0; }

bool WriteFile(const std::string& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    const std::string temp = path + ".tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    if (out) fs::rename(temp, path, ec);
    if (out && !ec) return true;
    fs::remove(temp, ec);
    return false;
}

std::string PathFor(const std::string& name) { return PresetsDir() + "/" + PresetFileStem(name) + kPresetExtension; }

std::string ReadFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

Editor::Editor() {
    control_ = linux_link::MakeControl();
    games_ = linux_store::LoadGames();
    keys_ = LoadHotkeys();
    oledCare_ = ReadIniValue("app", "oled_care") != "0";
    autosave_ = ReadIniValue("app", "autosave") == "1";
    book_ = linux_store::LoadProfiles("");
    ReadPresets();
    Poll();
}

// ---------------------------------------------------------------- games

bool Editor::Poll() {
    const auto found = linux_link::Games();
    bool changed = false, listChanged = false;
    const linux_link::Game* now = nullptr;
    for (const auto& g : found) {
        const ListedGame entry = linux_store::Describe(g.block);
        const bool antiCheat = g.block.antiCheat[0] != '\0';
        if (!entry.exe.empty() && !antiCheat) {
            const auto it = std::find_if(games_.begin(), games_.end(), [&](const ListedGame& o) { return Same(o.exe, entry.exe); });
            if (it == games_.end()) {
                games_.push_back(entry);
                games_.back().added = std::time(nullptr);
                listChanged = true;
            }
        }
        if (!g.running) {
            linux_link::Forget(g);
            continue;
        }
        // The game already shown stays; else a filtered game goes before one with anti-cheat.
        const bool better = !now || (g.file == runningFile_ && now->file != runningFile_) ||
                            (now->file != runningFile_ && now->block.antiCheat[0] && !antiCheat);
        if (better) now = &g;
    }
    if (now && !(running_ && now->file == runningFile_)) {
        const std::string exe = linux_store::Describe(now->block).exe;
        for (ListedGame& g : games_)
            if (Same(g.exe, exe)) g.played = std::time(nullptr), listChanged = true;
    }
    if (listChanged) saveFailed_ = !linux_store::SaveGames(games_);
    if (!now) {
        changed = running_;
        running_ = false;
        runningFile_.clear();
        return changed || listChanged;
    }
    const linux_link::GameBlock before = block_;
    const bool sameGame = running_ && now->file == runningFile_;
    block_ = now->block;
    if (!sameGame) {
        running_ = true;
        runningFile_ = now->file;
        runningGame_ = linux_store::Describe(block_);
        return true;
    }
    // Shortcuts pressed in the game: follow them, so the next change here doesn't undo them.
    const StatusBlock &was = before.status, &is = block_.status;
    if (was.pid != 0 && (is.filterOn != was.filterOn || is.mask != was.mask)) {
        const bool here = Same(exe_, runningGame_.exe);
        Profiles other = here ? Profiles() : linux_store::LoadProfiles(runningGame_.exe);
        Settings& s = here ? look_ : other.live;
        const bool mask = is.mask != was.mask && is.mask != s.mask && is.mask >= 0 && is.mask <= 3;
        if (is.filterOn != was.filterOn) s.enabledAtStart = is.filterOn != 0;
        if (mask) s.mask = is.mask;
        if (here) {
            if (mask && SavesItself(book_, autosave_)) book_.AutoSave();
            Write();
        } else linux_store::SaveProfiles(runningGame_.exe, other);
    }
    if (block_.openSettings != before.openSettings) openSettings_ = true;
    const int steps = (int)(block_.presetNext - before.presetNext) - (int)(block_.presetPrev - before.presetPrev);
    if (steps) {
        Select(runningGame_.exe);
        StepPreset(steps);
    }
    const int profiles = (int)(block_.nextProfile - before.nextProfile);
    if (profiles > 0) {
        Select(runningGame_.exe);
        for (int i = 0; i < profiles; ++i) UseProfile(book_.Next());
    }
    const int lines = block_.lineSteps - before.lineSteps;
    if (lines) {
        Select(runningGame_.exe);
        Settings s = look_;
        if (is.mask >= 0 && is.mask <= 3) s.mask = is.mask;   // the one picked with Ctrl+F11 stays
        StepLines(s, lines);
        Change(s, false);
    }
    return listChanged || steps || lines || profiles || openSettings_ || is.findId != was.findId || is.filterOn != was.filterOn || is.mask != was.mask || is.output != was.output ||
           is.pid != was.pid;
}

bool Editor::IsRunning(const std::string& exe) const { return running_ && !exe.empty() && Same(exe, runningGame_.exe); }

Settings Editor::SettingsOf(const std::string& exe) const { return Same(exe, exe_) ? look_ : LoadSettings(exe); }

Profiles Editor::BookOf(const std::string& exe) const { return Same(exe, exe_) ? book_ : linux_store::LoadProfiles(exe); }

bool Editor::FilterOn(const std::string& exe) const {
    if (Same(exe, exe_)) return look_.enabledAtStart;
    return IsRunning(exe) && block_.status.pid ? block_.status.filterOn != 0 : SettingsOf(exe).enabledAtStart;
}

void Editor::SetFilter(const std::string& exe, bool on) {
    if (!Same(exe, exe_)) Select(exe);
    look_.enabledAtStart = on;
    Write();
    Send(exe_, look_);
}

void Editor::Remove(const std::string& exe) {
    linux_store::DeleteProfile(exe);
    games_.erase(std::remove_if(games_.begin(), games_.end(), [&](const ListedGame& g) { return Same(g.exe, exe); }), games_.end());
    saveFailed_ = !linux_store::SaveGames(games_);
    if (Same(exe, exe_)) {
        exe_.clear();   // so Select reads again, and keeps nothing of the removed game
        book_ = Profiles();
        Select("");
    }
}

// ---------------------------------------------------------------- the settings being edited

void Editor::Select(const std::string& exe) {
    if (!exe.empty() && Same(exe, exe_)) return;
    Profiles left = book_;
    left.Leave();   // "Add" pressed and nothing changed: back to the profile before
    if (left.active != book_.active) {
        book_ = left;
        Write();
        Send(exe_, look_);
    }
    exe_ = exe;
    book_ = linux_store::LoadProfiles(exe);
    if (IsRunning(exe) && block_.status.pid) look_.enabledAtStart = block_.status.filterOn != 0;   // follows the shortcut
    if (SavesItself(book_, autosave_) && book_.Changed()) {
        book_.AutoSave();
        Write();
    }
}

bool Editor::IsSelected(const std::string& exe) const { return Same(exe, exe_); }

std::string Editor::SelectedName() const {
    for (const ListedGame& g : games_)
        if (Same(g.exe, exe_)) return g.name;
    return exe_.empty() ? "Default settings" : exe_;
}

void Editor::Write() { saveFailed_ = !linux_store::SaveProfiles(exe_, book_); }

void Editor::Changed() {
    if (SavesItself(book_, autosave_)) book_.AutoSave();
    Write();
    Send(exe_, look_);
}

void Editor::UseProfile(int profile) {
    book_.Use(profile);
    Write();
    Send(exe_, look_);
}

void Editor::SaveProfile(int profile) {
    book_.Save(profile);
    Write();
}

void Editor::Undo() {
    book_.Undo();
    Write();
    Send(exe_, look_);
}

void Editor::SetAutosave(bool on) {
    autosave_ = on;
    saveFailed_ = !linux_store::SetAppValue("app", "autosave", on ? "1" : "0");
    if (on) Changed();
}

void Editor::Send(const std::string& exe, const Settings& s) {
    if (control_) WriteControl(control_, Lower(exe), s, keys_, oledCare_);
}

void Editor::Change(const Settings& s, bool look, bool save) {
    look_ = s;
    if (look) look_.model = kModelCustom;
    if (save) Changed();
    else {
        if (exe_.empty()) Write();   // games read changed defaults from the file, so those are always written
        Send(exe_, look_);
    }
}

Settings Editor::Sample(int model) const {
    Settings s = look_;
    if (model == look_.model) return s;
    const auto custom = custom_.find(exe_);
    if (model != kModelCustom) {
        ApplyModel(s, model);
        s.maskSize = FitMask(s.maskSize, screenHeight);
    }
    else if (custom != custom_.end()) CopyLook(custom->second, s);
    s.model = model;
    const auto type = gameType_.find(exe_);
    GameTypeBefore before = type == gameType_.end() ? GameTypeBefore() : type->second;
    ModelResolution(s, model, before);
    return s;
}

void Editor::PickModel(int model) {
    const Settings before = look_;
    if (before.model == kModelCustom && model != kModelCustom) custom_[exe_] = before;
    if (model != before.model) look_ = Sample(model);
    else if (model != kModelCustom) {   // picked again: the mask size for this screen
        ApplyModel(look_, model);
        look_.maskSize = FitMask(look_.maskSize, screenHeight);
        Changed();
        return;
    }
    Settings moved = before;   // only to keep what a PC monitor changes
    ModelResolution(moved, model, gameType_[exe_]);
    Changed();
}

void Editor::FitDefaults() {
    look_.maskSize = Factory().maskSize;
    SaveProfile(1);
}

Settings Editor::Factory() const {
    Settings s = FactorySettings();
    s.maskSize = FitMask(s.maskSize, screenHeight);
    return s;
}

void Editor::ResetPage(int page) {
    ResetPageValues(look_, page, exe_.empty() ? Factory() : book_.saved[0]);
    Changed();
}

void Editor::ResetDefaults() {
    const bool on = look_.enabledAtStart;
    look_ = Factory();
    look_.enabledAtStart = on;
    SaveProfile(1);
    Send(exe_, look_);
}

bool Editor::CanFind() const {
    const StatusBlock& s = block_.status;
    return control_ && IsRunning(exe_) && s.pid && s.version >= 6 && s.filterOn && s.output == 1;
}

uint32_t Editor::AskLines() {
    if (!CanFind()) return 0;
    asked_ = std::max(asked_ + 1, (uint32_t)std::time(nullptr));   // never one the game has answered
    phosphor::AskLines(control_, block_.status.pid, asked_);
    return asked_;
}

bool Editor::Found(uint32_t id, FoundLines& answer) const {
    const StatusBlock& s = block_.status;
    if (!running_ || s.findId != id) return false;
    answer = {(int)s.findLines, (int)s.findFiner, s.findBars != 0, (int)s.findWidth};
    return true;
}

// ---------------------------------------------------------------- presets

void Editor::ReadPresets() {
    presets_.clear();
    const fs::path downloaded = fs::path(PresetsDir()) / kLibraryFolder;
    for (const fs::path& dir : {fs::path(PresetsDir()), downloaded}) {
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end && presets_.size() < 500; it.increment(ec)) {
            std::error_code fileError;
            if (it->path().extension() != kPresetExtension || !it->is_regular_file(fileError)) continue;
            const auto size = it->file_size(fileError);
            if (fileError || size > kPresetMaxBytes * 2) continue;
            const bool fromLibrary = dir == downloaded;
            if (fromLibrary && FindBuiltInPreset(it->path().filename().string())) continue;
            const PresetRead r = ReadPreset(ReadFile(it->path()), PHOSPHOR_VERSION_STRING, it->path().stem().string());
            if (!r.ok() || (fromLibrary && r.needsNewer)) continue;
            presets_.push_back({it->path().string(), r.preset, false});
            presets_.back().preset.fitMask = fromLibrary;
        }
    }
    const auto removed = RemovedPresets(ReadFile(downloaded / kLibraryStateFile));
    for (const BuiltInPreset& p : BuiltInPresets())
        if (std::find(removed.begin(), removed.end(), p.file) == removed.end()) presets_.push_back({p.file, p.preset, true});
    std::sort(presets_.begin(), presets_.end(), [](const PresetEntry& a, const PresetEntry& b) {
        if (a.builtIn != b.builtIn) return !a.builtIn;
        const int names = strcasecmp(a.preset.name.c_str(), b.preset.name.c_str());
        return names ? names < 0 : a.path < b.path;
    });
}

std::vector<PresetGroup> Editor::Groups() const {
    std::vector<PresetGroup> out;
    PresetGroup other{"Other", {}};
    for (int i = 0; i < (int)presets_.size(); ++i) {
        const std::string name = presets_[i].builtIn ? SplitPresetName(presets_[i].preset.name).category : "Custom";
        if (name.empty()) {
            other.items.push_back(i);
            continue;
        }
        auto it = std::find_if(out.begin(), out.end(), [&](const PresetGroup& g) { return g.name == name; });
        if (it == out.end()) it = out.insert(out.end(), {name, {}});
        it->items.push_back(i);
    }
    if (!other.items.empty()) out.push_back(other);
    return out;
}

int Editor::PresetOf(const Settings& s) const {
    if (s.model != kModelCustom) return -1;
    for (int i = 0; i < (int)presets_.size(); ++i)
        if (PresetInUse(s, presets_[i].preset, screens)) return i;
    return -1;
}

void Editor::UsePreset(const Preset& p) {
    const Settings before = look_;
    if (before.model == kModelCustom && ActivePreset() < 0) custom_[exe_] = before;
    UsePresetOn(look_, p, look_.modelShape, screenHeight);
    Changed();
}

void Editor::StepPreset(int steps) {
    ReadPresets();
    std::vector<int> order;
    for (const PresetGroup& g : Groups()) order.insert(order.end(), g.items.begin(), g.items.end());
    if (order.empty()) return;
    const int n = (int)order.size();
    const auto it = std::find(order.begin(), order.end(), ActivePreset());
    const int at = it != order.end() ? (int)(it - order.begin()) : steps > 0 ? -1 : 0;
    UsePreset(presets_[order[((at + steps) % n + n) % n]].preset);
}

int Editor::FindPreset(const std::string& name) const {
    const std::string file = PathFor(name);
    for (int i = 0; i < (int)presets_.size(); ++i)
        if (!presets_[i].builtIn && (Same(presets_[i].preset.name, name) || Same(presets_[i].path, file))) return i;
    return -1;
}

std::string Editor::FreeName(const std::string& name) const {
    std::string free = name;
    for (int n = 2; n < 1000 && FindPreset(free) >= 0; ++n) free = NumberedPresetName(name, n);
    return free;
}

bool Editor::Store(const Preset& p) {
    const int same = FindPreset(p.name);
    const bool ok = WriteFile(same >= 0 ? presets_[same].path : PathFor(p.name), WritePreset(p));
    ReadPresets();
    return ok;
}

bool Editor::Rename(int index, const std::string& name) {
    const PresetEntry old = presets_[index];
    Preset p = old.preset;
    p.name = name;
    const std::string path = PathFor(name);
    if (!WriteFile(path, WritePreset(p))) return false;
    std::error_code ec;
    if (path != old.path) fs::remove(old.path, ec);
    ReadPresets();
    return true;
}

bool Editor::Delete(int index) {
    std::error_code ec;
    const bool ok = !presets_[index].builtIn && fs::remove(presets_[index].path, ec);
    ReadPresets();
    return ok;
}

// ---------------------------------------------------------------- options

void Editor::SetKeys(const Hotkeys& keys) {
    keys_ = keys;
    saveFailed_ = !linux_store::WriteIni(SettingsPath(), "hotkeys", HotkeyValues(keys));
    Send(exe_, look_);   // running games pick them up at once
}

void Editor::SetOledCare(bool on) {
    oledCare_ = on;
    saveFailed_ = !linux_store::SetAppValue("app", "oled_care", on ? "1" : "0");
    Send(exe_, look_);
}

}  // namespace phosphor::linux_app
