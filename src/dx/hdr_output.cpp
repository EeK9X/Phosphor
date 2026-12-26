// HDR output for SDR Direct3D 11 and 12 games (0.25 and 0.27).
//
// With "HDR" on, Phosphor makes the game's swap chain 16-bit float (scRGB) the next time the
// game creates or resizes it (Phosphor joins games after their window is up, too late to change a swap chain in
// use: a resolution or window mode change, or Alt+Enter twice, is the first safe moment). The game keeps drawing
// into an 8-bit picture of its own format, a stand-in Phosphor gives it in place of the real back buffer, and on
// every present Phosphor's CRT pass draws that picture into the real one with the display's HDR headroom, so the
// mask and scanlines no longer have to dim the picture (crt.frag, rt::ApplyHdrOutput). With the filter off the
// picture is copied over unchanged at Windows' SDR content brightness.
//
// It never stacks with another HDR conversion: swap chains Flatline made HDR (its private data key), games with
// RenoDX, Luma, Special K or the AutoHDR add-on loaded, games that make HDR or 10-bit pictures themselves, and
// Vulkan translations are left alone. Turning the switch off puts the game's own format back at the next resize.
//
// The game sees its own format everywhere: the swap chain's GetDesc, the stand-ins' GetDesc, and views made with
// no format or the typeless one (a game may view its back buffer as UNORM or UNORM_SRGB, so the stand-ins are
// typeless and the views get the typed format). Direct3D 11 games get one stand-in (they only see buffer 0),
// Direct3D 12 games one per back buffer, made in the PRESENT state the game expects.

#include "dx_common.h"

#include <d3d11_1.h>
#include <d3d12.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <mutex>
#include <string>
#include <vector>

#include "MinHook.h"

#include "hdr_output.h"
namespace phosphor::dx::hdr {
namespace {

constexpr DXGI_FORMAT kHdrFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
// Flatline's key for the swap chains its SDR to HDR converted (Flatline's src/pacer/sdr_hdr.cpp, kChainKey).
constexpr GUID kFlatlineKey{0x6b3f2c1e, 0x7a44, 0x4c2b, {0x9e, 0x61, 0x0f, 0x1a, 0x3d, 0x5c, 0x8b, 0x72}};
// Phosphor's own key: holds the chain record, so it goes when the swap chain goes.
constexpr GUID kPhosphorKey{0x9d2e7a41, 0x3c5b, 0x4f18, {0xa6, 0x0d, 0x71, 0x2b, 0xe4, 0x95, 0x3f, 0xc8}};
constexpr GUID kIidTexture2D1{0x51218251, 0x1e33, 0x4617, {0x9c, 0xcb, 0x4d, 0x3a, 0x43, 0x67, 0xe7, 0xbb}};   // ID3D11Texture2D1
constexpr GUID kIidResource2{0xbe36ec3b, 0xea85, 0x4aeb, {0xa4, 0x5a, 0xe9, 0xd7, 0x64, 0x04, 0xa4, 0x95}};    // ID3D12Resource2
constexpr int kMaxChains = 8;
constexpr int kMaxBuffers = 8;   // back buffers per swap chain (DXGI allows up to 16; games use 2 to 4)

// > 0 inside Phosphor's own calls to the swap chain: the hooks below then pass everything straight through.
thread_local int tOwn = 0;

struct Chain {
    IDXGISwapChain* swap = nullptr;   // not held: the swap chain holds this record through its private data
    bool d3d12 = false;
    UINT count = 0;                   // stand-ins: 1 for Direct3D 11 (the game sees buffer 0), the buffer count for 12
    IUnknown* standIns[kMaxBuffers] = {};   // ID3D11Texture2D or ID3D12Resource, held
    DXGI_FORMAT typed = DXGI_FORMAT_UNKNOWN, typeless = DXGI_FORMAT_UNKNOWN;
    Output out;
    DXGI_COLOR_SPACE_TYPE gameSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;   // the last one the game asked for
};

SRWLOCK gLock = SRWLOCK_INIT;
Chain gChains[kMaxChains];
std::atomic<void*> gStandIns[kMaxChains * kMaxBuffers];   // lock-free checks from the view hooks

Chain* FindLocked(const void* swap) {
    for (Chain& c : gChains)
        if (c.swap && c.swap == swap) return &c;
    return nullptr;
}

bool Typeless8Bit(DXGI_FORMAT format, DXGI_FORMAT& typeless) {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM: typeless = DXGI_FORMAT_R8G8B8A8_TYPELESS; return true;
    case DXGI_FORMAT_B8G8R8A8_UNORM: typeless = DXGI_FORMAT_B8G8R8A8_TYPELESS; return true;
    default: return false;
    }
}

// The typed format for a stand-in, or UNKNOWN when `resource` isn't one.
DXGI_FORMAT StandInFormat(const void* resource) {
    if (!resource) return DXGI_FORMAT_UNKNOWN;
    for (int i = 0; i < kMaxChains * kMaxBuffers; ++i) {
        if (gStandIns[i].load(std::memory_order_acquire) != resource) continue;
        AcquireSRWLockShared(&gLock);
        const Chain& c = gChains[i / kMaxBuffers];
        const DXGI_FORMAT f = c.standIns[i % kMaxBuffers] == resource ? c.typed : DXGI_FORMAT_UNKNOWN;
        ReleaseSRWLockShared(&gLock);
        return f;
    }
    return DXGI_FORMAT_UNKNOWN;
}

std::atomic<int>& StandInCount();

void DropLocked(Chain& c) {
    StandInCount().fetch_sub((int)c.count);
    const int base = (int)(&c - gChains) * kMaxBuffers;
    for (int i = 0; i < kMaxBuffers; ++i) {
        gStandIns[base + i].store(nullptr, std::memory_order_release);
        SafeRelease(c.standIns[i]);
    }
    c.count = 0;
}

void Forget(IDXGISwapChain* swap) {
    WaitForPasses(swap);
    AcquireSRWLockExclusive(&gLock);
    for (Chain& c : gChains) {
        if (c.swap != swap) continue;
        DropLocked(c);
        c = Chain{};
    }
    ReleaseSRWLockExclusive(&gLock);
}

// Lives in the swap chain's private data: when the swap chain goes, so does its record.
class Holder final : public IUnknown {
public:
    explicit Holder(IDXGISwapChain* swap) : swap_(swap) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown)) {
            *out = this;
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = InterlockedDecrement(&refs_);
        if (n == 0) {
            Forget(swap_);
            delete this;
        }
        return (ULONG)n;
    }

