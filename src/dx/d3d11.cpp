// Phosphor's pass for Direct3D 11 swap chains.
//
// Runs on the game's immediate context, just before the game's Present: copies the back buffer (resolving it if it
// is multisampled), then draws the CRT shader over the back buffer. Every piece of pipeline state the pass touches
// is read first and put back afterward, so the game's next frame starts exactly where it left off.

#include "dx_common.h"

#include <d3d10_1.h>
#include <d3d11_1.h>

#include <cstring>

#include "hdr_output.h"

namespace phosphor::dx {
namespace {

constexpr UINT kMaxInstances = 256;   // class instances per shader stage (D3D11_SHADER_MAX_INTERFACES is 253)
constexpr int kTimers = 4;            // frames of GPU timing in flight
constexpr int kProbes = 3;            // black-bar probes in flight (Auto picture shape)

// HDR output with the filter off (0.25): the game's 8-bit picture into the 16-bit float back
// buffer, decoded with gamma 2.2 (the curve SDR games were made on) and scaled
// so white sits at Windows' SDR content brightness (scRGB 1.0 = 80 nits).
const char kPassThroughHlsl[] = R"(
Texture2D picture : register(t0);
cbuffer Params : register(b0) { float4 scale; };
float4 main(float2 uv : TEXCOORD0, float4 pos : SV_Position) : SV_Target {
    float3 c = picture.Load(int3(pos.xy, 0)).rgb;
    return float4(pow(max(c, 0.0), 2.2) * scale.x, 1.0);
}
)";

// The pipeline state the pass changes.
struct SavedState {
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11InputLayout* layout = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11HullShader* hs = nullptr;
    ID3D11DomainShader* ds = nullptr;
    ID3D11GeometryShader* gs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11ClassInstance* vsInst[kMaxInstances] = {};
    ID3D11ClassInstance* hsInst[kMaxInstances] = {};
    ID3D11ClassInstance* dsInst[kMaxInstances] = {};
    ID3D11ClassInstance* gsInst[kMaxInstances] = {};
    ID3D11ClassInstance* psInst[kMaxInstances] = {};
    UINT vsCount = kMaxInstances, hsCount = kMaxInstances, dsCount = kMaxInstances, gsCount = kMaxInstances,
         psCount = kMaxInstances;
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11Buffer* cb = nullptr;
    UINT cbFirst = 0, cbCount = 0;   // Direct3D 11.1 constant buffer range
    ID3D11RasterizerState* rs = nullptr;
    D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ID3D11RenderTargetView* rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11BlendState* blend = nullptr;
    float blendFactor[4] = {};
    UINT sampleMask = 0;
    ID3D11DepthStencilState* depth = nullptr;
    UINT stencilRef = 0;
    ID3D11Predicate* predicate = nullptr;
    BOOL predicateValue = FALSE;

    void Save(ID3D11DeviceContext* c, ID3D11DeviceContext1* c1) {
        c->IAGetPrimitiveTopology(&topology);
        c->IAGetInputLayout(&layout);
        c->VSGetShader(&vs, vsInst, &vsCount);
        c->HSGetShader(&hs, hsInst, &hsCount);
        c->DSGetShader(&ds, dsInst, &dsCount);
        c->GSGetShader(&gs, gsInst, &gsCount);
        c->PSGetShader(&ps, psInst, &psCount);
        c->PSGetShaderResources(0, 1, &srv);
        c->PSGetSamplers(0, 1, &sampler);
        if (c1)
            c1->PSGetConstantBuffers1(0, 1, &cb, &cbFirst, &cbCount);
        else
            c->PSGetConstantBuffers(0, 1, &cb);
        c->RSGetState(&rs);
        c->RSGetViewports(&viewportCount, viewports);
        c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, &dsv);
        c->OMGetBlendState(&blend, blendFactor, &sampleMask);
        c->OMGetDepthStencilState(&depth, &stencilRef);
        c->GetPredication(&predicate, &predicateValue);
    }

