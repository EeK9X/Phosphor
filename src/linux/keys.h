#pragma once
// Linux: the keyboard state for the in-game shortcuts, asked from the game's present path.
// X11 (Wine, Proton, gamescope and most games): a second connection asks the X server which keys are down.
// Wayland: a second keyboard object on the game's own connection, with its own queue, hears the keys the game's window
// gets. No hooks, no threads, no access to input devices, and keys only count while the game has the focus.
// libxcb and libwayland-client are loaded when a game makes such a window, so the filter needs neither to load.

#include <cstdint>

struct wl_display;

namespace phosphor::keys {

// The game made or destroyed the window it draws in. The last window made is the one that counts.
void UseX11(uint32_t window);
void UseWayland(wl_display* display);
void ForgetX11(uint32_t window, uint32_t next);   // next: another window of the game, 0 if none
void ForgetWayland(wl_display* display);

// Reads the keyboard again. False when it is too soon since the last read (nothing changed then).
bool Refresh();
// vk: the Windows key code phosphor.ini shortcuts are kept in (settings.h). By position on a US keyboard.
bool Down(unsigned vk);
// The game's window has the focus.
bool GameHasFocus();

// The Linux key code (linux/input-event-codes.h) of a Windows one, 0 if there is none. right: the right-hand
// Ctrl, Alt or Shift.
unsigned EvdevCode(unsigned vk, bool right = false);

}  // namespace phosphor::keys