private:
    IDXGISwapChain* swap_;
    LONG refs_ = 1;
};

// ---------------------------------------------------------------- stand-ins report the game's format
//
// Stand-ins are typeless (so the game can make _SRGB views of them, as it can of real swap chain buffers). GetDesc
// of Direct3D 11 textures and Direct3D 12 resources is hooked to put the game's format back for them. (Their vtables
// can't be swapped for copies: the runtimes check them, Wine's d3d11 among others.)

using D3D12GetDescFn = D3D12_RESOURCE_DESC*(STDMETHODCALLTYPE*)(void*, D3D12_RESOURCE_DESC*);   // MSVC struct return
using D3D11GetDescFn = void(STDMETHODCALLTYPE*)(void*, D3D11_TEXTURE2D_DESC*);
constexpr int kD3D12GetDesc = 10, kD3D12GetDesc1 = 16;   // ID3D12Resource::GetDesc, ID3D12Resource2::GetDesc1
constexpr int kD3D11GetDesc = 10, kD3D11GetDesc1 = 11;   // ID3D11Texture2D::GetDesc, ID3D11Texture2D1::GetDesc1
D3D12GetDescFn o12GetDesc = nullptr, o12GetDesc1 = nullptr;
D3D11GetDescFn o11GetDesc = nullptr, o11GetDesc1 = nullptr;
std::atomic<int> gStandInCount{0};   // nothing to look up while no swap chain is converted
std::atomic<int>& StandInCount() { return gStandInCount; }

void PatchFormat(const void* self, DXGI_FORMAT& format) {
    if (gStandInCount.load(std::memory_order_relaxed) == 0) return;
    const DXGI_FORMAT f = StandInFormat(self);
    if (f != DXGI_FORMAT_UNKNOWN) format = f;
}
D3D12_RESOURCE_DESC* STDMETHODCALLTYPE Hook12GetDesc(void* self, D3D12_RESOURCE_DESC* out) {
    o12GetDesc(self, out);
    PatchFormat(self, out->Format);
    return out;
}
D3D12_RESOURCE_DESC* STDMETHODCALLTYPE Hook12GetDesc1(void* self, D3D12_RESOURCE_DESC* out) {
    o12GetDesc1(self, out);   // D3D12_RESOURCE_DESC1 starts like D3D12_RESOURCE_DESC
    PatchFormat(self, out->Format);
    return out;
}
void STDMETHODCALLTYPE Hook11GetDesc(void* self, D3D11_TEXTURE2D_DESC* out) {
    o11GetDesc(self, out);
    if (out) PatchFormat(self, out->Format);
}
void STDMETHODCALLTYPE Hook11GetDesc1(void* self, D3D11_TEXTURE2D_DESC* out) {
    o11GetDesc1(self, out);   // D3D11_TEXTURE2D_DESC1 starts like D3D11_TEXTURE2D_DESC
    if (out) PatchFormat(self, out->Format);
}

// ---------------------------------------------------------------- the display

// Windows' SDR content brightness for a display (GDI name like \\.\DISPLAY1), in nits; 0 when unknown.
float SdrWhiteNits(const wchar_t* gdiName) {
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return 0.0f;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS)
        return 0.0f;
    for (UINT32 i = 0; i < pathCount; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = paths[i].sourceInfo.adapterId;
        source.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || _wcsicmp(source.viewGdiDeviceName, gdiName) != 0)
            continue;
        struct SdrWhiteLevel {
            DISPLAYCONFIG_DEVICE_INFO_HEADER header;
            ULONG level;   // 1000 = 80 nits
        } white{};
        white.header.type = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(11);   // DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL
        white.header.size = sizeof(white);
        white.header.adapterId = paths[i].targetInfo.adapterId;
        white.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS || white.level == 0) return 0.0f;
        return (float)(white.level / 1000.0 * 80.0);
    }
    return 0.0f;
}

