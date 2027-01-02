// Phosphor's pass for OpenGL games.
//
// Hooks wglSwapBuffers (Windows' SwapBuffers goes through it too). On each swap, Phosphor switches to an OpenGL
// context of its own that shares objects with the game's, so none of the game's state is touched:
//   1. a GPU fence in the game's context marks the end of the game's frame; Phosphor's context waits for it,
//   2. the back buffer is copied (resolved first if multisampled), the signal pass draws it into the signal texture
//      and the CRT pass draws that over the back buffer,
//   3. a second fence makes the game's context wait for that before the swap goes ahead.
// Both waits are on the GPU; the game's thread doesn't stop. Phosphor's context is current only inside the hook.
// Nothing links opengl32.dll: everything is looked up at run time, so Direct3D games never load it because of us.

#include "dx_common.h"

#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>

#include <atomic>
#include <mutex>
#include <vector>

#include "crt_frag_glsl.h"
#include "signal_frag_glsl.h"

namespace phosphor::dx {
namespace {

std::atomic<ULONGLONG> gLastSwap{0};

const char kVertexGlsl[] = R"(#version 330
out vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
}
)";

// The signal pass draws into a texture: there row 0 (the bottom in OpenGL) must hold the top line, as the CRT
// pass reads it, so this one doesn't flip.
const char kVertexGlslNoFlip[] = R"(#version 330
out vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p.x * 2.0 - 1.0, p.y * 2.0 - 1.0, 0.0, 1.0);
}
)";

// ---------------------------------------------------------------- functions, looked up at run time

