// Phosphor for Direct3D 12, 11 and 10 and OpenGL games.
//
// Phosphor.exe loads this DLL into a game on its list (and only those) when the game comes to the front.
// The DLL hooks DXGI's Present (Direct3D 10, 11, 12) and wglSwapBuffers (OpenGL), and on every present it:
//   1. copies the finished back buffer,
//   2. runs the same CRT shader as the Vulkan layer over it, back into the back buffer,
//   3. lets the present go ahead.
// Direct3D 12: the work is recorded on the game's own command queue, ahead of the present, so no waits are added.
// Direct3D 11 and 10: the work goes on the game's immediate context; the game's pipeline state is saved and put
// back around it (d3d11.cpp, d3d10.cpp). OpenGL: the work runs in a context of Phosphor's own that shares the
// game's, ordered with GPU fences (opengl.cpp).
// Nothing is held between frames that the game needs back: back buffers are borrowed for one frame at a time,
// so ResizeBuffers and full-screen switches work as usual.
//
// Settings, hotkeys, the status block for Flatline and the log are shared with the Vulkan layer (runtime.h).

#include "dx_common.h"

#include <d3d10_1.h>
#include <d3d11.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <psapi.h>

#include <atomic>
#include <cstring>
#include <algorithm>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "MinHook.h"

#include "../common/version.h"
#include "crt_ps_hlsl.h"
#include "hdr_output.h"
#include "signal_ps_hlsl.h"

namespace phosphor::dx {


namespace {

// Every hooked function, with its first bytes from before Phosphor's jump went in and with it.
struct Hooked {
    unsigned char* target;
    const char* name;
    void** next;
    unsigned char before[5], jump[5];
    bool on, logged;
};
std::mutex gHookedMutex;
std::deque<Hooked>& gHooked = *new std::deque<Hooked>;   // never destroyed: a game can still present while it exits
std::atomic<unsigned> gShown{0};                           // presents that came by (KeepHooks)

void PutBack(Hooked& h) {
    DWORD old = 0;   // left writable: the tool may be about to write on another thread
    if (!VirtualProtect(h.target, sizeof(h.jump), PAGE_EXECUTE_READWRITE, &old)) return;
    const size_t in = (uintptr_t)h.target % 8;
    if (in + sizeof(h.jump) <= 8) {   // in one go: another thread may be about to run it
        auto* whole = (volatile LONG64*)(h.target - in);
        LONG64 now = *whole, seen;
        do {
            seen = now;
            LONG64 with = seen;
            std::memcpy((char*)&with + in, h.jump, sizeof(h.jump));
            now = InterlockedCompareExchange64(whole, with, seen);
        } while (now != seen);
    } else {
        std::memcpy(h.target, h.jump, sizeof(h.jump));
    }
    FlushInstructionCache(GetCurrentProcess(), h.target, sizeof(h.jump));
    if (!h.logged) Log("Another tool in the game wrote over Phosphor's part of %s. Phosphor puts it back.", h.name);
    h.logged = true;
}

// Where the jump at `at` goes, or null when there is none.
void* JumpTarget(const unsigned char* at) {
    if (at[0] == 0xEB) at += 2 + (signed char)at[1];   // to the longer jump right above the function
    int32_t by;
    std::memcpy(&by, at + (at[0] == 0xE9 ? 1 : 2), sizeof(by));
    void* to = nullptr;
    if (at[0] == 0xE9) {
        to = (void*)(at + 5 + by);
    } else if (at[0] == 0xFF && at[1] == 0x25) {   // through a pointer: next to the jump, in 32-bit games anywhere
        const void* from = sizeof(void*) == 8 ? (const void*)(at + 6 + by) : (const void*)(uintptr_t)(uint32_t)by;
        if (!ReadProcessMemory(GetCurrentProcess(), from, &to, sizeof(to), nullptr)) return nullptr;
    } else if (at[0] == 0x48 && at[1] == 0xB8 && at[10] == 0xFF && at[11] == 0xE0) {   // mov rax, address; jmp rax
        std::memcpy(&to, at + 2, sizeof(to));
    }
    constexpr DWORD kRuns = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    MEMORY_BASIC_INFORMATION info{};
    return to && VirtualQuery(to, &info, sizeof(info)) && info.State == MEM_COMMIT && (info.Protect & kRuns) ? to : nullptr;
}

// Once a second, for when no present reaches Phosphor and KeepHooks can't run. A tool in the middle of a present when
// Phosphor's jump went in, which is most of the time with V-sync, writes its own over it right after. Its bytes then come and
// go with each picture, and Phosphor's jump goes back in front, with the outermost present going on to the tool. A tool that
// was there first and wrote its jump again from another thread needs only Phosphor's back. Anything else is left alone: a tool
// that properly went in front of Phosphor calls it, and a paused game just shows nothing.
void WatchHooks() {
    static unsigned last = 0;
    static int tries = 0;
    const unsigned shown = gShown.load();
    if (shown != last || tries >= 10) {
        last = shown;
        return;
    }
    struct Lost {
        Hooked* hook;
        unsigned char first[5];
        bool changes;
    };
    std::vector<Lost> lost;
    std::unique_lock<std::mutex> lock(gHookedMutex);
    for (Hooked& h : gHooked) {
        if (!h.on || !h.next || std::memcmp(h.target, h.jump, sizeof(h.jump)) == 0) continue;
        lost.push_back({&h, {}, false});
        std::memcpy(lost.back().first, h.target, sizeof(h.jump));
    }
    if (lost.empty()) return;
    ++tries;
    for (int i = 0; i < 200 && gShown.load() == last; ++i) {
        for (Lost& l : lost) {
            Hooked& h = *l.hook;
            unsigned char now[sizeof(h.jump)];
            std::memcpy(now, h.target, sizeof(now));
            if (std::memcmp(now, h.jump, sizeof(now)) == 0) continue;
            l.changes = l.changes || std::memcmp(now, l.first, sizeof(now)) != 0;
            if (l.changes) {
                void* to = JumpTarget(h.target);
                if (!to || to != JumpTarget(h.target) || std::memcmp(h.target, now, sizeof(now)) != 0) continue;
                std::memcpy(h.before, now, sizeof(now));
                __atomic_store_n(h.next, to, __ATOMIC_RELEASE);
                PutBack(h);
            } else if (i == 199 && std::memcmp(now, h.before, sizeof(now)) == 0) {
                PutBack(h);
            }
        }
        lock.unlock();
        Sleep(1);
        lock.lock();
    }
}

}  // namespace

bool Hook(void* target, void* detour, void** original, const char* name, void** next) {
    MH_STATUS st = MH_CreateHook(target, detour, original);
    if (st == MH_ERROR_ALREADY_CREATED) return true;
    if (st != MH_OK) {
        Log("Could not hook %s (MinHook %d).", name, (int)st);
        return false;
    }
    // The function's bytes are read for as long as the game runs, so its DLL stays loaded.
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCWSTR)target, &module);
    std::lock_guard<std::mutex> lock(gHookedMutex);
    gHooked.push_back({(unsigned char*)target, name, next, {}, {}, false, false});
    return true;
}

bool EnableHooks() {
    std::lock_guard<std::mutex> lock(gHookedMutex);
    for (Hooked& h : gHooked)
        if (!h.on) std::memcpy(h.before, h.target, sizeof(h.before));
    const MH_STATUS st = MH_EnableHook(MH_ALL_HOOKS);
    if (st != MH_OK) {
        Log("Could not switch the hooks on (MinHook %d).", (int)st);
        return false;
    }
    for (Hooked& h : gHooked) {
        if (h.on) continue;
        std::memcpy(h.jump, h.target, sizeof(h.jump));
        h.on = true;
    }
    return true;
}

void KeepHooks() {
    ++gShown;
    std::lock_guard<std::mutex> lock(gHookedMutex);
    for (Hooked& h : gHooked)
        if (h.on && std::memcmp(h.target, h.jump, sizeof(h.jump)) != 0 && std::memcmp(h.target, h.before, sizeof(h.before)) == 0)
            PutBack(h);
}

namespace {

HMODULE gModule = nullptr;

// Signal texture format: half floats hold linear light without banding.
constexpr DXGI_FORMAT kSignalFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

// ---------------------------------------------------------------- Direct3D 12 shaders

std::vector<char> gVsBlob, gPsBlob, gSignalPsBlob, gPassPsBlob;

bool CompileD3D12Shaders() {
    return CompileHlsl(kVertexHlsl, std::strlen(kVertexHlsl), "vs_5_0", gVsBlob, "Direct3D 12") &&
           CompileHlsl(crt_ps_hlsl, sizeof(crt_ps_hlsl) - 1, "ps_5_0", gPsBlob, "Direct3D 12") &&
           CompileHlsl(signal_ps_hlsl, sizeof(signal_ps_hlsl) - 1, "ps_5_0", gSignalPsBlob, "Direct3D 12");
}

// HDR output with the filter off (0.27): the game's picture into the 16-bit float back buffer,
// decoded with gamma 2.2 and scaled so white sits at Windows' SDR content brightness (as d3d11.cpp's pass-through).
const char kPassThroughHlsl[] = R"(
Texture2D picture : register(t0);
cbuffer Params : register(b0) { float4 scale; };
float4 main(float2 uv : TEXCOORD0, float4 pos : SV_Position) : SV_Target {
    float3 c = picture.Load(int3(pos.xy, 0)).rgb;
    return float4(pow(max(c, 0.0), 2.2) * scale.x, 1.0);
}
)";

