// Phosphor's pass for Direct3D 9 games (32-bit and 64-bit).
//
// Hooks IDirect3DDevice9::Present, IDirect3DDevice9Ex::PresentEx and IDirect3DSwapChain9::Present. Before each
// present it copies the back buffer (StretchRect, which also resolves multisampling), draws the grid passes
// (the dots of the original picture), the signal pass into the signal texture and the CRT pass from there over the back
// buffer, inside a scene of its own. The game's state is captured in a state block, plus the render targets and depth
// buffer, which state blocks don't hold, and put back afterward.
//
// Direct3D 9 needs two things the newer APIs don't:
// - Reset fails while the game's device holds resources in D3DPOOL_DEFAULT, so Phosphor frees all of its objects
//   before Reset/ResetEx goes ahead and builds them again on the next present.
// - Every resource holds a reference to its device, so Phosphor's objects would keep the device alive after the
//   game lets go of it. Device Release is hooked: when only Phosphor's references are left, they are freed and the
//   device goes away as the game expects.

#include "dx_common.h"
#include "../shaders/digits.h"

#include <d3d9.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>

#include "crt_ps30_hlsl.h"
#include "grid_ps30_hlsl.h"
#include "signal_ps30_hlsl.h"
#include "signal_taps.h"

namespace phosphor::dx {
namespace {

// Shader model 3.0 needs a vertex shader with the pixel shader; the quad comes in clip space.
const char kVertexHlsl30[] = R"(
struct VSIn { float4 pos : POSITION; float2 uv : TEXCOORD0; };
struct VSOut { float4 pos : POSITION; float2 uv : TEXCOORD0; };
VSOut main(VSIn i) { VSOut o; o.pos = i.pos; o.uv = i.uv; return o; }
)";

// The pixel shaders come in variants, one per combination of the settings that switch parts of them on and off
// (grid_sm3.hlsl, signal_sm3.hlsl, crt_sm3.hlsl). Compiled on first use, kept for the life of the game. Bits 31 and 30 tell
// them apart.
constexpr uint32_t kSignalBit = 0x80000000u, kGridBit = 0x40000000u, kGridBlend = 128u;

// grid_sm3.hlsl's passes: 0 dots, 1 squares, 2 columns, 3 cells.
uint32_t GridKey(const rt::SignalParams& sp, bool decode, uint32_t pass, bool blend) {
    if (pass == 1 || pass == 2) return kGridBit | pass << 8;   // they read the dots, not the frame
    const uint32_t frame = kGridBit | pass << 8 | (decode ? 1u : 0u) | ((sp.transpose & 1) ? 2u : 0u);
    if (pass == 0) return frame;
    const double cellPx = sp.inRect[2] * sp.inW / sp.srcW, linePx = sp.inRect[3] * sp.inH / sp.srcH * (sp.transpose >> 1 ? 0.5 : 1.0);
    const auto taps = [](double px) { return (uint32_t)std::clamp((int)std::ceil((float)px * 0.5f), 1, 4); };
    return frame | (taps(cellPx) - 1) << 2 | (sp.lineAverage ? taps(linePx) - 1 : 0u) << 4 | (sp.limited ? 64u : 0u) |
           (blend ? kGridBlend : 0u);
}

uint32_t SignalKey(const rt::SignalParams& sp) {
    return kSignalBit | (uint32_t)SignalReach(sp) | (RealComposite(sp) ? 16u : 0u) | (sp.cable[3] > 0.0f ? 32u : 0u);
}

uint32_t CrtKey(const rt::CrtParams& cp) {
    const uint32_t size = (uint32_t)(cp.maskSize & 15);
    return (cp.encodeSrgb ? 1u : 0u) | 2u | ((cp.decimateX & 1) ? 4u : 0u) | (cp.glow > 0.0f ? 8u : 0u) |
           ((cp.maskSize & 16) ? 16u : 0u) | ((uint32_t)(cp.maskType & 3) << 5) | (size << 7) |
           (cp.curveType ? 1u << 11 : 0u) | (std::fmod(cp.convergence, 2.0f) > 0.0f ? 1u << 12 : 0u) |
           ((uint32_t)(cp.bezelStyle & 7) << 13) | (cp.bezelExtended ? 1u << 16 : 0u) | ((cp.transpose & 1) ? 1u << 17 : 0u) |
           (cp.encodeSrgb && cp.ditherStep > 0.0f ? 1u << 18 : 0u) | ((cp.bezelStyle & 16) ? 1u << 19 : 0u) |
           ((cp.maskSize & 32) && (cp.maskType & 3) == 1 ? 1u << 20 : 0u) |
           (cp.convergence >= 2.0f ? 1u << 21 : 0u);   // corner focus (crt.frag's convergence)
}

const char* PassName(uint32_t key) { return key & kGridBit ? "grid" : key & kSignalBit ? "signal" : "CRT"; }

std::string Defines(uint32_t key) {
    char d[512];
    if (key & kGridBit)
        std::snprintf(d, sizeof(d), "#define DECODE %u\n#define TATE %u\n#define NX %u\n#define NY %u\n#define LIMITED %u\n"
                      "#define BLEND %u\n#define PASS %u\n", key & 1, (key >> 1) & 1, ((key >> 2) & 3) + 1, ((key >> 4) & 3) + 1,
                      (key >> 6) & 1, (key >> 7) & 1, (key >> 8) & 3);
    else if (key & kSignalBit)
        std::snprintf(d, sizeof(d), "#define REACH %u\n#define COMPOSITE %u\n#define GHOST %u\n", key & 15, (key >> 4) & 1, (key >> 5) & 1);
    else
        std::snprintf(d, sizeof(d), "#define ENCODE %u\n#define SPOT %u\n#define DECIMATE_X %u\n#define GLOW %u\n"
                      "#define BGR %u\n#define MASK %u\n#define MASK_W %u\n#define CYL %u\n#define CONV %u\n"
                      "#define BEZEL %u\n#define BEZEL_EXT %u\n#define TATE %u\n#define DITHER %u\n#define BEZEL_GRAY %u\n#define SOFT %u\n"
                      "#define FOCUS %u\n", key & 1, (key >> 1) & 1,
                      (key >> 2) & 1, (key >> 3) & 1, (key >> 4) & 1, (key >> 5) & 3, (key >> 7) & 15, (key >> 11) & 1,
                      (key >> 12) & 1, (key >> 13) & 7, (key >> 16) & 1, (key >> 17) & 1, (key >> 18) & 1, (key >> 19) & 1, (key >> 20) & 1, (key >> 21) & 1);
    return d;
}

std::mutex gShaderMutex;
std::vector<char> gVs30;
bool gVsTried = false;
std::unordered_map<uint32_t, std::vector<char>> gPsBlobs;   // empty vector: did not compile

const std::vector<char>* VertexShader30() {
    std::lock_guard<std::mutex> lock(gShaderMutex);
    if (!gVsTried) {
        gVsTried = true;
        if (!CompileHlsl(kVertexHlsl30, sizeof(kVertexHlsl30) - 1, "vs_3_0", gVs30, "Direct3D 9")) gVs30.clear();
    }
    return gVs30.empty() ? nullptr : &gVs30;
}

// A shader model 3.0 pixel shader may use constant registers c0 .. c223 and temporary registers r0 .. r31. Some
// compilers (Wine's) give every literal a register of its own, reuse few temporaries, and go past those limits without
// failing; such a shader draws garbage, so it counts as not compiled.
bool FitsRegisters(const std::vector<char>& blob) {
    const size_t count = blob.size() / 4;
    const uint32_t* t = (const uint32_t*)blob.data();
    for (size_t i = 1; i < count;) {
        const uint32_t tok = t[i];
        if (tok == 0x0000ffffu) break;                                  // end
        if ((tok & 0xffffu) == 0xfffeu) {                               // comment
            i += 1 + ((tok >> 16) & 0x7fffu);
            continue;
        }
        const uint32_t length = (tok >> 24) & 0xfu;
        const uint32_t op = tok & 0xffffu;
        if (op == 81 && i + 1 < count && (t[i + 1] & 0x7ffu) >= 224) return false;   // def c224 and up
        // Temporary registers r0 .. r31 only. Wine's compiler can need more and still succeed, and the shader then
        // draws garbage. (def and dcl carry values and usage tokens rather than registers: skip them.)
        if (op != 81 && op != 31)
            for (uint32_t k = 1; k <= length && i + k < count; ++k) {
                const uint32_t p = t[i + k];
                const uint32_t type = ((p >> 28) & 7u) | ((p >> 8) & 0x18u);
                if (type == 0 && (p & 0x7ffu) >= 32) return false;
            }
        i += 1 + length;
    }
    return true;
}

// The next simpler variant to try when one does not compile, or 0 when there is none: the grid's cells are
// averaged from fewer places; the CRT pass drops the misconvergence, the glow, the
// bezel (the picture keeps its place, with black around it), then the horizontal spot (plain bilinear or nearest pixel).
// The dither goes first of all (it only hides banding), then the soft grille stripes (0.35) and the corner focus (0.44).
uint32_t Simpler(uint32_t k) {
    if (k & kGridBit) {
        if (k & (3u << 4)) return k - (1u << 4);
        if (k & (3u << 2)) return k - (1u << 2);
        return 0;
    }
    if (k & kSignalBit) {
        return 0;
    }
    if (k & (1u << 18)) return k & ~(1u << 18);
    if (k & (1u << 20)) return k & ~(1u << 20);
    if (k & (1u << 21)) return k & ~(1u << 21);
    if (k & (1u << 12)) return k & ~(1u << 12);
    if (k & 8u) return k & ~8u;
    if (k & (7u << 13)) return k & ~(7u << 13) & ~(1u << 16);
    if (k & 2u) return k & ~2u;
    return 0;
}

const std::vector<char>* PixelShader30(uint32_t key) {
    std::lock_guard<std::mutex> lock(gShaderMutex);
    auto it = gPsBlobs.find(key);
    if (it == gPsBlobs.end()) {
        // If a variant is too long for shader model 3.0 on this compiler, use a simpler one; the picture stays close.
        std::vector<char> blob;
        for (uint32_t k = key; k; k = Simpler(k)) {
            const std::string src = Defines(k) + ((k & kGridBit) ? grid_ps30_hlsl : (k & kSignalBit) ? signal_ps30_hlsl : crt_ps30_hlsl);
            if (CompileHlsl(src.data(), src.size(), "ps_3_0", blob, "Direct3D 9") && FitsRegisters(blob)) {
                if (k != key)
                    Log("Direct3D 9: this computer's shader compiler needs a simpler %s pass (variant %08x for %08x).",
                        PassName(k), k, key);
                break;
            }
            blob.clear();
        }
        if (blob.empty()) Log("Direct3D 9: no %s pass fits this computer's shader compiler (variant %08x).", PassName(key), key);
        it = gPsBlobs.emplace(key, std::move(blob)).first;
    }
    return it->second.empty() ? nullptr : &it->second;
}

struct Vertex {
    float x, y, z, w;
    float u, v;
};

constexpr int kTimers = 4;

// Phosphor's objects for one device. Built on the first present, freed before Reset and when the game lets go of
// the device.
struct Pass9 {
    IDirect3DDevice9* device = nullptr;   // not referenced (see the Release hook)
    ULONG refs = 0;                       // device references our objects hold
    bool failed = false;
    bool buildFailed = false;
    rt::RetryGate retry;
    bool loggedUnsupported = false;
    bool loggedShader = false;
    IDirect3DVertexShader9* vs = nullptr;
    std::unordered_map<uint32_t, IDirect3DPixelShader9*> ps;   // by GridKey / SignalKey / CrtKey; null: did not compile
    IDirect3DTexture9* signal = nullptr;          // signal texture (rt::kSignalTexW x kSignalTexH)
    IDirect3DSurface9* signalSurface = nullptr;
    // What grid_sm3.hlsl draws, a texel per dot: the cells always, the others for dither blending.
    enum { kCells, kDots, kSquares, kColumns, kGrids };
    IDirect3DTexture9* grid[kGrids] = {};
    IDirect3DSurface9* gridSurface[kGrids] = {};
    UINT gridW = 0, gridH = 0;
    IDirect3DVertexDeclaration9* decl = nullptr;
    IDirect3DTexture9* copy = nullptr;
    IDirect3DSurface9* copySurface = nullptr;
    UINT width = 0, height = 0;
    D3DFORMAT format = D3DFMT_UNKNOWN;
    // Auto picture shape: one-pixel columns and rows of the frame (render targets), read back to system memory once
    // the GPU has drawn them (an event query says so), so the game never waits.
    IDirect3DSurface9* probeCols = nullptr;      // kProbeLines x height
    IDirect3DSurface9* probeRows = nullptr;      // width x kProbeLines
    IDirect3DSurface9* probeColsMem = nullptr;
    IDirect3DSurface9* probeRowsMem = nullptr;
    IDirect3DQuery9* probeDone = nullptr;
    bool probeIssued = false;
    bool probeFailed = false;
    std::vector<uint8_t> probeColLevels, probeRowLevels;
    bool srgbRead = false, srgbWrite = false;   // the hardware decodes / encodes sRGB for this format
    struct Timer {
        IDirect3DQuery9* disjoint = nullptr;
        IDirect3DQuery9* begin = nullptr;
        IDirect3DQuery9* end = nullptr;
        IDirect3DQuery9* freq = nullptr;
        bool issued = false;
    } timers[kTimers];
    uint64_t frame = 0;

