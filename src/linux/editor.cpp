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

std::string LibraryFolder() { return PresetsDir() + "/" + kLibraryFolder + "/"; }
std::string LibraryStatePath() { return LibraryFolder() + kLibraryStateFile; }

}  // namespace

LibraryState ReadLibraryState() {
    std::ifstream in(LibraryStatePath(), std::ios::binary);
    return ParseLibraryState({std::istreambuf_iterator<char>(in), {}});
}

Editor::Editor() {
    control_ = linux_link::MakeControl();
    games_ = linux_store::LoadGames();
    keys_ = LoadHotkeys();
    oledCare_ = ReadIniValue("app", "oled_care") != "0";
    look_ = LoadSettings("");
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
    if (Same(exe_, runningGame_.exe) && was.pid != 0) {
        const bool filter = is.filterOn != was.filterOn && (is.filterOn != 0) != look_.enabledAtStart;
        const bool mask = is.mask != was.mask && is.mask != look_.mask && is.mask >= 0 && is.mask <= 3;
        if (filter) look_.enabledAtStart = is.filterOn != 0;
        if (mask) look_.mask = is.mask;
        if ((filter || mask) && HasOwn()) Save();
    }
    if (block_.openSettings != before.openSettings) openSettings_ = true;
    const int steps = (int)(block_.presetNext - before.presetNext) - (int)(block_.presetPrev - before.presetPrev);
    if (steps) {
        Select(runningGame_.exe);
        StepPreset(steps);
    }
    const int lines = block_.lineSteps - before.lineSteps;
    if (lines) {
        Select(runningGame_.exe);
        Settings s = look_;
        if (is.mask >= 0 && is.mask <= 3) s.mask = is.mask;   // the one picked with Ctrl+F11 stays
        StepLines(s, lines);
        Change(s, false);
    }
    return listChanged || steps || lines || openSettings_ || is.findId != was.findId || is.filterOn != was.filterOn || is.mask != was.mask || is.output != was.output ||
           is.gpuMs != was.gpuMs || is.pid != was.pid;
}

bool Editor::IsRunning(const std::string& exe) const { return running_ && !exe.empty() && Same(exe, runningGame_.exe); }

Settings Editor::SettingsOf(const std::string& exe) const { return Same(exe, exe_) ? look_ : LoadSettings(exe); }

bool Editor::FilterOn(const std::string& exe) const {
    if (Same(exe, exe_)) return look_.enabledAtStart;
    return IsRunning(exe) && block_.status.pid ? block_.status.filterOn != 0 : SettingsOf(exe).enabledAtStart;
}

void Editor::SetFilter(const std::string& exe, bool on) {
    if (!Same(exe, exe_)) Select(exe);
    look_.enabledAtStart = on;
    Save();
    Send(exe_, look_);
}

void Editor::Remove(const std::string& exe) {
    linux_store::DeleteProfile(exe);
    games_.erase(std::remove_if(games_.begin(), games_.end(), [&](const ListedGame& g) { return Same(g.exe, exe); }), games_.end());
    saveFailed_ = !linux_store::SaveGames(games_);
    if (Same(exe, exe_)) {
        exe_.clear();   // so Select reads again
        Select("");
    }
}

// ---------------------------------------------------------------- the settings being edited

void Editor::Select(const std::string& exe) {
    if (!exe.empty() && Same(exe, exe_)) return;
    exe_ = exe;
    look_ = LoadSettings(exe);
    undoOn_ = false;
    if (IsRunning(exe) && block_.status.pid) look_.enabledAtStart = block_.status.filterOn != 0;   // follows the shortcut
}

std::string Editor::SelectedName() const {
    for (const ListedGame& g : games_)
        if (Same(g.exe, exe_)) return g.name;
    return exe_.empty() ? "Default settings" : exe_;
}

bool Editor::HasOwn() const { return !exe_.empty() && linux_store::HasProfile(exe_); }

void Editor::Save() { saveFailed_ = !(exe_.empty() ? linux_store::SaveDefaults(look_) : linux_store::SaveProfile(exe_, look_)); }

void Editor::Send(const std::string& exe, const Settings& s) {
    if (control_) WriteControl(control_, Lower(exe), s, keys_, oledCare_);
}

void Editor::Change(const Settings& s, bool look, bool save) {
    look_ = s;
    if (look) look_.model = kModelCustom;
    undoOn_ = false;
    // Games read changed defaults from the file, so those are always written.
    if (save || exe_.empty()) Save();
    Send(exe_, look_);
}