// ---------------------------------------------------------------- hooked functions

// The direct queues the game submits work on, for swap chains created before Phosphor loaded (FindQueue).
std::atomic<ID3D12CommandQueue*> gDirectQueues[16];
std::atomic<unsigned> gDirectQueueCount{0};
std::atomic<ID3D12CommandQueue*> gLastDirectQueue{nullptr};
thread_local ID3D12CommandQueue* tLastQueue = nullptr;         // of any kind
thread_local ID3D12CommandQueue* tLastDirectQueue = nullptr;
// Where a swap chain keeps the queue it was made with, in bytes, read off Phosphor's own throwaway one. 0: not known.
std::atomic<size_t> gQueueOffset{0};

// ---------------------------------------------------------------- per swap chain

// {6B1C0F4E-5A57-4D0B-9B1E-50484F535048}
const GUID kChainGuid = {0x6b1c0f4e, 0x5a57, 0x4d0b, {0x9b, 0x1e, 0x50, 0x48, 0x4f, 0x53, 0x50, 0x48}};

struct Slot {
    ID3D12Resource* copy = nullptr;
    D3D12_RESOURCE_STATES copyState = D3D12_RESOURCE_STATE_COPY_DEST;
    ID3D12Resource* signal = nullptr;   // signal texture (rt::kSignalTexW x kSignalTexH)
    D3D12_RESOURCE_STATES signalState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    UINT64 fenceValue = 0;
    bool timed = false;
    ID3D12Resource* probe = nullptr;    // Auto picture shape and "Find": columns and rows of the frame, for the CPU
    const uint8_t* probeData = nullptr;
    bool probePending = false;
};

// GPU objects for one size and format of a Direct3D 12 swap chain. Rebuilt when ResizeBuffers changes either.
struct Objects {
    UINT width = 0, height = 0, count = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT viewFormat = DXGI_FORMAT_UNKNOWN;   // RTV and SRV format (the sRGB twin of 8-bit formats)
    DXGI_FORMAT copyFormat = DXGI_FORMAT_UNKNOWN;
    bool srgbViews = false;
    bool hdr = false;                                 // HDR output: the passes draw into the real 16-bit float buffer
    DXGI_FORMAT outFormat = DXGI_FORMAT_UNKNOWN;      // what the CRT pass draws in (viewFormat, or 16-bit float)
    ID3D12PipelineState* passPso = nullptr;           // HDR output with the filter off
    ID3D12RootSignature* root = nullptr;
    ID3D12PipelineState* pso = nullptr;
    ID3D12PipelineState* signalPso = nullptr;
    ID3D12DescriptorHeap* rtvHeap = nullptr;
    ID3D12DescriptorHeap* srvHeap = nullptr;
    UINT rtvStep = 0, srvStep = 0;
    ID3D12QueryHeap* queries = nullptr;
    ID3D12Resource* readback = nullptr;
    const UINT64* readbackData = nullptr;
    std::vector<Slot> slots;
};

enum class Api { None, D3D12, D3D11, D3D10 };

std::mutex gChainMutex;
struct Chain;
std::unordered_map<IDXGISwapChain*, Chain*> gChains;   // removed when the swap chain is destroyed

// Attached to the swap chain as private data, so it lives exactly as long as the swap chain.
struct Chain final : IUnknown {
    LONG refs = 1;
    IDXGISwapChain* swap = nullptr;   // not referenced: the swap chain owns us
    Api api = Api::None;              // None: left alone (Vulkan through DXGI, or a device Phosphor doesn't know)
    bool failed = false;              // set-up failed: frames pass through until the retry gate opens
    rt::RetryGate retry;
    bool loggedUnsupported = false;
    // HDR output (0.31): nudges sent to the game (a WM_SIZE) so it resizes its swap chain and HDR starts without
    // Alt+Enter; a few at most, a few seconds apart (Windows HDR may still be switching on).
    int hdrNudges = 0;
    ULONGLONG hdrNudgeAt = 0;
    ColorInfo color;                  // color.known is false for swap chains made before Phosphor loaded
    // What UpdateHdrKind last decided from
    DXGI_FORMAT kindFormat = DXGI_FORMAT_UNKNOWN;
    bool kindOn = false, kindKnown = false;
    int kindSpace = 0, kindAnswer = 0, kindAge = 0;
    Backend* other = nullptr;         // Direct3D 11 / 10 pass
    // Direct3D 12
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    bool queuesHooked = false;        // FindQueue has hooked the queues of this device's runtime
    int queueWaits = 0;               // presents FindQueue has let go by without being sure
    ID3D12Fence* fence = nullptr;
    UINT64 fenceNext = 0;
    HANDLE event = nullptr;
    double tickMs = 0.0;              // milliseconds per timestamp tick
    Objects* gpu = nullptr;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (riid == __uuidof(IUnknown)) {
            *out = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG n = InterlockedDecrement(&refs);
        if (n == 0) Destroy();
        return (ULONG)n;
    }
    void Destroy();
};

// Waits up to 2 seconds until the GPU has passed `value`. The fence decides, not the event: a wait that was given up
// sets the event later, during the next one.
bool WaitFor(Chain* c, UINT64 value) {
    const ULONGLONG end = GetTickCount64() + 2000;
    while (c->fence->GetCompletedValue() < value) {
        const ULONGLONG now = GetTickCount64();
        if (now >= end || FAILED(c->fence->SetEventOnCompletion(value, c->event))) return false;
        WaitForSingleObject(c->event, (DWORD)(end - now));
    }
    return true;
}

// True when the GPU has finished all our passes.
bool WaitIdle(Chain* c) { return !c->fence || c->fenceNext == 0 || WaitFor(c, c->fenceNext); }

void FreeObjects(Objects* g) {
    if (!g) return;
    for (auto& s : g->slots) {
        SafeRelease(s.list);
        SafeRelease(s.allocator);
        SafeRelease(s.copy);
        SafeRelease(s.signal);
        if (s.probe && s.probeData) s.probe->Unmap(0, nullptr);
        SafeRelease(s.probe);
    }
    if (g->readback && g->readbackData) g->readback->Unmap(0, nullptr);
    SafeRelease(g->readback);
    SafeRelease(g->queries);
    SafeRelease(g->srvHeap);
    SafeRelease(g->rtvHeap);
    SafeRelease(g->pso);
    SafeRelease(g->signalPso);
    SafeRelease(g->passPso);
    SafeRelease(g->root);
    delete g;
}

// Objects the GPU still uses after the wait are left alone: freeing them would crash the game.
void DropGpu(Chain* c) {
    if (c->gpu && WaitIdle(c)) FreeObjects(c->gpu);
    c->gpu = nullptr;
}

void Chain::Destroy() {
    {
        std::lock_guard<std::mutex> lock(gChainMutex);
        auto it = gChains.find(swap);
        if (it != gChains.end() && it->second == this) gChains.erase(it);
    }
    // The game has finished with the swap chain, so its queue has run our last pass too; wait briefly to be sure.
    DropGpu(this);
    delete other;
    if (fence && fence->GetCompletedValue() < fenceNext) fence = nullptr;   // the queue still has to signal it
    SafeRelease(fence);
    SafeRelease(queue);
    SafeRelease(device);
    if (event) CloseHandle(event);
    delete this;
}

