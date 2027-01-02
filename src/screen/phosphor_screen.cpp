// phosphor_screen.exe: the screen-copy filter (0.22) for browsers and Store apps (Photos, Media Player), which
// Phosphor never loads anything into.
//
// Phosphor.exe starts it only while Videos > "Screen copy for browsers and apps" is on, and it quits with Phosphor.
// While an app on the list (screen_apps.txt) is in front and fills its screen (a video in full screen), it copies
// that screen with Windows.Graphics.Capture (0.36; Desktop Duplication up to 0.31 only updated while the mouse moved
// on some PCs), runs the same Direct3D 11 pass as in games over the copy, and shows the result in a window on top that
// clicks pass through and that every screen copy leaves out (its own too). Not a copy of the app's window: Edge and
// Chrome send a window copy no new pictures while a video plays (GitHub's Windows runner, 0.36 tests). A picture the
// same as the one before (a paused video: Windows sends one each time the overlay changes) is found on the GPU and
// skipped, so the filter never runs on its own. Anything else on screen, or the app in a window, is left alone. Videos with copy protection (DRM) come
// through the copy black: the filter then steps aside and says so, so protected video always shows as it is.
// It also filters old games (0.43, DirectDraw and DirectX 8 and older) that Phosphor.exe names (--game <pid>, then
// kMsgScreenGame), with the game's own settings: rt::ActFor. Phosphor.exe never names one with anti-cheat.
// HDR (0.55, Experimental): with HDR on in the game's settings and an HDR screen, the copy is taken in 16-bit float
// scRGB, where SDR white sits at Windows' SDR brightness, turned back into the game's SDR picture (SdrPicture), and
// filtered into an scRGB swap chain, as src/dx/hdr_output.cpp does inside DirectX 11 games.
// Browsers and apps use the shared video look ([video]); Ctrl+F10 and the other in-game shortcuts work while it's showing.
//
// Tests (no screen copy under Wine): PHOSPHOR_SCREEN_TEST_SOURCE=1 draws a test card instead (with
// PHOSPHOR_SCREEN_TEST_BLANK=1 it goes black for a while, with PHOSPHOR_SCREEN_TEST_STILL=1 it never changes);
// PHOSPHOR_SCREEN_DUMP and PHOSPHOR_SCREEN_STATS: TestFiles.

#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#include <windows.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <dxgi1_6.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <thread>
#include <vector>

#include "../common/control.h"
#include "../common/settings.h"
#include "../common/system_dll.h"
#include "../common/uifont.h"
#include "../common/version.h"
#include "../dx/dx_common.h"
#include "../dx/hdr_output.h"
#include "../layer/runtime.h"
#include "../layer/status.h"
#include "wgc.h"

using namespace phosphor;
using dx::SafeRelease;

namespace {

constexpr UINT WM_SCREEN_SHOW = WM_APP + 1;     // capture thread -> UI: the first filtered frame is up (wParam 1) / hide (0)
constexpr UINT WM_SCREEN_NOTICE = WM_APP + 2;   // capture thread -> UI: show a notice (wParam: Notice)
constexpr UINT WM_SCREEN_AGAIN = WM_APP + 3;    // capture thread -> UI: start over, HDR goes on or off
constexpr UINT_PTR kTimerNotice = 1, kTimerRecheck = 2;

enum Notice { kNoticeProtected = 1, kNoticeFailed = 2 };

HINSTANCE g_inst;
HWND g_main;      // message-only window: Phosphor.exe closes it to stop the filter
HWND g_overlay;   // the filtered picture, on top of the app
HWND g_notice;    // a short note at the bottom of the screen
std::wstring g_noticeText;
HWINEVENTHOOK g_hookFg, g_hookMove;
HWND g_target;    // the app window being filtered
HMONITOR g_monitor;
RECT g_monitorRect;   // the screen
bool g_testSource = false;
DWORD g_game;     // the old game to filter in full screen, 0: none (Phosphor.exe says which)

// ---------------------------------------------------------------- which window to filter

std::wstring ProcessExe(DWORD pid) {
    std::wstring out;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return out;
    wchar_t buf[MAX_PATH];
    DWORD n = MAX_PATH;
    if (QueryFullProcessImageNameW(p, 0, buf, &n)) out = buf;
    CloseHandle(p);
    const size_t s = out.find_last_of(L"\\/");
    return s == std::wstring::npos ? out : out.substr(s + 1);
}

BOOL CALLBACK FindCoreWindow(HWND w, LPARAM out) {
    wchar_t cls[64];
    if (GetClassNameW(w, cls, 64) && wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0) {
        *reinterpret_cast<HWND*>(out) = w;
        return FALSE;
    }
    return TRUE;
}

// The program behind a top-level window. Store apps (UWP) show in a frame window of ApplicationFrameHost.exe;
// the app itself owns the CoreWindow inside it.
std::wstring WindowExe(HWND w) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    std::wstring exe = ProcessExe(pid);
    if (_wcsicmp(exe.c_str(), L"ApplicationFrameHost.exe") == 0) {
        HWND core = nullptr;
        EnumChildWindows(w, FindCoreWindow, reinterpret_cast<LPARAM>(&core));
        if (core) {
            DWORD cpid = 0;
            GetWindowThreadProcessId(core, &cpid);
            exe = ProcessExe(cpid);
        }
    }
    return exe;
}

// Phosphor's old game, or a listed app's window, in front that covers its whole screen, or null.
// rect: the screen; bounds: the window's picture (without the invisible resize border); game: the old game's exe name,
// empty for an app.
HWND FilterTarget(HMONITOR* monitor, RECT* rect, RECT* bounds, std::string* game) {
    HWND w = GetForegroundWindow();
    if (!w || w == g_overlay || !IsWindowVisible(w) || IsIconic(w)) return nullptr;
    w = GetAncestor(w, GA_ROOT);
    HMONITOR m = MonitorFromWindow(w, MONITOR_DEFAULTTONULL);
    MONITORINFO mi{sizeof(mi)};
    if (!m || !GetMonitorInfoW(m, &mi)) return nullptr;
    RECT wr;
    if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &wr, sizeof(wr))) && !GetWindowRect(w, &wr)) return nullptr;
    const RECT& r = mi.rcMonitor;
    if (wr.left > r.left || wr.top > r.top || wr.right < r.right || wr.bottom < r.bottom) return nullptr;   // windowed
    const std::wstring exe = WindowExe(w);
    const int n = WideCharToMultiByte(CP_UTF8, 0, exe.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string u(n > 0 ? n - 1 : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, exe.c_str(), -1, u.data(), n, nullptr, nullptr);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (g_game && pid == g_game) *game = u;
    else if (!ScreenFilterActive() || !IsScreenApp(u)) return nullptr;
    *monitor = m;
    *rect = r;
    *bounds = wr;
    return w;
}

// ---------------------------------------------------------------- capture and draw (own thread)

struct Capture {
    std::thread thread;
    std::atomic<bool> stop{false};
};
Capture* g_capture;

// The DXGI output (and its adapter) that shows a monitor.
bool FindOutput(HMONITOR monitor, IDXGIAdapter1** adapter, IDXGIOutput1** output) {
    IDXGIFactory1* f = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f))) return false;
    bool found = false;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; !found && f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
        IDXGIOutput* o = nullptr;
        for (UINT j = 0; !found && a->EnumOutputs(j, &o) != DXGI_ERROR_NOT_FOUND; ++j) {
            DXGI_OUTPUT_DESC d;
            if (SUCCEEDED(o->GetDesc(&d)) && d.Monitor == monitor &&
                SUCCEEDED(o->QueryInterface(__uuidof(IDXGIOutput1), (void**)output))) {
                *adapter = a;
                a->AddRef();
                found = true;
            }
            o->Release();
        }
        a->Release();
    }
    f->Release();
    return found;
}

