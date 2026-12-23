#include "link.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace phosphor::linux_link {
namespace {

std::string Folder() { return DataDir() + "/Running"; }
std::string ControlPath() { return Folder() + "/control-" + std::to_string(kControlVersion); }

template <size_t N>
void Copy(char (&to)[N], const std::string& from) {
    std::strncpy(to, from.c_str(), N - 1);
    to[N - 1] = '\0';
}

// Opens a file of at least `size` bytes whose space is reserved. -1 when that fails.
int OpenReserved(const std::string& path, size_t size, int flags) {
    mkdir(DataDir().c_str(), 0755);
    mkdir(Folder().c_str(), 0755);
    const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | flags, 0644);
    if (fd >= 0 && posix_fallocate(fd, 0, (off_t)size) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

void* Map(int fd, size_t size, int access) {
    void* p = mmap(nullptr, size, access, MAP_SHARED, fd, 0);
    return p == MAP_FAILED ? nullptr : p;
}

// Whether a running game holds the file. Taking the lock and closing the file gives it back at once.
bool Locked(int fd) { return flock(fd, LOCK_EX | LOCK_NB) != 0; }

}  // namespace

GameBlock* OpenGame(const std::string& exe, const std::string& path, const std::string& antiCheat, bool keepOverExec) {
    // Made under another name first, so the window never sees it without its lock.
    const std::string name = std::to_string(getpid()) + "-" + exe.substr(0, 200);
    const std::string draft = Folder() + "/." + name, file = Folder() + "/" + name;
    const int fd = OpenReserved(draft, sizeof(GameBlock), O_TRUNC | (keepOverExec ? 0 : O_CLOEXEC));
    if (fd < 0) {
        unlink(draft.c_str());
        return nullptr;
    }
    auto* b = flock(fd, LOCK_EX | LOCK_NB) == 0 ? (GameBlock*)Map(fd, sizeof(GameBlock), PROT_READ | PROT_WRITE) : nullptr;
    if (b) {
        b->linkVersion = kLinkVersion;
        Copy(b->exe, exe);
        Copy(b->path, path);
        const char* app = std::getenv("SteamAppId");
        Copy(b->steamApp, app ? app : "");
        Copy(b->antiCheat, antiCheat);
        if (rename(draft.c_str(), file.c_str()) == 0) return b;   // the file stays open, and locked, until the game ends
        munmap(b, sizeof(GameBlock));
    }
    unlink(draft.c_str());
    close(fd);
    return nullptr;
}

const ControlBlock* OpenControl() {
    const int fd = open(ControlPath().c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return nullptr;
    struct stat st;
    void* p = fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(ControlBlock) ? Map(fd, sizeof(ControlBlock), PROT_READ) : nullptr;
    close(fd);
    return (const ControlBlock*)p;
}

ControlBlock* MakeControl() {
    const int fd = OpenReserved(ControlPath(), sizeof(ControlBlock), O_CLOEXEC);
    if (fd < 0) return nullptr;
    auto* c = (ControlBlock*)Map(fd, sizeof(ControlBlock), PROT_READ | PROT_WRITE);
    close(fd);
    if (!c) return nullptr;
    // The file name has the version, so a file from another one never gets here.
    c->version = kControlVersion;
    __atomic_store_n(&c->magic, kControlMagic, __ATOMIC_RELEASE);
    return c;
}

std::vector<Game> Games() {
    std::vector<Game> out;
    DIR* dir = opendir(Folder().c_str());
    if (!dir) return out;
    while (const dirent* e = readdir(dir)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;   // a process number comes first
        Game g;
        g.file = Folder() + "/" + e->d_name;
        const int fd = open(g.file.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) continue;
        g.running = Locked(fd);
        bool whole = false;
        for (int attempt = 0; attempt < 8 && !whole; ++attempt) {   // the game writes its status every frame
            uint32_t after = 0;
            whole = pread(fd, &g.block, sizeof(g.block), 0) == (ssize_t)sizeof(g.block) &&
                    pread(fd, &after, sizeof(after), offsetof(GameBlock, status.sequence)) == (ssize_t)sizeof(after) &&
                    after == g.block.status.sequence && !(after & 1u);
        }
        close(fd);
        if (!whole || g.block.linkVersion != kLinkVersion) continue;
        g.block.exe[sizeof(g.block.exe) - 1] = g.block.path[sizeof(g.block.path) - 1] = '\0';
        g.block.steamApp[sizeof(g.block.steamApp) - 1] = g.block.antiCheat[sizeof(g.block.antiCheat) - 1] = '\0';
        out.push_back(std::move(g));
    }
    closedir(dir);
    return out;
}

void Forget(const Game& g) {
    const int fd = open(g.file.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return;
    if (!Locked(fd)) unlink(g.file.c_str());
    close(fd);
}

}  // namespace phosphor::linux_link
