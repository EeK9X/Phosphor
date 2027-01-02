// Test stand-in for a Direct3D 11 or 10 game. Runs under Wine or on Windows.
//   dx11game.exe [--api d3d11|d3d10] [--frames N | --seconds N] [--load PATH --load-at N] [--load-early] [--resize-at N]
//                [--format unorm|srgb|bgra|rgb10|fp16] [--msaa N] [--flip] [--status-out FILE] [--hold-at N]
//                [--minimize-at N] [--hdr10-at N] [--small] [--slow] [--dither LINES]
// Draws color bars (or, with --dither, dither_picture.h's picture) and a moving white box (uploaded from the CPU), presents with Present(1, 0).
// Before each present it binds a render target, viewport and topology of its own, and checks after the present
// that they are still bound: Phosphor must put the game's pipeline state back exactly.
// --msaa draws into a multisampled back buffer (a clear only). --flip uses a flip-discard swap chain.
// --minimize-at minimizes the window. --hdr10-at says at frame N that the picture is HDR10, as a game that turns its own
// HDR on does.
// At the end it writes the Phosphor status block (if any) and the results to --status-out.

#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>
#include <dxgi1_4.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../src/layer/status.h"
#include "dither_picture.h"
#include "old_overlay.h"
#include "slow_start.h"
#include "game_status.h"