bool IsHdrOutput(IDXGIOutput1* o) {
    IDXGIOutput6* o6 = nullptr;
    if (FAILED(o->QueryInterface(__uuidof(IDXGIOutput6), (void**)&o6))) return false;
    DXGI_OUTPUT_DESC1 d{};
    const bool hdr = SUCCEEDED(o6->GetDesc1(&d)) && d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    o6->Release();
    return hdr;
}

// A test card for the Wine tests: color bars over a gray ramp, letterboxed like a 4:3 video. With
// PHOSPHOR_SCREEN_TEST_BLANK set, frames 60 to 179 are all black (a stand-in for copy-protected video).
bool g_testBlank = false;
bool g_testStill = false;   // PHOSPHOR_SCREEN_TEST_STILL=1: the test card never changes (the change check skips it)
void DrawTestCard(ID3D11DeviceContext* ctx, ID3D11Texture2D* back, UINT w, UINT h, UINT64 frame) {
    std::vector<uint32_t> px((size_t)w * h, 0xff000000u);
    static const uint32_t bars[7] = {0xffc0c0c0, 0xffc0c000, 0xff00c0c0, 0xff00c000, 0xffc000c0, 0xffc00000, 0xff0000c0};
    const UINT pw = h * 4 / 3, x0 = (w - pw) / 2;
    const bool blank = g_testBlank && frame >= 60 && frame < 180;
    for (UINT y = 0; y < h && !blank; ++y)
        for (UINT x = x0; x < x0 + pw && x < w; ++x) {
            const UINT u = x - x0;
            uint32_t c = bars[u * 7 / pw];
            if (y > h * 2 / 3) {
                const uint32_t g = (u * 255 / pw) & 0xff;
                c = 0xff000000u | (g << 16) | (g << 8) | g;
            }
            if (!g_testStill && ((frame / 30) & 1) && y < 8) c = 0xffffffff;   // changes now and then, like a video
            px[(size_t)y * w + x] = c;
        }
    ctx->UpdateSubresource(back, 0, nullptr, px.data(), w * 4, 0);
}

float HalfToFloat(uint16_t h) {
    const int e = h >> 10 & 31, m = h & 1023;
    const float v = e == 0 ? std::ldexp((float)m, -24) : e == 31 ? 65504.0f : std::ldexp((float)(m + 1024), e - 25);
    return h & 0x8000 ? -v : v;
}

// A row of scRGB pixels as an SDR screen shows them: cut off at 1.0 and sRGB encoded.
void SdrRow(const uint16_t* px, UINT width, std::vector<uint32_t>& row) {
    row.resize(width);
    for (UINT x = 0; x < width; ++x, px += 4) {
        uint32_t out = 0xff;
        for (int c = 0; c < 3; ++c) {
            const float v = std::clamp(HalfToFloat(px[c]), 0.0f, 1.0f);
            out = out << 8 | (uint32_t)std::lround(255 * (v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f));
        }
        row[x] = out;
    }
}

// Saves the back buffer as a 32-bit BMP (tests).
void DumpBmp(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* back, const wchar_t* path) {
    D3D11_TEXTURE2D_DESC d;
    back->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d.MiscFlags = 0;
    ID3D11Texture2D* s = nullptr;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &s))) return;
    ctx->CopyResource(s, back);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(ctx->Map(s, 0, D3D11_MAP_READ, 0, &m))) {
        BITMAPFILEHEADER fh{};
        BITMAPINFOHEADER ih{};
        ih.biSize = sizeof(ih);
        ih.biWidth = (LONG)d.Width;
        ih.biHeight = -(LONG)d.Height;
        ih.biPlanes = 1;
        ih.biBitCount = 32;
        fh.bfType = 0x4d42;
        fh.bfOffBits = sizeof(fh) + sizeof(ih);
        fh.bfSize = fh.bfOffBits + d.Width * d.Height * 4;
        if (FILE* f = _wfopen(path, L"wb")) {
            std::fwrite(&fh, sizeof(fh), 1, f);
            std::fwrite(&ih, sizeof(ih), 1, f);
            std::vector<uint32_t> sdr;
            for (UINT y = 0; y < d.Height; ++y) {
                const char* row = (const char*)m.pData + (size_t)y * m.RowPitch;
                if (d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) SdrRow((const uint16_t*)row, d.Width, sdr), row = (const char*)sdr.data();
                std::fwrite(row, 4, d.Width, f);
            }
            std::fclose(f);
        }
        ctx->Unmap(s, 0);
    }
    s->Release();
}

// Copy-protected video (DRM) comes through a window capture as pure black, with no flag to say so. A picture that
// stays black in the middle (the middle 60 % of kBlankRows rows) is never drawn over: the filter steps aside, so
// protected video always shows as it is (and a black scene shows as it is, which looks the same). Each new copy's
// rows go to one of kBlankSlots small textures that the CPU reads once the GPU is done with them, never waiting.
constexpr UINT kBlankRows = 8, kBlankSlots = 4;
constexpr DWORD kBlankAsideMs = 400, kBlankNoticeMs = 3000;
// Whether a new copy differs from the one before, found on the GPU: a compute pass compares every pixel and sets a
// flag that comes back to the CPU (a few bytes; the wait is the pass itself, well under a millisecond on a GPU).
// Needs feature level 11 (compute shaders); without it every copy counts as new.
const char kCompareHlsl[] = R"(
Texture2D<float4> a : register(t0);
Texture2D<float4> b : register(t1);
RWBuffer<uint> differs : register(u0);
[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    a.GetDimensions(w, h);
    if (id.x < w && id.y < h && any(a.Load(int3(id.xy, 0)) != b.Load(int3(id.xy, 0)))) differs[0] = 1u;
}
)";

struct ChangeCheck {
    ID3D11Texture2D* pics[2] = {};   // the newest copy and the one before, in turn
    ID3D11ShaderResourceView* views[2] = {};
    ID3D11Buffer* flag = nullptr;
    ID3D11UnorderedAccessView* flagView = nullptr;
    ID3D11Buffer* readback = nullptr;
    ID3D11ComputeShader* cs = nullptr;
    UINT w = 0, h = 0;
    int cur = 0;
    bool have = false;   // pics[cur] holds a copy

