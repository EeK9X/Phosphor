// Built as FlatlinePacer.dll (FlatlinePacer32.dll in 32-bit games): stands in for Flatline in the stand-in games. As Flatline's motion clarity does, it copies
// each picture the game shows and shows the copy in its own window on top of the game, from its own thread and swap chain.
//   FLATLINE_TEST_ORDER=first   hooks the game, then loads Phosphor (Phosphor opened with the game already running)
//   FLATLINE_TEST_ORDER=last    loads Phosphor, then hooks the game
//   FLATLINE_TEST_STEADY=1      as Flatline 2.26's steady motion: takes the picture Phosphor offers without its filter, and
//                               says so on its own swap chain. Vulkan: vkgame.exe hands each picture over (FlatlineTake)
// Direct3D 12, 11 and 10: a window like motion clarity's. Direct3D 9 and OpenGL: one like "Make this game HDR" has.
#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>
#include <d3d12.h>
#include <d3d9.h>
#include <dxgi1_4.h>
#include <GL/gl.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include "MinHook.h"

namespace {

std::mutex g_mutex;
std::vector<uint32_t> g_picture;   // RGBA, top row first
UINT g_width, g_height;
unsigned g_number;
std::atomic<HWND> g_game{nullptr};
const wchar_t* g_class = L"FlatlineMotionPresenter";
DWORD g_screenThread;
bool g_steady, g_unfiltered;   // g_unfiltered: the picture held is one without the filter
constexpr GUID kUnfilteredPicture{0x390432fa, 0x2e0a, 0x44b6, {0x98, 0x08, 0x76, 0x7f, 0xf3, 0x04, 0x62, 0xdc}};
constexpr GUID kPictureHasNoFilter{0x5cd8e02f, 0x2ec0, 0x48b5, {0x87, 0x75, 0xd2, 0xee, 0x26, 0xb2, 0x68, 0xbe}};

// Phosphor's picture in place of the back buffer, where it offers one.
template <typename T>
bool TakeOffered(IDXGISwapChain* swap, T*& back) {
    IUnknown* held = nullptr;
    UINT size = sizeof(held);
    T* picture = nullptr;
    if (!g_steady || FAILED(swap->GetPrivateData(kUnfilteredPicture, &size, &held)) || !held) return false;
    held->QueryInterface(__uuidof(T), (void**)&picture);
    held->Release();
    if (!picture) return false;
    back->Release();
    back = picture;
    return true;
}

void Take(const void* rows, UINT pitch, UINT width, UINT height, bool bgr, bool bottomUp, HWND game, bool unfiltered = false) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_unfiltered = unfiltered;
    g_picture.resize((size_t)width * height);
    for (UINT y = 0; y < height; ++y) {
        uint32_t* out = &g_picture[(size_t)(bottomUp ? height - 1 - y : y) * width];
        std::memcpy(out, (const uint8_t*)rows + (size_t)y * pitch, width * 4u);
        if (bgr)
            for (UINT x = 0; x < width; ++x) out[x] = (out[x] & 0xFF00FF00u) | (out[x] & 0xFF) << 16 | (out[x] >> 16 & 0xFF);
    }
    g_width = width;
    g_height = height;
    ++g_number;
    g_game = game;
}

// ---------------------------------------------------------------- the window

LRESULT CALLBACK WindowProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(w, m, wp, lp);
}

// For flatline_test.ps1: the brightness of the white bar at the top left of the picture just shown, where its White() looks
// on the screen.
void White(ID3D11Device* d, ID3D11DeviceContext* ctx, IDXGISwapChain* swap) {
    ID3D11Texture2D *back = nullptr, *copy = nullptr;
    if (FAILED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back))) return;
    D3D11_TEXTURE2D_DESC td{};
    back->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = td.MiscFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(d->CreateTexture2D(&td, nullptr, &copy))) {
        ctx->CopyResource(copy, back);
        if (SUCCEEDED(ctx->Map(copy, 0, D3D11_MAP_READ, 0, &m))) {
            double sum = 0;
            for (UINT y = 8; y <= 70; ++y)
                for (UINT x = 10; x <= 40; ++x) sum += ((const uint8_t*)m.pData)[y * m.RowPitch + x * 4 + 1];
            ctx->Unmap(copy, 0);
            if (FILE* f = std::fopen("flatline.txt", "a")) {
                std::fprintf(f, "white %.1f\n", sum / (63 * 31));
                std::fclose(f);
            }
        }
        copy->Release();
    }
    back->Release();
}

