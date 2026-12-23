#include "status.h"

#include <cstring>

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
    s->version = 4;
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
StatusBlock* OpenStatusBlock(uint32_t api, uint32_t pid) {
    wchar_t name[64];
    std::swprintf(name, 64, L"Local\\PhosphorStatus-%lu", (unsigned long)pid);
    HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(StatusBlock), name);
    if (!h) return nullptr;
    // The view stays open for the life of the process, so the block stays visible.
    auto* s = (StatusBlock*)MapViewOfFile(h, FILE_MAP_WRITE, 0, 0, sizeof(StatusBlock));
    CloseHandle(h);
    if (!s) return nullptr;
    std::memset(s, 0, sizeof(*s));
    InitStatus(s, api);
    s->pid = pid;
    return s;
}
#endif

void WriteStatus(StatusBlock* s, bool enabled, float gpuMs, int sourceLines, uint64_t frames, bool filterOn, int mask,
                 uint32_t output, uint32_t hdr) {
    if (!s) return;
    // Sequence lock: odd while writing. The atomic increments are full barriers, so a reader that sees
    // the same even value before and after its copy has a consistent copy.
#ifdef _WIN32
    InterlockedIncrement((volatile LONG*)&s->sequence);
#else
    __atomic_fetch_add(&s->sequence, 1u, __ATOMIC_SEQ_CST);
#endif
    s->enabled = enabled ? 1u : 0u;
    s->gpuMs = gpuMs;
    s->sourceLines = (uint32_t)sourceLines;
    s->frames = frames;
    s->filterOn = filterOn ? 1u : 0u;
    s->mask = mask;
    s->output = output;
    s->hdr = hdr;
#ifdef _WIN32
    InterlockedIncrement((volatile LONG*)&s->sequence);
#else
    __atomic_fetch_add(&s->sequence, 1u, __ATOMIC_SEQ_CST);
#endif
}

}  // namespace phosphor
