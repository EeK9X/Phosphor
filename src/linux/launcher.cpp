// phosphor: starts a game with the Phosphor filter. In Steam, a game's launch options are
//   "<folder>/phosphor" %command%
// Nothing is installed: the Vulkan loader finds the filter through this process's environment, so only this game and
// what it starts get it. Steam's container looks in the same places and brings the filter along.

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "../common/settings.h"
#include "../common/version.h"
#include "game_info.h"
#include "link.h"

namespace {

const char* kUsage =
    "Phosphor " PHOSPHOR_VERSION_STRING ": a CRT filter for games\n"
    "\n"
    "  phosphor <game> [its options]            start a game with the filter\n"
    "  phosphor --opengl <game> [its options]   the same for an OpenGL game (needs Mesa's Zink driver)\n"
    "\n"
    "In Steam: the game's Properties, General, Launch options:\n"
    "  \"%s/phosphor\" %%command%%\n"
    "\n"
    "In the game: Ctrl+F5 opens the settings, Ctrl+F10 turns the filter on and off, Ctrl+F11 changes the mask, Ctrl+F9 reads the settings again.\n"
    "Settings: %s\n";

}  // namespace

int main(int argc, char** argv) {
    std::string folder = phosphor::linux_game::ProcExe();
    if (folder.empty()) {
        std::perror("phosphor: /proc/self/exe");
        return 1;
    }
    folder.resize(folder.find_last_of('/'));

    if (!std::getenv("PHOSPHOR_CONFIG")) setenv("PHOSPHOR_CONFIG", (folder + "/Data/phosphor.ini").c_str(), 1);
    const std::string settings = phosphor::SettingsPath();
    bool firstStart = false;
    if (access(settings.c_str(), F_OK) != 0) {
        mkdir(phosphor::DataDir().c_str(), 0755);
        mkdir(phosphor::ProfilesDir().c_str(), 0755);
        std::ofstream(settings) << phosphor::DefaultSettingsText();
        firstStart = true;
    }
    phosphor::linux_link::MakeControl();   // the settings window's changes reach the game through it

    int first = 1;
    const bool opengl = argc > 1 && std::strcmp(argv[1], "--opengl") == 0;
    if (opengl) ++first;
    const std::string window = folder + "/window/phosphor-window";
    if (argc == 1 && (std::getenv("DISPLAY") || std::getenv("WAYLAND_DISPLAY")) && access(window.c_str(), X_OK) == 0) {
        if (firstStart) setenv("PHOSPHOR_FIRST_START", "1", 1);   // the window sizes the mask for this screen
        execl(window.c_str(), window.c_str(), nullptr);
        std::fprintf(stderr, "phosphor: can't open the window: %s\n", std::strerror(errno));
        return 1;
    }
    if (first >= argc || std::strcmp(argv[first], "--help") == 0) {
        std::printf(kUsage, folder.c_str(), settings.c_str());
        return first >= argc && opengl ? 2 : 0;
    }

    // Proton's command line holds the game's path after Proton's own, so every argument that is a file is checked.
    std::string antiCheat;
    const char* appId = std::getenv("SteamAppId");
    for (int i = first; i < argc && antiCheat.empty(); ++i)
        if (argv[i][0] == '/' && access(argv[i], F_OK) == 0)
            antiCheat = phosphor::linux_game::AntiCheatOf(argv[i], appId ? appId : "");
    if (!antiCheat.empty()) {
        unsetenv("PHOSPHOR_ENABLE");   // set when this start is inside another one: the filter would still load
        std::fprintf(stderr, "phosphor: this game uses %s, so it starts without the filter.\n", antiCheat.c_str());
        const std::string game = phosphor::linux_game::GameArgument({argv + first, argv + argc});
        phosphor::linux_link::OpenGame(phosphor::linux_game::FileName(game), game, antiCheat, true);   // so the window can say it
    } else {
        const char* dirs = std::getenv("XDG_DATA_DIRS");
        setenv("XDG_DATA_DIRS", (folder + "/share:" + (dirs && *dirs ? dirs : "/usr/local/share:/usr/share")).c_str(), 1);
        setenv("PHOSPHOR_ENABLE", "1", 1);
        if (opengl) {
            setenv("MESA_LOADER_DRIVER_OVERRIDE", "zink", 1);
            // NVIDIA's driver has its own OpenGL: pick Mesa's for X11 (GLX) and for Wayland (EGL)
            setenv("__GLX_VENDOR_LIBRARY_NAME", "mesa", 1);
            const char* egl = "/usr/share/glvnd/egl_vendor.d/50_mesa.json";
            if (access(egl, R_OK) == 0) setenv("__EGL_VENDOR_LIBRARY_FILENAMES", egl, 1);
        }
    }
    execvp(argv[first], argv + first);
    std::fprintf(stderr, "phosphor: can't start %s: %s\n", argv[first], std::strerror(errno));
    return 127;
}
