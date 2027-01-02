// Phosphor's jumps into the functions that show a picture, next to other tools in the game that do the same.
//
// A tool that properly goes in front of or behind Phosphor needs nothing more. Some overlays and frame tools work the old
// way: they put the function's own first bytes back, call it and write their jump again, on every picture, which wipes
// Phosphor's jump out. Writing it back doesn't last: with V-sync the tool is in the middle of a picture nearly all the time,
// and writes over it when it's done. So WatchHooks looks for functions no call reaches Phosphor from anymore, and hooks the
// tool's own function there, which every picture goes through; the bytes the tool looks after stay as it wants them.
//
// `original` always goes to Windows' own function, never through another tool, so calls can't go round in circles.

#include "dx_common.h"

#include <tlhelp32.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

#include "MinHook.h"

namespace phosphor::dx {
namespace {

constexpr size_t kJump = 5;    // what MinHook writes
constexpr size_t kFirst = 16;  // the longest jump other tools write is 14 bytes
constexpr ULONGLONG kTryMs = 500;   // for bytes that keep changing

struct Hooked {
    unsigned char* target;
    const char* name;
    SharedSpot spot;
    unsigned char real[kFirst];   // Windows' own first bytes
    unsigned char jump[kJump];    // Phosphor's
    void* tool;                   // the tool found there
    bool on, late;                // late: not at the first try, so WatchHooks does it
    bool front;                   // the tool's function is hooked
    unsigned lastCalls;           // WatchHooks': as of a second ago
    int passes;                   // and for how many seconds since the last one the jump has been gone
};
std::mutex gMutex;   // MinHook calls too: a thread must not be stopped in the middle of one
std::deque<Hooked>& gHooked = *new std::deque<Hooked>;   // never destroyed: a game can still present while it exits

// The game's other threads, stopped. Nothing in between may take a lock they could hold (no log, no heap).
class Stopped {
public:
    Stopped() {
        threads_.reserve(256);
        const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap == INVALID_HANDLE_VALUE) return;
        THREADENTRY32 e{};
        e.dwSize = sizeof(e);
        for (BOOL ok = Thread32First(snap, &e); ok; ok = Thread32Next(snap, &e))
            if (e.th32OwnerProcessID == GetCurrentProcessId() && e.th32ThreadID != GetCurrentThreadId())
                if (HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, e.th32ThreadID)) threads_.push_back(t);
        CloseHandle(snap);
        for (HANDLE& t : threads_)
            if (SuspendThread(t) == (DWORD)-1) {   // it just ended
                CloseHandle(t);
                t = nullptr;
            }
    }
    ~Stopped() {
        for (HANDLE t : threads_)
            if (t) ResumeThread(t);
        for (HANDLE t : threads_)
            if (t) CloseHandle(t);
    }
    // Whether one of them is in the middle of the bytes to be written.
    bool In(const unsigned char* target) const {
        for (HANDLE t : threads_) {
            CONTEXT c{};
            c.ContextFlags = CONTEXT_CONTROL;
            if (!t || !GetThreadContext(t, &c)) continue;
#ifdef _WIN64
            const uintptr_t at = c.Rip;
#else
            const uintptr_t at = c.Eip;
#endif
            if (at > (uintptr_t)target && at < (uintptr_t)target + kFirst) return true;
        }
        return false;
    }
    Stopped(const Stopped&) = delete;
    Stopped& operator=(const Stopped&) = delete;

private:
    std::vector<HANDLE> threads_;
};

// The page stays writable: a tool on another thread may be about to write there. WriteProcessMemory, because it fails where
// a plain write would crash the game, if the tool takes the right to write away in between.
bool Write(unsigned char* to, const unsigned char* bytes, size_t n) {
    DWORD old = 0;
    const bool ok = VirtualProtect(to, n, PAGE_EXECUTE_READWRITE, &old) && WriteProcessMemory(GetCurrentProcess(), to, bytes, n, nullptr);
    FlushInstructionCache(GetCurrentProcess(), to, n);
    return ok;
}

