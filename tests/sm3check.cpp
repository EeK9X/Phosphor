// Checks that the hand-written Direct3D 9 shaders (src/shaders/grid_sm3.hlsl, signal_sm3.hlsl, crt_sm3.hlsl) draw the same picture as
// signal.frag and crt.frag. All are compiled at shader model 4.0 and run with Direct3D 11 on the same test picture, for
// several settings: the signal textures must match closely, and the finished pictures to within a couple of 8-bit steps. Runs under Wine or on Windows.
//   sm3check.exe [--save-prefix PATH]   (saves each pair as raw RGBA when given)
// Exit code 0 when every case matches.

#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "../src/dx/signal_taps.h"
#include "crt_ps30_hlsl.h"
#include "crt_ps40_hlsl.h"
#include "dither_picture.h"
#include "grid_ps30_hlsl.h"
#include "signal_ps30_hlsl.h"
#include "signal_ps40_hlsl.h"

namespace {

const char kVertex[] = R"(
struct VSOut { float2 uv : TEXCOORD0; float4 pos : SV_Position; };
VSOut main(uint id : SV_VertexID) {
    VSOut o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.uv = p;
    o.pos = float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
    return o;
}
)";

const int W = 1280, H = 720;

const int TexW = 1728, TexH = 768;   // runtime.h kSignalTexW / kSignalTexH

struct SignalParams {   // signal.frag's push constants (runtime.h SignalParams)
    float row0[4], row1[4], row2[4];
    float inRect[4];
    float inW, inH, srcW, srcH;
    float cable[4];
    int32_t decodeSrgb, lineAverage, frame;
    float black;
    int32_t limited, transpose, composite, pad2;
};
static_assert(sizeof(SignalParams) == 128, "signal.frag layout");

struct CrtParams {   // crt.frag's push constants (runtime.h CrtParams), 128 bytes
    float outRect[4];
    float outW, outH, srcW, srcH, texW, texH;
    float scanStrength, beamMin, beamMax, maskStrength, maskHighlights, blur, glow, brightness, curve;
    int32_t maskType, maskSize, decimateX, encodeSrgb;
    float convergence, bezelSize, bezelReflect, bezelGlow;
    int32_t curveType, bezelStyle, bezelExtended, transpose;
    float ditherStep;
};
static_assert(sizeof(CrtParams) == 128, "crt.frag layout");

struct Case {
    const char* name;
    int lines;            // source lines (pixels across follow 4:3 of the picture)
    bool pillarbox;       // 4:3 picture in the middle of the 16:9 frame
    int cable;            // 0 RGB, 1 component, 2 S-Video, 3 composite, 4 RF
    float ringing, gamma;
    int lineAverage, srgb;
    int mask, maskSize;   // maskSize + 16 = BGR, + 32 = soft grille stripes
    float maskStrength, highlights, blur, glow, scan, brightness;
    int decimate;
    float curve = 0.0f;   // screen curve
    int curveType = 0;    // 1 cylindrical
    float convergence = 0.0f;
    int bezel = 0;        // bezel style; its width is 6 % of the picture height (the picture keeps the frame's size here)
    int bezelExtended = 0;
    float black = 0.0f;   // black level
    int limited = 0;      // limited-range video
    int tate = 0;         // vertical game: positions transposed
    int dither = 0;       // dither the encoded output
    int focus = 0;        // corner focus, percent
    int field = 0;        // 480i: 1 or 2
    int composite = 0;    // real composite: the console timing, 1 to 3
    int blend = 0;        // dither blending, on dither_picture.h's picture (256 dots across)
    int width = 0;        // dots across; 0: from the shape
};

ID3D11Device* gDev;
ID3D11DeviceContext* gCtx;
ID3D11SamplerState* gPoint;   // the grid textures are read dot by dot

ID3DBlob* Compile(const std::string& src, const char* target, const D3D_SHADER_MACRO* defines) {
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    HRESULT hr = D3DCompile(src.data(), src.size(), "shader", defines, nullptr, "main", target,
                            D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY, 0, &code, &errors);   // tex2Dlod in the SM3 passes
    if (FAILED(hr)) {
        std::printf("FAIL compile %s failed 0x%08lx: %.*s\n", target, (unsigned long)hr,
                    errors ? (int)errors->GetBufferSize() : 0, errors ? (const char*)errors->GetBufferPointer() : "");
        std::exit(2);
    }
    if (errors) errors->Release();
    return code;
}

