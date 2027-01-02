// Test stand-in for a Direct3D 9 game. Runs under Wine or on Windows, 32-bit or 64-bit.
//   dx9game.exe [--ex] [--frames N] [--load PATH --load-at N] [--load-early] [--resize-at N] [--msaa N]
//               [--swapchain] [--format x8r8g8b8|a8r8g8b8|r5g6b5|a2r10g10b10] [--status-out FILE] [--hold-at N]
//               [--size W H] [--fullscreen] (exclusive full screen)
//               [--dither LINES] (dither_picture.h's picture instead of the bars and box)
//               [--seconds N]   (run for N seconds instead of a frame count)
//               [--old-overlay MODE] (old_overlay.h: another tool in the game that keeps writing over Present)
//               [--preload PATH] (load PATH at start, e.g. phosphor_layer.dll to stand in for a DXVK game)
// Draws color bars and a moving white box with rectangle clears. Presents with IDirect3DDevice9::Present, or
// PresentEx with --ex (a Direct3D 9Ex device), or IDirect3DSwapChain9::Present with --swapchain.
// Before each present it sets render states, a viewport, a vertex format and a render target of its own, and
// checks after the present that they are unchanged: Phosphor must put the game's state back exactly.
// --resize-at resizes the window and calls Reset, which fails if Phosphor still holds video memory objects (its own,
// or the game's through a state block).
// At the end it releases the device and reports the count left (0 means Phosphor let go of it too).
// It writes the Phosphor status block (if any) and the results to --status-out.

#include <windows.h>
#include <d3d9.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "../src/layer/status.h"
#include "dither_picture.h"
#include "game_status.h"
#include "old_overlay.h"
#include "slow_start.h"

namespace {

int g_width = 1280, g_height = 720;
FILE* g_out;
bool g_letterbox = false;
int g_dither = 0;   // --dither: lines of dither_picture.h's picture, 0: the bars

void Fail(const char* what, HRESULT hr) {
    std::fprintf(g_out ? g_out : stderr, "FAIL %s hr=0x%08lx\n", what, (unsigned long)hr);
    if (g_out) std::fclose(g_out);
    ExitProcess(1);
}

void Rect(IDirect3DDevice9* d, int x, int y, int w, int h, D3DCOLOR c) {
    D3DRECT r{x, y, x + w, y + h};
    d->Clear(1, &r, D3DCLEAR_TARGET, c, 1.0f, 0);
}

void Draw(IDirect3DDevice9* d, int frame) {
    d->BeginScene();
    // Like a real game, draw the frame with a full viewport: Clear only reaches inside the viewport, and the small one
    // set before each present (SetOwnState) would leave last frame's filtered picture in the back buffer.
    D3DVIEWPORT9 full{0, 0, (DWORD)g_width, (DWORD)g_height, 0.0f, 1.0f};
    d->SetViewport(&full);
    d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(5, 5, 13), 1.0f, 0);
    if (g_dither) {
        DitherPicture(g_width, g_height, g_dither, frame, [&](int x, int y, int w, int h, float r, float g, float b) {
            Rect(d, x, y, w, h, D3DCOLOR_XRGB((int)(r * 255 + 0.5f), (int)(g * 255 + 0.5f), (int)(b * 255 + 0.5f)));
        });
        d->EndScene();
        return;
    }
    const D3DCOLOR bars[8] = {D3DCOLOR_XRGB(255, 255, 255), D3DCOLOR_XRGB(255, 255, 0), D3DCOLOR_XRGB(0, 255, 255),
                              D3DCOLOR_XRGB(0, 255, 0),     D3DCOLOR_XRGB(255, 0, 255), D3DCOLOR_XRGB(255, 0, 0),
                              D3DCOLOR_XRGB(0, 0, 255),     D3DCOLOR_XRGB(51, 51, 51)};
    for (int b = 0; b < 8; ++b)
        Rect(d, b * g_width / 8, 0, (b + 1) * g_width / 8 - b * g_width / 8, g_height / 2, bars[b]);
    const int x = 40 + (frame * 7) % (g_width - 280);
    Rect(d, x, g_height / 2 + 60, 200, 140, D3DCOLOR_XRGB(255, 255, 255));
    if (g_letterbox) {   // black bars above and below, an eighth of the height each (the Auto picture shape test)
        Rect(d, 0, 0, g_width, g_height / 8, D3DCOLOR_XRGB(0, 0, 0));
        Rect(d, 0, g_height - g_height / 8, g_width, g_height / 8, D3DCOLOR_XRGB(0, 0, 0));
    }
    d->EndScene();
}