// Where the jump `at`, first bytes of the function at `target`, goes; null when there is none.
void* JumpTarget(const unsigned char* at, const unsigned char* target) {
    if (at[0] == 0xEB) at = target += 2 + (signed char)at[1];   // to the longer jump right above the function
    int32_t by;
    std::memcpy(&by, at + (at[0] == 0xE9 ? 1 : 2), sizeof(by));
    void* to = nullptr;
    if (at[0] == 0xE9) {
        to = (void*)(target + 5 + by);
    } else if (at[0] == 0xFF && at[1] == 0x25) {   // through a pointer: next to the jump, in 32-bit games anywhere
        const void* from = sizeof(void*) == 8 ? (const void*)(target + 6 + by) : (const void*)(uintptr_t)(uint32_t)by;
        if (!ReadProcessMemory(GetCurrentProcess(), from, &to, sizeof(to), nullptr)) return nullptr;
    } else if (at[0] == 0x48 && at[1] == 0xB8 && at[10] == 0xFF && at[11] == 0xE0) {   // mov rax, address; jmp rax
        std::memcpy(&to, at + 2, sizeof(to));
    }
    constexpr DWORD kRuns = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    MEMORY_BASIC_INFORMATION info{};
    return to && VirtualQuery(to, &info, sizeof(info)) && info.State == MEM_COMMIT && (info.Protect & kRuns) ? to : nullptr;
}

// The DLL a piece of code is in, kept loaded from now on; null when it is in none.
HMODULE Keep(void* code) {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCWSTR)code, &m);
    return m;
}

// Where a tool's jump ends up: its own function, or the first few steps on the way there. Its DLL stays loaded from now on.
void* ToolCode(void* code) {
    for (int i = 0; i < 4; ++i) {
        void* to = JumpTarget((const unsigned char*)code, (const unsigned char*)code);
        if (!to) break;
        code = to;
    }
    Keep(code);
    return code;
}

