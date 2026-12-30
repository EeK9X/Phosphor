#include "update.h"

#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../common/library.h"
#include "../common/preset.h"
#include "../common/settings.h"
#include "../common/suggest.h"
#include "../common/version.h"
#include "games.h"
#include "install.h"

namespace phosphor {

namespace {

const wchar_t* kHost = L"api.github.com";
// GitHub's plain file address: no hourly count per internet address, but it can be about 5 minutes behind.
const wchar_t* kPlainHost = L"raw.githubusercontent.com";
const wchar_t* kAgent = L"Phosphor-Updater";

std::wstring AppDirW() { return Utf8ToWide(AppFolder()); }
std::wstring UpdateIni() { return DataDirW() + L"\\update.ini"; }
std::wstring UpdateDir() { return DataDirW() + L"\\update"; }

bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// ---------------------------------------------------------------- helpers

std::string ToHex(const BYTE* p, size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) s += d[p[i] >> 4], s += d[p[i] & 15];
    return s;
}

std::string ReadIniLine(const char* key) {
    std::ifstream in(UpdateIni().c_str(), std::ios::binary);
    std::string line, prefix = std::string(key) + "=";
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.rfind(prefix, 0) == 0) return line.substr(prefix.size());
    }
    return {};
}

// Sets one key=value line of update.ini (an empty value removes it) and keeps every other line.
// The file goes away when nothing is left in it.
bool SetIniLine(const char* key, const std::string& value) {
    std::vector<std::string> keep;
    {
        std::ifstream in(UpdateIni().c_str(), std::ios::binary);
        std::string line, prefix = std::string(key) + "=";
        while (std::getline(in, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line.empty() || line[0] == '#' || line.rfind(prefix, 0) == 0) continue;
            keep.push_back(line);
        }
    }
    if (!value.empty()) keep.push_back(std::string(key) + "=" + value);
    // Rewritten in place, never deleted first: the About tab may be reading it at that moment, and a failed delete
    // would leave the old lines behind.
    bool ok;
    {
        std::ofstream out(UpdateIni().c_str(), std::ios::binary | std::ios::trunc);
        if (!keep.empty())
            out << "# Update settings.\r\n";
        for (const auto& l : keep) out << l << "\r\n";
        ok = (bool)out;
    }
    if (keep.empty()) DeleteFileW(UpdateIni().c_str());   // empty now: remove it if nothing holds it open
    return ok;
}

// ---------------------------------------------------------------- HTTPS

struct Response {
    DWORD status = 0;      // 0: no connection
    std::string body;
    std::wstring location; // redirect target
};

// One GET of `host`+`path`, with no credentials. Redirects are returned, not followed.
thread_local bool t_quick = false;   // 0.39: the start-up check gives up sooner than a button press

// The test build (build/win/test/Phosphor.exe, never in a release) sends every request to
// PHOSPHOR_TEST_UPDATE_SERVER=127.0.0.1:<port> over plain HTTP.
std::wstring TestServer() {
#ifdef PHOSPHOR_TEST_SERVER
    wchar_t v[64] = {};
    if (GetEnvironmentVariableW(L"PHOSPHOR_TEST_UPDATE_SERVER", v, 64)) return v;
#endif
    return {};
}