// The chain for a swap chain, made on first sight. fresh: the swap chain was made after Phosphor loaded (its
// color space is then the default until the game sets one). queue: the Direct3D 12 queue it was made with.
Chain* GetChain(IDXGISwapChain* swap, ID3D12CommandQueue* queue = nullptr, bool fresh = false) {
    {
        std::lock_guard<std::mutex> lock(gChainMutex);
        auto it = gChains.find(swap);
        if (it != gChains.end()) {
            Chain* c = it->second;
            if (queue && c->api == Api::D3D12 && !c->queue) {
                queue->AddRef();
                c->queue = queue;
            }
            return c;
        }
    }
    auto* c = new Chain();
    c->swap = swap;
    c->color.known = fresh;
    ID3D12Device* device = nullptr;
    if (VulkanLayerDraws()) {
        // A Vulkan game with Phosphor's layer: its driver may present through DXGI underneath. The layer already
        // filters it, so this swap chain is left alone (no double filter).
        static bool logged = false;
        if (!logged) Log("The Vulkan layer is active in this game; DXGI swap chains are left alone.");
        logged = true;
    } else if (SUCCEEDED(swap->GetDevice(__uuidof(ID3D12Device), (void**)&device)) && device) {
        c->api = Api::D3D12;
        c->device = device;
    } else if (queue) {
        // Some runtimes report the queue as the swap chain's device.
        if (SUCCEEDED(queue->GetDevice(__uuidof(ID3D12Device), (void**)&device)) && device) {
            c->api = Api::D3D12;
            c->device = device;
        }
    }
    if (c->api == Api::None && !VulkanLayerDraws()) {
        IUnknown* unknown = nullptr;
        if (SUCCEEDED(swap->GetDevice(__uuidof(IUnknown), (void**)&unknown)) && unknown) {
            // Some runtimes hand out the queue rather than the device.
            ID3D12CommandQueue* q = nullptr;
            if (SUCCEEDED(unknown->QueryInterface(__uuidof(ID3D12CommandQueue), (void**)&q)) && q) {
                if (SUCCEEDED(q->GetDevice(__uuidof(ID3D12Device), (void**)&device)) && device) {
                    c->api = Api::D3D12;
                    c->device = device;
                    if (!queue) {   // the exact queue: better than guessing; keeps the reference
                        c->queue = q;
                        q = nullptr;
                    }
                }
                SafeRelease(q);
            } else {
                // A Direct3D 10 device may also answer as Direct3D 11. Under Wine that works, so tests ask for the
                // Direct3D 10 pass there (PHOSPHOR_TEST_D3D10_FIRST=1); on Windows NewD3D11Backend turns it down.
                const bool tenFirst = GetEnvironmentVariableW(L"PHOSPHOR_TEST_D3D10_FIRST", nullptr, 0) > 0;
                if (tenFirst && (c->other = NewD3D10Backend(unknown))) c->api = Api::D3D10;
                else if ((c->other = NewD3D11Backend(unknown))) c->api = Api::D3D11;
                else if ((c->other = NewD3D10Backend(unknown))) c->api = Api::D3D10;
            }
            unknown->Release();
        }
    }
    if (c->api == Api::D3D12 && queue && !c->queue) {
        queue->AddRef();
        c->queue = queue;
    }
    if (c->api == Api::D3D12) c->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    {
        std::lock_guard<std::mutex> lock(gChainMutex);
        gChains[swap] = c;
    }
    // Ties our lifetime to the swap chain's: DXGI releases us when the swap chain is destroyed.
    const HRESULT hr = swap->SetPrivateDataInterface(kChainGuid, c);
    c->Release();   // the swap chain holds the only reference now; if attaching failed, c is gone
    if (FAILED(hr)) {
        static bool logged = false;
        if (!logged) Log("Could not attach to a swap chain (0x%08lx); it is left alone.", (unsigned long)hr);
        logged = true;
        return nullptr;
    }
    return c;
}

// ---------------------------------------------------------------- Direct3D 12 pass

bool BuildObjects(Chain* c, Objects* g) {
    ID3D12Device* dev = c->device;
    HRESULT hr;

    // Root signature: the larger pass's constants (signal.frag's or crt.frag's parameters) at b0, one texture at t0, a linear clamp sampler at s0.
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 1;
    range.BaseShaderRegister = 0;
    range.OffsetInDescriptorsFromTableStart = 0;
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.Num32BitValues = (UINT)std::max(sizeof(rt::SignalParams), sizeof(rt::CrtParams)) / 4;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = 0.0f;
    sampler.ShaderRegister = 0;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = 2;
    rsd.pParameters = params;
    rsd.NumStaticSamplers = 1;
    rsd.pStaticSamplers = &sampler;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_DENY_VERTEX_SHADER_ROOT_ACCESS | D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
                D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
                D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;
    using SerializeFn = HRESULT(WINAPI*)(const D3D12_ROOT_SIGNATURE_DESC*, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob**, ID3DBlob**);
    auto serialize = (SerializeFn)GetProcAddress(GetModuleHandleW(L"d3d12.dll"),
                                                                       "D3D12SerializeRootSignature");
    if (!serialize) return false;
    ID3DBlob* blob = nullptr;
    ID3DBlob* error = nullptr;
    hr = serialize(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error);
    if (error) error->Release();
    if (FAILED(hr) || !blob) return false;
    hr = dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature),
                                  (void**)&g->root);
    blob->Release();
    if (FAILED(hr)) return false;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = g->root;
    pd.VS = {gVsBlob.data(), gVsBlob.size()};
    pd.PS = {gPsBlob.data(), gPsBlob.size()};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = g->outFormat;
    pd.SampleDesc.Count = 1;
    hr = dev->CreateGraphicsPipelineState(&pd, __uuidof(ID3D12PipelineState), (void**)&g->pso);
    if (FAILED(hr)) {
        Log("Direct3D 12: pipeline not created (0x%08lx).", (unsigned long)hr);
        return false;
    }
    if (g->hdr) {
        static std::vector<char> passBlob;
        static int compiled = 0;   // 0 not tried, 1 ready, -1 failed
        if (compiled == 0)
            compiled = CompileHlsl(kPassThroughHlsl, sizeof(kPassThroughHlsl) - 1, "ps_5_0", passBlob, "Direct3D 12") ? 1 : -1;
        if (compiled < 0) return false;
        pd.PS = {passBlob.data(), passBlob.size()};
        hr = dev->CreateGraphicsPipelineState(&pd, __uuidof(ID3D12PipelineState), (void**)&g->passPso);
        if (FAILED(hr)) {
            Log("Direct3D 12: HDR pass-through pipeline not created (0x%08lx).", (unsigned long)hr);
            return false;
        }
    }
    pd.PS = {gSignalPsBlob.data(), gSignalPsBlob.size()};
    pd.RTVFormats[0] = kSignalFormat;
    hr = dev->CreateGraphicsPipelineState(&pd, __uuidof(ID3D12PipelineState), (void**)&g->signalPso);
    if (FAILED(hr)) {
        Log("Direct3D 12: signal pipeline not created (0x%08lx).", (unsigned long)hr);
        return false;
    }

    // Descriptors: back buffer i and signal texture i (RTVs); copy i and signal texture i (SRVs), at i and count + i.
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 2 * g->count;
    if (FAILED(dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void**)&g->rtvHeap))) return false;
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = 3 * g->count;   // + the game's picture for HDR output's pass-through, at 2 * count + i
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void**)&g->srvHeap))) return false;
    g->rtvStep = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    g->srvStep = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    // Timestamps around the pass: the cost shown in the app and logged.
    if (c->tickMs > 0.0) {
        D3D12_QUERY_HEAP_DESC qd{};
        qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        qd.Count = 2 * g->count;
        if (SUCCEEDED(dev->CreateQueryHeap(&qd, __uuidof(ID3D12QueryHeap), (void**)&g->queries))) {
            D3D12_HEAP_PROPERTIES hp{};
            hp.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC bd{};
            bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            bd.Width = sizeof(UINT64) * 2 * g->count;
            bd.Height = 1;
            bd.DepthOrArraySize = 1;
            bd.MipLevels = 1;
            bd.SampleDesc.Count = 1;
            bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            void* mapped = nullptr;
            if (SUCCEEDED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                       __uuidof(ID3D12Resource), (void**)&g->readback)) &&
                SUCCEEDED(g->readback->Map(0, nullptr, &mapped)))
                g->readbackData = (const UINT64*)mapped;
            else
                SafeRelease(g->queries);
        }
    }

    g->slots.resize(g->count);
    D3D12_CPU_DESCRIPTOR_HANDLE srv = g->srvHeap->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < g->count; ++i) {
        Slot& s = g->slots[i];
        // Each back buffer has its own copy of the frame, so frames in flight never share one.
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td{};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = g->width;
        td.Height = g->height;
        td.DepthOrArraySize = 1;
        td.MipLevels = 1;
        td.Format = g->copyFormat;
        td.SampleDesc.Count = 1;
        if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                __uuidof(ID3D12Resource), (void**)&s.copy)))
            return false;
        s.copyState = D3D12_RESOURCE_STATE_COPY_DEST;
        D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = g->viewFormat;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2D.MipLevels = 1;
        dev->CreateShaderResourceView(s.copy, &sv, D3D12_CPU_DESCRIPTOR_HANDLE{srv.ptr + (SIZE_T)i * g->srvStep});
        // This back buffer's signal texture.
        td.Width = rt::kSignalTexW;
        td.Height = rt::kSignalTexH;
        td.Format = kSignalFormat;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                                                __uuidof(ID3D12Resource), (void**)&s.signal)))
            return false;
        s.signalState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        sv.Format = kSignalFormat;
        dev->CreateShaderResourceView(s.signal, &sv,
                                      D3D12_CPU_DESCRIPTOR_HANDLE{srv.ptr + (SIZE_T)(g->count + i) * g->srvStep});
        D3D12_RENDER_TARGET_VIEW_DESC srv2{};
        srv2.Format = kSignalFormat;
        srv2.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        dev->CreateRenderTargetView(s.signal, &srv2,
                                    D3D12_CPU_DESCRIPTOR_HANDLE{g->rtvHeap->GetCPUDescriptorHandleForHeapStart().ptr +
                                                                (SIZE_T)(g->count + i) * g->rtvStep});
        if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
                                               (void**)&s.allocator)))
            return false;
        if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.allocator, nullptr,
                                          __uuidof(ID3D12GraphicsCommandList), (void**)&s.list)))
            return false;
        s.list->Close();
    }
    Log("Direct3D 12 swap chain %ux%u ready (format %d, %u buffers, %s%s).", g->width, g->height, (int)g->format, g->count,
        g->srgbViews ? "sRGB views" : "encoded by the shader", g->hdr ? ", HDR output" : "");
    return true;
}

