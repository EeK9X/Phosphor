#include "preset.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "text.h"

namespace phosphor {

namespace {

// ---------------------------------------------------------------- the look keys, in file order

enum KeyType { kFloat2, kFloat3, kInt, kBool, kKelvin };
struct LookKey {
    const char* key;
    KeyType type;
    bool shape;   // tube and bezel: used only with "Tube and bezel"
    float Settings::*f;
    int Settings::*i;
    bool Settings::*b;
};
#define F(k, m, sh) {k, kFloat2, sh, &Settings::m, nullptr, nullptr}
#define I(k, m, sh) {k, kInt, sh, nullptr, &Settings::m, nullptr}
#define B(k, m, sh) {k, kBool, sh, nullptr, nullptr, &Settings::m}
const LookKey kKeys[] = {
    F("scanline_strength", scanStrength, false),
    F("beam_min", beamMin, false),
    F("beam_max", beamMax, false),
    I("mask_type", mask, false),
    I("mask_size", maskSize, false),
    B("mask_bgr", maskBgr, false),
    F("mask_strength", maskStrength, false),
    F("mask_highlights", maskHighlights, false),
    F("blur", blur, false),
    F("glow", glow, false),
    I("cable", cable, false),
    F("ringing", ringing, false),
    F("gamma", gamma, false),
    {"color_temperature", kKelvin, false, &Settings::temperature, nullptr, nullptr},
    F("saturation", saturation, false),
    I("phosphors", phosphors, false),
    F("brightness", brightness, false),
    F("screen_curve", curve, true),
    I("curve_type", curveType, true),
    F("convergence", convergence, true),
    I("bezel", bezel, true),
    F("bezel_size", bezelSize, true),
    F("bezel_reflection", bezelReflect, true),
    F("bezel_glow", bezelGlow, true),
    B("bezel_extended", bezelExtended, true),
    {"black_level", kFloat3, false, &Settings::blackLevel, nullptr, nullptr},   // 0.19 keys: new ones go at the end
    I("video_levels", videoLevels, false),
    I("bezel_color", bezelColor, true),   // 0.31
    B("bezel_fit", bezelFit, true),
    B("mask_soft", maskSoft, false),   // 0.35
    F("corner_focus", cornerFocus, true),   // 0.44
};
#undef F
#undef I
#undef B

// Two decimals in the C locale whatever the process locale is (a game or library may call setlocale).
std::string Fixed2(float v) {
    long long hundredths = std::llround((double)v * 100.0);
    const bool neg = hundredths < 0;
    if (neg) hundredths = -hundredths;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%s%lld.%02lld", neg ? "-" : "", hundredths / 100, hundredths % 100);
    return buf;
}

std::string Fixed3(float v) {
    long long thousandths = std::llround((double)v * 1000.0);
    const bool neg = thousandths < 0;
    if (neg) thousandths = -thousandths;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%s%lld.%03lld", neg ? "-" : "", thousandths / 1000, thousandths % 1000);
    return buf;
}

std::string ValueText(const Settings& s, const LookKey& k) {
    switch (k.type) {
        case kFloat2: return Fixed2(s.*(k.f));
        case kFloat3: return Fixed3(s.*(k.f));
        case kKelvin: return std::to_string((long long)std::llround(s.*(k.f)));
        case kInt: return std::to_string(s.*(k.i));
        case kBool: return s.*(k.b) ? "1" : "0";
    }
    return {};
}

// ---------------------------------------------------------------- UTF-8

void PutUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) out += (char)cp;
    else if (cp < 0x800) out += (char)(0xC0 | (cp >> 6)), out += (char)(0x80 | (cp & 0x3F));
    else if (cp < 0x10000) out += (char)(0xE0 | (cp >> 12)), out += (char)(0x80 | ((cp >> 6) & 0x3F)), out += (char)(0x80 | (cp & 0x3F));
    else out += (char)(0xF0 | (cp >> 18)), out += (char)(0x80 | ((cp >> 12) & 0x3F)), out += (char)(0x80 | ((cp >> 6) & 0x3F)), out += (char)(0x80 | (cp & 0x3F));
}

