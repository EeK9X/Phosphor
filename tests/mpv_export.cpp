// Writes Phosphor's mpv shader (Export for mpv) for tests/mpv_test.sh, made from the video factory look with a few
// settings changed:   mpv_export [bezel] [cable] [even lines]
#include <cstdio>
#include <cstdlib>

#include "../src/common/mpv_shader.h"

int main(int argc, char** argv) {
    phosphor::Settings s = phosphor::VideoFactorySettings();
    if (argc > 1) s.bezel = std::atoi(argv[1]);
    if (argc > 2) s.cable = std::atoi(argv[2]);
    if (argc > 3) s.evenLines = std::atoi(argv[3]) != 0;
    std::fputs(phosphor::MpvShader(s, "test").c_str(), stdout);
    return 0;
}
