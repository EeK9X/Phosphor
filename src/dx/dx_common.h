#pragma once
// Shared by the parts of phosphor_dx.dll: the DXGI hooks with the Direct3D 12 pass (phosphor_dx.cpp), the
// Direct3D 11 and 10 passes (d3d11.cpp, d3d10.cpp), the OpenGL pass (opengl.cpp) and the Direct3D 9 pass
// (d3d9.cpp).

#define WIDL_EXPLICIT_AGGREGATE_RETURNS   // Direct3D methods that return structs use the MSVC convention
#include <windows.h>
#include <dxgi1_6.h>

#include <cstddef>
#include <vector>

#include "../layer/runtime.h"
#include "hdr_kind.h"
#include "../layer/status.h"

namespace phosphor::dx {

using rt::Log;

template <typename T>
void SafeRelease(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

inline void** VTable(void* object) { return *static_cast<void***>(object); }

// >0 while this thread is inside one of our hooks: graphics runtimes call their own hooked functions internally
// (OpenGL drivers that present through DXGI, DXGI calling Present from Present1).
extern thread_local int tDepth;

// MinHook wrapper that logs failures. Hooks are switched on in one go by EnableHooks().
// next, for functions that show a picture or prepare for one: Phosphor stays in front there, next to other tools in the game
// (hooks.cpp). The outermost call then goes on to *next when it is set, and `original` is always Windows' own function.
bool Hook(void* target, void* detour, void** original, const char* name, void** next = nullptr);
bool EnableHooks();
void KeepHooks(void** next);   // after the outermost call of such a function
void WatchHooks();             // once a second

// Inside a detour with a `next`, for the call to the function itself.
template <typename F, typename... A>
auto GoOn(F original, F& next, A... args) {
    ++tDepth;
    F to = tDepth == 1 ? __atomic_load_n(&next, __ATOMIC_ACQUIRE) : nullptr;
    const auto result = (to ? to : original)(args...);
    if (--tDepth == 0) KeepHooks((void**)&next);
    return result;
}
// A detour class's `next` for Hook, null when it has none.
template <typename H>
auto NextOf(int) -> decltype((void**)&H::next) { return (void**)&H::next; }
template <typename H>
void** NextOf(...) { return nullptr; }

// Fullscreen-triangle vertex shader, HLSL.
extern const char kVertexHlsl[];
// Compiles HLSL with d3dcompiler_47.dll (part of Windows). api names the caller in the log.
// flags are added to the defaults (D3DCOMPILE_* values).
bool CompileHlsl(const char* src, size_t len, const char* target, std::vector<char>& out, const char* api,
                 unsigned flags = 0);
// Vertex shader and the two pixel shaders (signal pass, CRT pass) at shader model 4.0, for Direct3D 10 and 11
// (compiled once, on first use).
bool Sm4Shaders(const std::vector<char>** vs, const std::vector<char>** signalPs, const std::vector<char>** crtPs);

// Brightness 0..255 of one pixel of a back buffer format the passes take (PlanFormat), for probes; and its size in bytes.
uint8_t PixelLevel(DXGI_FORMAT format, const uint8_t* px);
inline size_t PixelBytes(DXGI_FORMAT format) { return format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4; }

// What the game said about its swap chain's color space. known is false for swap chains made before Phosphor
// loaded, then the display decides.
struct ColorInfo {
    bool known = false;
    DXGI_COLOR_SPACE_TYPE space = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    HdrKind kind = HdrKind::kSdr;   // what the picture holds (phosphor_dx.cpp's UpdateHdrKind)
    bool filterHdr = false;         // HDR pictures are filtered too (Experimental, with the HDR switch on)
    float whiteNits = 203.0f;       // for those: the game's normal white and the display's peak
    float peakNits = 1000.0f;
};

// The parameters for a frame of that swap chain: as rt::MakeParams, or for the game's own HDR. shaderSrgb: PlanFormat's.
rt::PassParams MakeSwapParams(DXGI_FORMAT format, UINT width, UINT height, bool shaderSrgb, const ColorInfo& color);

// How the passes handle a back buffer format: false if they don't (HDR that isn't filtered, or unusual).
// shaderSrgb: the shader decodes and encodes sRGB itself (UNORM and 10-bit formats); false for _SRGB formats,
// whose views do it in hardware.
bool PlanFormat(DXGI_FORMAT format, const ColorInfo& color, bool& shaderSrgb);

// A Direct3D 10 or 11 swap chain's pass. One per swap chain; it lives as long as the swap chain.
struct Backend {
    virtual ~Backend() = default;
    // Draws the CRT pass into the current back buffer, ahead of the present. Reports the frame to the runtime
    // (rt::NoteFrame / rt::SetOutput) whatever happens.
    virtual void Draw(IDXGISwapChain* swap, const ColorInfo& color) = 0;
    // The color space changed: decide the format again on the next present.
    virtual void Reset() = 0;
    // HDR output with the filter off: the game's picture into the real back buffer, unfiltered (Direct3D 11).
    virtual void PassThrough(IDXGISwapChain*) {}
};

// The pass for a swap chain's device, or null if the device is not that API.
Backend* NewD3D11Backend(IUnknown* device);
Backend* NewD3D10Backend(IUnknown* device);

// OpenGL: hooks wglSwapBuffers. Called once opengl32.dll is in the game.
bool InstallGlHooks();
// True when an OpenGL swap went through Phosphor in the last second. Some drivers present OpenGL through a
// DXGI swap chain underneath; that swap chain is then left alone so the picture isn't filtered twice.
bool GlRecentlyPresented();

// True once the game (or DXVK under it) shows its picture through Vulkan, where Phosphor's layer filters it.
bool VulkanLayerDraws();
// Asked at every present: true while the Direct3D and OpenGL passes must stay out of the layer's way. Some games only
// ask Vulkan about the graphics card and draw with something else: those are left to the passes after a few seconds.
bool VulkanLayerActive();

// Direct3D 9 and 9Ex: hooks the device's Present, Reset and Release. Called once d3d9.dll is in the game.
bool InstallD3D9Hooks();

}  // namespace phosphor::dx