    void FreeProbe() {
        SafeRelease(probeCols);
        SafeRelease(probeRows);
        SafeRelease(probeColsMem);
        SafeRelease(probeRowsMem);
        SafeRelease(probeDone);
        probeIssued = false;
        probeFailed = false;
    }

    void FreeGrids() {
        for (auto*& s : gridSurface) SafeRelease(s);
        for (auto*& t : grid) SafeRelease(t);
    }

    ~Pass9() {
        for (auto& t : timers) {
            SafeRelease(t.disjoint);
            SafeRelease(t.begin);
            SafeRelease(t.end);
            SafeRelease(t.freq);
        }
        FreeProbe();
        FreeGrids();
        SafeRelease(copySurface);
        SafeRelease(copy);
        SafeRelease(signalSurface);
        SafeRelease(signal);
        SafeRelease(decl);
        for (auto& [key, shader] : ps) SafeRelease(shader);
        SafeRelease(vs);
    }
};

std::mutex gPassMutex;
std::unordered_map<IDirect3DDevice9*, Pass9*> gPasses;
thread_local bool tFreeing = false;   // inside our own releases: the Release hook stays out of the way

// The device's reference count without changing it.
ULONG DeviceRefs(IDirect3DDevice9* d) {
    ++tDepth;
    d->AddRef();
    const ULONG n = d->Release();
    --tDepth;
    return n;
}

void FreePass(Pass9* p) {
    tFreeing = true;
    delete p;
    tFreeing = false;
}

// Drops the device's pass (before Reset, or when the device goes away).
void DropPass(IDirect3DDevice9* d) {
    Pass9* p = nullptr;
    {
        std::lock_guard<std::mutex> lock(gPassMutex);
        auto it = gPasses.find(d);
        if (it == gPasses.end()) return;
        p = it->second;
        gPasses.erase(it);
    }
    FreePass(p);
}

bool SupportedFormat(D3DFORMAT f) {
    switch (f) {
    case D3DFMT_X8R8G8B8:
    case D3DFMT_A8R8G8B8:
    case D3DFMT_A2R10G10B10:
    case D3DFMT_A2B10G10R10:
    case D3DFMT_R5G6B5:
    case D3DFMT_X1R5G5B5:
    case D3DFMT_A1R5G5B5:
        return true;
    default:
        return false;   // floating point (HDR) and anything unusual
    }
}

// A texture to draw to, in half floats (Y, I and Q go below zero, light above one). Every card since Direct3D 10 has them.
bool MakeTarget(IDirect3DDevice9* d, UINT w, UINT h, IDirect3DTexture9** texture, IDirect3DSurface9** surface) {
    return SUCCEEDED(d->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, texture, nullptr)) &&
           SUCCEEDED((*texture)->GetSurfaceLevel(0, surface));
}