namespace {

int g_width = 1280, g_height = 720;
DXGI_FORMAT g_format = DXGI_FORMAT_R8G8B8A8_UNORM;
bool g_d3d10 = false;
UINT g_msaa = 1;
FILE* g_out;

void Fail(const char* what, HRESULT hr) {
    std::fprintf(g_out ? g_out : stderr, "FAIL %s hr=0x%08lx\n", what, (unsigned long)hr);
    if (g_out) std::fclose(g_out);
    ExitProcess(1);
}

// The picture as 8-bit RGBA: bars on the top half, a white box below.
bool g_letterbox = false, g_pillarbox = false;
int g_dither = 0;   // --dither: lines of dither_picture.h's picture, 0: the bars

std::vector<uint32_t> Picture(int frame) {
    if (g_dither) return DitherPixels(g_width, g_height, g_dither, frame, g_format == DXGI_FORMAT_B8G8R8A8_UNORM);
    std::vector<uint32_t> px((size_t)g_width * g_height, 0xff0d0505u);
    const uint32_t bars[8] = {0xffffffffu, 0xff00ffffu, 0xffffff00u, 0xff00ff00u,
                              0xffff00ffu, 0xff0000ffu, 0xffff0000u, 0xff333333u};   // ABGR
    for (int y = 0; y < g_height / 2; ++y)
        for (int x = 0; x < g_width; ++x) px[(size_t)y * g_width + x] = bars[x * 8 / g_width];
    const int bw = g_width < 300 ? 60 : 200, bx = 40 + (frame * 7) % (g_width - bw - 80);
    for (int y = g_height / 2 + 60; y < g_height / 2 + 200 && y < g_height; ++y)
        for (int x = bx; x < bx + bw; ++x) px[(size_t)y * g_width + x] = 0xffffffffu;
    if (g_letterbox)   // black bars above and below, an eighth of the height each (the Auto picture shape test)
        for (int y = 0; y < g_height; ++y)
            if (y < g_height / 8 || y >= g_height - g_height / 8)
                for (int x = 0; x < g_width; ++x) px[(size_t)y * g_width + x] = 0xff000000u;
    if (g_pillarbox)   // black bars at the sides, a sixteenth of the width each: 1120 x 720, about DOS's 320 x 200
        for (int y = 0; y < g_height; ++y)
            for (int x = 0; x < g_width; ++x)
                if (x < g_width / 16 || x >= g_width - g_width / 16) px[(size_t)y * g_width + x] = 0xff000000u;
    if (g_format == DXGI_FORMAT_B8G8R8A8_UNORM)
        for (auto& p : px) p = (p & 0xff00ff00u) | ((p >> 16) & 0xffu) | ((p & 0xffu) << 16);
    return px;
}

void Pump() {
    KeepFront(L"dx11game");
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

// ---------------------------------------------------------------- Direct3D 11

struct Game11 {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGISwapChain* swap = nullptr;
    ID3D11Texture2D* frame = nullptr;   // CPU-uploaded picture
    ID3D11Texture2D* own = nullptr;     // the game's own render target, bound across the present
    ID3D11RenderTargetView* ownRtv = nullptr;

    void MakeFrameTexture() {
        if (frame) frame->Release();
        frame = nullptr;
        if (g_msaa > 1) return;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = g_width;
        d.Height = g_height;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = g_format;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        HRESULT hr = dev->CreateTexture2D(&d, nullptr, &frame);
        if (FAILED(hr)) Fail("CreateTexture2D frame", hr);
    }

    void Draw(int f) {
        ID3D11Texture2D* back = nullptr;
        swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back);
        if (g_msaa > 1 || g_format == DXGI_FORMAT_R10G10B10A2_UNORM || g_format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
            ID3D11RenderTargetView* rtv = nullptr;
            dev->CreateRenderTargetView(back, nullptr, &rtv);
            const float c[4] = {0.5f, 0.5f, 0.5f, 1.0f};
            ctx->ClearRenderTargetView(rtv, c);
            rtv->Release();
        } else {
            auto px = Picture(f);
            ctx->UpdateSubresource(frame, 0, nullptr, px.data(), g_width * 4, 0);
            ctx->CopyResource(back, frame);
        }
        back->Release();
    }

    void BindOwnState() {
        ctx->OMSetRenderTargets(1, &ownRtv, nullptr);
        D3D11_VIEWPORT vp{1.0f, 2.0f, 3.0f, 4.0f, 0.0f, 1.0f};
        ctx->RSSetViewports(1, &vp);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    }

    bool OwnStateKept() {
        ID3D11RenderTargetView* r[2] = {};
        ctx->OMGetRenderTargets(2, r, nullptr);
        const bool rtOk = r[0] == ownRtv && r[1] == nullptr;
        for (auto* x : r) if (x) x->Release();
        UINT n = 4;
        D3D11_VIEWPORT vp[4] = {};
        ctx->RSGetViewports(&n, vp);
        D3D11_PRIMITIVE_TOPOLOGY t;
        ctx->IAGetPrimitiveTopology(&t);
        ID3D11PixelShader* ps = nullptr;
        ctx->PSGetShader(&ps, nullptr, nullptr);
        const bool psOk = ps == nullptr;
        if (ps) ps->Release();
        return rtOk && psOk && n == 1 && vp[0].TopLeftX == 1.0f && vp[0].Height == 4.0f &&
               t == D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
    }

    void Resize(HWND hwnd) {
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ctx->ClearState();
        ctx->Flush();
        g_width = 1024;
        g_height = 768;
        HRESULT hr = swap->ResizeBuffers(0, g_width, g_height, DXGI_FORMAT_UNKNOWN, 0);
        std::fprintf(g_out, "resize: hr=0x%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) Fail("ResizeBuffers", hr);
        SetWindowPos(hwnd, nullptr, 0, 0, g_width, g_height, SWP_NOZORDER);
        MakeFrameTexture();
    }
};

// ---------------------------------------------------------------- Direct3D 10

struct Game10 {
    ID3D10Device* dev = nullptr;
    IDXGISwapChain* swap = nullptr;
    ID3D10Texture2D* frame = nullptr;
    ID3D10Texture2D* own = nullptr;
    ID3D10RenderTargetView* ownRtv = nullptr;

    void MakeFrameTexture() {
        if (frame) frame->Release();
        frame = nullptr;
        if (g_msaa > 1) return;
        D3D10_TEXTURE2D_DESC d{};
        d.Width = g_width;
        d.Height = g_height;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = g_format;
        d.SampleDesc.Count = 1;
        d.Usage = D3D10_USAGE_DEFAULT;
        HRESULT hr = dev->CreateTexture2D(&d, nullptr, &frame);
        if (FAILED(hr)) Fail("CreateTexture2D frame", hr);
    }

    void Draw(int f) {
        ID3D10Texture2D* back = nullptr;
        swap->GetBuffer(0, __uuidof(ID3D10Texture2D), (void**)&back);
        if (g_msaa > 1 || g_format == DXGI_FORMAT_R10G10B10A2_UNORM || g_format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
            ID3D10RenderTargetView* rtv = nullptr;
            dev->CreateRenderTargetView(back, nullptr, &rtv);
            const float c[4] = {0.5f, 0.5f, 0.5f, 1.0f};
            dev->ClearRenderTargetView(rtv, c);
            rtv->Release();
        } else {
            auto px = Picture(f);
            dev->UpdateSubresource(frame, 0, nullptr, px.data(), g_width * 4, 0);
            dev->CopyResource(back, frame);
        }
        back->Release();
    }

    void BindOwnState() {
        dev->OMSetRenderTargets(1, &ownRtv, nullptr);
        D3D10_VIEWPORT vp{1, 2, 3, 4, 0.0f, 1.0f};
        dev->RSSetViewports(1, &vp);
        dev->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_POINTLIST);
    }

    bool OwnStateKept() {
        ID3D10RenderTargetView* r[2] = {};
        dev->OMGetRenderTargets(2, r, nullptr);
        const bool rtOk = r[0] == ownRtv && r[1] == nullptr;
        for (auto* x : r) if (x) x->Release();
        UINT n = 4;
        D3D10_VIEWPORT vp[4] = {};
        dev->RSGetViewports(&n, vp);
        D3D10_PRIMITIVE_TOPOLOGY t;
        dev->IAGetPrimitiveTopology(&t);
        return rtOk && n == 1 && vp[0].TopLeftX == 1 && vp[0].Height == 4 && t == D3D10_PRIMITIVE_TOPOLOGY_POINTLIST;
    }

    void Resize(HWND hwnd) {
        dev->OMSetRenderTargets(0, nullptr, nullptr);
        dev->ClearState();
        dev->Flush();
        g_width = 1024;
        g_height = 768;
        HRESULT hr = swap->ResizeBuffers(0, g_width, g_height, DXGI_FORMAT_UNKNOWN, 0);
        std::fprintf(g_out, "resize: hr=0x%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) Fail("ResizeBuffers", hr);
        SetWindowPos(hwnd, nullptr, 0, 0, g_width, g_height, SWP_NOZORDER);
        MakeFrameTexture();
    }
};

}  // namespace

int main(int argc, char** argv) {
    int seconds = 0;   // --seconds: runs that long instead of --frames
    int frames = 300, loadAt = -1, resizeAt = -1, holdAt = -1, minimizeAt = -1, hdr10At = -1;
    std::string oldOverlay, load, statusOut, slowStart;
    bool early = false, flip = false, slow = false;
    for (int a = 1; a < argc; ++a) {
        std::string k = argv[a];
        auto next = [&]() { return a + 1 < argc ? std::string(argv[++a]) : std::string(); };
        if (k == "--frames") frames = std::atoi(next().c_str());
        else if (k == "--front") g_keepFront = next() == "1";   // game_status.h
        else if (k == "--api") g_d3d10 = next() == "d3d10";
        else if (k == "--load") load = next();
        else if (k == "--load-at") loadAt = std::atoi(next().c_str());
        else if (k == "--resize-at") resizeAt = std::atoi(next().c_str());
        else if (k == "--hold-at") holdAt = std::atoi(next().c_str());
        else if (k == "--minimize-at") minimizeAt = std::atoi(next().c_str());
        else if (k == "--hdr10-at") hdr10At = std::atoi(next().c_str());
        else if (k == "--status-out") statusOut = next();
        else if (k == "--seconds") seconds = std::atoi(next().c_str()), frames = 0x7fffffff;
        else if (k == "--load-early") early = true;
        else if (k == "--flip") flip = true;
        else if (k == "--old-overlay") oldOverlay = next();   // old_overlay.h
        else if (k == "--slow-start") slowStart = next();   // slow_start.h
        else if (k == "--small") g_width = 160, g_height = 300;   // over 40 fps on a software driver, on a slow machine too
        else if (k == "--slow") slow = true;   // under 20 fps on any machine
        else if (k == "--letterbox") g_letterbox = true;
        else if (k == "--pillarbox") g_pillarbox = true;
        else if (k == "--dither") g_dither = std::atoi(next().c_str());
        else if (k == "--msaa") g_msaa = (UINT)std::atoi(next().c_str());
        else if (k == "--format") {
            std::string f = next();
            g_format = f == "bgra" ? DXGI_FORMAT_B8G8R8A8_UNORM : f == "srgb" ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                     : f == "rgb10" ? DXGI_FORMAT_R10G10B10A2_UNORM : f == "fp16" ? DXGI_FORMAT_R16G16B16A16_FLOAT
                                                                     : DXGI_FORMAT_R8G8B8A8_UNORM;
        }
    }
    g_out = statusOut.empty() ? stdout : std::fopen(statusOut.c_str(), "w");
    if (!g_out) g_out = stdout;

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"dx11game";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, L"dx11game", g_d3d10 ? L"DX10 Test Game" : L"DX11 Test Game", WS_POPUP | (slowStart.empty() ? WS_VISIBLE : 0), 0,
                                0, g_width, g_height, nullptr, nullptr, wc.hInstance, nullptr);
    if (!slowStart.empty()) SlowStart(hwnd, slowStart.c_str());

