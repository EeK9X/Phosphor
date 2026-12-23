// Checks the filter's math for games that run in their own HDR (0.44): the real parameters (rt::ApplyGameHdr) and both
// shaders on a picture with patches of known brightness, in HDR10 and in scRGB. Over whole scanlines and mask groups every
// patch must keep its brightness in nits and its color, highlights far above normal white included. What is brighter than
// the screen can show comes out as bright as the screen goes, in the same color. Runs under Wine or on
// Windows. Exit code 0 when every case matches.
// hdrcheck.exe --480i checks 480i (0.45) the same way: both fields as bright as the whole picture, their lines half a line
// apart, and each showing its own lines of the picture.

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../src/layer/runtime.h"
#include "crt_ps40_hlsl.h"
#include "signal_ps40_hlsl.h"

namespace {

using namespace phosphor;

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
constexpr int W = 1920, H = 1080;   // 240 lines, 4.5 pixels each

ID3D11Device* gDev;
ID3D11DeviceContext* gCtx;

struct Color { double r, g, b; };   // BT.2020 light, in nits
struct Patch { const char* name; Color c; };
const Patch kPatches[] = {
    {"black", {0, 0, 0}},          {"dark gray, 5 nits", {5, 5, 5}},      {"gray, 60 nits", {60, 60, 60}},
    {"normal white", {203, 203, 203}}, {"highlight, 600 nits", {600, 600, 600}}, {"highlight, 950 nits", {950, 950, 950}},
    {"BT.2020 green, 200 nits", {0, 200, 0}}, {"orange highlight", {700, 300, 40}},
};
constexpr int kCount = (int)(sizeof(kPatches) / sizeof(kPatches[0]));

double PqEncode(double nits) {
    const double y = std::pow(std::clamp(nits / 10000.0, 0.0, 1.0), 0.1593017578125);
    return std::pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
}
double PqDecode(double e) {
    const double p = std::pow(std::clamp(e, 0.0, 1.0), 1.0 / 78.84375);
    return 10000.0 * std::pow(std::max(p - 0.8359375, 0.0) / (18.8515625 - 18.6875 * p), 1.0 / 0.1593017578125);
}
Color To709(Color c) {
    return {1.660491 * c.r - 0.587641 * c.g - 0.072850 * c.b, -0.124550 * c.r + 1.132900 * c.g - 0.008349 * c.b,
            -0.018151 * c.r - 0.100579 * c.g + 1.118730 * c.b};
}
Color To2020(Color c) {
    return {0.627404 * c.r + 0.329283 * c.g + 0.043313 * c.b, 0.069097 * c.r + 0.919540 * c.g + 0.011362 * c.b,
            0.016391 * c.r + 0.088013 * c.g + 0.895595 * c.b};
}

ID3DBlob* Compile(const char* src, const char* target) {
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    if (FAILED(D3DCompile(src, std::strlen(src), "shader", nullptr, nullptr, "main", target, 0, 0, &code, &errors))) {
        std::printf("FAIL compile %s: %s\n", target, errors ? (const char*)errors->GetBufferPointer() : "");
        std::exit(2);
    }
    return code;
}

ID3D11Texture2D* Texture(DXGI_FORMAT format, int w, int h, UINT bind, const void* data, UINT pitch) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = td.ArraySize = 1;
    td.Format = format;
    td.SampleDesc.Count = 1;
    td.BindFlags = bind;
    if (!bind) {
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    }
    D3D11_SUBRESOURCE_DATA init{data, pitch, 0};
    ID3D11Texture2D* t = nullptr;
    if (FAILED(gDev->CreateTexture2D(&td, data ? &init : nullptr, &t))) {
        std::printf("FAIL no texture of format %d\n", (int)format);
        std::exit(2);
    }
    return t;
}

