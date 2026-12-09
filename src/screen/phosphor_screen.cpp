// phosphor_screen.exe: the screen-copy filter (0.22) for browsers and Store apps (Photos, Media Player), which
// Phosphor never loads anything into.
//
// Phosphor.exe starts it only while Videos > "Screen copy for browsers and apps" is on, and it quits with Phosphor.
// While an app on the list (screen_apps.txt) is in front and fills its screen (a video in full screen), it copies
// that screen with Desktop Duplication, runs the same Direct3D 11 pass as in games over the copy, and shows the
// result in a window on top that clicks pass through and that screen copies leave out (so it never copies itself).
// Anything else on screen, or the app in a window, is left alone. Videos with copy protection (DRM) come through
// the copy blacked out: the filter then steps aside and says so, so protected video always shows as it is.
// It uses the shared video look ([video]); Ctrl+F10 and the other in-game shortcuts work while it's showing.
//
// Tests (no screen copy under Wine): PHOSPHOR_SCREEN_TEST_SOURCE=1 draws a test card instead of copying the screen,
// and PHOSPHOR_SCREEN_DUMP=<file.bmp> saves the filtered picture (the first frame of a real copy, the 30th of the card).

#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#include <windows.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_6.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <thread>
#include <vector>

#include "../common/control.h"
#include "../common/settings.h"
#include "../common/version.h"
#include "../dx/dx_common.h"
#include "../layer/runtime.h"
#include "../layer/status.h"

using namespace phosphor;
using dx::SafeRelease;

namespace {

constexpr UINT WM_SCREEN_SHOW = WM_APP + 1;     // capture thread -> UI: the first filtered frame is up (wParam 1) / hide (0)
constexpr UINT WM_SCREEN_NOTICE = WM_APP + 2;   // capture thread -> UI: show a notice (wParam: Notice)
constexpr UINT_PTR kTimerNotice = 1, kTimerRecheck = 2;

enum Notice { kNoticeProtected = 1, kNoticeHdr = 2, kNoticeFailed = 3 };

HINSTANCE g_inst;
HWND g_main;      // message-only window: Phosphor.exe closes it to stop the filter
HWND g_overlay;   // the filtered picture, on top of the app
HWND g_notice;    // a short note at the bottom of the screen
std::wstring g_noticeText;
HWINEVENTHOOK g_hookFg, g_hookMove;
HWND g_target;    // the app window being filtered
HMONITOR g_monitor;
RECT g_monitorRect;
bool g_testSource = false;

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

// A listed app's window in front that covers its whole screen, or null.
HWND FilterTarget(HMONITOR* monitor, RECT* rect) {
    HWND w = GetForegroundWindow();
    if (!w || w == g_overlay || !IsWindowVisible(w) || IsIconic(w)) return nullptr;
    w = GetAncestor(w, GA_ROOT);
    HMONITOR m = MonitorFromWindow(w, MONITOR_DEFAULTTONULL);
    MONITORINFO mi{sizeof(mi)};
    if (!m || !GetMonitorInfoW(m, &mi)) return nullptr;
    RECT wr;
    if (!GetWindowRect(w, &wr)) return nullptr;
    const RECT& r = mi.rcMonitor;
    if (wr.left > r.left || wr.top > r.top || wr.right < r.right || wr.bottom < r.bottom) return nullptr;   // windowed
    const std::wstring exe = WindowExe(w);
    const int n = WideCharToMultiByte(CP_UTF8, 0, exe.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string u(n > 0 ? n - 1 : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, exe.c_str(), -1, u.data(), n, nullptr, nullptr);
    if (!IsScreenApp(u)) return nullptr;
    *monitor = m;
    *rect = r;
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

// A test card for the Wine tests: color bars over a gray ramp, letterboxed like a 4:3 video.
void DrawTestCard(ID3D11DeviceContext* ctx, ID3D11Texture2D* back, UINT w, UINT h, UINT64 frame) {
    std::vector<uint32_t> px((size_t)w * h, 0xff000000u);
    static const uint32_t bars[7] = {0xffc0c0c0, 0xffc0c000, 0xff00c0c0, 0xff00c000, 0xffc000c0, 0xffc00000, 0xff0000c0};
    const UINT pw = h * 4 / 3, x0 = (w - pw) / 2;
    for (UINT y = 0; y < h; ++y)
        for (UINT x = x0; x < x0 + pw && x < w; ++x) {
            const UINT u = x - x0;
            uint32_t c = bars[u * 7 / pw];
            if (y > h * 2 / 3) {
                const uint32_t g = (u * 255 / pw) & 0xff;
                c = 0xff000000u | (g << 16) | (g << 8) | g;
            }
            if (((frame / 30) & 1) && y < 8) c = 0xffffffff;   // changes now and then, like a video
            px[(size_t)y * w + x] = c;
        }
    ctx->UpdateSubresource(back, 0, nullptr, px.data(), w * 4, 0);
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
            for (UINT y = 0; y < d.Height; ++y) std::fwrite((const char*)m.pData + (size_t)y * m.RowPitch, 4, d.Width, f);
            std::fclose(f);
        }
        ctx->Unmap(s, 0);
    }
    s->Release();
}

void CaptureLoop(Capture* cap, HMONITOR monitor, HWND overlay, UINT w, UINT h) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IDXGIAdapter1* adapter = nullptr;
    IDXGIOutput1* output = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGIOutputDuplication* dup = nullptr;
    IDXGISwapChain1* swap = nullptr;
    IDCompositionDevice* dcomp = nullptr;
    IDCompositionTarget* target = nullptr;
    IDCompositionVisual* visual = nullptr;
    dx::Backend* pass = nullptr;
    bool shown = false, failed = true;
    UINT64 frames = 0;
    wchar_t dump[MAX_PATH] = {};
    GetEnvironmentVariableW(L"PHOSPHOR_SCREEN_DUMP", dump, MAX_PATH);