struct GlFunctions {
    // opengl32.dll exports
    HGLRC(WINAPI* CreateContext)(HDC) = nullptr;
    BOOL(WINAPI* DeleteContext)(HGLRC) = nullptr;
    BOOL(WINAPI* MakeCurrent)(HDC, HGLRC) = nullptr;
    HGLRC(WINAPI* GetCurrentContext)() = nullptr;
    HDC(WINAPI* GetCurrentDC)() = nullptr;
    PROC(WINAPI* GetProcAddress)(LPCSTR) = nullptr;
    BOOL(WINAPI* ShareLists)(HGLRC, HGLRC) = nullptr;
    void(APIENTRY* GetIntegerv)(GLenum, GLint*) = nullptr;
    void(APIENTRY* Viewport)(GLint, GLint, GLsizei, GLsizei) = nullptr;
    void(APIENTRY* DrawArrays)(GLenum, GLint, GLsizei) = nullptr;
    void(APIENTRY* GenTextures)(GLsizei, GLuint*) = nullptr;
    void(APIENTRY* DeleteTextures)(GLsizei, const GLuint*) = nullptr;
    void(APIENTRY* BindTexture)(GLenum, GLuint) = nullptr;
    void(APIENTRY* TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*) = nullptr;
    void(APIENTRY* TexParameteri)(GLenum, GLenum, GLint) = nullptr;
    void(APIENTRY* Disable)(GLenum) = nullptr;
    void(APIENTRY* Flush)() = nullptr;
    void(APIENTRY* DrawBuffer)(GLenum) = nullptr;
    void(APIENTRY* ReadBuffer)(GLenum) = nullptr;
    void(APIENTRY* ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*) = nullptr;   // optional
    void(APIENTRY* PixelStorei)(GLenum, GLint) = nullptr;                                         // optional
    // OpenGL 2.0 and later, from wglGetProcAddress
    PFNWGLCREATECONTEXTATTRIBSARBPROC CreateContextAttribs = nullptr;
    PFNGLCREATESHADERPROC CreateShader = nullptr;
    PFNGLSHADERSOURCEPROC ShaderSource = nullptr;
    PFNGLCOMPILESHADERPROC CompileShader = nullptr;
    PFNGLGETSHADERIVPROC GetShaderiv = nullptr;
    PFNGLGETSHADERINFOLOGPROC GetShaderInfoLog = nullptr;
    PFNGLDELETESHADERPROC DeleteShader = nullptr;
    PFNGLCREATEPROGRAMPROC CreateProgram = nullptr;
    PFNGLATTACHSHADERPROC AttachShader = nullptr;
    PFNGLLINKPROGRAMPROC LinkProgram = nullptr;
    PFNGLGETPROGRAMIVPROC GetProgramiv = nullptr;
    PFNGLGETPROGRAMINFOLOGPROC GetProgramInfoLog = nullptr;
    PFNGLUSEPROGRAMPROC UseProgram = nullptr;
    PFNGLGETUNIFORMLOCATIONPROC GetUniformLocation = nullptr;
    PFNGLUNIFORM1IPROC Uniform1i = nullptr;
    PFNGLUNIFORM1FPROC Uniform1f = nullptr;
    PFNGLUNIFORM2FPROC Uniform2f = nullptr;
    PFNGLGENBUFFERSPROC GenBuffers = nullptr;
    PFNGLBINDBUFFERPROC BindBuffer = nullptr;
    PFNGLBUFFERDATAPROC BufferData = nullptr;
    PFNGLBINDBUFFERBASEPROC BindBufferBase = nullptr;
    PFNGLGETUNIFORMBLOCKINDEXPROC GetUniformBlockIndex = nullptr;
    PFNGLUNIFORMBLOCKBINDINGPROC UniformBlockBinding = nullptr;
    PFNGLACTIVETEXTUREPROC ActiveTexture = nullptr;
    PFNGLGENVERTEXARRAYSPROC GenVertexArrays = nullptr;
    PFNGLBINDVERTEXARRAYPROC BindVertexArray = nullptr;
    PFNGLGENFRAMEBUFFERSPROC GenFramebuffers = nullptr;
    PFNGLDELETEFRAMEBUFFERSPROC DeleteFramebuffers = nullptr;
    PFNGLBINDFRAMEBUFFERPROC BindFramebuffer = nullptr;
    PFNGLFRAMEBUFFERTEXTURE2DPROC FramebufferTexture2D = nullptr;
    PFNGLCHECKFRAMEBUFFERSTATUSPROC CheckFramebufferStatus = nullptr;
    PFNGLBLITFRAMEBUFFERPROC BlitFramebuffer = nullptr;
    PFNGLGETFRAMEBUFFERATTACHMENTPARAMETERIVPROC GetFramebufferAttachmentParameteriv = nullptr;
    PFNGLFENCESYNCPROC FenceSync = nullptr;
    PFNGLWAITSYNCPROC WaitSync = nullptr;
    PFNGLDELETESYNCPROC DeleteSync = nullptr;
    PFNGLGENQUERIESPROC GenQueries = nullptr;
    PFNGLBEGINQUERYPROC BeginQuery = nullptr;
    PFNGLENDQUERYPROC EndQuery = nullptr;
    PFNGLGETQUERYOBJECTIVPROC GetQueryObjectiv = nullptr;
    PFNGLGETQUERYOBJECTUI64VPROC GetQueryObjectui64v = nullptr;
    // Black-bar probes (Auto picture shape): optional
    PFNGLCLIENTWAITSYNCPROC ClientWaitSync = nullptr;
    PFNGLMAPBUFFERRANGEPROC MapBufferRange = nullptr;
    PFNGLUNMAPBUFFERPROC UnmapBuffer = nullptr;
    PFNGLDELETEBUFFERSPROC DeleteBuffers = nullptr;
    bool modern = false;   // everything above was found
} gl;

template <typename T>
bool Export(HMODULE m, const char* name, T& out) {
    out = reinterpret_cast<T>(reinterpret_cast<void*>(::GetProcAddress(m, name)));
    return out != nullptr;
}

template <typename T>
bool Extension(const char* name, T& out) {
    PROC p = gl.GetProcAddress(name);
    const auto v = reinterpret_cast<intptr_t>(p);
    if (v == 0 || v == 1 || v == 2 || v == 3 || v == -1) {   // the failure values some drivers return
        out = nullptr;
        return false;
    }
    out = reinterpret_cast<T>(reinterpret_cast<void*>(p));
    return true;
}