    void Restore(ID3D11DeviceContext* c, ID3D11DeviceContext1* c1) {
        c->IASetPrimitiveTopology(topology);
        c->IASetInputLayout(layout);
        c->VSSetShader(vs, vsInst, vsCount);
        c->HSSetShader(hs, hsInst, hsCount);
        c->DSSetShader(ds, dsInst, dsCount);
        c->GSSetShader(gs, gsInst, gsCount);
        c->PSSetShader(ps, psInst, psCount);
        c->PSSetShaderResources(0, 1, &srv);
        c->PSSetSamplers(0, 1, &sampler);
        if (c1 && cb && cbCount)
            c1->PSSetConstantBuffers1(0, 1, &cb, &cbFirst, &cbCount);
        else
            c->PSSetConstantBuffers(0, 1, &cb);
        c->RSSetState(rs);
        c->RSSetViewports(viewportCount, viewports);
        c->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, dsv);
        c->OMSetBlendState(blend, blendFactor, sampleMask);
        c->OMSetDepthStencilState(depth, stencilRef);
        c->SetPredication(predicate, predicateValue);
        Release();
    }

    void Release() {
        SafeRelease(layout);
        SafeRelease(vs);
        SafeRelease(hs);
        SafeRelease(ds);
        SafeRelease(gs);
        SafeRelease(ps);
        for (UINT i = 0; i < kMaxInstances; ++i) {
            SafeRelease(vsInst[i]);
            SafeRelease(hsInst[i]);
            SafeRelease(dsInst[i]);
            SafeRelease(gsInst[i]);
            SafeRelease(psInst[i]);
        }
        SafeRelease(srv);
        SafeRelease(sampler);
        SafeRelease(cb);
        SafeRelease(rs);
        for (auto& r : rtvs) SafeRelease(r);
        SafeRelease(dsv);
        SafeRelease(blend);
        SafeRelease(depth);
        SafeRelease(predicate);
    }
};