bool Build(Pass9* p) {
    IDirect3DDevice9* d = p->device;
    const std::vector<char>* vs = VertexShader30();
    if (!vs) return false;
    const ULONG before = DeviceRefs(d);
    const D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
        D3DDECL_END(),
    };
    if (FAILED(d->CreateVertexShader((const DWORD*)vs->data(), &p->vs)) ||
        FAILED(d->CreateVertexDeclaration(elements, &p->decl)))
        return false;
    if (!MakeTarget(d, rt::kSignalTexW, rt::kSignalTexH, &p->signal, &p->signalSurface)) {
        Log("Direct3D 9: this graphics card can't draw to half-float textures.");
        return false;
    }
    for (auto& t : p->timers) {
        if (FAILED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &t.disjoint)) ||
            FAILED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &t.begin)) ||
            FAILED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &t.end)) ||
            FAILED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &t.freq))) {
            SafeRelease(t.disjoint);
            SafeRelease(t.begin);
            SafeRelease(t.end);
            SafeRelease(t.freq);
        }
    }
    p->refs += DeviceRefs(d) - before;
    return true;
}

// The pixel shader for this variant, made on first use. Null if it can't be made.
IDirect3DPixelShader9* PixelShaderFor(Pass9* p, uint32_t key) {
    auto it = p->ps.find(key);
    if (it != p->ps.end()) return it->second;
    IDirect3DPixelShader9* shader = nullptr;
    if (const std::vector<char>* blob = PixelShader30(key)) {
        const ULONG before = DeviceRefs(p->device);
        if (const HRESULT hr = p->device->CreatePixelShader((const DWORD*)blob->data(), &shader); FAILED(hr)) {
            shader = nullptr;
            Log("Direct3D 9: the graphics card refused a %s pass (variant %08x, 0x%08lx).", PassName(key), key, (unsigned long)hr);
        }
        p->refs += DeviceRefs(p->device) - before;
    }
    p->ps[key] = shader;
    return shader;
}

