#pragma once
// Shared by the parts of phosphor_dx.dll: the DXGI hooks with the Direct3D 12 pass (phosphor_dx.cpp), the
// Direct3D 11 and 10 passes (d3d11.cpp, d3d10.cpp), the OpenGL pass (opengl.cpp) and the Direct3D 9 pass
// (d3d9.cpp).

#define WIDL_EXPLICIT_AGGREGATE_RETURNS   // Direct3D methods that return structs use the MSVC convention
#include <windows.h>
#include <dxgi1_6.h>

#include <atomic>
#include <cstddef>
#include <string>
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
bool Hook(void* target, void* detour, void** original, const char* name);
bool EnableHooks();

// For the functions that show a picture or prepare for one: other tools in the game hook those too (hooks.cpp).
// kPicture: called for every picture.
template <typename F, typename Self, bool kPicture = true>
struct Shared {
    static constexpr bool picture = kPicture;
    static inline F original = nullptr;   // Windows' own function
    static inline F tool = nullptr;       // the tool that was there first, called when the game comes to Phosphor
    static inline F next = nullptr;       // on into the tool's function, when the game goes there first
    static inline std::atomic<unsigned> calls{0};
    static inline thread_local int inside = 0;   // tDepth for this function alone
};
struct SharedSpot {
    void *detour, *front;   // what the function itself and what the tool's function jumps to
    void **original, **tool, **next;
    std::atomic<unsigned>* calls;
    bool picture;
};
bool HookShared(void* target, const SharedSpot& spot, const char* name);
void WatchHooks();   // once a second
std::string ChangedHooks();   // for phosphor.log: the hooked functions another tool has written over

// H's detour is a template: <false> stands in for the function itself, <true> for the tool's.
template <typename H>
auto HookFor(void* target, const char* name, int) -> decltype(H::next, bool()) {
    return HookShared(target, {(void*)&H::template Detour<false>, (void*)&H::template Detour<true>, (void**)&H::original,
                               (void**)&H::tool, (void**)&H::next, &H::calls, H::picture}, name);
}
template <typename H>
bool HookFor(void* target, const char* name, long) { return Hook(target, (void*)&H::Detour, (void**)&H::original, name); }

// Inside such a detour, the call to the function.
template <typename H, bool kFront, typename... A>
auto GoOn(A... args) {
    H::calls.fetch_add(1, std::memory_order_relaxed);
    ++tDepth;
    ++H::inside;
    auto to = kFront ? H::next : H::original;
    if (!kFront && H::inside == 1)
        if (auto tool = __atomic_load_n(&H::tool, __ATOMIC_ACQUIRE)) to = tool;
    const auto result = to(args...);
    --H::inside;
    --tDepth;
    return result;
}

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
    const rt::PassParams* fromLayer = nullptr;   // Flatline's window in a Vulkan game: the layer's filter, which counts the frames too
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
    // (rt::NoteFrame / rt::SetOutput) whatever happens. False when it didn't draw.
    virtual bool Draw(IDXGISwapChain* swap, const ColorInfo& color) = 0;
    // The color space changed: decide the format again on the next present.
    virtual void Reset() = 0;
    // HDR output with the filter off: the game's picture into the real back buffer, unfiltered (Direct3D 11).
    virtual void PassThrough(IDXGISwapChain*) {}
    // After Draw drew: the picture as it was before that, not referenced (Direct3D 11).
    virtual IUnknown* Unfiltered() { return nullptr; }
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

// Flatline can show a game's pictures in a window of its own on top of the game: it copies each one while the game presents
// it. That window gets the filter only when the copy doesn't have it yet, which depends on who of the two hooked the
// present first.
bool FlatlineLoaded();
bool FlatlineWindow(HWND window);
// From a present hook, once per picture of the game. filtered: the picture that can be read there now has the filter.
// from: the hook's __builtin_return_address(0). When Flatline itself is calling, it took its copy before.
void NoteForFlatline(bool filtered, void* from);
bool FlatlineHasFilter();
// Flatline 2.26's steady motion moves the game's picture, and scanlines must not move with it. So it copies the picture
// without the filter, which Phosphor attaches to the game's swap chain during its present, and says so on its own.
// These two keys and what they hold are agreed with Flatline (its src/pacer/phosphor_link.h).
// picture: an ID3D11Texture2D, or an ID3D12Resource in the COMMON state with its copy submitted. Null takes it away.
void OfferUnfiltered(IDXGISwapChain* game, IUnknown* picture);
bool FlatlineSaysUnfiltered(IDXGISwapChain* flatline);   // false from older ones, which can't tell
// Vulkan games: the layer's filter for Flatline's window. False when there is none to draw.
bool AskLayer(rt::LayerFilter& filter);

// Direct3D 9 and 9Ex: hooks the device's Present, Reset and Release. Called once d3d9.dll is in the game.
bool InstallD3D9Hooks();

}  // namespace phosphor::dx
