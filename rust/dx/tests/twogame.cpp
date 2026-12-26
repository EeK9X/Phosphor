// A Direct3D 11 stand-in game for what ../../../tests/dx11game.cpp doesn't cover:
//   twogame.exe --out FILE [--load DLL] [--frames N] [--flip]
// Two windows of different sizes, each with a swap chain and black bars of its own. Before every present the game binds an
// object of its own for everything a filter could touch, and checks after the present that all of it is still bound.
// From --load on: threads made after the DLL came, presents from such a thread, and attempts to unload the DLL.
// The second window goes at two thirds of the run.

#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

FILE* g_out = stdout;
ID3D11Device* g_device;
ID3D11DeviceContext* g_context;

void Check(const char* what, HRESULT hr) {
    if (SUCCEEDED(hr)) return;
    std::fprintf(g_out, "FAIL %s hr=0x%08lx\n", what, (unsigned long)hr);
    std::fclose(g_out);
    ExitProcess(1);
}

struct Window {
    HWND hwnd = nullptr;
    int width = 0, height = 0, bar = 0;
    IDXGISwapChain* swap = nullptr;
    ID3D11Texture2D* picture = nullptr;

    void Make(int x, int w, int h, int blackBar, bool flip) {
        width = w, height = h, bar = blackBar;
        hwnd = CreateWindowExW(0, L"twogame", L"Two windows", WS_POPUP | WS_VISIBLE, x, 0, w, h, nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
        IDXGIDevice* dxgi = nullptr;
        IDXGIAdapter* adapter = nullptr;
        IDXGIFactory* factory = nullptr;
        Check("IDXGIDevice", g_device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgi));
        Check("GetAdapter", dxgi->GetAdapter(&adapter));
        Check("GetParent", adapter->GetParent(__uuidof(IDXGIFactory), (void**)&factory));
        DXGI_SWAP_CHAIN_DESC d{};
        d.BufferDesc.Width = w;
        d.BufferDesc.Height = h;
        d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = flip ? 2 : 1;
        d.OutputWindow = hwnd;
        d.Windowed = TRUE;
        d.SwapEffect = flip ? DXGI_SWAP_EFFECT_FLIP_DISCARD : DXGI_SWAP_EFFECT_DISCARD;
        Check("CreateSwapChain", factory->CreateSwapChain(g_device, &d, &swap));
        factory->Release();
        adapter->Release();
        dxgi->Release();
        std::vector<uint32_t> px((size_t)w * h, 0xff000000u);
        for (int y = bar; y < h - bar; ++y)
            for (int i = 0; i < w; ++i) px[(size_t)y * w + i] = i / 20 % 2 ? 0xffc0c0c0u : 0xff40a0e0u;
        D3D11_TEXTURE2D_DESC t{(UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, 0, 0, 0};
        D3D11_SUBRESOURCE_DATA data{px.data(), (UINT)w * 4, 0};
        Check("picture", g_device->CreateTexture2D(&t, &data, &picture));
    }
    void Draw() {
        ID3D11Texture2D* back = nullptr;
        Check("GetBuffer", swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back));
        g_context->CopyResource(back, picture);
        back->Release();
    }
    void Close() {
        swap->Release();
        picture->Release();
        DestroyWindow(hwnd);
        swap = nullptr;
    }
};

ID3DBlob* Compile(const char* source, const char* target) {
    ID3DBlob *code = nullptr, *errors = nullptr;
    Check(target, D3DCompile(source, strlen(source), nullptr, nullptr, nullptr, "main", target, 0, 0, &code, &errors));
    return code;
}

const char kVertex[] = "float4 main(float2 p : POSITION) : SV_Position { return float4(p, 0, 1); }";
const char kPixel[] = "cbuffer C : register(b0) { float4 c; }; Texture2D t : register(t0); SamplerState s : register(s0);"
                      "RWTexture2D<uint> u : register(u1);"
                      "float4 main(float4 p : SV_Position) : SV_Target { u[uint2(p.xy)] = 1; return t.Sample(s, p.xy) * c; }";

// One object of the game's own per binding.
struct Own {
    ID3D11InputLayout* layout = nullptr;
    ID3D11VertexShader* vertex = nullptr;
    ID3D11GeometryShader* geometry = nullptr;
    ID3D11PixelShader* pixel = nullptr;
    ID3D11Buffer* numbers = nullptr;
    ID3D11ShaderResourceView* view = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11RasterizerState* raster = nullptr;
    ID3D11RenderTargetView* target = nullptr;
    ID3D11UnorderedAccessView* written = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11DepthStencilState* depth = nullptr;
    ID3D11Predicate* predicate = nullptr;

