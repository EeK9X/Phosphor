// Phosphor's pass for Direct3D 10 swap chains. The same steps as the Direct3D 11 pass (d3d11.cpp) through the
// Direct3D 10 device, which is also its own immediate context.

#include "dx_common.h"

#include <d3d10_1.h>

#include <cstring>

namespace phosphor::dx {
namespace {

constexpr int kTimers = 4;
constexpr int kProbes = 3;   // probes in flight

struct SavedState10 {
    D3D10_PRIMITIVE_TOPOLOGY topology = D3D10_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D10InputLayout* layout = nullptr;
    ID3D10VertexShader* vs = nullptr;
    ID3D10GeometryShader* gs = nullptr;
    ID3D10PixelShader* ps = nullptr;
    ID3D10ShaderResourceView* srv = nullptr;
    ID3D10SamplerState* sampler = nullptr;
    ID3D10Buffer* cb = nullptr;
    ID3D10RasterizerState* rs = nullptr;
    D3D10_VIEWPORT viewports[D3D10_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT viewportCount = D3D10_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ID3D10RenderTargetView* rtvs[D3D10_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D10DepthStencilView* dsv = nullptr;
    ID3D10BlendState* blend = nullptr;
    float blendFactor[4] = {};
    UINT sampleMask = 0;
    ID3D10DepthStencilState* depth = nullptr;
    UINT stencilRef = 0;
    ID3D10Predicate* predicate = nullptr;
    BOOL predicateValue = FALSE;

    void Save(ID3D10Device* d) {
        d->IAGetPrimitiveTopology(&topology);
        d->IAGetInputLayout(&layout);
        d->VSGetShader(&vs);
        d->GSGetShader(&gs);
        d->PSGetShader(&ps);
        d->PSGetShaderResources(0, 1, &srv);
        d->PSGetSamplers(0, 1, &sampler);
        d->PSGetConstantBuffers(0, 1, &cb);
        d->RSGetState(&rs);
        d->RSGetViewports(&viewportCount, viewports);
        d->OMGetRenderTargets(D3D10_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, &dsv);
        d->OMGetBlendState(&blend, blendFactor, &sampleMask);
        d->OMGetDepthStencilState(&depth, &stencilRef);
        d->GetPredication(&predicate, &predicateValue);
    }

    void Restore(ID3D10Device* d) {
        d->IASetPrimitiveTopology(topology);
        d->IASetInputLayout(layout);
        d->VSSetShader(vs);
        d->GSSetShader(gs);
        d->PSSetShader(ps);
        d->PSSetShaderResources(0, 1, &srv);
        d->PSSetSamplers(0, 1, &sampler);
        d->PSSetConstantBuffers(0, 1, &cb);
        d->RSSetState(rs);
        d->RSSetViewports(viewportCount, viewports);
        d->OMSetRenderTargets(D3D10_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, dsv);
        d->OMSetBlendState(blend, blendFactor, sampleMask);
        d->OMSetDepthStencilState(depth, stencilRef);
        d->SetPredication(predicate, predicateValue);
        SafeRelease(layout);
        SafeRelease(vs);
        SafeRelease(gs);
        SafeRelease(ps);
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

class D3D10Pass final : public Backend {
public:
    explicit D3D10Pass(ID3D10Device* device) : device_(device) {}

    ~D3D10Pass() override {
        FreeTarget();
        for (auto& t : timers_) {
            SafeRelease(t.disjoint);
            SafeRelease(t.begin);
            SafeRelease(t.end);
        }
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
        SafeRelease(device_);
    }

    void Reset() override {
        FreeTarget();
        loggedUnsupported_ = false;
    }

    bool Draw(IDXGISwapChain* swap, const ColorInfo& color) override {
        if (Run(swap, color)) return true;
        rt::NoteFrame(false, -1.0);
        return false;
    }

private:
    struct Timer {
        ID3D10Query* disjoint = nullptr;
        ID3D10Query* begin = nullptr;
        ID3D10Query* end = nullptr;
        bool issued = false;
    };

    ID3D10Device* device_ = nullptr;
    bool failed_ = false;
    bool buildFailed_ = false;   // shaders or states failed: never retried
    rt::RetryGate retry_;
    bool loggedUnsupported_ = false;
    bool built_ = false;
    ID3D10VertexShader* vs_ = nullptr;
    ID3D10PixelShader* ps_ = nullptr;         // CRT pass
    ID3D10PixelShader* signalPs_ = nullptr;   // signal pass
    ID3D10Buffer* cb_ = nullptr;
    ID3D10Buffer* signalCb_ = nullptr;
    ID3D10Texture2D* signal_ = nullptr;       // signal texture (rt::kSignalTexW x kSignalTexH, RGBA16F)
    ID3D10RenderTargetView* signalRtv_ = nullptr;
    ID3D10ShaderResourceView* signalSrv_ = nullptr;
    ID3D10SamplerState* sampler_ = nullptr;
    ID3D10RasterizerState* rs_ = nullptr;
    Timer timers_[kTimers];
    UINT64 frame_ = 0;
    UINT width_ = 0, height_ = 0, samples_ = 0;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    bool shaderSrgb_ = false;
    ID3D10Texture2D* copy_ = nullptr;
    ID3D10ShaderResourceView* srv_ = nullptr;

    // Probes, as in d3d11.cpp: one-pixel columns and rows of the frame, copied to memory the CPU reads a few frames later.
    struct Probe {
        ID3D10Texture2D* cols = nullptr;   // kProbeLines x height
        ID3D10Texture2D* rows = nullptr;   // width x kProbeLines
        bool issued = false;
    };
    Probe probes_[kProbes];
    UINT probeNext_ = 0;
    std::vector<uint8_t> probeCols_, probeRows_;

    // Reads finished probes (never waits) and starts a new one from the frame copy.
    void RunProbe() {
        const size_t pixel = PixelBytes(format_);
        for (auto& p : probes_) {
            if (!p.issued) continue;
            D3D10_MAPPED_TEXTURE2D mc{}, mr{};
            if (p.cols->Map(0, D3D10_MAP_READ, D3D10_MAP_FLAG_DO_NOT_WAIT, &mc) != S_OK) continue;
            if (p.rows->Map(0, D3D10_MAP_READ, D3D10_MAP_FLAG_DO_NOT_WAIT, &mr) != S_OK) {
                p.cols->Unmap(0);
                continue;
            }
            probeCols_.resize((size_t)rt::kProbeLines * height_);
            probeRows_.resize((size_t)rt::kProbeLines * width_);
            for (UINT y = 0; y < height_; ++y) {
                const uint8_t* line = (const uint8_t*)mc.pData + (size_t)y * mc.RowPitch;
                for (UINT i = 0; i < rt::kProbeLines; ++i) {
                    probeCols_[(size_t)i * height_ + y] = PixelLevel(format_, line + i * pixel);
                }
            }
            for (UINT i = 0; i < rt::kProbeLines; ++i) {
                const uint8_t* line = (const uint8_t*)mr.pData + (size_t)i * mr.RowPitch;
                for (UINT x = 0; x < width_; ++x) {
                    probeRows_[(size_t)i * width_ + x] = PixelLevel(format_, line + x * pixel);
                }
            }
            p.rows->Unmap(0);
            p.cols->Unmap(0);
            p.issued = false;
            rt::FeedProbe(width_, height_, probeCols_.data(), probeRows_.data());
        }
        Probe& p = probes_[probeNext_ % kProbes];
        if (p.issued) return;   // the GPU hasn't caught up: skip this one
        if (!p.cols) {
            D3D10_TEXTURE2D_DESC td{};
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = format_;
            td.SampleDesc.Count = 1;
            td.Usage = D3D10_USAGE_STAGING;
            td.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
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
            const UINT x = rt::ProbeAt(i, width_), y = rt::ProbeAt(i, height_);
            D3D10_BOX col{x, 0, 0, x + 1, height_, 1};
            device_->CopySubresourceRegion(p.cols, 0, i, 0, 0, copy_, 0, &col);
            D3D10_BOX row{0, y, 0, width_, y + 1, 1};
            device_->CopySubresourceRegion(p.rows, 0, 0, i, 0, copy_, 0, &row);
        }
        p.issued = true;
        ++probeNext_;
        rt::ProbeStarted("Direct3D 10");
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
        if (!loggedUnsupported_) Log("Direct3D 10 swap chain not filtered (format %d): %s", format, why);
        loggedUnsupported_ = true;
        rt::SetOutput(2);
    }

    bool Build() {
        const std::vector<char>* vs = nullptr;
        const std::vector<char>* sps = nullptr;
        const std::vector<char>* ps = nullptr;
        if (!Sm4Shaders(&vs, &sps, &ps)) return false;
        if (FAILED(device_->CreateVertexShader(vs->data(), vs->size(), &vs_))) return false;
        if (FAILED(device_->CreatePixelShader(ps->data(), ps->size(), &ps_))) return false;
        if (FAILED(device_->CreatePixelShader(sps->data(), sps->size(), &signalPs_))) return false;
        D3D10_BUFFER_DESC bd{};
        bd.ByteWidth = (sizeof(rt::CrtParams) + 15) & ~15u;
        bd.Usage = D3D10_USAGE_DYNAMIC;
        bd.BindFlags = D3D10_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D10_CPU_ACCESS_WRITE;
        if (FAILED(device_->CreateBuffer(&bd, nullptr, &cb_))) return false;
        bd.ByteWidth = (sizeof(rt::SignalParams) + 15) & ~15u;
        if (FAILED(device_->CreateBuffer(&bd, nullptr, &signalCb_))) return false;
        D3D10_TEXTURE2D_DESC td{};
        td.Width = rt::kSignalTexW;
        td.Height = rt::kSignalTexH;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D10_USAGE_DEFAULT;
        td.BindFlags = D3D10_BIND_RENDER_TARGET | D3D10_BIND_SHADER_RESOURCE;
        if (FAILED(device_->CreateTexture2D(&td, nullptr, &signal_))) return false;
        if (FAILED(device_->CreateRenderTargetView(signal_, nullptr, &signalRtv_))) return false;
        if (FAILED(device_->CreateShaderResourceView(signal_, nullptr, &signalSrv_))) return false;
        D3D10_SAMPLER_DESC sd{};
        sd.Filter = D3D10_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D10_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D10_COMPARISON_NEVER;
        sd.MaxLOD = D3D10_FLOAT32_MAX;
        if (FAILED(device_->CreateSamplerState(&sd, &sampler_))) return false;
        D3D10_RASTERIZER_DESC rd{};
        rd.FillMode = D3D10_FILL_SOLID;
        rd.CullMode = D3D10_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        if (FAILED(device_->CreateRasterizerState(&rd, &rs_))) return false;
        for (auto& t : timers_) {
            D3D10_QUERY_DESC qd{D3D10_QUERY_TIMESTAMP_DISJOINT, 0};
            D3D10_QUERY_DESC ts{D3D10_QUERY_TIMESTAMP, 0};
            if (FAILED(device_->CreateQuery(&qd, &t.disjoint)) || FAILED(device_->CreateQuery(&ts, &t.begin)) ||
                FAILED(device_->CreateQuery(&ts, &t.end))) {
                SafeRelease(t.disjoint);
                SafeRelease(t.begin);
                SafeRelease(t.end);
            }
        }
        return true;
    }

    double ReadTimer(Timer& t) {
        if (!t.issued || !t.disjoint) return -1.0;
        D3D10_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
        UINT64 a = 0, b = 0;
        if (t.disjoint->GetData(&dj, sizeof(dj), D3D10_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return -1.0;
        if (t.begin->GetData(&a, sizeof(a), D3D10_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return -1.0;
        if (t.end->GetData(&b, sizeof(b), D3D10_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return -1.0;
        t.issued = false;
        if (dj.Disjoint || !dj.Frequency || b < a) return -1.0;
        return (double)(b - a) * 1000.0 / (double)dj.Frequency;
    }

    bool Run(IDXGISwapChain* swap, const ColorInfo& color) {
        if (failed_) {
            if (buildFailed_ || !rt::ShouldRetry(retry_)) return false;
            failed_ = false;   // the frame copy failed earlier: try again
        }
        ID3D10Device1* d1 = nullptr;
        if (SUCCEEDED(device_->QueryInterface(__uuidof(ID3D10Device1), (void**)&d1)) && d1) {
            const bool level9 = d1->GetFeatureLevel() < D3D10_FEATURE_LEVEL_10_0;
            d1->Release();
            if (level9) {
                Unsupported("the game uses a Direct3D 9-class feature level.", 0);
                return false;
            }
        }
        ID3D10Texture2D* back = nullptr;
        if (FAILED(swap->GetBuffer(0, __uuidof(ID3D10Texture2D), (void**)&back)) || !back) return false;
        struct BackRef {
            ID3D10Texture2D*& r;
            ~BackRef() { SafeRelease(r); }
        } backRef{back};

        D3D10_TEXTURE2D_DESC d{};
        back->GetDesc(&d);
        if (!(d.BindFlags & D3D10_BIND_RENDER_TARGET) || d.ArraySize != 1) {
            Unsupported("the back buffer can't be drawn to.", (int)d.Format);
            return false;
        }
        if (copy_ && (d.Width != width_ || d.Height != height_ || d.Format != format_ || d.SampleDesc.Count != samples_))
            FreeTarget();
        if (!copy_) {
            if (!PlanFormat(d.Format, color, shaderSrgb_)) {
                Unsupported("this version handles SDR only.", (int)d.Format);
                return false;
            }
            if (!built_) {
                built_ = true;
                if (!Build()) {
                    Log("Direct3D 10: could not set up the filter; frames pass through.");
                    failed_ = true;
                    buildFailed_ = true;
                    return false;
                }
            }
            D3D10_TEXTURE2D_DESC cd{};
            cd.Width = d.Width;
            cd.Height = d.Height;
            cd.MipLevels = 1;
            cd.ArraySize = 1;
            cd.Format = d.Format;
            cd.SampleDesc.Count = 1;
            cd.Usage = D3D10_USAGE_DEFAULT;
            cd.BindFlags = D3D10_BIND_SHADER_RESOURCE;
            if (FAILED(device_->CreateTexture2D(&cd, nullptr, &copy_)) ||
                FAILED(device_->CreateShaderResourceView(copy_, nullptr, &srv_))) {
                FreeTarget();
                failed_ = true;
                rt::NoteFailure(retry_, "Direct3D 10: could not make the frame copy");
                return false;
            }
            width_ = d.Width;
            height_ = d.Height;
            format_ = d.Format;
            samples_ = d.SampleDesc.Count;
            Log("Direct3D 10 swap chain %ux%u ready (format %d, %u samples, %s).", width_, height_, (int)format_, samples_,
                shaderSrgb_ ? "encoded by the shader" : "sRGB views");
        }

        D3D10_RENDER_TARGET_VIEW_DESC rv{};
        rv.Format = d.Format;
        rv.ViewDimension = d.SampleDesc.Count > 1 ? D3D10_RTV_DIMENSION_TEXTURE2DMS : D3D10_RTV_DIMENSION_TEXTURE2D;
        ID3D10RenderTargetView* rtv = nullptr;
        if (FAILED(device_->CreateRenderTargetView(back, &rv, &rtv)) || !rtv) return false;

        Timer& timer = timers_[frame_++ % kTimers];
        const double gpuMs = ReadTimer(timer);

        SavedState10 saved;
        saved.Save(device_);

        if (d.SampleDesc.Count > 1)
            device_->ResolveSubresource(copy_, 0, back, 0, d.Format);
        else
            device_->CopyResource(copy_, back);
        if (rt::WantProbe()) RunProbe();

        const bool timed = timer.disjoint != nullptr;
        if (timed) {
            timer.disjoint->Begin();
            timer.begin->End();
        }
        const rt::PassParams params = MakeSwapParams(format_, width_, height_, shaderSrgb_, color);
        void* mapped = nullptr;
        if (SUCCEEDED(cb_->Map(D3D10_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped, &params.crt, sizeof(params.crt));
            cb_->Unmap();
        }
        if (SUCCEEDED(signalCb_->Map(D3D10_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped, &params.signal, sizeof(params.signal));
            signalCb_->Unmap();
        }
        device_->SetPredication(nullptr, FALSE);
        device_->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        device_->IASetInputLayout(nullptr);
        device_->VSSetShader(vs_);
        device_->GSSetShader(nullptr);
        device_->PSSetSamplers(0, 1, &sampler_);
        device_->RSSetState(rs_);
        const float ones[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        device_->OMSetBlendState(nullptr, ones, 0xffffffff);
        device_->OMSetDepthStencilState(nullptr, 0);
        // 1. Signal pass: the copy -> the first srcW x srcH texels of the signal texture.
        device_->OMSetRenderTargets(1, &signalRtv_, nullptr);
        device_->PSSetShader(signalPs_);
        device_->PSSetShaderResources(0, 1, &srv_);
        device_->PSSetConstantBuffers(0, 1, &signalCb_);
        D3D10_VIEWPORT svp{0, 0, params.srcW, params.srcH, 0.0f, 1.0f};
        device_->RSSetViewports(1, &svp);
        device_->Draw(3, 0);
        // 2. CRT pass: the signal texture -> the back buffer.
        device_->OMSetRenderTargets(1, &rtv, nullptr);
        device_->PSSetShader(ps_);
        device_->PSSetShaderResources(0, 1, &signalSrv_);
        device_->PSSetConstantBuffers(0, 1, &cb_);
        D3D10_VIEWPORT vp{0, 0, width_, height_, 0.0f, 1.0f};
        device_->RSSetViewports(1, &vp);
        device_->Draw(3, 0);
        if (timed) {
            timer.end->End();
            timer.disjoint->End();
            timer.issued = true;
        }

        saved.Restore(device_);
        rtv->Release();
        rt::SetOutput(1);
        rt::NoteFrame(true, gpuMs);
        return true;
    }
};

}  // namespace

Backend* NewD3D10Backend(IUnknown* device) {
    ID3D10Device* d = nullptr;
    if (!device || FAILED(device->QueryInterface(__uuidof(ID3D10Device), (void**)&d)) || !d) return nullptr;
    return new D3D10Pass(d);
}

}  // namespace phosphor::dx
