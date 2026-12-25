// The C++ version's functions behind plain C ones. Settings travel as the 47 numbers of rust/core's table, text through a
// callback.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "../../src/app/anticheat.h"
#include "../../src/app/game_filter.h"
#include "../../src/common/edit.h"
#include "../../src/common/library.h"
#include "../../src/common/look.h"
#include "../../src/common/mpv_shader.h"
#include "../../src/common/preset.h"
#include "../../src/common/sample.h"
#include "../../src/common/settings.h"
#include "../../src/common/suggest.h"
#include "../../src/common/version.h"
#include "../../src/layer/runtime.h"

using namespace phosphor;
using Out = void (*)(void*, const char*, size_t);
struct Str {
    const char* p;
    size_t n;
    operator std::string() const { return std::string(p, n); }
};

namespace {
constexpr int kFields = 47;
struct Bits {
    uint32_t* w;
    int i = 0;
    bool in;
    void operator()(bool& b) { if (in) b = w[i] != 0; else w[i] = b; ++i; }
    void operator()(int& v) { if (in) std::memcpy(&v, &w[i], 4); else std::memcpy(&w[i], &v, 4); ++i; }
    void operator()(float& v) { if (in) std::memcpy(&v, &w[i], 4); else std::memcpy(&w[i], &v, 4); ++i; }
};
void Walk(Settings& s, Bits b) {
    b(s.enabledAtStart); b(s.model); b(s.baseModel); b(s.sourceLines); b(s.interlaced); b(s.sourceWidth); b(s.aspect);
    b(s.evenLines); b(s.decimateX); b(s.lineAverage); b(s.scanStrength); b(s.beamMin); b(s.beamMax); b(s.mask); b(s.maskSize);
    b(s.maskBgr); b(s.maskSoft); b(s.maskStrength); b(s.maskHighlights); b(s.blur); b(s.glow); b(s.cable); b(s.ringing);
    b(s.gamma); b(s.temperature); b(s.saturation); b(s.phosphors); b(s.brightness); b(s.blackLevel); b(s.videoLevels);
    b(s.verticalGame); b(s.hdrOutput); b(s.hdrGame); b(s.hdrWhite); b(s.composite); b(s.curve); b(s.curveType);
    b(s.convergence); b(s.cornerFocus); b(s.bezel); b(s.bezelSize); b(s.bezelReflect); b(s.bezelGlow); b(s.bezelExtended);
    b(s.bezelColor); b(s.bezelFit); b(s.modelShape);
    if (b.i != kFields) std::abort();
}
Settings In(const uint32_t* w) { Settings s; Walk(s, {const_cast<uint32_t*>(w), 0, true}); return s; }
void Back(Settings s, uint32_t* w) { Walk(s, {w, 0, false}); }
void Put(Out out, void* ctx, const std::string& s) { out(ctx, s.data(), s.size()); }
std::wstring Widen(const std::string& s) {   // plain ASCII is all the tests send
    return std::wstring(s.begin(), s.end());
}
std::string Narrow(const std::wstring& w) {   // wide text here is UTF-32
    std::string s;
    for (wchar_t c : w) {
        const unsigned u = (unsigned)c;
        if (u < 0x80) s += (char)u;
        else if (u < 0x800) s += (char)(0xC0 | u >> 6), s += (char)(0x80 | (u & 63));
        else s += (char)(0xE0 | u >> 12), s += (char)(0x80 | (u >> 6 & 63)), s += (char)(0x80 | (u & 63));
    }
    return s;
}
std::string Num(long v) { return std::to_string(v); }
}  // namespace