void Editor::Pick(const Settings& before) {
    if (SamePageValues(before, look_)) {
        look_ = before;
        return;
    }
    if (!undoOn_) undo_ = before;
    undoOn_ = !SamePageValues(undo_, look_);   // back where the picks started: nothing to undo
    Save();
    Send(exe_, look_);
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
        Pick(before);
        return;
    }
    Settings moved = before;   // only to keep what a PC monitor changes
    ModelResolution(moved, model, gameType_[exe_]);
    Pick(before);
}

void Editor::FitDefaults() {
    look_.maskSize = Factory().maskSize;
    Save();
}

Settings Editor::Factory() const {
    Settings s = FactorySettings();
    s.maskSize = FitMask(s.maskSize, screenHeight);
    return s;
}

void Editor::ResetPage(int page) {
    const Settings before = look_;
    ResetPageValues(look_, page, exe_.empty() ? Factory() : LoadSettings(""));
    Pick(before);
}

void Editor::UseDefaults() {
    const bool on = look_.enabledAtStart;
    undoOn_ = false;
    if (exe_.empty()) {
        look_ = Factory();
        Save();
    } else {
        linux_store::DeleteProfile(exe_);
        look_ = LoadSettings(exe_);
    }
    if (IsRunning(exe_)) look_.enabledAtStart = on;
    Send(exe_, look_);
}

void Editor::Undo() {
    if (!undoOn_) return;
    const bool on = look_.enabledAtStart;   // the filter switch is not part of the pick
    look_ = undo_;
    look_.enabledAtStart = on;
    undoOn_ = false;
    Save();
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
    for (const bool downloaded : {false, true}) {
        std::error_code ec;
        const std::string dir = PresetsDir() + (downloaded ? std::string("/") + kLibraryFolder : "");
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end && presets_.size() < 500; it.increment(ec)) {
            std::error_code fileError;
            if (it->path().extension() != kPresetExtension || !it->is_regular_file(fileError)) continue;
            const auto size = it->file_size(fileError);
            if (fileError || size > kPresetMaxBytes * 2) continue;
            std::ifstream in(it->path(), std::ios::binary);
            const std::string bytes{std::istreambuf_iterator<char>(in), {}};
            const PresetRead r = ReadPreset(bytes, PHOSPHOR_VERSION_STRING, it->path().stem().string());
            if (!r.ok() || (downloaded && r.needsNewer)) continue;
            presets_.push_back({it->path().string(), r.preset, downloaded});
            presets_.back().preset.fitMask = downloaded;
        }
    }
    std::sort(presets_.begin(), presets_.end(), [](const PresetEntry& a, const PresetEntry& b) {
        if (a.downloaded != b.downloaded) return !a.downloaded;
        const int names = strcasecmp(a.preset.name.c_str(), b.preset.name.c_str());
        return names ? names < 0 : a.path < b.path;
    });
}

std::vector<PresetGroup> Editor::Groups() const {
    std::vector<PresetGroup> out;
    PresetGroup other{"Other", {}};
    for (int i = 0; i < (int)presets_.size(); ++i) {
        const std::string name = presets_[i].downloaded ? SplitPresetName(presets_[i].preset.name).category : "Yours";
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

int Editor::ActivePreset() const {
    if (look_.model != kModelCustom) return -1;
    for (int i = 0; i < (int)presets_.size(); ++i)
        if (PresetInUse(look_, presets_[i].preset, screens)) return i;
    return -1;
}

void Editor::UsePreset(const Preset& p) {
    const Settings before = look_;
    if (before.model == kModelCustom && ActivePreset() < 0) custom_[exe_] = before;
    UsePresetOn(look_, p, look_.modelShape, screenHeight);
    Pick(before);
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
        if (!presets_[i].downloaded && (Same(presets_[i].preset.name, name) || Same(presets_[i].path, file))) return i;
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
    const PresetEntry old = presets_[index];
    std::error_code ec;
    const bool ok = fs::remove(old.path, ec);
    if (ok && old.downloaded) {   // remembered, so "Get new presets" doesn't bring it back unasked
        LibraryState state = ReadLibraryState();
        state.removed.push_back(fs::path(old.path).filename().string());
        WriteFile(LibraryStatePath(), WriteLibraryState(state));
    }
    ReadPresets();
    return ok;
}

bool Editor::AddDownloaded(const std::vector<std::pair<std::string, std::string>>& files, long version, const std::string& today) {
    LibraryState state = ReadLibraryState();
    bool ok = true;
    for (const auto& [file, bytes] : files) {
        ok = ok && LibraryFileNameOk(file) && WriteFile(LibraryFolder() + file, bytes);
        state.removed.erase(std::remove(state.removed.begin(), state.removed.end(), file), state.removed.end());
    }
    if (ok) {
        state.version = version;
        state.checked = today;
        ok = WriteFile(LibraryStatePath(), WriteLibraryState(state));
    }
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