    bool Init(ID3D11Device* dev, UINT width, UINT height) {
        if (dev->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
            rt::Log("Screen copy: Direct3D feature level %x, no compute shaders for the change check.", (unsigned)dev->GetFeatureLevel());
            return false;
        }
        w = width;
        h = height;
        std::vector<char> code;
        if (!dx::CompileHlsl(kCompareHlsl, sizeof(kCompareHlsl) - 1, "cs_5_0", code, "Screen copy")) return false;
        if (FAILED(dev->CreateComputeShader(code.data(), code.size(), nullptr, &cs))) {
            rt::Log("Screen copy: no compute shader for the change check.");
            return false;
        }
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w;
        d.Height = h;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        for (int i = 0; i < 2; ++i)
            if (FAILED(dev->CreateTexture2D(&d, nullptr, &pics[i])) || FAILED(dev->CreateShaderResourceView(pics[i], nullptr, &views[i])))
                return false;
        D3D11_BUFFER_DESC b{};
        b.ByteWidth = 16;
        b.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        if (FAILED(dev->CreateBuffer(&b, nullptr, &flag))) return false;
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format = DXGI_FORMAT_R32_UINT;
        u.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        u.Buffer.NumElements = 4;
        if (FAILED(dev->CreateUnorderedAccessView(flag, &u, &flagView))) return false;
        b.Usage = D3D11_USAGE_STAGING;
        b.BindFlags = 0;
        b.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        return SUCCEEDED(dev->CreateBuffer(&b, nullptr, &readback));
    }
    // Copies box of the frame into the next picture and says whether it differs from the last one.
    bool Take(ID3D11DeviceContext* ctx, ID3D11Texture2D* frame, const D3D11_BOX& box) {
        const int next = cur ^ 1;
        ctx->CopySubresourceRegion(pics[next], 0, 0, 0, 0, frame, 0, &box);
        bool differs = true;
        if (have) {
            const UINT zero[4] = {};
            ctx->ClearUnorderedAccessViewUint(flagView, zero);
            ID3D11ShaderResourceView* in[2] = {views[next], views[cur]};
            ctx->CSSetShader(cs, nullptr, 0);
            ctx->CSSetShaderResources(0, 2, in);
            ctx->CSSetUnorderedAccessViews(0, 1, &flagView, nullptr);
            ctx->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
            ID3D11ShaderResourceView* noIn[2] = {};
            ID3D11UnorderedAccessView* noOut = nullptr;
            ctx->CSSetShaderResources(0, 2, noIn);
            ctx->CSSetUnorderedAccessViews(0, 1, &noOut, nullptr);
            ctx->CSSetShader(nullptr, nullptr, 0);
            ctx->CopyResource(readback, flag);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (SUCCEEDED(ctx->Map(readback, 0, D3D11_MAP_READ, 0, &m))) {
                differs = *(const UINT*)m.pData != 0;
                ctx->Unmap(readback, 0);
            }
        }
        cur = next;
        have = true;
        return differs;
    }
    ID3D11Texture2D* Newest() const { return pics[cur]; }
    void Release() {
        for (int i = 0; i < 2; ++i) {
            SafeRelease(views[i]);
            SafeRelease(pics[i]);
        }
        SafeRelease(flagView);
        SafeRelease(flag);
        SafeRelease(readback);
        SafeRelease(cs);
    }
};

struct BlankCheck {
    ID3D11Texture2D* rows[kBlankSlots] = {};
    UINT width = 0;
    UINT64 next = 0, taken = 0;   // slots written / read
    ULONGLONG since = 0;          // when the black began (0: not black)

