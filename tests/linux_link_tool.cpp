// Test tool for tests/linux_test.sh: the settings window's side of src/linux/link.h.
//   list                      one line per game: <exe> running|ended lines=<n> filter=<0|1> presets=<prev>/<next> [anti-cheat]
//   set <exe> <lines> <0|1>   sends a game new settings
#include <cstdio>
#include <cstdlib>
#include <string>

#include "../src/linux/link.h"

int main(int argc, char** argv) {
    using namespace phosphor;
    if (argc == 5 && std::string(argv[1]) == "set") {
        ControlBlock* c = linux_link::MakeControl();
        if (!c) return 1;
        Settings s;
        s.sourceLines = std::atoi(argv[3]);
        s.enabledAtStart = argv[4][0] == '1';
        WriteControl(c, argv[2], s, LoadHotkeys(), true);
        return 0;
    }
    for (const auto& g : linux_link::Games()) {
        const auto& b = g.block;
        std::printf("%s %s lines=%u filter=%u presets=%u/%u %s\n", b.exe, g.running ? "running" : "ended", b.status.sourceLines,
                    b.status.filterOn, b.presetPrev, b.presetNext, b.antiCheat);
    }
}