Response Get(const std::wstring& host, const std::wstring& path, bool raw) {
    Response r;
    const std::wstring test = TestServer();
    HINTERNET s = WinHttpOpen(kAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(kAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return r;
    if (t_quick) WinHttpSetTimeouts(s, 5000, 5000, 8000, 8000);
    else WinHttpSetTimeouts(s, 15000, 15000, 60000, 60000);
    HINTERNET c = test.empty() ? WinHttpConnect(s, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0)
                               : WinHttpConnect(s, test.substr(0, test.find(L':')).c_str(),
                                                (INTERNET_PORT)_wtoi(test.c_str() + test.find(L':') + 1), 0);
    HINTERNET q = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         test.empty() ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    if (q) {
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(q, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
        std::wstring headers = L"X-GitHub-Api-Version: 2022-11-28\r\n";
        if (raw) headers += L"Accept: application/vnd.github.raw+json\r\n";
        if (WinHttpSendRequest(q, headers.c_str(), (DWORD)headers.size(), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(q, nullptr)) {
            DWORD size = sizeof(r.status);
            WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &r.status, &size, WINHTTP_NO_HEADER_INDEX);
            if (r.status >= 300 && r.status < 400) {
                wchar_t loc[4096];
                DWORD n = sizeof(loc);
                if (WinHttpQueryHeaders(q, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, loc, &n,
                                        WINHTTP_NO_HEADER_INDEX))
                    r.location = loc;
            } else {
                for (;;) {
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(q, &avail) || avail == 0) break;
                    const size_t at = r.body.size();
                    r.body.resize(at + avail);
                    DWORD got = 0;
                    if (!WinHttpReadData(q, &r.body[at], avail, &got)) {
                        r.status = 0;
                        break;
                    }
                    r.body.resize(at + got);
                    if (r.body.size() > 64u * 1024 * 1024) {   // far beyond any Phosphor zip
                        r.status = 0;
                        break;
                    }
                }
            }
        }
        WinHttpCloseHandle(q);
    }
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return r;
}

// GitHub's answers when a limit is reached (the API allows 60 requests an hour per internet address).
bool Limited(const Response& r) { return r.status == 403 || r.status == 429; }

// Through the contents API, then (on a redirect) from GitHub's file host.
Response GetFromApi(const std::wstring& name) {
    Response r = Get(kHost, L"/repos/" PHOSPHOR_REPO L"/contents/" + name + L"?ref=builds", true);
    for (int hops = 0; hops < 3 && r.status >= 300 && r.status < 400 && !r.location.empty(); ++hops) {
        URL_COMPONENTS u{sizeof(u)};
        wchar_t host[256], path[4096];
        u.lpszHostName = host;
        u.dwHostNameLength = 256;
        u.lpszUrlPath = path;
        u.dwUrlPathLength = 4096;
        wchar_t extra[4096];
        u.lpszExtraInfo = extra;
        u.dwExtraInfoLength = 4096;
        if (!WinHttpCrackUrl(r.location.c_str(), 0, 0, &u) || (u.nScheme != INTERNET_SCHEME_HTTPS && TestServer().empty())) {
            r.status = 0;
            break;
        }
        r = Get(std::wstring(host, u.dwHostNameLength), std::wstring(path, u.dwUrlPathLength) + std::wstring(extra, u.dwExtraInfoLength),
                false);
    }
    return r;
}

// A file from the builds branch: through the API, which always has the newest one, and from the plain address only once
// the API says its limit is reached. The rest of that check or download (each runs on its own thread) then leaves the
// API alone, as GitHub asks. When the plain address gives no answer either, the limit is the reason to show.
thread_local bool t_limited = false;

Response GetBuildFile(const std::wstring& name) {
    const std::wstring plainPath = L"/" PHOSPHOR_REPO L"/builds/" + name;
    if (t_limited) return Get(kPlainHost, plainPath, false);
    const Response api = GetFromApi(name);
    if (!Limited(api)) return api;
    t_limited = true;
    const Response plain = Get(kPlainHost, plainPath, false);
    return plain.status ? plain : api;
}

std::wstring HttpError(const Response& r) {
    if (r.status == 0) return L"Phosphor couldn't reach GitHub. Check your internet connection and try again.";
    if (Limited(r)) return L"GitHub is limiting requests right now. Try again in an hour.";
    if (r.status == 404) return L"No update has been published yet. Try again later.";
    return L"GitHub answered with an error (" + std::to_wstring(r.status) + L"). Try again later.";
}

// ---------------------------------------------------------------- latest.json

// The string value of "key" in a flat JSON object (escapes decoded), or empty.
std::wstring JsonString(const std::string& json, const char* key) {
    const std::string k = std::string("\"") + key + "\"";
    size_t p = json.find(k);
    if (p == std::string::npos) return {};
    p = json.find(':', p + k.size());
    if (p == std::string::npos) return {};
    p = json.find('"', p);
    if (p == std::string::npos) return {};
    std::string out;
    for (++p; p < json.size() && json[p] != '"'; ++p) {
        char c = json[p];
        if (c == '\\' && p + 1 < json.size()) {
            const char e = json[++p];
            if (e == 'n') out += '\n';
            else if (e == 't') out += '\t';
            else if (e == 'r') continue;
            else if (e == 'u' && p + 4 < json.size()) {
                const unsigned v = (unsigned)std::strtoul(json.substr(p + 1, 4).c_str(), nullptr, 16);
                p += 4;
                if (v < 0x80) out += (char)v;
                else if (v < 0x800) out += (char)(0xC0 | (v >> 6)), out += (char)(0x80 | (v & 63));
                else out += (char)(0xE0 | (v >> 12)), out += (char)(0x80 | ((v >> 6) & 63)), out += (char)(0x80 | (v & 63));
            } else out += e;
        } else out += c;
    }
    return Utf8ToWide(out);
}

bool SafeFileName(const std::wstring& n) {
    if (n.empty() || n.size() > 100 || n.find(L"..") != std::wstring::npos) return false;
    for (wchar_t c : n)
        if (!(iswalnum(c) || c == L'.' || c == L'-' || c == L'_')) return false;
    return n.size() > 4 && _wcsicmp(n.c_str() + n.size() - 4, L".zip") == 0;
}

// ---------------------------------------------------------------- download, verify, unpack

std::string Sha256(const std::string& data) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    BYTE digest[32];
    std::string hex;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
        if (BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0) {
            if (BCryptHashData(h, (PUCHAR)data.data(), (ULONG)data.size(), 0) == 0 && BCryptFinishHash(h, digest, 32, 0) == 0)
                hex = ToHex(digest, 32);
            BCryptDestroyHash(h);
        }
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    return hex;
}

void DeleteTree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring n = fd.cFileName;
            if (n == L"." || n == L"..") continue;
            const std::wstring p = dir + L"\\" + n;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) DeleteTree(p);
            else {
                SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(p.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

// ---------------------------------------------------------------- unzip (built in: no tar.exe or PowerShell needed)
// Reads a zip's central directory and writes its files (stored or deflated, no folders) into a folder, checking each
// file's CRC-32. Inflate follows RFC 1951 with canonical Huffman decoding.

struct BitReader {
    const uint8_t* p;
    size_t n, pos = 0;
    uint32_t bits = 0;
    int count = 0;
    bool bad = false;
    int Bit() {
        if (count == 0) {
            if (pos >= n) { bad = true; return 0; }
            bits = p[pos++];
            count = 8;
        }
        const int b = bits & 1;
        bits >>= 1;
        --count;
        return b;
    }
    uint32_t Bits(int k) {
        uint32_t v = 0;
        for (int i = 0; i < k; ++i) v |= (uint32_t)Bit() << i;
        return v;
    }
};

struct Huffman {
    uint16_t count[16] = {};
    uint16_t symbol[320] = {};
    bool Build(const uint8_t* lengths, int n) {
        for (int i = 0; i < n; ++i) ++count[lengths[i]];
        count[0] = 0;
        uint16_t offs[16] = {};
        int left = 1;
        for (int len = 1; len < 16; ++len) {
            left = left * 2 - count[len];
            if (left < 0) return false;   // over-subscribed
            offs[len] = (uint16_t)(len == 1 ? 0 : offs[len - 1] + count[len - 1]);
        }
        for (int i = 0; i < n; ++i)
            if (lengths[i]) symbol[offs[lengths[i]]++] = (uint16_t)i;
        return true;
    }
    int Decode(BitReader& r) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= r.Bit();
            const int c = count[len];
            if (code - first < c) return symbol[index + code - first];
            index += c;
            first = (first + c) << 1;
            code <<= 1;
            if (r.bad) return -1;
        }
        return -1;
    }
};

