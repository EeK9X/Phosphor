// Test tool for tests/linux_test.sh: the settings window's side of src/linux/link.h.
//   list                      one line per game: <exe> running|ended lines=<n> filter=<0|1> presets=<prev>/<next> settings=<n> [anti-cheat]
//   find <exe>                asks that game how many lines it draws, as "Find" does, and prints: lines=<n> finer=<n> bars=<0|1>
//   set <exe> <lines> <0|1>   sends a game new settings
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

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
    if (argc == 3 && std::string(argv[1]) == "find") {
        ControlBlock* c = linux_link::MakeControl();
        uint32_t asked = 0;
        for (int i = 0; c && i < 120; ++i, usleep(250000))
            for (const auto& g : linux_link::Games()) {
                const StatusBlock& s = g.block.status;
                if (!g.running || std::string(g.block.exe) != argv[2] || !s.pid) continue;
                if (!asked) AskLines(c, s.pid, asked = s.pid);
                if (s.findId != asked) continue;
                std::printf("lines=%u width=%u finer=%u bars=%u\n", s.findLines, s.findWidth, s.findFiner, s.findBars);
                return 0;
            }
        return 1;
    }
    for (const auto& g : linux_link::Games()) {
        const auto& b = g.block;
        std::printf("%s %s lines=%u filter=%u presets=%u/%u settings=%u steps=%d %s\n", b.exe, g.running ? "running" : "ended", b.status.sourceLines,
                    b.status.filterOn, b.presetPrev, b.presetNext, b.openSettings, b.lineSteps, b.antiCheat);
    }
}
