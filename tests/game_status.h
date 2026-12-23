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