bool Inflate(const uint8_t* src, size_t n, std::string& out, size_t expected) {
    static const uint16_t lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t lextra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t dextra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    BitReader r{src, n};
    out.clear();
    out.reserve(expected);
    for (;;) {
        const int last = r.Bit();
        const int type = (int)r.Bits(2);
        if (r.bad) return false;
        if (type == 0) {   // stored
            r.count = 0;
            if (r.pos + 4 > n) return false;
            const unsigned len = src[r.pos] | src[r.pos + 1] << 8;
            const unsigned nlen = src[r.pos + 2] | src[r.pos + 3] << 8;
            r.pos += 4;
            if ((len ^ 0xffff) != nlen || r.pos + len > n) return false;
            out.append((const char*)src + r.pos, len);
            r.pos += len;
        } else if (type == 1 || type == 2) {
            Huffman lit, dist;
            uint8_t lengths[320] = {};
            if (type == 1) {
                int i = 0;
                for (; i < 144; ++i) lengths[i] = 8;
                for (; i < 256; ++i) lengths[i] = 9;
                for (; i < 280; ++i) lengths[i] = 7;
                for (; i < 288; ++i) lengths[i] = 8;
                lit.Build(lengths, 288);
                for (i = 0; i < 30; ++i) lengths[i] = 5;
                dist.Build(lengths, 30);
            } else {
                const int nlen = (int)r.Bits(5) + 257, ndist = (int)r.Bits(5) + 1, ncode = (int)r.Bits(4) + 4;
                static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
                if (nlen > 286 || ndist > 30) return false;
                uint8_t cl[19] = {};
                for (int i = 0; i < ncode; ++i) cl[order[i]] = (uint8_t)r.Bits(3);
                Huffman lencode;
                if (!lencode.Build(cl, 19)) return false;
                int i = 0;
                while (i < nlen + ndist) {
                    const int sym = lencode.Decode(r);
                    if (sym < 0) return false;
                    if (sym < 16) { lengths[i++] = (uint8_t)sym; continue; }
                    int rep = 0;
                    uint8_t val = 0;
                    if (sym == 16) {
                        if (i == 0) return false;
                        val = lengths[i - 1];
                        rep = 3 + (int)r.Bits(2);
                    } else if (sym == 17) rep = 3 + (int)r.Bits(3);
                    else rep = 11 + (int)r.Bits(7);
                    if (i + rep > nlen + ndist) return false;
                    while (rep--) lengths[i++] = val;
                }
                if (!lit.Build(lengths, nlen) || !dist.Build(lengths + nlen, ndist)) return false;
            }
            for (;;) {
                int sym = lit.Decode(r);
                if (sym < 0) return false;
                if (sym < 256) out += (char)sym;
                else if (sym == 256) break;
                else {
                    sym -= 257;
                    if (sym >= 29) return false;
                    const size_t len = lbase[sym] + r.Bits(lextra[sym]);
                    const int ds = dist.Decode(r);
                    if (ds < 0 || ds >= 30) return false;
                    const size_t d = dbase[ds] + r.Bits(dextra[ds]);
                    if (d > out.size()) return false;
                    const size_t from = out.size() - d;
                    for (size_t k = 0; k < len; ++k) out += out[from + k];
                }
                if (out.size() > expected) return false;
            }
        } else return false;
        if (r.bad) return false;
        if (last) return true;
    }
}

