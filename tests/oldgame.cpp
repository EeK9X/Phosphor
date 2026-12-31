// Stands in for an old game (tests/old_games_test.sh, tests/windows/old_games_test.ps1): draws colored bars and a
// moving block with DirectDraw 7, or with Direct3D 8, in a borderless window over the whole screen or in real
// (exclusive) full screen. Prints what it uses, then runs until the time is up.
// --front: comes back to the front whenever another window is there. DirectDraw minimizes a full-screen game that loses
// the front, so that means restoring it too, 1.5 s later.
// --mode-wait: DirectDraw full screen first, at the desktop's size, and the game's own size only after that long.
//   oldgame.exe <seconds> [--d3d8] [--front] [--mode-wait <ms>] [--exclusive [<width> <height>]]
#define DIRECTDRAW_VERSION 0x0700
#include <windows.h>
#include <d3d8.h>
#include <ddraw.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>

namespace {
const COLORREF kBars[5] = {0xffffff, 0xff0000, 0x00ff00, 0x0000ff, 0xc0c0c0};   // 0xRRGGBB

RECT Bar(int i, int w, int h) { return {w * i / 5, 0, w * (i + 1) / 5, h}; }
RECT Block(int frame, int w, int h) {   // moves along the bottom, so every frame differs
    const int x = frame * 8 % (w - w / 8);
    return {x, h * 7 / 8, x + w / 8, h};
}

HWND g_front;   // --front

bool Pump() {
    static DWORD minimized = 0;
    if (!g_front || !IsIconic(g_front)) minimized = 0;
    else if (!minimized) minimized = GetTickCount();
    else if (GetTickCount() - minimized > 1500) ShowWindow(g_front, SW_RESTORE);
    if (g_front && !minimized && GetForegroundWindow() != g_front) SetForegroundWindow(g_front);
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        if (m.message == WM_QUIT) return false;
        DispatchMessageW(&m);
    }
    return true;
}

int RunDirectDraw(HWND window, bool exclusive, int w, int h, DWORD modeWait, DWORD end) {
    IDirectDraw7* dd = nullptr;
    if (FAILED(DirectDrawCreateEx(nullptr, (void**)&dd, IID_IDirectDraw7, nullptr))) return 2;
    HRESULT hr = dd->SetCooperativeLevel(window, exclusive ? DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN : DDSCL_NORMAL);
    for (const DWORD t = GetTickCount(); GetTickCount() - t < modeWait && Pump();) Sleep(16);
    if (SUCCEEDED(hr) && exclusive) hr = dd->SetDisplayMode((DWORD)w, (DWORD)h, 32, 0, 0);
    if (FAILED(hr)) {
        std::printf("no display mode %dx%d: 0x%08lx\n", w, h, (unsigned long)hr);
        return 3;
    }
    DDSURFACEDESC2 d{};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7 *front = nullptr, *back = nullptr;
    IDirectDrawClipper* clip = nullptr;
    hr = dd->CreateSurface(&d, &front, nullptr);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
    d.dwWidth = (DWORD)w;
    d.dwHeight = (DWORD)h;
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&d, &back, nullptr);
    if (SUCCEEDED(hr) && !exclusive && SUCCEEDED(dd->CreateClipper(0, &clip, nullptr))) {
        clip->SetHWnd(0, window);
        front->SetClipper(clip);
    }
    if (FAILED(hr)) {
        std::printf("no surfaces: 0x%08lx\n", (unsigned long)hr);
        return 4;
    }
    std::printf("DirectDraw %dx%d %s\n", w, h, exclusive ? "exclusive" : "borderless");
    std::fflush(stdout);
    DDBLTFX fx{};
    fx.dwSize = sizeof(fx);
    for (int frame = 0; GetTickCount() < end && Pump(); ++frame) {
        for (int i = 0; i < 6; ++i) {
            RECT r = i < 5 ? Bar(i, w, h) : Block(frame, w, h);
            fx.dwFillColor = i < 5 ? kBars[i] : 0x202020;
            back->Blt(&r, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        }
        RECT all{0, 0, w, h};
        if (front->Blt(&all, back, &all, DDBLT_WAIT, nullptr) == DDERR_SURFACELOST) dd->RestoreAllSurfaces();
        Sleep(16);
    }
    dd->Release();
    return 0;
}

int RunDirect3D8(HWND window, bool exclusive, int w, int h, DWORD end) {
    HMODULE dll = LoadLibraryW(L"d3d8.dll");
    auto create = dll ? (IDirect3D8 * (WINAPI*)(UINT))(void*)GetProcAddress(dll, "Direct3DCreate8") : nullptr;
    IDirect3D8* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
    if (!d3d) {
        std::printf("no Direct3D 8 here (d3d8.dll %s)\n", dll ? "loaded" : "missing");
        return 2;
    }
    D3DPRESENT_PARAMETERS pp{};
    pp.BackBufferWidth = (UINT)w;
    pp.BackBufferHeight = (UINT)h;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = exclusive ? D3DSWAPEFFECT_FLIP : D3DSWAPEFFECT_COPY;
    pp.hDeviceWindow = window;
    pp.Windowed = !exclusive;
    IDirect3DDevice8* dev = nullptr;
    const HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) {
        std::printf("no Direct3D 8 device: 0x%08lx\n", (unsigned long)hr);
        return 3;
    }
    std::printf("Direct3D 8 %dx%d %s\n", w, h, exclusive ? "exclusive" : "borderless");
    std::fflush(stdout);
    for (int frame = 0; GetTickCount() < end && Pump(); ++frame) {
        for (int i = 0; i < 6; ++i) {
            const RECT r = i < 5 ? Bar(i, w, h) : Block(frame, w, h);
            const D3DRECT dr{r.left, r.top, r.right, r.bottom};
            dev->Clear(1, &dr, D3DCLEAR_TARGET, 0xff000000u | (i < 5 ? kBars[i] : 0x202020), 1.0f, 0);
        }
        dev->Present(nullptr, nullptr, nullptr, nullptr);
        Sleep(16);
    }
    dev->Release();
    d3d->Release();
    return 0;
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcW(h, m, w, l);
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    bool d3d8 = false, exclusive = false, front = false;
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    DWORD modeWait = 0;
    for (int i = 2; i < argc; ++i) {
        if (wcscmp(argv[i], L"--d3d8") == 0) d3d8 = true;
        else if (wcscmp(argv[i], L"--front") == 0) front = true;
        else if (wcscmp(argv[i], L"--mode-wait") == 0 && i + 1 < argc) modeWait = (DWORD)_wtoi(argv[++i]);
        else if (wcscmp(argv[i], L"--exclusive") == 0) {
            exclusive = true;
            if (i + 2 < argc) w = _wtoi(argv[i + 1]), h = _wtoi(argv[i + 2]), i += 2;
        }
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OldGame";
    RegisterClassW(&wc);
    HWND window = CreateWindowExW(0, wc.lpszClassName, L"Old game", WS_POPUP | WS_VISIBLE, 0, 0, w, h, nullptr, nullptr, wc.hInstance, nullptr);
    SetForegroundWindow(window);
    if (front) g_front = window;
    const DWORD end = GetTickCount() + (argc > 1 ? _wtoi(argv[1]) : 30) * 1000;
    return d3d8 ? RunDirect3D8(window, exclusive, w, h, end) : RunDirectDraw(window, exclusive, w, h, modeWait, end);
}
