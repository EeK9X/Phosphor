// Windows.Graphics.Capture (screen capture, Windows 10 1903 and later) for phosphor_screen.exe, declared at the ABI
// level because MinGW-w64 ships no complete header for it. The layouts and IIDs follow the Windows SDK metadata
// (windows.graphics.capture.idl, windows.graphics.capture.interop.idl, windows.graphics.directx.direct3d11.idl and
// its interop header); each interface lists every method in metadata order, so the vtables match.
#pragma once
#include <windows.h>
#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>
#include <cstdint>

namespace wgc {

struct SizeInt32 {
    int32_t Width, Height;
};
struct TimeSpan {
    int64_t Duration;
};
struct EventToken {
    int64_t value;
};
struct IFrameArrivedHandler;
constexpr int32_t kPixelFormatB8G8R8A8 = 87;   // DirectXPixelFormat::B8G8R8A8UIntNormalized
constexpr int32_t kPixelFormatFp16 = 10;       // R16G16B16A16Float: scRGB, 1.0 = 80 nits

// {A37624AB-8D5F-4650-9D3E-9EAE3D9BC670}
constexpr GUID IID_IDirect3DDevice = {0xa37624ab, 0x8d5f, 0x4650, {0x9d, 0x3e, 0x9e, 0xae, 0x3d, 0x9b, 0xc6, 0x70}};
struct IDirect3DDevice : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Trim() = 0;
};
struct IDirect3DSurface : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Description(void* value) = 0;
};
// {A9B3D012-3DF2-4EE3-B8D1-8695F457D3C1}
constexpr GUID IID_IDirect3DDxgiInterfaceAccess = {0xa9b3d012, 0x3df2, 0x4ee3, {0xb8, 0xd1, 0x86, 0x95, 0xf4, 0x57, 0xd3, 0xc1}};
struct IDirect3DDxgiInterfaceAccess : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetInterface(REFIID iid, void** object) = 0;
};