uint32_t Crc32(const std::string& data) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    uint32_t c = 0xffffffffu;
    for (unsigned char b : data) c = table[(c ^ b) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

bool Unzip(const std::string& zip, const std::wstring& to) {
    const uint8_t* z = (const uint8_t*)zip.data();
    const size_t n = zip.size();
    auto u16 = [&](size_t o) { return (uint32_t)(z[o] | z[o + 1] << 8); };
    auto u32 = [&](size_t o) { return (uint32_t)(z[o] | z[o + 1] << 8 | z[o + 2] << 16 | (uint32_t)z[o + 3] << 24); };
    if (n < 22) return false;
    size_t eocd = std::string::npos;
    for (size_t o = n - 22;; --o) {
        if (u32(o) == 0x06054b50u) { eocd = o; break; }
        if (o == 0 || n - o > 22 + 65535) break;
    }
    if (eocd == std::string::npos) return false;
    const uint32_t entries = u16(eocd + 10);
    size_t cd = u32(eocd + 16);
    CreateDirectoryW(to.c_str(), nullptr);
    for (uint32_t e = 0; e < entries; ++e) {
        if (cd + 46 > n || u32(cd) != 0x02014b50u) return false;
        const uint32_t method = u16(cd + 10), crc = u32(cd + 16), csize = u32(cd + 20), usize = u32(cd + 24);
        const uint32_t nameLen = u16(cd + 28), extraLen = u16(cd + 30), commentLen = u16(cd + 32), local = u32(cd + 42);
        if (cd + 46 + nameLen > n) return false;
        const std::string name((const char*)z + cd + 46, nameLen);
        cd += 46 + nameLen + extraLen + commentLen;
        if (name.empty() || name.back() == '/') continue;   // folders
        if (name.find_first_of("/\\:") != std::string::npos || name.find("..") != std::string::npos) return false;
        if (local + 30 > n || u32(local) != 0x04034b50u) return false;
        const size_t data = local + 30 + u16(local + 26) + u16(local + 28);
        if (data + csize > n || usize > 64u * 1024 * 1024) return false;
        std::string file;
        if (method == 0) file.assign((const char*)z + data, csize);
        else if (method != 8 || !Inflate(z + data, csize, file, usize)) return false;
        if (file.size() != usize || Crc32(file) != crc) return false;
        std::ofstream out((to + L"\\" + Utf8ToWide(name)).c_str(), std::ios::binary | std::ios::trunc);
        out.write(file.data(), (std::streamsize)file.size());
        if (!out) return false;
    }
    return true;
}

// The folder that holds Phosphor.exe: the unpacked folder itself, or its only subfolder.
std::wstring FindPackage(const std::wstring& dir) {
    if (Exists(dir + L"\\Phosphor.exe")) return dir;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    std::wstring found;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring n = fd.cFileName;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && n != L"." && n != L".." &&
                Exists(dir + L"\\" + n + L"\\Phosphor.exe"))
                found = dir + L"\\" + n;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return found;
}

void Post(HWND hwnd, UINT msg, UpdateResult* r) {
    if (!PostMessageW(hwnd, msg, 0, (LPARAM)r)) delete r;
}

UpdateResult* Fail(const std::wstring& message) {
    auto* r = new UpdateResult;
    r->kind = UpdateResult::kError;
    r->message = message;
    return r;
}

UpdateResult* Check() {
    ForgetOldToken();
    bool wantExperimental = ExperimentalChannel();
    Response r = GetBuildFile(ChannelFile(wantExperimental));
    bool noExperimental = false;
    if (wantExperimental) {
        // 0.32: with no experimental features there is no Experimental build; the channel gives Stable.
        const bool haveExperimental = r.status == 200;
        if (!haveExperimental && r.status != 404) return Fail(HttpError(r));
        const Response stable = GetBuildFile(ChannelFile(false));
        const std::wstring stableVersion = stable.status == 200 ? JsonString(stable.body, "version") : L"";
        // Without Stable's version there is nothing to compare with: say so instead of offering a stale build.
        if (stable.status != 200 && (haveExperimental || stable.status != 404)) return Fail(HttpError(stable));
        // 0.41: just after a publish the plain address can give the old Experimental file next to the new Stable one.
        // That is not an empty channel, so don't offer to go back to Stable.
        if (t_limited && haveExperimental && ExperimentalChannelEmpty(true, JsonString(r.body, "version"), stableVersion))
            return Fail(L"GitHub is still updating its files. Check for updates again in 5 minutes.");
        if (!stableVersion.empty() &&
            ExperimentalChannelEmpty(haveExperimental, haveExperimental ? JsonString(r.body, "version") : L"", stableVersion)) {
            wantExperimental = false;
            noExperimental = true;
            r = stable;
        }
    }
    if (r.status != 200) return Fail(HttpError(r));
    auto* u = new UpdateResult;
    u->version = JsonString(r.body, "version");
    u->notes = JsonString(r.body, "notes");
    u->zip = JsonString(r.body, "zip");
    u->sha256 = WideToUtf8(JsonString(r.body, "sha256"));
    std::transform(u->sha256.begin(), u->sha256.end(), u->sha256.begin(), [](char c) { return (char)tolower((unsigned char)c); });
    if (u->version.empty() || !SafeFileName(u->zip)) {
        delete u;
        return Fail(L"The published update information is incomplete (no version or no portable zip). Try again later.");
    }
    u->experimental = wantExperimental;
    u->noExperimental = noExperimental;
    u->channelSwitch = wantExperimental != kExperimentalBuild;
    if (OffersInstall(u->version, PHOSPHOR_VERSION_WSTRING, kExperimentalBuild, wantExperimental)) {
        u->kind = UpdateResult::kNewer;
    } else {
        u->kind = UpdateResult::kUpToDate;
        u->message = L"Phosphor " PHOSPHOR_FULL_VERSION_WSTRING L" is up to date.";
        if (noExperimental) u->message += std::wstring(L" ") + NoExperimentalText();
    }
    return u;
}

