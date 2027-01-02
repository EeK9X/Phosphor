#pragma once
// "Save report" (0.56): one text file about this PC, the games Phosphor has seen and their settings, with the end of
// phosphor.log. Phosphor sends nothing; the person sends the file to whoever helps them.
//
// Folder names often hold a person's name, so no path goes in: only the file's own name stays. Works on bytes (UTF-8).

#include <string>
#include <vector>

namespace phosphor {

struct ReportGame {
    std::string name, exe;                  // "Pixel Knight Saga", "PixelKnight.exe"
    bool running = false;
    std::string card;                       // what the Games tab says, or said last
    std::vector<std::string> facts;         // "DirectX 12", "64-bit", ...
    std::string settings;                   // key=value lines; empty: it uses the default settings
};

struct ReportInfo {
    std::string made, version, system;      // "2026-12-31 02:20", "0.56.0 Stable", "Windows 11 (10.0.26100)"
    std::vector<std::string> cards, screens;
    std::vector<ReportGame> games;
    std::string defaults, shortcuts;        // key=value lines
    std::string log;                        // all of phosphor.log
    std::vector<std::string> hide;          // the user's and the computer's name
};

// Takes the folders out of every path ("D:\Dana\Games\a.exe" -> "a.exe", a folder -> "<folder>") and the names
// in `hide`, in any case, where they stand as a word of their own.
std::string HidePersonal(const std::string& text, const std::vector<std::string>& hide);
// The log with only the last "Filter cost" line of each game.
std::string OneCostLine(const std::string& log);
// The last whole lines of a log, at most `bytes`.
std::string LogEnd(const std::string& log, size_t bytes);
// The lines of one [section] of an .ini file.
std::string IniSection(const std::string& ini, const std::string& section);
std::string ReportText(const ReportInfo& info);

constexpr const char* kReportFile = "Phosphor report.txt";   // in the data folder; a new one takes its place
constexpr size_t kReportLogBytes = 64 * 1024;

}  // namespace phosphor
