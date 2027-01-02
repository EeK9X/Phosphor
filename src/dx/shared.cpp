// The parts of the Direct3D passes that don't hook anything, shared by phosphor_dx.dll and phosphor_screen.exe
// (the screen-copy filter, which runs the Direct3D 11 pass over its own swap chain): shader compiling and the
// back buffer format rules.

#include "dx_common.h"

#include <d3dcompiler.h>

#include <atomic>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <vector>

#include "crt_ps40_hlsl.h"
#include "signal_ps40_hlsl.h"

namespace phosphor::dx {
thread_local int tDepth = 0;

const char kVertexHlsl[] = R"(
struct VSOut { float2 uv : TEXCOORD0; float4 pos : SV_Position; };
VSOut main(uint id : SV_VertexID) {
    VSOut o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.uv = p;
    o.pos = float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
    return o;
}
)";

namespace {
constexpr GUID kUnfilteredPicture{0x390432fa, 0x2e0a, 0x44b6, {0x98, 0x08, 0x76, 0x7f, 0xf3, 0x04, 0x62, 0xdc}};
constexpr GUID kPictureHasNoFilter{0x5cd8e02f, 0x2ec0, 0x48b5, {0x87, 0x75, 0xd2, 0xee, 0x26, 0xb2, 0x68, 0xbe}};   // a DWORD, 1

using SwapchainsFn = unsigned(*)();
std::atomic<SwapchainsFn> gLayerSwapchains{nullptr};

// Finds the layer once it is in the game, and keeps it there: it's asked again at every present.
SwapchainsFn LayerSwapchains() {
    SwapchainsFn fn = gLayerSwapchains.load(std::memory_order_acquire);
    if (fn) return fn;
    HMODULE layer = GetModuleHandleW(sizeof(void*) == 8 ? L"phosphor_layer.dll" : L"phosphor_layer32.dll");
    if (!layer || !(fn = (SwapchainsFn)GetProcAddress(layer, "PhosphorLayerSwapchains")) ||
        !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)fn, &layer))
        return nullptr;
    gLayerSwapchains.store(fn, std::memory_order_release);
    return fn;
}
}  // namespace

bool VulkanLayerDraws() {
    const SwapchainsFn fn = LayerSwapchains();
    return fn && fn() > 0;
}

bool VulkanLayerActive() {
    static std::atomic<ULONGLONG> waitUntil{0};
    static std::atomic<int> said{0};
    if (!LayerSwapchains()) return false;
    if (VulkanLayerDraws()) {
        if (said.exchange(1) != 1)
            Log("Phosphor's Vulkan layer is in this game (DXVK or similar): it filters the picture; the Direct3D/OpenGL "
                "passes stand aside.");
        return true;
    }
    // Vulkan is set up but shows nothing. DXVK makes its swap chain after the game's first presents, so give it time.
    ULONGLONG none = 0;
    const ULONGLONG now = GetTickCount64();
    waitUntil.compare_exchange_strong(none, now + 3000);
    if (now < waitUntil.load()) return true;
    if (said.exchange(2) != 2) Log("This game set Vulkan up but doesn't draw with it: the Direct3D/OpenGL passes filter it.");
    return false;
}

