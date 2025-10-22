#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <random>
#include <string>
#include <chrono>
#include <algorithm>
#include <cmath> // std::fmod を使用するため

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

using Microsoft::WRL::ComPtr;

// HLSL Compute Shader Code
static const char* kCS = R"(
cbuffer Params : register(b0)
{
    float2  invSize;    // 1/width, 1/height
    float   time;       // seconds
    float   scale;      // pattern scale
    float4  seed;       // random seeds
    int     mode;       // pattern mode (0:auto)
    float3  pad;
    uint2   size;       // width,height
    uint2   pad2;
}

RWTexture2D<float4> OutputTex : register(u0);

// Improved hash21 function for more uniform random distribution
float hash21(float2 p) {
    p = frac(p * float2(41.45, 13.98) + float2(0.123, 0.456)); // Add small offsets
    p += dot(p, p + float2(8.125, 17.345)); // Different dot product offsets
    return frac(p.x * p.y * 5.23); // Multiply for better distribution
}

float pat_checker(float2 uv){
    float2 g = floor(uv);
    return fmod(g.x + g.y, 2.0) < 1.0 ? 0.0 : 1.0;
}

float pat_stripe(float2 uv){
    return fmod(floor(uv.x), 2.0) < 1.0 ? 0.0 : 1.0;
}

float pat_dots(float2 uv){
    float2 gv = frac(uv) - 0.5;
    float d = length(gv);
    return d < 0.28 ? 0.0 : 1.0;
}

float pat_waves(float2 uv){
    float v = sin(uv.x)*cos(uv.y);
    return v > 0.0 ? 0.0 : 1.0;
}

float pat_moire(float2 uv){
    float v = sin(uv.x*1.7) + sin(uv.y*1.9) + sin((uv.x+uv.y)*0.9);
    return v > 0.0 ? 0.0 : 1.0;
}

// More complex auto pattern generation
float pat_auto(float2 uv){
    // Use seed and time to generate varying coefficients, frequencies, and offsets
    float s1 = hash21(seed.xy + 1.1 + time * 0.1);
    float s2 = hash21(seed.yz + 2.3 - time * 0.05);
    float s3 = hash21(seed.zw + 4.7 + time * 0.08);
    float s4 = hash21(seed.xw + 5.9 - time * 0.03);
    float s5 = hash21(seed.yx + 0.3 + time * 0.07); // Additional seed for more variation

    float a = 0.5 + 0.5 * s1; // Amplitude/weight for wave 1
    float b = 0.5 + 0.5 * s2; // Amplitude/weight for wave 2
    float c = 0.5 + 0.5 * s3; // Amplitude/weight for wave 3
    float d = 0.5 + 0.5 * s4; // Amplitude/weight for wave 4

    float freqX1 = 1.0 + 3.0 * s1; // X-frequency for wave 1
    float freqY1 = 1.0 + 3.0 * s2; // Y-frequency for wave 1
    float freqXY = 1.0 + 3.0 * s3; // Combined XY-frequency for wave 2
    float freqX_Y = 1.0 + 3.0 * s4; // X-Y frequency for wave 3
    float freqMix = 1.0 + 3.0 * s5; // Mixed frequency for wave 4

    float offset1 = seed.x * 6.283;
    float offset2 = seed.y * 6.283;
    float offset3 = seed.z * 6.283;
    float offset4 = seed.w * 6.283;

    float v = 0.0;
    // Combine multiple sine/cosine waves with dynamic frequencies and amplitudes
    v += a * (sin(uv.x * freqX1 + offset1) * cos(uv.y * freqY1 + offset2));
    v += b * (sin((uv.x + uv.y) * freqXY * 0.7 + offset3));
    v += c * (cos((uv.x - uv.y) * freqX_Y * 0.9 + offset4));
    v += d * (sin(uv.y * freqMix * 0.5 - uv.x * freqMix * 0.5 + seed.x*seed.y * 6.283 + time * 0.2)); // Fourth complex wave

    // Normalize v to roughly -1 to 1 range, considering max possible amplitude sum
    float totalAmplitude = a + b + c + d;
    if (totalAmplitude > 0.001) v /= totalAmplitude; // Avoid division by zero
    
    // Add a subtle turbulent noise based on UV and time
    float noise = hash21(uv * 10.0 + float2(time, time * 0.5));
    v += (noise - 0.5) * 0.5; // Scale and add noise (adjust 0.5 to control noise intensity)

    // Dynamic threshold that changes over time and based on seed for more animation
    float th = sin(time * 1.5 + seed.z * 10.0) * 0.4 * hash21(seed.zw);
    
    // Final result based on threshold
    return v > th ? 0.0 : 1.0;
}

