// Measures the dither blending test's picture (tests/dither_picture.h) on real Windows, for tests/windows/dither_test.ps1.
//   dither_check.exe size                          sets the display to at least 1280x720
//   dither_check.exe wait PID API SECONDS          waits until Phosphor filters that game in that graphics API (status.h)
//   dither_check.exe grab FILE                     saves the screen's first 1280x720 pixels
//   dither_check.exe compare OFF ON FRAME LINES    PASS or FAIL per part of the picture: the same limits as dither_test.sh
//   dither_check.exe differs A B                  PASS if the two pictures aren't the same (Real composite on and off)
//   dither_check.exe mask8 FILE                   PASS if the plain part shows the 8 px grille: red, yellow, cyan and blue stripes of 2 px
//   dither_check.exe number FILE                  prints the number shown in the game (src/shaders/digits.h), or "none"
//   dither_check.exe hdr HDR [PLAIN]               PASS if HDR output shows the colors of PLAIN, the same filtered picture in SDR,
//                                                  or without it, with the filter off, those the game draws in frame 5
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../src/layer/status.h"
#include "../src/shaders/digits.h"
#include "dither_picture.h"

namespace {

constexpr int W = 1280, H = 720;
using Picture = std::vector<uint32_t>;   // 0x00rrggbb, from the top
int g_fail = 0;

void Check(const char* what, bool ok) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail = 1;
}

BITMAPINFO Info() {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    return bi;
}

int Grab(const char* file) {
    Picture px((size_t)W * H);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, W, H);
    SelectObject(dc, bmp);
    if (!BitBlt(dc, 0, 0, W, H, screen, 0, 0, SRCCOPY)) return 1;
    BITMAPINFO bi = Info();
    if (GetDIBits(dc, bmp, 0, H, px.data(), &bi, DIB_RGB_COLORS) != H) return 1;
    BITMAPFILEHEADER fh{};
    fh.bfType = 0x4d42;
    fh.bfOffBits = sizeof(fh) + sizeof(BITMAPINFOHEADER);
    fh.bfSize = fh.bfOffBits + W * H * 4;
    FILE* f = std::fopen(file, "wb");
    if (!f) return 1;
    std::fwrite(&fh, sizeof(fh), 1, f);
    std::fwrite(&bi.bmiHeader, sizeof(BITMAPINFOHEADER), 1, f);
    std::fwrite(px.data(), 4, px.size(), f);
    std::fclose(f);
    return 0;
}

Picture Read(const char* file) {
    Picture px((size_t)W * H);
    FILE* f = std::fopen(file, "rb");
    if (!f || std::fseek(f, sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER), SEEK_SET) ||
        std::fread(px.data(), 4, px.size(), f) != px.size()) {
        std::printf("FAIL no picture in %s\n", file);
        std::exit(1);
    }
    std::fclose(f);
    for (auto& p : px) p &= 0xffffffu;
    return px;
}

