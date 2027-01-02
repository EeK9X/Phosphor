// Test stand-in for an OpenGL game. Runs under Wine or on Windows.
//   glgame.exe [--frames N | --seconds N] [--load PATH --load-at N] [--load-early] [--resize-at N] [--core] [--wgl]
//              [--status-out FILE] [--hold-at N] [--dither LINES]
// Draws color bars and a moving white box with scissored clears, swaps with SwapBuffers (gdi32), or with
// wglSwapBuffers when --wgl is given. --core makes an OpenGL 3.3 core context instead of a legacy one.
// Before each swap it sets a viewport, scissor box and clear color of its own, and checks after the swap that
// they are unchanged: Phosphor must never touch the game's context state.
// At the end it writes the Phosphor status block (if any) and the results to --status-out.

#include <windows.h>
#include <GL/gl.h>
#include <GL/wglext.h>

#include <cstdio>
#include <string>

#include "../src/layer/status.h"
#include "dither_picture.h"
#include "game_status.h"
#include "old_overlay.h"
#include "slow_start.h"

namespace {

int g_width = 1280, g_height = 720;
FILE* g_out;
bool g_letterbox = false;
int g_dither = 0;   // --dither: lines of dither_picture.h's picture, 0: the bars

void Fail(const char* what) {
    std::fprintf(g_out ? g_out : stderr, "FAIL %s (error %lu)\n", what, GetLastError());
    if (g_out) std::fclose(g_out);
    ExitProcess(1);
}

void Rect(int x, int y, int w, int h, float r, float g, float b) {
    glScissor(x, g_height - y - h, w, h);   // y from the top, as on screen
    glClearColor(r, g, b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

void Draw(int frame) {
    glEnable(GL_SCISSOR_TEST);
    glViewport(0, 0, g_width, g_height);
    if (g_dither) return DitherPicture(g_width, g_height, g_dither, frame, Rect);
    Rect(0, 0, g_width, g_height, 0.02f, 0.02f, 0.05f);
    const float bars[8][3] = {{1, 1, 1}, {1, 1, 0}, {0, 1, 1}, {0, 1, 0}, {1, 0, 1}, {1, 0, 0}, {0, 0, 1}, {0.2f, 0.2f, 0.2f}};
    for (int b = 0; b < 8; ++b)
        Rect(b * g_width / 8, 0, (b + 1) * g_width / 8 - b * g_width / 8, g_height / 2, bars[b][0], bars[b][1], bars[b][2]);
    const int x = 40 + (frame * 7) % (g_width - 280);
    Rect(x, g_height / 2 + 60, 200, 140, 1, 1, 1);
    if (g_letterbox) {   // black bars above and below, an eighth of the height each (the Auto picture shape test)
        Rect(0, 0, g_width, g_height / 8, 0, 0, 0);
        Rect(0, g_height - g_height / 8, g_width, g_height / 8, 0, 0, 0);
    }
}

void SetOwnState() {
    glViewport(1, 2, 3, 4);
    glScissor(5, 6, 7, 8);
    glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
}

bool OwnStateKept() {
    GLint vp[4] = {}, sc[4] = {};
    GLfloat cc[4] = {};
    glGetIntegerv(GL_VIEWPORT, vp);
    glGetIntegerv(GL_SCISSOR_BOX, sc);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, cc);
    return vp[0] == 1 && vp[3] == 4 && sc[0] == 5 && sc[3] == 8 && cc[1] == 0.5f && glIsEnabled(GL_SCISSOR_TEST) &&
           glGetError() == GL_NO_ERROR;
}

void Pump() {
    KeepFront(L"glgame");
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

}  // namespace

int main(int argc, char** argv) {
    int seconds = 0;   // --seconds: runs that long instead of --frames
    int frames = 300, loadAt = -1, resizeAt = -1, holdAt = -1;
    std::string oldOverlay, load, statusOut, slowStart;
    bool early = false, core = false, wgl = false;
    for (int a = 1; a < argc; ++a) {
        std::string k = argv[a];
        auto next = [&]() { return a + 1 < argc ? std::string(argv[++a]) : std::string(); };
        if (k == "--frames") frames = std::atoi(next().c_str());
        else if (k == "--front") g_keepFront = next() == "1";   // game_status.h
        else if (k == "--seconds") seconds = std::atoi(next().c_str()), frames = 0x7fffffff;
        else if (k == "--load") load = next();
        else if (k == "--load-at") loadAt = std::atoi(next().c_str());
        else if (k == "--resize-at") resizeAt = std::atoi(next().c_str());
        else if (k == "--hold-at") holdAt = std::atoi(next().c_str());
        else if (k == "--status-out") statusOut = next();
        else if (k == "--load-early") early = true;
        else if (k == "--core") core = true;
        else if (k == "--old-overlay") oldOverlay = next();   // old_overlay.h
        else if (k == "--slow-start") slowStart = next();   // slow_start.h
        else if (k == "--wgl") wgl = true;
        else if (k == "--letterbox") g_letterbox = true;
        else if (k == "--dither") g_dither = std::atoi(next().c_str());
    }
    g_out = statusOut.empty() ? stdout : std::fopen(statusOut.c_str(), "w");
    if (!g_out) g_out = stdout;

    auto loadModule = [&](const char* when) {
        std::wstring w(load.begin(), load.end());
        const bool ok = LoadLibraryW(w.c_str()) != nullptr;
        std::fprintf(g_out, "load %s %s: %s\n", load.c_str(), when, ok ? "ok" : "FAILED");
        std::fflush(g_out);
    };
    if (early && !load.empty()) {
        loadModule("before the context");   // opengl32.dll is already loaded (linked): the hooks go in now
        Sleep(3000);
    }

    WNDCLASSW wc{};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"glgame";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, L"glgame", L"OpenGL Test Game", WS_POPUP | (slowStart.empty() ? WS_VISIBLE : 0), 0, 0, g_width, g_height, nullptr,
                                nullptr, wc.hInstance, nullptr);
    if (!slowStart.empty()) SlowStart(hwnd, slowStart.c_str());
    HDC dc = GetDC(hwnd);
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 24;
    pfd.cAlphaBits = 8;
    pfd.cDepthBits = 24;
    const int pf = ChoosePixelFormat(dc, &pfd);
    if (!pf || !SetPixelFormat(dc, pf, &pfd)) Fail("pixel format");
    HGLRC rc = wglCreateContext(dc);
    if (!rc || !wglMakeCurrent(dc, rc)) Fail("wglCreateContext");
    if (core) {
        auto create = (PFNWGLCREATECONTEXTATTRIBSARBPROC)(void*)wglGetProcAddress("wglCreateContextAttribsARB");
        const int attribs[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 3, WGL_CONTEXT_MINOR_VERSION_ARB, 3,
                               WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB, 0};
        HGLRC c = create ? create(dc, nullptr, attribs) : nullptr;
        if (!c) Fail("core context");
        wglMakeCurrent(dc, c);
        wglDeleteContext(rc);
        rc = c;
    }
    std::fprintf(g_out, "context: %s\n", (const char*)glGetString(GL_VERSION));

    using SwapFn = BOOL(WINAPI*)(HDC);
    if (!oldOverlay.empty()) OldOverlay<SwapFn>::Install((void*)GetProcAddress(GetModuleHandleW(L"opengl32.dll"), "wglSwapBuffers"), oldOverlay.c_str());

    int swapFails = 0, stateLost = 0;
    bool resized = false;
    const ULONGLONG start = GetTickCount64();
    for (int f = 0; f < frames; ++f) {
        if (seconds > 0 && GetTickCount64() - start >= (ULONGLONG)seconds * 1000) frames = f + 1;   // this one is the last
        Pump();
        if (f == loadAt && !load.empty() && !early) loadModule(("at frame " + std::to_string(f)).c_str());
        if (f == resizeAt) {
            g_width = 1024;
            g_height = 768;
            SetWindowPos(hwnd, nullptr, 0, 0, g_width, g_height, SWP_NOZORDER);
            resized = true;
        }
        if (!oldOverlay.empty()) OldOverlay<SwapFn>::Tick();
        Draw(holdAt >= 0 && f >= holdAt ? holdAt : f);
        SetOwnState();
        if (!(wgl ? wglSwapLayerBuffers(dc, WGL_SWAP_MAIN_PLANE) : SwapBuffers(dc))) ++swapFails;
        if (!OwnStateKept()) ++stateLost;
        if (wglGetCurrentContext() != rc) ++stateLost;
    }
    glFinish();

    std::fprintf(g_out, "frames %d, present failures %d, resized %d, state lost %d\n", frames, swapFails, resized ? 1 : 0,
                 stateLost);
    if (!oldOverlay.empty()) std::fprintf(g_out, "old overlay calls %ld\n", OldOverlay<SwapFn>::calls.load());
    wchar_t name[64];
    std::swprintf(name, 64, L"Local\\PhosphorStatus-%lu", (unsigned long)GetCurrentProcessId());
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    if (h) {
        auto* s = (const phosphor::StatusBlock*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
        if (s)
            std::fprintf(g_out, "status: version %u enabled %u output %u api %u frames %llu gpuMs %.3f lines %u\n",
                         s->version, s->enabled, s->output, s->version >= 3 ? s->api : 0, (unsigned long long)s->frames,
                         s->gpuMs, s->sourceLines);
    } else {
        std::fprintf(g_out, "status: none\n");
    }
    if (g_out != stdout) std::fclose(g_out);
    return swapFails ? 2 : 0;
}