// Needs a current context (the game's).
bool LoadModern() {
    static bool tried = false;
    if (tried) return gl.modern;
    tried = true;
    bool ok = true;
    ok &= Extension("wglCreateContextAttribsARB", gl.CreateContextAttribs) || true;   // optional
    ok &= Extension("glCreateShader", gl.CreateShader);
    ok &= Extension("glShaderSource", gl.ShaderSource);
    ok &= Extension("glCompileShader", gl.CompileShader);
    ok &= Extension("glGetShaderiv", gl.GetShaderiv);
    ok &= Extension("glGetShaderInfoLog", gl.GetShaderInfoLog);
    ok &= Extension("glDeleteShader", gl.DeleteShader);
    ok &= Extension("glCreateProgram", gl.CreateProgram);
    ok &= Extension("glAttachShader", gl.AttachShader);
    ok &= Extension("glLinkProgram", gl.LinkProgram);
    ok &= Extension("glGetProgramiv", gl.GetProgramiv);
    ok &= Extension("glGetProgramInfoLog", gl.GetProgramInfoLog);
    ok &= Extension("glUseProgram", gl.UseProgram);
    ok &= Extension("glGetUniformLocation", gl.GetUniformLocation);
    ok &= Extension("glUniform1i", gl.Uniform1i);
    ok &= Extension("glUniform1f", gl.Uniform1f);
    ok &= Extension("glUniform2f", gl.Uniform2f);
    ok &= Extension("glGenBuffers", gl.GenBuffers);
    ok &= Extension("glBindBuffer", gl.BindBuffer);
    ok &= Extension("glBufferData", gl.BufferData);
    ok &= Extension("glBindBufferBase", gl.BindBufferBase);
    ok &= Extension("glGetUniformBlockIndex", gl.GetUniformBlockIndex);
    ok &= Extension("glUniformBlockBinding", gl.UniformBlockBinding);
    ok &= Extension("glActiveTexture", gl.ActiveTexture);
    ok &= Extension("glGenVertexArrays", gl.GenVertexArrays);
    ok &= Extension("glBindVertexArray", gl.BindVertexArray);
    ok &= Extension("glGenFramebuffers", gl.GenFramebuffers);
    ok &= Extension("glDeleteFramebuffers", gl.DeleteFramebuffers);
    ok &= Extension("glBindFramebuffer", gl.BindFramebuffer);
    ok &= Extension("glFramebufferTexture2D", gl.FramebufferTexture2D);
    ok &= Extension("glCheckFramebufferStatus", gl.CheckFramebufferStatus);
    ok &= Extension("glBlitFramebuffer", gl.BlitFramebuffer);
    ok &= Extension("glGetFramebufferAttachmentParameteriv", gl.GetFramebufferAttachmentParameteriv);
    ok &= Extension("glFenceSync", gl.FenceSync);
    ok &= Extension("glWaitSync", gl.WaitSync);
    ok &= Extension("glDeleteSync", gl.DeleteSync);
    // Timing is optional
    Extension("glGenQueries", gl.GenQueries);
    Extension("glBeginQuery", gl.BeginQuery);
    Extension("glEndQuery", gl.EndQuery);
    Extension("glGetQueryObjectiv", gl.GetQueryObjectiv);
    Extension("glGetQueryObjectui64v", gl.GetQueryObjectui64v);
    Extension("glClientWaitSync", gl.ClientWaitSync);
    Extension("glMapBufferRange", gl.MapBufferRange);
    Extension("glUnmapBuffer", gl.UnmapBuffer);
    Extension("glDeleteBuffers", gl.DeleteBuffers);
    gl.modern = ok;
    if (!ok) Log("OpenGL: the driver lacks OpenGL 3.3; the filter stays off.");
    return ok;
}

// ---------------------------------------------------------------- per window

constexpr int kTimers = 4;

