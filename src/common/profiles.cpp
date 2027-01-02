#include "profiles.h"

#include "text.h"

namespace phosphor {

bool SameProfile(const Settings& a, const Settings& b) {
    const auto x = SettingsValues(a), y = SettingsValues(b);   // as a file holds them, so a saved look equals itself
    for (size_t i = 0; i < x.size(); ++i)
        if (x[i].second != y[i].second && x[i].first != "enabled_at_start" && x[i].first != "base_model") return false;
    return true;
}

bool Profiles::Changed() const { return !SameProfile(live, Empty() ? started_ : saved[active]); }

int Profiles::FreeSlot() const {
    for (int i = 1; i <= kProfiles; ++i)
        if (!has[i]) return i;
    return 0;
}

int Profiles::Count() const { return shared ? 0 : has[1] + has[2] + has[3]; }

void Profiles::Use(int profile) {
    if (shared || profile == active || profile < 0 || profile > kProfiles) return;
    const bool on = live.enabledAtStart;
    Leave();
    if (Changed() || Empty()) parked[active] = true, unsaved[active] = live;
    if (parked[profile]) live = unsaved[profile];
    else if (has[profile]) live = saved[profile];
    if (!has[profile]) {
        before = has[active] ? active : 0;
        started_ = parked[profile] ? Settings() : live;
    }
    parked[profile] = false;
    active = profile;
    live.enabledAtStart = on;
    hasBase_ = false;
}

void Profiles::Leave() {
    if (!Empty() || Changed()) return;
    const bool on = live.enabledAtStart;
    active = before;
    live = parked[active] ? unsaved[active] : saved[active];
    parked[active] = false;
    live.enabledAtStart = on;
}

void Profiles::Save(int profile) {
    if (profile < 1 || profile > kProfiles) return;
    if (profile != active) parked[profile] = false;
    active = profile;
    has[profile] = true;
    saved[profile] = live;
    hasBase_ = false;
}

void Profiles::AutoSave() {
    if (Empty() || !active) return;
    if (!hasBase_ && Changed()) base_ = saved[active], hasBase_ = true;
    saved[active] = live;
    if (SameProfile(base_, live)) hasBase_ = false;
}

void Profiles::Undo() {
    const bool on = live.enabledAtStart;
    if (Empty()) {
        live = started_;
        Leave();
    } else if (Changed() || !hasBase_) live = saved[active];
    else live = saved[active] = base_, hasBase_ = false;
    live.enabledAtStart = on;
}

void Profiles::SetDefaults(const Settings& defaults) {
    const bool follow = !shared && active == 0 && !Changed(), on = live.enabledAtStart;
    saved[0] = defaults;
    if (follow) live = defaults;
    live.enabledAtStart = on;
}

int Profiles::Next() const {
    if (shared) return active;
    const int count = Count();
    for (int i = 1; i <= kProfiles + 1; ++i) {
        const int at = (active + i) % (kProfiles + 1);
        if (at ? has[at] : count < 2) return at;
    }
    return active;
}

bool Profiles::Nothing() const {
    bool any = Count() > 0 || Changed() || Empty();
    for (const bool p : parked) any = any || p;
    return !any;
}

Profiles ParseProfiles(const std::string& text, const Settings& defaults) {
    Profiles p;
    Settings live = defaults, saved[kProfiles + 1], unsaved[kProfiles + 1];
    for (int i = 0; i <= kProfiles; ++i) saved[i] = unsaved[i] = defaults;
    bool hasLive = false, hasUse = false, hasOn = false, on = true;
    long use = 0, before = 0;
    std::string section;
    const auto number = [](const std::string& s, const char* name) {
        const std::string start = std::string(name) + " ";
        return s.size() == start.size() + 1 && s.compare(0, start.size(), start) == 0 ? s.back() - '0' : -1;
    };
    for (const std::string& line : Lines(text)) {
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = Lower(Trim(line.substr(1, line.size() - 2)));
            const int s = number(section, "saved"), u = number(section, "unsaved");
            if (section == "profile") hasLive = true;
            if (s >= 1 && s <= kProfiles) p.has[s] = true;
            if (u >= 0 && u <= kProfiles) p.parked[u] = true;
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = Lower(Trim(line.substr(0, eq)));
        std::string value = line.substr(eq + 1);
        value = Trim(value.substr(0, value.find_first_of(";#")));
        const int s = number(section, "saved"), u = number(section, "unsaved");
        if (section == "profile") ApplySettingValue(live, key, value);
        else if (s >= 1 && s <= kProfiles) ApplySettingValue(saved[s], key, value);
        else if (u >= 0 && u <= kProfiles) ApplySettingValue(unsaved[u], key, value);
        else if (section == "game") {
            if (key == "profile") hasUse = ParseCount(value, use) && use <= kProfiles;
            else if (key == "before" && (!ParseCount(value, before) || before > kProfiles)) before = 0;
            else if (key == "enabled_at_start") {
                Settings x;
                ApplySettingValue(x, key, value);
                hasOn = true;
                on = x.enabledAtStart;
            }
        }
    }
    if (!hasOn) on = live.enabledAtStart;
    p.saved[0] = defaults;
    for (int i = 0; i <= kProfiles; ++i) {
        if (i) p.saved[i] = saved[i];
        p.unsaved[i] = unsaved[i];
    }
    if (!hasUse && hasLive) {   // from before 0.58
        use = 1;
        p.has[1] = true;
        p.saved[1] = live;
    }
    p.active = hasUse || hasLive ? (int)use : 0;
    p.before = p.has[before] ? (int)before : 0;
    if (!hasLive) {
        if (!p.has[p.active]) p.active = 0;   // nothing to show for it
        live = p.saved[p.active];
    }
    p.parked[p.active] = false;
    p.live = live;
    p.live.enabledAtStart = on;
    return p;
}

std::string ProfilesText(const Profiles& now, const std::string& exe, const char* lineEnd) {
    Profiles p = now;
    p.Leave();
    std::string out;
    const auto line = [&](const std::string& s) { out += s + lineEnd; };
    const auto look = [&](const std::string& section, const Settings& s) {
        line("");
        line("[" + section + "]");
        for (const auto& [key, value] : SettingsValues(s))
            if (!value.empty() && (key != "enabled_at_start" || section == "profile")) line(key + "=" + value);
    };
    line("; Phosphor profile for " + Lower(exe) + ". Missing values come from [default] in phosphor.ini.");
    line("[game]");
    line("profile=" + std::to_string(p.active));
    if (p.Empty()) line("before=" + std::to_string(p.before));
    line(std::string("enabled_at_start=") + (p.live.enabledAtStart ? "1" : "0"));
    if (p.active || p.Changed()) look("profile", p.live);
    for (int i = 1; i <= kProfiles; ++i)
        if (p.has[i]) look("saved " + std::to_string(i), p.saved[i]);
    for (int i = 0; i <= kProfiles; ++i)
        if (p.parked[i] && i != p.active) look("unsaved " + std::to_string(i), p.unsaved[i]);
    return out;
}

Profiles SharedProfiles(const Settings& live, const Settings& saved) {
    Profiles p;
    p.shared = true;
    p.active = 1;
    p.has[1] = true;
    p.live = live;
    p.saved[1] = saved;
    return p;
}

bool SavesItself(const Profiles& p, bool autosave) { return autosave && p.active && !p.Empty(); }

SaveBar SaveBarFor(const Profiles& p, bool autosave) {
    SaveBar b;
    b.waiting = p.NeedsSave();
    b.status = b.waiting ? L"Not saved yet" : p.active ? L"Saved" : L"";
    b.canUndo = p.CanUndo();
    b.showSave = !SavesItself(p, autosave);
    b.canSave = b.waiting || !p.active;   // the default settings as they are can become a profile too
    b.save = p.shared ? L"Save" : p.SaveSlot() ? L"Save profile " + std::to_wstring(p.SaveSlot()) : L"Save profile";
    return b;
}

}  // namespace phosphor