// What the filter does with a back buffer format. false: not supported (HDR, or a format it doesn't handle).
bool PlanFormats(Chain* c, DXGI_FORMAT f, Objects* g) {
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        g->copyFormat = DXGI_FORMAT_R8G8B8A8_TYPELESS;
        g->viewFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        g->srgbViews = true;
        return true;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        g->copyFormat = DXGI_FORMAT_B8G8R8A8_TYPELESS;
        g->viewFormat = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        g->srgbViews = true;
        return true;
    case DXGI_FORMAT_R10G10B10A2_UNORM: {
        bool shaderSrgb;
        if (!PlanFormat(f, c->color, shaderSrgb)) return false;
        g->copyFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
        g->viewFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
        g->srgbViews = false;
        return true;
    }
    case DXGI_FORMAT_R16G16B16A16_FLOAT: {
        bool shaderSrgb;
        if (!PlanFormat(f, c->color, shaderSrgb)) return false;
        g->copyFormat = g->viewFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
        g->srgbViews = false;
        return true;
    }
    default:
        return false;
    }
}

void Barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    list->ResourceBarrier(1, &b);
}

// ---------------------------------------------------------------- the pass

bool HookQueues(ID3D12Device* device);

ID3D12CommandQueue* QueueAt(IDXGISwapChain* swap, size_t offset) {
    ID3D12CommandQueue* q = nullptr;
    SIZE_T got = 0;   // ReadProcessMemory: another tool's swap chain may be smaller than Windows' own
    return ReadProcessMemory(GetCurrentProcess(), (const char*)swap + offset, &q, sizeof(q), &got) && got == sizeof(q) ? q : nullptr;
}

// Presents to wait for a sure answer before taking the queue used last.
constexpr int kQueueWaits = 60;

// Picks the queue for a swap chain made before Phosphor loaded. A game may draw on several direct queues, and drawing on
// the back buffer from another one than the swap chain's own removes the graphics device on Windows (0.54.1).
bool FindQueue(Chain* c) {
    if (c->queue) return true;
    if (!c->queuesHooked) {
        c->queuesHooked = true;
        if (HookQueues(c->device)) EnableHooks();
    }
    ID3D12CommandQueue* q = nullptr;
    const char* how = "the one its swap chain holds";
    if (const size_t offset = gQueueOffset.load()) {
        ID3D12CommandQueue* held = QueueAt(c->swap, offset);
        for (const auto& seen : gDirectQueues)
            if (held && seen.load(std::memory_order_acquire) == held) q = held;
    }
    if (!q && ++c->queueWaits > (gQueueOffset.load() ? kQueueWaits / 2 : 1)) {
        q = tLastDirectQueue;
        how = "the one the presenting thread used last";
    }
    if (!q && c->queueWaits > kQueueWaits) {
        q = gLastDirectQueue.load(std::memory_order_acquire);
        how = "the one used last";
    }
    if (!q) return false;
    ID3D12Device* d = nullptr;
    if (FAILED(q->GetDevice(__uuidof(ID3D12Device), (void**)&d)) || !d) return false;
    const bool same = d == c->device;
    d->Release();
    if (!same) return false;
    q->AddRef();
    c->queue = q;
    Log("Direct3D 12: the swap chain was made before Phosphor loaded. Its queue: %s (direct queues seen: %u).", how,
        gDirectQueueCount.load());
    return true;
}

// Where a slot's probe buffer holds the columns (kProbeLines wide) and the rows (kProbeLines high).
struct ProbeLayout {
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT cols{}, rows{};
    UINT64 size = 0;
    explicit ProbeLayout(const Objects* g) {
        auto pitch = [&](UINT pixels) { return (UINT)((pixels * PixelBytes(g->format) + 255) & ~(size_t)255); };
        cols.Footprint = {g->format, rt::kProbeLines, g->height, 1, pitch(rt::kProbeLines)};
        rows.Offset = ((UINT64)cols.Footprint.RowPitch * g->height + 511) & ~(UINT64)511;
        rows.Footprint = {g->format, g->width, rt::kProbeLines, 1, pitch(g->width)};
        size = rows.Offset + (UINT64)rows.Footprint.RowPitch * rt::kProbeLines;
    }
};

// Copies columns and rows of the back buffer (a copy source now) into the slot's probe buffer. False without memory for it.
bool TakeProbe(Chain* c, const Objects* g, Slot& s, ID3D12Resource* back) {
    const ProbeLayout at(g);
    if (!s.probe) {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC bd{};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = at.size;
        bd.Height = bd.DepthOrArraySize = bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        void* mapped = nullptr;
        if (FAILED(c->device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                      __uuidof(ID3D12Resource), (void**)&s.probe)) ||
            FAILED(s.probe->Map(0, nullptr, &mapped))) {
            SafeRelease(s.probe);
            rt::NoProbe("Direct3D 12");
            return false;
        }
        s.probeData = (const uint8_t*)mapped;
    }
    D3D12_TEXTURE_COPY_LOCATION from{}, to{};
    from.pResource = back;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    to.pResource = s.probe;
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    for (UINT i = 0; i < rt::kProbeLines; ++i) {
        const UINT x = rt::ProbeAt(i, g->width), y = rt::ProbeAt(i, g->height);
        const D3D12_BOX col{x, 0, 0, x + 1, g->height, 1}, row{0, y, 0, g->width, y + 1, 1};
        to.PlacedFootprint = at.cols;
        s.list->CopyTextureRegion(&to, i, 0, 0, &from, &col);
        to.PlacedFootprint = at.rows;
        s.list->CopyTextureRegion(&to, 0, i, 0, &from, &row);
    }
    rt::ProbeStarted("Direct3D 12");
    return true;
}

// The slot's finished probe (its fence has passed): brightness of the columns and rows -> the bar and line finders.
void ReadProbe(const Objects* g, Slot& s) {
    s.probePending = false;
    const ProbeLayout at(g);
    const size_t pixel = PixelBytes(g->format);
    static thread_local std::vector<uint8_t> cols, rows;
    cols.resize((size_t)rt::kProbeLines * g->height);
    rows.resize((size_t)rt::kProbeLines * g->width);
    for (UINT i = 0; i < rt::kProbeLines; ++i) {
        for (UINT y = 0; y < g->height; ++y)
            cols[(size_t)i * g->height + y] = PixelLevel(g->format, s.probeData + (size_t)y * at.cols.Footprint.RowPitch + i * pixel);
        const uint8_t* line = s.probeData + at.rows.Offset + (size_t)i * at.rows.Footprint.RowPitch;
        for (UINT x = 0; x < g->width; ++x) rows[(size_t)i * g->width + x] = PixelLevel(g->format, line + x * pixel);
    }
    rt::FeedProbe(g->width, g->height, cols.data(), rows.data());
}

