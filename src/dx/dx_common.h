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
bool Hook(void* target, void* detour, void** original, const char* name);
bool EnableHooks();

// Fullscreen-triangle vertex shader, HLSL.
extern const char kVertexHlsl[];
// Compiles HLSL with d3dcompiler_47.dll (part of Windows). api names the caller in the log.
// flags are added to the defaults (D3DCOMPILE_* values).
bool CompileHlsl(const char* src, size_t len, const char* target, std::vector<char>& out, const char* api,
                 unsigned flags = 0);
// Vertex shader and the two pixel shaders (signal pass, CRT pass) at shader model 4.0, for Direct3D 10 and 11
// (compiled once, on first use).
bool Sm4Shaders(const std::vector<char>** vs, const std::vector<char>** signalPs, const std::vector<char>** crtPs);

// What the game said about its swap chain's color space. known is false for swap chains made before Phosphor
// loaded, then the display decides.
struct ColorInfo {
    bool known = false;
    DXGI_COLOR_SPACE_TYPE space = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
};
// True when a 10-bit swap chain carries HDR10 rather than SDR.
bool IsHdr10(IDXGISwapChain* swap, const ColorInfo& color);

// How the Direct3D 10/11 pass handles a back buffer format: false if it doesn't (HDR or unusual).
// shaderSrgb: the shader decodes and encodes sRGB itself (UNORM and 10-bit formats); false for _SRGB formats,
// whose views do it in hardware.
bool PlanSdrFormat(DXGI_FORMAT format, IDXGISwapChain* swap, const ColorInfo& color, bool& shaderSrgb);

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

// True once Phosphor's Vulkan layer is in this process (a 64-bit game running on DXVK or another Vulkan
// translation): the layer filters the picture there, so the Direct3D and OpenGL passes stay out of the way.
bool VulkanLayerActive();

// Direct3D 9 and 9Ex: hooks the device's Present, Reset and Release. Called once d3d9.dll is in the game.
bool InstallD3D9Hooks();

}  // namespace phosphor::dx