    void Release() {
        for (auto*& t : rows) SafeRelease(t);
    }
    // A new copy (w x h) in src: its rows go to a free slot.
    void Push(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* src, UINT w, UINT h) {
        if (!rows[0] || width != w * 6 / 10) {
            Release();
            width = w * 6 / 10;
            next = taken = 0;
            D3D11_TEXTURE2D_DESC d{};
            d.Width = width;
            d.Height = kBlankRows;
            d.MipLevels = d.ArraySize = 1;
            d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            d.SampleDesc.Count = 1;
            d.Usage = D3D11_USAGE_STAGING;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            for (auto*& t : rows)
                if (FAILED(dev->CreateTexture2D(&d, nullptr, &t))) {
                    Release();
                    return;
                }
        }
        if (next - taken >= kBlankSlots) return;   // all slots still on the GPU
        const UINT x0 = (w - width) / 2;
        for (UINT i = 0; i < kBlankRows; ++i) {
            const UINT y = h / 5 + (h * 3 / 5) * i / (kBlankRows - 1) - (i == kBlankRows - 1 ? 1 : 0);
            D3D11_BOX box{x0, y, 0, x0 + width, y + 1, 1};
            ctx->CopySubresourceRegion(rows[next % kBlankSlots], 0, 0, i, 0, src, 0, &box);
        }
        ++next;
    }
    // Reads the slots the GPU has finished, oldest first.
    void Poll(ID3D11DeviceContext* ctx) {
        while (rows[0] && taken < next) {
            D3D11_MAPPED_SUBRESOURCE m{};
            ID3D11Texture2D* t = rows[taken % kBlankSlots];
            if (FAILED(ctx->Map(t, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) return;
            uint8_t top = 0;
            for (UINT i = 0; i < kBlankRows; ++i) {
                const uint8_t* row = (const uint8_t*)m.pData + (size_t)i * m.RowPitch;
                for (UINT x = 0; x < width; x += 2) top = std::max(top, rt::Level8(row + x * 4));
            }
            ctx->Unmap(t, 0);
            ++taken;
            if (top > 2) since = 0;
            else if (!since) since = GetTickCount64();
        }
    }
    bool Aside() const { return since && GetTickCount64() - since >= kBlankAsideMs; }
    bool Long() const { return since && GetTickCount64() - since >= kBlankNoticeMs; }
};

// Sets an event when the window has a new frame (TypedEventHandler<Direct3D11CaptureFramePool, Object>).
struct FrameArrived final : wgc::IFrameArrivedHandler {
    HANDLE event;
    std::atomic<ULONG> refs{1};
    // Its own handle to the event: Windows may call Invoke on another thread while the copy is being closed.
    explicit FrameArrived(HANDLE e) : event(nullptr) {
        DuplicateHandle(GetCurrentProcess(), e, GetCurrentProcess(), &event, 0, FALSE, DUPLICATE_SAME_ACCESS);
    }
    ~FrameArrived() {
        if (event) CloseHandle(event);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (iid == __uuidof(IUnknown) || iid == wgc::IID_IFrameArrivedHandler || iid == wgc::IID_IAgileObject) {
            *out = static_cast<wgc::IFrameArrivedHandler*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs;
        if (!n) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE Invoke(wgc::IDirect3D11CaptureFramePool*, IInspectable*) override {
        SetEvent(event);
        return S_OK;
    }
};

// Activation factory of a Windows Runtime class.
template <class T>
HRESULT Factory(const wchar_t* cls, REFIID iid, T** out) {
    HSTRING_HEADER hdr;
    HSTRING name = nullptr;
    const HRESULT hr = WindowsCreateStringReference(cls, (UINT32)wcslen(cls), &hdr, &name);
    return FAILED(hr) ? hr : RoGetActivationFactory(name, iid, (void**)out);
}

template <class T>
void CloseRelease(T*& p) {
    if (!p) return;
    wgc::IClosable* c = nullptr;
    if (SUCCEEDED(p->QueryInterface(wgc::IID_IClosable, (void**)&c))) {
        c->Close();
        c->Release();
    }
    p->Release();
    p = nullptr;
}

// Windows shows the yellow "being captured" frame unless the program asked once to go without it (Windows 11).
void AskBorderless() {
    static bool asked = false;
    if (asked) return;
    asked = true;
    wgc::IGraphicsCaptureAccessStatics* access = nullptr;
    if (FAILED(Factory(L"Windows.Graphics.Capture.GraphicsCaptureAccess", wgc::IID_IGraphicsCaptureAccessStatics, &access))) return;
    IInspectable* op = nullptr;
    if (SUCCEEDED(access->RequestAccessAsync(wgc::kAccessBorderless, &op)) && op) {
        wgc::IAsyncInfo* info = nullptr;
        if (SUCCEEDED(op->QueryInterface(wgc::IID_IAsyncInfo, (void**)&info))) {
            int32_t status = 0, answer = -1;
            for (int i = 0; i < 200 && SUCCEEDED(info->get_Status(&status)) && status == 0; ++i) Sleep(10);
            if (status == 1) static_cast<wgc::IAccessOperation*>(op)->GetResults(&answer);
            static const char* answers[] = {"denied by Windows", "not declared", "denied by the user", "needs a prompt", "allowed"};
            rt::Log("Screen copy: asked Windows for no capture frame: %s.",
                    answer >= 0 && answer <= 4 ? answers[answer] : "no answer");
            info->Release();
        }
        op->Release();
    }
    access->Release();
}

// A Windows.Graphics.Capture copy of the screen (0.36): every new picture comes with an event, whether or not the mouse
// moves, and the overlay isn't in it (WDA_EXCLUDEFROMCAPTURE, checked at start).
struct ScreenCopy {
    HANDLE arrived = CreateEventW(nullptr, FALSE, FALSE, nullptr);   // set by Windows for each new frame
    wgc::EventToken token{};
    bool hooked = false;
    wgc::IDirect3DDevice* device = nullptr;
    wgc::IGraphicsCaptureItem* item = nullptr;
    wgc::IDirect3D11CaptureFramePool* pool = nullptr;
    wgc::IGraphicsCaptureSession* session = nullptr;
    wgc::SizeInt32 size{};
    UINT64 frames = 0;            // frames Windows handed over (the log compares them with the pictures used)
    wgc::SizeInt32 lastContent{};
    int32_t format = wgc::kPixelFormatB8G8R8A8;
    LONGLONG shownAt = 0;         // when Windows put the newest frame together (QueryPerformanceCounter time, in 100 ns)

    // Everything on that screen except the overlay (and other windows that ask to stay out of screen copies).
    HRESULT Start(ID3D11Device* dev, HMONITOR screen) {
        wgc::IGraphicsCaptureSessionStatics* sessions = nullptr;
        HRESULT hr = Factory(L"Windows.Graphics.Capture.GraphicsCaptureSession", wgc::IID_IGraphicsCaptureSessionStatics, &sessions);
        if (FAILED(hr)) return hr;
        boolean supported = 0;
        hr = sessions->IsSupported(&supported);
        sessions->Release();
        if (FAILED(hr) || !supported) return FAILED(hr) ? hr : E_NOTIMPL;
        wgc::IGraphicsCaptureItemInterop* interop = nullptr;
        hr = Factory(L"Windows.Graphics.Capture.GraphicsCaptureItem", wgc::IID_IGraphicsCaptureItemInterop, &interop);
        if (FAILED(hr)) return hr;
        hr = interop->CreateForMonitor(screen, wgc::IID_IGraphicsCaptureItem, (void**)&item);
        interop->Release();
        if (FAILED(hr)) return hr;
        if (FAILED(hr = item->get_Size(&size))) return hr;
        IDXGIDevice* dxgi = nullptr;
        IInspectable* inspectable = nullptr;
        if (FAILED(hr = dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgi))) return hr;
        hr = CreateDirect3D11DeviceFromDXGIDevice(dxgi, &inspectable);
        dxgi->Release();
        if (FAILED(hr)) return hr;
        hr = inspectable->QueryInterface(wgc::IID_IDirect3DDevice, (void**)&device);
        inspectable->Release();
        if (FAILED(hr)) return hr;
        wgc::IDirect3D11CaptureFramePoolStatics2* pools = nullptr;
        hr = Factory(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", wgc::IID_IDirect3D11CaptureFramePoolStatics2, &pools);
        if (FAILED(hr)) return hr;
        hr = pools->CreateFreeThreaded(device, format, 2, size, &pool);
        pools->Release();
        if (FAILED(hr)) return hr;
        FrameArrived* handler = new FrameArrived(arrived);
        hr = pool->add_FrameArrived(handler, &token);
        handler->Release();
        if (FAILED(hr)) return hr;
        hooked = true;
        if (FAILED(hr = pool->CreateCaptureSession(item, &session))) return hr;
        wgc::IGraphicsCaptureSession2* s2 = nullptr;   // the real pointer is drawn on top anyway
        if (SUCCEEDED(session->QueryInterface(wgc::IID_IGraphicsCaptureSession2, (void**)&s2))) {
            s2->put_IsCursorCaptureEnabled(0);
            s2->Release();
        }
        wgc::IGraphicsCaptureSession3* s3 = nullptr;   // no yellow frame around the screen (Windows 11)
        if (SUCCEEDED(session->QueryInterface(wgc::IID_IGraphicsCaptureSession3, (void**)&s3))) {
            AskBorderless();
            s3->put_IsBorderRequired(0);
            s3->Release();
        }
        // Windows 11 24H2 can hold back frames that come close together, and with its default it was seen to pass on only
        // about 50 a second (github.com/robmikh/Win32CaptureSample/issues/82). 1 ms lets every frame of any screen through.
        wgc::IGraphicsCaptureSession5* s5 = nullptr;
        if (SUCCEEDED(session->QueryInterface(wgc::IID_IGraphicsCaptureSession5, (void**)&s5))) {
            const HRESULT set = s5->put_MinUpdateInterval({10000});   // in 100 ns
            rt::Log("Screen copy: asked Windows for every frame (0x%08lx).", (unsigned long)set);
            s5->Release();
        }
        return session->StartCapture();
    }
    // The newest frame (null if none; older waiting ones are skipped), as a texture, and the size of the screen's
    // picture in it. The caller copies from it and then calls Done, which hands the frame back to Windows.
    wgc::IDirect3D11CaptureFrame* frame = nullptr;
    ID3D11Texture2D* Next(wgc::SizeInt32* content, HRESULT* error) {
        for (;;) {
            wgc::IDirect3D11CaptureFrame* newer = nullptr;
            *error = pool->TryGetNextFrame(&newer);
            if (FAILED(*error) || !newer) break;
            ++frames;
            CloseRelease(frame);
            frame = newer;
        }
        if (!frame) return nullptr;
        *error = S_OK;
        ID3D11Texture2D* tex = nullptr;
        wgc::IDirect3DSurface* surface = nullptr;
        frame->get_ContentSize(content);
        wgc::TimeSpan at{};
        if (SUCCEEDED(frame->get_SystemRelativeTime(&at))) shownAt = at.Duration;
        lastContent = *content;
        if (SUCCEEDED(frame->get_Surface(&surface))) {
            wgc::IDirect3DDxgiInterfaceAccess* access = nullptr;
            if (SUCCEEDED(surface->QueryInterface(wgc::IID_IDirect3DDxgiInterfaceAccess, (void**)&access))) {
                access->GetInterface(__uuidof(ID3D11Texture2D), (void**)&tex);
                access->Release();
            }
            surface->Release();
        }
        if (!tex) Done(nullptr);
        return tex;
    }
    void Done(ID3D11Texture2D* tex) {
        SafeRelease(tex);
        CloseRelease(frame);
        // The screen changed size: new buffers for the next frames.
        const wgc::SizeInt32 content = lastContent;
        if (content.Width > 0 && content.Height > 0 && (content.Width != size.Width || content.Height != size.Height)) {
            size = content;
            pool->Recreate(device, format, 2, size);
        }
    }
    void Stop() {
        CloseRelease(frame);
        CloseRelease(session);
        if (hooked) pool->remove_FrameArrived(token);
        hooked = false;
        CloseRelease(pool);
        SafeRelease(item);
        SafeRelease(device);
        CloseHandle(arrived);
    }
};

// Test files (all optional): PHOSPHOR_SCREEN_DUMP=<file.bmp> saves the first filtered picture (the 30th of the test
// card); with %d in the name it saves every 30th one (PHOSPHOR_SCREEN_DUMP_EVERY=<n>: every nth), up to 60 (geometry
// over time). PHOSPHOR_SCREEN_STATS=<file> gets "drawn=<n> copied=<n> aside=<0|1> looks=<n>" once a second.
struct TestFiles {
    wchar_t dump[MAX_PATH] = {}, stats[MAX_PATH] = {};
    bool series = false;
    UINT64 every = 30;
    ULONGLONG lastStats = 0;
    TestFiles() {
        GetEnvironmentVariableW(L"PHOSPHOR_SCREEN_DUMP", dump, MAX_PATH);
        GetEnvironmentVariableW(L"PHOSPHOR_SCREEN_STATS", stats, MAX_PATH);
        series = wcsstr(dump, L"%d") != nullptr;
        wchar_t n[16] = L"";
        if (GetEnvironmentVariableW(L"PHOSPHOR_SCREEN_DUMP_EVERY", n, 16)) every = std::clamp(_wtoi(n), 1, 1000);
    }
    void AfterDraw(ID3D11Device* dev, ID3D11DeviceContext* ctx, IDXGISwapChain1* swap, UINT64 drawn) {
        if (!dump[0]) return;
        const UINT64 first = g_testSource ? 30u : 1u;
        if (series ? (drawn % every != 0 || drawn > every * 60) : drawn != first) return;
        wchar_t path[MAX_PATH];
        if (series) swprintf(path, MAX_PATH, dump, (int)(drawn / every));
        else wcscpy(path, dump);
        ID3D11Texture2D* back = nullptr;
        if (SUCCEEDED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back))) {
            DumpBmp(dev, ctx, back, path);
            back->Release();
        }
    }
    void Stats(UINT64 drawn, UINT64 copied, bool aside, UINT64 looks) {
        if (!stats[0]) return;
        const ULONGLONG now = GetTickCount64();
        if (now - lastStats < 1000) return;
        lastStats = now;
        if (FILE* f = _wfopen(stats, L"wb")) {
            std::fprintf(f, "drawn=%llu copied=%llu aside=%d looks=%llu\r\n", (unsigned long long)drawn, (unsigned long long)copied,
                         aside ? 1 : 0, (unsigned long long)looks);
            std::fclose(f);
        }
    }
};

// HDR: the copy of an HDR screen turned back into the 8-bit picture the game drew. Windows put it on the screen as linear
// light with white at the SDR content brightness, so that is taken out again and the sRGB curve put back.
const char kToSdrHlsl[] = R"(
Texture2D<float4> screen : register(t0);
cbuffer Params : register(b0) { float4 scale; };
float4 main(float2 uv : TEXCOORD0, float4 pos : SV_Position) : SV_Target {
    float3 c = saturate(screen.Load(int3(pos.xy, 0)).rgb * scale.x);
    return float4(c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055, 1.0);
}
)";
struct SdrPicture {
    ID3D11Texture2D* tex = nullptr;   // what the pass reads (hdr::Target)
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11RasterizerState* rs = nullptr;
    ID3D11Buffer* cb = nullptr;
    dx::hdr::Output screen;