    void Make() {
        ID3DBlob *vs = Compile(kVertex, "vs_5_0"), *ps = Compile(kPixel, "ps_5_0");
        Check("vs", g_device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex));
        // Made from the vertex shader, which Direct3D 11 allows for stream output: Wine's compiler has no geometry shaders.
        D3D11_SO_DECLARATION_ENTRY out{0, "SV_Position", 0, 0, 4, 0};
        Check("gs", g_device->CreateGeometryShaderWithStreamOutput(vs->GetBufferPointer(), vs->GetBufferSize(), &out, 1, nullptr, 0,
                                                                  0, nullptr, &geometry));
        Check("ps", g_device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel));
        D3D11_INPUT_ELEMENT_DESC e{"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
        Check("layout", g_device->CreateInputLayout(&e, 1, vs->GetBufferPointer(), vs->GetBufferSize(), &layout));
        D3D11_BUFFER_DESC b{256, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        Check("numbers", g_device->CreateBuffer(&b, nullptr, &numbers));
        auto texture = [](DXGI_FORMAT format, UINT bind) {
            D3D11_TEXTURE2D_DESC d{16, 16, 1, 1, format, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, 0};
            ID3D11Texture2D* t = nullptr;
            Check("texture", g_device->CreateTexture2D(&d, nullptr, &t));
            return t;
        };
        Check("srv", g_device->CreateShaderResourceView(texture(DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE), nullptr, &view));
        Check("rtv", g_device->CreateRenderTargetView(texture(DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET), nullptr, &target));
        Check("uav", g_device->CreateUnorderedAccessView(texture(DXGI_FORMAT_R32_UINT, D3D11_BIND_UNORDERED_ACCESS), nullptr, &written));
        D3D11_SAMPLER_DESC s{};
        s.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        s.ComparisonFunc = D3D11_COMPARISON_NEVER;
        Check("sampler", g_device->CreateSamplerState(&s, &sampler));
        D3D11_RASTERIZER_DESC r{};
        r.FillMode = D3D11_FILL_WIREFRAME;
        r.CullMode = D3D11_CULL_FRONT;
        r.ScissorEnable = TRUE;
        Check("raster", g_device->CreateRasterizerState(&r, &raster));
        D3D11_BLEND_DESC bl{};
        bl.RenderTarget[0].RenderTargetWriteMask = 7;
        Check("blend", g_device->CreateBlendState(&bl, &blend));
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = TRUE;
        ds.DepthFunc = D3D11_COMPARISON_GREATER;
        Check("depth", g_device->CreateDepthStencilState(&ds, &depth));
        D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
        Check("predicate", g_device->CreatePredicate(&q, &predicate));
        g_context->Begin(predicate);
        g_context->End(predicate);
    }

    void Bind() {
        ID3D11DeviceContext* c = g_context;
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
        c->IASetInputLayout(layout);
        c->VSSetShader(vertex, nullptr, 0);
        c->GSSetShader(geometry, nullptr, 0);
        c->PSSetShader(pixel, nullptr, 0);
        c->PSSetConstantBuffers(0, 1, &numbers);
        c->PSSetShaderResources(0, 1, &view);
        c->PSSetSamplers(0, 1, &sampler);
        c->RSSetState(raster);
        D3D11_VIEWPORT v[2] = {{1, 2, 3, 4, 0, 1}, {5, 6, 7, 8, 0, 1}};
        c->RSSetViewports(2, v);
        D3D11_RECT scissor{1, 2, 3, 4};
        c->RSSetScissorRects(1, &scissor);
        const float factor[4] = {0.1f, 0.2f, 0.3f, 0.4f};
        c->OMSetBlendState(blend, factor, 0x12345678);
        c->OMSetDepthStencilState(depth, 9);
        c->OMSetRenderTargetsAndUnorderedAccessViews(1, &target, nullptr, 1, 1, &written, nullptr);
        c->SetPredication(predicate, TRUE);
    }

    // The names of the bindings that are not as `Bind` left them.
    std::string Lost() {
        ID3D11DeviceContext* c = g_context;
        std::string lost;
        auto same = [&](const char* name, IUnknown* now, IUnknown* before) {
            if (now != before) lost += std::string(" ") + name;
            if (now) now->Release();
        };
        auto check = [&](const char* name, bool ok) {
            if (!ok) lost += std::string(" ") + name;
        };
        D3D11_PRIMITIVE_TOPOLOGY t;
        c->IAGetPrimitiveTopology(&t);
        check("topology", t == D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
        ID3D11InputLayout* il = nullptr;
        c->IAGetInputLayout(&il);
        same("layout", il, layout);
        ID3D11VertexShader* vs = nullptr;
        c->VSGetShader(&vs, nullptr, nullptr);
        same("vertex", vs, vertex);
        ID3D11GeometryShader* gs = nullptr;
        c->GSGetShader(&gs, nullptr, nullptr);
        same("geometry", gs, geometry);
        ID3D11PixelShader* ps = nullptr;
        c->PSGetShader(&ps, nullptr, nullptr);
        same("pixel", ps, pixel);
        ID3D11Buffer* cb = nullptr;
        c->PSGetConstantBuffers(0, 1, &cb);
        same("numbers", cb, numbers);
        ID3D11ShaderResourceView* sv = nullptr;
        c->PSGetShaderResources(0, 1, &sv);
        same("view", sv, view);
        ID3D11SamplerState* ss = nullptr;
        c->PSGetSamplers(0, 1, &ss);
        same("sampler", ss, sampler);
        ID3D11RasterizerState* rs = nullptr;
        c->RSGetState(&rs);
        same("raster", rs, raster);
        UINT n = 4;
        D3D11_VIEWPORT v[4] = {};
        c->RSGetViewports(&n, v);
        check("viewports", n == 2 && v[0].Width == 3 && v[1].TopLeftX == 5);
        n = 1;
        D3D11_RECT scissor{};
        c->RSGetScissorRects(&n, &scissor);
        check("scissor", n == 1 && scissor.right == 3);
        ID3D11BlendState* bs = nullptr;
        float factor[4] = {};
        UINT mask = 0;
        c->OMGetBlendState(&bs, factor, &mask);
        same("blend", bs, blend);
        check("blend-factor", factor[3] == 0.4f && mask == 0x12345678);
        ID3D11DepthStencilState* ds = nullptr;
        UINT ref = 0;
        c->OMGetDepthStencilState(&ds, &ref);
        same("depth", ds, depth);
        check("stencil", ref == 9);
        ID3D11RenderTargetView* rt = nullptr;
        ID3D11UnorderedAccessView* uav = nullptr;
        c->OMGetRenderTargetsAndUnorderedAccessViews(1, &rt, nullptr, 1, 1, &uav);
        same("target", rt, target);
        same("written", uav, written);
        ID3D11Predicate* pr = nullptr;
        BOOL value = FALSE;
        c->GetPredication(&pr, &value);
        same("predicate", pr, predicate);
        check("predicate-value", value == TRUE);
        c->SetPredication(nullptr, FALSE);
        return lost;
    }
};

struct Present {
    IDXGISwapChain* swap;
    HRESULT hr;
};
DWORD WINAPI PresentThread(LPVOID p) {
    auto* present = static_cast<Present*>(p);
    present->hr = present->swap->Present(1, 0);
    return 0;
}
DWORD WINAPI EmptyThread(LPVOID) { return 7; }

}  // namespace