// Returns true if it drew. passOnly (HDR output with the filter off): the game's picture is drawn into the real
// back buffer unfiltered.
bool RunPass(Chain* c, bool passOnly = false) {
    IDXGISwapChain3* swap3 = nullptr;
    if (FAILED(c->swap->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&swap3)) || !swap3) return false;
    const UINT index = swap3->GetCurrentBackBufferIndex();
    swap3->Release();

    ID3D12Resource* back = nullptr;
    if (FAILED(c->swap->GetBuffer(index, __uuidof(ID3D12Resource), (void**)&back)) || !back) return false;
    struct BackRef {
        ID3D12Resource*& r;
        ~BackRef() { SafeRelease(r); }   // borrowed for this frame only
    } backRef{back};
    // HDR output: GetBuffer above gave the game's stand-in; the passes draw into the real 16-bit float buffer.
    ID3D12Resource* real = nullptr;
    ID3D12Resource* standIn = nullptr;
    hdr::Output hdrOut;
    const bool toHdr = hdr::Target(c->swap, index, __uuidof(ID3D12Resource), (void**)&real, (void**)&standIn, &hdrOut);
    SafeRelease(standIn);
    BackRef realRef{real};
    if (passOnly && !toHdr) return false;

    const D3D12_RESOURCE_DESC desc = back->GetDesc();
    DXGI_SWAP_CHAIN_DESC scd{};
    c->swap->GetDesc(&scd);
    Objects* g = c->gpu;
    if (g && (g->width != desc.Width || g->height != desc.Height || g->format != desc.Format || g->count != scd.BufferCount ||
              g->hdr != toHdr)) {
        // ResizeBuffers changed the swap chain: our last pass has run (the game waited for its queue first).
        DropGpu(c);
        g = nullptr;
    }
    if (!g) {
        if (!(desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) || desc.SampleDesc.Count != 1) {
            rt::SetOutput(2);
            return false;
        }
        g = new Objects();
        g->width = (UINT)desc.Width;
        g->height = desc.Height;
        g->format = desc.Format;
        g->count = scd.BufferCount;
        g->hdr = toHdr;
        if (!PlanFormats(c, desc.Format, g)) {
            if (!c->loggedUnsupported)
                Log("Direct3D 12 swap chain not filtered (format %d): HDR that isn't filtered, or an unusual format.", (int)desc.Format);
            c->loggedUnsupported = true;
            delete g;
            rt::SetOutput(2);
            return false;
        }
        g->outFormat = toHdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : g->viewFormat;
        if (!BuildObjects(c, g)) {
            FreeObjects(g);
            c->failed = true;
            rt::NoteFailure(c->retry, "Direct3D 12: could not set up the filter for this swap chain");
            return false;
        }
        c->gpu = g;
    }
    if (index >= g->slots.size()) return false;
    Slot& s = g->slots[index];

    // Normally long finished: this back buffer was presented and came round again since.
    if (!WaitFor(c, s.fenceValue)) return false;
    double gpuMs = -1.0;
    if (s.timed && g->readbackData) {
        const UINT64 t0 = g->readbackData[2 * index], t1 = g->readbackData[2 * index + 1];
        if (t1 >= t0) gpuMs = (double)(t1 - t0) * c->tickMs;
    }
    if (s.probePending) ReadProbe(g, s);

    if (FAILED(s.allocator->Reset()) || FAILED(s.list->Reset(s.allocator, g->pso))) return false;
    ID3D12GraphicsCommandList* l = s.list;
    if (passOnly) {
        // The game's picture (typed view, values as the game wrote them) -> the real back buffer.
        const UINT64 srvBase = g->srvHeap->GetGPUDescriptorHandleForHeapStart().ptr;
        D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = desc.Format;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2D.MipLevels = 1;
        c->device->CreateShaderResourceView(back, &sv, D3D12_CPU_DESCRIPTOR_HANDLE{g->srvHeap->GetCPUDescriptorHandleForHeapStart().ptr +
                                                                                   (SIZE_T)(2 * g->count + index) * g->srvStep});
        D3D12_CPU_DESCRIPTOR_HANDLE prtv{g->rtvHeap->GetCPUDescriptorHandleForHeapStart().ptr + (SIZE_T)index * g->rtvStep};
        D3D12_RENDER_TARGET_VIEW_DESC prv{};
        prv.Format = g->outFormat;
        prv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        c->device->CreateRenderTargetView(real, &prv, prtv);
        Barrier(l, back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        Barrier(l, real, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        l->SetPipelineState(g->passPso);
        l->SetGraphicsRootSignature(g->root);
        ID3D12DescriptorHeap* pheaps[] = {g->srvHeap};
        l->SetDescriptorHeaps(1, pheaps);
        l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const float scale[4] = {hdrOut.paperNits / 80.0f, 0.0f, 0.0f, 0.0f};
        l->SetGraphicsRoot32BitConstants(0, 4, scale, 0);
        l->SetGraphicsRootDescriptorTable(1, D3D12_GPU_DESCRIPTOR_HANDLE{srvBase + (UINT64)(2 * g->count + index) * g->srvStep});
        D3D12_VIEWPORT pvp{0.0f, 0.0f, (float)g->width, (float)g->height, 0.0f, 1.0f};
        D3D12_RECT psc{0, 0, (LONG)g->width, (LONG)g->height};
        l->RSSetViewports(1, &pvp);
        l->RSSetScissorRects(1, &psc);
        l->OMSetRenderTargets(1, &prtv, FALSE, nullptr);
        l->DrawInstanced(3, 1, 0, 0);
        Barrier(l, real, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        Barrier(l, back, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PRESENT);
        if (FAILED(l->Close())) return false;
        ID3D12CommandList* plists[] = {l};
        c->queue->ExecuteCommandLists(1, plists);
        c->queue->Signal(c->fence, ++c->fenceNext);
        s.fenceValue = c->fenceNext;
        s.timed = false;
        return true;
    }
    if (g->queries) l->EndQuery(g->queries, D3D12_QUERY_TYPE_TIMESTAMP, 2 * index);

    // Back buffer: presentable -> copy source. This slot's copy: -> copy destination.
    Barrier(l, back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    if (s.copyState != D3D12_RESOURCE_STATE_COPY_DEST) Barrier(l, s.copy, s.copyState, D3D12_RESOURCE_STATE_COPY_DEST);
    l->CopyResource(s.copy, back);
    const bool probe = rt::WantProbe() && TakeProbe(c, g, s, back);
    Barrier(l, s.copy, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    s.copyState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    // The pass draws into the back buffer, or with HDR output into the real one (the game's picture goes back to
    // PRESENT as it came).
    ID3D12Resource* target = toHdr ? real : back;
    if (toHdr) {
        Barrier(l, back, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
        Barrier(l, real, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    } else {
        Barrier(l, back, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtv{g->rtvHeap->GetCPUDescriptorHandleForHeapStart().ptr + (SIZE_T)index * g->rtvStep};
    D3D12_RENDER_TARGET_VIEW_DESC rv{};
    rv.Format = g->outFormat;
    rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    c->device->CreateRenderTargetView(target, &rv, rtv);

    l->SetGraphicsRootSignature(g->root);
    ID3D12DescriptorHeap* heaps[] = {g->srvHeap};
    l->SetDescriptorHeaps(1, heaps);
    l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    rt::PassParams params = MakeSwapParams(g->viewFormat, g->width, g->height, !g->srgbViews, c->color);
    if (toHdr) rt::ApplyHdrOutput(params, hdrOut.paperNits, hdrOut.peakNits);
    const UINT64 srvBase = g->srvHeap->GetGPUDescriptorHandleForHeapStart().ptr;

    // 1. Signal pass: the copy -> the first srcW x srcH texels of this slot's signal texture.
    if (s.signalState != D3D12_RESOURCE_STATE_RENDER_TARGET) Barrier(l, s.signal, s.signalState, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE srtv{g->rtvHeap->GetCPUDescriptorHandleForHeapStart().ptr + (SIZE_T)(g->count + index) * g->rtvStep};
    l->SetPipelineState(g->signalPso);
    l->SetGraphicsRoot32BitConstants(0, sizeof(params.signal) / 4, &params.signal, 0);
    l->SetGraphicsRootDescriptorTable(1, D3D12_GPU_DESCRIPTOR_HANDLE{srvBase + (UINT64)index * g->srvStep});
    D3D12_VIEWPORT svp{0.0f, 0.0f, (float)params.srcW, (float)params.srcH, 0.0f, 1.0f};
    D3D12_RECT ssc{0, 0, (LONG)params.srcW, (LONG)params.srcH};
    l->RSSetViewports(1, &svp);
    l->RSSetScissorRects(1, &ssc);
    l->OMSetRenderTargets(1, &srtv, FALSE, nullptr);
    l->DrawInstanced(3, 1, 0, 0);
    Barrier(l, s.signal, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    s.signalState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    // 2. CRT pass: the signal texture -> the back buffer.
    l->SetPipelineState(g->pso);
    l->SetGraphicsRoot32BitConstants(0, sizeof(params.crt) / 4, &params.crt, 0);
    l->SetGraphicsRootDescriptorTable(1, D3D12_GPU_DESCRIPTOR_HANDLE{srvBase + (UINT64)(g->count + index) * g->srvStep});
    D3D12_VIEWPORT vp{0.0f, 0.0f, (float)g->width, (float)g->height, 0.0f, 1.0f};
    D3D12_RECT sc{0, 0, (LONG)g->width, (LONG)g->height};
    l->RSSetViewports(1, &vp);
    l->RSSetScissorRects(1, &sc);
    l->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    l->DrawInstanced(3, 1, 0, 0);
    Barrier(l, target, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);

    if (g->queries) {
        l->EndQuery(g->queries, D3D12_QUERY_TYPE_TIMESTAMP, 2 * index + 1);
        l->ResolveQueryData(g->queries, D3D12_QUERY_TYPE_TIMESTAMP, 2 * index, 2, g->readback,
                            sizeof(UINT64) * 2 * index);
    }
    if (FAILED(l->Close())) return false;

    // On the game's queue, ahead of the present: runs after the game's frame and before it is shown.
    ID3D12CommandList* lists[] = {l};
    c->queue->ExecuteCommandLists(1, lists);
    c->queue->Signal(c->fence, ++c->fenceNext);
    s.fenceValue = c->fenceNext;
    s.timed = g->queries != nullptr;
    s.probePending = probe;
    rt::SetOutput(1);
    rt::NoteFrame(true, gpuMs);
    return true;
}

// ---------------------------------------------------------------- present

uint32_t ApiCode(Api api) {
    switch (api) {
    case Api::D3D12: return kApiD3D12;
    case Api::D3D11: return kApiD3D11;
    case Api::D3D10: return kApiD3D10;
    default: return 0;
    }
}

// The Direct3D 12 queue and fence a pass needs. False until the queue is known (or if the fence can't be made).
bool Ready12(Chain* c) {
    if (!FindQueue(c)) return false;
    if (!c->fence) {
        if (FAILED(c->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&c->fence))) {
            c->fence = nullptr;
            c->failed = true;
            rt::NoteFailure(c->retry, "Direct3D 12: could not make a fence");
            return false;
        }
        UINT64 freq = 0;
        if (SUCCEEDED(c->queue->GetTimestampFrequency(&freq)) && freq) c->tickMs = 1000.0 / (double)freq;
    }
    return true;
}

// Decides what the game's picture holds (hdr_kind.h) when something it depends on changed, and for 10-bit and float
// pictures every few seconds (Windows HDR may go on or off). The passes start over when the answer changes.
void UpdateHdrKind(Chain* c, const DXGI_SWAP_CHAIN_DESC& d, const rt::HdrSettings& hs) {
    ColorInfo& color = c->color;
    color.whiteNits = hs.white;
    const DXGI_FORMAT f = d.BufferDesc.Format;
    HdrClues clues;
    clues.pixels = f == DXGI_FORMAT_R10G10B10A2_UNORM ? PixelKind::k10Bit
                 : f == DXGI_FORMAT_R16G16B16A16_FLOAT ? PixelKind::kFloat : PixelKind::k8Bit;
    const bool mayBeHdr = clues.pixels != PixelKind::k8Bit;
    if (c->kindFormat == f && c->kindOn == hs.on && c->kindKnown == color.known && c->kindSpace == (int)color.space &&
        c->kindAnswer == hs.game && !(mayBeHdr && ++c->kindAge >= 240))
        return;
    c->kindAge = 0;
    hdr::Output screen;
    clues.displayHdr = mayBeHdr && hdr::DisplayHdrNow(d.OutputWindow, screen);
    // An 8-bit picture is SDR: from here on the color space is known, because a game that turns its HDR on sets another
    // one. Not a 10-bit one while Windows HDR is off: the game may have set HDR10 before Phosphor came.
    if (!color.known && clues.pixels == PixelKind::k8Bit) {
        color.known = true;
        color.space = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    }
    clues.known = color.known;
    clues.space = (int)color.space;
    clues.answer = hs.game;
    c->kindFormat = f;
    c->kindOn = hs.on;
    c->kindKnown = color.known;
    c->kindSpace = clues.space;
    c->kindAnswer = hs.game;
    const HdrKind kind = GameHdrKind(clues);
    const bool filter = kExperimentalBuild && hs.on && c->api != Api::D3D10;
    color.peakNits = screen.peakNits;
    if (kind == color.kind && filter == color.filterHdr) return;
    if (kind == HdrKind::kHdr10 || kind == HdrKind::kScRgb)
        Log("The game runs in its own HDR (%s); %s (display peak %.0f nits).", kind == HdrKind::kHdr10 ? "HDR10" : "scRGB",
            filter ? "filtered" : "not filtered", screen.peakNits);
    else if (kind == HdrKind::kAsk)
        Log("A 10-bit picture on an HDR screen: HDR10 or SDR can't be told apart; not filtered until the user says which.");
    color.kind = kind;
    color.filterHdr = filter;
    DropGpu(c);
    if (c->other) c->other->Reset();
    c->loggedUnsupported = false;
}

// Called from the present hooks, before the game's present goes ahead.
void OnPresent(IDXGISwapChain* swap, UINT flags) {
    if (flags & (DXGI_PRESENT_TEST | DXGI_PRESENT_DO_NOT_SEQUENCE)) return;
    if (GlRecentlyPresented()) return;   // an OpenGL driver presenting through DXGI: already filtered
    if (VulkanLayerActive()) return;
    Chain* c = GetChain(swap);
    if (!c || c->api == Api::None) return;
    rt::PollHotkeys(ApiCode(c->api));
    if (c->failed && rt::ShouldRetry(c->retry)) {
        c->failed = false;
        DropGpu(c);
        if (c->other) c->other->Reset();
    }
    // HDR output: its hooks go in once the game's switch is on; the swap chain turns HDR at its next resize
    // (hdr_output.cpp).
    const bool hdrApi = c->api == Api::D3D11 || c->api == Api::D3D12;
    const rt::HdrSettings hs = rt::CurrentHdr();
    const bool wanted = hs.on;
    if (hdrApi && wanted) hdr::Install(swap, c->api == Api::D3D12);
    const bool converted = hdrApi && hdr::Converted(swap);
    DXGI_SWAP_CHAIN_DESC d{};
    const bool described = SUCCEEDED(swap->GetDesc(&d));
    if (described) UpdateHdrKind(c, d, hs);
    const HdrKind kind = c->color.kind;
    const uint32_t state = !wanted ? phosphor::kHdrOff
                         : converted ? phosphor::kHdrActive
                         : !hdrApi ? phosphor::kHdrUnsupported
                         : kind == HdrKind::kHdr10 || kind == HdrKind::kScRgb ? phosphor::kHdrGame
                         : kind == HdrKind::kAsk ? phosphor::kHdrAsk
                         : hdr::CanConvert(d.BufferDesc.Format) ? phosphor::kHdrWaiting : phosphor::kHdrNotThisGame;
    rt::SetHdrState(state);
    if (!wanted) c->hdrNudges = 0;
    const ULONGLONG now = GetTickCount64();
    if (state == phosphor::kHdrWaiting && c->hdrNudges < 3 && now >= c->hdrNudgeAt) {
        // Most games resize their swap chain on WM_SIZE; the same size is enough for Phosphor's hook to switch it.
        RECT r{};
        if (described && d.OutputWindow && IsWindow(d.OutputWindow) && !IsIconic(d.OutputWindow) &&
            GetClientRect(d.OutputWindow, &r) && r.right > r.left && r.bottom > r.top) {   // never while minimized
            PostMessageW(d.OutputWindow, WM_SIZE, SIZE_RESTORED, MAKELPARAM(r.right - r.left, r.bottom - r.top));
            rt::Log("HDR output: asked the game to resize its swap chain (%d).", c->hdrNudges + 1);
        }
        c->hdrNudges++;
        c->hdrNudgeAt = now + 4000;
    }
    if (!rt::Enabled() || c->failed) {
        // A converted swap chain shows only what Phosphor draws into it: the game's picture, unfiltered.
        if (converted && c->api == Api::D3D11) c->other->PassThrough(swap);
        if (converted && c->api == Api::D3D12 && Ready12(c)) RunPass(c, true);
        rt::NoteFrame(false, -1.0);
        return;
    }
    if (c->api != Api::D3D12) {
        c->other->Draw(swap, c->color);
        return;
    }
    if (!Ready12(c)) {
        rt::NoteFrame(false, -1.0);   // the queue shows up with the game's next submit
        return;
    }
    if (!RunPass(c)) {
        if (converted) RunPass(c, true);   // never leave an HDR swap chain's picture empty
        rt::NoteFrame(false, -1.0);
    }
}

void OnSetColorSpace(IDXGISwapChain* swap, DXGI_COLOR_SPACE_TYPE space) {
    Chain* c = GetChain(swap);
    if (!c || (c->color.known && c->color.space == space)) return;
    c->color.space = space;
    c->color.known = true;   // UpdateHdrKind takes it from here
}

// Swap chains made after Phosphor loaded. Direct3D 12: the queue passed in is exactly the one to use.
void NoteNewSwapChain(IUnknown* deviceOrQueue, IUnknown* swap) {
    if (!deviceOrQueue || !swap) return;
    IDXGISwapChain* sc = nullptr;
    if (FAILED(swap->QueryInterface(__uuidof(IDXGISwapChain), (void**)&sc)) || !sc) return;
    ID3D12CommandQueue* q = nullptr;
    if (FAILED(deviceOrQueue->QueryInterface(__uuidof(ID3D12CommandQueue), (void**)&q))) q = nullptr;
    Chain* c = GetChain(sc, q, true);
    if (c && (c->api == Api::D3D11 || c->api == Api::D3D12) && rt::HdrOutputOn() &&
        hdr::Install(sc, c->api == Api::D3D12))
        hdr::OnNewSwapChain(sc);
    SafeRelease(q);
    sc->Release();
}

// ---------------------------------------------------------------- hooks
//
// DXGI may hand out swap chains with different code for different APIs, so each DXGI function can be hooked at up
// to three addresses. Each address gets its own detour and its own original.

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using SetColorSpace1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, DXGI_COLOR_SPACE_TYPE);
using CreateSwapChainFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateForHwndFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                     const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using CreateForCoreWindowFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, IUnknown*,
                                                           const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**);
using CreateForCompositionFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*,
                                                            IDXGIOutput*, IDXGISwapChain1**);

template <int N>
struct PresentHook {
    static inline PresentFn original = nullptr, next = nullptr;
    static HRESULT STDMETHODCALLTYPE Detour(IDXGISwapChain* swap, UINT sync, UINT flags) {
        if (tDepth == 0) OnPresent(swap, flags);
        ++tDepth;
        HRESULT hr = GoOn(original, next)(swap, sync, flags);
        if (--tDepth == 0) KeepHooks();
        return hr;
    }
};

template <int N>
struct Present1Hook {
    static inline Present1Fn original = nullptr, next = nullptr;
    static HRESULT STDMETHODCALLTYPE Detour(IDXGISwapChain1* swap, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p) {
        if (tDepth == 0) OnPresent(swap, flags);
        ++tDepth;
        HRESULT hr = GoOn(original, next)(swap, sync, flags, p);
        if (--tDepth == 0) KeepHooks();
        return hr;
    }
};

template <int N>
struct SetColorSpace1Hook {
    static inline SetColorSpace1Fn original = nullptr;
    static HRESULT STDMETHODCALLTYPE Detour(IDXGISwapChain3* swap, DXGI_COLOR_SPACE_TYPE space) {
        if (hdr::HoldColorSpace(swap, space)) {   // HDR output keeps scRGB
            OnSetColorSpace(swap, space);         // for when the game's own format comes back
            return S_OK;
        }
        HRESULT hr = original(swap, space);
        if (hdr::OwnColorSpaceCall()) return hr;
        if (SUCCEEDED(hr)) OnSetColorSpace(swap, space);
        return hr;
    }
};

template <int N>
struct CreateSwapChainHook {
    static inline CreateSwapChainFn original = nullptr;
    static HRESULT STDMETHODCALLTYPE Detour(IDXGIFactory* f, IUnknown* dev, DXGI_SWAP_CHAIN_DESC* d, IDXGISwapChain** out) {
        ++tDepth;
        HRESULT hr = original(f, dev, d, out);
        --tDepth;
        if (SUCCEEDED(hr) && out && *out && tDepth == 0) NoteNewSwapChain(dev, *out);
        return hr;
    }
};

template <int N>
struct CreateForHwndHook {
    static inline CreateForHwndFn original = nullptr;
    static HRESULT STDMETHODCALLTYPE Detour(IDXGIFactory2* f, IUnknown* dev, HWND w, const DXGI_SWAP_CHAIN_DESC1* d,
                                            const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fs, IDXGIOutput* o, IDXGISwapChain1** out) {
        ++tDepth;
        HRESULT hr = original(f, dev, w, d, fs, o, out);
        --tDepth;
        if (SUCCEEDED(hr) && out && *out && tDepth == 0) NoteNewSwapChain(dev, *out);
        return hr;
    }
};

template <int N>
struct CreateForCoreWindowHook {
    static inline CreateForCoreWindowFn original = nullptr;
    static HRESULT STDMETHODCALLTYPE Detour(IDXGIFactory2* f, IUnknown* dev, IUnknown* w, const DXGI_SWAP_CHAIN_DESC1* d,
                                            IDXGIOutput* o, IDXGISwapChain1** out) {
        ++tDepth;
        HRESULT hr = original(f, dev, w, d, o, out);
        --tDepth;
        if (SUCCEEDED(hr) && out && *out && tDepth == 0) NoteNewSwapChain(dev, *out);
        return hr;
    }
};

template <int N>
struct CreateForCompositionHook {
    static inline CreateForCompositionFn original = nullptr;
    static HRESULT STDMETHODCALLTYPE Detour(IDXGIFactory2* f, IUnknown* dev, const DXGI_SWAP_CHAIN_DESC1* d, IDXGIOutput* o,
                                            IDXGISwapChain1** out) {
        ++tDepth;
        HRESULT hr = original(f, dev, d, o, out);
        --tDepth;
        if (SUCCEEDED(hr) && out && *out && tDepth == 0) NoteNewSwapChain(dev, *out);
        return hr;
    }
};

// Hooks target with the next free detour of H. The same address twice is one hook.
template <template <int> class H>
bool HookAt(void* target, const char* name) {
    static void* targets[3] = {};
    for (void* t : targets)
        if (t == target) return true;
    for (int i = 0; i < 3; ++i) {
        if (targets[i]) continue;
        bool ok = i == 0   ? Hook(target, (void*)&H<0>::Detour, (void**)&H<0>::original, name, NextOf<H<0>>(0))
                  : i == 1 ? Hook(target, (void*)&H<1>::Detour, (void**)&H<1>::original, name, NextOf<H<1>>(0))
                           : Hook(target, (void*)&H<2>::Detour, (void**)&H<2>::original, name, NextOf<H<2>>(0));
        if (ok) targets[i] = target;
        return ok;
    }
    Log("Could not hook %s: too many versions.", name);
    return false;
}

// DXGI functions, found through a throwaway swap chain.
bool HookDxgi(IDXGISwapChain* swap, IDXGIFactory* factory) {
    // IDXGISwapChain::Present 8, IDXGISwapChain1::Present1 22, IDXGISwapChain3::SetColorSpace1 38 (37 is
    // CheckColorSpaceSupport: before 0.25 that one was hooked, so a game asking about HDR10 looked like one using it).
    // IDXGIFactory::CreateSwapChain 10, IDXGIFactory2::CreateSwapChainForHwnd 15, ForCoreWindow 16, ForComposition 24.
    if (!HookAt<PresentHook>(VTable(swap)[8], "Present")) return false;
    IDXGISwapChain1* s1 = nullptr;
    if (SUCCEEDED(swap->QueryInterface(__uuidof(IDXGISwapChain1), (void**)&s1)) && s1) {
        HookAt<Present1Hook>(VTable(s1)[22], "Present1");
        s1->Release();
    }
    IDXGISwapChain3* s3 = nullptr;
    if (SUCCEEDED(swap->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&s3)) && s3) {
        HookAt<SetColorSpace1Hook>(VTable(s3)[38], "SetColorSpace1");
        s3->Release();
    }
    if (factory) {
        HookAt<CreateSwapChainHook>(VTable(factory)[10], "CreateSwapChain");
        IDXGIFactory2* f2 = nullptr;
        if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory2), (void**)&f2)) && f2) {
            void** fv = VTable(f2);
            HookAt<CreateForHwndHook>(fv[15], "CreateSwapChainForHwnd");
            HookAt<CreateForCoreWindowHook>(fv[16], "CreateSwapChainForCoreWindow");
            HookAt<CreateForCompositionHook>(fv[24], "CreateSwapChainForComposition");
            f2->Release();
        }
    }
    return true;
}

using ExecuteFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);