extern "C" {
void o_config(Str path) { setenv("PHOSPHOR_CONFIG", std::string(path).c_str(), 1); }
void o_values(const uint32_t* s, Out out, void* ctx) {
    std::string t;
    for (auto& [k, v] : SettingsValues(In(s))) if (k != "mask") t += k + "=" + v + "\n";
    Put(out, ctx, t);
}
void o_apply(uint32_t* s, Str key, Str value) { Settings x = In(s); ApplySettingValue(x, key, value); Back(x, s); }
void o_load(uint32_t* s, Str exe) { Back(LoadSettings(exe), s); }
void o_factory(uint32_t* s, bool video) { Back(video ? VideoFactorySettings() : FactorySettings(), s); }
void o_model(uint32_t* s, int model, bool shapeOnly) {
    Settings x = In(s);
    if (shapeOnly) ApplyModelShape(x, model); else ApplyModel(x, model);
    Back(x, s);
}
int o_shape_model(const uint32_t* s) { return ShapeModel(In(s)); }
void o_copy_page(uint32_t* to, int page, const uint32_t* from) { Settings x = In(to); CopyPageValues(page, In(from), x); Back(x, to); }
void o_reset_page(uint32_t* to, int page, const uint32_t* base) { Settings x = In(to); ResetPageValues(x, page, In(base)); Back(x, to); }
int o_same(const uint32_t* a, const uint32_t* b) {
    const Settings x = In(a), y = In(b);
    return SameLook(x, y) | SameSettings(x, y, true) << 1 | SamePageValues(x, y) << 2;
}
static GameTypeBefore g_before;
void o_forget() { g_before = {}; Settings s; s.phosphors = 0; SetPhosphors(s, 3); SetPhosphors(s, 0); }
void o_model_resolution(uint32_t* s, int model) { Settings x = In(s); ModelResolution(x, model, g_before); Back(x, s); }
void o_set_phosphors(uint32_t* s, int v) { Settings x = In(s); SetPhosphors(x, v); Back(x, s); }
void o_resolution(const uint32_t* s, bool video, Out out, void* ctx) {
    const Settings x = In(s);
    Put(out, ctx, Num(ResolutionIndex(x, video)) + " " + Narrow(ResolutionText(x, video)));
}
void o_names(Out out, void* ctx) {
    std::string t;
    for (int i = 0; i < kModelCount; ++i) t += Narrow(ModelName(i)) + "|" + Narrow(ModelDescription(i)) + "\n";
    for (int i = 0; i < 5; ++i) t += Narrow(BezelName(i)) + "\n";
    for (bool video : {false, true}) {
        int n = 0;
        const ResolutionChoice* c = ResolutionChoices(video, &n);
        for (int i = 0; i < n; ++i)
            t += Num(c[i].lines) + "|" + Num(c[i].width) + "|" + Narrow(c[i].label) + "|" + Narrow(c[i].hint) + "|" + Num(c[i].pc) +
                 Num(c[i].interlaced) + "\n";
    }
    Put(out, ctx, t + DefaultSettingsText());
}
void o_hotkeys(uint32_t out[6]) {
    const Hotkeys h = LoadHotkeys();
    const unsigned v[6] = {h.toggle, h.mask, h.reload, h.presetPrev, h.presetNext, h.compare};
    for (int i = 0; i < 6; ++i) out[i] = v[i];
}
uint32_t o_parse_hotkey(Str t) { return ParseHotkey(t); }
void o_hotkey_name(uint32_t code, Out out, void* ctx) { Put(out, ctx, HotkeyName(code)); }
void o_ini_value(Str section, Str key, Out out, void* ctx) { Put(out, ctx, ReadIniValue(section, key)); }
void o_without_remote(Str text, Out out, void* ctx) {
    std::string dropped;
    const std::string t = WithoutRemoteProfiles(text, dropped);
    Put(out, ctx, t + "\n<" + dropped + ">");
}

// ---- presets
static std::string Dump(const PresetRead& r, uint32_t* look) {
    if (!r.ok()) return "error " + Num((int)r.error);
    const Preset& p = r.preset;
    Back(p.look, look);
    return p.name + "\n" + p.author + "\n" + p.description + "\n" + p.madeWith + "\n" + p.minVersion + "\n" + Num(p.format) + " " +
           Num(p.gameType) + " " + Num(r.newerFormat) + Num(r.needsNewer) + Num(PresetCarriesShape(p.look));
}
void o_preset_read(Str bytes, Str fallback, uint32_t* look, Out out, void* ctx) {
    Put(out, ctx, Dump(ReadPreset(bytes, PHOSPHOR_VERSION_STRING, fallback), look));
}
void o_preset_text(Str bytes, Out out, void* ctx) {
    const PresetRead r = ReadPreset(bytes, PHOSPHOR_VERSION_STRING);
    if (r.ok()) Put(out, ctx, WritePreset(r.preset));
}
void o_preset_make(const uint32_t* s, Str name, Str author, Str about, Out out, void* ctx) {
    Put(out, ctx, WritePreset(MakePreset(In(s), name, author, about, PHOSPHOR_VERSION_STRING)));
}
int o_preset_use(uint32_t* s, Str bytes, bool shape) {
    const PresetRead r = ReadPreset(bytes, PHOSPHOR_VERSION_STRING);
    if (!r.ok()) return -1;
    Settings x = In(s);
    const int before = PresetLookEquals(x, r.preset.look, shape);
    UsePresetOn(x, r.preset, shape);
    Back(x, s);
    return before | PresetLookEquals(x, r.preset.look, shape) << 1;
}
void o_preset_names(Str name, int n, Out out, void* ctx) {
    const PresetNameParts p = SplitPresetName(name);
    Put(out, ctx, CleanPresetText(name, 40) + "\n" + PresetFileStem(name) + "\n" + NumberedPresetName(name, n) + "\n" + p.category +
                      "\n" + p.title);
}
int o_compare_versions(Str a, Str b) { return ComparePresetVersions(a, b); }

// ---- library and suggestions
static std::string Entries(const std::vector<LibraryEntry>& l) {
    std::string t;
    for (auto& e : l) t += e.file + "=" + e.sha256 + "\n";
    return t;
}
void o_library(Str bytes, Str state, Str have, Out out, void* ctx) {
    const LibraryIndex x = ParseLibraryIndex(bytes);
    if (!x.ok()) return Put(out, ctx, "error " + Num((int)x.error));
    std::map<std::string, std::string> files;
    for (auto& e : ParseLibraryIndex(have).presets) files[e.file] = e.sha256;
    const LibraryPlan p = PlanLibrary(x, files, ParseLibraryState(state));
    Put(out, ctx, Num(x.version) + "\n" + Entries(x.presets) + "-" + Entries(x.data) + "-" + Entries(p.add) + "-" + Entries(p.update) +
                      "-" + Entries(p.removed));
}
void o_library_state(Str text, Out out, void* ctx) { Put(out, ctx, WriteLibraryState(ParseLibraryState(text))); }
static SuggestList g_list;
int o_suggest_parse(Str bytes) { g_list = ParseSuggestList(bytes); return (int)g_list.error; }
void o_suggest_match(Str path, Str core, bool legacy, Out out, void* ctx) {
    const SuggestMatch m = MatchConsole(g_list, {path, core, legacy});
    Put(out, ctx, Num(g_list.version) + (m.perConsole ? " each " : " ") +
                      (m.console ? m.console->id + "|" + m.console->name + "|" + m.console->preset : std::string("none")));
}
void o_suggest_names(Str a, Out out, void* ctx) {
    Put(out, ctx, LibretroCore(a) + "\n" + SectionProgram(a) + "\n" + SectionConsole(a) + "\n" + JoinSectionList(ParseSectionList(a)));
}

// ---- the filter's numbers
void o_mpv(const uint32_t* s, Out out, void* ctx) { Put(out, ctx, MpvShader(In(s), "0.0")); }
void o_sample(const uint32_t* s, int w, int h, double perLine, double columns, uint32_t* pixels) {
    std::vector<uint32_t> px;
    RenderSample(In(s), {w, h, perLine, columns}, px);
    std::memcpy(pixels, px.data(), px.size() * 4);
}
void o_probe(uint32_t w, uint32_t h, const uint8_t* cols, const uint8_t* rows) { rt::FeedProbe(w, h, cols, rows); }
// hdr: 0 none, 1 HDR output, 2 HDR10 game, 3 scRGB game
void o_params(const uint32_t* s, uint32_t w, uint32_t h, int flags, int field, int hdr, float white, float peak, uint32_t* out) {
    rt::PassParams p = rt::MakeParamsFor(In(s), w, h, flags & 1, flags & 2, flags & 4 ? 10 : 8, field);
    if (hdr == 1) rt::ApplyHdrOutput(p, white, peak);
    if (hdr > 1) rt::ApplyGameHdr(p, hdr == 2, white, peak);
    std::memcpy(out, &p.signal, 128);
    std::memcpy(out + 32, &p.crt, 128);
    out[64] = p.srcW;
    out[65] = p.srcH;
}
static rt::BarFinder g_bars;
void o_bars(bool fresh, uint32_t w, uint32_t h, const uint8_t* cols, const uint8_t* rows, uint32_t* out) {
    if (fresh) g_bars = {};
    g_bars.Feed(w, h, cols, rows);
    out[0] = g_bars.barX;
    out[1] = g_bars.barY;
}
static rt::FieldClock g_clock;
int o_field(bool fresh, double since) {
    if (fresh) g_clock = {};
    return g_clock.Next(since);
}
int o_levels(uint32_t a, uint32_t b) {
    const uint16_t half[4] = {(uint16_t)a, (uint16_t)(a >> 16), (uint16_t)b, (uint16_t)(b >> 16)};
    return rt::Level8((const uint8_t*)&a) | rt::Level10(a) << 8 | rt::LevelFloat(half) << 16;
}

// ---- which programs are games
void o_program(Str path, Str modules, Str nearby, Str windows, Str own, Out out, void* ctx) {
    const auto lines = [](const std::string& s) {
        std::vector<std::wstring> all;
        for (size_t at = 0; at < s.size();) {
            const size_t end = std::min(s.find('\n', at), s.size());
            all.push_back(Widen(s.substr(at, end - at)));
            at = end + 1;
        }
        return all;
    };
    const std::wstring p = Widen(path);
    const wchar_t* group = NotGameCategory(p);
    Put(out, ctx, (group ? Narrow(group) : "") + "|" + std::to_string(NeverAPlayer(p)) + "|" + std::to_string(IsEmulator(p)) + "|" +
                      std::to_string((int)FindGameEvidence(p, lines(modules))) + "|" +
                      std::to_string(IsNotGame(p, Widen(windows), SplitNameList(Widen(own)))) + "|" +
                      Narrow(DetectAntiCheat(p, lines(modules), lines(nearby))));
}
void o_name_list(Str list, Str exe, bool present, Out out, void* ctx) {
    Put(out, ctx, Narrow(WithName(Widen(list), Widen(exe), present)));
}
// flags: the seven facts in their order, evidence in the next two bits
int o_score(int flags) {
    GameFacts f;
    f.filtered = flags & 1, f.listed = flags & 2, f.notGame = flags & 4, f.vulkanOrD3D12 = flags & 8;
    f.otherApi = flags & 16, f.fullscreen = flags & 32, f.emulator = flags & 64;
    f.evidence = (GameEvidence)(flags >> 7);
    return GameScore(f);
}
bool o_follow(int shown, int now) { return FollowForeground(shown, now); }
}