void Draw(ID3D11PixelShader* ps, ID3D11Texture2D* from, ID3D11Texture2D* to, const void* params, UINT bytes, int vw, int vh) {
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    gDev->CreateShaderResourceView(from, nullptr, &srv);
    gDev->CreateRenderTargetView(to, nullptr, &rtv);
    D3D11_BUFFER_DESC bd{bytes, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA init{params, 0, 0};
    ID3D11Buffer* cb = nullptr;
    gDev->CreateBuffer(&bd, &init, &cb);
    gCtx->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp{0, 0, (float)vw, (float)vh, 0, 1};
    gCtx->RSSetViewports(1, &vp);
    gCtx->PSSetShader(ps, nullptr, 0);
    gCtx->PSSetShaderResources(0, 1, &srv);
    gCtx->PSSetConstantBuffers(0, 1, &cb);
    gCtx->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr;
    gCtx->PSSetShaderResources(0, 1, &none);
    gCtx->OMSetRenderTargets(0, nullptr, nullptr);
    cb->Release();
    rtv->Release();
    srv->Release();
}

float Half(uint16_t h) {
    const int e = (h >> 10) & 31;
    const float v = e ? std::ldexp(1.0f + (h & 1023) / 1024.0f, e - 15) : std::ldexp((float)(h & 1023), -24);
    return (h & 0x8000) ? -v : v;
}

ID3D11PixelShader *gSignalPs, *gCrtPs;

// The light of each screen row (0..1) for a 1920 x 960 SDR picture whose rows are gray levels: 2 pixels a line at 480 lines.
std::vector<double> Rows480(const Settings& st, int field, uint8_t (*level)(int y)) {
    constexpr int h = 960;
    std::vector<uint32_t> px;
    for (int y = 0; y < h; ++y) px.insert(px.end(), W, level(y) * 0x010101u | 0xff000000u);
    const rt::PassParams p = rt::MakeParamsFor(st, W, h, false, true, 8, field);
    ID3D11Texture2D* game = Texture(DXGI_FORMAT_R8G8B8A8_UNORM, W, h, D3D11_BIND_SHADER_RESOURCE, px.data(), W * 4);
    ID3D11Texture2D* signal = Texture(DXGI_FORMAT_R16G16B16A16_FLOAT, rt::kSignalTexW, rt::kSignalTexH,
                                      D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, nullptr, 0);
    ID3D11Texture2D* out = Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, W, h, D3D11_BIND_RENDER_TARGET, nullptr, 0);
    ID3D11Texture2D* read = Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, W, h, 0, nullptr, 0);
    Draw(gSignalPs, game, signal, &p.signal, sizeof(p.signal), (int)p.srcW, (int)p.srcH);
    Draw(gCrtPs, signal, out, &p.crt, sizeof(p.crt), W, h);
    gCtx->CopyResource(read, out);
    D3D11_MAPPED_SUBRESOURCE m{};
    std::vector<double> rows;
    if (SUCCEEDED(gCtx->Map(read, 0, D3D11_MAP_READ, 0, &m)))
        for (int y = 80; y < 880; ++y) rows.push_back(((const float*)((const uint8_t*)m.pData + (size_t)y * m.RowPitch))[4 * (W / 2) + 1]);
    for (ID3D11Texture2D* t : {game, signal, out, read}) t->Release();
    return rows;
}
double Mean(const std::vector<double>& v) {
    double s = 0;
    for (double x : v) s += x;
    return v.empty() ? -1 : s / (double)v.size();
}
// Where the lines sit: the phase of the pattern that repeats every 4 rows (a field's line), in lines.
double LinePhase(const std::vector<double>& v) {
    std::complex<double> s;
    for (size_t y = 0; y < v.size(); ++y) s += v[y] * std::polar(1.0, -2 * 3.14159265358979 * (double)y / 4.0);
    return std::arg(s) / (2 * 3.14159265358979);
}

