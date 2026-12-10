#pragma once
// Windows HDR for a screen (0.31, Experimental build): Phosphor's "HDR (experimental)" switch turns Windows HDR on for
// the screen a filtered game is on, and back off when the game ends, the switch goes off or Phosphor quits, so it is
// the same as pressing Win+Alt+B twice. Phosphor only turns off what it turned on: the screen is remembered in
// phosphor.ini ([app] exp.hdr_restore) until then, so a crash is undone the next time Phosphor starts.
//
// Windows 11 24H2 and later: DisplayConfigSetDeviceInfo with DISPLAYCONFIG_DEVICE_INFO_SET_HDR_STATE (16). Older
// Windows: DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE (10), the documented way before 24H2.

#include <windows.h>

#include <string>

namespace phosphor {

// The screen shows HDR now (its DXGI output uses the HDR10 color space).
bool WindowsHdrOn(HMONITOR monitor);
// The screen can show HDR (Windows lists HDR as available for it).
bool WindowsHdrSupported(HMONITOR monitor);
// Turns Windows HDR on or off for the screen. False if Windows refused or the screen wasn't found.
bool SetWindowsHdr(HMONITOR monitor, bool on);
// The same by GDI device name ("\\.\DISPLAY1"), for restoring after a restart (screens may be renumbered: then the name
// no longer matches and nothing is changed).
bool SetWindowsHdrByName(const std::wstring& device, bool on);
std::wstring MonitorDeviceName(HMONITOR monitor);

}  // namespace phosphor