UpdateResult* Download(const UpdateResult& newer) {
    if (newer.sha256.empty())
        return Fail(L"This update has no published checksum to check the download against, so Phosphor didn't install it. Try again later.");
    const Response r = GetBuildFile(newer.zip);
    // Each publish replaces the zip, so a missing one means the offer was already out of date.
    if (r.status == 404) return Fail(L"A newer version has just replaced this one. Check for updates again in 5 minutes.");
    if (r.status != 200) return Fail(HttpError(r));
    if (Sha256(r.body) != newer.sha256)
        return Fail(L"The downloaded update doesn't match its published checksum, so Phosphor didn't install it. Try again later.");
    const std::wstring dir = UpdateDir();
    ClearUpdateDir();
    if (!CreateDirectoryW(dir.c_str(), nullptr) && !Exists(dir)) return Fail(L"Phosphor can't write to its Data folder, so it can't update itself.");
    const std::wstring zip = dir + L"\\" + newer.zip;
    {
        std::ofstream out(zip.c_str(), std::ios::binary | std::ios::trunc);
        out.write(r.body.data(), (std::streamsize)r.body.size());
        if (!out) return Fail(L"Phosphor couldn't save the update in its Data folder. Check there is free space.");
    }
    if (!Unzip(r.body, dir + L"\\new")) return Fail(L"Phosphor couldn't unpack the update (the download is damaged).");
    const std::wstring pkg = FindPackage(dir + L"\\new");
    if (pkg.empty()) return Fail(L"The update has no Phosphor.exe in it, so Phosphor didn't install it.");
    // Settings backup, in case anything goes wrong after the swap.
    const std::wstring data = DataDirW();
    CopyFileW((data + L"\\phosphor.ini").c_str(), (data + L"\\settings.pre-update.ini").c_str(), FALSE);
    CopyFileW((data + L"\\games.txt").c_str(), (data + L"\\settings.pre-update.games.txt").c_str(), FALSE);
    CopyFileW((data + L"\\players.txt").c_str(), (data + L"\\settings.pre-update.players.txt").c_str(), FALSE);
    CopyFileW((data + L"\\screen_apps.txt").c_str(), (data + L"\\settings.pre-update.screen_apps.txt").c_str(), FALSE);
    auto* u = new UpdateResult(newer);
    u->kind = UpdateResult::kReady;
    u->newDir = pkg;
    return u;
}


// ---------------------------------------------------------------- preset library (0.21)

// Held from reading library.ini to writing it: a check can end while the person adds or removes presets.
std::mutex g_libraryStateLock;

std::wstring LibraryStatePath() { return LibraryDir() + L"\\" + Utf8ToWide(kLibraryStateFile); }

std::string ReadSmallFile(const std::wstring& path, size_t max) {
    std::ifstream in(path.c_str(), std::ios::binary);
    std::string s;
    char buf[4096];
    while (in && s.size() <= max) {
        in.read(buf, sizeof(buf));
        s.append(buf, (size_t)in.gcount());
    }
    return s.size() > max ? std::string() : s;
}

bool WriteFileAtomic(const std::wstring& path, const std::string& bytes) {
    const std::wstring tmp = path + L".tmp";
    {
        std::ofstream out(tmp.c_str(), std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), (std::streamsize)bytes.size());
        if (!out) {
            out.close();
            DeleteFileW(tmp.c_str());
            return false;
        }
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

std::string Today() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char d[16];
    std::snprintf(d, sizeof(d), "%04u-%02u-%02u", t.wYear, t.wMonth, t.wDay);
    return d;
}

LibraryResult* LibraryFail(const std::wstring& message) {
    auto* r = new LibraryResult;
    r->message = message;
    return r;
}

std::wstring LibraryHttpError(const Response& r) {
    if (r.status == 0) return L"Phosphor couldn't reach GitHub. Check your internet connection and try again.";
    if (Limited(r)) return L"GitHub is limiting requests right now. Try again in an hour.";
    if (r.status == 404) return L"The preset library isn't published yet. Try again later.";
    return L"GitHub answered with an error (" + std::to_wstring(r.status) + L"). Try again later.";
}

const wchar_t* kSafetyFail = L"A download didn't pass its safety check, so nothing was added. Try again later.";