    bool Init(ID3D11Device* dev, UINT w, UINT h) {
        const std::vector<char>*v, *signal, *crt;
        static std::vector<char> p;
        if (!dx::Sm4Shaders(&v, &signal, &crt) ||
            (p.empty() && !dx::CompileHlsl(kToSdrHlsl, sizeof(kToSdrHlsl) - 1, "ps_4_0", p, "Screen copy")))
            return false;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w;
        d.Height = h;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        D3D11_BUFFER_DESC b{};
        b.ByteWidth = 16;
        b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_RASTERIZER_DESC r{};
        r.FillMode = D3D11_FILL_SOLID;
        r.CullMode = D3D11_CULL_NONE;
        r.DepthClipEnable = TRUE;
        return SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &tex)) && SUCCEEDED(dev->CreateRenderTargetView(tex, nullptr, &rtv)) &&
               SUCCEEDED(dev->CreateVertexShader(v->data(), v->size(), nullptr, &vs)) && SUCCEEDED(dev->CreateRasterizerState(&r, &rs)) &&
               SUCCEEDED(dev->CreatePixelShader(p.data(), p.size(), nullptr, &ps)) && SUCCEEDED(dev->CreateBuffer(&b, nullptr, &cb));
    }
    // white: where SDR white is in the copy.
    bool Take(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* copy, UINT w, UINT h, float white) {
        ID3D11ShaderResourceView* srv = nullptr;
        if (FAILED(dev->CreateShaderResourceView(copy, nullptr, &srv))) return false;
        const float scale[4] = {1.0f / white};
        ctx->UpdateSubresource(cb, 0, nullptr, scale, 0, 0);
        const D3D11_VIEWPORT view{0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f};
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(nullptr, 0);
        ctx->RSSetViewports(1, &view);
        ctx->RSSetState(rs);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &cb);
        ctx->PSSetShaderResources(0, 1, &srv);
        ctx->Draw(3, 0);
        ID3D11ShaderResourceView* none = nullptr;
        ID3D11RenderTargetView* noTarget = nullptr;
        ctx->PSSetShaderResources(0, 1, &none);
        ctx->OMSetRenderTargets(1, &noTarget, nullptr);
        srv->Release();
        return true;
    }
    void Release() {
        SafeRelease(cb);
        SafeRelease(rs);
        SafeRelease(ps);
        SafeRelease(vs);
        SafeRelease(rtv);
        SafeRelease(tex);
    }
};
SdrPicture* g_sdr;   // capture thread: the picture and screen for hdr::Target while the copy is HDR

// Whether the filter should show this game in HDR now.
bool WantHdr(HWND window, dx::hdr::Output& screen) {
    return kExperimentalBuild && g_game && rt::HdrOutputOn() && dx::hdr::DisplayHdrNow(window, screen);
}

// The look the pass draws with, as bytes to compare (the frame counter left out).
std::string LookOf(UINT w, UINT h) {
    rt::PassParams p = rt::MakeParams(w, h, false, false);
    p.signal.frame = 0;
    return std::string((const char*)&p, sizeof p);
}

// The picture the pass filters: the swap chain's image, or with HDR the SDR one beside it.
bool Picture(IDXGISwapChain1* swap, ID3D11Texture2D** out) {
    if (!g_sdr) return SUCCEEDED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)out));
    *out = g_sdr->tex;
    g_sdr->tex->AddRef();
    return true;
}

