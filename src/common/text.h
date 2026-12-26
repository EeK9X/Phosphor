#pragma once
// Small text helpers for the settings, preset and list files.
#include <cstdlib>
#include <string>
#include <vector>

namespace phosphor {

inline std::string Trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// A to Z only, whatever language the program is set to.
inline std::string Lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

// Trimmed lines, without a UTF-8 mark at the start.
inline std::vector<std::string> Lines(const std::string& text) {
    std::vector<std::string> out;
    size_t at = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    while (at <= text.size()) {
        size_t nl = text.find('\n', at);
        if (nl == std::string::npos) nl = text.size();
        out.push_back(Trim(text.substr(at, nl - at)));
        at = nl + 1;
    }
    return out;
}

// A whole decimal number, 0..2^31.
inline bool ParseCount(const std::string& s, long& out) {
    if (s.empty() || s.size() > 10 || s.find_first_not_of("0123456789") != std::string::npos) return false;
    out = std::strtol(s.c_str(), nullptr, 10);
    return out >= 0;
}

}  // namespace phosphor
