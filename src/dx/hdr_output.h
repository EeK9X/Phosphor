#pragma once
// HDR output for SDR Direct3D 11 and 12 games (0.25 and 0.27). See hdr_output.cpp.

#include "dx_common.h"

namespace phosphor::dx::hdr {

// The display a converted swap chain shows on.
struct Output {
    float paperNits = 203.0f;   // Windows' SDR content brightness
    float peakNits = 1000.0f;   // the display's peak brightness
};

#ifdef PHOSPHOR_NO_HDR_OUTPUT
// phosphor_screen.exe shares the Direct3D 11 pass but has no swap chains of games.
inline bool Install(IDXGISwapChain*, bool) { return false; }
inline void OnNewSwapChain(IDXGISwapChain*) {}
inline bool Converted(IDXGISwapChain*) { return false; }
inline bool Target(IDXGISwapChain*, UINT, REFIID, void** real, void** standIn, Output*) {
    *real = nullptr;
    *standIn = nullptr;
    return false;
}
#else
// Hooks what HDR output needs for a swap chain of that API (once). False if it can't.
bool Install(IDXGISwapChain* swap, bool d3d12);
// A swap chain made after Phosphor loaded: converted right away when HDR output is on.
void OnNewSwapChain(IDXGISwapChain* swap);
// True while the swap chain is 16-bit float and the game draws into Phosphor's stand-ins.
bool Converted(IDXGISwapChain* swap);
// In phosphor_dx.cpp: waits until the GPU has finished our last Direct3D 12 pass on that swap chain, which reads the
// stand-ins.
void WaitForPasses(IDXGISwapChain* swap);
// For the passes: the real back buffer `index` to draw into and the game's picture in it (its stand-in), as `riid`
// (ID3D11Texture2D or ID3D12Resource), and the display. References are added; false when not converted.
bool Target(IDXGISwapChain* swap, UINT index, REFIID riid, void** real, void** standIn, Output* out);
// True inside Phosphor's own SetColorSpace1 calls.
bool OwnColorSpaceCall();
// True when the game's own SetColorSpace1 must not go through: the swap chain is converted. The color space is kept for
// when the game's own format comes back.
bool HoldColorSpace(IDXGISwapChain* swap, DXGI_COLOR_SPACE_TYPE space);
// Whether HDR output can take a swap chain of this format.
bool CanConvert(DXGI_FORMAT format);
// Whether the display under the swap chain's window has Windows HDR on; its peak and paper white.
bool DisplayHdr(HWND window, Output& out);
// The same for checking often: looks again only when Windows says the screens changed or the window is on another one.
bool DisplayHdrNow(HWND window, Output& out);
#endif

}  // namespace phosphor::dx::hdr