struct Target {
    HWND window = nullptr;
    HGLRC ours = nullptr;
    HGLRC game = nullptr;            // the game context ours shares with
    bool failed = false;
    bool copyFailed = false;   // only the frame copy failed: retried
    rt::RetryGate retry;
    bool loggedUnsupported = false;
    // Built once per context
    GLuint program = 0, signalProgram = 0, vao = 0;
    GLuint ubo = 0, signalUbo = 0;          // parameters of each pass (uniform block "Params", binding 0)
    GLuint signalTex = 0, signalFbo = 0;    // signal texture (rt::kSignalTexW x kSignalTexH, RGBA16F)
    GLuint queries[kTimers] = {};
    bool issued[kTimers] = {};
    uint64_t frame = 0;
    // The window's pixel format, read once
    bool formatKnown = false, supported = true;
    GLint samples = 0;
    GLenum copyFormat = GL_RGBA8;
    // Per size
    int width = 0, height = 0;
    GLuint copyTex = 0, copyFbo = 0, resolveTex = 0, resolveFbo = 0;
    // Auto picture shape: one-pixel columns and rows of the copy, read into a pixel buffer and mapped once a fence
    // says the GPU is done (never waiting).
    GLuint probePbo = 0;
    GLsync probeFence = nullptr;
    std::vector<uint8_t> probeCols, probeRows;
};

std::mutex gTargetsMutex;
std::vector<Target*> gTargets;

Target* TargetFor(HWND w) {
    std::lock_guard<std::mutex> lock(gTargetsMutex);
    for (Target* t : gTargets)
        if (t->window == w) return t;
    auto* t = new Target();
    t->window = w;
    gTargets.push_back(t);
    return t;
}

// Drops Phosphor's context (and with it every object in it that isn't shared, plus the shared ones it made).
void DropContext(Target* t) {
    if (t->ours) gl.DeleteContext(t->ours);
    const HWND w = t->window;
    *t = Target();
    t->window = w;
}

GLuint CompileStage(GLenum stage, const char* src) {
    GLuint s = gl.CreateShader(stage);
    gl.ShaderSource(s, 1, &src, nullptr);
    gl.CompileShader(s);
    GLint ok = 0;
    gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = {};
        gl.GetShaderInfoLog(s, sizeof(log) - 1, nullptr, log);
        Log("OpenGL: %s shader did not compile: %s", stage == GL_VERTEX_SHADER ? "vertex" : "fragment", log);
        gl.DeleteShader(s);
        return 0;
    }
    return s;
}

// Compiles and links one pass; its uniform block goes on binding 0 and its sampler on unit 0. In Phosphor's context.
GLuint LinkPass(const char* vertex, const char* fragment, const char* sampler, const char* what) {
    GLuint vs = CompileStage(GL_VERTEX_SHADER, vertex);
    GLuint fs = vs ? CompileStage(GL_FRAGMENT_SHADER, fragment) : 0;
    if (!vs || !fs) {
        if (vs) gl.DeleteShader(vs);
        return 0;
    }
    GLuint program = gl.CreateProgram();
    gl.AttachShader(program, vs);
    gl.AttachShader(program, fs);
    gl.LinkProgram(program);
    gl.DeleteShader(vs);
    gl.DeleteShader(fs);
    GLint linked = 0;
    gl.GetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[1024] = {};
        gl.GetProgramInfoLog(program, sizeof(log) - 1, nullptr, log);
        Log("OpenGL: %s shader did not link: %s", what, log);
        return 0;
    }
    const GLuint block = gl.GetUniformBlockIndex(program, "Params");
    if (block != GL_INVALID_INDEX) gl.UniformBlockBinding(program, block, 0);
    gl.UseProgram(program);
    gl.Uniform1i(gl.GetUniformLocation(program, sampler), 0);
    gl.UseProgram(0);
    return program;
}

GLuint NewTexture(GLenum format, int w, int h);
GLuint NewFbo(GLuint tex);

// In Phosphor's context.
bool Build(Target* t) {
    t->program = LinkPass(kVertexGlsl, crt_frag_glsl, "uSignal", "CRT");
    t->signalProgram = LinkPass(kVertexGlslNoFlip, signal_frag_glsl, "uImage", "signal");
    if (!t->program || !t->signalProgram) return false;
    gl.GenBuffers(1, &t->ubo);
    gl.GenBuffers(1, &t->signalUbo);
    t->signalTex = NewTexture(GL_RGBA16F, (int)rt::kSignalTexW, (int)rt::kSignalTexH);
    t->signalFbo = NewFbo(t->signalTex);
    if (!t->signalFbo) {
        Log("OpenGL: the signal texture can't be drawn to.");
        return false;
    }
    gl.GenVertexArrays(1, &t->vao);
    if (gl.GenQueries && gl.BeginQuery && gl.EndQuery && gl.GetQueryObjectiv && gl.GetQueryObjectui64v)
        gl.GenQueries(kTimers, t->queries);
    // A fresh context already has depth, stencil, blending, culling, scissor and sRGB writes off.
    return true;
}