// Windows' own first bytes of a function, from the DLL's file: another tool may have written over them.
bool RealBytes(const unsigned char* target, HMODULE module, unsigned char (&real)[kFirst]) {
    wchar_t path[MAX_PATH];
    const DWORD n = module ? GetModuleFileNameW(module, path, MAX_PATH) : 0;
    if (!n || n >= MAX_PATH) return false;
    const auto* base = (const unsigned char*)module;
    const auto* nt = (const IMAGE_NT_HEADERS*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    const size_t at = target - base;
    DWORD offset = 0;   // in the file
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
        if (at >= section->VirtualAddress && at - section->VirtualAddress < section->SizeOfRawData)
            offset = (DWORD)(at - section->VirtualAddress + section->PointerToRawData);
    unsigned char bytes[kFirst * 2 + sizeof(DWORD)];
    IMAGE_NT_HEADERS onDisk{};
    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const auto read = [&](DWORD from, void* to, DWORD size) {
        DWORD got = 0;
        return SetFilePointer(file, (LONG)from, nullptr, FILE_BEGIN) == from && ReadFile(file, to, size, &got, nullptr) && got == size;
    };
    bool ok = offset && read(offset, bytes, sizeof(bytes)) && read((DWORD)((const IMAGE_DOS_HEADER*)base)->e_lfanew, &onDisk, sizeof(onDisk));
    CloseHandle(file);
    // Addresses in 32-bit code are written for one place in memory: moved to where the DLL is.
    const DWORD by = (DWORD)((uintptr_t)module - (uintptr_t)onDisk.OptionalHeader.ImageBase);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    for (DWORD i = 0; ok && by && i + sizeof(IMAGE_BASE_RELOCATION) <= dir.Size;) {
        const auto* page = (const IMAGE_BASE_RELOCATION*)(base + dir.VirtualAddress + i);
        if (page->SizeOfBlock < sizeof(*page)) break;
        const auto* entries = (const WORD*)(page + 1);
        for (size_t k = 0; k < (page->SizeOfBlock - sizeof(*page)) / sizeof(WORD); ++k) {
            const size_t place = page->VirtualAddress + (entries[k] & 0xFFF);
            if (entries[k] >> 12 != IMAGE_REL_BASED_HIGHLOW || place < at || place > at + kFirst * 2) continue;
            DWORD address;
            std::memcpy(&address, bytes + (place - at), sizeof(address));
            address += by;
            std::memcpy(bytes + (place - at), &address, sizeof(address));
        }
        i += page->SizeOfBlock;
    }
    ok = ok && std::memcmp(bytes + kFirst, target + kFirst, kFirst) == 0;   // the same function past any jump
    if (ok) std::memcpy(real, bytes, kFirst);
    return ok;
}

// What is at the function now, and which tool's jump that is, if any. False when it is neither that nor the function's own bytes.
// Tools that take their jump away for each picture can write at any moment: go by this copy, and check that it still holds
// once the threads are stopped.
bool Look(Hooked& h, unsigned char (&now)[kFirst]) {
    std::memcpy(now, h.target, kFirst);
    if (std::memcmp(now, h.real, kFirst) == 0) return true;
    void* to = JumpTarget(now, h.target);
    if (!to) return false;
    ToolCode(to);
    h.tool = to;
    return true;
}

// Phosphor's jump, with the function's own bytes behind it: `original` goes on there, where a longer jump may have been.
bool PutIn(Hooked& h, void* tool) {
    __atomic_store_n(h.spot.tool, tool, __ATOMIC_RELEASE);
    unsigned char first[kFirst];
    std::memcpy(first, h.real, kFirst);
    std::memcpy(first, h.jump, kJump);
    return Write(h.target, first, kFirst);
}

// One try. False while a tool is writing there, or when the bytes can't be written.
bool SwitchOn(Hooked& h) {
    unsigned char now[kFirst];
    if (!Look(h, now)) return false;
    Stopped threads;
    if (threads.In(h.target) || std::memcmp(h.target, now, kFirst) != 0) return false;
    return h.on = PutIn(h, h.tool);
}

// The jump MinHook writes: straight to the detour, or in 64-bit games by way of a jump behind its copy of the function's start.
void FindJump(Hooked& h) {
    const unsigned char* to = (const unsigned char*)h.spot.detour;
    if (sizeof(void*) == 8) {
        unsigned char relay[14] = {0xFF, 0x25};
        std::memcpy(relay + 6, &h.spot.detour, sizeof(h.spot.detour) < 8 ? sizeof(h.spot.detour) : 8);
        const auto* copy = (const unsigned char*)*h.spot.original;
        for (int i = 0; i < 64 - (int)sizeof(relay); ++i)
            if (std::memcmp(copy + i, relay, sizeof(relay)) == 0) to = copy + i;
    }
    const int32_t by = (int32_t)(to - (h.target + kJump));
    h.jump[0] = 0xE9;
    std::memcpy(h.jump + 1, &by, sizeof(by));
}

}  // namespace

bool Hook(void* target, void* detour, void** original, const char* name) {
    std::lock_guard<std::mutex> lock(gMutex);
    const MH_STATUS st = MH_CreateHook(target, detour, original);
    if (st == MH_ERROR_ALREADY_CREATED) return true;
    if (st != MH_OK) {
        Log("Could not hook %s (MinHook %d).", name, (int)st);
        return false;
    }
    MH_QueueEnableHook(target);
    return true;
}

bool HookShared(void* target, const SharedSpot& spot, const char* name) {
    std::unique_lock<std::mutex> lock(gMutex);
    Hooked h{};
    h.target = (unsigned char*)target;
    h.name = name;
    h.spot = spot;
    MH_STATUS st = MH_UNKNOWN;
    // Not with a short jump first: that is too short for Phosphor's, and MinHook writes above the function then.
    if (h.target[0] != 0xEB) {
        const bool file = RealBytes(h.target, Keep(target), h.real);
        const ULONGLONG start = GetTickCount64();
        for (bool again = false; st == MH_UNKNOWN && GetTickCount64() - start < kTryMs; again = true) {
            if (again) Sleep(1);
            unsigned char now[kFirst];
            std::memcpy(now, target, kFirst);
            if (!file && JumpTarget(now, h.target)) continue;   // until the tool puts the function's own bytes back
            if (!file) std::memcpy(h.real, now, kFirst);
            if (!Look(h, now)) continue;
            Stopped threads;
            if (threads.In(h.target) || std::memcmp(h.target, now, kFirst) != 0) continue;
            if (!Write(h.target, h.real, kFirst)) break;
            st = MH_CreateHook(target, spot.detour, spot.original);
            Write(h.target, now, kFirst);
        }
    }
    if (st == MH_UNKNOWN) {   // as MinHook does it then, and without WatchHooks
        lock.unlock();
        return Hook(target, spot.detour, spot.original, name);
    }
    if (st == MH_ERROR_ALREADY_CREATED) return true;
    if (st != MH_OK) {
        Log("Could not hook %s (MinHook %d).", name, (int)st);
        return false;
    }
    FindJump(h);
    gHooked.push_back(h);
    return true;
}