LibraryResult* CheckLibrary(bool quiet = false) {
    ForgetOldToken();
    const Response idx = GetBuildFile(Utf8ToWide(kLibraryIndexFile));
    if (idx.status != 200) return LibraryFail(LibraryHttpError(idx));
    const LibraryIndex index = ParseLibraryIndex(idx.body);
    if (index.error == LibraryError::NewerFormat)
        return LibraryFail(L"The preset library needs a newer Phosphor. Update it on the Games tab.");
    if (!index.ok()) return LibraryFail(L"The preset library on GitHub isn't readable, so nothing was added. Try again later.");
    const LibraryState state = ParseLibraryState(ReadSmallFile(LibraryStatePath(), kLibraryIndexMaxBytes));
    if (index.version < state.version)
        return LibraryFail(L"The preset library on GitHub is older than the one you already have, so nothing was changed.");
    // What is already downloaded, by the SHA-256 of each file.
    const bool unchanged = quiet && index.version == state.version;
    std::map<std::string, std::string> have;
    for (const auto& e : index.presets) {
        if (unchanged) break;
        const std::wstring path = LibraryDir() + L"\\" + Utf8ToWide(e.file);
        if (!Exists(path)) continue;
        const std::string bytes = ReadSmallFile(path, kPresetMaxBytes);
        have[e.file] = bytes.empty() ? std::string("unreadable") : Sha256(bytes);
    }
    LibraryPlan plan;
    if (!unchanged) plan = PlanLibrary(index, have, state);
    if (quiet) plan.removed.clear();
    auto* out = new LibraryResult;
    out->ok = true;
    out->version = index.version;
    auto fetch = [&](const std::vector<LibraryEntry>& list, bool update, bool removed) -> bool {
        for (const auto& e : list) {
            const Response r = GetBuildFile(L"presets/" + Utf8ToWide(e.file));
            if (r.status != 200) {
                out->ok = false;
                out->message = LibraryHttpError(r);
                return false;
            }
            if (r.body.size() > kPresetMaxBytes || Sha256(r.body) != e.sha256) {
                out->ok = false;
                out->message = kSafetyFail;
                return false;
            }
            const PresetRead p = ReadPreset(r.body, PHOSPHOR_VERSION_STRING, e.file.substr(0, e.file.size() - 9));
            if (!p.ok()) {
                out->ok = false;
                out->message = kSafetyFail;
                return false;
            }
            if (p.needsNewer) {
                ++out->needsNewer;
                continue;
            }
            out->items.push_back({e.file, r.body, p.preset, update, removed});
        }
        return true;
    };
    if (!fetch(plan.add, false, false) || !fetch(plan.update, true, false) || !fetch(plan.removed, false, true)) {
        out->items.clear();
        out->needsNewer = 0;
        return out;
    }
    // 0.38: the suggestions list. Data only (src/common/suggest.h), so a newer one is kept at once; a missing or
    // broken one is skipped without failing the preset check, and the list already in use stays.
    for (const auto& e : index.data) {
        if (quiet || e.file != kSuggestFile) continue;
        const std::wstring path = LibraryDir() + L"\\" + Utf8ToWide(e.file);
        const std::string have = ReadSmallFile(path, kSuggestMaxBytes);
        if (!have.empty() && Sha256(have) == e.sha256) continue;
        const Response r = GetBuildFile(L"presets/" + Utf8ToWide(e.file));
        if (r.status != 200 || r.body.size() > kSuggestMaxBytes || Sha256(r.body) != e.sha256) continue;
        const SuggestList fresh = ParseSuggestList(r.body), old = ParseSuggestList(have);
        if (!fresh.ok() || (old.ok() && fresh.version <= old.version)) continue;
        CreateDirectoryW(Utf8ToWide(PresetsDir()).c_str(), nullptr);
        CreateDirectoryW(LibraryDir().c_str(), nullptr);
        if (WriteFileAtomic(path, r.body)) out->suggestUpdated = true;
    }
    // Remember the check (nothing else changes until the person adds presets).
    CreateDirectoryW(Utf8ToWide(PresetsDir()).c_str(), nullptr);
    CreateDirectoryW(LibraryDir().c_str(), nullptr);
    std::lock_guard<std::mutex> lock(g_libraryStateLock);
    LibraryState next = ParseLibraryState(ReadSmallFile(LibraryStatePath(), kLibraryIndexMaxBytes));
    next.checked = Today();
    WriteFileAtomic(LibraryStatePath(), WriteLibraryState(next));
    return out;
}
}  // namespace

const wchar_t* ChannelFile(bool experimental) { return experimental ? L"latest-experimental.json" : L"latest.json"; }

bool OffersInstall(const std::wstring& latest, const std::wstring& current, bool buildExperimental, bool wantExperimental) {
    // Switching channel offers the other channel's newest build whatever its version, so going back to Stable works
    // even when Stable is the same version or older.
    return wantExperimental != buildExperimental || CompareVersions(latest, current) > 0;
}

bool ExperimentalChannelEmpty(bool haveExperimental, const std::wstring& experimentalVersion, const std::wstring& stableVersion) {
    return !haveExperimental || CompareVersions(experimentalVersion, stableVersion) < 0;
}

const wchar_t* NoExperimentalText() { return L"No experimental features right now, so the Experimental channel gives you the Stable build."; }