// Waits until the device has done all it was told. Windows' software renderer, all the test machines have, mixes up the
// steps of a Direct3D 11 device when the game uses Direct3D 12 (Direct3D 9 runs on it there too): filter passes ran on the
// picture before, not on the new one. One step at a time, it doesn't.
void Finish(ID3D11Device* d, ID3D11DeviceContext* ctx) {
    const D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
    ID3D11Query* done = nullptr;
    if (FAILED(d->CreateQuery(&qd, &done))) return;
    ctx->End(done);
    while (ctx->GetData(done, nullptr, 0, 0) == S_FALSE) Sleep(1);
    done->Release();
}

DWORD WINAPI Screen(void*) {
    g_screenThread = GetCurrentThreadId();
    while (!g_game) Sleep(10);
    WNDCLASSW wc{};
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = g_class;
    RegisterClassW(&wc);
    RECT r{};
    GetClientRect(g_game, &r);
    MapWindowPoints(g_game, nullptr, (POINT*)&r, 2);
    HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, g_class, L"", WS_POPUP, r.left, r.top,
                             r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, nullptr);
    ID3D11Device* d = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGISwapChain* swap = nullptr;
    DXGI_SWAP_CHAIN_DESC sd{};
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        sd.BufferDesc.Width = g_width;
        sd.BufferDesc.Height = g_height;
    }
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 1;
    sd.OutputWindow = w;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL;   // the picture stays in the buffer: White() reads it
    const HRESULT made = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                                       &sd, &swap, &d, nullptr, &ctx);
    if (FAILED(made)) {
        if (FILE* f = std::fopen("flatline.txt", "w")) {
            std::fprintf(f, "no window: 0x%08lX\n", (unsigned long)made);
            std::fclose(f);
        }
        return 1;
    }
    ShowWindow(w, SW_SHOWNOACTIVATE);
    bool said = false;
    for (int shown = 0;; ++shown) {
        if (shown == 5) {   // for the test: the player sees this window now
            if (FILE* f = std::fopen("flatline.txt", "w")) {
                std::fprintf(f, "shown %d\n", IsWindowVisible(w) ? 1 : 0);
                std::fclose(f);
            }
        }
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
        ID3D11Texture2D* back = nullptr;
        if (SUCCEEDED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back))) {
            std::lock_guard<std::mutex> lock(g_mutex);
            const DWORD yes = 1;
            swap->SetPrivateData(kPictureHasNoFilter, g_unfiltered ? sizeof(yes) : 0, g_unfiltered ? &yes : nullptr);
            if (g_unfiltered != said || shown == 6)
                if (FILE* f = std::fopen("flatline.txt", "a")) {
                    std::fprintf(f, "unfiltered %d\n", said = g_unfiltered);
                    std::fclose(f);
                }
            if (g_width == sd.BufferDesc.Width && g_height == sd.BufferDesc.Height)
                ctx->UpdateSubresource(back, 0, nullptr, g_picture.data(), g_width * 4, 0);
            back->Release();
        }
        Finish(d, ctx);
        swap->Present(1, 0);
        Finish(d, ctx);
        if (shown > 5 && shown % 5 == 0) White(d, ctx, swap);
        Sleep(10);
    }
}

// ---------------------------------------------------------------- Direct3D 12, 11, 10

std::atomic<ID3D12CommandQueue*> g_queue{nullptr};
using ExecuteFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
ExecuteFn oExecute;
void STDMETHODCALLTYPE Execute(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* lists) {
    if (!g_queue) g_queue = q;
    oExecute(q, n, lists);
}