void NoteDirectQueue(ID3D12CommandQueue* q) {
    tLastDirectQueue = q;
    gLastDirectQueue.store(q, std::memory_order_release);
    for (const auto& seen : gDirectQueues)
        if (seen.load(std::memory_order_acquire) == q) return;
    gDirectQueues[gDirectQueueCount.fetch_add(1) % std::size(gDirectQueues)].store(q, std::memory_order_release);
}

template <int N>
struct ExecuteHook {
    static inline ExecuteFn original = nullptr;
    static void STDMETHODCALLTYPE Detour(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* lists) {
        if (q != tLastQueue) {
            tLastQueue = q;
            if (q->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) NoteDirectQueue(q);
        }
        original(q, n, lists);
    }
};

// Watches what the device's queues submit, through a throwaway queue. A game can bring a Direct3D 12 runtime of its own
// (D3D12Core.dll) and make its device there, as Godot games can: its queues then run other code than those of the
// device Phosphor makes, so each game device's code is hooked too.
bool HookQueues(ID3D12Device* device) {
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12CommandQueue* queue = nullptr;
    if (FAILED(device->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&queue)) || !queue) return false;
    const bool ok = HookAt<ExecuteHook>(VTable(queue)[10], "ExecuteCommandLists");
    queue->Release();
    return ok;
}

