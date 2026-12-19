// The UI font: Segoe UI Variable Text where installed (Windows 11), else Segoe UI. Sizes are pixels at 100%.
#pragma once
#include <windows.h>

namespace phosphor {

inline bool FontInstalled(const wchar_t* face) {
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(lf.lfFaceName, face);
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(
        dc, &lf, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) -> int { *(bool*)p = true; return 0; },
        (LPARAM)&found, 0);
    ReleaseDC(nullptr, dc);
    return found;
}

inline const wchar_t* UiFontFace() {
    static const wchar_t* face = FontInstalled(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
    return face;
}

struct UiFontChoice {
    const wchar_t* face;
    int weight;
};

// GDI shows a font's Regular and Bold under its family name and every other weight as a family of its own
// ("Segoe UI Variable Text Semibold", "Segoe UI Semibold"). Asking the main family for FW_SEMIBOLD gets Bold, so a
// Semibold that is installed is asked for by its own name at normal weight.
inline UiFontChoice PickUiFont(const wchar_t* face, int weight, bool semiboldFaceInstalled) {
    if (weight != FW_SEMIBOLD || !semiboldFaceInstalled) return {face, weight};
    return {wcscmp(face, L"Segoe UI Variable Text") == 0 ? L"Segoe UI Variable Text Semibold" : L"Segoe UI Semibold",
            FW_NORMAL};
}

// A font `px` pixels tall (already multiplied by the current scale by the caller).
inline HFONT MakeUiFont(int px, int weight) {
    static const bool semibold = FontInstalled(PickUiFont(UiFontFace(), FW_SEMIBOLD, true).face);
    const UiFontChoice f = PickUiFont(UiFontFace(), weight, semibold);
    return CreateFontW(-px, 0, 0, 0, f.weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, f.face);
}

}  // namespace phosphor
