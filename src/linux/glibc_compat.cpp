// Keeps the Linux files working on systems older than the one that builds them (glibc 2.35, Ubuntu 22.04). The build
// machine's glibc 2.39 headers and C++ library ask for these newer names; build.sh fails if any other one slips in.

#include <cstdint>
#include <sys/random.h>

extern "C" {

long OldStrtol(const char*, char**, int) __asm__("strtol");
long long OldStrtoll(const char*, char**, int) __asm__("strtoll");
unsigned long OldStrtoul(const char*, char**, int) __asm__("strtoul");

long __isoc23_strtol(const char* s, char** end, int base) { return OldStrtol(s, end, base); }
long long __isoc23_strtoll(const char* s, char** end, int base) { return OldStrtoll(s, end, base); }
unsigned long __isoc23_strtoul(const char* s, char** end, int base) { return OldStrtoul(s, end, base); }

uint32_t arc4random() {   // only referenced by std::random_device, which Phosphor doesn't use
    uint32_t v = 0;
    while (getrandom(&v, sizeof(v), 0) != (ssize_t)sizeof(v)) {}
    return v;
}

}
