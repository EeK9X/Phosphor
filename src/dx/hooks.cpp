// Phosphor's jumps into the functions that show a picture, next to other tools in the game that do the same.
//
// MinHook writes the jumps. A tool that properly goes in front of or behind Phosphor needs nothing more. Some overlays and
// frame tools work the old way: they put the function's own first bytes back, call it and write their jump again, on every
// picture, which wipes Phosphor's jump out. For the functions hooked with `next`:
//   - `original` always goes to Windows' own function, never through another tool, so calls can't go round in circles;
//   - the outermost call goes on to the tool that was in front (`next`), so its overlay keeps working;
//   - after each picture (KeepHooks) Phosphor's jump goes back when the tool wrote over it;
//   - once a second (WatchHooks) the same for a function no call reaches Phosphor from anymore.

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

struct Hooked {
    unsigned char* target;
    void* detour;
    const char* name;
    void** original;
    void** next;
    unsigned char real[kFirst];   // Windows' own first bytes
    unsigned char jump[kJump];    // Phosphor's
    unsigned char front[kJump];   // the jump of the tool `tool` belongs to
    void* tool;
    bool whole;                   // `real` is known, not only what was there
    bool on, logged;
    unsigned calls;               // outermost calls that came by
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
                if (HANDLE t = OpenThread(THREAD_SUSPEND_RESUME, FALSE, e.th32ThreadID)) threads_.push_back(t);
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

// Where the jump at `at` goes, or null when there is none.
void* JumpTarget(const unsigned char* at) {
    if (at[0] == 0xEB) at += 2 + (signed char)at[1];   // to the longer jump right above the function
    int32_t by;
    std::memcpy(&by, at + (at[0] == 0xE9 ? 1 : 2), sizeof(by));
    void* to = nullptr;
    if (at[0] == 0xE9) {
        to = (void*)(at + 5 + by);
    } else if (at[0] == 0xFF && at[1] == 0x25) {   // through a pointer: next to the jump, in 32-bit games anywhere
        const void* from = sizeof(void*) == 8 ? (const void*)(at + 6 + by) : (const void*)(uintptr_t)(uint32_t)by;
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

// A tool's code is called for as long as the game runs: its DLL stays, also when the jump goes there in steps.
void KeepTool(void* code) {
    for (int i = 0; i < 4 && code && !Keep(code); ++i) code = JumpTarget((const unsigned char*)code);
}

// Windows' own first bytes of a function another tool has written over, from the DLL's file.
bool RealBytes(const unsigned char* target, HMODULE module, unsigned char (&real)[kFirst]) {
    wchar_t path[MAX_PATH];
    const DWORD n = module ? GetModuleFileNameW(module, path, MAX_PATH) : 0;
    if (!n || n >= MAX_PATH) return false;
    HMODULE file = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE | LOAD_LIBRARY_AS_DATAFILE);
    if (!file) return false;
    const unsigned char* base = (const unsigned char*)((uintptr_t)file & ~(uintptr_t)0xFFFF);
    const size_t at = target - (const unsigned char*)module;
    unsigned char bytes[kFirst * 2];
    SIZE_T got = 0;
    const bool ok = ReadProcessMemory(GetCurrentProcess(), base + at, bytes, sizeof(bytes), &got) && got == sizeof(bytes) &&
                    std::memcmp(bytes + kFirst, target + kFirst, kFirst) == 0;   // the same function past any jump
    FreeLibrary(file);
    if (ok) std::memcpy(real, bytes, kFirst);
    return ok;
}

void PutBack(Hooked& h, void* tool) {
    __atomic_store_n(h.next, tool, __ATOMIC_RELEASE);
    // With the function's own bytes behind it: `original` goes on there, where a longer jump may have been.
    unsigned char first[kFirst];
    std::memcpy(first, h.real, kFirst);
    std::memcpy(first, h.jump, kJump);
    Write(h.target, first, h.whole ? kFirst : kJump);
}

void LogOnce(Hooked& h) {
    if (!h.logged) Log("Another tool in the game wrote over Phosphor's part of %s. Phosphor puts it back.", h.name);
    h.logged = true;
}

// The jump MinHook writes: straight to the detour, or in 64-bit games by way of a jump behind its copy of the function's start.
void FindJump(Hooked& h) {
    const unsigned char* to = (const unsigned char*)h.detour;
    if (sizeof(void*) == 8) {
        unsigned char relay[14] = {0xFF, 0x25};
        std::memcpy(relay + 6, &h.detour, sizeof(h.detour) < 8 ? sizeof(h.detour) : 8);
        const auto* copy = (const unsigned char*)*h.original;
        for (int i = 0; i < 64 - (int)sizeof(relay); ++i)
            if (std::memcmp(copy + i, relay, sizeof(relay)) == 0) to = copy + i;
    }
    const int32_t by = (int32_t)(to - (h.target + kJump));
    h.jump[0] = 0xE9;
    std::memcpy(h.jump + 1, &by, sizeof(by));
    // Functions too short for it get a short jump to one right above them.
    if (h.target[0] == 0xEB && h.target[1] == 0xF9) std::memcpy(h.jump, h.target, kJump);
}

}  // namespace

bool Hook(void* target, void* detour, void** original, const char* name, void** next) {
    std::lock_guard<std::mutex> lock(gMutex);
    Hooked h{};
    MH_STATUS st;
    if (next) {
        h.target = (unsigned char*)target;
        h.detour = detour;
        h.name = name;
        h.original = original;
        h.next = next;
        const HMODULE module = Keep(target);   // its bytes are read for as long as the game runs
        unsigned char now[kFirst];
        std::memcpy(now, target, kFirst);
        std::memcpy(h.real, now, kFirst);
        h.tool = JumpTarget(h.target);
        h.whole = !h.tool || RealBytes(h.target, module, h.real);
        if (h.tool && h.whole && std::memcmp(h.real, now, kFirst) != 0) {
            KeepTool(h.tool);
            std::memcpy(h.front, now, kJump);
            Stopped threads;
            std::memcpy(now, target, kFirst);
            Write(h.target, h.real, kFirst);
            st = MH_CreateHook(target, detour, original);
            Write(h.target, now, kFirst);
        } else {
            h.tool = nullptr;   // as MinHook does it: `original` goes through the other tool, if there is one
            st = MH_CreateHook(target, detour, original);
            std::memcpy(h.front, now, kJump);
        }
    } else {
        st = MH_CreateHook(target, detour, original);
    }
    if (st == MH_ERROR_ALREADY_CREATED) return true;
    if (st != MH_OK) {
        Log("Could not hook %s (MinHook %d).", name, (int)st);
        return false;
    }
    if (next) {
        *next = h.tool;
        gHooked.push_back(h);
    }
    return true;
}

bool EnableHooks() {
    std::lock_guard<std::mutex> lock(gMutex);
    const MH_STATUS st = MH_EnableHook(MH_ALL_HOOKS);
    if (st != MH_OK) {
        Log("Could not switch the hooks on (MinHook %d).", (int)st);
        return false;
    }
    for (Hooked& h : gHooked) {
        if (h.on) continue;
        FindJump(h);
        h.on = true;
        if (!h.tool) continue;
        Stopped threads;
        if (std::memcmp(h.target, h.jump, kJump) == 0) PutBack(h, h.tool);   // and what is left of the tool's longer jump goes
    }
    return true;
}

void KeepHooks(void** next) {
    std::lock_guard<std::mutex> lock(gMutex);
    for (Hooked& h : gHooked) {
        if (h.next == next) ++h.calls;
        if (!h.on || std::memcmp(h.target, h.jump, kJump) == 0) continue;
        if (std::memcmp(h.target, h.front, kJump) == 0) PutBack(h, h.tool);
        else if (std::memcmp(h.target, h.real, kJump) == 0) PutBack(h, nullptr);   // the tool has gone
        else continue;   // a tool that went in front of Phosphor
        LogOnce(h);
    }
}

void WatchHooks() {
    std::unique_lock<std::mutex> lock(gMutex);
    std::vector<Hooked*> lost;
    for (Hooked& h : gHooked) {
        const bool quiet = h.calls == h.lastCalls;
        h.lastCalls = h.calls;
        if (!quiet) h.passes = 0;
        if (!h.on || !quiet || std::memcmp(h.target, h.jump, kJump) == 0) continue;
        if (++h.passes <= 10 || h.passes % 10 == 0) lost.push_back(&h);
    }
    if (lost.empty()) return;
    // A tool that was in the middle of a present when Phosphor's jump went in, which is most of the time with V-sync, wrote
    // its own over it right after. Then the function's own bytes and the tool's jump take turns, once per picture. When
    // they don't, a tool went in front of Phosphor and calls it, and the game just shows nothing: that one is left alone.
    constexpr int kLooks = 200;
    std::vector<int> real(lost.size());   // how many looks found the function's own bytes
    for (int i = 0; i < kLooks; ++i) {
        for (size_t k = 0; k < lost.size(); ++k) {
            Hooked& h = *lost[k];
            if (h.calls != h.lastCalls || std::memcmp(h.target, h.jump, kJump) == 0) continue;
            if (std::memcmp(h.target, h.real, kJump) == 0) {
                if (++real[k] < kLooks) continue;
                Stopped threads;
                PutBack(h, nullptr);   // the tool has gone
            } else if (void* to = JumpTarget(h.target)) {
                const bool same = std::memcmp(h.target, h.front, kJump) == 0;
                if (!same && !real[k]) continue;
                KeepTool(to);
                Stopped threads;
                if (JumpTarget(h.target) != to) continue;   // it was just being written
                if (!same) {
                    std::memcpy(h.front, h.target, kJump);
                    h.tool = to;
                }
                PutBack(h, h.tool);
            } else {
                continue;
            }
            LogOnce(h);
        }
        lock.unlock();
        Sleep(1);
        lock.lock();
    }
}

}  // namespace phosphor::dx