// The window's pixel format: multisampling, bit depth, floating point (HDR).
void ReadFormat(Target* t) {
    t->formatKnown = true;
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.GetIntegerv(GL_SAMPLES, &t->samples);
    GLint red = 8, type = GL_UNSIGNED_NORMALIZED;
    gl.GetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_BACK_LEFT, GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE, &red);
    gl.GetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_BACK_LEFT, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &type);
    t->supported = type != GL_FLOAT && red <= 10;
    t->copyFormat = red > 8 ? GL_RGB10_A2 : GL_RGBA8;
    Log("OpenGL window: %d-bit%s, %d samples%s.", (int)red, type == GL_FLOAT ? " floating point" : "", (int)t->samples,
        t->supported ? "" : " (not filtered: this version handles SDR only)");
}

GLuint NewTexture(GLenum format, int w, int h) {
    GLuint tex = 0;
    gl.GenTextures(1, &tex);
    gl.BindTexture(GL_TEXTURE_2D, tex);
    gl.TexImage2D(GL_TEXTURE_2D, 0, (GLint)format, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    return tex;
}

GLuint NewFbo(GLuint tex) {
    GLuint fbo = 0;
    gl.GenFramebuffers(1, &fbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    const bool complete = gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!complete) {
        gl.DeleteFramebuffers(1, &fbo);
        return 0;
    }
    return fbo;
}

void FreeProbe(Target* t) {
    if (t->probeFence) gl.DeleteSync(t->probeFence);
    if (t->probePbo && gl.DeleteBuffers) gl.DeleteBuffers(1, &t->probePbo);
    t->probeFence = nullptr;
    t->probePbo = 0;
}

// Reads the last probe if the GPU has finished it, else starts one from the frame copy (bound as the read framebuffer).
void RunProbe(Target* t, int w, int h) {
    if (!gl.ReadPixels || !gl.PixelStorei || !gl.ClientWaitSync || !gl.MapBufferRange || !gl.UnmapBuffer ||
        !gl.DeleteBuffers) {
        rt::NoProbe("OpenGL");
        return;
    }
    const size_t colBytes = (size_t)h * 4, rowBytes = (size_t)w * 4;
    const size_t total = (colBytes + rowBytes) * rt::kProbeLines;
    if (t->probeFence) {
        const GLenum r = gl.ClientWaitSync(t->probeFence, 0, 0);
        if (r != GL_ALREADY_SIGNALED && r != GL_CONDITION_SATISFIED) return;   // not done yet: look again next time
        gl.DeleteSync(t->probeFence);
        t->probeFence = nullptr;
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, t->probePbo);
        const uint8_t* data = (const uint8_t*)gl.MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)total, GL_MAP_READ_BIT);
        if (data) {
            t->probeCols.resize((size_t)rt::kProbeLines * h);
            t->probeRows.resize((size_t)rt::kProbeLines * w);
            for (uint32_t i = 0; i < rt::kProbeLines; ++i) {
                const uint8_t* c = data + i * colBytes;
                for (int y = 0; y < h; ++y) t->probeCols[(size_t)i * h + y] = rt::Level8(c + (size_t)y * 4);
                const uint8_t* r = data + rt::kProbeLines * colBytes + i * rowBytes;
                for (int x = 0; x < w; ++x) t->probeRows[(size_t)i * w + x] = rt::Level8(r + (size_t)x * 4);
            }
            gl.UnmapBuffer(GL_PIXEL_PACK_BUFFER);
            rt::FeedProbe((uint32_t)w, (uint32_t)h, t->probeCols.data(), t->probeRows.data());
        }
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        return;
    }
    if (!t->probePbo) {
        gl.GenBuffers(1, &t->probePbo);
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, t->probePbo);
        gl.BufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)total, nullptr, GL_STREAM_READ);
    } else {
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, t->probePbo);
    }
    gl.PixelStorei(GL_PACK_ALIGNMENT, 4);
    for (uint32_t i = 0; i < rt::kProbeLines; ++i) {
        const GLint x = (GLint)rt::ProbeAt(i, (uint32_t)w), y = (GLint)rt::ProbeAt(i, (uint32_t)h);
        gl.ReadPixels(x, 0, 1, h, GL_RGBA, GL_UNSIGNED_BYTE, (void*)(uintptr_t)(i * colBytes));
        gl.ReadPixels(0, y, w, 1, GL_RGBA, GL_UNSIGNED_BYTE, (void*)(uintptr_t)(rt::kProbeLines * colBytes + i * rowBytes));
    }
    gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    t->probeFence = gl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    rt::ProbeStarted("OpenGL");
}

