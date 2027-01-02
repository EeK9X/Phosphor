#pragma once
// For the stand-in games: whether Phosphor is in this game and has seen its frames.
#include <windows.h>

#include <cwchar>

#include "../src/layer/status.h"

inline bool PhosphorSeesFrames() {
    static const phosphor::StatusBlock* block = nullptr;
    if (!block) {
        wchar_t name[64];
        std::swprintf(name, 64, L"Local\\PhosphorStatus-%lu", (unsigned long)GetCurrentProcessId());
        if (HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, name)) block = (const phosphor::StatusBlock*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
    }
    return block && *(const volatile uint64_t*)&block->frames >= 3;
}

// --front 1: the game comes back to the front whenever another window is there, as if the player clicked it.
inline bool g_keepFront = false;
inline void KeepFront(const wchar_t* cls) {
    static HWND w = nullptr;
    if (!g_keepFront) return;
    if (!w) w = FindWindowW(cls, nullptr);
    if (w && GetForegroundWindow() != w) SetForegroundWindow(w);
}