    do {
        const bool haveOutput = FindOutput(monitor, &adapter, &output);
        if (!haveOutput && !g_testSource) {
            rt::Log("Screen copy: no graphics output for this screen.");
            break;
        }
        if (haveOutput && IsHdrOutput(output)) {
            rt::Log("Screen copy: Windows HDR is on for this screen; the filter handles SDR only.");
            PostMessageW(g_main, WM_SCREEN_NOTICE, kNoticeHdr, 0);
            failed = false;
            break;
        }
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        HRESULT hr = D3D11CreateDevice(haveOutput ? adapter : nullptr, haveOutput ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
                                       nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 3, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
        if (FAILED(hr)) {
            rt::Log("Screen copy: no Direct3D 11 device (0x%08lx).", (unsigned long)hr);
            break;
        }
        if (!g_testSource) {
            hr = output->DuplicateOutput(dev, &dup);
            if (FAILED(hr)) {
                rt::Log("Screen copy: Windows can't copy this screen (0x%08lx).", (unsigned long)hr);
                break;
            }
        }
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
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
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
        rt::Log("Screen copy started: %ux%u%s.", w, h, g_testSource ? " (test card)" : "");

        bool protectedShown = false;
        while (!cap->stop.load()) {
            ID3D11Texture2D* back = nullptr;
            if (FAILED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back))) break;
            bool fresh = false, masked = false;
            if (g_testSource) {
                Sleep(16);
                DrawTestCard(ctx, back, w, h, frames);
                fresh = true;
            } else {
                DXGI_OUTDUPL_FRAME_INFO fi{};
                IDXGIResource* res = nullptr;
                hr = dup->AcquireNextFrame(100, &fi, &res);
                if (hr == DXGI_ERROR_ACCESS_LOST) {   // a mode change, the secure desktop: start the copy again
                    SafeRelease(dup);
                    back->Release();
                    if (FAILED(output->DuplicateOutput(dev, &dup))) break;
                    continue;
                }
                if (SUCCEEDED(hr)) {
                    masked = fi.ProtectedContentMaskedOut != 0;
                    ID3D11Texture2D* tex = nullptr;
                    if (fi.LastPresentTime.QuadPart && !masked &&
                        SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex))) {
                        D3D11_TEXTURE2D_DESC td;
                        tex->GetDesc(&td);
                        if (td.Width == w && td.Height == h && td.Format == DXGI_FORMAT_B8G8R8A8_UNORM) {
                            ctx->CopyResource(back, tex);
                            fresh = true;
                        }
                        tex->Release();
                    }
                    res->Release();
                    dup->ReleaseFrame();
                } else if (hr != DXGI_ERROR_WAIT_TIMEOUT) {
                    rt::Log("Screen copy: the copy stopped (0x%08lx).", (unsigned long)hr);
                    back->Release();
                    break;
                }
            }
            if (masked) {   // copy-protected video: never show a blacked-out copy over it
                if (shown) PostMessageW(g_main, WM_SCREEN_SHOW, 0, 0);
                shown = false;
                if (!protectedShown) {
                    protectedShown = true;
                    rt::Log("Screen copy: protected video (DRM) on screen; the filter steps aside.");
                    PostMessageW(g_main, WM_SCREEN_NOTICE, kNoticeProtected, 0);
                }
                back->Release();
                continue;
            }
            if (!fresh) {
                back->Release();
                rt::PollHotkeys(kApiD3D11);   // shortcuts still work on a still picture
                if (shown != rt::Enabled() && frames) {
                    shown = rt::Enabled();
                    PostMessageW(g_main, WM_SCREEN_SHOW, shown ? 1 : 0, 0);
                }
                continue;
            }
            back->Release();
            rt::PollHotkeys(kApiD3D11);
            const bool on = rt::Enabled();
            if (on) pass->Draw(swap, dx::ColorInfo{});
            else rt::NoteFrame(false, -1.0);
            // The test card changes every frame; a real screen copy only when the screen does.
            if (++frames == (g_testSource ? 30u : 1u) && dump[0]) {
                if (SUCCEEDED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back))) {
                    DumpBmp(dev, ctx, back, dump);
                    back->Release();
                }
            }
            swap->Present(g_testSource ? 1 : 0, 0);
            if (on != shown) {   // filter off (Ctrl+F10): the app shows as it is
                shown = on;
                PostMessageW(g_main, WM_SCREEN_SHOW, on ? 1 : 0, 0);
            }
        }
    } while (false);

    if (failed) PostMessageW(g_main, WM_SCREEN_NOTICE, kNoticeFailed, 0);
    if (shown) PostMessageW(g_main, WM_SCREEN_SHOW, 0, 0);
    delete pass;
    SafeRelease(visual);
    SafeRelease(target);
    SafeRelease(dcomp);
    SafeRelease(swap);
    SafeRelease(dup);
    SafeRelease(ctx);
    SafeRelease(dev);
    SafeRelease(output);
    SafeRelease(adapter);
    CoUninitialize();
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

