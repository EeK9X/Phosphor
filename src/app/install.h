#pragma once
// Where Phosphor keeps its settings, the optional settings copy outside its folder, and uninstalling.
//
// Portable (the default): everything in <Phosphor folder>\Data. Nothing else is written, except the Vulkan loader
//   settings value, which is registered only while the app is open (see wWinMain).
// Standard: settings in %LOCALAPPDATA%\Phosphor and an entry in Windows' Apps list. The Vulkan loader settings are
//   registered only while the app is open, as in portable mode.
// Either mode: Options > "Filter after Phosphor quits" (off by default) keeps the loader settings registered after
//   the app ends, so Vulkan games are filtered without it.
// Either way, a copy of phosphor.ini and games.txt can be kept in a folder outside (default
//   %APPDATA%\Phosphor). A later Phosphor finds it there, or in Documents\Phosphor Backup, and offers it back.
//
// <data folder>\install.ini records the choice:  mode=portable|standard  and  backup=<folder> (empty for none).

#include <windows.h>

#include <string>

namespace phosphor {

// Asks on the very first start, then sets up the data folder. False when the person closed the question: quit then.
bool FirstRunSetup();
// Standard mode: keeps Phosphor's entry in Windows' Apps list pointing at this folder. Portable: removes any.
void UpdateAppsEntry();
// The folder holding the settings copy, or empty.
std::wstring BackupDir();
// Copies phosphor.ini and games.txt to the backup folder, if there is one.
void MirrorBackup();
// Asks, then removes Phosphor. True when Phosphor was removed and must quit at once (without saving anything).
bool Uninstall(HWND owner);
// A folder picker; empty when canceled.
std::wstring ChooseFolder(HWND owner, const wchar_t* title, const std::wstring& start);
// Copies the profile files of one folder into another, keeping any the other folder already has.
bool CopyProfilesInto(const std::wstring& from, const std::wstring& to);

}  // namespace phosphor