// The grid textures this frame needs, at the original grid's size.
bool BuildGrids(Pass9* p, UINT w, UINT h, bool blend) {
    IDirect3DDevice9* d = p->device;
    const ULONG before = DeviceRefs(d);
    if (w != p->gridW || h != p->gridH) p->FreeGrids();
    p->gridW = w;
    p->gridH = h;
    bool ok = true;
    for (int i = 0; ok && i < (blend ? Pass9::kGrids : 1); ++i)
        if (!p->gridSurface[i]) ok = MakeTarget(d, w, h, &p->grid[i], &p->gridSurface[i]);
    if (!ok) p->FreeGrids();
    p->refs += DeviceRefs(d) - before;   // can go down too: the old ones are gone
    return ok;
}

bool BuildCopy(Pass9* p, const D3DSURFACE_DESC& desc) {
    IDirect3DDevice9* d = p->device;
    const ULONG before = DeviceRefs(d);
    p->FreeProbe();
    SafeRelease(p->copySurface);
    SafeRelease(p->copy);
    const bool ok = SUCCEEDED(d->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format,
                                               D3DPOOL_DEFAULT, &p->copy, nullptr)) &&
                    SUCCEEDED(p->copy->GetSurfaceLevel(0, &p->copySurface));
    p->refs += DeviceRefs(d) - before;   // can go down too: the old copy is gone
    if (!ok) return false;
    p->width = desc.Width;
    p->height = desc.Height;
    p->format = desc.Format;
    // 8-bit formats: let the hardware decode sRGB when sampling and encode it when writing, which keeps the shader
    // short. Formats without that (10-bit, 16-bit) do it in the shader.
    p->srgbRead = p->srgbWrite = false;
    IDirect3D9* d3d = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp{};
    D3DDISPLAYMODE mode{};
    if (SUCCEEDED(d->GetDirect3D(&d3d)) && d3d) {
        if (SUCCEEDED(d->GetCreationParameters(&cp)) && SUCCEEDED(d3d->GetAdapterDisplayMode(cp.AdapterOrdinal, &mode))) {
            p->srgbRead = SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, mode.Format,
                                                           D3DUSAGE_QUERY_SRGBREAD | D3DUSAGE_QUERY_FILTER,
                                                           D3DRTYPE_TEXTURE, desc.Format));
            p->srgbWrite = SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, mode.Format,
                                                            D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_SRGBWRITE,
                                                            D3DRTYPE_SURFACE, desc.Format));
        }
        d3d->Release();
    }
    // Tests: PHOSPHOR_TEST_D3D9_SRGB=0 does sRGB in the shader always, =1 in hardware always.
    wchar_t force[4] = {};
    if (GetEnvironmentVariableW(L"PHOSPHOR_TEST_D3D9_SRGB", force, 4) > 0) p->srgbRead = p->srgbWrite = force[0] == L'1';
    Log("Direct3D 9 back buffer %ux%u ready (format %d, %d samples, sRGB in hardware: read %d, write %d).", desc.Width,
        desc.Height, (int)desc.Format, (int)desc.MultiSampleType, p->srgbRead ? 1 : 0, p->srgbWrite ? 1 : 0);
    return true;
}

// Reads the last probe if the GPU has finished it, else starts one from the frame copy (Auto picture shape).
void RunProbe(Pass9* p) {
    IDirect3DDevice9* d = p->device;
    if (p->probeFailed) return;
    const UINT w = p->width, h = p->height;
    if (!p->probeDone) {
        const ULONG before = DeviceRefs(d);
        const bool ok =
            SUCCEEDED(d->CreateRenderTarget(rt::kProbeLines, h, p->format, D3DMULTISAMPLE_NONE, 0, FALSE, &p->probeCols, nullptr)) &&
            SUCCEEDED(d->CreateRenderTarget(w, rt::kProbeLines, p->format, D3DMULTISAMPLE_NONE, 0, FALSE, &p->probeRows, nullptr)) &&
            SUCCEEDED(d->CreateOffscreenPlainSurface(rt::kProbeLines, h, p->format, D3DPOOL_SYSTEMMEM, &p->probeColsMem, nullptr)) &&
            SUCCEEDED(d->CreateOffscreenPlainSurface(w, rt::kProbeLines, p->format, D3DPOOL_SYSTEMMEM, &p->probeRowsMem, nullptr)) &&
            SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_EVENT, &p->probeDone));
        if (!ok) {
            p->FreeProbe();
            p->probeFailed = true;   // until the next frame copy is made
            rt::NoProbe("Direct3D 9");
        }
        p->refs += DeviceRefs(d) - before;
        if (!ok) return;
    }
    const bool packed10 = p->format == D3DFMT_A2R10G10B10 || p->format == D3DFMT_A2B10G10R10;
    if (p->probeIssued) {
        if (p->probeDone->GetData(nullptr, 0, 0) != S_OK) return;   // not drawn yet: look again next time
        p->probeIssued = false;
        D3DLOCKED_RECT lc{}, lr{};
        if (FAILED(d->GetRenderTargetData(p->probeCols, p->probeColsMem)) ||
            FAILED(d->GetRenderTargetData(p->probeRows, p->probeRowsMem)))
            return;
        if (FAILED(p->probeColsMem->LockRect(&lc, nullptr, D3DLOCK_READONLY))) return;
        if (FAILED(p->probeRowsMem->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            p->probeColsMem->UnlockRect();
            return;
        }
        p->probeColLevels.resize((size_t)rt::kProbeLines * h);
        p->probeRowLevels.resize((size_t)rt::kProbeLines * w);
        for (UINT y = 0; y < h; ++y) {
            const uint8_t* line = (const uint8_t*)lc.pBits + (size_t)y * lc.Pitch;
            for (UINT i = 0; i < rt::kProbeLines; ++i) {
                uint32_t v;
                std::memcpy(&v, line + i * 4, 4);
                p->probeColLevels[(size_t)i * h + y] = packed10 ? rt::Level10(v) : rt::Level8(line + i * 4);
            }
        }
        for (UINT i = 0; i < rt::kProbeLines; ++i) {
            const uint8_t* line = (const uint8_t*)lr.pBits + (size_t)i * lr.Pitch;
            for (UINT x = 0; x < w; ++x) {
                uint32_t v;
                std::memcpy(&v, line + (size_t)x * 4, 4);
                p->probeRowLevels[(size_t)i * w + x] = packed10 ? rt::Level10(v) : rt::Level8(line + (size_t)x * 4);
            }
        }
        p->probeRowsMem->UnlockRect();
        p->probeColsMem->UnlockRect();
        rt::FeedProbe(w, h, p->probeColLevels.data(), p->probeRowLevels.data());
        return;
    }
    for (UINT i = 0; i < rt::kProbeLines; ++i) {
        const LONG x = (LONG)rt::ProbeAt(i, w), y = (LONG)rt::ProbeAt(i, h);
        const RECT sc{x, 0, x + 1, (LONG)h}, dc{(LONG)i, 0, (LONG)i + 1, (LONG)h};
        d->StretchRect(p->copySurface, &sc, p->probeCols, &dc, D3DTEXF_NONE);
        const RECT sr{0, y, (LONG)w, y + 1}, dr{0, (LONG)i, (LONG)w, (LONG)i + 1};
        d->StretchRect(p->copySurface, &sr, p->probeRows, &dr, D3DTEXF_NONE);
    }
    p->probeDone->Issue(D3DISSUE_END);
    p->probeIssued = true;
    rt::ProbeStarted("Direct3D 9");
}