// Decodes the next code point; invalid bytes give U+FFFD and move on by one byte.
unsigned NextUtf8(const std::string& s, size_t& i) {
    const unsigned char c = (unsigned char)s[i];
    auto cont = [&](size_t k) { return i + k < s.size() && ((unsigned char)s[i + k] & 0xC0) == 0x80; };
    if (c < 0x80) { ++i; return c; }
    if (c >= 0xC2 && c <= 0xDF && cont(1)) {
        const unsigned cp = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F);
        i += 2;
        return cp;
    }
    if (c >= 0xE0 && c <= 0xEF && cont(1) && cont(2)) {
        const unsigned cp = ((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F);
        if (cp >= 0x800 && (cp < 0xD800 || cp > 0xDFFF)) { i += 3; return cp; }
    }
    if (c >= 0xF0 && c <= 0xF4 && cont(1) && cont(2) && cont(3)) {
        const unsigned cp = ((c & 0x07) << 18) | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F);
        if (cp >= 0x10000 && cp <= 0x10FFFF) { i += 4; return cp; }
    }
    ++i;
    return 0xFFFD;
}

// UTF-16 (with BOM) to UTF-8. Unpaired surrogates become U+FFFD.
std::string Utf16ToUtf8(const std::string& bytes, bool bigEndian) {
    std::string out;
    auto unit = [&](size_t i) -> unsigned {
        const unsigned char a = (unsigned char)bytes[i], b = (unsigned char)bytes[i + 1];
        return bigEndian ? (a << 8) | b : (b << 8) | a;
    };
    for (size_t i = 2; i + 1 < bytes.size(); i += 2) {
        unsigned u = unit(i);
        if (u >= 0xD800 && u <= 0xDBFF && i + 3 < bytes.size()) {
            const unsigned lo = unit(i + 2);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                PutUtf8(out, 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00));
                i += 2;
                continue;
            }
        }
        PutUtf8(out, (u >= 0xD800 && u <= 0xDFFF) ? 0xFFFD : u);
    }
    return out;
}

bool Hidden(unsigned cp) {
    return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) ||                    // control characters, line breaks
           cp == 0x2028 || cp == 0x2029 ||                               // line and paragraph separators
           cp == 0x200B || cp == 0x200E || cp == 0x200F ||               // zero width space, direction marks
           (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069) ||   // direction overrides
           cp == 0x061C || cp == 0xFEFF || cp == 0xFFFD || (cp >= 0xFFF9 && cp <= 0xFFFB);
}

}  // namespace

// ---------------------------------------------------------------- text

std::string CleanPresetText(const std::string& utf8, size_t maxChars) {
    std::string out;
    size_t chars = 0;
    bool space = false;
    for (size_t i = 0; i < utf8.size() && chars < maxChars;) {
        unsigned cp = NextUtf8(utf8, i);
        if (cp == '\t' || cp == '\r' || cp == '\n' || cp == 0x2028 || cp == 0x2029 || cp == 0xA0 || cp == 0x3000) cp = ' ';
        if (cp != ' ' && Hidden(cp)) continue;
        if (cp == ' ') {
            space = !out.empty();
            continue;
        }
        if (space && chars + 1 < maxChars) out += ' ', ++chars;
        space = false;
        PutUtf8(out, cp);
        ++chars;
    }
    return out;
}