void FreeSized(Target* t) {
    FreeProbe(t);
    if (t->copyFbo) gl.DeleteFramebuffers(1, &t->copyFbo);
    if (t->resolveFbo) gl.DeleteFramebuffers(1, &t->resolveFbo);
    if (t->copyTex) gl.DeleteTextures(1, &t->copyTex);
    if (t->resolveTex) gl.DeleteTextures(1, &t->resolveTex);
    t->copyFbo = t->resolveFbo = t->copyTex = t->resolveTex = 0;
    t->width = t->height = 0;
}

// In Phosphor's context. Returns true if it drew; gpuMs is the pass's cost a few frames ago, or -1.
bool Pass(Target* t, int w, int h, double& gpuMs) {
    gpuMs = -1.0;
    if (!t->program && !Build(t)) {
        Log("OpenGL: could not set up the filter; frames pass through.");
        t->failed = true;
        return false;
    }
    if (!t->formatKnown) ReadFormat(t);
    if (!t->supported) {
        rt::SetOutput(2);
        return false;
    }
    if (w != t->width || h != t->height) {
        FreeSized(t);
        t->copyTex = NewTexture(t->copyFormat, w, h);
        t->copyFbo = NewFbo(t->copyTex);
        if (t->samples > 0) {
            t->resolveTex = NewTexture(t->copyFormat, w, h);
            t->resolveFbo = NewFbo(t->resolveTex);
        }
        if (!t->copyFbo || (t->samples > 0 && !t->resolveFbo)) {
            FreeSized(t);
            t->failed = true;
            t->copyFailed = true;
            rt::NoteFailure(t->retry, "OpenGL: could not make the frame copy");
            return false;
        }
        t->width = w;
        t->height = h;
        Log("OpenGL window %dx%d ready.", w, h);
    }

    const int slot = (int)(t->frame++ % kTimers);
    const bool timed = t->queries[slot] != 0;
    if (timed && t->issued[slot]) {
        GLint available = 0;
        gl.GetQueryObjectiv(t->queries[slot], GL_QUERY_RESULT_AVAILABLE, &available);
        if (available) {
            GLuint64 ns = 0;
            gl.GetQueryObjectui64v(t->queries[slot], GL_QUERY_RESULT, &ns);
            if (ns < 1000000000ull) gpuMs = (double)ns / 1.0e6;   // some drivers report nonsense for the first query
            t->issued[slot] = false;
        }
    }
    if (timed && !t->issued[slot]) gl.BeginQuery(GL_TIME_ELAPSED, t->queries[slot]);

    // Copy, flipped so row 0 is the top of the picture (as in Direct3D and Vulkan, which crt.frag expects).
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    gl.ReadBuffer(GL_BACK);
    if (t->samples > 0) {
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, t->resolveFbo);
        gl.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER, t->resolveFbo);
    }
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, t->copyFbo);
    gl.BlitFramebuffer(0, 0, w, h, 0, h, w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    if (rt::WantProbe()) {
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER, t->copyFbo);
        RunProbe(t, w, h);
    }

    const rt::PassParams p = rt::MakeParams((uint32_t)w, (uint32_t)h, true, true);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindVertexArray(t->vao);
    // 1. Signal pass: the copy -> the first srcW x srcH texels of the signal texture.
    gl.BindFramebuffer(GL_FRAMEBUFFER, t->signalFbo);
    gl.Viewport(0, 0, (GLsizei)p.srcW, (GLsizei)p.srcH);
    gl.UseProgram(t->signalProgram);
    gl.BindTexture(GL_TEXTURE_2D, t->copyTex);
    gl.BindBuffer(GL_UNIFORM_BUFFER, t->signalUbo);
    gl.BufferData(GL_UNIFORM_BUFFER, sizeof(p.signal), &p.signal, GL_STREAM_DRAW);
    gl.BindBufferBase(GL_UNIFORM_BUFFER, 0, t->signalUbo);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
    // 2. CRT pass: the signal texture -> the back buffer.
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.DrawBuffer(GL_BACK);
    gl.Viewport(0, 0, w, h);
    gl.UseProgram(t->program);
    gl.BindTexture(GL_TEXTURE_2D, t->signalTex);
    gl.BindBuffer(GL_UNIFORM_BUFFER, t->ubo);
    gl.BufferData(GL_UNIFORM_BUFFER, sizeof(p.crt), &p.crt, GL_STREAM_DRAW);
    gl.BindBufferBase(GL_UNIFORM_BUFFER, 0, t->ubo);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
    gl.BindBufferBase(GL_UNIFORM_BUFFER, 0, 0);
    gl.BindBuffer(GL_UNIFORM_BUFFER, 0);
    gl.BindVertexArray(0);
    gl.UseProgram(0);
    if (timed && !t->issued[slot]) {
        gl.EndQuery(GL_TIME_ELAPSED);
        t->issued[slot] = true;
    }
    return true;
}