struct ProbeWindow {
    HWND hwnd = nullptr;
    const wchar_t* cls = L"PhosphorDxProbe";
    ProbeWindow() {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = gModule;
        wc.lpszClassName = cls;
        RegisterClassW(&wc);
        hwnd = CreateWindowExW(0, cls, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, gModule, nullptr);
    }
    ~ProbeWindow() {
        if (hwnd) DestroyWindow(hwnd);
        UnregisterClassW(cls, gModule);
    }
};

IDXGIFactory* NewFactory() {
    using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    auto create = dxgi ? (CreateFactoryFn)GetProcAddress(dxgi, "CreateDXGIFactory1") : nullptr;
    IDXGIFactory* f = nullptr;
    if (!create || FAILED(create(__uuidof(IDXGIFactory), (void**)&f))) return nullptr;
    return f;
}

// Direct3D 12: a throwaway device, queue and swap chain on a hidden window.
bool InstallD3D12Hooks() {
    if (!CompileD3D12Shaders()) return false;
    HMODULE d3d12 = GetModuleHandleW(L"d3d12.dll");
    auto createDevice = d3d12 ? (PFN_D3D12_CREATE_DEVICE)GetProcAddress(d3d12, "D3D12CreateDevice") : nullptr;
    if (!createDevice) return false;
    ProbeWindow window;
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    IDXGIFactory* factory = nullptr;
    IDXGIFactory2* factory2 = nullptr;
    IDXGISwapChain1* swap = nullptr;
    bool ok = false;
    // The device before the factory, released after it: Wine's DXGI otherwise unloads its Vulkan driver while the
    // device still uses it.
    if (window.hwnd && SUCCEEDED(createDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void**)&device)) &&
        device && (factory = NewFactory()) &&
        SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory2), (void**)&factory2))) {
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (SUCCEEDED(device->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&queue))) {
            DXGI_SWAP_CHAIN_DESC1 sd{};
            sd.Width = 64;
            sd.Height = 64;
            sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            sd.SampleDesc.Count = 1;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.BufferCount = 2;
            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            ok = SUCCEEDED(factory2->CreateSwapChainForHwnd(queue, window.hwnd, &sd, nullptr, nullptr, &swap)) && swap;
        }
    }
    if (ok) {
        for (size_t at = sizeof(void*); at < 0x600 && !gQueueOffset.load(); at += sizeof(void*))
            if (QueueAt(swap, at) == queue) gQueueOffset.store(at);
        ok = HookQueues(device) && HookDxgi(swap, factory);
    } else {
        Log("Direct3D 12: could not create a probe swap chain; the filter stays off.");
    }
    SafeRelease(swap);
    SafeRelease(factory2);
    SafeRelease(factory);
    SafeRelease(queue);
    SafeRelease(device);
    return ok;
}