// Tests under Wine (PHOSPHOR_TEST_HDR_DISPLAY=1), which has no HDR displays; Windows never sets it.
bool TestDisplay(Output& out) {
    if (GetEnvironmentVariableW(L"PHOSPHOR_TEST_HDR_DISPLAY", nullptr, 0) == 0) return false;
    out.paperNits = 203.0f;
    out.peakNits = 1000.0f;
    return true;
}

IDXGIFactory1* NewFactory() {
    using CreateFn = HRESULT(WINAPI*)(REFIID, void**);
    auto create = (CreateFn)(void*)GetProcAddress(GetModuleHandleW(L"dxgi.dll"), "CreateDXGIFactory1");
    IDXGIFactory1* fresh = nullptr;
    return create && SUCCEEDED(create(__uuidof(IDXGIFactory1), (void**)&fresh)) ? fresh : nullptr;
}

bool LookUpDisplay(IDXGIFactory1* factory, HMONITOR monitor, Output& out) {
    bool found = false, hdr = false;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT a = 0; !found && factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        IDXGIOutput* output = nullptr;
        for (UINT o = 0; !found && adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            IDXGIOutput6* output6 = nullptr;
            DXGI_OUTPUT_DESC1 desc{};
            if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), (void**)&output6)) && output6 &&
                SUCCEEDED(output6->GetDesc1(&desc)) && desc.Monitor == monitor) {
                found = true;
                hdr = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                out.peakNits = desc.MaxLuminance;
                out.paperNits = SdrWhiteNits(desc.DeviceName);
            }
            SafeRelease(output6);
            output->Release();
        }
        adapter->Release();
    }
    if (!(out.paperNits > 0.0f)) out.paperNits = 203.0f;   // the HDR reference white (ITU-R BT.2408)
    if (!(out.peakNits > 0.0f)) out.peakNits = 1000.0f;
    return found && hdr;
}

}  // namespace

// Whether the display under the swap chain's window has Windows HDR on; its peak and paper white.
// The game's own DXGI factory may still know the displays as they were before Windows HDR went on, so not that one.
bool DisplayHdr(HWND window, Output& out) {
    if (TestDisplay(out)) return true;
    IDXGIFactory1* factory = NewFactory();
    if (!factory) return false;
    const bool hdr = LookUpDisplay(factory, MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), out);
    factory->Release();
    return hdr;
}

bool DisplayHdrNow(HWND window, Output& out) {
    if (TestDisplay(out)) return true;
    static std::mutex lock;
    static IDXGIFactory1* factory = nullptr;   // kept while the screens stay as they are
    static HMONITOR seen = nullptr;
    static Output last;
    static bool hdr = false;
    std::lock_guard<std::mutex> hold(lock);
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    const bool current = factory && factory->IsCurrent();
    if (!current || monitor != seen) {
        if (!current) {
            SafeRelease(factory);
            factory = NewFactory();
            if (!factory) return false;
        }
        last = Output{};
        hdr = LookUpDisplay(factory, monitor, last);
        seen = monitor;
    }
    out = last;
    return hdr;
}

namespace {

// Another HDR conversion in the game: RenoDX, Luma, Special K or the AutoHDR add-on (by their files' names).
bool OtherHdrLoaded() {
    HMODULE mods[1024];
    DWORD bytes = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &bytes)) return false;
    const DWORD n = std::min<DWORD>(bytes / sizeof(HMODULE), 1024);
    for (DWORD i = 0; i < n; ++i) {
        wchar_t name[MAX_PATH] = {};
        if (!GetModuleBaseNameW(GetCurrentProcess(), mods[i], name, MAX_PATH)) continue;
        std::wstring s(name);
        for (auto& ch : s) ch = (wchar_t)std::towlower(ch);
        for (const wchar_t* part : {L"renodx", L"luma", L"specialk", L"autohdr"})
            if (s.find(part) != std::wstring::npos) return true;
    }
    return false;
}

bool HasPrivateInterface(IDXGISwapChain* swap, const GUID& key) {
    IUnknown* u = nullptr;
    UINT size = sizeof(u);
    if (FAILED(swap->GetPrivateData(key, &size, &u)) || !u) return false;
    u->Release();
    return true;
}


// ---------------------------------------------------------------- the device behind a swap chain

ID3D11Device* D3D11DeviceOf(IDXGISwapChain* swap) {
    ID3D11Device* d = nullptr;
    if (FAILED(swap->GetDevice(__uuidof(ID3D11Device), (void**)&d))) d = nullptr;
    return d;
}

// Direct3D 12 swap chains are made on a queue: GetDevice hands out the device or the queue, depending on the runtime.
ID3D12Device* D3D12DeviceOf(IDXGISwapChain* swap) {
    ID3D12Device* d = nullptr;
    if (SUCCEEDED(swap->GetDevice(__uuidof(ID3D12Device), (void**)&d)) && d) return d;
    IUnknown* u = nullptr;
    if (FAILED(swap->GetDevice(__uuidof(IUnknown), (void**)&u)) || !u) return nullptr;
    ID3D12CommandQueue* q = nullptr;
    if (SUCCEEDED(u->QueryInterface(__uuidof(ID3D12CommandQueue), (void**)&q)) && q) {
        if (FAILED(q->GetDevice(__uuidof(ID3D12Device), (void**)&d))) d = nullptr;
        q->Release();
    }
    u->Release();
    return d;
}

// ---------------------------------------------------------------- Phosphor's own calls to the swap chain

