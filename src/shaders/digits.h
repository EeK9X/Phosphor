// The digits 0 to 9, 5 x 7 cells each: the number shown in the game while a shortcut changes the resolution (0.56).
// Read by crt.frag and by C++ (NumberCell, for Direct3D 9). TOP: rows 1 to 4, 5 bits each, the first row and the left
// cell highest. BOTTOM: rows 5 to 7.
#define PHOSPHOR_DIGITS_TOP 0x74631, 0x23084, 0x74422, 0xF8882, 0x11952, 0xFC3C1, 0x3221E, 0xF8444, 0x7462E, 0x7462F
#define PHOSPHOR_DIGITS_BOTTOM 0x462E, 0x108E, 0x111F, 0x062E, 0x7C42, 0x062E, 0x462E, 0x2108, 0x462E, 0x044C

#ifdef __cplusplus
#include <cstdint>
namespace phosphor {
// The number crt.frag's numberCell draws, for Direct3D 9 and the tests: in cells of NumberScale pixels, with a black box.
constexpr int kNumberLeft = 8, kNumberW = 21, kNumberH = 11;   // where the box starts (down as well), and its size
inline int NumberScale(uint32_t screenHeight) { return screenHeight < 480 ? 1 : (int)(screenHeight / 240); }
// The cell x, y from the screen's top left: 1 white, 0 black, -1 the picture.
inline int NumberCell(int number, int x, int y) {
    static const int top[] = {PHOSPHOR_DIGITS_TOP}, bottom[] = {PHOSPHOR_DIGITS_BOTTOM};
    x -= kNumberLeft + 2, y -= kNumberLeft + 2;
    if (x < -2 || x > 18 || y < -2 || y > 8) return -1;
    if (x < 0 || x > 16 || y < 0 || y > 6 || x % 6 == 5) return 0;
    const int digit = (x < 6 ? number / 100 : x < 12 ? number / 10 : number) % 10;
    const int rows = y < 4 ? top[digit] >> (15 - 5 * y) : bottom[digit] >> (30 - 5 * y);
    return rows >> (4 - x % 6) & 1;
}
}  // namespace phosphor
#endif