// window: the app's window (in front, filling the screen); w x h: the screen and the overlay.
void CaptureLoop(Capture* cap, HMONITOR monitor, HWND window, HWND overlay, UINT w, UINT h) {
    RoInitialize(RO_INIT_MULTITHREADED);
    IDXGIAdapter1* adapter = nullptr;
    IDXGIOutput1* output = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    ScreenCopy copy;
    BlankCheck blank;
    ChangeCheck change;
    ID3D11Texture2D* card = nullptr;   // the test card (tests)
    bool comparing = false;
    UINT64 unchanged = 0;
    IDXGISwapChain1* swap = nullptr;
    IDCompositionDevice* dcomp = nullptr;
    IDCompositionTarget* target = nullptr;
    IDCompositionVisual* visual = nullptr;
    dx::Backend* pass = nullptr;
    SdrPicture sdr;
    const bool hdr = WantHdr(window, sdr.screen);
    LONGLONG lag = 0;     // between Windows' picture and the filtered one leaving, added up, in 100 ns
    LARGE_INTEGER clock{};
    QueryPerformanceFrequency(&clock);
    bool shown = false, failed = true;
    UINT64 drawn = 0, copied = 0, looks = 0, timed = 0;
    TestFiles files;

    do {
        const bool haveOutput = FindOutput(monitor, &adapter, &output);
        const bool hdrScreen = haveOutput && IsHdrOutput(output);
        if (hdrScreen && !hdr) rt::Log("Screen copy: Windows HDR is on for this screen (the app's picture comes as SDR).");
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        HRESULT hr = D3D11CreateDevice(haveOutput ? adapter : nullptr, haveOutput ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
                                       nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 3, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
        if (FAILED(hr)) {
            rt::Log("Screen copy: no Direct3D 11 device (0x%08lx).", (unsigned long)hr);
            break;
        }
        if (hdr) {
            if (!sdr.Init(dev, w, h)) {
                rt::Log("Screen copy: could not set up HDR.");
                break;
            }
            g_sdr = &sdr;
            copy.format = wgc::kPixelFormatFp16;
            rt::Log("Screen copy: HDR output on (paper white %.0f nits, peak %.0f nits).", sdr.screen.paperNits, sdr.screen.peakNits);
        }
        if (!g_testSource) {
            hr = copy.Start(dev, monitor);
            if (FAILED(hr)) {
                rt::Log("Screen copy: Windows can't copy this screen (0x%08lx; Windows 10 1903 or later needed).", (unsigned long)hr);
                break;
            }
        }
        // Tests: the test card goes through the change check only when it holds still.
        comparing = (!g_testSource || g_testStill) && change.Init(dev, w, h);
        // The swap chain: through DirectComposition, so the window can let clicks through and stay out of screen copies.
        IDXGIDevice* dxgiDev = nullptr;
        IDXGIAdapter* dxgiAdapter = nullptr;
        IDXGIFactory2* factory = nullptr;
        dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev);
        dxgiDev->GetAdapter(&dxgiAdapter);
        dxgiAdapter->GetParent(__uuidof(IDXGIFactory2), (void**)&factory);
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = w;
        sd.Height = h;
        sd.Format = hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;   // float: scRGB without asking
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        using CreateFn = HRESULT(WINAPI*)(IDXGIDevice*, REFIID, void**);
        HMODULE dcompDll = LoadLibraryW(L"dcomp.dll");
        auto create = dcompDll ? (CreateFn)(void*)GetProcAddress(dcompDll, "DCompositionCreateDevice") : nullptr;
        if (create && SUCCEEDED(factory->CreateSwapChainForComposition(dev, &sd, nullptr, &swap)) &&
            SUCCEEDED(create(dxgiDev, __uuidof(IDCompositionDevice), (void**)&dcomp)) &&
            SUCCEEDED(dcomp->CreateTargetForHwnd(overlay, TRUE, &target)) && SUCCEEDED(dcomp->CreateVisual(&visual)) &&
            SUCCEEDED(visual->SetContent(swap)) && SUCCEEDED(target->SetRoot(visual)) && SUCCEEDED(dcomp->Commit())) {
        } else {
            SafeRelease(visual);
            SafeRelease(target);
            SafeRelease(dcomp);
            SafeRelease(swap);
            sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;   // no DirectComposition (Wine): a plain window swap chain
            sd.BufferCount = 1;
            hr = factory->CreateSwapChainForHwnd(dev, overlay, &sd, nullptr, nullptr, &swap);
            if (FAILED(hr)) rt::Log("Screen copy: no swap chain (0x%08lx).", (unsigned long)hr);
        }
        SafeRelease(factory);
        SafeRelease(dxgiAdapter);
        SafeRelease(dxgiDev);
        if (!swap) break;
        pass = dx::NewD3D11Backend(dev);
        if (!pass) break;
        failed = false;
        char cls[64] = "";
        GetClassNameA(window, cls, sizeof(cls));
        rt::Log("Screen copy started: %ux%u, %s (window class %s, copy %dx%d; %s).", w, h, g_testSource ? "test card" : "screen copy",
                cls, copy.size.Width, copy.size.Height,
                comparing ? "unchanged pictures skipped" : "every picture filtered: no compute shaders");

        // Ctrl+F10 and the other shortcuts work while the filtered app has the focus (it always has, not this one).
        DWORD appPid = 0;
        GetWindowThreadProcessId(window, &appPid);
        rt::SetShortcutProcess(appPid);

        bool noticed = false, asideLogged = false;
        bool misfitLogged = false;
        std::string lastLook;   // the look of the last drawn picture (LookOf)
        bool pending = false;   // the back buffer holds a copy not drawn yet (filter off, or aside, when it came)
        const ULONGLONG started = GetTickCount64();
        bool summary = false;   // one line in the log after 10 s: is the copy keeping up?
        while (!cap->stop.load()) {
            // Wait for a new frame of the screen (Windows says when), or 50 ms for the shortcuts and the black check.
            if (g_testSource) Sleep(16);
            else WaitForSingleObject(copy.arrived, 50);
            dx::hdr::Output screen;
            if (WantHdr(window, screen) != hdr) {
                PostMessageW(g_main, WM_SCREEN_AGAIN, 0, 0);
                break;
            }
            if (hdr) sdr.screen = screen;
            const float white = hdrScreen ? screen.paperNits / 80.0f : 1.0f;   // an HDR copy's; 1 for the tests' stand-in screen
            ID3D11Texture2D* back = nullptr;
            if (!Picture(swap, &back)) break;
            bool fresh = false;
            // A new picture of the whole screen in src: into the back buffer, unless it's the same as the one before
            // (the overlay changed, or a paused video): then there's nothing to do.
            auto take = [&](ID3D11Texture2D* src) {
                const D3D11_BOX box{0, 0, 0, w, h, 1};
                if (comparing && !change.Take(ctx, src, box)) {
                    ++unchanged;
                    return;
                }
                if (src != back) ctx->CopySubresourceRegion(back, 0, 0, 0, 0, src, 0, &box);
                fresh = true;
                blank.Push(dev, ctx, back, w, h);
            };
            if (g_testSource) {
                if (!card) {
                    D3D11_TEXTURE2D_DESC d{};
                    d.Width = w;
                    d.Height = h;
                    d.MipLevels = d.ArraySize = 1;
                    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    d.SampleDesc.Count = 1;
                    if (FAILED(dev->CreateTexture2D(&d, nullptr, &card))) {
                        back->Release();
                        break;
                    }
                }
                DrawTestCard(ctx, card, w, h, copied);
                take(card);
            } else {
                wgc::SizeInt32 content{};
                HRESULT err = S_OK;
                if (ID3D11Texture2D* tex = copy.Next(&content, &err)) {
                    D3D11_TEXTURE2D_DESC td;
                    tex->GetDesc(&td);
                    // Only whole pictures of the screen (a smaller one, during a resolution change, would leave
                    // older filtered pixels around it); the copy restarts with the new size.
                    if (content.Width == (LONG)w && content.Height == (LONG)h && td.Width >= w && td.Height >= h &&
                        td.Format == (hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM)) {
                        if (!hdr) take(tex);
                        else if (sdr.Take(dev, ctx, tex, w, h, white)) take(back);
                    } else if (!misfitLogged) {
                        misfitLogged = true;
                        rt::Log("Screen copy: a picture of the screen doesn't fit (content %dx%d, texture %ux%u, format %d).",
                                content.Width, content.Height, td.Width, td.Height, (int)td.Format);
                    }
                    copy.Done(tex);
                } else if (FAILED(err)) {
                    rt::Log("Screen copy: the copy stopped (0x%08lx).", (unsigned long)err);
                    back->Release();
                    break;
                }
            }
            back->Release();
            blank.Poll(ctx);
            rt::PollHotkeys(kApiD3D11);   // shortcuts work on a still picture too
            if (kExperimentalBuild && g_game) rt::SetHdrState(!rt::HdrOutputOn() ? kHdrOff : hdr ? kHdrActive : kHdrWaiting);
            if (fresh) {
                ++copied;
                pending = true;
            }
            const bool aside = blank.Aside();
            if (aside != asideLogged) {
                asideLogged = aside;
                rt::Log(aside ? "Screen copy: the picture is black in the copy (copy-protected video or a black scene); "
                                "the filter steps aside."
                              : "Screen copy: the picture is back; the filter is on it again.");
            }
            if (aside && blank.Long() && !noticed && !g_game) {   // an old game's black screen is just that
                noticed = true;
                PostMessageW(g_main, WM_SCREEN_NOTICE, kNoticeProtected, 0);
            }
            // Draw the newest copy: when it comes, or when the filter comes back on (Ctrl+F10, the end of a black
            // picture) over a window that hasn't changed since, so the overlay never shows an older picture.
            const bool on = rt::Enabled() && !aside;
            // A new look (the app, a shortcut) over a still picture: draw the newest copy again with it.
            if (drawn && !pending && comparing && change.have && LookOf(w, h) != lastLook) {
                ID3D11Texture2D* again = nullptr;
                if (Picture(swap, &again)) {
                    ctx->CopyResource(again, change.Newest());
                    again->Release();
                    pending = true;
                }
            }
            if (pending && on) {
                if (comparing) lastLook = LookOf(w, h);
                pass->Draw(swap, dx::ColorInfo{});
                files.AfterDraw(dev, ctx, swap, ++drawn);
                swap->Present(0, 0);
                pending = false;
                if (fresh && copy.shownAt) {
                    LARGE_INTEGER now;
                    QueryPerformanceCounter(&now);
                    lag += now.QuadPart / clock.QuadPart * 10000000 + now.QuadPart % clock.QuadPart * 10000000 / clock.QuadPart - copy.shownAt;
                    ++timed;
                }
            } else if (fresh) {
                rt::NoteFrame(false, -1.0);
            }
            files.Stats(drawn, copied, aside, ++looks);
            if (!summary && GetTickCount64() - started >= 10000) {
                summary = true;
                rt::Log("Screen copy: %llu new pictures in the first 10 s, %llu filtered (%llu frames from Windows, %llu the "
                        "same as the one before; the last %dx%d; %.1f ms from Windows' picture to the filtered one).",
                        (unsigned long long)copied, (unsigned long long)drawn,
                        (unsigned long long)copy.frames, (unsigned long long)unchanged, copy.lastContent.Width,
                        copy.lastContent.Height, timed ? lag / 10000.0 / timed : 0.0);
            }
            // Show the overlay once it holds a filtered picture; hide it while the filter is off (Ctrl+F10) or aside.
            const bool want = on && drawn > 0;
            if (want != shown) {
                shown = want;
                PostMessageW(g_main, WM_SCREEN_SHOW, want ? 1 : 0, 0);
            }
        }
    } while (false);

    if (failed) PostMessageW(g_main, WM_SCREEN_NOTICE, kNoticeFailed, 0);
    if (shown) PostMessageW(g_main, WM_SCREEN_SHOW, 0, 0);
    delete pass;
    g_sdr = nullptr;
    sdr.Release();
    blank.Release();
    change.Release();
    SafeRelease(card);
    rt::SetShortcutProcess(0);
    copy.Stop();
    SafeRelease(visual);
    SafeRelease(target);
    SafeRelease(dcomp);
    SafeRelease(swap);
    SafeRelease(ctx);
    SafeRelease(dev);
    SafeRelease(output);
    SafeRelease(adapter);
    RoUninitialize();
}