struct Light {
    double mean, spread;
};
Light Part(const Picture& px, int x0, int y0, int w, int h) {
    auto linear = [](uint32_t v) {
        const double c = v / 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    double sum = 0, sq = 0;
    for (int y = y0; y < y0 + h; ++y)
        for (int x = x0; x < x0 + w; ++x) {
            const uint32_t p = px[(size_t)y * W + x];
            const double v = (linear(p >> 16) + linear(p >> 8 & 255) + linear(p & 255)) / 3;
            sum += v;
            sq += v * v;
        }
    const double n = (double)w * h, mean = sum / n;
    return {mean, std::sqrt(std::max(0.0, sq / n - mean * mean))};
}

int Compare(const char* offFile, const char* onFile, int frame, int lines) {
    const Picture off = Read(offFile), on = Read(onFile);
    // In dots; light: half of each of the two colors', from the values in dither_picture.h
    const struct { const char* name; int x, y, w, h; double light; } parts[] = {
        {"checkerboard", 23, 23, 34, 34, 0.1225}, {"columns", 103, 23, 34, 64, 0.538}, {"strip", 161, 24, 1, 32, 0.1225}};
    for (const auto& p : parts) {
        const int x = (p.x + frame) * 5, y = p.y * H / lines, w = p.w * 5, h = p.h * H / lines;
        const Light a = Part(off, x, y, w, h), b = Part(on, x, y, w, h);
        std::printf("%s: pattern %.4f -> %.4f, light %.4f of %.4f\n", p.name, a.spread, b.spread, b.mean, p.light);
        Check((std::string("the ") + p.name + " blends").c_str(), a.spread > 0.05 && b.spread < a.spread * 0.05);
        Check((std::string("the ") + p.name + " has the light of its two colors").c_str(),
              b.mean > p.light * 0.95 && b.mean < p.light * 1.05);
    }
    int changed = 0;
    const int x0 = (18 + frame) * 5, y0 = 118 * H / lines;
    for (int y = y0; y < y0 + 36; ++y)
        for (int x = x0; x < x0 + 1000; ++x) changed += off[(size_t)y * W + x] != on[(size_t)y * W + x];
    const Light letters = Part(off, x0, y0, 1000, 36);
    Check("the letters stay exactly as they were", changed == 0 && letters.spread > 0.05);
    return g_fail;
}

int Differs(const char* a, const char* b) {
    const Picture x = Read(a), y = Read(b);
    double sum = 0;
    for (size_t i = 0; i < x.size(); ++i)
        for (int s = 0; s < 24; s += 8) sum += std::abs((int)(x[i] >> s & 255) - (int)(y[i] >> s & 255));
    std::printf("average difference %.3f of 255\n", sum / (x.size() * 3.0));
    Check("real composite changes the picture", sum / (x.size() * 3.0) > 0.25);
    return g_fail;
}

// The plain picture as HDR output shows it on the tests' stand-in for an HDR screen: linear light with white at 203 nits
// (1.0 = 80), cut off at 1.0 on the way to an SDR screen, which gets it as it is or, from a real scRGB swapchain, encoded.
int Hdr(const char* hdrFile, const char* plainFile) {
    const Picture hdr = Read(hdrFile), plain = plainFile ? Read(plainFile) : DitherPixels(W, H, 240, 5, true);
    double asIs = 0, encoded = 0;
    for (size_t i = 0; i < plain.size(); ++i)
        for (int s = 0; s < 24; s += 8) {
            const double light = std::min(1.0, std::pow((plain[i] >> s & 255) / 255.0, 2.2) * 203 / 80);
            const double srgb = light <= 0.0031308 ? light * 12.92 : 1.055 * std::pow(light, 1 / 2.4) - 0.055;
            const double got = hdr[i] >> s & 255;
            asIs += std::abs(light * 255 - got), encoded += std::abs(srgb * 255 - got);
        }
    asIs /= plain.size() * 3.0, encoded /= plain.size() * 3.0;
    std::printf("average difference %.2f of 255 (%s)\n", std::min(asIs, encoded), asIs < encoded ? "stand-in" : "scRGB swapchain");
    Check("HDR output shows the game's colors", Part(plain, 0, 0, W, 40).mean > 0.05 && std::min(asIs, encoded) < 1);
    return g_fail;
}

int Wait(DWORD pid, uint32_t api, int seconds) {
    wchar_t name[64];
    std::swprintf(name, 64, L"Local\\PhosphorStatus-%lu", (unsigned long)pid);
    const phosphor::StatusBlock* s = nullptr;
    uint64_t from = 0;
    for (const ULONGLONG end = GetTickCount64() + seconds * 1000ull; GetTickCount64() < end; Sleep(100)) {
        if (!s)
            if (HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, name)) s = (const phosphor::StatusBlock*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
        if (!s || s->output != 1 || !s->enabled) continue;
        if (!from) from = s->frames;
        if (s->frames >= from + 10) break;   // the held picture is on screen, filtered
    }
    if (s)
        std::printf("status: enabled %u output %u api %u frames %llu gpuMs %.1f\n", s->enabled, s->output, s->api,
                    (unsigned long long)s->frames, s->gpuMs);
    Check("the game is filtered", s && from && s->frames >= from + 10 && s->api == api);
    return g_fail;
}

int Mask8(const char* file) {
    const Picture px = Read(file);
    double at[3][8] = {};   // red, green and blue by place in the group of 8 pixels
    for (int y = 450; y < 700; ++y)
        for (int x = 80; x < 1200; ++x)
            for (int c = 0; c < 3; ++c) at[c][x % 8] += (px[(size_t)y * W + x] >> (16 - 8 * c) & 255) / (250.0 * 140);
    static const int lit[3][4] = {{1, 1, 0, 0}, {0, 1, 1, 0}, {0, 0, 1, 1}};   // the stripes that let each color through
    static const char* const names[3] = {"red", "green", "blue"};
    for (int c = 0; c < 3; ++c) {
        std::printf("%s:", names[c]);
        for (double v : at[c]) std::printf(" %.0f", v);
        std::printf("\n");
        double on = 255, off = 0;
        bool even = true;
        for (int i = 0; i < 8; ++i) {
            if (lit[c][i / 2]) on = std::min(on, at[c][i]);
            else off = std::max(off, at[c][i]);
            even = even && std::fabs(at[c][i] - at[c][i ^ 1]) < 3;
        }
        Check((std::string("8 px mask, ") + names[c]).c_str(), even && on > off * 1.5 + 10);
    }
    return g_fail;
}

int Size() {
    DEVMODEW best{}, m{};
    m.dmSize = best.dmSize = sizeof(DEVMODEW);
    for (DWORD i = 0; EnumDisplaySettingsW(nullptr, i, &m); ++i)
        if (m.dmBitsPerPel == 32 && m.dmPelsWidth >= W && m.dmPelsHeight >= H && (!best.dmPelsWidth || m.dmPelsWidth < best.dmPelsWidth)) best = m;
    const LONG r = best.dmPelsWidth ? ChangeDisplaySettingsW(&best, 0) : -99;
    std::printf("display %dx%d (%ld)\n", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), r);
    return GetSystemMetrics(SM_CXSCREEN) >= W && GetSystemMetrics(SM_CYSCREEN) >= H ? 0 : 1;
}

}  // namespace

