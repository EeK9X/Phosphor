#include "status.h"

#include <cstring>

#include "../common/control.h"
#include "../common/version.h"

#ifdef _WIN32
#include <windows.h>
#include <cwchar>
#else
#include <unistd.h>
#endif

namespace phosphor {

void InitStatus(StatusBlock* s, uint32_t api) {
    s->magic = 0x534F4850;
    s->version = 7;
    s->control = kControlVersion;
    s->api = api;
#ifdef _WIN32
    s->pid = (uint32_t)GetCurrentProcessId();
#else
    s->pid = (uint32_t)getpid();
#endif
    s->gpuMs = -1.0f;
    std::strncpy(s->appVersion, PHOSPHOR_VERSION_STRING, sizeof(s->appVersion) - 1);
}

#ifdef _WIN32
static HANDLE g_statusMap;

StatusBlock* OpenStatusBlock(uint32_t api, uint32_t pid) {
    wchar_t name[64];
    std::swprintf(name, 64, L"Local\\PhosphorStatus-%lu", (unsigned long)pid);
    HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(StatusBlock), name);
    if (!h) return nullptr;
    auto* s = (StatusBlock*)MapViewOfFile(h, FILE_MAP_WRITE, 0, 0, sizeof(StatusBlock));
    if (!s) {
        CloseHandle(h);
        return nullptr;
    }
    g_statusMap = h;   // open while the block is in use: the name goes with the last handle, not with the view
    std::memset(s, 0, sizeof(*s));
    InitStatus(s, api);
    s->pid = pid;
    return s;
}

void CloseStatusBlock(StatusBlock* s) {
    if (s) UnmapViewOfFile(s);
    if (g_statusMap) CloseHandle(g_statusMap);
    g_statusMap = nullptr;
}
#endif

// Sequence lock: odd while writing. The atomic increments are full barriers, so a reader that sees the same even value
// before and after its copy has a consistent copy.
static void Bump(StatusBlock* s) {
#ifdef _WIN32
    InterlockedIncrement((volatile LONG*)&s->sequence);
#else
    __atomic_fetch_add(&s->sequence, 1u, __ATOMIC_SEQ_CST);
#endif
}

void WriteStatus(StatusBlock* s, bool enabled, float gpuMs, int sourceLines, uint64_t frames, bool filterOn, int mask,
                 uint32_t output, uint32_t hdr) {
    if (!s) return;
    Bump(s);
    s->enabled = enabled ? 1u : 0u;
    s->gpuMs = gpuMs;
    s->sourceLines = (uint32_t)sourceLines;
    s->frames = frames;
    s->filterOn = filterOn ? 1u : 0u;
    s->mask = mask;
    s->output = output;
    s->hdr = hdr;
    Bump(s);
}

void WriteSwitches(StatusBlock* s, bool filterOn, int mask) {
    if (!s) return;
    Bump(s);
    s->filterOn = filterOn ? 1u : 0u;
    s->mask = mask;
    Bump(s);
}

void WriteFound(StatusBlock* s, uint32_t id, int lines, int finer, bool bars, int width) {
    if (!s) return;
    Bump(s);
    s->findId = id;
    s->findLines = (uint32_t)lines;
    s->findFiner = (uint32_t)finer;
    s->findBars = bars ? 1u : 0u;
    s->findWidth = (uint32_t)width;
    Bump(s);
}

}  // namespace phosphor