// {3628E81B-3CAC-4C60-B7F4-23CE0E0C3356}
constexpr GUID IID_IGraphicsCaptureItemInterop = {0x3628e81b, 0x3cac, 0x4c60, {0xb7, 0xf4, 0x23, 0xce, 0x0e, 0x0c, 0x33, 0x56}};
struct IGraphicsCaptureItemInterop : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateForWindow(HWND window, REFIID iid, void** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateForMonitor(HMONITOR monitor, REFIID iid, void** result) = 0;
};
// {79C3F95B-31F7-4EC2-A464-632EF5D30760}
constexpr GUID IID_IGraphicsCaptureItem = {0x79c3f95b, 0x31f7, 0x4ec2, {0xa4, 0x64, 0x63, 0x2e, 0xf5, 0xd3, 0x07, 0x60}};
struct IGraphicsCaptureItem : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(SizeInt32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Closed(IUnknown* handler, EventToken* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Closed(EventToken token) = 0;
};
struct IGraphicsCaptureSession : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE StartCapture() = 0;
};
// {2C39AE40-7D2E-5044-804E-8B6799D4CF9E} (Windows 10 2004)
constexpr GUID IID_IGraphicsCaptureSession2 = {0x2c39ae40, 0x7d2e, 0x5044, {0x80, 0x4e, 0x8b, 0x67, 0x99, 0xd4, 0xcf, 0x9e}};
struct IGraphicsCaptureSession2 : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_IsCursorCaptureEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsCursorCaptureEnabled(boolean value) = 0;
};
// {F2CDD966-22AE-5EA1-9596-3A289344C3BE} (Windows 10 build 20348, Windows 11)
constexpr GUID IID_IGraphicsCaptureSession3 = {0xf2cdd966, 0x22ae, 0x5ea1, {0x95, 0x96, 0x3a, 0x28, 0x93, 0x44, 0xc3, 0xbe}};
struct IGraphicsCaptureSession3 : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_IsBorderRequired(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsBorderRequired(boolean value) = 0;
};
// {67C0EA62-1F85-5061-925A-239BE0AC09CB} (Windows 11 24H2)
constexpr GUID IID_IGraphicsCaptureSession5 = {0x67c0ea62, 0x1f85, 0x5061, {0x92, 0x5a, 0x23, 0x9b, 0xe0, 0xac, 0x09, 0xcb}};
struct IGraphicsCaptureSession5 : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_MinUpdateInterval(TimeSpan* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_MinUpdateInterval(TimeSpan value) = 0;
};
// {2224A540-5974-49AA-B232-0882536F4CB5}
constexpr GUID IID_IGraphicsCaptureSessionStatics = {0x2224a540, 0x5974, 0x49aa, {0xb2, 0x32, 0x08, 0x82, 0x53, 0x6f, 0x4c, 0xb5}};
struct IGraphicsCaptureSessionStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE IsSupported(boolean* result) = 0;
};
struct IDirect3D11CaptureFrame : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Surface(IDirect3DSurface** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_SystemRelativeTime(TimeSpan* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ContentSize(SizeInt32* value) = 0;
};
struct IDirect3D11CaptureFramePool : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Recreate(IDirect3DDevice* device, int32_t format, int32_t buffers, SizeInt32 size) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryGetNextFrame(IDirect3D11CaptureFrame** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameArrived(IFrameArrivedHandler* handler, EventToken* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameArrived(EventToken token) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCaptureSession(IGraphicsCaptureItem* item, IGraphicsCaptureSession** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DispatcherQueue(IInspectable** value) = 0;
};
// {589B103F-6BBC-5DF5-A991-02E28B3B66D5} (Windows 10 1903): a frame pool that needs no dispatcher queue
constexpr GUID IID_IDirect3D11CaptureFramePoolStatics2 = {0x589b103f, 0x6bbc, 0x5df5, {0xa9, 0x91, 0x02, 0xe2, 0x8b, 0x3b, 0x66, 0xd5}};
struct IDirect3D11CaptureFramePoolStatics2 : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE CreateFreeThreaded(IDirect3DDevice* device, int32_t format, int32_t buffers, SizeInt32 size,
                                                         IDirect3D11CaptureFramePool** result) = 0;
};
// TypedEventHandler<Direct3D11CaptureFramePool, Object>, the FrameArrived handler. Its IID is the parameterized one
// Windows derives from the type signature (checked: the same derivation gives the documented IID of
// TypedEventHandler<GraphicsCaptureItem, Object>, E9C610C0-A68C-5BD9-8021-8589346EEEE2).
// {51A947F7-79CF-5A3E-A3A5-1289CFA6DFE8}
constexpr GUID IID_IFrameArrivedHandler = {0x51a947f7, 0x79cf, 0x5a3e, {0xa3, 0xa5, 0x12, 0x89, 0xcf, 0xa6, 0xdf, 0xe8}};
struct IFrameArrivedHandler : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(IDirect3D11CaptureFramePool* sender, IInspectable* args) = 0;
};
// {94EA2B94-E9CC-49E0-C0FF-EE64CA8F5B90}: callbacks may come on any thread
constexpr GUID IID_IAgileObject = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};

// {30D5A829-7FA4-4026-83BB-D75BAE4EA99E} Windows.Foundation.IClosable: frames, sessions and pools are closed, not just released
constexpr GUID IID_IClosable = {0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}};
struct IClosable : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

// Asking Windows once for a capture without the yellow border (Windows 11; a program that isn't a Store package is
// let through without a prompt, as for OBS). The answer comes as an IAsyncOperation; only its end is waited for.
// {743ED370-06EC-5040-A58A-901F0F757095}
constexpr GUID IID_IGraphicsCaptureAccessStatics = {0x743ed370, 0x06ec, 0x5040, {0xa5, 0x8a, 0x90, 0x1f, 0x0f, 0x75, 0x70, 0x95}};
constexpr int32_t kAccessBorderless = 0;   // GraphicsCaptureAccessKind::Borderless
struct IGraphicsCaptureAccessStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RequestAccessAsync(int32_t kind, IInspectable** operation) = 0;
};
// IAsyncOperation<AppCapabilityAccessStatus>, the object RequestAccessAsync returns (its methods after IInspectable's).
// Status: 0 denied by the system, 1 not declared by the app, 2 denied by the user, 3 user prompt needed, 4 allowed.
struct IAccessOperation : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(int32_t* status) = 0;
};
// {00000036-0000-0000-C000-000000000046} Windows.Foundation.IAsyncInfo
constexpr GUID IID_IAsyncInfo = {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
struct IAsyncInfo : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Id(uint32_t* id) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Status(int32_t* status) = 0;   // 0 started, then completed/canceled/error
    virtual HRESULT STDMETHODCALLTYPE get_ErrorCode(HRESULT* code) = 0;
    virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

}  // namespace wgc

extern "C" HRESULT WINAPI CreateDirect3D11DeviceFromDXGIDevice(IDXGIDevice* dxgiDevice, IInspectable** graphicsDevice);