HRESULT RealDesc(IDXGISwapChain* swap, DXGI_SWAP_CHAIN_DESC* d) {
    ++tOwn;
    const HRESULT hr = swap->GetDesc(d);
    --tOwn;
    return hr;
}

void SetColorSpace(IDXGISwapChain* swap, DXGI_COLOR_SPACE_TYPE space) {
    IDXGISwapChain3* s3 = nullptr;
    if (FAILED(swap->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&s3)) || !s3) return;
    ++tOwn;
    s3->SetColorSpace1(space);
    --tOwn;
    s3->Release();
}

// One resize as the game asked for it (ResizeBuffers, or ResizeBuffers1 with its Direct3D 12 queues), in `format`.
struct ResizeCall {
    UINT count, width, height;
    DXGI_FORMAT format;
    UINT flags;
    bool one;
    const UINT* nodes;
    IUnknown* const* queues;
};

HRESULT RealResize(IDXGISwapChain* swap, const ResizeCall& r, DXGI_FORMAT format) {
    HRESULT hr = E_FAIL;
    ++tOwn;
    if (r.one) {
        IDXGISwapChain3* s3 = nullptr;
        if (SUCCEEDED(swap->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&s3)) && s3) {
            hr = s3->ResizeBuffers1(r.count, r.width, r.height, format, r.flags, r.nodes, r.queues);
            s3->Release();
        }
    } else {
        hr = swap->ResizeBuffers(r.count, r.width, r.height, format, r.flags);
    }
    --tOwn;
    return hr;
}

// ---------------------------------------------------------------- converting

// Whether to make this swap chain HDR now, for the game's format `format`.
bool Wanted(IDXGISwapChain* swap, DXGI_FORMAT format, Output& out) {
    if (!rt::Active() || !rt::HdrOutputOn()) return false;
    DXGI_FORMAT typeless{};
    if (!Typeless8Bit(format, typeless)) return false;   // HDR or 10-bit pictures are the game's own
    if (ID3D11Device* d11 = D3D11DeviceOf(swap)) {
        const bool level = d11->GetFeatureLevel() >= D3D_FEATURE_LEVEL_10_0;
        d11->Release();
        if (!level) return false;
    } else if (ID3D12Device* d12 = D3D12DeviceOf(swap)) {
        d12->Release();
    } else {
        return false;   // Direct3D 10 or something Phosphor doesn't know
    }
    DXGI_SWAP_CHAIN_DESC d{};
    if (FAILED(RealDesc(swap, &d))) return false;
    const bool flip = d.SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD || d.SwapEffect == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    if (!flip || d.SampleDesc.Count != 1 || (d.Flags & DXGI_SWAP_CHAIN_FLAG_GDI_COMPATIBLE) ||
        (d.BufferUsage & DXGI_USAGE_UNORDERED_ACCESS) || d.BufferCount > kMaxBuffers) {
        Log("HDR output: not this swap chain (it needs the flip model, no multisampling).");
        return false;
    }
    if (HasPrivateInterface(swap, kFlatlineKey)) {
        Log("HDR output: Flatline's SDR to HDR already runs on this swap chain; Phosphor stays SDR.");
        return false;
    }
    if (VulkanLayerActive() || OtherHdrLoaded()) {
        Log("HDR output: another HDR tool runs in this game; Phosphor stays SDR.");
        return false;
    }
    if (!DisplayHdr(d.OutputWindow, out)) {
        Log("HDR output: Windows HDR is off on this display.");
        return false;
    }
    return true;
}

// The swap chain is 16-bit float now: make the game's stand-ins.
bool MakeStandIns(IDXGISwapChain* swap, DXGI_FORMAT typed, const Output& out) {
    DXGI_FORMAT typeless{};
    if (!Typeless8Bit(typed, typeless)) return false;
    DXGI_SWAP_CHAIN_DESC d{};
    if (FAILED(RealDesc(swap, &d)) || !d.BufferDesc.Width || !d.BufferDesc.Height) return false;
    IUnknown* made[kMaxBuffers] = {};
    UINT count = 0;
    bool d3d12 = false, ok = true;
    if (ID3D11Device* d11 = D3D11DeviceOf(swap)) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = d.BufferDesc.Width;
        td.Height = d.BufferDesc.Height;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = typeless;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ID3D11Texture2D* t = nullptr;
        ok = SUCCEEDED(d11->CreateTexture2D(&td, nullptr, &t)) && t;
        if (ok) made[count++] = t;
        d11->Release();
    } else if (ID3D12Device* d12 = D3D12DeviceOf(swap)) {
        d3d12 = true;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = d.BufferDesc.Width;
        rd.Height = d.BufferDesc.Height;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = typeless;
        rd.SampleDesc.Count = 1;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        for (UINT i = 0; ok && i < d.BufferCount; ++i) {
            ID3D12Resource* r = nullptr;
            // COMMON is PRESENT: the state the game expects a back buffer in.
            ok = SUCCEEDED(d12->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                        __uuidof(ID3D12Resource), (void**)&r)) && r;
            if (ok) made[count++] = r;
        }
        d12->Release();
    } else {
        ok = false;
    }
    AcquireSRWLockExclusive(&gLock);
    Chain* slot = ok ? FindLocked(swap) : nullptr;
    for (int i = 0; ok && !slot && i < kMaxChains; ++i)
        if (!gChains[i].swap) slot = &gChains[i];
    if (slot) {
        DropLocked(*slot);
        slot->swap = swap;
        slot->d3d12 = d3d12;
        slot->typed = typed;
        slot->typeless = typeless;
        slot->out = out;
        slot->count = count;
        const int base = (int)(slot - gChains) * kMaxBuffers;
        for (UINT i = 0; i < count; ++i) {
            slot->standIns[i] = made[i];
            made[i] = nullptr;
            gStandIns[base + i].store(slot->standIns[i], std::memory_order_release);
        }
        gStandInCount.fetch_add((int)count);
    }
    ReleaseSRWLockExclusive(&gLock);
    for (IUnknown*& m : made) SafeRelease(m);   // only left on failure
    if (!slot) return false;
    if (!HasPrivateInterface(swap, kPhosphorKey)) {
        auto* holder = new Holder(swap);
        if (FAILED(swap->SetPrivateDataInterface(kPhosphorKey, holder))) {
            holder->Release();   // forgets the record
            return false;
        }
        holder->Release();   // the swap chain holds it now
    }
    return true;
}

