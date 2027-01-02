// Test stand-in for a Direct3D 12 game. Runs under Wine (vkd3d on lavapipe) or on Windows.
//   dx12game.exe [--frames N | --seconds N] [--load PATH --load-at N] [--resize-at N] [--format unorm|bgra|rgb10|fp16]
//                [--status-out FILE] [--hold-at N] [--load-early] [--ask-hdr-at N] [--hdr10-at N] [--own-runtime] [--dither LINES] [--letterbox]
// Draws color bars and a white box with clears, presents with Present(1, 0) on a flip-discard swap chain.
// --load loads a DLL after N frames, the way Phosphor.exe injects phosphor_dx.dll into a running game.
// --load-early loads it before the swap chain exists (Phosphor then sees the swap chain being made).
// --lose-after takes the graphics device away N seconds after Phosphor drew first; the game then goes on without one.
// --resize-at calls ResizeBuffers mid-run (fails if anything still holds the old back buffers).
// --ask-hdr-at N asks whether the swap chain could show HDR10, as many games do, without turning HDR on.
// --hdr10-at N says that the picture is HDR10, as a game that turns its own HDR on does.
// --own-runtime draws the way a game with a Direct3D 12 runtime of its own does (D3D12Core.dll next to a Godot game):
// its queues run ExecuteCommandLists at another address than those of a device made with Windows' own runtime.
// --hold-at N stops drawing new content at frame N and re-presents (so a screenshot sees a steady picture).
// --engine draws the way the Chrono Trigger port's engine does: Direct3D 11 is loaded too, the swap chain is made before
// the window shows and has a waitable object, the queue has high priority, and the window goes from a normal one to the
// whole screen. --beam adds its CRT beam: the pictures it shows are drawn in a second queue, from another thread.
// --mixed uses a second queue too, from the thread that shows the picture and right before it does.
// At the end it writes the Phosphor status block (if any) and the results to --status-out.

#define WIDL_EXPLICIT_AGGREGATE_RETURNS   // MSVC convention for methods that return structs
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include "../src/layer/status.h"
#include "MinHook.h"
#include "dither_picture.h"
#include "game_status.h"
#include "old_overlay.h"
#include "slow_start.h"

namespace {

const int kBuffers = 3;
int g_width = 1280, g_height = 720;
DXGI_FORMAT g_format = DXGI_FORMAT_R8G8B8A8_UNORM;

ID3D12Device* g_device;
ID3D12CommandQueue* g_queue;
IDXGISwapChain3* g_swap;
ID3D12DescriptorHeap* g_rtvHeap;
UINT g_rtvSize;
ID3D12Resource* g_buffers[kBuffers];
ID3D12CommandAllocator* g_alloc[kBuffers];
ID3D12GraphicsCommandList* g_list;
ID3D12Fence* g_fence;
UINT64 g_fenceValue;
UINT64 g_slotValue[kBuffers];
HANDLE g_event;
FILE* g_out;
bool g_letterbox = false;
bool g_engine = false, g_beam = false, g_mixed = false;
HANDLE g_waitable = nullptr;
int g_dither = 0;   // --dither: lines of dither_picture.h's picture, 0: the bars

void Fail(const char* what, HRESULT hr) {
    std::fprintf(g_out ? g_out : stderr, "FAIL %s hr=0x%08lx\n", what, (unsigned long)hr);
    if (g_out) std::fclose(g_out);
    ExitProcess(1);
}

void WaitFor(UINT64 v) {
    if (g_fence->GetCompletedValue() >= v) return;
    g_fence->SetEventOnCompletion(v, g_event);
    WaitForSingleObject(g_event, 5000);
}

void GetBuffers() {
    D3D12_CPU_DESCRIPTOR_HANDLE h = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (int i = 0; i < kBuffers; ++i) {
        HRESULT hr = g_swap->GetBuffer(i, __uuidof(ID3D12Resource), (void**)&g_buffers[i]);
        if (FAILED(hr)) Fail("GetBuffer", hr);
        D3D12_RENDER_TARGET_VIEW_DESC rv{};
        rv.Format = g_format == DXGI_FORMAT_R8G8B8A8_UNORM ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                  : g_format == DXGI_FORMAT_B8G8R8A8_UNORM ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : g_format;
        rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        D3D12_CPU_DESCRIPTOR_HANDLE hh{h.ptr + (SIZE_T)i * g_rtvSize};
        g_device->CreateRenderTargetView(g_buffers[i], &rv, hh);
    }
}

void Barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER br{};
    br.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    br.Transition.pResource = r;
    br.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    br.Transition.StateBefore = a;
    br.Transition.StateAfter = b;
    g_list->ResourceBarrier(1, &br);
}