[numthreads(8,8,1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    uint2 pix = DTid.xy;
    if (pix.x >= size.x || pix.y >= size.y) return; // out-of-range guard
    float2 uv = float2(pix)*invSize;
    float s = max(scale, 1.0);
    // Scale uv for pattern generation. This scaled 'p' will extend far beyond 0-1,
    // ensuring the patterns are "infinite" as sin/cos functions are periodic.
    float2 p = float2(uv.x, uv.y) * s * 16.0;
    p += float2(time*0.25, time*0.17); // Global pattern movement over time

    float bw = 1.0;
    if (mode == 1)       bw = pat_checker(p);
    else if (mode == 2) bw = pat_stripe(p);
    else if (mode == 3) bw = pat_dots(p);
    else if (mode == 4) bw = pat_waves(p);
    else if (mode == 5) bw = pat_moire(p);
    else                 bw = pat_auto(p); // Use the enhanced auto pattern

    OutputTex[pix] = float4(bw, bw, bw, 1.0);
}
)";

struct CBParams {
    float invSize[2];
    float time;
    float scale;
    float seed[4];
    int   mode;
    float pad[3];
    unsigned int size[2];
    unsigned int pad2[2];
};

HINSTANCE                   g_hInst = nullptr;
HWND                        g_hWnd = nullptr;
UINT                        g_width = 960, g_height = 640;

ComPtr<IDXGISwapChain>      g_swap;
ComPtr<ID3D11Device>        g_dev;
ComPtr<ID3D11DeviceContext> g_ctx;
ComPtr<ID3D11Texture2D>     g_backbuf;
ComPtr<ID3D11RenderTargetView> g_rtv;

ComPtr<ID3D11ComputeShader> g_cs;
ComPtr<ID3D11Buffer>        g_cb;
ComPtr<ID3D11Texture2D>     g_tex;
ComPtr<ID3D11UnorderedAccessView> g_uav;
ComPtr<ID3D11ShaderResourceView>  g_srv;

ComPtr<ID3D11VertexShader> g_vs;
ComPtr<ID3D11PixelShader>  g_ps;
ComPtr<ID3D11InputLayout>  g_layout;
ComPtr<ID3D11Buffer>        g_vb;
ComPtr<ID3D11SamplerState> g_samp;

ComPtr<IWICImagingFactory> g_wic;

float g_scale = 4.0f;
int   g_mode = 0;
std::mt19937 g_rng{ 12345 }; // Seed for C++ random number generator
float g_seed[4] = { 0.1f,0.2f,0.3f,0.4f }; // Seeds passed to HLSL
auto  g_start = std::chrono::steady_clock::now();

static const char* kVS = R"(
struct VSIn { float2 pos:POSITION; float2 uv:TEXCOORD0; };
struct VSOut{ float4 pos:SV_Position; float2 uv:TEXCOORD0; };
VSOut main(VSIn i){
    VSOut o; o.pos=float4(i.pos,0,1); o.uv=i.uv; return o;
}
)";
static const char* kPS = R"(
Texture2D tex0 : register(t0);
SamplerState smp : register(s0);
float4 main(float4 pos:SV_Position, float2 uv:TEXCOORD0) : SV_Target {
    return tex0.Sample(smp, uv);
}
)";

void HR(HRESULT hr) { if (FAILED(hr)) { PostQuitMessage(1); } }

void CreateWIC() {
    HR(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    HR(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(g_wic.GetAddressOf())));
}

void SetViewport(UINT w, UINT h) {
    D3D11_VIEWPORT vp{};
    vp.TopLeftX = 0; vp.TopLeftY = 0;
    vp.Width = static_cast<float>(w);
    vp.Height = static_cast<float>(h);
    vp.MinDepth = 0; vp.MaxDepth = 1;
    g_ctx->RSSetViewports(1, &vp);
}