// Drops the stand-ins before a resize. False if the game still holds one (the resize must fail, as DXGI's would).
bool DropStandIns(IDXGISwapChain* swap) {
    WaitForPasses(swap);
    AcquireSRWLockExclusive(&gLock);
    Chain* c = FindLocked(swap);
    bool ok = true;
    if (c) {
        for (UINT i = 0; ok && i < c->count; ++i) {
            c->standIns[i]->AddRef();
            ok = c->standIns[i]->Release() <= 1;
        }
        if (ok) DropLocked(*c);
    }
    ReleaseSRWLockExclusive(&gLock);
    return ok;
}

DXGI_FORMAT GameFormat(IDXGISwapChain* swap) {
    AcquireSRWLockShared(&gLock);
    const Chain* c = FindLocked(swap);
    const DXGI_FORMAT f = c ? c->typed : DXGI_FORMAT_UNKNOWN;
    ReleaseSRWLockShared(&gLock);
    return f;
}

DXGI_COLOR_SPACE_TYPE GameSpace(IDXGISwapChain* swap) {
    AcquireSRWLockShared(&gLock);
    const Chain* c = FindLocked(swap);
    const DXGI_COLOR_SPACE_TYPE space = c ? c->gameSpace : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    ReleaseSRWLockShared(&gLock);
    return space;
}

// One resize, with the game's own arguments. Converts, keeps converted, or puts the game's format back.
HRESULT Resize(IDXGISwapChain* swap, const ResizeCall& r) {
    const DXGI_FORMAT was = GameFormat(swap);   // UNKNOWN: not converted
    if (was != DXGI_FORMAT_UNKNOWN && !DropStandIns(swap)) return DXGI_ERROR_INVALID_CALL;
    DXGI_FORMAT game = r.format;
    if (game == DXGI_FORMAT_UNKNOWN) {
        if (was != DXGI_FORMAT_UNKNOWN) {
            game = was;
        } else {
            DXGI_SWAP_CHAIN_DESC d{};
            if (SUCCEEDED(RealDesc(swap, &d))) game = d.BufferDesc.Format;
        }
    }
    Output out;
    if (Wanted(swap, game, out)) {
        HRESULT hr = RealResize(swap, r, kHdrFormat);
        if (SUCCEEDED(hr)) {
            if (MakeStandIns(swap, game, out)) {
                SetColorSpace(swap, DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
                Log("HDR output on (paper white %.0f nits, peak %.0f nits).", out.paperNits, out.peakNits);
                return hr;
            }
            Log("HDR output: could not make the game's picture; back to SDR.");
        }
        Forget(swap);
        hr = RealResize(swap, r, game);
        SetColorSpace(swap, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
        return hr;
    }
    if (was == DXGI_FORMAT_UNKNOWN) return RealResize(swap, r, r.format);
    // Converted before, not wanted now (switched off, or the game turned its own HDR on): the game's own format and color
    // space again.
    DXGI_COLOR_SPACE_TYPE space = GameSpace(swap);
    if (game == kHdrFormat && space == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709) space = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
    Forget(swap);
    const HRESULT hr = RealResize(swap, r, game);
    SetColorSpace(swap, space);
    Log("HDR output off: the game's own format again.");
    return hr;
}

// ---------------------------------------------------------------- hooks: the swap chain
//
// Direct3D 11 and 12 swap chains may use different code, so each function can be hooked at two addresses, each
// with its own detour and original. Phosphor's own calls go through the vtable with tOwn set.

using GetBufferFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, REFIID, void**);
using GetDescFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, DXGI_SWAP_CHAIN_DESC*);
using GetDesc1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, DXGI_SWAP_CHAIN_DESC1*);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeBuffers1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*,
                                                     IUnknown* const*);

HRESULT DoGetBuffer(GetBufferFn original, IDXGISwapChain* swap, UINT index, REFIID riid, void** out) {
    if (tOwn == 0 && out) {
        AcquireSRWLockShared(&gLock);
        const Chain* c = FindLocked(swap);
        IUnknown* standIn = nullptr;
        if (c && c->count) standIn = c->standIns[c->d3d12 ? (index < c->count ? index : c->count) : 0];
        if (standIn) standIn->AddRef();
        const bool converted = c != nullptr;
        ReleaseSRWLockShared(&gLock);
        if (standIn) {
            const HRESULT hr = standIn->QueryInterface(riid, out);
            standIn->Release();
            return hr;
        }
        if (converted) {   // an index past the buffers: what DXGI says
            *out = nullptr;
            return DXGI_ERROR_INVALID_CALL;
        }
    }
    return original(swap, index, riid, out);
}

