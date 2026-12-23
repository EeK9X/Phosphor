#pragma once

#include <windows.h>

namespace phosphor {

// Phosphor's own programs call this first: from then on they load DLLs from the Windows system folder only, never from
// the folder they sit in. The DLLs they are linked to are loaded before that, see load_config.cpp.
// Not for the modules inside games: a game's own dxgi.dll or d3d11.dll (DXVK, ReShade) has to win there.
inline void UseSystemDllsOnly() { SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32); }

}  // namespace phosphor