D3DVIEWPORT9 kOwnViewport{3, 4, 100, 50, 0.25f, 0.75f};
// Textures the game keeps bound across presents: one managed, one in video memory (which Reset needs gone first).
IDirect3DTexture9* g_managed = nullptr;
IDirect3DTexture9* g_video = nullptr;

void MakeTextures(IDirect3DDevice9* d, bool managed, bool ex) {
    // Direct3D 9Ex has no managed pool; its video memory survives ResetEx.
    if (managed && FAILED(d->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, ex ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED, &g_managed,
                                           nullptr)))
        Fail("CreateTexture managed", E_FAIL);
    if (FAILED(d->CreateTexture(64, 64, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_video, nullptr)))
        Fail("CreateTexture video", E_FAIL);
}

void SetOwnState(IDirect3DDevice9* d) {
    d->SetTexture(1, g_managed);
    d->SetTexture(2, g_video);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    d->SetViewport(&kOwnViewport);
}

bool OwnStateKept(IDirect3DDevice9* d, IDirect3DSurface9* expectRt, IDirect3DSurface9* expectDepth) {
    DWORD cull = 0, blend = 0, z = 0, src = 0, addr = 0, mag = 0, fvf = 0;
    d->GetRenderState(D3DRS_CULLMODE, &cull);
    d->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    d->GetRenderState(D3DRS_ZENABLE, &z);
    d->GetRenderState(D3DRS_SRCBLEND, &src);
    d->GetSamplerState(0, D3DSAMP_ADDRESSU, &addr);
    d->GetSamplerState(0, D3DSAMP_MAGFILTER, &mag);
    d->GetFVF(&fvf);
    D3DVIEWPORT9 vp{};
    d->GetViewport(&vp);
    IDirect3DSurface9* rt = nullptr;
    IDirect3DSurface9* depth = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DBaseTexture9* tex = nullptr;
    IDirect3DBaseTexture9* t1 = nullptr;
    IDirect3DBaseTexture9* t2 = nullptr;
    d->GetTexture(1, &t1);
    d->GetTexture(2, &t2);
    d->GetRenderTarget(0, &rt);
    d->GetDepthStencilSurface(&depth);
    d->GetPixelShader(&ps);
    d->GetTexture(0, &tex);
    const bool ok = cull == D3DCULL_CW && blend == TRUE && z == D3DZB_TRUE && src == D3DBLEND_SRCALPHA &&
                    addr == D3DTADDRESS_WRAP && mag == D3DTEXF_POINT && fvf == (D3DFVF_XYZRHW | D3DFVF_DIFFUSE) &&
                    vp.X == 3 && vp.Y == 4 && vp.Width == 100 && vp.Height == 50 && vp.MinZ == 0.25f &&
                    rt == expectRt && depth == expectDepth && !ps && !tex &&
                    t1 == g_managed && t2 == g_video;
    if (t1) t1->Release();
    if (t2) t2->Release();
    if (rt) rt->Release();
    if (depth) depth->Release();
    if (ps) ps->Release();
    if (tex) tex->Release();
    return ok;
}

void Pump() {
    KeepFront(L"dx9game");
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

}  // namespace