void CreateDeviceAndSwap() {
    UINT flags = 0;
#ifdef _DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferDesc.Width = g_width;
    sd.BufferDesc.Height = g_height;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.OutputWindow = g_hWnd;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    HR(D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0,
        D3D11_SDK_VERSION, &sd, g_swap.GetAddressOf(),
        g_dev.GetAddressOf(), nullptr, g_ctx.GetAddressOf()));

    HR(g_swap->GetBuffer(0, IID_PPV_ARGS(g_backbuf.GetAddressOf())));
    HR(g_dev->CreateRenderTargetView(g_backbuf.Get(), nullptr, g_rtv.GetAddressOf()));
    SetViewport(g_width, g_height);
}

void CreateFullscreenQuad() {
    struct V { float pos[2]; float uv[2]; };
    V verts[6] = {
        {{-1,-1},{0,1}}, {{-1,1},{0,0}}, {{1,-1},{1,1}},
        {{1,-1},{1,1}}, {{-1,1},{0,0}}, {{1,1},{1,0}}
    };
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(verts);
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA sd{ verts };
    HR(g_dev->CreateBuffer(&bd, &sd, g_vb.GetAddressOf()));

    ComPtr<ID3DBlob> vsb, psb, err;
    HR(D3DCompile(kVS, strlen(kVS), nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &vsb, &err));
    HR(D3DCompile(kPS, strlen(kPS), nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &psb, &err));
    HR(g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, g_vs.GetAddressOf()));
    HR(g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, g_ps.GetAddressOf()));

    D3D11_INPUT_ELEMENT_DESC il[] = {
        {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,8,D3D11_INPUT_PER_VERTEX_DATA,0}
    };
    HR(g_dev->CreateInputLayout(il, 2, vsb->GetBufferPointer(), vsb->GetBufferSize(), g_layout.GetAddressOf()));

    D3D11_SAMPLER_DESC samp{};
    samp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samp.AddressU = samp.AddressV = samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    HR(g_dev->CreateSamplerState(&samp, g_samp.GetAddressOf()));
}

void CreateComputePipeline() {
    ComPtr<ID3DBlob> csb, err;
    HRESULT hr_compile = D3DCompile(kCS, strlen(kCS), nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, &csb, &err);
    if (FAILED(hr_compile)) {
        if (err) {
            OutputDebugStringA(reinterpret_cast<const char*>(err->GetBufferPointer()));
        }
        HR(hr_compile); // This will call PostQuitMessage and exit
    }
    HR(g_dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, g_cs.GetAddressOf()));

    D3D11_TEXTURE2D_DESC td{};
    td.Width = g_width; td.Height = g_height;
    td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    HR(g_dev->CreateTexture2D(&td, nullptr, g_tex.GetAddressOf()));

    D3D11_UNORDERED_ACCESS_VIEW_DESC uavd{};
    uavd.Format = td.Format;
    uavd.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    HR(g_dev->CreateUnorderedAccessView(g_tex.Get(), &uavd, g_uav.GetAddressOf()));

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
    srvd.Format = td.Format;
    srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvd.Texture2D.MipLevels = 1;
    HR(g_dev->CreateShaderResourceView(g_tex.Get(), &srvd, g_srv.GetAddressOf()));

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = ((UINT)sizeof(CBParams) + 15) & ~15; // Constant buffer size must be multiple of 16
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    HR(g_dev->CreateBuffer(&bd, nullptr, g_cb.GetAddressOf()));
}