namespace {
std::atomic<bool> gFlatlineFiltered{false};

HMODULE Flatline() {
    static std::atomic<HMODULE> known{nullptr};   // it stays in the game until the game closes
    HMODULE m = known.load(std::memory_order_relaxed);
    if (!m && (m = GetModuleHandleW(sizeof(void*) == 8 ? L"FlatlinePacer.dll" : L"FlatlinePacer32.dll"))) known = m;
    return m;
}

bool In(HMODULE module, const void* code) {
    const auto* base = (const unsigned char*)module;
    const auto* nt = (const IMAGE_NT_HEADERS*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    return code >= base && code < base + nt->OptionalHeader.SizeOfImage;
}
}  // namespace

bool FlatlineLoaded() { return Flatline() != nullptr; }

bool FlatlineWindow(HWND window) {
    wchar_t name[32] = L"";
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    return pid == GetCurrentProcessId() && GetClassNameW(window, name, 32) &&
           (std::wcscmp(name, L"FlatlineMotionPresenter") == 0 || std::wcscmp(name, L"FlatlineHdrScreen") == 0);
}

void NoteForFlatline(bool filtered, void* from) {
    const HMODULE flatline = Flatline();
    if (!flatline) return;
    if (filtered && In(flatline, from)) filtered = false;
    // Another tool's hook may be in between.
    void* calls[16];
    for (int i = filtered ? RtlCaptureStackBackTrace(0, 16, calls, nullptr) : 0; i-- > 0 && filtered;) filtered = !In(flatline, calls[i]);
    gFlatlineFiltered.store(filtered, std::memory_order_relaxed);
}

bool FlatlineHasFilter() { return gFlatlineFiltered.load(std::memory_order_relaxed); }

void OfferUnfiltered(IDXGISwapChain* game, IUnknown* picture) { game->SetPrivateDataInterface(kUnfilteredPicture, picture); }

bool FlatlineSaysUnfiltered(IDXGISwapChain* flatline) {
    DWORD says = 0;
    UINT size = sizeof(says);
    return SUCCEEDED(flatline->GetPrivateData(kPictureHasNoFilter, &size, &says)) && says == 1;
}

bool AskLayer(rt::LayerFilter& filter) {
    using FilterFn = bool(*)(rt::LayerFilter*);
    static std::atomic<FilterFn> known{nullptr};   // the layer stays in the game (LayerSwapchains)
    FilterFn fn = known.load(std::memory_order_relaxed);
    if (!fn && VulkanLayerDraws())
        known = fn = (FilterFn)GetProcAddress(GetModuleHandleW(sizeof(void*) == 8 ? L"phosphor_layer.dll" : L"phosphor_layer32.dll"),
                                              "PhosphorLayerFilter");
    filter.size = sizeof(filter);
    return fn && fn(&filter);
}

bool CompileHlsl(const char* src, size_t len, const char* target, std::vector<char>& out, const char* api,
                 unsigned flags) {
    static pD3DCompile compile = nullptr;
    if (!compile) {
        HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
        if (compiler) compile = (pD3DCompile)GetProcAddress(compiler, "D3DCompile");
        if (!compile) {
            Log("%s: d3dcompiler_47.dll is missing; the filter stays off.", api);
            return false;
        }
    }
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    const ULONGLONG start = GetTickCount64();
    HRESULT hr = compile(src, len, "phosphor", nullptr, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3 | flags, 0,
                         &code, &errors);
    if (FAILED(hr) || !code) {
        // The messages aren't always null-terminated; keep the first lines only.
        const int n = errors ? (int)std::min<SIZE_T>(errors->GetBufferSize(), 600) : 0;
        Log("%s: shader %s did not compile (0x%08lx): %.*s", api, target, (unsigned long)hr, n,
            errors ? (const char*)errors->GetBufferPointer() : "");
        if (errors) errors->Release();
        return false;
    }
    out.assign((const char*)code->GetBufferPointer(), (const char*)code->GetBufferPointer() + code->GetBufferSize());
    code->Release();
    if (errors) errors->Release();
    // The game waits for it, so a slow one shows in the log.
    if (const ULONGLONG ms = GetTickCount64() - start; ms >= 100) Log("%s: shader %s took %llu ms to compile.", api, target, ms);
    return true;
}

bool Sm4Shaders(const std::vector<char>** vs, const std::vector<char>** signalPs, const std::vector<char>** crtPs) {
    static std::mutex m;
    static std::vector<char> v, sp, p;
    static int state = 0;   // 0 not tried, 1 ready, -1 failed
    std::lock_guard<std::mutex> lock(m);
    if (state == 0)
        state = CompileHlsl(kVertexHlsl, std::strlen(kVertexHlsl), "vs_4_0", v, "Direct3D 11/10") &&
                        CompileHlsl(signal_ps40_hlsl, sizeof(signal_ps40_hlsl) - 1, "ps_4_0", sp, "Direct3D 11/10") &&
                        CompileHlsl(crt_ps40_hlsl, sizeof(crt_ps40_hlsl) - 1, "ps_4_0", p, "Direct3D 11/10")
                    ? 1
                    : -1;
    *vs = &v;
    *signalPs = &sp;
    *crtPs = &p;
    return state == 1;
}

rt::PassParams MakeSwapParams(DXGI_FORMAT format, UINT width, UINT height, bool shaderSrgb, const ColorInfo& color) {
    if (color.fromLayer) return *color.fromLayer;
    rt::PassParams p = rt::MakeParams(width, height, shaderSrgb, shaderSrgb, format == DXGI_FORMAT_R10G10B10A2_UNORM ? 10 : 8);
    if (format == DXGI_FORMAT_R16G16B16A16_FLOAT || (format == DXGI_FORMAT_R10G10B10A2_UNORM && color.kind == HdrKind::kHdr10))
        rt::ApplyGameHdr(p, color.kind == HdrKind::kHdr10, color.whiteNits, color.peakNits);
    return p;
}

bool PlanFormat(DXGI_FORMAT format, const ColorInfo& color, bool& shaderSrgb) {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
        shaderSrgb = true;
        return true;
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        shaderSrgb = false;
        return true;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
        shaderSrgb = true;
        return color.kind == HdrKind::kSdr || (color.kind == HdrKind::kHdr10 && color.filterHdr);
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
        shaderSrgb = true;
        return color.kind == HdrKind::kScRgb && color.filterHdr;
    default:
        return false;
    }
}
uint8_t PixelLevel(DXGI_FORMAT format, const uint8_t* px) {
    if (format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        uint16_t h[3];
        std::memcpy(h, px, sizeof(h));
        return rt::LevelFloat(h);
    }
    uint32_t v;
    std::memcpy(&v, px, 4);
    return format == DXGI_FORMAT_R10G10B10A2_UNORM ? rt::Level10(v) : rt::Level8(px);
}

}  // namespace phosphor::dx
