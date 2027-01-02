#pragma once
// The display a game shows on, for HDR output. See hdr_display.cpp.

#include <windows.h>

namespace phosphor::dx::hdr {

// The display a converted swap chain shows on.
struct Output {
    float paperNits = 203.0f;   // Windows' SDR content brightness
    float peakNits = 1000.0f;   // the display's peak brightness
};

// Whether the display under the swap chain's window has Windows HDR on; its peak and paper white.
bool DisplayHdr(HWND window, Output& out);
// The same for checking often: looks again only when Windows says the screens changed or the window is on another one.
bool DisplayHdrNow(HWND window, Output& out);
// The tests' stand-in for an HDR display (PHOSPHOR_TEST_HDR_DISPLAY=1): no test machine has one. Nothing else sets it.
bool TestDisplay();
// Another HDR conversion is in the game: RenoDX, Luma, Special K or the AutoHDR add-on (by their files' names).
bool OtherHdrLoaded();

}  // namespace phosphor::dx::hdr