void PatchDesc(IDXGISwapChain* swap, DXGI_FORMAT& format) {
    if (tOwn > 0) return;
    const DXGI_FORMAT f = GameFormat(swap);
    if (f != DXGI_FORMAT_UNKNOWN) format = f;
}

HRESULT DoResize(IDXGISwapChain* swap, const ResizeCall& r) {
    ++tDepth;
    const HRESULT hr = Resize(swap, r);
    --tDepth;
    return hr;
}

template <int N>
struct SwapHooks {
    static inline void* target = nullptr;   // GetBuffer's address: tells the two versions apart
    static inline GetBufferFn getBuffer = nullptr;
    static inline GetDescFn getDesc = nullptr;
    static inline GetDesc1Fn getDesc1 = nullptr;
    static inline ResizeBuffersFn resize = nullptr;
    static inline ResizeBuffers1Fn resize1 = nullptr;

    static HRESULT STDMETHODCALLTYPE GetBuffer(IDXGISwapChain* swap, UINT index, REFIID riid, void** out) {
        return DoGetBuffer(getBuffer, swap, index, riid, out);
    }
    static HRESULT STDMETHODCALLTYPE GetDesc(IDXGISwapChain* swap, DXGI_SWAP_CHAIN_DESC* d) {
        const HRESULT hr = getDesc(swap, d);
        if (SUCCEEDED(hr) && d) PatchDesc(swap, d->BufferDesc.Format);
        return hr;
    }
    static HRESULT STDMETHODCALLTYPE GetDesc1(IDXGISwapChain1* swap, DXGI_SWAP_CHAIN_DESC1* d) {
        const HRESULT hr = getDesc1(swap, d);
        if (SUCCEEDED(hr) && d) PatchDesc(swap, d->Format);
        return hr;
    }
    static HRESULT STDMETHODCALLTYPE Resize(IDXGISwapChain* swap, UINT count, UINT width, UINT height, DXGI_FORMAT format,
                                            UINT flags) {
        if (tOwn > 0 || tDepth > 0 || (!Converted(swap) && !rt::HdrOutputOn()))
            return resize(swap, count, width, height, format, flags);
        return DoResize(swap, {count, width, height, format, flags, false, nullptr, nullptr});
    }
    static HRESULT STDMETHODCALLTYPE Resize1(IDXGISwapChain3* swap, UINT count, UINT width, UINT height, DXGI_FORMAT format,
                                             UINT flags, const UINT* nodes, IUnknown* const* queues) {
        if (tOwn > 0 || tDepth > 0 || (!Converted(swap) && !rt::HdrOutputOn()))
            return resize1(swap, count, width, height, format, flags, nodes, queues);
        return DoResize(swap, {count, width, height, format, flags, true, nodes, queues});
    }

    // IDXGISwapChain: GetBuffer 9, GetDesc 12, ResizeBuffers 13; IDXGISwapChain1::GetDesc1 18;
    // IDXGISwapChain3::ResizeBuffers1 39.
    static bool Install(IDXGISwapChain* swap) {
        void** v = VTable(swap);
        bool ok = Hook(v[9], (void*)&GetBuffer, (void**)&getBuffer, "GetBuffer") &&
                  Hook(v[12], (void*)&GetDesc, (void**)&getDesc, "GetDesc") &&
                  Hook(v[13], (void*)&Resize, (void**)&resize, "ResizeBuffers");
        IDXGISwapChain1* s1 = nullptr;
        if (ok && SUCCEEDED(swap->QueryInterface(__uuidof(IDXGISwapChain1), (void**)&s1)) && s1) {
            ok = Hook(VTable(s1)[18], (void*)&GetDesc1, (void**)&getDesc1, "GetDesc1");
            s1->Release();
        }
        IDXGISwapChain3* s3 = nullptr;
        if (ok && SUCCEEDED(swap->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&s3)) && s3) {
            ok = Hook(VTable(s3)[39], (void*)&Resize1, (void**)&resize1, "ResizeBuffers1");
            s3->Release();
        }
        ok = ok && EnableHooks();
        if (ok) target = v[9];
        return ok;
    }
};

// ---------------------------------------------------------------- hooks: views of the stand-ins

using CreateSrv11Fn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, ID3D11Resource*, const D3D11_SHADER_RESOURCE_VIEW_DESC*,
                                                  ID3D11ShaderResourceView**);
using CreateRtv11Fn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, ID3D11Resource*, const D3D11_RENDER_TARGET_VIEW_DESC*,
                                                  ID3D11RenderTargetView**);
using CreateSrv12Fn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*,
                                               D3D12_CPU_DESCRIPTOR_HANDLE);
using CreateRtv12Fn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_RENDER_TARGET_VIEW_DESC*,
                                               D3D12_CPU_DESCRIPTOR_HANDLE);