// Makes Phosphor's context for the game's, sharing its objects (so the two can exchange fences).
bool MakeContext(Target* t, HDC dc, HGLRC game) {
    if (gl.CreateContextAttribs) {
        const int attribs[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 3, WGL_CONTEXT_MINOR_VERSION_ARB, 3,
                               WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB, 0};
        t->ours = gl.CreateContextAttribs(dc, game, attribs);
    }
    if (!t->ours) {
        t->ours = gl.CreateContext(dc);
        if (t->ours && !gl.ShareLists(game, t->ours)) {
            gl.DeleteContext(t->ours);
            t->ours = nullptr;
        }
    }
    if (!t->ours) {
        Log("OpenGL: could not make a context next to the game's; the filter stays off for this window.");
        t->failed = true;
        return false;
    }
    t->game = game;
    return true;
}

// True when the picture in the window's back buffer now has the filter.
bool FilterPicture(HDC dc) {
    const HGLRC game = gl.GetCurrentContext();
    const HDC gameDc = gl.GetCurrentDC();
    if (!game) return false;   // nothing to share with: the game swaps with no context current
    const HWND window = WindowFromDC(dc);
    RECT rc{};
    if (!window || !GetClientRect(window, &rc) || rc.right <= 0 || rc.bottom <= 0) return false;
    rt::PollHotkeys(kApiOpenGL);
    if (!rt::Enabled() || !LoadModern()) {
        rt::NoteFrame(false, -1.0);
        return false;
    }
    Target* t = TargetFor(window);
    if (t->ours && t->game != game) DropContext(t);   // the game made a new context (emulators do on a reset)
    if (t->failed && t->copyFailed && rt::ShouldRetry(t->retry)) t->failed = t->copyFailed = false;
    if (t->failed || (!t->ours && !MakeContext(t, dc, game))) {
        rt::NoteFrame(false, -1.0);
        return false;
    }

    GLsync gameDone = gl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    gl.Flush();
    if (!gl.MakeCurrent(dc, t->ours)) {
        gl.DeleteSync(gameDone);
        rt::NoteFrame(false, -1.0);
        return false;
    }
    gl.WaitSync(gameDone, 0, GL_TIMEOUT_IGNORED);
    gl.DeleteSync(gameDone);
    double gpuMs = -1.0;
    const bool drew = Pass(t, rc.right, rc.bottom, gpuMs);
    GLsync passDone = drew ? gl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0) : nullptr;
    gl.Flush();
    gl.MakeCurrent(gameDc, game);
    if (passDone) {
        gl.WaitSync(passDone, 0, GL_TIMEOUT_IGNORED);
        gl.DeleteSync(passDone);
        rt::SetOutput(1);
    }
    rt::NoteFrame(drew, gpuMs);
    return drew;
}