int main(int argc, char** argv) {
    int frames = 300, loadAt = -1, resizeAt = -1, holdAt = -1, msaa = 0, seconds = 0;
    std::string oldOverlay, load, statusOut, format = "x8r8g8b8", preload, slowStart;
    bool early = false, ex = false, viaSwapChain = false, fullscreen = false;
    for (int a = 1; a < argc; ++a) {
        std::string k = argv[a];
        auto next = [&]() { return a + 1 < argc ? std::string(argv[++a]) : std::string(); };
        if (k == "--frames") frames = std::atoi(next().c_str());
        else if (k == "--front") g_keepFront = next() == "1";   // game_status.h
        else if (k == "--letterbox") g_letterbox = true;
        else if (k == "--dither") g_dither = std::atoi(next().c_str());
        else if (k == "--load") load = next();
        else if (k == "--load-at") loadAt = std::atoi(next().c_str());
        else if (k == "--resize-at") resizeAt = std::atoi(next().c_str());
        else if (k == "--hold-at") holdAt = std::atoi(next().c_str());
        else if (k == "--size") g_width = std::atoi(next().c_str()), g_height = std::atoi(next().c_str());
        else if (k == "--fullscreen") fullscreen = true;
        else if (k == "--old-overlay") oldOverlay = next();
        else if (k == "--slow-start") slowStart = next();   // slow_start.h
        else if (k == "--msaa") msaa = std::atoi(next().c_str());
        else if (k == "--seconds") seconds = std::atoi(next().c_str());
        else if (k == "--preload") preload = next();
        else if (k == "--format") format = next();
        else if (k == "--status-out") statusOut = next();
        else if (k == "--load-early") early = true;
        else if (k == "--ex") ex = true;
        else if (k == "--swapchain") viaSwapChain = true;
    }
    g_out = statusOut.empty() ? stdout : std::fopen(statusOut.c_str(), "w");
    if (!g_out) g_out = stdout;
    std::fprintf(g_out, "build: %d-bit, pid %lu\n", (int)sizeof(void*) * 8, (unsigned long)GetCurrentProcessId());
    std::fflush(g_out);

    auto loadModule = [&](const char* when) {
        std::wstring w(load.begin(), load.end());
        const bool ok = LoadLibraryW(w.c_str()) != nullptr;
        std::fprintf(g_out, "load %s %s: %s\n", load.c_str(), when, ok ? "ok" : "FAILED");
        std::fflush(g_out);
    };
    if (!preload.empty()) {
        std::wstring w(preload.begin(), preload.end());
        std::fprintf(g_out, "preload %s: %s\n", preload.c_str(), LoadLibraryW(w.c_str()) ? "ok" : "FAILED");
    }
    if (early && !load.empty()) {
        loadModule("before the device");   // d3d9.dll is already loaded (linked): the hooks go in now
        Sleep(3000);
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"dx9game";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, L"dx9game", L"Direct3D 9 Test Game", WS_POPUP | (slowStart.empty() ? WS_VISIBLE : 0), 0, 0, g_width, g_height,
                                nullptr, nullptr, wc.hInstance, nullptr);
    if (!slowStart.empty()) SlowStart(hwnd, slowStart.c_str());

    D3DFORMAT fmt = D3DFMT_X8R8G8B8;
    if (format == "a8r8g8b8") fmt = D3DFMT_A8R8G8B8;
    else if (format == "r5g6b5") fmt = D3DFMT_R5G6B5;
    else if (format == "a2r10g10b10") fmt = D3DFMT_A2R10G10B10;
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = !fullscreen;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = fmt;
    pp.BackBufferWidth = g_width;
    pp.BackBufferHeight = g_height;
    pp.BackBufferCount = 1;
    pp.hDeviceWindow = hwnd;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    if (msaa > 1) pp.MultiSampleType = (D3DMULTISAMPLE_TYPE)msaa;

    IDirect3D9* d3d = nullptr;
    IDirect3D9Ex* d3dex = nullptr;
    IDirect3DDevice9* d = nullptr;
    IDirect3DDevice9Ex* dex = nullptr;
    HRESULT hr;
    const DWORD flags = D3DCREATE_HARDWARE_VERTEXPROCESSING;
    if (ex) {
        hr = Direct3DCreate9Ex(D3D_SDK_VERSION, &d3dex);
        if (FAILED(hr)) Fail("Direct3DCreate9Ex", hr);
        hr = d3dex->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, flags, &pp, nullptr, &dex);
        if (FAILED(hr)) Fail("CreateDeviceEx", hr);
        d = dex;
    } else {
        d3d = Direct3DCreate9(D3D_SDK_VERSION);
        if (!d3d) Fail("Direct3DCreate9", E_FAIL);
        hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, flags, &pp, &d);
        if (FAILED(hr)) Fail("CreateDevice", hr);
    }
    std::fprintf(g_out, "device: %s, format %s, msaa %d\n", ex ? "9Ex" : "9", format.c_str(), msaa);
    MakeTextures(d, true, ex);
    IDirect3DSwapChain9* sc = nullptr;
    if (viaSwapChain && FAILED(d->GetSwapChain(0, &sc))) Fail("GetSwapChain", E_FAIL);

    using PresentFn = HRESULT(WINAPI*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
    if (!oldOverlay.empty()) OldOverlay<PresentFn>::Install((*(void***)d)[17], oldOverlay.c_str());

    int presentFails = 0, stateLost = 0;
    HRESULT resetHr = S_FALSE;
    bool resized = false;
    if (seconds > 0) frames = 0x7fffffff;
    const ULONGLONG start = GetTickCount64();
    int f = 0;
    for (; f < frames; ++f) {
        if (seconds > 0 && GetTickCount64() - start >= (ULONGLONG)seconds * 1000) break;
        Pump();
        if (f == loadAt && !load.empty() && !early) loadModule(("at frame " + std::to_string(f)).c_str());
        if (f == resizeAt) {
            g_width = 1024;
            g_height = 768;
            SetWindowPos(hwnd, nullptr, 0, 0, g_width, g_height, SWP_NOZORDER);
            pp.BackBufferWidth = g_width;
            pp.BackBufferHeight = g_height;
            if (sc) {
                sc->Release();
                sc = nullptr;
            }
            // As a game must: let go of video memory objects (unbind and release them), Reset, make them again.
            d->SetTexture(2, nullptr);
            g_video->Release();
            g_video = nullptr;
            resetHr = ex ? dex->ResetEx(&pp, nullptr) : d->Reset(&pp);
            MakeTextures(d, false, ex);
            if (viaSwapChain) d->GetSwapChain(0, &sc);
            resized = true;
        }
        if (!oldOverlay.empty()) OldOverlay<PresentFn>::Tick();
        Draw(d, holdAt >= 0 && f >= holdAt ? holdAt : f);
        IDirect3DSurface9* rt = nullptr;
        IDirect3DSurface9* depth = nullptr;
        d->GetRenderTarget(0, &rt);
        d->GetDepthStencilSurface(&depth);
        SetOwnState(d);
        if (sc) hr = sc->Present(nullptr, nullptr, nullptr, nullptr, 0);
        else if (ex) hr = dex->PresentEx(nullptr, nullptr, nullptr, nullptr, 0);
        else hr = d->Present(nullptr, nullptr, nullptr, nullptr);
        if (FAILED(hr)) ++presentFails;
        if (!OwnStateKept(d, rt, depth)) ++stateLost;
        if (rt) rt->Release();
        if (depth) depth->Release();
    }

    std::fprintf(g_out, "frames %d, present failures %d, resized %d, state lost %d\n", f, presentFails,
                 resized ? 1 : 0, stateLost);
    if (!oldOverlay.empty()) std::fprintf(g_out, "old overlay calls %ld\n", OldOverlay<PresentFn>::calls.load());
    if (resized) std::fprintf(g_out, "resize: hr=0x%08lx\n", (unsigned long)resetHr);
    wchar_t name[64];
    std::swprintf(name, 64, L"Local\\PhosphorStatus-%lu", (unsigned long)GetCurrentProcessId());
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    if (h) {
        auto* s = (const phosphor::StatusBlock*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
        if (s)
            std::fprintf(g_out, "status: version %u enabled %u output %u api %u frames %llu gpuMs %.3f lines %u\n",
                         s->version, s->enabled, s->output, s->version >= 3 ? s->api : 0, (unsigned long long)s->frames,
                         s->gpuMs, s->sourceLines);
    } else {
        std::fprintf(g_out, "status: none\n");
    }
    if (sc) sc->Release();
    // The game lets go of everything, still bound, then the device: the device must go away.
    g_managed->Release();
    g_video->Release();
    const ULONG left = d->Release();
    std::fprintf(g_out, "device refs after release %lu\n", (unsigned long)left);
    if (d3d) d3d->Release();
    if (d3dex) d3dex->Release();
    if (g_out != stdout) std::fclose(g_out);
    return presentFails ? 2 : 0;
}