bool Bgr(DXGI_FORMAT f) { return f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; }

bool Copy12(IDXGISwapChain* swap, const DXGI_SWAP_CHAIN_DESC& sd) {
    ID3D12Device* d = nullptr;
    if (FAILED(swap->GetDevice(__uuidof(ID3D12Device), (void**)&d)) || !d) return false;
    ID3D12CommandQueue* q = g_queue;
    if (!q) return d->Release(), true;
    static ID3D12CommandAllocator* alloc = nullptr;
    static ID3D12GraphicsCommandList* list = nullptr;
    static ID3D12Resource* buffer = nullptr;
    static ID3D12Fence* fence = nullptr;
    static UINT64 value = 0;
    const UINT pitch = (sd.BufferDesc.Width * 4 + 255) & ~255u;
    if (!alloc) {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = (UINT64)pitch * sd.BufferDesc.Height;
        rd.Height = rd.DepthOrArraySize = rd.MipLevels = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), (void**)&buffer);
        d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void**)&alloc);
        d->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, __uuidof(ID3D12GraphicsCommandList), (void**)&list);
        list->Close();
        d->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&fence);
    }
    IDXGISwapChain3* s3 = nullptr;
    swap->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&s3);
    ID3D12Resource* back = nullptr;
    swap->GetBuffer(s3->GetCurrentBackBufferIndex(), __uuidof(ID3D12Resource), (void**)&back);
    s3->Release();
    const bool unfiltered = TakeOffered(swap, back);
    alloc->Reset();
    list->Reset(alloc, nullptr);
    D3D12_RESOURCE_BARRIER b{};
    b.Transition = {back, 0, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE};
    list->ResourceBarrier(1, &b);
    D3D12_TEXTURE_COPY_LOCATION from{}, to{};
    from.pResource = back;
    to.pResource = buffer;
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint.Footprint = {sd.BufferDesc.Format, sd.BufferDesc.Width, sd.BufferDesc.Height, 1, pitch};
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    list->ResourceBarrier(1, &b);
    list->Close();
    ID3D12CommandList* lists[] = {list};
    oExecute(q, 1, lists);
    q->Signal(fence, ++value);
    while (fence->GetCompletedValue() < value) Sleep(0);
    void* rows = nullptr;
    if (SUCCEEDED(buffer->Map(0, nullptr, &rows))) {
        Take(rows, pitch, sd.BufferDesc.Width, sd.BufferDesc.Height, Bgr(sd.BufferDesc.Format), false, sd.OutputWindow, unfiltered);
        buffer->Unmap(0, nullptr);
    }
    back->Release();
    d->Release();
    return true;
}

bool Copy11(IDXGISwapChain* swap, const DXGI_SWAP_CHAIN_DESC& sd) {
    ID3D11Device* d = nullptr;
    if (FAILED(swap->GetDevice(__uuidof(ID3D11Device), (void**)&d)) || !d) return false;
    ID3D11DeviceContext* ctx = nullptr;
    d->GetImmediateContext(&ctx);
    ID3D11Texture2D *back = nullptr, *copy = nullptr;
    swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back);
    const bool unfiltered = TakeOffered(swap, back);
    D3D11_TEXTURE2D_DESC td{};
    back->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = td.MiscFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(d->CreateTexture2D(&td, nullptr, &copy))) {
        ctx->CopyResource(copy, back);
        if (SUCCEEDED(ctx->Map(copy, 0, D3D11_MAP_READ, 0, &m))) {
            Take(m.pData, m.RowPitch, td.Width, td.Height, Bgr(td.Format), false, sd.OutputWindow, unfiltered);
            ctx->Unmap(copy, 0);
        }
        copy->Release();
    }
    back->Release();
    ctx->Release();
    d->Release();
    return true;
}