void Resize(UINT w, UINT h) {
    if (!g_ctx || w == 0 || h == 0) return;

    g_width = w; g_height = h;

    // Clear render target view and back buffer
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    g_rtv.Reset(); g_backbuf.Reset();

    // Resize swap chain buffers
    HR(g_swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0));
    HR(g_swap->GetBuffer(0, IID_PPV_ARGS(g_backbuf.GetAddressOf())));
    HR(g_dev->CreateRenderTargetView(g_backbuf.Get(), nullptr, g_rtv.GetAddressOf()));

    // Reset and recreate compute shader texture resources
    g_tex.Reset(); g_uav.Reset(); g_srv.Reset();
    D3D11_TEXTURE2D_DESC td{};
    td.Width = g_width; td.Height = g_height;
    td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    HR(g_dev->CreateTexture2D(&td, nullptr, g_tex.GetAddressOf()));

    D3D11_UNORDERED_ACCESS_VIEW_DESC uavd{};
    uavd.Format = td.Format; uavd.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    HR(g_dev->CreateUnorderedAccessView(g_tex.Get(), &uavd, g_uav.GetAddressOf()));

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
    srvd.Format = td.Format; srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; srvd.Texture2D.MipLevels = 1;
    HR(g_dev->CreateShaderResourceView(g_tex.Get(), &srvd, g_srv.GetAddressOf()));

    SetViewport(g_width, g_height);
}