double ReadTimer(Pass9::Timer& t) {
    if (!t.issued || !t.disjoint) return -1.0;
    BOOL disjoint = TRUE;
    UINT64 a = 0, b = 0, f = 0;
    if (t.disjoint->GetData(&disjoint, sizeof(disjoint), 0) != S_OK) return -1.0;
    if (t.begin->GetData(&a, sizeof(a), 0) != S_OK || t.end->GetData(&b, sizeof(b), 0) != S_OK ||
        t.freq->GetData(&f, sizeof(f), 0) != S_OK)
        return -1.0;
    t.issued = false;
    if (disjoint || !f || b < a) return -1.0;
    return (double)(b - a) * 1000.0 / (double)f;
}

// Returns true if it drew.
bool Run(IDirect3DDevice9* d, IDirect3DSurface9* back) {
    Pass9* p = nullptr;
    {
        std::lock_guard<std::mutex> lock(gPassMutex);
        auto it = gPasses.find(d);
        if (it != gPasses.end()) {
            p = it->second;
        } else {
            p = new Pass9();
            p->device = d;
            gPasses[d] = p;
        }
    }
    if (p->failed) {
        if (p->buildFailed || !rt::ShouldRetry(p->retry)) return false;
        p->failed = false;
    }
    D3DSURFACE_DESC desc{};
    if (FAILED(back->GetDesc(&desc))) return false;
    if (!SupportedFormat(desc.Format)) {
        if (!p->loggedUnsupported)
            Log("Direct3D 9 back buffer not filtered (format %d): this version handles SDR only.", (int)desc.Format);
        p->loggedUnsupported = true;
        rt::SetOutput(2);
        return false;
    }
    if (!p->decl) {
        if (!Build(p)) {
            Log("Direct3D 9: could not set up the filter; frames pass through.");
            p->failed = true;
            p->buildFailed = true;
            return false;
        }
    }
    if (!p->copy || desc.Width != p->width || desc.Height != p->height || desc.Format != p->format) {
        if (!BuildCopy(p, desc)) {
            p->failed = true;
            rt::NoteFailure(p->retry, "Direct3D 9: could not make the frame copy");
            return false;
        }
    }

    const rt::PassParams pp = rt::MakeParams(desc.Width, desc.Height, !p->srgbWrite, !p->srgbRead,
                                             p->format == D3DFMT_A2R10G10B10 || p->format == D3DFMT_A2B10G10R10 ? 10 : 8);
    rt::SignalParams sg = pp.signal;
    IDirect3DPixelShader9 *dotsPs = nullptr, *squaresPs = nullptr, *columnsPs = nullptr;
    if (sg.composite & 4) {   // dither blending: all of its passes, or none
        dotsPs = PixelShaderFor(p, GridKey(sg, !p->srgbRead, 0, true));
        squaresPs = PixelShaderFor(p, GridKey(sg, !p->srgbRead, 1, true));
        columnsPs = PixelShaderFor(p, GridKey(sg, !p->srgbRead, 2, true));
    }
    IDirect3DPixelShader9* cellsPs = dotsPs && squaresPs && columnsPs ? PixelShaderFor(p, GridKey(sg, !p->srgbRead, 3, true)) : nullptr;
    const bool blend = cellsPs != nullptr;
    if (!blend) cellsPs = PixelShaderFor(p, GridKey(sg, !p->srgbRead, 3, false));
    if (RealComposite(sg) && !PixelShaderFor(p, SignalKey(sg))) sg.composite &= ~3;   // too long here: the plain cable
    IDirect3DPixelShader9* signalPs = cellsPs ? PixelShaderFor(p, SignalKey(sg)) : nullptr;
    IDirect3DPixelShader9* ps = signalPs ? PixelShaderFor(p, CrtKey(pp.crt)) : nullptr;
    if (!ps) {
        if (!p->loggedShader) Log("Direct3D 9: the filter's shader could not be made for these settings; frames pass through.");
        p->loggedShader = true;
        return false;
    }

    if (!BuildGrids(p, pp.srcW, pp.srcH, blend)) {
        p->failed = true;
        rt::NoteFailure(p->retry, "Direct3D 9: could not make the picture's dot grid");
        return false;
    }

    auto& timer = p->timers[p->frame++ % kTimers];
    const double gpuMs = ReadTimer(timer);

    // Save what the state block doesn't hold.
    // A state block made now holds the game's state. Made and freed every frame: a kept one would keep the game's
    // bound objects (and through them the device) alive between frames.
    IDirect3DStateBlock9* state = nullptr;
    if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &state)) || !state) return false;
    IDirect3DSurface9* rts[4] = {};
    D3DCAPS9 caps{};
    d->GetDeviceCaps(&caps);
    const DWORD rtCount = caps.NumSimultaneousRTs > 4 ? 4 : (caps.NumSimultaneousRTs ? caps.NumSimultaneousRTs : 1);
    for (DWORD i = 0; i < rtCount; ++i) d->GetRenderTarget(i, &rts[i]);
    IDirect3DSurface9* depth = nullptr;
    d->GetDepthStencilSurface(&depth);

    d->StretchRect(back, nullptr, p->copySurface, nullptr, D3DTEXF_NONE);
    if (rt::WantProbe()) RunProbe(p);
    const bool timed = timer.disjoint != nullptr;
    if (timed) {
        timer.disjoint->Issue(D3DISSUE_BEGIN);
        timer.begin->Issue(D3DISSUE_END);
    }
    d->BeginScene();
    for (DWORD i = 1; i < rtCount; ++i) d->SetRenderTarget(i, nullptr);
    d->SetDepthStencilSurface(nullptr);
    d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xf);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    d->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, FALSE);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    d->SetVertexShader(p->vs);
    d->SetVertexDeclaration(p->decl);
    // A full-viewport quad; Direct3D 9 pixel centers sit on whole coordinates, so it is shifted by half a pixel.
    auto draw = [&](UINT w, UINT h) {
        const float hx = 1.0f / (float)w, hy = 1.0f / (float)h;
        const Vertex quad[4] = {
            {-1.0f - hx, 1.0f + hy, 0.0f, 1.0f, 0.0f, 0.0f},
            {1.0f - hx, 1.0f + hy, 0.0f, 1.0f, 1.0f, 0.0f},
            {-1.0f - hx, -1.0f + hy, 0.0f, 1.0f, 0.0f, 1.0f},
            {1.0f - hx, -1.0f + hy, 0.0f, 1.0f, 1.0f, 1.0f},
        };
        d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
    };

    // 1. The original grid: the copy -> the cells, one texel per dot (grid_sm3.hlsl).
    for (DWORD i = 1; i <= 3; ++i) {
        d->SetSamplerState(i, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        d->SetSamplerState(i, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        d->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        d->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        d->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE);
        d->SetTexture(i, nullptr);
    }
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    const float one[4] = {1.0f / sg.srcW, 1.0f / sg.srcH, 1e8f};   // the steps of grid_sm3.hlsl
    const float cellRegs[12] = {sg.inRect[0], sg.inRect[1], sg.inRect[2], sg.inRect[3], sg.srcW, sg.srcH,
                                sg.transpose >> 1 == 2 ? 0.5f : 0.0f, sg.transpose >> 1 ? 0.5f : 1.0f, one[0], one[1], one[2]};
    auto drawGrid = [&](int target, IDirect3DPixelShader9* shader, IDirect3DTexture9* from, const float* regs, UINT count) {
        const bool frame = from == p->copy;   // the grid is read dot by dot
        const DWORD filter = frame ? D3DTEXF_LINEAR : D3DTEXF_POINT;
        d->SetTexture(0, from);
        d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, frame && p->srgbRead);
        d->SetSamplerState(0, D3DSAMP_MINFILTER, filter);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, filter);
        d->SetRenderTarget(0, p->gridSurface[target]);   // also sets the viewport to all of it
        d->SetPixelShader(shader);
        d->SetPixelShaderConstantF(0, regs, count);
        draw(pp.srcW, pp.srcH);
    };
    if (blend) {
        drawGrid(Pass9::kDots, dotsPs, p->copy, cellRegs, 3);
        for (int i = 0; i < 4; ++i) {   // left/up, left/down, right/up, right/down: a color channel each
            const float way = i & 1 ? 1.0f : -1.0f;
            const float steps[16] = {one[0], one[1], one[2], 0.0f, i < 2 ? -one[0] : one[0], 0.0f, 0.0f, 0.0f,
                                     0.0f, way * one[1], 0.0f, 0.0f, way * one[0], 0.0f, 0.0f, 0.0f};
            d->SetRenderState(D3DRS_COLORWRITEENABLE, 1u << i);
            drawGrid(Pass9::kSquares, squaresPs, p->grid[Pass9::kDots], steps, 4);
            drawGrid(Pass9::kColumns, columnsPs, p->grid[Pass9::kDots], steps, 4);
        }
        d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xf);
        for (int i = Pass9::kDots; i < Pass9::kGrids; ++i) d->SetTexture(i, p->grid[i]);   // samplers 1 to 3
    }
    drawGrid(Pass9::kCells, cellsPs, p->copy, cellRegs, 3);
    for (DWORD i = 1; i <= 3; ++i) d->SetTexture(i, nullptr);

    // 2. Signal pass: the cells -> the first srcW x srcH texels of the signal texture (linear light, no sRGB write).
    d->SetRenderTarget(0, p->signalSurface);
    d->SetTexture(0, p->grid[Pass9::kCells]);
    d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    D3DVIEWPORT9 svp{0, 0, pp.srcW, pp.srcH, 0.0f, 1.0f};
    d->SetViewport(&svp);
    d->SetPixelShader(signalPs);
    const float sc[20] = {sg.row0[0], sg.row0[1], sg.row0[2], sg.row0[3], sg.row1[0], sg.row1[1], sg.row1[2], sg.row1[3],
                          sg.row2[0], sg.row2[1], sg.row2[2], sg.row2[3], 1.0f / sg.srcW, 1.0f / sg.srcH, (float)(sg.frame % 1024),
                          sg.black, sg.srcW, sg.srcH, sg.cable[2], sg.cable[3]};
    d->SetPixelShaderConstantF(0, sc, 5);
    float taps[kTapRegs][4];
    const int tapRegs = SignalTaps(sg, taps);
    d->SetPixelShaderConstantF(5, taps[0], tapRegs);
    draw(pp.srcW, pp.srcH);

    // 3. CRT pass: the signal texture -> the back buffer.
    d->SetRenderTarget(0, back);
    D3DVIEWPORT9 vp{0, 0, desc.Width, desc.Height, 0.0f, 1.0f};
    d->SetViewport(&vp);
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, p->srgbWrite ? TRUE : FALSE);
    d->SetTexture(0, p->signal);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    d->SetPixelShader(ps);
    const rt::CrtParams& cr = pp.crt;
    const float cc[32] = {cr.outRect[0], cr.outRect[1], cr.outRect[2], cr.outRect[3], cr.outW, cr.outH, cr.srcW, cr.srcH,
                          cr.texW, cr.texH, cr.scanStrength, cr.beamMin, cr.beamMax, cr.maskStrength, cr.maskHighlights,
                          cr.blur, cr.glow, cr.brightness, cr.curve, cr.convergence,
                          0.3275911f, 1.061405429f, -1.453152027f, 1.421413741f,      // c5, c6: crt_sm3.hlsl's fixed numbers
                          -0.284496736f, 0.254829592f, rt::FieldShift(cr.transpose), 5040.0f,
                          cr.bezelSize, cr.bezelReflect, cr.bezelGlow, cr.ditherStep};  // c7
    d->SetPixelShaderConstantF(0, cc, 8);
    draw(desc.Width, desc.Height);
    if (const int number = cr.decimateX >> 1) {   // the resolution's lines, while a shortcut changes them (NumberCell)
        std::vector<D3DRECT> cells[2];
        const LONG k = NumberScale(desc.Height);
        for (LONG y = kNumberLeft; y < kNumberLeft + kNumberH; ++y)
            for (LONG x = kNumberLeft; x < kNumberLeft + kNumberW; ++x)
                cells[NumberCell(number, x, y)].push_back({x * k, y * k, (x + 1) * k, (y + 1) * k});
        for (int i = 0; i < 2; ++i) d->Clear((DWORD)cells[i].size(), cells[i].data(), D3DCLEAR_TARGET, i ? 0xffffffff : 0xff000000, 1.0f, 0);
    }
    d->EndScene();
    if (timed) {
        timer.end->Issue(D3DISSUE_END);
        timer.freq->Issue(D3DISSUE_END);
        timer.disjoint->Issue(D3DISSUE_END);
        timer.issued = true;
    }

    state->Apply();
    for (DWORD i = 0; i < rtCount; ++i) {
        if (i == 0 && !rts[0]) continue;   // render target 0 can't be null
        d->SetRenderTarget(i, rts[i]);
        SafeRelease(rts[i]);
    }
    d->SetDepthStencilSurface(depth);
    SafeRelease(depth);
    // SetRenderTarget resets the viewport; the state block's is the game's.
    state->Apply();
    state->Release();
    rt::SetOutput(1);
    rt::NoteFrame(true, gpuMs);
    return true;
}