std::string PresetFileStem(const std::string& name) {
    std::string clean = CleanPresetText(name, kPresetNameMax), out;
    for (char c : clean) out += std::strchr("<>:\"/\\|?*", c) ? '_' : c;
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    while (!out.empty() && (out.front() == '.' || out.front() == ' ')) out.erase(out.begin());
    if (out.empty()) return "Preset";
    // Device names Windows reserves, with or without an extension ("con", "COM1.txt"), and COM/LPT with ¹ ² ³.
    std::string base = Lower(out.substr(0, out.find('.')));
    while (!base.empty() && base.back() == ' ') base.pop_back();
    static const char* kReserved[] = {"con", "prn", "aux", "nul", "conin$", "conout$"};
    bool reserved = false;
    for (const char* r : kReserved) reserved = reserved || base == r;
    if ((base.rfind("com", 0) == 0 || base.rfind("lpt", 0) == 0) && base.size() >= 4) {
        const std::string tail = base.substr(3);
        reserved = reserved || (tail.size() == 1 && tail[0] >= '0' && tail[0] <= '9') || tail == "\xC2\xB9" ||
                   tail == "\xC2\xB2" || tail == "\xC2\xB3";
    }
    if (reserved) out = "_" + out;
    return out;
}

std::string NumberedPresetName(const std::string& name, int n) {
    const std::string suffix = " (" + std::to_string(n) + ")";
    std::string base = CleanPresetText(name, kPresetNameMax - suffix.size());
    return base + suffix;
}

PresetNameParts SplitPresetName(const std::string& name) {
    constexpr size_t kCategoryMax = 16;
    const size_t colon = name.find(": ");
    if (colon == std::string::npos || colon == 0 || colon > kCategoryMax || name.find(':') < colon ||
        name.find_first_not_of(' ', colon + 2) == std::string::npos || name[0] == ' ')
        return {"", name};
    return {name.substr(0, colon), name.substr(name.find_first_not_of(' ', colon + 2))};
}

int ComparePresetVersions(const std::string& a, const std::string& b) {
    auto parts = [](const std::string& v) {
        long p[3] = {0, 0, 0};
        const char* s = v.c_str();
        for (int k = 0; k < 3 && *s; ++k) {
            p[k] = std::strtol(s, const_cast<char**>(&s), 10);
            if (*s == '.') ++s;
            else break;
        }
        return std::vector<long>{p[0], p[1], p[2]};
    };
    const auto x = parts(a), y = parts(b);
    for (int k = 0; k < 3; ++k)
        if (x[k] != y[k]) return x[k] < y[k] ? -1 : 1;
    return 0;
}

// ---------------------------------------------------------------- read and write

