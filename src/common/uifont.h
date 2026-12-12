// The UI font: Segoe UI Variable Text where installed (Windows 11), else Segoe UI. Sizes are pixels at 100%.
#pragma once
#include <windows.h>

namespace phosphor {

inline const wchar_t* UiFontFace() {
    static const wchar_t* face = [] {
        LOGFONTW lf{};
        lf.lfCharSet = DEFAULT_CHARSET;
        wcscpy_s(lf.lfFaceName, L"Segoe UI Variable Text");
        bool found = false;
        HDC dc = GetDC(nullptr);
        EnumFontFamiliesExW(
            dc, &lf, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) -> int { *(bool*)p = true; return 0; },
            (LPARAM)&found, 0);
        ReleaseDC(nullptr, dc);
        return found ? L"Segoe UI Variable Text" : L"Segoe UI";
    }();
    return face;
}

// A font `px` pixels tall (already multiplied by the current scale by the caller).
inline HFONT MakeUiFont(int px, int weight) {
    return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, UiFontFace());
}

}  // namespace phosphor