// True when the picture in the back buffer now has the filter.
bool FilterPicture(IDirect3DDevice9* d, IDirect3DSwapChain9* swap) {
    rt::PollHotkeys(kApiD3D9);
    IDirect3DSurface9* back = nullptr;
    bool drew = false;
    if (rt::Enabled() && SUCCEEDED(swap ? swap->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back)
                                        : d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && back) {
        ++tDepth;   // our own calls into the device (and its Release) are not the game's
        drew = Run(d, back);
        --tDepth;
        back->Release();
    }
    if (!drew) rt::NoteFrame(false, -1.0);
    return drew;
}

// from: as for NoteForFlatline.
void OnPresent(IDirect3DDevice9* d, IDirect3DSwapChain9* swap, void* from) {
    if (GlRecentlyPresented() || VulkanLayerActive()) return;
    NoteForFlatline(FilterPicture(d, swap), from);
}

// ---------------------------------------------------------------- hooks

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using PresentExFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
using SwapPresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*,
                                                  DWORD);
using ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using ResetExFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*);
using ReleaseFn = ULONG(STDMETHODCALLTYPE*)(IDirect3DDevice9*);

template <int N>
struct PresentHook : Shared<PresentFn, PresentHook<N>> {
    template <bool kFront>
    static HRESULT STDMETHODCALLTYPE Detour(IDirect3DDevice9* d, const RECT* s, const RECT* t, HWND w, const RGNDATA* r) {
        if (tDepth == 0) OnPresent(d, nullptr, __builtin_return_address(0));
        return GoOn<PresentHook, kFront>(d, s, t, w, r);
    }
};