// Compiles a pass for shader model 3.0, as d3d9.cpp does in a game. Says whether it compiled and how long it took.
// The game itself falls back to a simpler variant when one is too long, so only the Windows test insists on all of them
// (Wine's compiler can't fit some). Microsoft's compiler refuses names Wine's accepts, such as "line" (0.52.0 and before).
void CompileSm3(const char* name, const char* pass, const std::string& src, const D3D_SHADER_MACRO* defines) {
    std::vector<D3D_SHADER_MACRO> own;   // without the shader model 4 names
    for (const D3D_SHADER_MACRO* d = defines; d->Name; ++d)
        if (std::strncmp(d->Name, "PIXEL_", 6)) own.push_back(*d);
    own.push_back({nullptr, nullptr});
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    const ULONGLONG start = GetTickCount64();
    const HRESULT hr = D3DCompile(src.data(), src.size(), "shader", own.data(), nullptr, "main", "ps_3_0",
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    const int ms = (int)(GetTickCount64() - start);
    int slots = 0;
    ID3DBlob* text = nullptr;
    if (code && SUCCEEDED(D3DDisassemble(code->GetBufferPointer(), code->GetBufferSize(), 0, nullptr, &text)) && text) {
        const std::string all((const char*)text->GetBufferPointer(), text->GetBufferSize());
        const size_t at = all.find("// approximately ");
        if (at != std::string::npos) slots = std::atoi(all.c_str() + at + 17);
        text->Release();
    }
    std::printf("ps_3_0 %s: %s, %s pass, %d ms, %d instruction slots\n", FAILED(hr) ? "refused" : "ok", name,
                pass, ms, slots);
    if (FAILED(hr) && errors) std::printf("  %.*s\n", (int)errors->GetBufferSize(), (const char*)errors->GetBufferPointer());
    if (code) code->Release();
    if (errors) errors->Release();
}

// The slot a texture of a grid pass has in shader model 4.0, where each compiler numbers them its own way.
UINT TextureSlot(ID3DBlob* code, const char* name) {
    ID3D11ShaderReflection* info = nullptr;
    D3D11_SHADER_DESC desc{};
    if (FAILED(D3DReflect(code->GetBufferPointer(), code->GetBufferSize(), IID_ID3D11ShaderReflection, (void**)&info))) std::exit(2);
    info->GetDesc(&desc);
    for (UINT i = 0; i < desc.BoundResources; ++i) {
        D3D11_SHADER_INPUT_BIND_DESC b{};
        info->GetResourceBindingDesc(i, &b);
        if (b.Type == D3D_SIT_TEXTURE && std::string(b.Name).find(name) != std::string::npos) return b.BindPoint;
    }
    std::printf("FAIL no texture %s in the grid pass\n", name);
    std::exit(2);
}

// The stand-in games' picture: color bars on the top half, a white box below, with a fine checker in the box's
// corner so blur and decimation have something to work on.
std::vector<uint32_t> Picture() {
    std::vector<uint32_t> px((size_t)W * H, 0xff0d0505u);
    const uint32_t bars[8] = {0xffffffffu, 0xff00ffffu, 0xffffff00u, 0xff00ff00u,
                              0xffff00ffu, 0xff0000ffu, 0xffff0000u, 0xff333333u};   // ABGR
    for (int y = 0; y < H / 2; ++y)
        for (int x = 0; x < W; ++x) px[(size_t)y * W + x] = bars[x * 8 / W];
    for (int y = H / 2 + 60; y < H / 2 + 200; ++y)
        for (int x = 75; x < 275; ++x) px[(size_t)y * W + x] = ((x / 3 + y / 2) & 1) && x < 140 ? 0xff202020u : 0xffffffffu;
    return px;
}

ID3D11ShaderResourceView* Texture(const void* pixels, int w, int h, int pixelBytes) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = pixelBytes == 16 ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{pixels, (UINT)(w * pixelBytes), 0};
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    gDev->CreateTexture2D(&td, &init, &tex);
    gDev->CreateShaderResourceView(tex, nullptr, &srv);
    tex->Release();
    return srv;
}

