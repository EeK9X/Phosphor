#pragma once
// For the stand-in games, --old-overlay: an overlay or frame tool in the game that watches a function the old way. It writes
// a jump over the function's first bytes; on each call it puts the original bytes back, calls the function and writes its jump
// again. A jump written over its own in between (Phosphor's) is gone after one call.
//   --old-overlay plain    just that
//   --old-overlay hold     as with V-sync: is in the middle of a present when Phosphor's jump goes in, and nearly always after
//   --old-overlay again    when it finds other bytes than its jump, takes those for the function's own and writes its jump
//                          over them, every 30 calls
//   --old-overlay closes   as hold, and is switched off after 7 seconds: the function's own bytes go back
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>

template <typename F>
struct OldOverlay;

template <typename R, typename... A>
struct OldOverlay<R(WINAPI*)(A...)> {
    using Fn = R(WINAPI*)(A...);
    static constexpr size_t kSize = sizeof(void*) == 8 ? 14 : 5;
    static inline unsigned char* target = nullptr;
    static inline unsigned char clean[kSize], jump[kSize];
    static inline std::atomic<long> calls{0};
    static inline ULONGLONG start = 0;
    static inline bool hold = false, vsync = false, again = false, closes = false;

    static void Write(const unsigned char* bytes) {
        DWORD old = 0;
        VirtualProtect(target, kSize, PAGE_EXECUTE_READWRITE, &old);
        std::memcpy(target, bytes, kSize);
        VirtualProtect(target, kSize, old, &old);
        FlushInstructionCache(GetCurrentProcess(), target, kSize);
    }
    static R WINAPI Watch(A... args) {
        ++calls;
        Write(clean);
        const bool here = hold && (GetModuleHandleW(L"phosphor_dx.dll") || GetModuleHandleW(L"phosphor_dx32.dll"));
        for (int i = 0; here && hold && i < 15000; ++i) {
            if (std::memcmp(target, clean, 5) != 0) hold = false;
            else Sleep(1);
        }
        R r = ((Fn)target)(args...);
        if (vsync) Sleep(16);
        if (!closes || GetTickCount64() - start < 7000) Write(jump);
        return r;
    }
    // Once per picture, outside the present.
    static void Tick() {
        if (!again || calls % 30 || std::memcmp(target, jump, kSize) == 0) return;
        std::memcpy(clean, target, kSize);
        Write(jump);
    }
    static void Install(void* function, const char* mode) {
        closes = std::strcmp(mode, "closes") == 0;
        hold = vsync = closes || std::strcmp(mode, "hold") == 0;
        again = std::strcmp(mode, "again") == 0;
        target = (unsigned char*)function;
        start = GetTickCount64();
        std::memcpy(clean, target, kSize);
        const uintptr_t to = (uintptr_t)&Watch;
        if (kSize == 14) {   // jmp [rip+0], then the address
            const unsigned char code[6] = {0xFF, 0x25, 0, 0, 0, 0};
            std::memcpy(jump, code, 6);
            std::memcpy(jump + 6, &to, 8 < sizeof(to) ? 8 : sizeof(to));
        } else {
            const int32_t by = (int32_t)(to - ((uintptr_t)target + 5));
            jump[0] = 0xE9;
            std::memcpy(jump + 1, &by, 4);
        }
        Write(jump);
    }
};