// from: as for NoteForFlatline.
void OnSwap(HDC dc, void* from) {
    if (VulkanLayerActive()) return;
    gLastSwap.store(GetTickCount64(), std::memory_order_relaxed);
    NoteForFlatline(FilterPicture(dc), from);
}

// ---------------------------------------------------------------- hooks

using SwapBuffersFn = BOOL(WINAPI*)(HDC);
using SwapLayerBuffersFn = BOOL(WINAPI*)(HDC, UINT);

struct SwapBuffersHook : Shared<SwapBuffersFn, SwapBuffersHook> {
    template <bool kFront>
    static BOOL WINAPI Detour(HDC dc) {
        if (tDepth == 0) OnSwap(dc, __builtin_return_address(0));
        return GoOn<SwapBuffersHook, kFront>(dc);
    }
};

struct SwapLayerBuffersHook : Shared<SwapLayerBuffersFn, SwapLayerBuffersHook> {
    template <bool kFront>
    static BOOL WINAPI Detour(HDC dc, UINT planes) {
        if (tDepth == 0 && (planes & WGL_SWAP_MAIN_PLANE)) OnSwap(dc, __builtin_return_address(0));
        return GoOn<SwapLayerBuffersHook, kFront>(dc, planes);
    }
};

}  // namespace

bool GlRecentlyPresented() {
    const ULONGLONG last = gLastSwap.load(std::memory_order_relaxed);
    return last != 0 && GetTickCount64() - last < 1000;
}

bool InstallGlHooks() {
    HMODULE m = GetModuleHandleW(L"opengl32.dll");
    if (!m) return false;
    bool ok = Export(m, "wglCreateContext", gl.CreateContext) && Export(m, "wglDeleteContext", gl.DeleteContext) &&
              Export(m, "wglMakeCurrent", gl.MakeCurrent) && Export(m, "wglGetCurrentContext", gl.GetCurrentContext) &&
              Export(m, "wglGetCurrentDC", gl.GetCurrentDC) && Export(m, "wglGetProcAddress", gl.GetProcAddress) &&
              Export(m, "wglShareLists", gl.ShareLists) && Export(m, "glGetIntegerv", gl.GetIntegerv) &&
              Export(m, "glViewport", gl.Viewport) && Export(m, "glDrawArrays", gl.DrawArrays) &&
              Export(m, "glGenTextures", gl.GenTextures) && Export(m, "glDeleteTextures", gl.DeleteTextures) &&
              Export(m, "glBindTexture", gl.BindTexture) && Export(m, "glTexImage2D", gl.TexImage2D) &&
              Export(m, "glTexParameteri", gl.TexParameteri) && Export(m, "glDisable", gl.Disable) &&
              Export(m, "glFlush", gl.Flush) && Export(m, "glDrawBuffer", gl.DrawBuffer) &&
              Export(m, "glReadBuffer", gl.ReadBuffer);
    if (ok) {
        Export(m, "glReadPixels", gl.ReadPixels);
        Export(m, "glPixelStorei", gl.PixelStorei);
    }
    void* swap = (void*)::GetProcAddress(m, "wglSwapBuffers");
    void* layer = (void*)::GetProcAddress(m, "wglSwapLayerBuffers");
    if (!ok || !swap) {
        Log("OpenGL: opengl32.dll is missing functions; the filter stays off.");
        return false;
    }
    if (!HookFor<SwapBuffersHook>(swap, "wglSwapBuffers", 0)) return false;
    if (layer) HookFor<SwapLayerBuffersHook>(layer, "wglSwapLayerBuffers", 0);
    return true;
}

}  // namespace phosphor::dx
