#pragma once
// What "Save report" says about the PC: Windows, graphics cards and screens, without their owners' names.

#include <string>
#include <vector>

namespace phosphor {

std::wstring WindowsText();                    // "Windows 11 (10.0.26100)"
std::vector<std::wstring> GraphicsCards();     // "NVIDIA GeForce RTX 4080, driver 32.0.15.8142"
std::vector<std::wstring> Screens();           // "2560 x 1440, 360 Hz, 100%, HDR off, main"
std::vector<std::wstring> OwnerNames();        // the user's name, their folder's name and the computer's, to leave out

}  // namespace phosphor