PresetRead ReadPreset(const std::string& raw, const std::string& appVersion, const std::string& fallbackName) {
    PresetRead r;
    if (raw.empty()) return r.error = PresetError::Empty, r;
    if (raw.size() > kPresetMaxBytes * 2) return r.error = PresetError::TooBig, r;   // UTF-16 is up to twice the size
    std::string text;
    if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) text = Utf16ToUtf8(raw, false);
    else if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFE && (unsigned char)raw[1] == 0xFF) text = Utf16ToUtf8(raw, true);
    else text = raw.size() >= 3 && raw.compare(0, 3, "\xEF\xBB\xBF") == 0 ? raw.substr(3) : raw;
    if (text.size() > kPresetMaxBytes) return r.error = PresetError::TooBig, r;
    if (text.find('\0') != std::string::npos) return r.error = PresetError::Binary, r;
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) return r.error = PresetError::Empty, r;

    Preset& p = r.preset;
    p.look = FactorySettings();
    p.format = 0;
    bool inPreset = false, inLook = false, sawPreset = false, sawFormat = false;
    // One kind of line end: CRLF and a bare CR (old Mac files) become LF.
    std::string norm;
    norm.reserve(text.size());
    for (size_t k = 0; k < text.size(); ++k) {
        if (text[k] == '\r') {
            norm += '\n';
            if (k + 1 < text.size() && text[k + 1] == '\n') ++k;
        } else norm += text[k];
    }
    size_t lines = 0;
    size_t i = 0;
    while (i < norm.size()) {
        size_t end = norm.find('\n', i);
        if (end == std::string::npos) end = norm.size();
        if (end - i > kPresetMaxLine) return r.error = PresetError::TooBig, r;
        if (++lines > kPresetMaxLines) return r.error = PresetError::TooBig, r;
        const std::string line = Trim(norm.substr(i, end - i));
        i = end + 1;
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            const std::string section = Lower(Trim(line.substr(1, line.size() - 2)));
            inPreset = section == "preset";
            inLook = section == "look";
            sawPreset = sawPreset || inPreset;
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = Lower(Trim(line.substr(0, eq)));
        std::string value = Trim(line.substr(eq + 1));
        if (inPreset) {   // text values keep ; and # (a name may be "Best #1")
            if (key == "format") {
                char* stop = nullptr;
                const long f = std::strtol(value.c_str(), &stop, 10);
                if (stop != value.c_str() && *stop == '\0' && f >= 1 && f <= 1000) p.format = (int)f, sawFormat = true;
            } else if (key == "name") p.name = CleanPresetText(value, kPresetNameMax);
            else if (key == "author") p.author = CleanPresetText(value, kPresetAuthorMax);
            else if (key == "description") p.description = CleanPresetText(value, kPresetDescriptionMax);
            else if (key == "made_with") p.madeWith = CleanPresetText(value, 20);
            else if (key == "min_version") p.minVersion = CleanPresetText(value, 20);
        } else if (inLook) {
            const size_t comment = value.find_first_of(";#");
            if (comment != std::string::npos) value = Trim(value.substr(0, comment));
            // Only look keys: a preset never sets a game's line count, picture shape or on/off.
            if (key == "crt_model" || key == "model_shape") {
                ApplySettingValue(p.look, key, value);
                continue;
            }
            if (key == "game_type") {
                if (value == "0" || value == "1") p.gameType = value[0] - '0';
                continue;
            }
            for (const LookKey& k : kKeys)
                if (key == k.key) ApplySettingValue(p.look, key, value);
        }
    }
    if (!sawPreset || !sawFormat) return r.error = PresetError::NotPreset, r;
    if (p.look.beamMax < p.look.beamMin) p.look.beamMax = p.look.beamMin;
    if (p.name.empty()) p.name = CleanPresetText(fallbackName, kPresetNameMax);
    if (p.name.empty()) p.name = "Preset";
    r.newerFormat = p.format > kPresetFormat;
    r.needsNewer = !p.minVersion.empty() && ComparePresetVersions(p.minVersion, appVersion) > 0;
    return r;
}

std::string WritePreset(const Preset& p) {
    std::string out = "; Phosphor preset. To use it: Phosphor > CRT filter > Presets > Import preset from file.\n";
    out += "[preset]\n";
    out += "format=" + std::to_string(p.format < 1 ? kPresetFormat : p.format) + "\n";
    out += "name=" + CleanPresetText(p.name, kPresetNameMax) + "\n";
    const std::string author = CleanPresetText(p.author, kPresetAuthorMax);
    if (!author.empty()) out += "author=" + author + "\n";
    const std::string description = CleanPresetText(p.description, kPresetDescriptionMax);
    if (!description.empty()) out += "description=" + description + "\n";
    out += "made_with=" + CleanPresetText(p.madeWith, 20) + "\n";
    const std::string minVersion = CleanPresetText(p.minVersion, 20);
    if (!minVersion.empty()) out += "min_version=" + minVersion + "\n";
    out += "\n[look]\n";
    out += "crt_model=" + std::to_string(p.look.model) + "\n";
    out += std::string("model_shape=") + (p.look.modelShape ? "1" : "0") + "\n";
    for (const LookKey& k : kKeys) {
        if (std::strcmp(k.key, "corner_focus") == 0 && p.look.cornerFocus < 0.005f) continue;   // 0.44: only when used
        out += std::string(k.key) + "=" + ValueText(p.look, k) + "\n";
    }
    if (p.gameType == 0 || p.gameType == 1) out += "game_type=" + std::to_string(p.gameType) + "\n";   // 0.31
    return out;
}