int Check480i(Settings st) {
    int failures = 0;
    auto check = [&](const char* what, bool ok, double a, double b) {
        std::printf("%s 480i: %s (%.4f, %.4f)\n", ok ? "PASS" : "FAIL", what, a, b);
        failures += !ok;
    };
    st.sourceLines = 480;
    st.interlaced = true;
    st.mask = 0;
    st.lineAverage = false;
    using Level = uint8_t (*)(int);
    for (const Level flat : {Level([](int) { return (uint8_t)60; }), Level([](int) { return (uint8_t)128; }), Level([](int) { return (uint8_t)225; })}) {   // below where the lines' peaks clip
        const double whole = Mean(Rows480(st, 0, flat));
        const std::vector<double> a = Rows480(st, 1, flat), b = Rows480(st, 2, flat);
        check("the first field is as bright as the whole picture", std::fabs(Mean(a) - whole) < 0.01 * whole, Mean(a), whole);
        check("so is the second", std::fabs(Mean(b) - whole) < 0.01 * whole, Mean(b), whole);
        double apart = std::fabs(LinePhase(a) - LinePhase(b));
        apart = std::min(apart, 1.0 - apart);
        check("their lines are half a line apart", std::fabs(apart - 0.5) < 0.02, apart, 0.5);
    }
    const Level stripes = [](int y) { return (uint8_t)((y / 2) % 2 == 0 ? 225 : 0); };   // every other line of the 480 white
    for (const bool average : {false, true}) {   // Game type: Pixel art, 3D
        st.lineAverage = average;
        const double first = Mean(Rows480(st, 1, stripes)), second = Mean(Rows480(st, 2, stripes)), white = Mean(Rows480(st, 0, [](int) { return (uint8_t)225; }));
        check("each field shows its own lines of the picture", std::fabs(first - white) < 0.02 * white && second < 0.02 * white, first, second);
    }
    // The glow stays in place: on a picture that gets brighter from top to bottom, both fields give the same light. Glow
    // half a line off between them would show as 0.001.
    st.lineAverage = false;
    st.glow = 0.5f;
    st.scanStrength = 0.0f;
    const Level ramp = [](int y) { return (uint8_t)std::lround(255 * std::pow((y / 2) / 480.0, 1 / 2.2)); };
    const double g1 = Mean(Rows480(st, 1, ramp)), g2 = Mean(Rows480(st, 2, ramp));
    check("the glow stays in place", std::fabs(g1 - g2) < 0.0003, g1, g2);
    return failures ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &gDev, nullptr, &gCtx))) {
        std::printf("FAIL no Direct3D 11 device\n");
        return 2;
    }
    ID3DBlob* code = Compile(kVertex, "vs_4_0");
    ID3D11VertexShader* vs = nullptr;
    gDev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vs);
    code = Compile(signal_ps40_hlsl, "ps_4_0");
    gDev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &gSignalPs);
    code = Compile(crt_ps40_hlsl, "ps_4_0");
    gDev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &gCrtPs);
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState* sampler = nullptr;
    gDev->CreateSamplerState(&sd, &sampler);
    gCtx->PSSetSamplers(0, 1, &sampler);
    gCtx->VSSetShader(vs, nullptr, 0);
    gCtx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // A plain look: the tube keeps the game's contrast and colors, so what comes out must be what went in.
    Settings st;
    st.sourceLines = 240;
    st.aspect = 0;
    st.mask = 1;
    st.maskSize = 3;
    st.maskStrength = 0.6f;
    st.maskHighlights = 0.0f;
    st.scanStrength = 1.0f;
    st.beamMin = 0.2f;
    st.beamMax = 0.4f;
    st.blur = 0.0f;
    st.glow = 0.0f;
    st.cable = 0;
    st.gamma = 2.2f;
    st.temperature = 6500.0f;
    st.saturation = 1.0f;
    st.phosphors = 0;
    st.brightness = 1.0f;
    if (argc > 1 && std::strcmp(argv[1], "--480i") == 0) return Check480i(st);

    int failures = 0;
    for (const bool hdr10 : {true, false})
        for (const auto& [white, screen] : {std::pair{203.0f, 1000.0f}, {100.0f, 1000.0f}, {203.0f, 465.0f}}) {
            const DXGI_FORMAT format = hdr10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R16G16B16A16_FLOAT;
            // The game's frame. scRGB goes in as 32-bit float: the same values without a half-float writer here.
            std::vector<uint32_t> ten;
            std::vector<float> flt;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const Color c = kPatches[x * kCount / W].c;
                    if (hdr10) {
                        auto v = [](double n) { return (uint32_t)std::lround(PqEncode(n) * 1023.0); };
                        ten.push_back(v(c.r) | v(c.g) << 10 | v(c.b) << 20 | 3u << 30);
                    } else {
                        const Color s = To709(c);
                        flt.insert(flt.end(), {(float)(s.r / 80), (float)(s.g / 80), (float)(s.b / 80), 1.0f});
                    }
                }
            ID3D11Texture2D* game = hdr10 ? Texture(format, W, H, D3D11_BIND_SHADER_RESOURCE, ten.data(), W * 4)
                                          : Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, W, H, D3D11_BIND_SHADER_RESOURCE, flt.data(), W * 16);
            rt::PassParams p = rt::MakeParamsFor(st, W, H, true, true, 10);
            rt::ApplyGameHdr(p, hdr10, white, screen);
            ID3D11Texture2D* signal = Texture(DXGI_FORMAT_R16G16B16A16_FLOAT, rt::kSignalTexW, rt::kSignalTexH,
                                              D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, nullptr, 0);
            ID3D11Texture2D* out = Texture(format, W, H, D3D11_BIND_RENDER_TARGET, nullptr, 0);
            ID3D11Texture2D* read = Texture(format, W, H, 0, nullptr, 0);
            Draw(gSignalPs, game, signal, &p.signal, sizeof(p.signal), (int)p.srcW, (int)p.srcH);
            Draw(gCrtPs, signal, out, &p.crt, sizeof(p.crt), W, H);
            gCtx->CopyResource(read, out);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (FAILED(gCtx->Map(read, 0, D3D11_MAP_READ, 0, &m))) return 2;
            for (int i = 0; i < kCount; ++i) {
                // The middle of the patch: 180 x 900 pixels, whole mask groups and whole lines.
                const int x0 = (i * W / kCount + 30) / 3 * 3, y0 = 90;
                double sum[3] = {}, peak = 0;
                for (int y = y0; y < y0 + 900; ++y)
                    for (int x = x0; x < x0 + 180; ++x) {
                        const uint8_t* row = (const uint8_t*)m.pData + (size_t)y * m.RowPitch;
                        Color c;
                        if (hdr10) {
                            uint32_t v;
                            std::memcpy(&v, row + x * 4, 4);
                            c = {PqDecode((v & 1023) / 1023.0), PqDecode(((v >> 10) & 1023) / 1023.0), PqDecode(((v >> 20) & 1023) / 1023.0)};
                        } else {
                            uint16_t v[3];
                            std::memcpy(v, row + x * 8, 6);
                            c = To2020({Half(v[0]) * 80.0, Half(v[1]) * 80.0, Half(v[2]) * 80.0});
                        }
                        sum[0] += c.r;
                        sum[1] += c.g;
                        sum[2] += c.b;
                        peak = std::max({peak, c.r, c.g, c.b});
                    }
                Color want = kPatches[i].c;
                const double fit = std::min(1.0, screen / std::max({want.r, want.g, want.b, 1.0}));
                want = {want.r * fit, want.g * fit, want.b * fit};
                const double got[3] = {sum[0] / 162000, sum[1] / 162000, sum[2] / 162000}, need[3] = {want.r, want.g, want.b};
                bool ok = peak <= screen * 1.02;
                for (int k = 0; k < 3; ++k) ok = ok && std::fabs(got[k] - need[k]) <= 0.5 + 0.05 * std::max({want.r, want.g, want.b});
                std::printf("%s %s, normal white %.0f, screen %.0f, %s: %.1f %.1f %.1f nits (%.0f %.0f %.0f in, peak %.0f)\n", ok ? "PASS" : "FAIL",
                            hdr10 ? "HDR10" : "scRGB", white, screen, kPatches[i].name, got[0], got[1], got[2], need[0], need[1], need[2], peak);
                failures += !ok;
            }
            gCtx->Unmap(read, 0);
            for (ID3D11Texture2D* t : {game, signal, out, read}) t->Release();
        }
    return failures ? 1 : 0;
}
