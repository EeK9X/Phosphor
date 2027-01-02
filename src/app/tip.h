#pragma once
// The tooltip of the main window, the dialogs and the preset windows: one look everywhere, in the dialogs' colors.

#include <windows.h>

#include <string>

namespace phosphor {

// Shows `text` under `anchor` (screen pixels; above it when there is no room below), inside owner's window.
void ShowTipWindow(HWND owner, const RECT& anchor, const std::wstring& text, float scale);
void HideTipWindow();

// For windows that only need "this control has this text": tell it where the pointer is, and pass on kHoverTipTimer.
constexpr UINT_PTR kHoverTipTimer = 97;
struct HoverTip {
    int target = -1;
    RECT anchor{};
    std::wstring text;
    // target -1: nothing with a tooltip there. anchor in client pixels.
    void Move(HWND owner, int now, const RECT& at, const std::wstring& what);
    void Show(HWND owner, float scale);   // the timer ran out
    void Hide(HWND owner);                // a click, a key, the pointer left
};

}  // namespace phosphor