bool EnableHooks() {
    std::lock_guard<std::mutex> lock(gMutex);
    const MH_STATUS st = MH_ApplyQueued();
    if (st != MH_OK) {
        Log("Could not switch the hooks on (MinHook %d).", (int)st);
        return false;
    }
    // The shared ones go in here, not through MinHook: jump and the function's own bytes behind it in one go.
    for (Hooked& h : gHooked) {
        if (h.on || h.late) continue;
        for (const ULONGLONG start = GetTickCount64(); !SwitchOn(h) && GetTickCount64() - start < kTryMs;) Sleep(1);
        h.late = !h.on;
        if (h.late) Log("Another tool in the game keeps writing over %s. Phosphor goes on trying.", h.name);
    }
    return true;
}

void WatchHooks() {
    std::lock_guard<std::mutex> lock(gMutex);
    for (Hooked& h : gHooked) {
        if (!h.on && !(h.late && SwitchOn(h))) continue;
        const unsigned calls = h.spot.calls->load(std::memory_order_relaxed);
        const bool quiet = calls == h.lastCalls;
        h.lastCalls = calls;
        if (!quiet) h.passes = 0;
        unsigned char now[kFirst];
        std::memcpy(now, h.target, kFirst);
        if (std::memcmp(now, h.jump, kJump) == 0) continue;
        void* to = nullptr;
        if (quiet) {
            if (++h.passes > 10 && h.passes % 10) continue;
            // Either the tool wiped Phosphor's jump out, or it properly went in front and the game shows nothing right now.
            // Only in the first case do the function's own bytes and the tool's jump take turns, once per picture. One of
            // them may be there for only microseconds: look all the time, over several pictures.
            bool real = false;
            for (const ULONGLONG start = GetTickCount64(); GetTickCount64() - start < 100 && !(to && (real || !h.spot.picture));) {
                std::memcpy(now, h.target, kFirst);
                if (std::memcmp(now, h.real, kFirst) == 0) {
                    real = true;
                } else if (!to) {
                    to = JumpTarget(now, h.target);
                    if (std::memcmp(now, h.target, kFirst) != 0) to = nullptr;   // it was just being written
                }
            }
            if (!to) {   // the tool has gone, or is in the middle of a long call and writes over this again
                Stopped threads;
                if (!threads.In(h.target) && std::memcmp(h.target, h.real, kFirst) == 0) PutIn(h, nullptr);
                continue;
            }
            if (h.spot.picture && !real && to != h.tool) continue;
        } else if (h.tool) {   // the one Phosphor calls itself came back in front: once per picture is enough
            to = JumpTarget(now, h.target);
            if (to != h.tool) continue;
        }
        if (!to || h.front) continue;
        void* code = ToolCode(to);
        if (code == h.spot.detour || MH_CreateHook(code, h.spot.front, h.spot.next) != MH_OK) continue;
        h.front = MH_EnableHook(code) == MH_OK;
        if (h.front) Log("Another tool in the game took over %s. Phosphor goes in front of it.", h.name);
    }
}

std::string ChangedHooks() {
    std::string out;
    std::lock_guard<std::mutex> lock(gMutex);
    for (const Hooked& h : gHooked)
        if (h.on && std::memcmp(h.jump, h.target, kJump) != 0) out += (out.empty() ? "" : ", ") + std::string(h.name);
    return out;
}

}  // namespace phosphor::dx
