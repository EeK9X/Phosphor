// The parts of the Direct3D passes that don't hook anything, shared by phosphor_dx.dll and phosphor_screen.exe
// (the screen-copy filter, which runs the Direct3D 11 pass over its own swap chain): shader compiling and the
// back buffer format rules.

#include "dx_common.h"

#include <d3dcompiler.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

#include "../common/system_dll.h"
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

bool VulkanLayerActive() {
    static std::atomic<bool> active{false};
    if (active.load(std::memory_order_relaxed)) return true;
    if (!GetModuleHandleW(L"phosphor_layer.dll")) return false;
    active.store(true, std::memory_order_relaxed);
    Log("Phosphor's Vulkan layer is in this game (DXVK or similar): it filters the picture; the Direct3D/OpenGL "
        "passes stand aside.");
    return true;
}

bool CompileHlsl(const char* src, size_t len, const char* target, std::vector<char>& out, const char* api,
                 unsigned flags) {
    static pD3DCompile compile = nullptr;
    if (!compile) {
        HMODULE compiler = SystemDll(L"d3dcompiler_47.dll");
        if (compiler) compile = (pD3DCompile)GetProcAddress(compiler, "D3DCompile");
        if (!compile) {
            Log("%s: d3dcompiler_47.dll is missing; the filter stays off.", api);
            return false;
        }
    }
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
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

bool IsHdr10(IDXGISwapChain* swap, const ColorInfo& color) {
    if (color.known) return color.space != DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    // Unknown (the swap chain was made before Phosphor loaded): with Windows HDR on, assume the game's HDR10 output.
    bool hdr = false;
    IDXGIOutput* out = nullptr;
    IDXGIOutput6* out6 = nullptr;
    if (SUCCEEDED(swap->GetContainingOutput(&out)) && out &&
        SUCCEEDED(out->QueryInterface(__uuidof(IDXGIOutput6), (void**)&out6)) && out6) {
        DXGI_OUTPUT_DESC1 d{};
        if (SUCCEEDED(out6->GetDesc1(&d))) hdr = d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    }
    SafeRelease(out6);
    SafeRelease(out);
    return hdr;
}

bool PlanSdrFormat(DXGI_FORMAT format, IDXGISwapChain* swap, const ColorInfo& color, bool& shaderSrgb) {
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
        return !IsHdr10(swap, color);
    default:
        return false;   // FP16 (scRGB HDR) and anything unusual
    }
}
}  // namespace phosphor::dx