int main(int argc, char** argv) {
    int frames = 240;
    std::string load, out;
    bool flip = false;
    for (int a = 1; a < argc; ++a) {
        std::string k = argv[a];
        auto next = [&]() { return a + 1 < argc ? std::string(argv[++a]) : std::string(); };
        if (k == "--frames") frames = std::atoi(next().c_str());
        else if (k == "--load") load = next();
        else if (k == "--out") out = next();
        else if (k == "--flip") flip = true;
    }
    if (!out.empty()) g_out = std::fopen(out.c_str(), "w");
    if (!g_out) return 1;
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"twogame";
    RegisterClassW(&wc);
    Check("device", D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_device,
                                      nullptr, &g_context));
    Window windows[2];
    windows[0].Make(0, 640, 480, 60, flip);
    windows[1].Make(640, 480, 360, 45, flip);
    Own own;
    own.Make();

    std::string lost;
    int failures = 0, unloaded = 0, threads = 0;
    HMODULE module = nullptr;
    for (int f = 0; f < frames; ++f) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        if (f == 5 && !load.empty()) {
            module = LoadLibraryA(load.c_str());
            std::fprintf(g_out, "load: %s\n", module ? "ok" : "FAILED");
        }
        // Phosphor's hooks can take a second to go in.
        if (module && f < 25) Sleep(100);
        if (module && f == 40) {
            for (int i = 0; i < 3; ++i) FreeLibrary(module);
            unloaded = GetModuleHandleA(load.c_str()) == nullptr;
        }
        if (module && f % 10 == 0) {
            HANDLE t = CreateThread(nullptr, 0, EmptyThread, nullptr, 0, nullptr);
            DWORD code = 0;
            WaitForSingleObject(t, 5000);
            GetExitCodeThread(t, &code);
            CloseHandle(t);
            threads += code == 7;
        }
        if (f == frames * 2 / 3) windows[1].Close();
        for (Window& w : windows) {
            if (!w.swap) continue;
            w.Draw();
            own.Bind();
            Present p{w.swap, E_FAIL};
            if (f >= 60 && f < 90) {   // from a thread that is newer than the DLL
                HANDLE t = CreateThread(nullptr, 0, PresentThread, &p, 0, nullptr);
                while (MsgWaitForMultipleObjects(1, &t, FALSE, 10000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
                    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
                CloseHandle(t);
            } else {
                PresentThread(&p);
            }
            failures += FAILED(p.hr);
            const std::string now = own.Lost();
            if (lost.empty() && !now.empty()) lost = now + " at frame " + std::to_string(f);
        }
    }
    std::fprintf(g_out, "frames %d, present failures %d, threads %d, unloaded %d, state lost:%s\n", frames, failures, threads,
                 unloaded, lost.empty() ? " none" : lost.c_str());
    std::fprintf(g_out, "ended\n");
    std::fclose(g_out);
    return 0;
}