Preset MakePreset(const Settings& look, const std::string& name, const std::string& author, const std::string& description,
                  const std::string& appVersion) {
    Preset p;
    p.name = CleanPresetText(name, kPresetNameMax);
    if (p.name.empty()) p.name = "Preset";
    p.author = CleanPresetText(author, kPresetAuthorMax);
    p.description = CleanPresetText(description, kPresetDescriptionMax);
    p.madeWith = appVersion;
    p.look = FactorySettings();
    ApplyPresetLook(p.look, look, true);
    p.look.model = look.model != kModelCustom ? look.model : look.baseModel;
    p.look.modelShape = look.modelShape;
    p.gameType = look.decimateX ? 1 : 0;
    // What the file will hold: the same numbers as reading it back gives.
    return ReadPreset(WritePreset(p), appVersion).preset;
}

// ---------------------------------------------------------------- using a preset

void ApplyPresetLook(Settings& s, const Settings& look, bool withShape) {
    for (const LookKey& k : kKeys) {
        if (k.shape && !withShape) continue;
        if (k.f) s.*(k.f) = look.*(k.f);
        else if (k.i) s.*(k.i) = look.*(k.i);
        else s.*(k.b) = look.*(k.b);
    }
    s.model = kModelCustom;
}

Settings PresetLookOn(const Preset& p, int screenHeight) {
    Settings look = p.look;
    if (p.fitMask) look.maskSize = FitMask(look.maskSize, screenHeight);
    return look;
}

bool PresetInUse(const Settings& s, const Preset& p, const std::vector<int>& screenHeights) {
    if (PresetLookEquals(s, p.look, s.modelShape)) return true;   // a library preset too: used before 0.55, or on a 4K screen
    return p.fitMask && std::any_of(screenHeights.begin(), screenHeights.end(),
                                    [&](int h) { return PresetLookEquals(s, PresetLookOn(p, h), s.modelShape); });
}

void UsePresetOn(Settings& s, const Preset& p, bool withShape, int screenHeight) {
    const bool own = PresetCarriesShape(p.look);
    ApplyPresetLook(s, PresetLookOn(p, screenHeight), withShape && own);
    if (p.look.model > kModelCustom && p.look.model < kModelCount) s.baseModel = p.look.model;
    if (withShape && !own) ApplyModelShape(s, ShapeModel(s));
    if (p.gameType >= 0) {
        s.decimateX = p.gameType == 1;
        s.lineAverage = p.gameType == 0;
    }
}

bool PresetCarriesShape(const Settings& look) { return look.modelShape || PresetHasShape(look); }

bool PresetLookEquals(const Settings& s, const Settings& look, bool withShape) {
    withShape = withShape && PresetCarriesShape(look);
    for (const LookKey& k : kKeys) {
        if (k.shape && !withShape) continue;
        if (ValueText(s, k) != ValueText(look, k)) return false;
    }
    return true;
}

bool PresetHasShape(const Settings& look) {
    return look.curve > 0.004f || look.convergence > 0.004f || look.cornerFocus > 0.004f || look.bezel != 0;
}

// ---------------------------------------------------------------- folder

std::string PresetsDir() {
#ifdef _WIN32
    // Next to the default Profiles folder: <Phosphor folder>\Presets, %APPDATA%\Phosphor\Presets, or with
    // PHOSPHOR_CONFIG <data folder>\Presets.
    std::string profiles = DefaultProfilesDir();
    const size_t slash = profiles.find_last_of("\\/");
    return (slash == std::string::npos ? std::string(".") : profiles.substr(0, slash)) + "\\Presets";
#else
    return DataDir() + "/presets";
#endif
}

}  // namespace phosphor