CreateSrv11Fn oCreateSrv11 = nullptr;
CreateRtv11Fn oCreateRtv11 = nullptr;
CreateSrv12Fn oCreateSrv12 = nullptr;
CreateRtv12Fn oCreateRtv12 = nullptr;

// The typed format a view of `resource` needs, or UNKNOWN when the game's view works as it is: views made with no
// format or the typeless one get the game's format, as they would on the real back buffer.
DXGI_FORMAT ViewFormat(const void* resource, bool hasDesc, DXGI_FORMAT descFormat) {
    const DXGI_FORMAT typed = StandInFormat(resource);
    if (typed == DXGI_FORMAT_UNKNOWN) return DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT typeless{};
    Typeless8Bit(typed, typeless);
    return !hasDesc || descFormat == DXGI_FORMAT_UNKNOWN || descFormat == typeless ? typed : DXGI_FORMAT_UNKNOWN;
}

HRESULT STDMETHODCALLTYPE HookCreateSrv11(ID3D11Device* dev, ID3D11Resource* res, const D3D11_SHADER_RESOURCE_VIEW_DESC* desc,
                                          ID3D11ShaderResourceView** out) {
    const DXGI_FORMAT f = ViewFormat(res, desc != nullptr, desc ? desc->Format : DXGI_FORMAT_UNKNOWN);
    if (f == DXGI_FORMAT_UNKNOWN) return oCreateSrv11(dev, res, desc, out);
    D3D11_SHADER_RESOURCE_VIEW_DESC d{};
    if (desc) d = *desc;
    else {
        d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        d.Texture2D.MipLevels = 1;
    }
    d.Format = f;
    return oCreateSrv11(dev, res, &d, out);
}

HRESULT STDMETHODCALLTYPE HookCreateRtv11(ID3D11Device* dev, ID3D11Resource* res, const D3D11_RENDER_TARGET_VIEW_DESC* desc,
                                          ID3D11RenderTargetView** out) {
    const DXGI_FORMAT f = ViewFormat(res, desc != nullptr, desc ? desc->Format : DXGI_FORMAT_UNKNOWN);
    if (f == DXGI_FORMAT_UNKNOWN) return oCreateRtv11(dev, res, desc, out);
    D3D11_RENDER_TARGET_VIEW_DESC d{};
    if (desc) d = *desc;
    else d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    d.Format = f;
    return oCreateRtv11(dev, res, &d, out);
}

void STDMETHODCALLTYPE HookCreateSrv12(ID3D12Device* dev, ID3D12Resource* res, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc,
                                       D3D12_CPU_DESCRIPTOR_HANDLE h) {
    const DXGI_FORMAT f = ViewFormat(res, desc != nullptr, desc ? desc->Format : DXGI_FORMAT_UNKNOWN);
    if (f == DXGI_FORMAT_UNKNOWN) return oCreateSrv12(dev, res, desc, h);
    D3D12_SHADER_RESOURCE_VIEW_DESC d{};
    if (desc) d = *desc;
    else {
        d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        d.Texture2D.MipLevels = 1;
    }
    d.Format = f;
    oCreateSrv12(dev, res, &d, h);
}

void STDMETHODCALLTYPE HookCreateRtv12(ID3D12Device* dev, ID3D12Resource* res, const D3D12_RENDER_TARGET_VIEW_DESC* desc,
                                       D3D12_CPU_DESCRIPTOR_HANDLE h) {
    const DXGI_FORMAT f = ViewFormat(res, desc != nullptr, desc ? desc->Format : DXGI_FORMAT_UNKNOWN);
    if (f == DXGI_FORMAT_UNKNOWN) return oCreateRtv12(dev, res, desc, h);
    D3D12_RENDER_TARGET_VIEW_DESC d{};
    if (desc) d = *desc;
    else d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    d.Format = f;
    oCreateRtv12(dev, res, &d, h);
}

std::mutex gInstallMutex;
bool gFailed = false;
std::atomic<bool> gDevice11{false}, gDevice12{false};

bool SwapHooked(IDXGISwapChain* swap) {
    void* fn = VTable(swap)[9];
    return (SwapHooks<0>::target && fn == SwapHooks<0>::target) || (SwapHooks<1>::target && fn == SwapHooks<1>::target);
}

}  // namespace