void Copy10(IDXGISwapChain* swap, const DXGI_SWAP_CHAIN_DESC& sd) {
    ID3D10Device* d = nullptr;
    if (FAILED(swap->GetDevice(__uuidof(ID3D10Device), (void**)&d)) || !d) return;
    ID3D10Texture2D *back = nullptr, *copy = nullptr;
    swap->GetBuffer(0, __uuidof(ID3D10Texture2D), (void**)&back);
    D3D10_TEXTURE2D_DESC td{};
    back->GetDesc(&td);
    td.Usage = D3D10_USAGE_STAGING;
    td.BindFlags = td.MiscFlags = 0;
    td.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
    D3D10_MAPPED_TEXTURE2D m{};
    if (SUCCEEDED(d->CreateTexture2D(&td, nullptr, &copy))) {
        d->CopyResource(copy, back);
        if (SUCCEEDED(copy->Map(0, D3D10_MAP_READ, 0, &m))) {
            Take(m.pData, m.RowPitch, td.Width, td.Height, Bgr(td.Format), false, sd.OutputWindow);
            copy->Unmap(0);
        }
        copy->Release();
    }
    back->Release();
    d->Release();
}

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
PresentFn oPresent;
HRESULT STDMETHODCALLTYPE Present(IDXGISwapChain* swap, UINT sync, UINT flags) {
    if (GetCurrentThreadId() != g_screenThread) {
        DXGI_SWAP_CHAIN_DESC sd{};
        swap->GetDesc(&sd);
        // Asked by the game's API: Windows hands out a Direct3D 11 device for a Direct3D 10 game too, and its copies are black.
        static const bool ten = wcsstr(GetCommandLineW(), L"d3d10") != nullptr;
        if (ten) Copy10(swap, sd);
        else if (!Copy12(swap, sd)) Copy11(swap, sd);
    }
    const HRESULT volatile hr = oPresent(swap, sync, flags);
    return hr;
}

// ---------------------------------------------------------------- Direct3D 9 and OpenGL

using Present9Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
Present9Fn oPresent9;
HRESULT STDMETHODCALLTYPE Present9(IDirect3DDevice9* d, const RECT* s, const RECT* t, HWND w, const RGNDATA* r) {
    IDirect3DSurface9 *back = nullptr, *copy = nullptr;
    D3DSURFACE_DESC sd{};
    D3DDEVICE_CREATION_PARAMETERS cp{};
    d->GetCreationParameters(&cp);
    if (SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) {
        back->GetDesc(&sd);
        D3DLOCKED_RECT m{};
        if (SUCCEEDED(d->CreateOffscreenPlainSurface(sd.Width, sd.Height, sd.Format, D3DPOOL_SYSTEMMEM, &copy, nullptr))) {
            if (SUCCEEDED(d->GetRenderTargetData(back, copy)) && SUCCEEDED(copy->LockRect(&m, nullptr, D3DLOCK_READONLY))) {
                Take(m.pBits, (UINT)m.Pitch, sd.Width, sd.Height, true, false, cp.hFocusWindow);
                copy->UnlockRect();
            }
            copy->Release();
        }
        back->Release();
    }
    const HRESULT volatile hr = oPresent9(d, s, t, w, r);
    return hr;
}

using SwapFn = BOOL(WINAPI*)(HDC);
SwapFn oSwap;
decltype(&glReadPixels) pReadPixels;
BOOL WINAPI Swap(HDC dc) {
    RECT r{};
    const HWND w = WindowFromDC(dc);
    if (GetClientRect(w, &r) && r.right > 0) {
        std::vector<uint32_t> rows((size_t)r.right * r.bottom);
        pReadPixels(0, 0, r.right, r.bottom, GL_RGBA, GL_UNSIGNED_BYTE, rows.data());
        Take(rows.data(), (UINT)r.right * 4, (UINT)r.right, (UINT)r.bottom, false, true, w);
    }
    const BOOL volatile ok = oSwap(dc);
    return ok;
}

// ----------------------------------------------------------------

void** VTable(void* o) { return *(void***)o; }

