#pragma once
// Windows HDR for a screen (0.31): Phosphor's "HDR" switch turns Windows HDR on for
// the screen a filtered game is on, and back off when the game ends, the switch goes off or Phosphor quits, so it is
// the same as pressing Win+Alt+B twice. Phosphor only turns off what it turned on: the screen is remembered in
// phosphor.ini ([app] exp.hdr_restore, more than one with | between) until then. While HDR is on because of Phosphor, a second, windowless
// Phosphor.exe (--hdr-guard, 0.44) waits for the first one, so HDR also goes off after a crash or "End task".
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
// The same by the screen's name from MonitorDeviceName, for restoring later (GDI names such as "\\\\.\\DISPLAY1", which
// Windows can renumber and versions before 0.44 saved, work too). False if that screen isn't connected.
bool SetWindowsHdrByName(const std::wstring& device, bool on);
// The screen's own device path, the same after a restart or a change of cables; its GDI name if Windows gives none.
std::wstring MonitorDeviceName(HMONITOR monitor);

// The note of the screens Phosphor turned HDR on for. RestoreHdrNote turns HDR off on each of them except "keep" and
// takes off the note what worked; true when nothing is left. A screen that is off or being switched stays on the note.
void AddToHdrNote(const std::wstring& device);
void RemoveFromHdrNote(const std::wstring& device);
bool RestoreHdrNote(const std::wstring& keep = L"");

}  // namespace phosphor