void StartCapture(HWND target, HMONITOR monitor, const RECT& r) {
    StopCapture();
    g_target = target;
    g_monitor = monitor;
    g_monitorRect = r;
    SetWindowPos(g_overlay, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_HIDEWINDOW);
    g_capture = new Capture();
    g_capture->thread = std::thread(CaptureLoop, g_capture, monitor, g_overlay, (UINT)(r.right - r.left), (UINT)(r.bottom - r.top));
}

// Looks at the window in front again: start, keep or stop the filter.
void Recheck() {
    HMONITOR m = nullptr;
    RECT r{};
    HWND t = FilterTarget(&m, &r);
    if (t && t == g_target && m == g_monitor && EqualRect(&r, &g_monitorRect)) return;
    if (t) StartCapture(t, m, r);
    else if (g_capture) {
        rt::Log("Screen copy stopped: no listed app fills a screen.");
        StopCapture();
    }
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
        HFONT font = CreateFontW(-MulDiv(10, dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, DEFAULT_QUALITY, 0,
                                 L"Segoe UI");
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
    case kNoticeProtected: g_noticeText = L"Phosphor: this video is copy protected, so it plays without the CRT filter."; break;
    case kNoticeHdr: g_noticeText = L"Phosphor: turn off Windows HDR for this screen to use the CRT filter here."; break;
    default: g_noticeText = L"Phosphor: the CRT filter can't copy this screen, so the app shows as it is."; break;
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
    case WM_SCREEN_NOTICE:
        ShowNotice((int)wp);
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

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int) {
    g_inst = inst;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\PhosphorScreenCopy");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    wchar_t buf[8];
    g_testSource = GetEnvironmentVariableW(L"PHOSPHOR_SCREEN_TEST_SOURCE", buf, 8) > 0;

    // Quits with Phosphor: --parent <pid>.
    HANDLE parent = nullptr;
    if (const wchar_t* p = wcsstr(cmd, L"--parent ")) parent = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)_wtoi(p + 9));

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
    SetLayeredWindowAttributes(g_overlay, 0, 255, LWA_ALPHA);
    // Screen copies (this filter's own, screenshots, recordings) leave the window out. Without that (Windows 10
    // before 2004) the filter would copy its own picture, so it doesn't run.
    if (!SetWindowDisplayAffinity(g_overlay, WDA_EXCLUDEFROMCAPTURE) && !g_testSource) {
        rt::Log("Screen copy: this Windows version can't leave a window out of screen copies (Windows 10 2004 or later "
                "needed); the filter stays off.");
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
