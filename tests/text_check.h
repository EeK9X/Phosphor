// Compiled into the test build of tests/text_fit_test.sh only (g++ -include): every text the app draws goes through
// this check first. Each different text is written once to the file named by PHOSPHOR_TEST_TEXT_LOG:
//   ok|CUT|DOTS <needed>x<needed> in <room>x<room>: <text>
// CUT means the text needs more lines or more width than its box has, so the person sees only part of it.
// DOTS is the same for a single line that ends in an ellipsis.
// Wine has no Segoe UI, and its stand-in font has shorter lines, so wrapped text counts with Segoe UI's line height
// (1.33 times the font size). 0.39.0's third line of the update note was cut on Windows and fitted under Wine.
#pragma once
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>

inline int TextCheckDraw(HDC dc, LPCWSTR text, int count, LPRECT box, UINT flags) {
    static const wchar_t* file = _wgetenv(L"PHOSPHOR_TEST_TEXT_LOG");
    const std::wstring s(text, count < 0 ? wcslen(text) : (size_t)count);
    if (file && !(flags & DT_CALCRECT) && !s.empty()) {
        const int roomW = box->right - box->left, roomH = box->bottom - box->top;
        RECT need{0, 0, std::max(1, roomW), 0};
        DrawTextW(dc, s.c_str(), (int)s.size(), &need,
                  (flags & ~(DT_END_ELLIPSIS | DT_VCENTER | DT_BOTTOM | DT_RIGHT | DT_CENTER)) | DT_CALCRECT);
        TEXTMETRICW tm{};
        GetTextMetricsW(dc, &tm);
        const LONG segoeLine = (LONG)((tm.tmHeight - tm.tmInternalLeading) * 1.33 + 0.5);
        const bool measured = need.bottom == roomH;   // the app sized this box to the text itself
        if (!(flags & DT_SINGLELINE) && !measured && tm.tmHeight > 0 && segoeLine > tm.tmHeight)
            need.bottom = need.bottom / tm.tmHeight * segoeLine;
        const bool cut = need.right > roomW || need.bottom > roomH;
        char line[2048];
        std::string utf8(s.size() * 3 + 1, '\0');
        utf8.resize(WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &utf8[0], (int)utf8.size(), nullptr, nullptr));
        for (char& c : utf8)
            if (c == '\n' || c == '\r') c = ' ';
        const bool dots = (flags & DT_SINGLELINE) && (flags & DT_END_ELLIPSIS) && need.bottom <= roomH;
        std::snprintf(line, sizeof(line), "%s %ldx%ld in %dx%d: %s\n", !cut ? "ok" : dots ? "DOTS" : "CUT", need.right,
                      need.bottom, roomW, roomH, utf8.c_str());
        static std::set<std::string> seen;
        if (seen.insert(line).second)
            if (FILE* f = _wfopen(file, L"ab")) {
                std::fputs(line, f);
                std::fclose(f);
            }
    }
    return DrawTextW(dc, text, count, box, flags);
}
#define DrawTextW TextCheckDraw