// Draws ps into a new w x h texture (viewport vw x vh) and returns it; with readSrv, also an SRV on it (and the texture
// stays alive for that SRV). pixelBytes: 4 (RGBA8) or 16 (RGBA32F).
std::vector<uint8_t> Run(ID3D11PixelShader* ps, ID3D11VertexShader* vs, const std::vector<ID3D11ShaderResourceView*>& srvs,
                         ID3D11SamplerState* sampler, const void* params, UINT paramBytes, int w, int h, int vw, int vh,
                         int pixelBytes, ID3D11ShaderResourceView** readSrv = nullptr) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = pixelBytes == 16 ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | (readSrv ? D3D11_BIND_SHADER_RESOURCE : 0);
    ID3D11Texture2D* target = nullptr;
    gDev->CreateTexture2D(&td, nullptr, &target);
    ID3D11RenderTargetView* rtv = nullptr;
    gDev->CreateRenderTargetView(target, nullptr, &rtv);
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = (paramBytes + 15) & ~15u;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    std::vector<uint8_t> padded(bd.ByteWidth, 0);
    std::memcpy(padded.data(), params, paramBytes);
    D3D11_SUBRESOURCE_DATA init{padded.data(), 0, 0};
    ID3D11Buffer* cb = nullptr;
    gDev->CreateBuffer(&bd, &init, &cb);

    ID3D11ShaderResourceView* const none[4] = {};
    gCtx->PSSetShaderResources(0, 4, none);
    gCtx->OMSetRenderTargets(1, &rtv, nullptr);
    const float clear[4] = {0, 0, 0, 1};
    gCtx->ClearRenderTargetView(rtv, clear);
    D3D11_VIEWPORT vp{0, 0, (float)vw, (float)vh, 0, 1};
    gCtx->RSSetViewports(1, &vp);
    gCtx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    gCtx->VSSetShader(vs, nullptr, 0);
    gCtx->PSSetShader(ps, nullptr, 0);
    ID3D11SamplerState* const samplers[4] = {sampler, gPoint, gPoint, gPoint};   // as d3d9.cpp sets them
    gCtx->PSSetShaderResources(0, (UINT)srvs.size(), srvs.data());
    gCtx->PSSetSamplers(0, 4, samplers);
    gCtx->PSSetConstantBuffers(0, 1, &cb);
    gCtx->Draw(3, 0);

    gCtx->OMSetRenderTargets(0, nullptr, nullptr);
    if (readSrv) gDev->CreateShaderResourceView(target, nullptr, readSrv);
    td.BindFlags = 0;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    gDev->CreateTexture2D(&td, nullptr, &staging);
    gCtx->CopyResource(staging, target);
    std::vector<uint8_t> out((size_t)w * h * pixelBytes);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(gCtx->Map(staging, 0, D3D11_MAP_READ, 0, &m))) {
        for (int y = 0; y < h; ++y)
            std::memcpy(&out[(size_t)y * w * pixelBytes], (const uint8_t*)m.pData + (size_t)y * m.RowPitch, (size_t)w * pixelBytes);
        gCtx->Unmap(staging, 0);
    }
    staging->Release();
    cb->Release();
    rtv->Release();
    target->Release();
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    std::string save;
    for (int a = 1; a + 1 < argc; ++a)
        if (std::string(argv[a]) == "--save-prefix") save = argv[a + 1];
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &gDev,
                                   nullptr, &gCtx);
    if (FAILED(hr)) {
        std::printf("no Direct3D 11 device (0x%08lx)\n", (unsigned long)hr);
        return 2;
    }
    ID3DBlob* vsCode = Compile(kVertex, "vs_4_0", nullptr);
    ID3D11VertexShader* vs = nullptr;
    gDev->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &vs);
    ID3DBlob* refCode = Compile(crt_ps40_hlsl, "ps_4_0", nullptr);
    ID3D11PixelShader* ref = nullptr;
    gDev->CreatePixelShader(refCode->GetBufferPointer(), refCode->GetBufferSize(), nullptr, &ref);
    ID3DBlob* refSignalCode = Compile(signal_ps40_hlsl, "ps_4_0", nullptr);
    ID3D11PixelShader* refSignal = nullptr;
    gDev->CreatePixelShader(refSignalCode->GetBufferPointer(), refSignalCode->GetBufferSize(), nullptr, &refSignal);

    // The picture as an sRGB-encoded UNORM texture, as the passes see a game's 8-bit back buffer.
    ID3D11ShaderResourceView* barsSrv = Texture(Picture().data(), W, H, 4);
    ID3D11ShaderResourceView* ditherSrv = Texture(DitherPixels(W, H, 240, 5, false).data(), W, H, 4);
    // The same for a vertical game: dots across run down the screen.
    const std::vector<uint32_t> upright = DitherPixels(H, W, 320, 5, false);
    std::vector<uint32_t> turned((size_t)W * H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) turned[(size_t)y * W + x] = upright[(size_t)x * H + y];
    ID3D11ShaderResourceView* turnedSrv = Texture(turned.data(), W, H, 4);
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* sampler = nullptr;
    gDev->CreateSamplerState(&sd, &sampler);
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    gDev->CreateSamplerState(&sd, &gPoint);

    const Case cases[] = {
        {"RGB, line average, blur, aperture grille", 240, false, 0, 0.0f, 2.2f, 1, 1, 1, 3, 0.5f, 0.0f, 0.2f, 0.0f, 1.0f, 1.0f, 0},
        {"4:3 pillarbox, S-Video, ringing, slot mask, glow, curve", 224, true, 2, 0.4f, 2.4f, 1, 1, 2, 4, 0.7f, 0.5f, 0.0f, 0.15f, 1.0f, 1.1f, 0, 0.4f},
        {"composite, BGR shadow mask, pixel art, full curve", 240, false, 3, 0.2f, 2.5f, 0, 1, 3, 3 + 16, 0.8f, 0.3f, 0.5f, 0.0f, 0.6f, 1.0f, 1, 1.0f},
        {"RF (ghost, noise), 6 px grille in highlights", 240, true, 4, 0.0f, 2.2f, 1, 1, 1, 6, 0.6f, 1.0f, 0.3f, 0.2f, 1.0f, 1.2f, 0},
        {"component 480 lines, sRGB in hardware, no mask", 480, false, 1, 0.0f, 2.2f, 0, 0, 0, 3, 0.0f, 0.0f, 0.3f, 0.0f, 1.0f, 1.0f, 0},
        {"2 px dot mask, full strength, bright", 240, false, 0, 0.0f, 2.2f, 1, 1, 3, 2, 1.0f, 1.0f, 1.0f, 0.1f, 1.0f, 1.3f, 1},
        {"cylinder curve, misconvergence", 240, false, 0, 0.0f, 2.4f, 1, 1, 1, 3, 0.5f, 0.3f, 0.1f, 0.0f, 1.0f, 1.1f, 0, 0.5f, 1, 1.0f},
        {"4:3, home TV bezel, glow", 240, true, 3, 0.0f, 2.4f, 1, 1, 3, 3, 0.4f, 0.3f, 0.2f, 0.1f, 1.0f, 1.2f, 0, 0.4f, 0, 0.0f, 1},
        {"4:3, PVM bezel, side bars filled", 224, true, 0, 0.0f, 2.4f, 1, 1, 1, 2, 0.5f, 0.5f, 0.0f, 0.0f, 1.0f, 1.15f, 0, 0.2f, 1, 0.0f, 2, 1},
        {"rounded bezel, curve, misconvergence", 240, false, 2, 0.0f, 2.4f, 1, 1, 2, 4, 0.4f, 0.4f, 0.1f, 0.0f, 1.0f, 1.1f, 0, 0.4f, 0, 0.6f, 4},
        // Vertical games at 480 lines: on the 720-pixel-wide transposed frame a line is 2.7 pixels, within the 2 x 2
        // bilinear taps (4 x 4 pixels) the shader model 3.0 pass reads per cell.
        {"vertical game, limited range, black level, dither", 480, true, 0, 0.0f, 2.4f, 1, 1, 1, 3, 0.6f, 0.2f, 0.2f, 0.0f, 1.0f, 1.1f, 0, 0.0f, 0, 0.0f, 0, 0, 0.04f, 1, 1, 1},
        // 0.35 soft stripes: full strength, no mask in highlights, bright picture, so most channels swap to them.
        {"soft 6 px grille, full strength, bright", 240, false, 0, 0.0f, 2.2f, 1, 1, 1, 6 + 32, 1.0f, 0.0f, 0.1f, 0.0f, 1.0f, 1.3f, 0},
        {"soft BGR 3 px grille, half in highlights", 240, true, 2, 0.0f, 2.4f, 1, 1, 1, 3 + 16 + 32, 0.8f, 0.5f, 0.2f, 0.1f, 1.0f, 1.2f, 0},
        // 0.55 the 8 px group: grille, soft grille, slots and dots.
        {"8 px grille, BGR", 240, false, 0, 0.0f, 2.2f, 1, 1, 1, 8 + 16, 0.8f, 0.5f, 0.1f, 0.0f, 1.0f, 1.2f, 0},
        {"soft 8 px grille, full strength, bright", 240, false, 0, 0.0f, 2.2f, 1, 1, 1, 8 + 32, 1.0f, 0.0f, 0.1f, 0.0f, 1.0f, 1.3f, 0},
        {"8 px slot mask, glow", 240, true, 0, 0.0f, 2.4f, 1, 1, 2, 8, 0.7f, 0.5f, 0.1f, 0.1f, 1.0f, 1.1f, 0},
        {"8 px dot mask, curve", 240, false, 3, 0.0f, 2.4f, 1, 1, 3, 8, 0.7f, 0.3f, 0.1f, 0.0f, 1.0f, 1.1f, 0, 0.4f},
        // 0.44 corner focus, alone and with misconvergence (the two share a parameter).
        {"corner focus", 240, false, 0, 0.0f, 2.4f, 1, 1, 1, 3, 0.5f, 0.3f, 0.1f, 0.0f, 1.0f, 1.1f, 0, 0.0f, 0, 0.0f, 0, 0, 0.0f, 0, 0, 0, 100},
        {"corner focus, misconvergence, curve, pixel art", 240, true, 0, 0.0f, 2.4f, 1, 1, 2, 4, 0.5f, 0.3f, 0.0f, 0.0f, 1.0f, 1.1f, 1, 0.4f, 0, 0.7f, 0, 0, 0.0f, 0, 0, 0, 60},
        // 0.45 480i: one field, half the lines, a quarter of a line up or down.
        {"480i, first field, composite, curve", 240, false, 3, 0.0f, 2.4f, 1, 1, 1, 3, 0.5f, 0.3f, 0.1f, 0.1f, 1.0f, 1.1f, 0, 0.4f, 0, 0.0f, 0, 0, 0.0f, 0, 0, 0, 0, 1},
        {"480i, second field, 4:3, scanlines at 60 %, bezel, glow", 240, true, 0, 0.0f, 2.4f, 1, 1, 2, 4, 0.5f, 0.3f, 0.0f, 0.1f, 0.6f, 1.1f, 0, 0.0f, 0, 0.0f, 1, 0, 0.0f, 0, 0, 0, 0, 2},
        {"vertical game, slot mask in highlights, curve, bezel", 480, false, 3, 0.0f, 2.4f, 1, 1, 2, 4, 0.7f, 0.6f, 0.1f, 0.0f, 1.0f, 1.2f, 0, 0.5f, 0, 0.0f, 1, 0, 0.0f, 0, 1, 0},
        // 0.53 real composite, one for each timing and number of dots per carrier cycle.
        {"real composite, NES timing, ringing", 240, true, 3, 0.4f, 2.4f, 1, 1, 1, 3, 0.5f, 0.3f, 0.1f, 0.0f, 1.0f, 1.1f, 0, 0.0f, 0, 0.0f, 0, 0, 0.0f, 0, 0, 0, 0, 0, 2, 0, 256},
        {"real composite, Mega Drive timing", 240, true, 3, 0.0f, 2.4f, 1, 1, 1, 3, 0.5f, 0.3f, 0.1f, 0.0f, 1.0f, 1.1f, 0, 0.0f, 0, 0.0f, 0, 0, 0.0f, 0, 0, 0, 0, 0, 3, 0, 320},
        {"real composite over RF, 640 dots, 480i", 240, false, 4, 0.2f, 2.4f, 1, 1, 1, 3, 0.5f, 0.3f, 0.1f, 0.0f, 1.0f, 1.1f, 0, 0.0f, 0, 0.0f, 0, 0, 0.0f, 0, 0, 0, 0, 1, 1, 0, 640},
        // 0.53 dither blending, alone, through a cable, in hardware sRGB and for a vertical game.
        {"dither blending", 240, false, 0, 0.0f, 2.2f, 1, 1, 0, 3, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0, 0.0f, 0, 0.0f, 0, 0, 0.0f, 0, 0, 0, 0, 0, 0, 1, 256},
        {"dither blending, real composite, limited range", 240, false, 3, 0.2f, 2.4f, 1, 1, 1, 3, 0.5f, 0.3f, 0.1f, 0.0f, 1.0f, 1.1f, 0, 0.0f, 0, 0.0f, 0, 0, 0.0f, 1, 0, 0, 0, 0, 2, 1, 256},
        {"dither blending, S-Video, sRGB in hardware", 240, false, 2, 0.0f, 2.4f, 0, 0, 0, 3, 0.0f, 0.0f, 0.1f, 0.0f, 1.0f, 1.0f, 0, 0.0f, 0, 0.0f, 0, 0, 0.0f, 0, 0, 0, 0, 0, 0, 1, 256},
        {"dither blending, vertical game", 320, false, 0, 0.0f, 2.2f, 1, 1, 0, 3, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0, 0.0f, 0, 0.0f, 0, 0, 0.0f, 0, 1, 0, 0, 0, 0, 1, 256},
    };
    const float samplesPerLine[5][2] = {{0, 0}, {600, 300}, {440, 140}, {300, 110}, {240, 80}};
    int failures = 0;
    for (const Case& c : cases) {
        // Where the picture sits: the whole frame, or a 4:3 pillarbox in the middle.
        // A bezel needs room above and below: the picture shrinks to 80 % around the frame's center (runtime.cpp).
        // A vertical game works on the transposed frame (runtime.cpp MakeParams): Wt x Ht below.
        const int Wt = c.tate ? H : W, Ht = c.tate ? W : H;
        const double shrink = c.bezel ? 0.8 : 1.0;
        const double picH = Ht * shrink;
        const double picW = std::min((double)Wt, c.pillarbox ? Ht * 4.0 / 3.0 : Wt) * shrink;
        const double picX = (Wt - picW) / 2, picY = (Ht - picH) / 2;
        SignalParams sp{};
        // A color matrix with some cross-talk, like a real phosphor set.
        const float m[3][3] = {{0.94f, 0.05f, 0.01f}, {0.02f, 0.96f, 0.02f}, {0.00f, 0.04f, 1.03f}};
        for (int k = 0; k < 3; ++k) {
            float* row = k == 0 ? sp.row0 : k == 1 ? sp.row1 : sp.row2;
            for (int j = 0; j < 3; ++j) row[j] = m[k][j];
        }
        sp.row0[3] = c.gamma;
        sp.row1[3] = c.ringing;
        sp.row2[3] = c.cable == 4 ? 0.03f : 0.0f;
        const double frameW = std::min((double)Wt, c.pillarbox ? Ht * 4.0 / 3.0 : Wt);   // the picture in the game's frame
        sp.inRect[0] = (float)((Wt - frameW) / 2 / Wt);
        sp.inRect[1] = 0.0f;
        sp.inRect[2] = (float)(frameW / Wt);
        sp.inRect[3] = 1.0f;
        sp.inW = Wt;
        sp.inH = Ht;
        sp.srcH = (float)c.lines;
        sp.srcW = c.width ? (float)c.width : (float)(int)(c.lines * frameW / Ht + 0.5);
        if (c.cable) {
            sp.cable[0] = 0.45f * sp.srcW / samplesPerLine[c.cable][0];
            sp.cable[1] = 0.45f * sp.srcW / samplesPerLine[c.cable][1];
        }
        if (c.cable == 4) {
            sp.cable[2] = std::round(sp.srcW * 0.015f);
            sp.cable[3] = 0.12f;
        }
        sp.decodeSrgb = c.srgb;
        sp.lineAverage = c.lineAverage;
        sp.frame = 37;
        sp.black = c.black;
        sp.limited = c.limited;
        sp.transpose = c.tate | c.field << 1;
        sp.composite = c.composite | c.blend << 2;
        ID3D11ShaderResourceView* srv = !c.blend ? barsSrv : c.tate ? turnedSrv : ditherSrv;
        const int srcW = (int)sp.srcW, srcH = (int)sp.srcH;
        // The Direct3D 9 version of the same constants (d3d9.cpp): the grid passes' and the signal pass's.
        const float gc[12] = {sp.inRect[0], sp.inRect[1], sp.inRect[2], sp.inRect[3], sp.srcW, sp.srcH,
                        c.field == 2 ? 0.5f : 0.0f, c.field ? 0.5f : 1.0f, 1.0f / sp.srcW, 1.0f / sp.srcH, 1e8f};
        float sc[5][4] = {}, taps[phosphor::dx::kTapRegs][4] = {};
        std::memcpy(sc, &sp, 12 * sizeof(float));
        sc[3][0] = 1.0f / sp.srcW;
        sc[3][1] = 1.0f / sp.srcH;
        sc[3][2] = (float)(sp.frame % 1024);
        sc[3][3] = c.black;
        sc[4][0] = sp.srcW;
        sc[4][1] = sp.srcH;
        sc[4][2] = sp.cable[2];
        sc[4][3] = sp.cable[3];
        phosphor::dx::SignalTaps(sp, taps);
        std::vector<float> signalRegs(&sc[0][0], &sc[0][0] + 20);
        signalRegs.insert(signalRegs.end(), &taps[0][0], &taps[0][0] + sizeof(taps) / sizeof(float));

        CrtParams cp{};
        cp.outRect[0] = (float)picX;
        cp.outRect[1] = (float)picY;
        cp.outRect[2] = (float)picW;
        cp.outRect[3] = (float)picH;
        cp.outW = Wt;
        cp.outH = Ht;
        cp.srcW = sp.srcW;
        cp.srcH = sp.srcH;
        cp.texW = TexW;
        cp.texH = TexH;
        cp.scanStrength = c.scan;
        cp.beamMin = 0.16f;
        cp.beamMax = 0.42f;
        cp.maskStrength = c.maskStrength;
        cp.maskHighlights = c.highlights;
        cp.blur = c.blur;
        cp.glow = c.glow;
        cp.brightness = c.brightness;
        cp.curve = c.curve;
        cp.maskType = c.mask;
        cp.maskSize = c.maskSize;
        cp.decimateX = c.decimate;
        cp.encodeSrgb = c.srgb;
        cp.curveType = c.curveType;
        cp.convergence = c.convergence + 2.0f * c.focus;
        cp.bezelStyle = c.bezel;
        cp.bezelSize = c.bezel ? (float)(0.06 * picH) : 0.0f;
        cp.bezelReflect = 1.2f;
        cp.bezelGlow = 0.4f;
        cp.bezelExtended = c.bezelExtended;
        cp.transpose = sp.transpose;
        cp.ditherStep = c.dither ? 1.0f / 255.0f : 0.0f;
        const float cc[32] = {cp.outRect[0], cp.outRect[1], cp.outRect[2], cp.outRect[3], cp.outW, cp.outH, cp.srcW, cp.srcH,
                              cp.texW, cp.texH, cp.scanStrength, cp.beamMin, cp.beamMax, cp.maskStrength, cp.maskHighlights,
                              cp.blur, cp.glow, cp.brightness, cp.curve, cp.convergence,
                              0.3275911f, 1.061405429f, -1.453152027f, 1.421413741f,
                              -0.284496736f, 0.254829592f, c.field ? 0.5f * c.field - 0.75f : 0.0f, 5040.0f,
                              cp.bezelSize, cp.bezelReflect, cp.bezelGlow, cp.ditherStep};

        // The variants d3d9.cpp would pick (GridKey / SignalKey / CrtKey).
        const float cellPx = sp.inRect[2] * Wt / sp.srcW, linePx = (double)Ht / sp.srcH * (c.field ? 0.5 : 1.0);
        const auto perCell = [](double px) { return std::clamp((int)std::ceil((float)px * 0.5f), 1, 4); };
        char gd[7][8], sd[3][8], cd[15][8];
        std::snprintf(gd[0], 8, "%d", c.srgb);
        std::snprintf(gd[1], 8, "%d", c.tate);
        std::snprintf(gd[2], 8, "%d", perCell(cellPx));
        std::snprintf(gd[3], 8, "%d", c.lineAverage ? perCell(linePx) : 1);
        std::snprintf(gd[4], 8, "%d", c.limited);
        std::snprintf(gd[5], 8, "%d", c.blend);
        std::snprintf(sd[0], 8, "%d", phosphor::dx::SignalReach(sp));
        std::snprintf(sd[1], 8, "%d", c.composite ? 1 : 0);
        std::snprintf(sd[2], 8, "%d", c.cable == 4 ? 1 : 0);
        std::snprintf(cd[0], 8, "%d", c.srgb);
        std::snprintf(cd[1], 8, "%d", 1);   // SPOT: the app always asks for the horizontal spot first
        std::snprintf(cd[2], 8, "%d", c.decimate);
        std::snprintf(cd[3], 8, "%d", c.glow > 0.0f ? 1 : 0);
        std::snprintf(cd[4], 8, "%d", (c.maskSize & 16) ? 1 : 0);
        std::snprintf(cd[5], 8, "%d", c.maskStrength > 0.0f ? c.mask : 0);
        std::snprintf(cd[6], 8, "%d", c.maskSize & 15);
        std::snprintf(cd[7], 8, "%d", c.curveType);
        std::snprintf(cd[8], 8, "%d", c.convergence > 0.0f ? 1 : 0);
        std::snprintf(cd[9], 8, "%d", c.bezel);
        std::snprintf(cd[10], 8, "%d", c.bezelExtended);
        std::snprintf(cd[11], 8, "%d", c.tate);
        std::snprintf(cd[12], 8, "%d", c.dither && c.srgb ? 1 : 0);
        std::snprintf(cd[13], 8, "%d", (c.maskSize & 32) && c.mask == 1 && c.maskStrength > 0.0f ? 1 : 0);
        std::snprintf(cd[14], 8, "%d", c.focus ? 1 : 0);
        const D3D_SHADER_MACRO gdefs[] = {
            {"DECODE", gd[0]}, {"TATE", gd[1]}, {"NX", gd[2]}, {"NY", gd[3]}, {"LIMITED", gd[4]}, {"BLEND", gd[5]},
            {"PASS", gd[6]}, {"PIXEL_OUT", "SV_Target"}, {nullptr, nullptr},
        };
        const D3D_SHADER_MACRO sdefs[] = {
            {"REACH", sd[0]}, {"COMPOSITE", sd[1]}, {"GHOST", sd[2]}, {"PIXEL_OUT", "SV_Target"}, {nullptr, nullptr},
        };
        const D3D_SHADER_MACRO cdefs[] = {
            {"ENCODE", cd[0]},     {"SPOT", cd[1]},  {"DECIMATE_X", cd[2]},          {"GLOW", cd[3]},
            {"BGR", cd[4]},        {"MASK", cd[5]},  {"MASK_W", cd[6]},              {"PIXEL_POS", "SV_Position"},
            {"CYL", cd[7]},        {"CONV", cd[8]},  {"BEZEL", cd[9]},              {"BEZEL_EXT", cd[10]},
            {"TATE", cd[11]},      {"DITHER", cd[12]},   {"SOFT", cd[13]},   {"FOCUS", cd[14]},
            {"PIXEL_POS_TYPE", "float4"},            {"PIXEL_OUT", "SV_Target"},   {nullptr, nullptr},
        };
        CompileSm3(c.name, "signal", signal_ps30_hlsl, sdefs);
        CompileSm3(c.name, "CRT", crt_ps30_hlsl, cdefs);
        ID3DBlob* sCode = Compile(signal_ps30_hlsl, "ps_4_0", sdefs);
        ID3DBlob* cCode = Compile(crt_ps30_hlsl, "ps_4_0", cdefs);
        ID3D11PixelShader* sPs = nullptr;
        ID3D11PixelShader* cPs = nullptr;
        gDev->CreatePixelShader(sCode->GetBufferPointer(), sCode->GetBufferSize(), nullptr, &sPs);
        gDev->CreatePixelShader(cCode->GetBufferPointer(), cCode->GetBufferSize(), nullptr, &cPs);

        // Pass 1 both ways, into float textures (the game uses 16-bit float; 32-bit here so the comparison is exact).
        // The grid passes: dots, squares, columns (dither blending only), then the cells.
        std::vector<ID3D11ShaderResourceView*> grids{srv};
        const char* const passNames[4] = {"dots", "squares", "columns", "cells"};
        for (int pass = c.blend ? 0 : 3; pass < 4; ++pass) {
            std::snprintf(gd[6], 8, "%d", pass);
            CompileSm3(c.name, passNames[pass], grid_ps30_hlsl, gdefs);
            ID3DBlob* gCode = Compile(grid_ps30_hlsl, "ps_4_0", gdefs);
            ID3D11PixelShader* gPs = nullptr;   // kept, as sPs and cPs below
            gDev->CreatePixelShader(gCode->GetBufferPointer(), gCode->GetBufferSize(), nullptr, &gPs);
            const bool perSide = pass == 1 || pass == 2;
            std::vector<ID3D11ShaderResourceView*> from{perSide ? grids[1] : srv};
            if (pass == 3 && c.blend) {
                const char* const names[4] = {"uImage", "uDots", "uSquares", "uColumns"};
                from.resize(4);
                for (int k = 0; k < 4; ++k) from[TextureSlot(gCode, names[k])] = grids[k];
            }
            gCode->Release();
            std::vector<uint8_t> all;
            for (int k = 0; k < (perSide ? 4 : 1); ++k) {   // the game draws a color channel each
                const float way = k & 1 ? 1.0f : -1.0f;
                const float steps[16] = {gc[8], gc[9], gc[10], 0.0f, k < 2 ? -gc[8] : gc[8], 0.0f, 0.0f, 0.0f,
                                         0.0f, way * gc[9], 0.0f, 0.0f, way * gc[8], 0.0f, 0.0f, 0.0f};
                std::vector<uint8_t> one = Run(gPs, vs, from, perSide ? gPoint : sampler, perSide ? steps : gc, perSide ? sizeof(steps) : sizeof(gc), srcW, srcH, srcW, srcH, 16);
                if (!k) all = one;
                else
                    for (size_t o = 0; o < all.size(); o += 16) std::memcpy(&all[o + 4 * k], &one[o + 4 * k], 4);
            }
            grids.push_back(Texture(all.data(), srcW, srcH, 16));
        }
        ID3D11ShaderResourceView* sigRef = nullptr;
        ID3D11ShaderResourceView* sigSm3 = nullptr;
        const std::vector<uint8_t> s1 = Run(refSignal, vs, {srv}, sampler, &sp, sizeof(sp), TexW, TexH, srcW, srcH, 16, &sigRef);
        const std::vector<uint8_t> s2 = Run(sPs, vs, {grids.back()}, gPoint, signalRegs.data(), (UINT)(signalRegs.size() * 4), TexW, TexH, srcW, srcH, 16, &sigSm3);
        float sigMax = 0.0f;   // largest difference, relative where the light is above 1
        for (int y = 0; y < srcH; ++y)
            for (int x = 0; x < srcW; ++x)
                for (int k = 0; k < 3; ++k) {
                    float a, b;
                    const size_t o = (((size_t)y * TexW + x) * 4 + k) * 4;
                    std::memcpy(&a, &s1[o], 4);
                    std::memcpy(&b, &s2[o], 4);
                    sigMax = std::max(sigMax, std::fabs(a - b) / std::max(1.0f, std::fabs(a)));   // relative above 1
                }
        // Pass 2 both ways, each from its own signal texture.
        const std::vector<uint8_t> a = Run(ref, vs, {sigRef}, sampler, &cp, sizeof(cp), W, H, W, H, 4);
        const std::vector<uint8_t> b = Run(cPs, vs, {sigSm3}, sampler, cc, sizeof(cc), W, H, W, H, 4);
        int maxDiff = 0;
        double sum = 0;
        size_t over = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            if (i % 4 == 3) continue;
            const int diff = std::abs((int)a[i] - (int)b[i]);
            if (diff > maxDiff) maxDiff = diff;
            if (diff > 2) ++over;
            sum += diff;
        }
        const double mean = sum / (a.size() * 3 / 4);
        const bool ok = sigMax < 0.01f && maxDiff <= 3 && over < a.size() / 10000;
        std::printf("%s %s: signal max difference %.5f; picture max difference %d, mean %.4f, pixels over 2: %zu\n",
                    ok ? "PASS" : "FAIL", c.name, sigMax, maxDiff, mean, over);
        if (!ok) {
            ++failures;
            int shown = 0;   // where they differ, for a start
            for (size_t i = 0; i < a.size() && shown < 6; ++i)
                if (i % 4 != 3 && std::abs((int)a[i] - (int)b[i]) > 2) {
                    std::printf("  pixel %zu,%zu channel %zu: %d vs %d\n", (i / 4) % W, (i / 4) / W, i % 4, a[i], b[i]);
                    ++shown;
                    i |= 3;
                }
        }
        if (!save.empty()) {
            for (int k = 0; k < 2; ++k) {
                std::string path = save + "-" + std::to_string(&c - cases) + (k ? "-sm3.rgba" : "-frag.rgba");
                if (FILE* f = std::fopen(path.c_str(), "wb")) {
                    std::fwrite((k ? b : a).data(), 1, a.size(), f);
                    std::fclose(f);
                }
            }
        }
        for (size_t k = 1; k < grids.size(); ++k) grids[k]->Release();
        sigRef->Release();
        sigSm3->Release();
        // sPs and cPs are kept: Wine finds its compiled pipelines by the shader's handle, and a new shader that got a
        // freed one's handle was drawn with the old shader.
        sCode->Release();
        cCode->Release();
    }
    std::printf("checked all %d cases\n", (int)(sizeof(cases) / sizeof(cases[0])));
    return failures ? 1 : 0;
}