bool Install(IDXGISwapChain* swap, bool d3d12) {
    if (SwapHooked(swap) && (d3d12 ? gDevice12 : gDevice11).load(std::memory_order_acquire)) return true;
    std::lock_guard<std::mutex> lock(gInstallMutex);
    if (gFailed) return false;
    bool ok = true;
    if (!SwapHooked(swap)) {
        if (!SwapHooks<0>::target) ok = SwapHooks<0>::Install(swap);
        else if (!SwapHooks<1>::target) ok = SwapHooks<1>::Install(swap);
        else ok = false;
    }
    if (ok && !d3d12 && !gDevice11) {
        // ID3D11Device: CreateShaderResourceView 7, CreateRenderTargetView 9.
        ID3D11Device* d = D3D11DeviceOf(swap);
        ok = d && Hook(VTable(d)[7], (void*)&HookCreateSrv11, (void**)&oCreateSrv11, "CreateShaderResourceView") &&
             Hook(VTable(d)[9], (void*)&HookCreateRtv11, (void**)&oCreateRtv11, "CreateRenderTargetView");
        if (ok) {   // the textures' GetDesc, found through a small texture of Phosphor's own
            D3D11_TEXTURE2D_DESC td{};
            td.Width = td.Height = 1;
            td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ID3D11Texture2D* probe = nullptr;
            ok = SUCCEEDED(d->CreateTexture2D(&td, nullptr, &probe)) && probe &&
                 Hook(VTable(probe)[kD3D11GetDesc], (void*)&Hook11GetDesc, (void**)&o11GetDesc, "ID3D11Texture2D::GetDesc");
            IUnknown* t1 = nullptr;
            if (ok && SUCCEEDED(probe->QueryInterface(kIidTexture2D1, (void**)&t1)) && t1) {
                ok = Hook(VTable(t1)[kD3D11GetDesc1], (void*)&Hook11GetDesc1, (void**)&o11GetDesc1, "ID3D11Texture2D1::GetDesc1");
                t1->Release();
            }
            SafeRelease(probe);
        }
        ok = ok && EnableHooks();
        SafeRelease(d);
        if (ok) gDevice11 = true;
    }
    if (ok && d3d12 && !gDevice12) {
        // ID3D12Device: CreateShaderResourceView 18, CreateRenderTargetView 20.
        ID3D12Device* d = D3D12DeviceOf(swap);
        ok = d && Hook(VTable(d)[18], (void*)&HookCreateSrv12, (void**)&oCreateSrv12, "CreateShaderResourceView (12)") &&
             Hook(VTable(d)[20], (void*)&HookCreateRtv12, (void**)&oCreateRtv12, "CreateRenderTargetView (12)");
        if (ok) {   // the resources' GetDesc, found through a small texture of Phosphor's own
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC rd{};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            rd.Width = rd.Height = 1;
            rd.DepthOrArraySize = rd.MipLevels = 1;
            rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            rd.SampleDesc.Count = 1;
            ID3D12Resource* probe = nullptr;
            ok = SUCCEEDED(d->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                      __uuidof(ID3D12Resource), (void**)&probe)) && probe &&
                 Hook(VTable(probe)[kD3D12GetDesc], (void*)&Hook12GetDesc, (void**)&o12GetDesc, "ID3D12Resource::GetDesc");
            IUnknown* r2 = nullptr;
            if (ok && SUCCEEDED(probe->QueryInterface(kIidResource2, (void**)&r2)) && r2) {
                ok = Hook(VTable(r2)[kD3D12GetDesc1], (void*)&Hook12GetDesc1, (void**)&o12GetDesc1, "ID3D12Resource2::GetDesc1");
                r2->Release();
            }
            SafeRelease(probe);
        }
        ok = ok && EnableHooks();
        SafeRelease(d);
        if (ok) gDevice12 = true;
    }
    if (!ok) {
        gFailed = true;   // the hooks that did go in stay harmless: nothing is converted
        Log("HDR output: could not hook %s; it stays off in this game.", d3d12 ? "Direct3D 12" : "Direct3D 11");
    }
    return ok;
}

void OnNewSwapChain(IDXGISwapChain* swap) {
    // A new swap chain has no buffers out yet: it can be converted right away (a resize to the same size).
    if (tOwn > 0 || !SwapHooked(swap)) return;
    DXGI_SWAP_CHAIN_DESC d{};
    if (FAILED(RealDesc(swap, &d))) return;
    Output out;
    if (!Wanted(swap, d.BufferDesc.Format, out)) return;
    Resize(swap, {0, 0, 0, DXGI_FORMAT_UNKNOWN, d.Flags, false, nullptr, nullptr});
}

bool Converted(IDXGISwapChain* swap) { return GameFormat(swap) != DXGI_FORMAT_UNKNOWN; }

bool Target(IDXGISwapChain* swap, UINT index, REFIID riid, void** real, void** standIn, Output* out) {
    *real = nullptr;
    *standIn = nullptr;
    IUnknown* s = nullptr;
    AcquireSRWLockShared(&gLock);
    const Chain* c = FindLocked(swap);
    if (c && c->count) {
        s = c->standIns[c->d3d12 ? (index < c->count ? index : 0) : 0];
        s->AddRef();
        if (out) *out = c->out;
    }
    ReleaseSRWLockShared(&gLock);
    if (!s) return false;
    HRESULT hr = s->QueryInterface(riid, standIn);
    s->Release();
    if (FAILED(hr) || !*standIn) {
        *standIn = nullptr;
        return false;
    }
    ++tOwn;
    hr = swap->GetBuffer(index, riid, real);
    --tOwn;
    if (FAILED(hr) || !*real) {
        static_cast<IUnknown*>(*standIn)->Release();
        *standIn = nullptr;
        *real = nullptr;
        return false;
    }
    return true;
}

bool OwnColorSpaceCall() { return tOwn > 0; }

bool HoldColorSpace(IDXGISwapChain* swap, DXGI_COLOR_SPACE_TYPE space) {
    if (tOwn > 0) return false;   // Phosphor's own call
    AcquireSRWLockExclusive(&gLock);
    Chain* c = FindLocked(swap);
    if (c) c->gameSpace = space;
    ReleaseSRWLockExclusive(&gLock);
    return c != nullptr;
}

bool CanConvert(DXGI_FORMAT format) {
    DXGI_FORMAT typeless{};
    return Typeless8Bit(format, typeless);
}

}  // namespace phosphor::dx::hdr