void DrawFrame(int frame) {
    const UINT i = g_swap->GetCurrentBackBufferIndex();
    WaitFor(g_slotValue[i]);
    g_alloc[i]->Reset();
    g_list->Reset(g_alloc[i], nullptr);
    Barrier(g_buffers[i], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{g_rtvHeap->GetCPUDescriptorHandleForHeapStart().ptr + (SIZE_T)i * g_rtvSize};
    const float bg[4] = {0.02f, 0.02f, 0.05f, 1.0f};
    g_list->ClearRenderTargetView(rtv, bg, 0, nullptr);
    if (g_dither) {
        DitherPicture(g_width, g_height, g_dither, frame, [&](int x, int y, int w, int h, float r, float g, float b) {
            auto linear = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };   // an sRGB view
            const float c[4] = {linear(r), linear(g), linear(b), 1};
            const D3D12_RECT rc{x, y, x + w, y + h};
            g_list->ClearRenderTargetView(rtv, c, 1, &rc);
        });
    } else {
        // Eight color bars across the top half
        const float bars[8][4] = {{1, 1, 1, 1}, {1, 1, 0, 1}, {0, 1, 1, 1}, {0, 1, 0, 1},
                                  {1, 0, 1, 1}, {1, 0, 0, 1}, {0, 0, 1, 1}, {0.2f, 0.2f, 0.2f, 1}};
        for (int b = 0; b < 8; ++b) {
            D3D12_RECT r{b * g_width / 8, 0, (b + 1) * g_width / 8, g_height / 2};
            g_list->ClearRenderTargetView(rtv, bars[b], 1, &r);
        }
        // A white box that moves until --hold-at
        const int x = 40 + (frame * 7) % (g_width - 280);
        D3D12_RECT box{x, g_height / 2 + 60, x + 200, g_height / 2 + 200};
        const float white[4] = {1, 1, 1, 1};
        g_list->ClearRenderTargetView(rtv, white, 1, &box);
    }
    if (g_letterbox) {   // black bars above and below, an eighth of the height each (the Auto picture shape test)
        const float black[4] = {0, 0, 0, 1};
        const D3D12_RECT bars[] = {{0, 0, g_width, g_height / 8}, {0, g_height - g_height / 8, g_width, g_height}};
        g_list->ClearRenderTargetView(rtv, black, 2, bars);
    }
    Barrier(g_buffers[i], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    g_list->Close();
    ID3D12CommandList* lists[] = {g_list};
    g_queue->ExecuteCommandLists(1, lists);
    g_queue->Signal(g_fence, ++g_fenceValue);
    g_slotValue[i] = g_fenceValue;
}

// --beam and --mixed: a second direct queue, with empty work.
struct SecondQueue {
    ID3D12CommandQueue* queue = nullptr;
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    HANDLE event = nullptr;
    UINT64 value = 0;

    void Make() {
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        HRESULT hr = g_device->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&queue);
        if (SUCCEEDED(hr)) hr = g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void**)&alloc);
        if (SUCCEEDED(hr)) hr = g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, __uuidof(ID3D12GraphicsCommandList), (void**)&list);
        if (SUCCEEDED(hr)) hr = g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&fence);
        if (FAILED(hr)) Fail("the second queue", hr);
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        list->Close();
    }
    void Work() {
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence, ++value);
        if (fence->GetCompletedValue() < value && SUCCEEDED(fence->SetEventOnCompletion(value, event))) WaitForSingleObject(event, 1000);
    }
};