void StopCapture() {
    if (!g_capture) return;
    g_capture->stop = true;
    if (g_capture->thread.joinable()) g_capture->thread.join();
    delete g_capture;
    g_capture = nullptr;
    ShowWindow(g_overlay, SW_HIDE);
    g_target = nullptr;
}

void StartCapture(HWND target, HMONITOR monitor, const RECT& r, const std::string& game) {
    StopCapture();
    rt::ActFor(game, game.empty() ? 0 : g_game);
    g_target = target;
    g_monitor = monitor;
    g_monitorRect = r;
    SetWindowPos(g_overlay, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_HIDEWINDOW);
    g_capture = new Capture();
    g_capture->thread = std::thread(CaptureLoop, g_capture, monitor, target, g_overlay, (UINT)(r.right - r.left), (UINT)(r.bottom - r.top));
}

// Looks at the window in front again: start, keep or stop the filter.
void Recheck() {
    HMONITOR m = nullptr;
    RECT r{}, b{};
    std::string game;
    HWND t = FilterTarget(&m, &r, &b, &game);
    if (t && t == g_target && m == g_monitor && EqualRect(&r, &g_monitorRect)) return;
    if (t) StartCapture(t, m, r, game);
    else if (g_capture) {
        rt::Log("Screen copy stopped: no listed app or old game fills a screen.");
        const ULONGLONG from = GetTickCount64();
        StopCapture();
        HWND w = GetForegroundWindow();   // why, for reports: the window in front and its screen
        wchar_t cls[64] = L"";
        RECT wr{}, seen{};
        MONITORINFO mi{sizeof(mi)};
        if (w) GetClassNameW(w, cls, 64), GetWindowRect(w, &wr), DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &seen, sizeof(seen));
        GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTOPRIMARY), &mi);
        rt::Log("Screen copy: ended after %llu ms; in front %ls %ldx%ld at %ld,%ld, drawn %ldx%ld at %ld,%ld, on a %ldx%ld screen.",
                (unsigned long long)(GetTickCount64() - from), cls, wr.right - wr.left, wr.bottom - wr.top, wr.left, wr.top,
                seen.right - seen.left, seen.bottom - seen.top, seen.left, seen.top, mi.rcMonitor.right - mi.rcMonitor.left,
                mi.rcMonitor.bottom - mi.rcMonitor.top);
    }
    // An old game that isn't in full screen yet: look again every second, as some change windows without a word.
    if (g_game && !g_capture) SetTimer(g_main, kTimerRecheck, 1000, nullptr);
}

void CALLBACK OnWinEvent(HWINEVENTHOOK, DWORD event, HWND w, LONG obj, LONG, DWORD, DWORD) {
    if (obj != OBJID_WINDOW || !w || w == g_overlay || w == g_notice) return;
    if (event == EVENT_OBJECT_LOCATIONCHANGE && w != GetForegroundWindow() && w != g_target) return;
    // Settle first: apps switching to full screen move and resize a few times in a row.
    SetTimer(g_main, kTimerRecheck, 150, nullptr);
}

