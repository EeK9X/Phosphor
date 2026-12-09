// phosphor_load32.exe: loads Phosphor's 32-bit module into a 32-bit game for Phosphor.exe (64-bit).
//   phosphor_load32.exe <pid> <path of phosphor_dx32.dll>
// Exit code: 0 on success, otherwise a Win32 error code. No window, no console.

#include <windows.h>
#include <shellapi.h>

#include <cwchar>

#include "inject.h"

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 3) return ERROR_INVALID_PARAMETER;
    const DWORD pid = (DWORD)std::wcstoul(argv[1], nullptr, 10);
    const DWORD result = pid ? phosphor::LoadModuleInto(pid, argv[2]) : ERROR_INVALID_PARAMETER;
    LocalFree(argv);
    return (int)result;
}