template <int N>
struct PresentExHook : Shared<PresentExFn, PresentExHook<N>> {
    template <bool kFront>
    static HRESULT STDMETHODCALLTYPE Detour(IDirect3DDevice9Ex* d, const RECT* s, const RECT* t, HWND w, const RGNDATA* r,
                                            DWORD flags) {
        if (tDepth == 0 && !(flags & 0x00000004L /* D3DPRESENT_DONOTFLIP */)) OnPresent(d, nullptr, __builtin_return_address(0));
        return GoOn<PresentExHook, kFront>(d, s, t, w, r, flags);
    }
};

template <int N>
struct SwapPresentHook : Shared<SwapPresentFn, SwapPresentHook<N>> {
    template <bool kFront>
    static HRESULT STDMETHODCALLTYPE Detour(IDirect3DSwapChain9* sc, const RECT* s, const RECT* t, HWND w, const RGNDATA* r,
                                            DWORD flags) {
        if (tDepth == 0) {
            IDirect3DDevice9* d = nullptr;
            ++tDepth;
            const bool ok = SUCCEEDED(sc->GetDevice(&d)) && d;
            --tDepth;
            if (ok) {
                OnPresent(d, sc, __builtin_return_address(0));
                ++tDepth;
                d->Release();
                --tDepth;
            }
        }
        return GoOn<SwapPresentHook, kFront>(sc, s, t, w, r, flags);
    }
};