// ---------------------------------------------------------------- notice

LRESULT CALLBACK NoticeProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(32, 32, 36));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        const int dpi = (int)GetDpiForWindow(h);
        HFONT font = MakeUiFont(MulDiv(14, dpi, 96), FW_NORMAL);
        HGDIOBJ old = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(236, 236, 240));
        DrawTextW(dc, g_noticeText.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, old);
        DeleteObject(font);
        EndPaint(h, &ps);
        return 0;
    }
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(h, msg, wp, lp);
}

void ShowNotice(int which) {
    switch (which) {
    case kNoticeProtected: g_noticeText = L"Phosphor: this picture is black in the copy (copy-protected video?), so it plays without the CRT filter."; break;
    default: g_noticeText = L"Phosphor: the CRT filter can't copy this app, so it shows as it is."; break;
    }
    HMONITOR m = g_monitor ? g_monitor : MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(m, &mi);
    const UINT dpi = GetDpiForWindow(g_notice);
    const int w = MulDiv(560, (int)dpi, 96), h = MulDiv(40, (int)dpi, 96);
    const RECT& r = mi.rcMonitor;
    SetWindowPos(g_notice, HWND_TOPMOST, (r.left + r.right - w) / 2, r.bottom - h - MulDiv(48, (int)dpi, 96), w, h,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_notice, nullptr, TRUE);
    SetTimer(g_main, kTimerNotice, 5000, nullptr);
}

// ---------------------------------------------------------------- main window

LRESULT CALLBACK MainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_TIMER:
        KillTimer(h, wp);
        if (wp == kTimerNotice) ShowWindow(g_notice, SW_HIDE);
        else if (wp == kTimerRecheck) Recheck();
        return 0;
    case WM_SCREEN_SHOW:
        rt::Log("Screen copy: overlay %s.", !g_capture ? "not shown (copy stopped)" : wp ? "shown" : "hidden");
        if (g_capture) ShowWindow(g_overlay, wp ? SW_SHOWNOACTIVATE : SW_HIDE);
        if (wp) SetWindowPos(g_overlay, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return 0;
    case kMsgScreenGame:
        g_game = (DWORD)wp;
        if (!g_game) {   // the game ended or was switched off: its status block goes too
            StopCapture();
            rt::ActFor("", 0);
        }
        Recheck();
        return 0;
    case WM_SCREEN_NOTICE:
        ShowNotice((int)wp);
        return 0;
    case WM_SCREEN_AGAIN:
        StopCapture();
        Recheck();
        return 0;
    case WM_DISPLAYCHANGE:
        StopCapture();
        SetTimer(h, kTimerRecheck, 500, nullptr);
        return 0;
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

LRESULT CALLBACK OverlayProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

// For the Direct3D 11 pass (hdr_output.h).
bool dx::hdr::Target(IDXGISwapChain* swap, UINT index, REFIID riid, void** real, void** standIn, Output* out) {
    *real = *standIn = nullptr;
    if (!g_sdr || FAILED(swap->GetBuffer(index, riid, real))) return false;
    g_sdr->tex->AddRef();
    *standIn = g_sdr->tex;
    *out = g_sdr->screen;
    return true;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int) {
    UseSystemDllsOnly();
    g_inst = inst;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\PhosphorScreenCopy");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    wchar_t buf[8];
    g_testSource = GetEnvironmentVariableW(L"PHOSPHOR_SCREEN_TEST_SOURCE", buf, 8) > 0;
    g_testBlank = GetEnvironmentVariableW(L"PHOSPHOR_SCREEN_TEST_BLANK", buf, 8) > 0;
    g_testStill = GetEnvironmentVariableW(L"PHOSPHOR_SCREEN_TEST_STILL", buf, 8) > 0;

    // Quits with Phosphor: --parent <pid>.
    HANDLE parent = nullptr;
    if (const wchar_t* p = wcsstr(cmd, L"--parent ")) parent = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)_wtoi(p + 9));
    if (const wchar_t* g = wcsstr(cmd, L"--game ")) g_game = (DWORD)_wtoi(g + 7);

    rt::EnsureSettings();
    rt::Log("Screen copy filter %s running.", PHOSPHOR_VERSION_STRING);

    WNDCLASSW wc{};
    wc.hInstance = inst;
    wc.lpfnWndProc = MainProc;
    wc.lpszClassName = L"PhosphorScreenCopy";
    RegisterClassW(&wc);
    g_main = CreateWindowExW(0, wc.lpszClassName, L"Phosphor screen copy", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);

    wc.lpfnWndProc = OverlayProc;
    wc.lpszClassName = L"PhosphorScreenOverlay";
    wc.hCursor = nullptr;
    RegisterClassW(&wc);
    // On top, never active, clicks pass through (layered + transparent), no taskbar button, drawn only by
    // DirectComposition (no redirection bitmap).
    g_overlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW |
                                    WS_EX_NOREDIRECTIONBITMAP,
                                wc.lpszClassName, L"Phosphor screen copy", WS_POPUP, 0, 0, 100, 100, nullptr, nullptr, inst, nullptr);
    // Not quite opaque (254 of 255), as tested with Edge and Firefox: browsers (Chromium's occlusion check) never count
    // a layered window below full opacity as covering them, so they keep drawing every frame under it. The app's own
    // picture shows through at 0.4 %: nothing to see.
    SetLayeredWindowAttributes(g_overlay, 0, 254, LWA_ALPHA);
    // Every screen copy leaves the window out (Windows 10 2004 and later): screenshots and recordings show the app as
    // it is, and the filter's own copy of the screen never holds its own picture. Without it the filter would filter
    // its own output over and over, so it doesn't start (the test card under Wine has no copy to worry about).
    if (!SetWindowDisplayAffinity(g_overlay, WDA_EXCLUDEFROMCAPTURE) && !g_testSource) {
        rt::Log("Screen copy: Windows can't leave the overlay out of screen copies (Windows 10 2004 or later needed); "
                "the filter for browsers and apps stays off.");
        return 1;
    }

    wc.lpfnWndProc = NoticeProc;
    wc.lpszClassName = L"PhosphorScreenNotice";
    RegisterClassW(&wc);
    g_notice = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_LAYERED,
                               wc.lpszClassName, L"Phosphor", WS_POPUP, 0, 0, 100, 40, nullptr, nullptr, inst, nullptr);
    SetLayeredWindowAttributes(g_notice, 0, 235, LWA_ALPHA);
    SetWindowDisplayAffinity(g_notice, WDA_EXCLUDEFROMCAPTURE);

    g_hookFg = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnWinEvent, 0, 0,
                               WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    g_hookMove = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, OnWinEvent, 0, 0,
                                 WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    Recheck();

    MSG msg;
    for (;;) {
        const DWORD r = MsgWaitForMultipleObjects(parent ? 1 : 0, &parent, FALSE, INFINITE, QS_ALLINPUT);
        if (parent && r == WAIT_OBJECT_0) break;   // Phosphor quit
        bool quit = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) quit = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (quit) break;
    }
    StopCapture();
    UnhookWinEvent(g_hookFg);
    UnhookWinEvent(g_hookMove);
    rt::Log("Screen copy filter stopped.");
    if (parent) CloseHandle(parent);
    CloseHandle(single);
    return 0;
}