// ---------------------------------------------------------------- check when Phosphor starts (0.39)
bool AutoCheckEnabled() { return ReadIniLine("AutoCheck") != "0"; }
bool SetAutoCheckEnabled(bool on) { return SetIniLine("AutoCheck", on ? "" : "0"); }
long long LastAutoCheck() {
    const std::string v = ReadIniLine("LastCheck");
    if (v.empty() || v.size() > 12 || v.find_first_not_of("0123456789") != std::string::npos) return 0;
    return atoll(v.c_str());
}
bool AutoCheckDue(bool enabled, long long last, long long now) {
    if (!enabled) return false;
    // Never checked, a day has passed, or the clock was set back before the last check (it would wait for years).
    return last <= 0 || last > now || now - last >= 24 * 3600;
}
bool AutoNoticeWanted(const UpdateResult& r) { return r.kind == UpdateResult::kNewer && !r.channelSwitch; }
unsigned AutoCheckDelayMs() {
    wchar_t v[16] = {};
    if (GetEnvironmentVariableW(L"PHOSPHOR_TEST_AUTO_CHECK_DELAY_MS", v, 16)) return (unsigned)_wtoi(v);
    return 10000;
}
bool AutoCheckAllowedHere() {   // tests that don't test this set PHOSPHOR_TEST_NO_AUTO_CHECK
    wchar_t v[4] = {};
    return GetEnvironmentVariableW(L"PHOSPHOR_TEST_NO_AUTO_CHECK", v, 4) == 0;
}

bool ExperimentalChannel() { return ReadIniLine("Channel") == "experimental"; }
bool SetExperimentalChannel(bool on) { return SetIniLine("Channel", on ? "experimental" : ""); }

int CompareVersions(const std::wstring& a, const std::wstring& b) {
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        unsigned long x = 0, y = 0;
        while (i < a.size() && iswdigit(a[i])) x = x * 10 + (a[i++] - L'0');
        while (j < b.size() && iswdigit(b[j])) y = y * 10 + (b[j++] - L'0');
        if (x != y) return x < y ? -1 : 1;
        while (i < a.size() && !iswdigit(a[i])) ++i;
        while (j < b.size() && !iswdigit(b[j])) ++j;
    }
    return 0;
}

std::wstring LibraryDir() { return Utf8ToWide(PresetsDir()) + L"\\" + Utf8ToWide(kLibraryFolder); }

void PostLibrary(HWND hwnd, UINT msg, LibraryResult* r) {
    if (!PostMessageW(hwnd, msg, 0, (LPARAM)r)) delete r;
}

void StartPresetLibraryCheck(HWND hwnd, UINT msg) {
    std::thread([hwnd, msg] { PostLibrary(hwnd, msg, CheckLibrary()); }).detach();
}

void StartQuietLibraryCheck(HWND hwnd, UINT msg) {
    std::thread([hwnd, msg] {
        t_quick = true;
        PostLibrary(hwnd, msg, CheckLibrary(true));
    }).detach();
}

bool QuietLibraryCheckWanted() {
    return AutoCheckEnabled() && ParseLibraryState(ReadSmallFile(LibraryStatePath(), kLibraryIndexMaxBytes)).version > 0;
}

bool LibraryItemWaiting(const LibraryItem& item) {
    const LibraryState state = ParseLibraryState(ReadSmallFile(LibraryStatePath(), kLibraryIndexMaxBytes));
    return std::find(state.removed.begin(), state.removed.end(), item.file) == state.removed.end() &&
           ReadSmallFile(LibraryDir() + L"\\" + Utf8ToWide(item.file), kPresetMaxBytes) != item.bytes;
}

bool SaveLibraryPresets(const LibraryResult& r, const std::vector<LibraryItem>& chosen) {
    std::lock_guard<std::mutex> lock(g_libraryStateLock);
    CreateDirectoryW(Utf8ToWide(PresetsDir()).c_str(), nullptr);
    CreateDirectoryW(LibraryDir().c_str(), nullptr);
    LibraryState state = ParseLibraryState(ReadSmallFile(LibraryStatePath(), kLibraryIndexMaxBytes));
    bool ok = true;
    for (const auto& item : chosen) {
        if (!LibraryFileNameOk(item.file)) continue;   // checked when read; never a path
        if (!WriteFileAtomic(LibraryDir() + L"\\" + Utf8ToWide(item.file), item.bytes)) {
            ok = false;
            continue;
        }
        state.removed.erase(std::remove(state.removed.begin(), state.removed.end(), item.file), state.removed.end());
    }
    if (ok) state.version = std::max(state.version, LibraryVersionToKeep(r.version, r.needsNewer > 0));
    state.checked = Today();
    return WriteFileAtomic(LibraryStatePath(), WriteLibraryState(state)) && ok;
}

bool RemoveLibraryPreset(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    const std::wstring dir = slash == std::wstring::npos ? L"" : path.substr(0, slash);
    const std::string file = WideToUtf8(path.substr(slash + 1));
    if (_wcsicmp(dir.c_str(), LibraryDir().c_str()) != 0) return false;   // only downloaded presets
    if (!DeleteFileW(path.c_str()) && Exists(path)) return false;
    std::lock_guard<std::mutex> lock(g_libraryStateLock);
    LibraryState state = ParseLibraryState(ReadSmallFile(LibraryStatePath(), kLibraryIndexMaxBytes));
    if (LibraryFileNameOk(file) && std::find(state.removed.begin(), state.removed.end(), file) == state.removed.end())
        state.removed.push_back(file);
    return WriteFileAtomic(LibraryStatePath(), WriteLibraryState(state));
}