void Pump() {
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

// A stand-in for a second runtime: this device and its queues get function tables of their own, and in the queues'
// table ExecuteCommandLists is a copy of the real one that a hook on the real one doesn't see.
template <int Slot>
void* OwnTable(void* object, void* replacement) {
    static void* table[100];
    void**& current = *(void***)object;
    void* old = current[Slot];
    std::memcpy(table, current, sizeof(table));
    table[Slot] = replacement;
    current = table;
    return old;
}

using CreateQueueFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_COMMAND_QUEUE_DESC*, REFIID, void**);
CreateQueueFn g_createQueue = nullptr;
void* g_ownExecute = nullptr;

HRESULT STDMETHODCALLTYPE OwnCreateQueue(ID3D12Device* device, const D3D12_COMMAND_QUEUE_DESC* desc, REFIID iid, void** out) {
    const HRESULT hr = g_createQueue(device, desc, iid, out);
    if (SUCCEEDED(hr)) OwnTable<10>(*out, g_ownExecute);
    return hr;
}

void UseOwnRuntime(ID3D12Device* device, ID3D12CommandQueue* queue) {
    void* real = (*(void***)queue)[10];   // MinHook copies the function's start to make a hook; the hook itself stays off
    if (MH_Initialize() != MH_OK || MH_CreateHook(real, real, &g_ownExecute) != MH_OK) Fail("own ExecuteCommandLists", E_FAIL);
    OwnTable<10>(queue, g_ownExecute);
    g_createQueue = (CreateQueueFn)OwnTable<8>(device, (void*)&OwnCreateQueue);
    std::fprintf(g_out, "own runtime\n");
}

}  // namespace

