#include "edit.h"

#include "look.h"

namespace phosphor {

bool SameLook(const Settings& a, const Settings& b) {
    return a.model == b.model && a.mask == b.mask && a.maskSize == b.maskSize && a.maskBgr == b.maskBgr &&
           a.maskSoft == b.maskSoft && a.maskStrength == b.maskStrength && a.maskHighlights == b.maskHighlights && a.scanStrength == b.scanStrength &&
           a.beamMin == b.beamMin && a.beamMax == b.beamMax && a.blur == b.blur && a.glow == b.glow && a.cable == b.cable &&
           a.ringing == b.ringing && a.gamma == b.gamma && a.temperature == b.temperature && a.saturation == b.saturation &&
           a.phosphors == b.phosphors && a.brightness == b.brightness;
}
bool SameSettings(const Settings& a, const Settings& b, bool shape) {
    if (!SameLook(a, b)) return false;
    return !shape || (a.curve == b.curve && a.curveType == b.curveType && a.convergence == b.convergence && a.cornerFocus == b.cornerFocus && a.bezel == b.bezel);
}

bool SamePageValues(const Settings& a, const Settings& b) {
    return SameSettings(a, b, true) && a.sourceLines == b.sourceLines && a.autoLines == b.autoLines && a.interlaced == b.interlaced && a.sourceWidth == b.sourceWidth &&
           a.aspect == b.aspect && a.evenLines == b.evenLines && a.decimateX == b.decimateX && a.hdrOutput == b.hdrOutput &&
           a.hdrGame == b.hdrGame && a.hdrWhite == b.hdrWhite &&
           a.verticalGame == b.verticalGame && a.videoLevels == b.videoLevels && a.blackLevel == b.blackLevel &&
           a.composite == b.composite && a.ditherBlend == b.ditherBlend && a.bezelColor == b.bezelColor && a.bezelFit == b.bezelFit &&
           a.bezelExtended == b.bezelExtended && a.bezelSize == b.bezelSize && a.bezelReflect == b.bezelReflect &&
           a.bezelGlow == b.bezelGlow;
}
void CopyLook(const Settings& from, Settings& to) {
    to.mask = from.mask; to.maskSize = from.maskSize; to.maskBgr = from.maskBgr; to.maskStrength = from.maskStrength;
    to.maskHighlights = from.maskHighlights; to.maskSoft = from.maskSoft; to.scanStrength = from.scanStrength; to.beamMin = from.beamMin;
    to.beamMax = from.beamMax; to.blur = from.blur; to.glow = from.glow; to.cable = from.cable; to.ringing = from.ringing;
    to.gamma = from.gamma; to.temperature = from.temperature; to.saturation = from.saturation;
    to.phosphors = from.phosphors; to.brightness = from.brightness;
}

void ModelResolution(Settings& s, int model, GameTypeBefore& before) {
    if (model == kModelCustom) return;
    int n = 0;
    const ResolutionChoice* c = ResolutionChoices(false, &n);
    const int r = ResolutionIndex(s, false);
    const bool pcNow = r >= 0 && c[r].pc;
    if (model == kModelPc && !pcNow) {
        before = {true, s.decimateX, s.sourceLines, s.sourceWidth, s.interlaced, s.autoLines};
        for (int i = 0; i < n; ++i)
            if (c[i].pc) { ApplyResolution(s, false, i); break; }
        s.decimateX = true;   // Game type: Pixel art
        s.lineAverage = false;
    } else if (model != kModelPc && pcNow) {
        for (int i = 0; i < n; ++i)
            if (!c[i].pc && c[i].lines == 240) { ApplyResolution(s, false, i); break; }
        if (before.known) {
            s.decimateX = before.pixelArt;
            s.lineAverage = !s.decimateX;
            s.sourceLines = before.lines; s.sourceWidth = before.width; s.interlaced = before.interlaced; s.autoLines = before.autoLines;   // 0.53: was always 240p
        }
    }
}

void SetPhosphors(Settings& s, int phosphors) {
    static float whiteBefore = 6500.0f;
    const int was = s.phosphors;
    s.phosphors = phosphors;
    if (phosphors == kPhosphorsNtscJ) {
        if (was != kPhosphorsNtscJ) whiteBefore = s.temperature == kNtscJKelvin ? 6500.0f : s.temperature;
        s.temperature = kNtscJKelvin;
    } else if (was == kPhosphorsNtscJ && s.temperature == kNtscJKelvin) {
        s.temperature = whiteBefore;
    }
}

void ResetPageValues(Settings& s, int page, const Settings& base) {
    const Settings before = s;
    CopyPageValues(page, base, s);
    if (!SameLook(before, s)) s.model = SameLook(s, base) ? base.model : kModelCustom;
}

bool FoundNeedsAuto(const Settings& s, const FoundLines& f) { return f.bars && s.aspect != 3 && s.aspect != 4; }

std::string FoundSize(const FoundLines& f) {
    return f.width ? std::to_string(f.width) + " \u00d7 " + std::to_string(f.lines) : std::to_string(f.lines) + " lines";
}

std::string FoundText(const Settings& s, const FoundLines& f) {
    std::string t;
    if (f.finer) t = "Some parts of the picture are finer, about " + std::to_string(f.finer) + " lines. They will look a little softer.";
    if (FoundNeedsAuto(s, f)) t += std::string(t.empty() ? "" : " ") + "It leaves black bars around the picture, so Shape changes to Auto.";
    return t;
}

void UseFound(Settings& s, const FoundLines& f) {
    s.sourceLines = f.lines;
    s.sourceWidth = f.width;
    s.interlaced = s.autoLines = false;
    if (FoundNeedsAuto(s, f)) s.aspect = 3;
}

}  // namespace phosphor