class D3D11Pass final : public Backend {
public:
    explicit D3D11Pass(ID3D11Device* device) : device_(device) {
        device_->GetImmediateContext(&ctx_);
        if (FAILED(ctx_->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&ctx1_))) ctx1_ = nullptr;
    }

    ~D3D11Pass() override {
        FreeTarget();
        for (auto& t : timers_) {
            SafeRelease(t.disjoint);
            SafeRelease(t.begin);
            SafeRelease(t.end);
        }
        SafeRelease(passPs_);
        SafeRelease(passCb_);
        SafeRelease(vs_);
        SafeRelease(ps_);
        SafeRelease(signalPs_);
        SafeRelease(cb_);
        SafeRelease(signalCb_);
        SafeRelease(signalSrv_);
        SafeRelease(signalRtv_);
        SafeRelease(signal_);
        SafeRelease(sampler_);
        SafeRelease(rs_);
        SafeRelease(ctx1_);
        SafeRelease(ctx_);
        SafeRelease(device_);
    }

    void Reset() override {
        FreeTarget();
        loggedUnsupported_ = false;
    }

    void Draw(IDXGISwapChain* swap, const ColorInfo& color) override {
        if (!Run(swap, color)) {
            if (hdr::Converted(swap)) PassThrough(swap);   // never leave an HDR swap chain's picture empty
            rt::NoteFrame(false, -1.0);
        }
    }

    void PassThrough(IDXGISwapChain* swap) override {
        ID3D11Texture2D* real = nullptr;
        ID3D11Texture2D* standIn = nullptr;
        hdr::Output out;
        if (!hdr::Target(swap, 0, __uuidof(ID3D11Texture2D), (void**)&real, (void**)&standIn, &out)) return;
        if (!passPs_ && !passFailed_) BuildPassThrough();
        D3D11_TEXTURE2D_DESC rd{}, sd{};
        real->GetDesc(&rd);
        standIn->GetDesc(&sd);   // the game's typed format (hdr_output.cpp)
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = sd.Format;
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sv.Texture2D.MipLevels = 1;
        D3D11_RENDER_TARGET_VIEW_DESC rv{};
        rv.Format = rd.Format;
        rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        ID3D11ShaderResourceView* srv = nullptr;
        ID3D11RenderTargetView* rtv = nullptr;
        if (passPs_ && SUCCEEDED(device_->CreateShaderResourceView(standIn, &sv, &srv)) &&
            SUCCEEDED(device_->CreateRenderTargetView(real, &rv, &rtv))) {
            const float scale[4] = {out.paperNits / 80.0f, 0.0f, 0.0f, 0.0f};
            D3D11_MAPPED_SUBRESOURCE m{};
            if (SUCCEEDED(ctx_->Map(passCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
                std::memcpy(m.pData, scale, sizeof(scale));
                ctx_->Unmap(passCb_, 0);
            }
            SavedState* saved = new SavedState();
            saved->Save(ctx_, ctx1_);
            ctx_->SetPredication(nullptr, FALSE);
            ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx_->IASetInputLayout(nullptr);
            ctx_->VSSetShader(vs_, nullptr, 0);
            ctx_->HSSetShader(nullptr, nullptr, 0);
            ctx_->DSSetShader(nullptr, nullptr, 0);
            ctx_->GSSetShader(nullptr, nullptr, 0);
            ctx_->RSSetState(rs_);
            const float ones[4] = {1.0f, 1.0f, 1.0f, 1.0f};
            ctx_->OMSetBlendState(nullptr, ones, 0xffffffff);
            ctx_->OMSetDepthStencilState(nullptr, 0);
            ctx_->OMSetRenderTargets(1, &rtv, nullptr);
            ctx_->PSSetShader(passPs_, nullptr, 0);
            ctx_->PSSetShaderResources(0, 1, &srv);
            ctx_->PSSetConstantBuffers(0, 1, &passCb_);
            D3D11_VIEWPORT vp{0.0f, 0.0f, (float)rd.Width, (float)rd.Height, 0.0f, 1.0f};
            ctx_->RSSetViewports(1, &vp);
            ctx_->Draw(3, 0);
            saved->Restore(ctx_, ctx1_);
            delete saved;
        } else if (!loggedPassThrough_) {
            loggedPassThrough_ = true;
            Log("HDR output: could not copy the game's picture (the screen may stay dark until the next resize).");
        }
        SafeRelease(rtv);
        SafeRelease(srv);
        SafeRelease(standIn);
        SafeRelease(real);
    }

private:
    struct Timer {
        ID3D11Query* disjoint = nullptr;
        ID3D11Query* begin = nullptr;
        ID3D11Query* end = nullptr;
        bool issued = false;
    };

    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* ctx_ = nullptr;
    ID3D11DeviceContext1* ctx1_ = nullptr;
    bool failed_ = false;
    bool buildFailed_ = false;   // shaders or states failed: never retried
    // HDR output's pass-through (built on first use)
    ID3D11PixelShader* passPs_ = nullptr;
    ID3D11Buffer* passCb_ = nullptr;
    bool passFailed_ = false;
    bool loggedPassThrough_ = false;
    rt::RetryGate retry_;
    bool loggedUnsupported_ = false;
    // Built once
    bool built_ = false;
    ID3D11VertexShader* vs_ = nullptr;
    ID3D11PixelShader* ps_ = nullptr;         // CRT pass
    ID3D11PixelShader* signalPs_ = nullptr;   // signal pass
    ID3D11Buffer* cb_ = nullptr;
    ID3D11Buffer* signalCb_ = nullptr;
    ID3D11Texture2D* signal_ = nullptr;       // signal texture (rt::kSignalTexW x kSignalTexH, RGBA16F)
    ID3D11RenderTargetView* signalRtv_ = nullptr;
    ID3D11ShaderResourceView* signalSrv_ = nullptr;
    ID3D11SamplerState* sampler_ = nullptr;
    ID3D11RasterizerState* rs_ = nullptr;
    Timer timers_[kTimers];
    UINT64 frame_ = 0;
    // Per back buffer size and format
    UINT width_ = 0, height_ = 0, samples_ = 0;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    bool shaderSrgb_ = false;
    ID3D11Texture2D* copy_ = nullptr;
    ID3D11ShaderResourceView* srv_ = nullptr;
    // Auto picture shape: one-pixel columns and rows of the frame, copied to memory the CPU reads a few frames later.
    struct Probe {
        ID3D11Texture2D* cols = nullptr;   // kProbeLines x height
        ID3D11Texture2D* rows = nullptr;   // width x kProbeLines
        bool issued = false;
    };
    Probe probes_[kProbes];
    UINT probeNext_ = 0;
    std::vector<uint8_t> probeCols_, probeRows_;

    // Reads finished probes (never waits) and starts a new one from the frame copy.
    void RunProbe() {
        const bool isFloat = format_ == DXGI_FORMAT_R16G16B16A16_FLOAT;
        const size_t pixel = isFloat ? 8 : 4;
        auto level = [&](const uint8_t* px) {
            if (isFloat) {
                uint16_t h[3];
                std::memcpy(h, px, sizeof(h));
                return rt::LevelFloat(h);
            }
            uint32_t v;
            std::memcpy(&v, px, 4);
            return format_ == DXGI_FORMAT_R10G10B10A2_UNORM ? rt::Level10(v) : rt::Level8(px);
        };
        for (auto& p : probes_) {
            if (!p.issued) continue;
            D3D11_MAPPED_SUBRESOURCE mc{}, mr{};
            if (ctx_->Map(p.cols, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mc) != S_OK) continue;
            if (ctx_->Map(p.rows, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mr) != S_OK) {
                ctx_->Unmap(p.cols, 0);
                continue;
            }
            probeCols_.resize((size_t)rt::kProbeLines * height_);
            probeRows_.resize((size_t)rt::kProbeLines * width_);
            for (UINT y = 0; y < height_; ++y) {
                const uint8_t* line = (const uint8_t*)mc.pData + (size_t)y * mc.RowPitch;
                for (UINT i = 0; i < rt::kProbeLines; ++i) {
                    probeCols_[(size_t)i * height_ + y] = level(line + i * pixel);
                }
            }
            for (UINT i = 0; i < rt::kProbeLines; ++i) {
                const uint8_t* line = (const uint8_t*)mr.pData + (size_t)i * mr.RowPitch;
                for (UINT x = 0; x < width_; ++x) {
                    probeRows_[(size_t)i * width_ + x] = level(line + x * pixel);
                }
            }
            ctx_->Unmap(p.rows, 0);
            ctx_->Unmap(p.cols, 0);
            p.issued = false;
            rt::FeedProbe(width_, height_, probeCols_.data(), probeRows_.data());
        }
        Probe& p = probes_[probeNext_ % kProbes];
        if (p.issued) return;   // the GPU hasn't caught up: skip this one
        if (!p.cols) {
            D3D11_TEXTURE2D_DESC td{};
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = format_;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_STAGING;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            td.Width = rt::kProbeLines;
            td.Height = height_;
            if (FAILED(device_->CreateTexture2D(&td, nullptr, &p.cols))) return;
            td.Width = width_;
            td.Height = rt::kProbeLines;
            if (FAILED(device_->CreateTexture2D(&td, nullptr, &p.rows))) {
                SafeRelease(p.cols);
                return;
            }
        }
        for (UINT i = 0; i < rt::kProbeLines; ++i) {
            const UINT x = rt::ProbePos(i, width_), y = rt::ProbePos(i, height_);
            D3D11_BOX col{x, 0, 0, x + 1, height_, 1};
            ctx_->CopySubresourceRegion(p.cols, 0, i, 0, 0, copy_, 0, &col);
            D3D11_BOX row{0, y, 0, width_, y + 1, 1};
            ctx_->CopySubresourceRegion(p.rows, 0, 0, i, 0, copy_, 0, &row);
        }
        p.issued = true;
        ++probeNext_;
        rt::ProbeStarted("Direct3D 11");
    }

    void FreeTarget() {
        for (auto& p : probes_) {
            SafeRelease(p.cols);
            SafeRelease(p.rows);
            p.issued = false;
        }
        SafeRelease(srv_);
        SafeRelease(copy_);
        width_ = height_ = samples_ = 0;
        format_ = DXGI_FORMAT_UNKNOWN;
    }

    void Unsupported(const char* why, int format) {
        if (!loggedUnsupported_) Log("Direct3D 11 swap chain not filtered (format %d): %s", format, why);
        loggedUnsupported_ = true;
        rt::SetOutput(2);
    }

    bool Build() {
        const std::vector<char>* vs = nullptr;
        const std::vector<char>* sps = nullptr;
        const std::vector<char>* ps = nullptr;
        if (!Sm4Shaders(&vs, &sps, &ps)) return false;
        if (FAILED(device_->CreateVertexShader(vs->data(), vs->size(), nullptr, &vs_))) return false;
        if (FAILED(device_->CreatePixelShader(ps->data(), ps->size(), nullptr, &ps_))) return false;
        if (FAILED(device_->CreatePixelShader(sps->data(), sps->size(), nullptr, &signalPs_))) return false;
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = (sizeof(rt::CrtParams) + 15) & ~15u;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device_->CreateBuffer(&bd, nullptr, &cb_))) return false;
        bd.ByteWidth = (sizeof(rt::SignalParams) + 15) & ~15u;
        if (FAILED(device_->CreateBuffer(&bd, nullptr, &signalCb_))) return false;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = rt::kSignalTexW;
        td.Height = rt::kSignalTexH;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device_->CreateTexture2D(&td, nullptr, &signal_))) return false;
        if (FAILED(device_->CreateRenderTargetView(signal_, nullptr, &signalRtv_))) return false;
        if (FAILED(device_->CreateShaderResourceView(signal_, nullptr, &signalSrv_))) return false;
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device_->CreateSamplerState(&sd, &sampler_))) return false;
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        if (FAILED(device_->CreateRasterizerState(&rd, &rs_))) return false;
        // Timing is optional: without it the app shows no GPU cost.
        for (auto& t : timers_) {
            D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
            D3D11_QUERY_DESC ts{D3D11_QUERY_TIMESTAMP, 0};
            if (FAILED(device_->CreateQuery(&qd, &t.disjoint)) || FAILED(device_->CreateQuery(&ts, &t.begin)) ||
                FAILED(device_->CreateQuery(&ts, &t.end))) {
                SafeRelease(t.disjoint);
                SafeRelease(t.begin);
                SafeRelease(t.end);
            }
        }
        return true;
    }

    void BuildPassThrough() {
        passFailed_ = true;   // once: a failure is logged at the first frame
        const std::vector<char>* vs = nullptr;
        const std::vector<char>* sps = nullptr;
        const std::vector<char>* ps = nullptr;
        std::vector<char> blob;
        if (!Sm4Shaders(&vs, &sps, &ps) ||
            !CompileHlsl(kPassThroughHlsl, sizeof(kPassThroughHlsl) - 1, "ps_4_0", blob, "Direct3D 11"))
            return;
        if (!vs_ && FAILED(device_->CreateVertexShader(vs->data(), vs->size(), nullptr, &vs_))) return;
        if (!rs_) {
            D3D11_RASTERIZER_DESC rd{};
            rd.FillMode = D3D11_FILL_SOLID;
            rd.CullMode = D3D11_CULL_NONE;
            rd.DepthClipEnable = TRUE;
            if (FAILED(device_->CreateRasterizerState(&rd, &rs_))) return;
        }
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = 16;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device_->CreateBuffer(&bd, nullptr, &passCb_))) return;
        if (FAILED(device_->CreatePixelShader(blob.data(), blob.size(), nullptr, &passPs_))) {
            passPs_ = nullptr;
            return;
        }
        passFailed_ = false;
    }

    // GPU time of the pass a few frames ago, without waiting. -1 when not ready.
    double ReadTimer(Timer& t) {
        if (!t.issued || !t.disjoint) return -1.0;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
        UINT64 a = 0, b = 0;
        if (ctx_->GetData(t.disjoint, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return -1.0;
        if (ctx_->GetData(t.begin, &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return -1.0;
        if (ctx_->GetData(t.end, &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return -1.0;
        t.issued = false;
        if (dj.Disjoint || !dj.Frequency || b < a) return -1.0;
        return (double)(b - a) * 1000.0 / (double)dj.Frequency;
    }

    bool Run(IDXGISwapChain* swap, const ColorInfo& color) {
        if (failed_) {
            if (buildFailed_ || !rt::ShouldRetry(retry_)) return false;
            failed_ = false;   // the frame copy failed earlier: try again
        }
        if (device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_10_0) {
            Unsupported("the game uses a Direct3D 9-class feature level.", 0);
            return false;
        }
        ID3D11Texture2D* back = nullptr;
        if (FAILED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back)) || !back) return false;
        struct BackRef {
            ID3D11Texture2D*& r;
            ~BackRef() { SafeRelease(r); }   // borrowed for this frame only
        } backRef{back};
        // HDR output: the game drew into Phosphor's stand-in (what GetBuffer gave above); the pass draws into the
        // real 16-bit float back buffer.
        ID3D11Texture2D* real = nullptr;
        ID3D11Texture2D* standIn = nullptr;
        hdr::Output hdrOut;
        const bool toHdr = hdr::Target(swap, 0, __uuidof(ID3D11Texture2D), (void**)&real, (void**)&standIn, &hdrOut);
        SafeRelease(standIn);
        struct RealRef {
            ID3D11Texture2D*& r;
            ~RealRef() { SafeRelease(r); }
        } realRef{real};

        D3D11_TEXTURE2D_DESC d{};
        back->GetDesc(&d);
        if (!(d.BindFlags & D3D11_BIND_RENDER_TARGET) || d.ArraySize != 1) {
            Unsupported("the back buffer can't be drawn to.", (int)d.Format);
            return false;
        }
        if (copy_ && (d.Width != width_ || d.Height != height_ || d.Format != format_ || d.SampleDesc.Count != samples_))
            FreeTarget();
        if (!copy_) {
            if (!PlanFormat(d.Format, color, shaderSrgb_)) {
                Unsupported("HDR that isn't filtered, or an unusual format.", (int)d.Format);
                return false;
            }
            if (!built_) {
                built_ = true;
                if (!Build()) {
                    Log("Direct3D 11: could not set up the filter; frames pass through.");
                    failed_ = true;
                    buildFailed_ = true;
                    return false;
                }
            }
            D3D11_TEXTURE2D_DESC cd{};
            cd.Width = d.Width;
            cd.Height = d.Height;
            cd.MipLevels = 1;
            cd.ArraySize = 1;
            cd.Format = d.Format;
            cd.SampleDesc.Count = 1;
            cd.Usage = D3D11_USAGE_DEFAULT;
            cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(device_->CreateTexture2D(&cd, nullptr, &copy_)) ||
                FAILED(device_->CreateShaderResourceView(copy_, nullptr, &srv_))) {
                FreeTarget();
                failed_ = true;
                rt::NoteFailure(retry_, "Direct3D 11: could not make the frame copy");
                return false;
            }
            width_ = d.Width;
            height_ = d.Height;
            format_ = d.Format;
            samples_ = d.SampleDesc.Count;
            Log("Direct3D 11 swap chain %ux%u ready (format %d, %u samples, %s).", width_, height_, (int)format_, samples_,
                shaderSrgb_ ? "encoded by the shader" : "sRGB views");
        }

        D3D11_RENDER_TARGET_VIEW_DESC rv{};
        rv.Format = toHdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : d.Format;
        rv.ViewDimension = d.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
        ID3D11RenderTargetView* rtv = nullptr;
        if (FAILED(device_->CreateRenderTargetView(toHdr ? real : back, &rv, &rtv)) || !rtv) return false;

        Timer& timer = timers_[frame_++ % kTimers];
        const double gpuMs = ReadTimer(timer);

        SavedState* saved = new SavedState();   // ~10 KB of slots: kept off the game's stack
        saved->Save(ctx_, ctx1_);

        if (d.SampleDesc.Count > 1)
            ctx_->ResolveSubresource(copy_, 0, back, 0, d.Format);
        else
            ctx_->CopyResource(copy_, back);
        if (rt::WantProbe()) RunProbe();

        const bool timed = timer.disjoint != nullptr;
        if (timed) {
            ctx_->Begin(timer.disjoint);
            ctx_->End(timer.begin);
        }
        rt::PassParams params = MakeSwapParams(format_, width_, height_, shaderSrgb_, color);
        if (toHdr) rt::ApplyHdrOutput(params, hdrOut.paperNits, hdrOut.peakNits);
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(ctx_->Map(cb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            std::memcpy(m.pData, &params.crt, sizeof(params.crt));
            ctx_->Unmap(cb_, 0);
        }
        if (SUCCEEDED(ctx_->Map(signalCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            std::memcpy(m.pData, &params.signal, sizeof(params.signal));
            ctx_->Unmap(signalCb_, 0);
        }
        ctx_->SetPredication(nullptr, FALSE);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->IASetInputLayout(nullptr);
        ctx_->VSSetShader(vs_, nullptr, 0);
        ctx_->HSSetShader(nullptr, nullptr, 0);
        ctx_->DSSetShader(nullptr, nullptr, 0);
        ctx_->GSSetShader(nullptr, nullptr, 0);
        ctx_->PSSetSamplers(0, 1, &sampler_);
        ctx_->RSSetState(rs_);
        const float ones[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        ctx_->OMSetBlendState(nullptr, ones, 0xffffffff);
        ctx_->OMSetDepthStencilState(nullptr, 0);
        // 1. Signal pass: the copy -> the first srcW x srcH texels of the signal texture.
        ctx_->OMSetRenderTargets(1, &signalRtv_, nullptr);
        ctx_->PSSetShader(signalPs_, nullptr, 0);
        ctx_->PSSetShaderResources(0, 1, &srv_);
        ctx_->PSSetConstantBuffers(0, 1, &signalCb_);
        D3D11_VIEWPORT svp{0.0f, 0.0f, (float)params.srcW, (float)params.srcH, 0.0f, 1.0f};
        ctx_->RSSetViewports(1, &svp);
        ctx_->Draw(3, 0);
        // 2. CRT pass: the signal texture -> the back buffer (target first, so the texture is no longer bound as one).
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        ctx_->PSSetShader(ps_, nullptr, 0);
        ctx_->PSSetShaderResources(0, 1, &signalSrv_);
        ctx_->PSSetConstantBuffers(0, 1, &cb_);
        D3D11_VIEWPORT vp{0.0f, 0.0f, (float)width_, (float)height_, 0.0f, 1.0f};
        ctx_->RSSetViewports(1, &vp);
        ctx_->Draw(3, 0);
        if (timed) {
            ctx_->End(timer.end);
            ctx_->End(timer.disjoint);
            timer.issued = true;
        }

        saved->Restore(ctx_, ctx1_);
        delete saved;
        rtv->Release();
        rt::SetOutput(1);
        rt::NoteFrame(true, gpuMs);
        return true;
    }
};

}  // namespace

namespace {
// On Windows, a game's Direct3D 10 device also answers as Direct3D 11, but its Direct3D 11 context ignores every call.
// A viewport that doesn't stick tells the two apart. Only asked of devices that answer as Direct3D 10 too.
bool IgnoresD3D11(IUnknown* device, ID3D11Device* d) {
    ID3D10Device* ten = nullptr;
    if (FAILED(device->QueryInterface(__uuidof(ID3D10Device), (void**)&ten)) || !ten) return false;
    ten->Release();
    ID3D11DeviceContext* ctx = nullptr;
    d->GetImmediateContext(&ctx);
    if (!ctx) return true;
    D3D11_VIEWPORT before[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {}, after{};
    UINT count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE, one = 1;
    ctx->RSGetViewports(&count, before);
    const D3D11_VIEWPORT mark{3, 5, 17, 19, 0, 1};
    ctx->RSSetViewports(1, &mark);
    ctx->RSGetViewports(&one, &after);
    ctx->RSSetViewports(count, count ? before : nullptr);
    ctx->Release();
    return one != 1 || after.TopLeftX != mark.TopLeftX || after.Width != mark.Width || after.Height != mark.Height;
}
}  // namespace

Backend* NewD3D11Backend(IUnknown* device) {
    ID3D11Device* d = nullptr;
    if (!device || FAILED(device->QueryInterface(__uuidof(ID3D11Device), (void**)&d)) || !d) return nullptr;
    if (IgnoresD3D11(device, d)) {
        d->Release();
        return nullptr;
    }
    return new D3D11Pass(d);   // keeps the reference
}

}  // namespace phosphor::dx