int main(int argc, char** argv) {
    int seconds = 0;   // --seconds: runs that long instead of --frames
    int frames = 300, loadAt = -1, resizeAt = -1, loseAfter = -1, holdAt = -1, askHdrAt = -1, hdr10At = -1;
    std::string oldOverlay, load, statusOut, slowStart;
    bool early = false, ownRuntime = false;
    for (int a = 1; a < argc; ++a) {
        std::string k = argv[a];
        auto next = [&]() { return a + 1 < argc ? std::string(argv[++a]) : std::string(); };
        if (k == "--frames") frames = std::atoi(next().c_str());
        else if (k == "--load") load = next();
        else if (k == "--load-at") loadAt = std::atoi(next().c_str());
        else if (k == "--resize-at") resizeAt = std::atoi(next().c_str());
        else if (k == "--lose-after") loseAfter = std::atoi(next().c_str());
        else if (k == "--ask-hdr-at") askHdrAt = std::atoi(next().c_str());
        else if (k == "--hdr10-at") hdr10At = std::atoi(next().c_str());
        else if (k == "--hold-at") holdAt = std::atoi(next().c_str());
        else if (k == "--status-out") statusOut = next();
        else if (k == "--seconds") seconds = std::atoi(next().c_str()), frames = 0x7fffffff;
        else if (k == "--load-early") early = true;
        else if (k == "--dither") g_dither = std::atoi(next().c_str());
        else if (k == "--letterbox") g_letterbox = true;
        else if (k == "--own-runtime") ownRuntime = true;
        else if (k == "--old-overlay") oldOverlay = next();   // old_overlay.h
        else if (k == "--slow-start") slowStart = next();   // slow_start.h
        else if (k == "--engine") g_engine = true;
        else if (k == "--beam") g_engine = g_beam = true;
        else if (k == "--mixed") g_mixed = true;
        else if (k == "--format") {
            std::string f = next();
            g_format = f == "bgra" ? DXGI_FORMAT_B8G8R8A8_UNORM : f == "rgb10" ? DXGI_FORMAT_R10G10B10A2_UNORM
                     : f == "fp16" ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
        }
    }
    g_out = statusOut.empty() ? stdout : std::fopen(statusOut.c_str(), "w");
    if (!g_out) g_out = stdout;

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"dx12game";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, L"dx12game", L"DX12 Test Game", g_engine ? WS_OVERLAPPEDWINDOW : WS_POPUP | (slowStart.empty() ? WS_VISIBLE : 0), 0, 0, g_width, g_height,
                                nullptr, nullptr, wc.hInstance, nullptr);
    if (!slowStart.empty()) SlowStart(hwnd, slowStart.c_str());

    if (early && !load.empty()) {
        std::wstring w(load.begin(), load.end());
        const bool ok = LoadLibraryW(w.c_str()) != nullptr;
        std::fprintf(g_out, "load %s before the swap chain: %s\n", load.c_str(), ok ? "ok" : "FAILED");
        Sleep(3000);   // its hooks go in on a thread of its own
    }
    if (g_engine) LoadLibraryW(L"d3d11.dll");
    HRESULT hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void**)&g_device);
    if (FAILED(hr)) Fail("D3D12CreateDevice", hr);
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (g_engine) qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
    hr = g_device->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&g_queue);
    if (FAILED(hr)) Fail("CreateCommandQueue", hr);
    IDXGIFactory4* factory = nullptr;
    hr = CreateDXGIFactory1(__uuidof(IDXGIFactory4), (void**)&factory);
    if (FAILED(hr)) Fail("CreateDXGIFactory1", hr);
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = g_width;
    sd.Height = g_height;
    sd.Format = g_format;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = kBuffers;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (g_engine) sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    IDXGISwapChain1* sc1 = nullptr;
    hr = factory->CreateSwapChainForHwnd(g_queue, hwnd, &sd, nullptr, nullptr, &sc1);
    if (FAILED(hr)) Fail("CreateSwapChainForHwnd", hr);
    sc1->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&g_swap);
    sc1->Release();
    if (g_engine) {
        g_swap->SetMaximumFrameLatency(1);
        g_waitable = g_swap->GetFrameLatencyWaitableObject();
    }
    if (ownRuntime) UseOwnRuntime(g_device, g_queue);

    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = kBuffers;
    g_device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void**)&g_rtvHeap);
    g_rtvSize = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    GetBuffers();
    for (int i = 0; i < kBuffers; ++i)
        g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void**)&g_alloc[i]);
    g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_alloc[0], nullptr, __uuidof(ID3D12GraphicsCommandList),
                                (void**)&g_list);
    g_list->Close();
    g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&g_fence);
    g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    using PresentFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
    if (!oldOverlay.empty()) OldOverlay<PresentFn>::Install((*(void***)g_swap)[8], oldOverlay.c_str());

    if (g_engine) {   // shown now, then the whole screen
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        SetWindowLongW(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        for (auto& b : g_buffers) b->Release(), b = nullptr;
        g_width = GetSystemMetrics(SM_CXSCREEN);
        g_height = GetSystemMetrics(SM_CYSCREEN);
        SetWindowPos(hwnd, HWND_TOP, 0, 0, g_width, g_height, SWP_FRAMECHANGED);
        hr = g_swap->ResizeBuffers(kBuffers, g_width, g_height, DXGI_FORMAT_UNKNOWN, sd.Flags);
        if (FAILED(hr)) Fail("ResizeBuffers", hr);
        GetBuffers();
    }
    std::atomic<bool> behindStop{false};
    std::thread behind;
    SecondQueue second;
    if (g_beam || g_mixed) second.Make();
    if (g_beam) behind = std::thread([&] { for (; !behindStop; Sleep(1)) second.Work(); });
    int presentFails = 0;
    bool resized = false, loaded = false;
    const ULONGLONG start = GetTickCount64();
    ULONGLONG seenAt = 0;
    for (int f = 0; f < frames; ++f) {
        if (seconds > 0 && GetTickCount64() - start >= (ULONGLONG)seconds * 1000) frames = f + 1;   // this one is the last
        Pump();
        if (f == loadAt && !load.empty() && !early) {
            std::wstring w(load.begin(), load.end());
            loaded = LoadLibraryW(w.c_str()) != nullptr;
            std::fprintf(g_out, "load %s at frame %d: %s\n", load.c_str(), f, loaded ? "ok" : "FAILED");
            std::fflush(g_out);
            // The filter compiles its shaders before it sees a frame, and a fast PC draws hundreds in that time. Present
            // until it does (10 s at most), so the frames counted here, and a resize among them, are with the filter.
            for (const ULONGLONG end = GetTickCount64() + 10000; loaded && !PhosphorSeesFrames() && GetTickCount64() < end;) {
                Pump();
                DrawFrame(f);
                if (FAILED(g_swap->Present(1, 0))) ++presentFails;
            }
        }
        if (loseAfter >= 0 && !seenAt && PhosphorSeesFrames()) seenAt = GetTickCount64();
        if (seenAt && GetTickCount64() - seenAt >= (ULONGLONG)loseAfter * 1000) {
            loseAfter = -1;
            seenAt = 0;
            const GUID device5 = {0x8b4f173b, 0x2fea, 0x4b80, {0x8f, 0x58, 0x43, 0x07, 0x19, 0x1a, 0xb9, 0x5d}};   // not in MinGW's headers
            IUnknown* d5 = nullptr;
            if (SUCCEEDED(g_device->QueryInterface(device5, (void**)&d5)) && d5) {
                ((void(STDMETHODCALLTYPE*)(IUnknown*))(*(void***)d5)[58])(d5);   // RemoveDevice
                d5->Release();
            }
        }
        if (f == resizeAt) {
            g_queue->Signal(g_fence, ++g_fenceValue);
            WaitFor(g_fenceValue);
            for (auto& b : g_buffers) b->Release(), b = nullptr;
            g_width = 1024;
            g_height = 768;
            hr = g_swap->ResizeBuffers(0, g_width, g_height, DXGI_FORMAT_UNKNOWN, 0);
            std::fprintf(g_out, "resize at frame %d: hr=0x%08lx\n", f, (unsigned long)hr);
            std::fflush(g_out);
            if (FAILED(hr)) Fail("ResizeBuffers", hr);
            SetWindowPos(hwnd, nullptr, 0, 0, g_width, g_height, SWP_NOZORDER);
            GetBuffers();
            resized = true;
        }
        if (f == askHdrAt) {
            UINT support = 0;
            const HRESULT asked = g_swap->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020, &support);
            std::fprintf(g_out, "asked about HDR10: hr=0x%08lx\n", (unsigned long)asked);
        }
        // As in a real game, the player turns HDR on once the filter is there: Phosphor's hooks can take a second to go in.
        if (f == hdr10At && !load.empty() && f < frames - 60 && !PhosphorSeesFrames()) {
            ++hdr10At;
            Sleep(50);
        }
        if (f == hdr10At) {
            hr = g_swap->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
            std::fprintf(g_out, "HDR10 at frame %d: hr=0x%08lx\n", f, (unsigned long)hr);
            std::fflush(g_out);
        }
        if (g_waitable) WaitForSingleObject(g_waitable, 1000);
        if (!oldOverlay.empty()) OldOverlay<PresentFn>::Tick();
        DrawFrame(holdAt >= 0 && f >= holdAt ? holdAt : f);
        if (g_mixed) second.Work();
        hr = g_swap->Present(1, 0);
        if (FAILED(hr)) ++presentFails, Sleep(16);
    }
    behindStop = true;
    if (behind.joinable()) behind.join();
    g_queue->Signal(g_fence, ++g_fenceValue);
    WaitFor(g_fenceValue);

    std::fprintf(g_out, "frames %d, present failures %d, resized %d\n", frames, presentFails, resized ? 1 : 0);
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