int Number(const char* file) {
    const Picture px = Read(file);
    const int k = phosphor::NumberScale(H);
    int found = 0;
    for (int n = 100; n < 1000 && !found; ++n) {
        bool same = true;
        for (int y = phosphor::kNumberLeft; same && y < phosphor::kNumberLeft + phosphor::kNumberH; ++y)
            for (int x = phosphor::kNumberLeft; same && x < phosphor::kNumberLeft + phosphor::kNumberW; ++x)
                for (int i = 0; same && i < k * k; ++i)   // every pixel of the cell
                    same = px[(size_t)(y * k + i / k) * W + x * k + i % k] == (phosphor::NumberCell(n, x, y) ? 0xffffffu : 0u);
        if (same) found = n;
    }
    if (found) std::printf("%d\n", found);
    else std::puts("none");
    return 0;
}

int main(int argc, char** argv) {
    SetProcessDPIAware();
    const std::string what = argc > 1 ? argv[1] : "";
    if (what == "size") return Size();
    if (what == "wait" && argc == 5) return Wait((DWORD)std::atoi(argv[2]), (uint32_t)std::atoi(argv[3]), std::atoi(argv[4]));
    if (what == "grab" && argc == 3) return Grab(argv[2]);
    if (what == "compare" && argc == 6) return Compare(argv[2], argv[3], std::atoi(argv[4]), std::atoi(argv[5]));
    if (what == "differs" && argc == 4) return Differs(argv[2], argv[3]);
    if (what == "mask8" && argc == 3) return Mask8(argv[2]);
    if (what == "number" && argc == 3) return Number(argv[2]);
    if (what == "hdr" && argc >= 3) return Hdr(argv[2], argc > 3 ? argv[3] : nullptr);
    std::printf("FAIL dither_check: unknown arguments\n");
    return 1;
}
