#pragma once
// Loading Phosphor's Direct3D and OpenGL module (phosphor_dx.dll) into a running game on the user's list.
// Vulkan games load the filter through the Vulkan loader instead; Direct3D has no such mechanism, so the app
// starts the module inside the game itself, the way overlays and frame limiters do. It only ever does this for
// games the user switched Phosphor on for, and never for games with anti-cheat.

#include <windows.h>

#include <string>

namespace phosphor {

constexpr UINT kMsgDxLoaded = WM_APP + 0x52;   // wParam = pid, lParam = 0 on success or a Win32 error code

// Loads dllPath into process pid with LoadLibraryW on a remote thread. The caller must have the game's bitness.
// Returns 0 or a Win32 error code. Also used by the 32-bit helper (phosphor_load32.exe).
DWORD LoadModuleInto(DWORD pid, const std::wstring& dllPath);

// Starts loading dllPath into process pid on a short-lived worker thread and posts kMsgDxLoaded to notify when done.
// helper: empty for 64-bit games; for 32-bit games, the path of phosphor_load32.exe, which does the loading.
// Returns false if the worker could not be started.
bool LoadDxModuleAsync(DWORD pid, const std::wstring& dllPath, const std::wstring& helper, HWND notify);

// Plain-language reason for a load failure.
std::wstring DxLoadError(DWORD code);

}  // namespace phosphor
