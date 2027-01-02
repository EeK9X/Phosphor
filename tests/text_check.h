// Compiled into the test build of tests/text_fit_test.sh only (g++ -include): every text the app draws goes through
// this check first. Each different text is written once to the file named by PHOSPHOR_TEST_TEXT_LOG:
//   ok|CUT|DOTS <needed>x<needed> in <room>x<room>: <text>
// CUT means the text needs more lines or more width than its box has, so the person sees only part of it.
// DOTS is the same for a single line that ends in an ellipsis.
//   LAYOUT <what is wrong>
// LAYOUT lines come from the main window's tabs and the dialogs, each time one is laid out (EeK's design rules):
// boxes at least 8 design pixels apart and their left edges the same or 8 apart, what sits under a dialog's heading on the heading's left edge, tooltips of
// at most 20 words and dialogs of at most 35, buttons side by side equally wide, a column of controls right after
// its longest name, and no "On" or "Off" written beside a switch.
// Wine has no Segoe UI, and its stand-in font has shorter lines, so wrapped text counts with Segoe UI's line height
// (1.33 times the font size). 0.39.0's third line of the update note was cut on Windows and fitted under Wine.
#pragma once
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

#define PHOSPHOR_LAYOUT_CHECK 1

inline void LayoutFault(const std::wstring& what) {
    static const wchar_t* file = _wgetenv(L"PHOSPHOR_TEST_TEXT_LOG");
    static std::set<std::wstring> seen;
    if (!file || !seen.insert(what).second) return;
    std::string utf8(what.size() * 3 + 1, '\0');
    utf8.resize(WideCharToMultiByte(CP_UTF8, 0, what.c_str(), (int)what.size(), &utf8[0], (int)utf8.size(), nullptr, nullptr));
    for (char& c : utf8)
        if (c == '\n' || c == '\r') c = ' ';
    if (FILE* f = _wfopen(file, L"ab")) {
        std::fprintf(f, "LAYOUT %s\n", utf8.c_str());
        std::fclose(f);
    }
}

inline int CountWords(const std::wstring& s) {
    int n = 0;
    bool in = false;
    for (wchar_t c : s) {
        const bool space = c == L' ' || c == L'\n' || c == L'\r' || c == L'\u00a0';
        if (!space && !in) ++n;
        in = !space;
    }
    return n;
}

inline void CheckWords(const std::wstring& s, int most, const wchar_t* where) {
    if (const int n = CountWords(s); n > most) LayoutFault(std::to_wstring(n) + L" words, at most " + std::to_wstring(most) + L" in " + where + L": " + s);
}

// scale: screen pixels per design pixel. A box inside another one (a button on a list row) is fine.
inline void CheckGaps(const std::vector<RECT>& boxes, float scale, const std::wstring& where) {
    const int least = (int)(8 * scale) - 2;   // rounding
    for (size_t i = 0; i < boxes.size(); ++i)
        for (size_t j = i + 1; j < boxes.size(); ++j) {
            const RECT &a = boxes[i], &b = boxes[j];
            const int dx = std::max(a.left, b.left) - std::min(a.right, b.right), dy = std::max(a.top, b.top) - std::min(a.bottom, b.bottom);
            const int gap = std::max(dx, dy);
            if (const int off = (int)(std::abs(a.left - b.left) / scale + 0.5f); off > 0 && off < 8)
                LayoutFault(L"left edges are " + std::to_wstring(off) + L" off in " + where + L", at " + std::to_wstring((int)(b.left / scale)) +
                            L"," + std::to_wstring((int)(b.top / scale)));
            if (gap < least)
                LayoutFault(L"two boxes are " + std::to_wstring((int)(gap / scale)) + L" apart in " + where + L", at " +
                            std::to_wstring((int)(b.left / scale)) + L"," + std::to_wstring((int)(b.top / scale)));
        }
}

// Buttons side by side are equally wide.
inline void CheckButtonRow(const std::vector<RECT>& buttons, float scale, const std::wstring& where) {
    for (const RECT& a : buttons)
        for (const RECT& b : buttons)
            if (a.top == b.top && b.left > a.right && b.left - a.right < 12 * scale &&
                std::abs((a.right - a.left) - (b.right - b.left)) > 2)   // rounding
                LayoutFault(L"two buttons in a row differ in width in " + where + L", at " + std::to_wstring((int)(b.left / scale)) + L"," +
                            std::to_wstring((int)(b.top / scale)));
}

// Controls with their name in front: a column starts 8 to 40 design pixels after its longest name.
struct NamedControl {
    std::wstring name;
    LONG nameLeft, controlLeft;
};
inline void CheckColumns(const std::vector<NamedControl>& all, HFONT font, float scale, const std::wstring& where) {
    HDC dc = GetDC(nullptr);
    const HGDIOBJ old = SelectObject(dc, font);
    for (const auto& column : all) {
        LONG end = 0;
        std::wstring longest;
        for (const auto& c : all) {
            if (c.nameLeft != column.nameLeft || c.controlLeft != column.controlLeft) continue;
            SIZE size{};
            GetTextExtentPoint32W(dc, c.name.c_str(), (int)c.name.size(), &size);
            if (c.nameLeft + size.cx > end) end = c.nameLeft + size.cx, longest = c.name;
        }
        const int gap = (int)std::lround((column.controlLeft - end) / scale);
        if (gap < 8 || gap > 40)
            LayoutFault(L"the controls start " + std::to_wstring(gap) + L" after the name \"" + longest + L"\" in " + where);
    }
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
}

inline std::vector<RECT> g_switchBoxes;   // the open tab's switches

// A switch shows its state by position and color alone.
inline void CheckSwitchWord(const std::wstring& s, const RECT& box) {
    if (s != L"On" && s != L"Off") return;
    for (const RECT& w : g_switchBoxes)
        if (box.top < w.bottom && box.bottom > w.top && box.left >= w.right && box.left - w.right < w.right - w.left)
            LayoutFault(L"\"" + s + L"\" is written beside a switch");
}

inline int TextCheckDraw(HDC dc, LPCWSTR text, int count, LPRECT box, UINT flags) {
    static const wchar_t* file = _wgetenv(L"PHOSPHOR_TEST_TEXT_LOG");
    const std::wstring s(text, count < 0 ? wcslen(text) : (size_t)count);
    if (file && !(flags & DT_CALCRECT) && !s.empty()) {
        CheckSwitchWord(s, *box);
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
