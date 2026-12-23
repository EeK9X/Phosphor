// Windows' own DLLs come from the Windows system folder only, never from the folder a program sits in.
#pragma once

#include <windows.h>

namespace phosphor {

// The copy a game already uses (DXVK and ReShade put their own dxgi.dll or d3d11.dll next to a game) when there is one,
// otherwise Windows' own. Like LoadLibraryW, it adds a reference.
inline HMODULE SystemDll(const wchar_t* name) {
    HMODULE m = nullptr;
    if (GetModuleHandleExW(0, name, &m)) return m;
    return LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

// Phosphor's own programs call this first. The DLLs they are linked to are loaded before that: load_config.cpp.
inline void UseSystemDllsOnly() { SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32); }

}  // namespace phosphor