    auto loadModule = [&](const char* when) {
        std::wstring w(load.begin(), load.end());
        const bool ok = LoadLibraryW(w.c_str()) != nullptr;
        std::fprintf(g_out, "load %s %s: %s\n", load.c_str(), when, ok ? "ok" : "FAILED");
        std::fflush(g_out);
    };
    if (early && !load.empty()) {
        // Load d3d11/d3d10 first so the module sees the API and installs its hooks before the swap chain exists.
        LoadLibraryW(g_d3d10 ? L"d3d10.dll" : L"d3d11.dll");
        loadModule("before the swap chain");
        Sleep(3000);
    }

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferDesc.Width = g_width;
    sd.BufferDesc.Height = g_height;
    sd.BufferDesc.Format = g_format;
    sd.SampleDesc.Count = flip ? 1 : g_msaa;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = flip ? 2 : 1;
    sd.OutputWindow = hwnd;
    sd.Windowed = TRUE;
    sd.SwapEffect = flip ? DXGI_SWAP_EFFECT_FLIP_DISCARD : DXGI_SWAP_EFFECT_DISCARD;

    Game11 g11;
    Game10 g10;
    HRESULT hr;
    if (g_d3d10) {
        hr = D3D10CreateDeviceAndSwapChain(nullptr, D3D10_DRIVER_TYPE_HARDWARE, nullptr, 0, D3D10_SDK_VERSION, &sd,
                                           &g10.swap, &g10.dev);
        if (FAILED(hr)) Fail("D3D10CreateDeviceAndSwapChain", hr);
        D3D10_TEXTURE2D_DESC d{};
        d.Width = d.Height = 16;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D10_BIND_RENDER_TARGET;
        g10.dev->CreateTexture2D(&d, nullptr, &g10.own);
        g10.dev->CreateRenderTargetView(g10.own, nullptr, &g10.ownRtv);
        g10.MakeFrameTexture();
    } else {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd,
                                           &g11.swap, &g11.dev, nullptr, &g11.ctx);
        if (FAILED(hr)) Fail("D3D11CreateDeviceAndSwapChain", hr);
        D3D11_TEXTURE2D_DESC d{};
        d.Width = d.Height = 16;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        g11.dev->CreateTexture2D(&d, nullptr, &g11.own);
        g11.dev->CreateRenderTargetView(g11.own, nullptr, &g11.ownRtv);
        g11.MakeFrameTexture();
    }
    IDXGISwapChain* swap = g_d3d10 ? g10.swap : g11.swap;

    using PresentFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
    if (!oldOverlay.empty()) OldOverlay<PresentFn>::Install((*(void***)swap)[8], oldOverlay.c_str());

    int presentFails = 0, stateLost = 0;
    bool resized = false;
    const ULONGLONG start = GetTickCount64();
    for (int f = 0; f < frames; ++f) {
        if (seconds > 0 && GetTickCount64() - start >= (ULONGLONG)seconds * 1000) frames = f + 1;   // this one is the last
        Pump();
        if (f == loadAt && !load.empty() && !early) loadModule(("at frame " + std::to_string(f)).c_str());
        if (f == resizeAt) {
            if (g_d3d10) g10.Resize(hwnd);
            else g11.Resize(hwnd);
            resized = true;
        }
        if (f == minimizeAt) {
            ShowWindow(hwnd, SW_MINIMIZE);
            std::fprintf(g_out, "minimized: %d\n", IsIconic(hwnd) ? 1 : 0);
            std::fflush(g_out);
        }
        // As in a real game, the player turns HDR on once the filter is there: Phosphor's hooks can take a second to go in.
        if (f == hdr10At && !load.empty() && f < frames - 60 && !PhosphorSeesFrames()) {
            ++hdr10At;
            Sleep(50);
        }
        if (f == hdr10At) {
            IDXGISwapChain3* swap3 = nullptr;
            hr = swap->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&swap3);
            if (SUCCEEDED(hr)) hr = swap3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
            if (swap3) swap3->Release();
            std::fprintf(g_out, "HDR10 at frame %d: hr=0x%08lx\n", f, (unsigned long)hr);
            std::fflush(g_out);
        }
        if (!oldOverlay.empty()) OldOverlay<PresentFn>::Tick();
        const int shown = holdAt >= 0 && f >= holdAt ? holdAt : f;
        if (g_d3d10) {
            g10.Draw(shown);
            g10.BindOwnState();
        } else {
            g11.Draw(shown);
            g11.BindOwnState();
        }
        if (slow) Sleep(50);
        hr = swap->Present(1, 0);
        if (FAILED(hr)) ++presentFails;
        if (!(g_d3d10 ? g10.OwnStateKept() : g11.OwnStateKept())) ++stateLost;
    }

    std::fprintf(g_out, "frames %d, present failures %d, resized %d, state lost %d\n", frames, presentFails, resized ? 1 : 0,
                 stateLost);
    if (!oldOverlay.empty()) std::fprintf(g_out, "old overlay calls %ld\n", OldOverlay<PresentFn>::calls.load());
    wchar_t name[64];
    std::swprintf(name, 64, L"Local\\PhosphorStatus-%lu", (unsigned long)GetCurrentProcessId());
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    if (h) {
        auto* s = (const phosphor::StatusBlock*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
        if (s)
            std::fprintf(g_out, "status: version %u enabled %u output %u api %u frames %llu gpuMs %.3f lines %u hdr %u\n",
                         s->version, s->enabled, s->output, s->version >= 3 ? s->api : 0, (unsigned long long)s->frames,
                         s->gpuMs, s->sourceLines, s->version >= 3 ? s->hdr : 0);
    } else {
        std::fprintf(g_out, "status: none\n");
    }
    if (g_out != stdout) std::fclose(g_out);
    return presentFails ? 2 : 0;
}