void DispatchCompute(float t) {
    D3D11_MAPPED_SUBRESOURCE m{};
    HR(g_ctx->Map(g_cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
    auto* p = reinterpret_cast<CBParams*>(m.pData);
    p->invSize[0] = 1.0f / float(g_width);
    p->invSize[1] = 1.0f / float(g_height);
    p->time = t;
    p->scale = g_scale;
    for (int i = 0; i < 4; i++) p->seed[i] = g_seed[i];
    p->mode = g_mode;
    p->size[0] = g_width; p->size[1] = g_height;
    g_ctx->Unmap(g_cb.Get(), 0);

    g_ctx->CSSetShader(g_cs.Get(), nullptr, 0);
    ID3D11Buffer* cbs[] = { g_cb.Get() };
    g_ctx->CSSetConstantBuffers(0, 1, cbs);
    ID3D11UnorderedAccessView* uavs[] = { g_uav.Get() };
    UINT initialCounts[] = { 0 };
    g_ctx->CSSetUnorderedAccessViews(0, 1, uavs, initialCounts);

    UINT gx = (g_width + 7) / 8;
    UINT gy = (g_height + 7) / 8;
    g_ctx->Dispatch(gx, gy, 1);

    // Unbind UAV to avoid conflicts with subsequent rendering stages
    ID3D11UnorderedAccessView* nullUAV[] = { nullptr };
    g_ctx->CSSetUnorderedAccessViews(0, 1, nullUAV, initialCounts);
}

void DrawFullscreen() {
    float clear[4]{ 0,0,0,1 };
    g_ctx->OMSetRenderTargets(1, g_rtv.GetAddressOf(), nullptr);
    g_ctx->ClearRenderTargetView(g_rtv.Get(), clear);

    UINT stride = 16, offset = 0;
    ID3D11Buffer* vb = g_vb.Get();
    g_ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->IASetInputLayout(g_layout.Get());
    g_ctx->VSSetShader(g_vs.Get(), nullptr, 0);

    ID3D11ShaderResourceView* srvs[] = { g_srv.Get() };
    g_ctx->PSSetShaderResources(0, 1, srvs);
    ID3D11SamplerState* samps[] = { g_samp.Get() };
    g_ctx->PSSetSamplers(0, 1, samps);
    g_ctx->PSSetShader(g_ps.Get(), nullptr, 0);
    g_ctx->Draw(6, 0);

    // Unbind SRV to avoid conflicts
    ID3D11ShaderResourceView* nullSRV[] = { nullptr };
    g_ctx->PSSetShaderResources(0, 1, nullSRV);
    g_swap->Present(1, 0);
}

void RandomizeSeed() {
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    for (int i = 0; i < 4; ++i) g_seed[i] = u(g_rng);
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_SIZE:
        if (g_ctx) Resize(LOWORD(lParam), HIWORD(lParam));
        return 0;

    case WM_KEYDOWN:
        switch (wParam) {
        case '1': g_mode = 1; break; // checker
        case '2': g_mode = 2; break; // stripe
        case '3': g_mode = 3; break; // dots
        case '4': g_mode = 4; break; // waves
        case '5': g_mode = 5; break; // moire
        case '0': g_mode = 0; break; // auto
        case VK_OEM_PLUS: case VK_ADD:       g_scale = std::min(64.0f, g_scale + 0.5f); break;
        case VK_OEM_MINUS: case VK_SUBTRACT:g_scale = std::max(1.0f, g_scale - 0.5f); break;
        case VK_SPACE: RandomizeSeed(); break;
        case 'S':
        {
            // ---- PNG保存（インライン実装）----
            // ステージングへコピー
            D3D11_TEXTURE2D_DESC td{};
            g_tex->GetDesc(&td);
            ComPtr<ID3D11Texture2D> stage;
            td.Usage = D3D11_USAGE_STAGING;
            td.BindFlags = 0;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            td.MiscFlags = 0;
            HR(g_dev->CreateTexture2D(&td, nullptr, stage.GetAddressOf()));
            g_ctx->CopyResource(stage.Get(), g_tex.Get());

            // マップ
            D3D11_MAPPED_SUBRESOURCE map{};
            HR(g_ctx->Map(stage.Get(), 0, D3D11_MAP_READ, 0, &map));

            // WIC で PNG 出力
            ComPtr<IWICStream> stream;
            HR(g_wic->CreateStream(stream.GetAddressOf()));
            HR(stream->InitializeFromFilename(L"compute_pattern.png", GENERIC_WRITE));

            ComPtr<IWICBitmapEncoder> enc;
            HR(g_wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.GetAddressOf()));
            HR(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache));

            ComPtr<IWICBitmapFrameEncode> frame;
            ComPtr<IPropertyBag2> props;
            HR(enc->CreateNewFrame(frame.GetAddressOf(), props.GetAddressOf()));
            HR(frame->Initialize(props.Get()));
            HR(frame->SetSize(g_width, g_height));
            WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppRGBA;
            HR(frame->SetPixelFormat(&fmt));
            HR(frame->WritePixels(g_height, map.RowPitch, map.RowPitch * g_height, (BYTE*)map.pData));
            HR(frame->Commit());
            HR(enc->Commit());

            g_ctx->Unmap(stage.Get(), 0);
            MessageBoxW(hWnd, L"compute_pattern.png を保存しました。", L"保存完了", MB_OK);
        } break;
        }
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int)
{
    g_hInst = hInst;

    // ウィンドウクラス登録
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"DCMonoWnd";
    RegisterClassW(&wc);

    // ウィンドウ作成
    g_hWnd = CreateWindowExW(
        0, wc.lpszClassName,
        L"DirectCompute Monochrome Generator  (0:auto 1..5:mode  +/-:scale  Space:seed  S:save PNG)",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1024, 720,
        nullptr, nullptr, hInst, nullptr);

    // 初期化（WM_SIZEより前にD3D初期化を終える）
    CreateWIC();
    CreateDeviceAndSwap();
    CreateFullscreenQuad();
    CreateComputePipeline();
    RandomizeSeed(); // Initial random seed

    ShowWindow(g_hWnd, SW_SHOWDEFAULT);

    // メインループ
    MSG msg{};
    auto g_start_local = std::chrono::steady_clock::now();
    float last_seed_change_time = 0.0f; // Track when the seed was last changed for auto mode

    while (true) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto exitloop;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        // 経過時間
        auto now = std::chrono::steady_clock::now();
        float t = std::chrono::duration<float>(now - g_start_local).count();

        // 自動モードなら、5秒ごとに完全に新しいシードを生成
        if (g_mode == 0) {
            if (t - last_seed_change_time > 5.0f) { // Change pattern every 5 seconds
                RandomizeSeed();
                last_seed_change_time = t;
            }
            // The previous small seed drift is removed to favor complete random changes
            // and provide a greater variety of "infinite" patterns.
        }

        // 生成 → 描画
        DispatchCompute(t);
        DrawFullscreen();
    }

exitloop:
    // 解放
    g_srv.Reset(); g_uav.Reset(); g_tex.Reset();
    g_cb.Reset(); g_cs.Reset();
    g_vb.Reset(); g_layout.Reset(); g_ps.Reset(); g_vs.Reset(); g_samp.Reset();
    g_rtv.Reset(); g_backbuf.Reset(); g_swap.Reset();
    g_ctx.Reset(); g_dev.Reset();
    g_wic.Reset();
    CoUninitialize();
    return (int)msg.wParam;
}