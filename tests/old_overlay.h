#pragma once
// For the stand-in games, --old-overlay: an overlay or frame tool in the game that watches a function the old way. It writes
// a jump over the function's first bytes; on each call it puts the original bytes back, calls the function and writes its jump
// again. A jump written over its own in between (Phosphor's) is gone after one call.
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
        R r = ((Fn)target)(args...);
        Write(jump);
        return r;
    }
    static void Install(void* function) {
        target = (unsigned char*)function;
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