template <int N>
struct ResetHook : Shared<ResetFn, ResetHook<N>, false> {
    template <bool kFront>
    static HRESULT STDMETHODCALLTYPE Detour(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* pp) {
        DropPass(d);   // Reset fails while our D3DPOOL_DEFAULT objects exist
        return GoOn<ResetHook, kFront>(d, pp);
    }
};

template <int N>
struct ResetExHook : Shared<ResetExFn, ResetExHook<N>, false> {
    template <bool kFront>
    static HRESULT STDMETHODCALLTYPE Detour(IDirect3DDevice9Ex* d, D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* mode) {
        DropPass(d);
        return GoOn<ResetExHook, kFront>(d, pp, mode);
    }
};

template <int N>
struct ReleaseHook {
    static inline ReleaseFn original = nullptr;
    static ULONG STDMETHODCALLTYPE Detour(IDirect3DDevice9* d) {
        const ULONG n = original(d);
        if (tFreeing || tDepth > 0 || n == 0 || n > 64) return n;
        Pass9* p = nullptr;
        {
            std::lock_guard<std::mutex> lock(gPassMutex);
            auto it = gPasses.find(d);
            if (it == gPasses.end() || it->second->refs != n) return n;
            p = it->second;
            gPasses.erase(it);
        }
        // Only our objects hold the device now: free them, which lets the device go as the game expects.
        FreePass(p);
        return 0;
    }
};

template <template <int> class H>
bool HookAt9(void* target, const char* name) {
    static void* targets[3] = {};
    for (void* t : targets)
        if (t == target) return true;
    for (int i = 0; i < 3; ++i) {
        if (targets[i]) continue;
        const bool ok = i == 0   ? HookFor<H<0>>(target, name, 0)
                        : i == 1 ? HookFor<H<1>>(target, name, 0)
                                 : HookFor<H<2>>(target, name, 0);
        if (ok) targets[i] = target;
        return ok;
    }
    return false;
}

struct ProbeWindow9 {
    HWND hwnd = nullptr;
    ProbeWindow9() {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"PhosphorD3D9Probe";
        RegisterClassW(&wc);
        hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr,
                               wc.hInstance, nullptr);
    }
    ~ProbeWindow9() {
        if (hwnd) DestroyWindow(hwnd);
        UnregisterClassW(L"PhosphorD3D9Probe", GetModuleHandleW(nullptr));
    }
};

// IDirect3DDevice9: Release 2, Reset 16, Present 17, GetSwapChain 14. IDirect3DDevice9Ex: PresentEx 121, ResetEx 132.
// IDirect3DSwapChain9: Present 3.
void HookDevice(IDirect3DDevice9* device, bool ex) {
    void** v = VTable(device);
    HookAt9<ReleaseHook>(v[2], "IDirect3DDevice9::Release");
    HookAt9<ResetHook>(v[16], "IDirect3DDevice9::Reset");
    HookAt9<PresentHook>(v[17], "IDirect3DDevice9::Present");
    if (ex) {
        HookAt9<PresentExHook>(v[121], "IDirect3DDevice9Ex::PresentEx");
        HookAt9<ResetExHook>(v[132], "IDirect3DDevice9Ex::ResetEx");
    }
    IDirect3DSwapChain9* sc = nullptr;
    if (SUCCEEDED(device->GetSwapChain(0, &sc)) && sc) {
        HookAt9<SwapPresentHook>(VTable(sc)[3], "IDirect3DSwapChain9::Present");
        sc->Release();
    }
}

}  // namespace

// A throwaway device (and a Direct3D 9Ex one where Windows has it) on a hidden window.
bool InstallD3D9Hooks() {
    HMODULE d3d9 = GetModuleHandleW(L"d3d9.dll");
    if (!d3d9) return false;
    using CreateFn = IDirect3D9*(WINAPI*)(UINT);
    using CreateExFn = HRESULT(WINAPI*)(UINT, IDirect3D9Ex**);
    auto create = (CreateFn)(void*)GetProcAddress(d3d9, "Direct3DCreate9");
    auto createEx = (CreateExFn)(void*)GetProcAddress(d3d9, "Direct3DCreate9Ex");
    if (!create) return false;
    ProbeWindow9 window;
    if (!window.hwnd) return false;
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.BackBufferWidth = 64;
    pp.BackBufferHeight = 64;
    pp.BackBufferCount = 1;
    pp.hDeviceWindow = window.hwnd;
    bool ok = false;
    ++tDepth;
    if (IDirect3D9* d3d = create(D3D_SDK_VERSION)) {
        IDirect3DDevice9* device = nullptr;
        for (D3DDEVTYPE type : {D3DDEVTYPE_HAL, D3DDEVTYPE_NULLREF}) {
            if (SUCCEEDED(d3d->CreateDevice(D3DADAPTER_DEFAULT, type, window.hwnd,
                                            D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp, &device)) &&
                device)
                break;
        }
        if (device) {
            HookDevice(device, false);
            device->Release();
            ok = true;
        }
        d3d->Release();
    }
    IDirect3D9Ex* d3dex = nullptr;
    if (createEx && SUCCEEDED(createEx(D3D_SDK_VERSION, &d3dex)) && d3dex) {
        IDirect3DDevice9Ex* device = nullptr;
        if (SUCCEEDED(d3dex->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window.hwnd,
                                            D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp, nullptr,
                                            &device)) &&
            device) {
            HookDevice(device, true);
            device->Release();
            ok = true;
        }
        d3dex->Release();
    }
    --tDepth;
    if (!ok) Log("Direct3D 9: could not create a probe device; the filter stays off.");
    return ok;
}

}  // namespace phosphor::dx
