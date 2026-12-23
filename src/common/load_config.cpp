// Tells Windows to take the DLLs a program is linked to from the system folder (what MSVC's /DEPENDENTLOADFLAG:0x800
// does). MinGW's linker has no such option, so the block gets a section of its own and tools/set_load_config.py enters
// it in the program's header after linking. 64-bit only: phosphor_load32.exe links to nothing outside KnownDLLs.
#include <windows.h>

#include <cstddef>

static_assert(sizeof(void*) == 8, "64-bit layout");
struct LoadConfig {
    DWORD size;
    BYTE unused1[74];
    WORD dependentLoadFlags;
    BYTE unused2[32];   // to the end of the fields every Windows version knows
};
static_assert(offsetof(LoadConfig, dependentLoadFlags) == 0x4E && sizeof(LoadConfig) == 0x70, "IMAGE_LOAD_CONFIG_DIRECTORY64");

extern "C" __attribute__((section(".loadcfg"), used)) const LoadConfig phosphor_load_config = {
    sizeof(LoadConfig), {}, LOAD_LIBRARY_SEARCH_SYSTEM32, {}};