void HookGame() {
    MH_Initialize();
    if (GetModuleHandleW(L"d3d9.dll")) {
        g_class = L"FlatlineHdrScreen";
        IDirect3D9* d3d = ((IDirect3D9 * (WINAPI*)(UINT)) (void*)GetProcAddress(GetModuleHandleW(L"d3d9.dll"), "Direct3DCreate9"))(D3D_SDK_VERSION);
        D3DPRESENT_PARAMETERS pp{};
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.BackBufferWidth = pp.BackBufferHeight = 8;
        IDirect3DDevice9* d = nullptr;
        if (d3d && SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, GetDesktopWindow(), D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d))) {
            MH_CreateHook(VTable(d)[17], (void*)&Present9, (void**)&oPresent9);
            d->Release();
        }
        if (d3d) d3d->Release();
    } else if (HMODULE gl = GetModuleHandleW(L"opengl32.dll"); gl && GetModuleHandleW(L"glgame.exe")) {
        g_class = L"FlatlineHdrScreen";
        pReadPixels = (decltype(pReadPixels))(void*)GetProcAddress(gl, "glReadPixels");
        MH_CreateHook((void*)GetProcAddress(gl, "wglSwapBuffers"), (void*)&Swap, (void**)&oSwap);
    } else {
        // Direct3D 12's swap chains may have code of their own, so the one looked at is made with the game's API.
        IUnknown* queue = nullptr;
        if (HMODULE d12 = GetModuleHandleW(L"d3d12.dll"); d12 && GetModuleHandleW(L"dx12game.exe")) {
            ID3D12Device* dev = nullptr;
            ((PFN_D3D12_CREATE_DEVICE)(void*)GetProcAddress(d12, "D3D12CreateDevice"))(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void**)&dev);
            D3D12_COMMAND_QUEUE_DESC qd{};
            if (dev && SUCCEEDED(dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&queue)))
                MH_CreateHook(VTable(queue)[10], (void*)&Execute, (void**)&oExecute);
            if (dev) dev->Release();
        }
        HWND w = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, nullptr, nullptr);
        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferDesc.Width = sd.BufferDesc.Height = 8;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 1;
        sd.OutputWindow = w;
        sd.Windowed = TRUE;
        IDXGISwapChain* swap = nullptr;
        ID3D11Device* d = nullptr;
        if (queue) {
            sd.BufferCount = 2;
            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            IDXGIFactory* f = nullptr;
            CreateDXGIFactory1(__uuidof(IDXGIFactory), (void**)&f);
            f->CreateSwapChain(queue, &sd, &swap);
            f->Release();
            queue->Release();
        } else {
            D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &swap, &d, nullptr, nullptr);
        }
        if (swap) {
            MH_CreateHook(VTable(swap)[8], (void*)&Present, (void**)&oPresent);
            swap->Release();
        }
        if (d) d->Release();
        DestroyWindow(w);
    }
    MH_EnableHook(MH_ALL_HOOKS);
    CreateThread(nullptr, 0, Screen, nullptr, 0, nullptr);
}

DWORD WINAPI Start(void*) {
    wchar_t order[8] = L"";
    GetEnvironmentVariableW(L"FLATLINE_TEST_ORDER", order, 8);
    g_steady = GetEnvironmentVariableW(L"FLATLINE_TEST_STEADY", nullptr, 0) > 0;
    if (GetModuleHandleW(L"vkgame.exe")) return Screen(nullptr);
    const wchar_t* phosphor = sizeof(void*) == 8 ? L"phosphor_dx.dll" : L"phosphor_dx32.dll";
    if (order[0] == L'f') {
        HookGame();
        Sleep(2000);
        LoadLibraryW(phosphor);
    } else {
        if (order[0] == L'l') LoadLibraryW(phosphor);
        Sleep(4000);
        HookGame();
    }
    return 0;
}

}  // namespace

// Each picture of vkgame.exe, before its present: Flatline comes before every Vulkan layer.
extern "C" __declspec(dllexport) void FlatlineTake(const void* rows, UINT width, UINT height, HWND game) {
    Take(rows, width * 4, width, height, true, false, game, g_steady);
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH) CreateThread(nullptr, 0, Start, nullptr, 0, nullptr);
    return TRUE;
}