std::wstring LibraryLastChecked() {
    const LibraryState s = ParseLibraryState(ReadSmallFile(LibraryStatePath(), kLibraryIndexMaxBytes));
    if (s.checked.size() != 10) return {};
    SYSTEMTIME t{};
    t.wYear = (WORD)std::atoi(s.checked.substr(0, 4).c_str());
    t.wMonth = (WORD)std::atoi(s.checked.substr(5, 2).c_str());
    t.wDay = (WORD)std::atoi(s.checked.substr(8, 2).c_str());
    wchar_t buf[64];
    if (t.wYear < 2000 || !GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &t, nullptr, buf, 64))
        return Utf8ToWide(s.checked);
    return buf;
}

void StartUpdateCheck(HWND hwnd, UINT msg) {
    std::thread([hwnd, msg] { Post(hwnd, msg, Check()); }).detach();
}

bool StartAutoUpdateCheck(HWND hwnd, UINT msg, UINT libraryMsg) {
    if (!AutoCheckAllowedHere() || !AutoCheckDue(AutoCheckEnabled(), LastAutoCheck(), (long long)time(nullptr))) return false;
    std::thread([hwnd, msg, libraryMsg] {
        // Background mode: low CPU, I/O and memory priority, so it never competes with a game starting alongside.
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        t_quick = true;
        UpdateResult* r = Check();
        // Only an answer counts as a check; a failed one (offline, GitHub down) tries again at the next start.
        const bool answered = r->kind != UpdateResult::kError;
        if (answered) SetIniLine("LastCheck", std::to_string((long long)time(nullptr)));
        Post(hwnd, msg, r);
        if (answered && QuietLibraryCheckWanted()) PostLibrary(hwnd, libraryMsg, CheckLibrary(true));
    }).detach();
    return true;
}

void StartUpdateDownload(HWND hwnd, UINT msg, const UpdateResult& newer) {
    std::thread([hwnd, msg, newer] { Post(hwnd, msg, Download(newer)); }).detach();
}

bool InstallUpdate(const UpdateResult& ready, std::wstring& error) {
    const std::wstring app = AppDirW();
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((ready.newDir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(fd.cFileName);
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    // Each old file is renamed (Windows allows that even while a game has a Phosphor DLL loaded), then the new one
    // moves in. Anything failing puts everything back.
    struct Moved { std::wstring target, old; bool hadOld; };
    std::vector<Moved> done;
    auto rollback = [&] {
        for (auto it = done.rbegin(); it != done.rend(); ++it) {
            DeleteFileW(it->target.c_str());
            if (it->hadOld) MoveFileExW(it->old.c_str(), it->target.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    };
    for (const auto& n : names) {
        Moved m{app + L"\\" + n, {}, Exists(app + L"\\" + n)};
        if (m.hadOld) {
            bool renamed = false;
            for (int k = 0; k < 10 && !renamed; ++k) {
                m.old = app + L"\\" + n + (k ? L"." + std::to_wstring(k) : L"") + L".old";
                DeleteFileW(m.old.c_str());
                renamed = MoveFileExW(m.target.c_str(), m.old.c_str(), 0) != 0;
            }
            if (!renamed) {
                rollback();
                error = L"Phosphor couldn't replace " + n + L". Close your games and try again.";
                return false;
            }
        }
        done.push_back(m);
        if (!MoveFileExW((ready.newDir + L"\\" + n).c_str(), m.target.c_str(), MOVEFILE_COPY_ALLOWED)) {
            rollback();
            error = L"Phosphor couldn't move the new " + n + L" into its folder. Nothing was changed.";
            return false;
        }
    }
    std::wstring cmd = L"\"" + app + L"\\Phosphor.exe\" /updated " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, app.c_str(), &si, &pi)) {
        rollback();
        error = L"The new Phosphor didn't start, so the old one was put back.";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

void ForgetOldToken() {
    if (!ReadIniLine("Token").empty()) SetIniLine("Token", "");
    if (!ReadIniLine("TokenEnc").empty()) SetIniLine("TokenEnc", "");
}

void ClearUpdateDir() {
    const std::wstring dir = UpdateDir();
    if (!Exists(dir)) return;
    if (Exists(dir + L"\\new")) DeleteTree(dir + L"\\new");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\Phosphor-*-portable.zip").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do DeleteFileW((dir + L"\\" + fd.cFileName).c_str());
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());   // only when nothing else is in it
}

void CleanUpAfterUpdate() {
    const std::wstring app = AppDirW();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((app + L"\\*.old").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do if (IsOldProgramFile(fd.cFileName)) DeleteFileW((app + L"\\" + fd.cFileName).c_str());   // a game may still hold an old DLL: next time then
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    ClearUpdateDir();
}

}  // namespace phosphor