// Direct3D 11 and 10 (both use the same DXGI swap chains): a throwaway Direct3D 11 device and swap chain.
bool InstallD3D11Hooks() {
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    auto create = d3d11 ? (PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN)GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain")
                        : nullptr;
    if (!create) return false;
    ProbeWindow window;
    if (!window.hwnd) return false;
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferDesc.Width = 64;
    sd.BufferDesc.Height = 64;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 1;
    sd.OutputWindow = window.hwnd;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    IDXGISwapChain* swap = nullptr;
    ID3D11Device* device = nullptr;
    HRESULT hr = E_FAIL;
    for (D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        hr = create(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &swap, &device, nullptr, nullptr);
        if (SUCCEEDED(hr) && swap) break;
    }
    bool ok = false;
    if (SUCCEEDED(hr) && swap) {
        IDXGIFactory* factory = NewFactory();
        ok = HookDxgi(swap, factory);
        SafeRelease(factory);
    } else {
        Log("Direct3D 11: could not create a probe swap chain (0x%08lx); the filter stays off.", (unsigned long)hr);
    }
    SafeRelease(swap);
    SafeRelease(device);
    return ok;
}

// ---------------------------------------------------------------- start-up

enum Which : int { kWhichD3D12 = 0, kWhichD3D11 = 1, kWhichOpenGL = 2, kWhichD3D9 = 3, kWhichCount = 4 };
const wchar_t* const kWhichName[] = {L"Direct3D 12", L"Direct3D 11/10", L"OpenGL", L"Direct3D 9"};

std::mutex gStartMutex;
bool gHookLibrary = false;
bool gDone[kWhichCount] = {};

// Installs the hooks for one API, once. Runs on a thread of its own, never under the loader lock.
DWORD WINAPI Start(LPVOID param) {
    const int which = (int)(INT_PTR)param;
    std::lock_guard<std::mutex> lock(gStartMutex);
    if (gDone[which]) return 0;
    gDone[which] = true;
    if (!gHookLibrary) {
        rt::EnsureSettings();
        const MH_STATUS st = MH_Initialize();
        if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) {
            Log("Hook library failed to start (MinHook %d).", (int)st);
            return 0;
        }
        gHookLibrary = true;
    }
    bool ok = false;
    switch (which) {
    case kWhichD3D12: ok = InstallD3D12Hooks(); break;
    case kWhichD3D11: ok = InstallD3D11Hooks(); break;
    case kWhichOpenGL:
        // Wine draws Direct3D 9 with OpenGL on a thread of its own, out of sight of the Direct3D 9 hooks. Tests
        // (PHOSPHOR_TEST_NO_GL=1) leave OpenGL alone there so the Direct3D 9 pass runs. Windows never does this.
        ok = GetEnvironmentVariableW(L"PHOSPHOR_TEST_NO_GL", nullptr, 0) == 0 && InstallGlHooks();
        break;
    case kWhichD3D9: ok = InstallD3D9Hooks(); break;
    }
    if (ok && EnableHooks())
        Log("Phosphor %s loaded for %ls. Filter %s.", PHOSPHOR_VERSION_STRING, kWhichName[which],
            rt::Enabled() ? "on" : "off");
    return 0;
}

// Which API a just-loaded module belongs to, or -1.
int WhichFor(const wchar_t* name, size_t len) {
    struct Entry { const wchar_t* name; int which; };
    static const Entry kEntries[] = {
        {L"d3d12.dll", kWhichD3D12}, {L"d3d11.dll", kWhichD3D11}, {L"d3d10.dll", kWhichD3D11},
        {L"d3d10_1.dll", kWhichD3D11}, {L"opengl32.dll", kWhichOpenGL}, {L"d3d9.dll", kWhichD3D9},
    };
    for (const Entry& e : kEntries)
        if (wcslen(e.name) == len && _wcsnicmp(name, e.name, len) == 0) return e.which;
    return -1;
}

void StartOnThread(int which) {
    if (HANDLE t = CreateThread(nullptr, 0, Start, (LPVOID)(INT_PTR)which, 0, nullptr)) CloseHandle(t);
}

// Waiting for the graphics API: the loader tells us when a DLL loads, so no polling.
struct UnicodeStr {
    USHORT Length, MaximumLength;
    PWSTR Buffer;
};
struct DllNotificationData {
    ULONG Flags;
    const UnicodeStr* FullDllName;
    const UnicodeStr* BaseDllName;
    PVOID DllBase;
    ULONG SizeOfImage;
};
using DllNotificationFn = VOID(CALLBACK*)(ULONG reason, const DllNotificationData* data, PVOID context);
using RegisterFn = LONG(NTAPI*)(ULONG flags, DllNotificationFn fn, PVOID context, PVOID* cookie);
PVOID gCookie = nullptr;

VOID CALLBACK OnDllLoaded(ULONG reason, const DllNotificationData* data, PVOID) {
    if (reason != 1 || !data || !data->BaseDllName || !data->BaseDllName->Buffer) return;   // 1 = loaded
    const int which = WhichFor(data->BaseDllName->Buffer, data->BaseDllName->Length / sizeof(wchar_t));
    // The loader lock is held here: start the work on a thread, which runs once the load has finished.
    if (which >= 0) StartOnThread(which);
}

void StartLoaded() {
    for (const wchar_t* name : {L"d3d12.dll", L"d3d11.dll", L"d3d10.dll", L"d3d10_1.dll", L"opengl32.dll", L"d3d9.dll"})
        if (GetModuleHandleW(name)) Start((LPVOID)(INT_PTR)WhichFor(name, wcslen(name)));
}

// For phosphor.log when no picture has come by: which graphics DLLs the game uses, and whether they are Windows' own
// (ReShade, DXVK and others put theirs in the game's folder).
void LogNoFrames() {
    wchar_t windows[MAX_PATH] = {};
    const UINT n = GetWindowsDirectoryW(windows, MAX_PATH);
    std::string found;
    HMODULE mods[1024];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &bytes)) return;
    for (DWORD i = 0; i < std::min<DWORD>(bytes, sizeof(mods)) / sizeof(HMODULE); ++i) {
        wchar_t path[MAX_PATH] = {};
        if (!GetModuleFileNameW(mods[i], path, MAX_PATH)) continue;
        const wchar_t* slash = wcsrchr(path, L'\\');
        const wchar_t* name = slash ? slash + 1 : path;
        for (const wchar_t* known : {L"d3d12.dll", L"d3d11.dll", L"d3d10.dll", L"d3d10_1.dll", L"d3d9.dll", L"d3d8.dll", L"ddraw.dll",
                                     L"dxgi.dll", L"opengl32.dll", L"vulkan-1.dll", L"phosphor_layer.dll", L"libEGL.dll"}) {
            if (_wcsicmp(name, known)) continue;
            char item[80];
            std::snprintf(item, sizeof(item), "%s%ls%s", found.empty() ? "" : ", ", known,
                          n && _wcsnicmp(path, windows, n) == 0 ? "" : " (not Windows' own)");
            found += item;
        }
    }
    Log("No picture from this game yet. Graphics files in it: %s.", found.empty() ? "none" : found.c_str());
}

DWORD WINAPI Attach(LPVOID) {
    StartLoaded();
    auto reg = (RegisterFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification");
    if (reg && reg(0, OnDllLoaded, nullptr, &gCookie) == 0) StartLoaded();   // anything that loaded in between
    for (int second = 1;; ++second) {
        Sleep(1000);
        WatchHooks();
        if (second == 15 && !rt::FramesSeen() && !VulkanLayerDraws()) LogNoFrames();
    }
}

}  // namespace

void hdr::WaitForPasses(IDXGISwapChain* swap) {
    Chain* c = nullptr;
    {
        std::lock_guard<std::mutex> lock(gChainMutex);
        if (const auto it = gChains.find(swap); it != gChains.end()) c = it->second;
    }
    if (c) WaitIdle(c);
}
}  // namespace phosphor::dx

extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        phosphor::dx::gModule = instance;
        DisableThreadLibraryCalls(instance);
        // Pin the DLL: hooks point into it, so it must never unload.
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCWSTR)&DllMain, &self);
        if (HANDLE t = CreateThread(nullptr, 0, phosphor::dx::Attach, nullptr, 0, nullptr)) CloseHandle(t);
    }
    return TRUE;
}
