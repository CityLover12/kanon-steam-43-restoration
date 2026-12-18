#define INITGUID
#include "border_renderer.h"
#include "bg_signatures.h"
#include <wincodec.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

static const CLSID kCLSID_WICImagingFactory = {
    0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}
};
static const IID kIID_IWICImagingFactory = {
    0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}
};
static const GUID kGUID_WICPixelFormat32bppRGBA = {
    0xf5c7ad2d, 0x6a8d, 0x43dd, {0xa7, 0xa8, 0xa2, 0x99, 0x35, 0x26, 0x1a, 0xe9}
};

using PFN_D3DCompile = HRESULT(WINAPI*)(
    LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
    LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

// ============================================================================
// Complete D3D11 State Guard (operates directly on REAL unhooked ID3D11DeviceContext*)
// ============================================================================
struct D3D11StateGuard {
    ID3D11DeviceContext* ctx;

    ID3D11InputLayout* inputLayout = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11Buffer* vb0 = nullptr;
    UINT vbStride = 0, vbOffset = 0;
    ID3D11Buffer* ib = nullptr;
    DXGI_FORMAT ibFmt = DXGI_FORMAT_UNKNOWN;
    UINT ibOff = 0;

    ID3D11VertexShader* vs = nullptr;
    ID3D11Buffer* vsCb0 = nullptr;

    ID3D11PixelShader* ps = nullptr;
    ID3D11Buffer* psCb0 = nullptr;
    ID3D11ShaderResourceView* psSrvs[2] = {};
    ID3D11SamplerState* psSamp0 = nullptr;

    ID3D11RasterizerState* rs = nullptr;
    D3D11_VIEWPORT vps[4] = {};
    UINT numVp = 4;
    D3D11_RECT scissors[4] = {};
    UINT numSc = 4;

    ID3D11BlendState* blend = nullptr;
    FLOAT blendFactor[4] = {};
    UINT sampleMask = 0xFFFFFFFF;
    ID3D11DepthStencilState* ds = nullptr;
    UINT stencilRef = 0;
    ID3D11RenderTargetView* rtvs[2] = {};
    ID3D11DepthStencilView* dsv = nullptr;

    explicit D3D11StateGuard(ID3D11DeviceContext* c) : ctx(c) {
        ctx->IAGetInputLayout(&inputLayout);
        ctx->IAGetPrimitiveTopology(&topology);
        ctx->IAGetVertexBuffers(0, 1, &vb0, &vbStride, &vbOffset);
        ctx->IAGetIndexBuffer(&ib, &ibFmt, &ibOff);

        ctx->VSGetShader(&vs, nullptr, nullptr);
        ctx->VSGetConstantBuffers(0, 1, &vsCb0);

        ctx->PSGetShader(&ps, nullptr, nullptr);
        ctx->PSGetConstantBuffers(0, 1, &psCb0);
        ctx->PSGetShaderResources(0, 2, psSrvs);
        ctx->PSGetSamplers(0, 1, &psSamp0);

        ctx->RSGetState(&rs);
        ctx->RSGetViewports(&numVp, vps);
        ctx->RSGetScissorRects(&numSc, scissors);

        ctx->OMGetBlendState(&blend, blendFactor, &sampleMask);
        ctx->OMGetDepthStencilState(&ds, &stencilRef);
        ctx->OMGetRenderTargets(2, rtvs, &dsv);
    }

    ~D3D11StateGuard() {
        ctx->OMSetRenderTargets(2, rtvs, dsv);
        ctx->OMSetBlendState(blend, blendFactor, sampleMask);
        ctx->OMSetDepthStencilState(ds, stencilRef);

        ctx->RSSetState(rs);
        ctx->RSSetViewports(numVp, vps);
        ctx->RSSetScissorRects(numSc, scissors);

        ctx->PSSetShader(ps, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &psCb0);
        ctx->PSSetShaderResources(0, 2, psSrvs);
        ctx->PSSetSamplers(0, 1, &psSamp0);

        ctx->VSSetShader(vs, nullptr, 0);
        ctx->VSSetConstantBuffers(0, 1, &vsCb0);

        ctx->IASetInputLayout(inputLayout);
        ctx->IASetPrimitiveTopology(topology);
        ctx->IASetVertexBuffers(0, 1, &vb0, &vbStride, &vbOffset);
        ctx->IASetIndexBuffer(ib, ibFmt, ibOff);

        if (inputLayout) inputLayout->Release();
        if (vb0) vb0->Release();
        if (ib) ib->Release();
        if (vs) vs->Release();
        if (vsCb0) vsCb0->Release();
        if (ps) ps->Release();
        if (psCb0) psCb0->Release();
        if (psSrvs[0]) psSrvs[0]->Release();
        if (psSrvs[1]) psSrvs[1]->Release();
        if (psSamp0) psSamp0->Release();
        if (rs) rs->Release();
        if (blend) blend->Release();
        if (ds) ds->Release();
        if (rtvs[0]) rtvs[0]->Release();
        if (rtvs[1]) rtvs[1]->Release();
        if (dsv) dsv->Release();
    }
};

static const char* kShaderSource = R"HLSL(
cbuffer cbBorder : register(b0) {
    float4 p0; // x=alpha, y=isStripTex(0/1), z=darken, w=saturation
    float4 p1; // x=vignette, y=dividerLine(0/1), z=texelW, w=texelH
    float4 p2; // x=isFullscreen(0/1), y=vpW, z=vpH, w=unused
};

struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut VS_Main(uint vid : SV_VertexID) {
    VSOut o;
    if (p2.x > 0.5) {
        float2 uv = float2((vid << 1) & 2, vid & 2);
        o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
        o.uv = uv;
        return o;
    }
    uint side = vid / 6;
    uint corner = vid % 6;
    static const float2 kCorners[6] = {
        float2(0, 0), float2(1, 0), float2(0, 1),
        float2(0, 1), float2(1, 0), float2(1, 1)
    };
    float2 c = kCorners[corner];
    float u0 = (side == 0) ? 0.0 : 0.875;
    float u1 = (side == 0) ? 0.125 : 1.0;
    float u = lerp(u0, u1, c.x);
    float v = c.y;
    o.pos = float4(u * 2.0 - 1.0, 1.0 - v * 2.0, 0.0, 1.0);
    o.uv = float2(u, v);
    return o;
}

Texture2D tex0 : register(t0);
SamplerState samp0 : register(s0);

// 4x4 stratified box-average 16x12 thumbnail downsample for 100%-exact AutoTheme scene matching
float4 PS_Thumb(VSOut i) : SV_Target {
    float2 cell = float2(1.0 / 16.0, 1.0 / 12.0);
    float2 baseUv = i.uv - cell * 0.5;
    float3 acc = float3(0.0, 0.0, 0.0);
    [unroll]
    for (int sy = 0; sy < 4; ++sy) {
        [unroll]
        for (int sx = 0; sx < 4; ++sx) {
            float2 u = baseUv + cell * float2((sx + 0.5) * 0.25, (sy + 0.5) * 0.25);
            acc += tex0.Sample(samp0, saturate(u)).rgb;
        }
    }
    return float4(acc * (1.0 / 16.0), 1.0);
}

// Custom Frame Image or Transparent 2000s Bezel Overlay (auto-handles 16:9 full frames AND vertical side strips)
float4 PS_Frame(VSOut i) : SV_Target {
    float2 uv = i.uv;
    if (p0.y > 0.5) {
        if (uv.x < 0.5) uv.x = saturate(uv.x / 0.125);
        else            uv.x = saturate((1.0 - uv.x) / 0.125);
    }
    float4 col = tex0.Sample(samp0, uv);
    col.a *= p0.x;
    return col;
}

// Blur Pass 1: Smooth mirrored extension from the active BG/CG's left/right margins + wide horizontal Gaussian blur
float4 PS_BlurH(VSOut i) : SV_Target {
    float2 uv = i.uv;
    float srcU;
    if (uv.x < 0.5) {
        float distFromCg = max(0.0, 0.125 - uv.x) / 0.125;
        srcU = clamp(0.015 + distFromCg * 0.24, 0.01, 0.45);
    } else {
        float distFromCg = max(0.0, uv.x - 0.875) / 0.125;
        srcU = clamp(0.985 - distFromCg * 0.24, 0.55, 0.99);
    }
    float srcV = lerp(0.025, 0.975, uv.y);

    static const float weights[7] = { 0.19648255, 0.175713, 0.121703, 0.065984, 0.028002, 0.0093, 0.0024 };
    float stepX = 0.018;
    float3 acc = tex0.Sample(samp0, float2(srcU, srcV)).rgb * weights[0];
    [unroll]
    for (int k = 1; k < 7; ++k) {
        float off = stepX * k;
        acc += tex0.Sample(samp0, float2(clamp(srcU + off, 0.005, 0.995), srcV)).rgb * weights[k];
        acc += tex0.Sample(samp0, float2(clamp(srcU - off, 0.005, 0.995), srcV)).rgb * weights[k];
    }
    return float4(acc, 1.0);
}

// Blur Pass 2: Vertical Gaussian blur + calm desaturation + atmospheric darken + 2000s anime pastel vignette
float4 PS_BlurV(VSOut i) : SV_Target {
    float2 uv = i.uv;
    static const float weights[7] = { 0.19648255, 0.175713, 0.121703, 0.065984, 0.028002, 0.0093, 0.0024 };
    float stepY = p1.w * 4.8;
    float3 acc = tex0.Sample(samp0, uv).rgb * weights[0];
    [unroll]
    for (int k = 1; k < 7; ++k) {
        float off = stepY * k;
        acc += tex0.Sample(samp0, float2(uv.x, saturate(uv.y + off))).rgb * weights[k];
        acc += tex0.Sample(samp0, float2(uv.x, saturate(uv.y - off))).rgb * weights[k];
    }

    float lum = dot(acc, float3(0.299, 0.587, 0.114));
    acc = lerp(float3(lum, lum, lum), acc, p0.w);
    acc *= (1.0 - p0.z);

    float stripX = (uv.x < 0.5) ? (uv.x / 0.125) : ((1.0 - uv.x) / 0.125); // 0=outer, 1=4:3 edge
    float outerVig = lerp(1.0 - p1.x * 0.68, 1.0, smoothstep(0.0, 0.60, stripX));
    float innerShadow = lerp(1.0, 1.0 - p1.x * 0.42, smoothstep(0.82, 1.0, stripX));
    float topBotVig = lerp(1.0 - p1.x * 0.50, 1.0, smoothstep(0.0, 0.20, uv.y) * smoothstep(0.0, 0.20, 1.0 - uv.y));
    acc *= outerVig * innerShadow * topBotVig;

    float n = frac(sin(dot(uv * float2(512.0, 288.0), float2(12.9898, 78.233))) * 43758.5453);
    acc += (n - 0.5) * 0.012;
    return float4(saturate(acc), 1.0);
}

// Blit cached ambient blur (+ upgraded sculpted 11px double metallic bezel + drop shadow in AmbientBlur mode!)
float4 PS_BlitBlur(VSOut i) : SV_Target {
    float4 col = tex0.Sample(samp0, i.uv);
    if (p1.y > 0.5) {
        float scaleFactor = max(0.5, p2.y / 1280.0);
        float pxFromCg = ((i.uv.x < 0.5) ? (0.125 - i.uv.x) : (i.uv.x - 0.875)) * p2.y / scaleFactor;
        float vGrad = 0.86 + 0.14 * sin(i.uv.y * 3.14159);
        if (pxFromCg >= 0.0 && pxFromCg < 1.5) {
            col.rgb = float3(0.04, 0.06, 0.11); // Crisp dark border directly hugging 4:3 edge
        } else if (pxFromCg >= 1.5 && pxFromCg < 3.4) {
            col.rgb = float3(0.84, 0.91, 0.98) * vGrad; // Frosted silver bevel highlight
        } else if (pxFromCg >= 3.4 && pxFromCg < 5.2) {
            col.rgb = float3(0.54, 0.67, 0.82) * vGrad; // Matte frost-blue rail body
        } else if (pxFromCg >= 5.2 && pxFromCg < 6.4) {
            col.rgb = float3(0.22, 0.31, 0.45); // Center engraved pinstripe groove
        } else if (pxFromCg >= 6.4 && pxFromCg < 8.6) {
            col.rgb = float3(0.76, 0.86, 0.95) * vGrad; // Secondary metallic highlight
        } else if (pxFromCg >= 8.6 && pxFromCg < 10.2) {
            col.rgb = float3(0.16, 0.23, 0.35); // Outer dark bevel lip
        } else if (pxFromCg >= 10.2 && pxFromCg < 20.0) {
            float sh = smoothstep(10.2, 20.0, pxFromCg);
            col.rgb *= lerp(0.46, 1.0, sh); // Soft cast shadow onto blurred side panel
        }
    }
    col.a = p0.x;
    return col;
}

float4 PS_Solid(VSOut i) : SV_Target {
    return float4(0.0, 0.0, 0.0, p0.x);
}
)HLSL";

static PFN_D3DCompile LoadD3DCompile() {
    static PFN_D3DCompile fn = nullptr;
    if (fn) return fn;
    const wchar_t* dlls[] = { L"d3dcompiler_47.dll", L"d3dcompiler_46.dll", L"d3dcompiler_43.dll" };
    for (auto* name : dlls) {
        HMODULE m = LoadLibraryW(name);
        if (m) {
            fn = reinterpret_cast<PFN_D3DCompile>(GetProcAddress(m, "D3DCompile"));
            if (fn) return fn;
        }
    }
    return nullptr;
}

bool BorderRenderer::Init(ID3D11Device* device, ID3D11DeviceContext* realImmCtx) {
    if (m_ready) return true;
    m_dev = device;
    m_immCtx = realImmCtx;
    if (!m_dev || !m_immCtx) return false;
    if (!CreateShaders()) return false;
    if (!CreateStatesAndBuffers()) return false;
    if (!CreateBlurTargets()) return false;
    if (!CreateClassifyTargets()) return false;
    m_ready = true;
    m_needReloadAll.store(true);
    ServicePendingLoadsOnImmThread();
    return true;
}

void BorderRenderer::Shutdown() {
    AcquireSRWLockExclusive(&m_lock);
    m_ready = false;
    m_frameTex.Release();
    m_overlayTex.Release();
    for (auto& t : m_themeTex) t.Release();
    for (auto& b : m_autoBezelTex) b.Release();
    m_blurSlots[0].Release();
    m_blurSlots[1].Release();
    if (m_pendingClassifySrv) { m_pendingClassifySrv->Release(); m_pendingClassifySrv = nullptr; }
    m_pendingClassifyGen = 0;
    m_themeCache.clear();
    auto rel = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
    rel(m_thumbStaging); rel(m_thumbRtv); rel(m_thumbTex);
    rel(m_rsNoCull); rel(m_dsDisable); rel(m_blendOpaque); rel(m_blendAlpha);
    rel(m_sampler); rel(m_cbParams);
    rel(m_psThumb); rel(m_psSolid); rel(m_psBlit); rel(m_psBlurV); rel(m_psBlurH); rel(m_psFrame); rel(m_vs);
    ReleaseSRWLockExclusive(&m_lock);
}

bool BorderRenderer::CreateShaders() {
    auto compileFn = LoadD3DCompile();
    if (!compileFn) return false;

    auto compile = [&](const char* entry, const char* target, ID3DBlob** outBlob) -> bool {
        ID3DBlob* err = nullptr;
        HRESULT hr = compileFn(kShaderSource, strlen(kShaderSource), "border.hlsl",
                               nullptr, nullptr, entry, target, 0, 0, outBlob, &err);
        if (err) err->Release();
        return SUCCEEDED(hr) && *outBlob != nullptr;
    };

    ID3DBlob* blob = nullptr;
    if (!compile("VS_Main", "vs_4_0", &blob)) return false;
    HRESULT hr = m_dev->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &m_vs);
    blob->Release();
    if (FAILED(hr)) return false;

    auto makePS = [&](const char* entry, ID3D11PixelShader** outPs) -> bool {
        ID3DBlob* b = nullptr;
        if (!compile(entry, "ps_4_0", &b)) return false;
        HRESULT r = m_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, outPs);
        b->Release();
        return SUCCEEDED(r);
    };

    return makePS("PS_Frame", &m_psFrame)
        && makePS("PS_BlurH", &m_psBlurH)
        && makePS("PS_BlurV", &m_psBlurV)
        && makePS("PS_BlitBlur", &m_psBlit)
        && makePS("PS_Solid", &m_psSolid)
        && makePS("PS_Thumb", &m_psThumb);
}

bool BorderRenderer::CreateStatesAndBuffers() {
    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = 48;
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_dev->CreateBuffer(&cbd, nullptr, &m_cbParams))) return false;

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxAnisotropy = 8;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(m_dev->CreateSamplerState(&sd, &m_sampler))) return false;

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(m_dev->CreateBlendState(&bd, &m_blendAlpha))) return false;

    D3D11_BLEND_DESC bdo{};
    bdo.RenderTarget[0].BlendEnable = FALSE;
    bdo.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(m_dev->CreateBlendState(&bdo, &m_blendOpaque))) return false;

    D3D11_DEPTH_STENCIL_DESC dsd{};
    dsd.DepthEnable = FALSE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    if (FAILED(m_dev->CreateDepthStencilState(&dsd, &m_dsDisable))) return false;

    D3D11_RASTERIZER_DESC rsd{};
    rsd.FillMode = D3D11_FILL_SOLID;
    rsd.CullMode = D3D11_CULL_NONE;
    rsd.DepthClipEnable = FALSE;
    rsd.ScissorEnable = FALSE;
    if (FAILED(m_dev->CreateRasterizerState(&rsd, &m_rsNoCull))) return false;

    return true;
}

bool BorderRenderer::CreateBlurTargets() {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = BLUR_W;
    td.Height = BLUR_H;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    for (auto& slot : m_blurSlots) {
        if (FAILED(m_dev->CreateTexture2D(&td, nullptr, &slot.tempTex))) return false;
        if (FAILED(m_dev->CreateRenderTargetView(slot.tempTex, nullptr, &slot.tempRtv))) return false;
        if (FAILED(m_dev->CreateShaderResourceView(slot.tempTex, nullptr, &slot.tempSrv))) return false;

        if (FAILED(m_dev->CreateTexture2D(&td, nullptr, &slot.finalTex))) return false;
        if (FAILED(m_dev->CreateRenderTargetView(slot.finalTex, nullptr, &slot.finalRtv))) return false;
        if (FAILED(m_dev->CreateShaderResourceView(slot.finalTex, nullptr, &slot.finalSrv))) return false;
    }
    return true;
}

bool BorderRenderer::CreateClassifyTargets() {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = THUMB_W;
    td.Height = THUMB_H;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(m_dev->CreateTexture2D(&td, nullptr, &m_thumbTex))) return false;
    if (FAILED(m_dev->CreateRenderTargetView(m_thumbTex, nullptr, &m_thumbRtv))) return false;

    D3D11_TEXTURE2D_DESC sd = td;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(m_dev->CreateTexture2D(&sd, nullptr, &m_thumbStaging))) return false;
    return true;
}

bool BorderRenderer::LoadTextureWIC(const std::wstring& filePath, LoadedTexture& outTex) {
    outTex.Release();
    if (!m_dev || !m_immCtx || filePath.empty()) return false;
    if (GetFileAttributesW(filePath.c_str()) == INVALID_FILE_ATTRIBUTES) return false;

    HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool didInit = SUCCEEDED(comHr);

    IWICImagingFactory* factory = nullptr;
    HRESULT hr = CoCreateInstance(kCLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  kIID_IWICImagingFactory, reinterpret_cast<void**>(&factory));
    if (FAILED(hr) || !factory) {
        if (didInit) CoUninitialize();
        return false;
    }

    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    bool ok = false;

    if (SUCCEEDED(factory->CreateDecoderFromFilename(filePath.c_str(), nullptr, GENERIC_READ,
                                                     WICDecodeMetadataCacheOnLoad, &decoder)) && decoder) {
        if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
            UINT w = 0, h = 0;
            if (SUCCEEDED(frame->GetSize(&w, &h)) && w > 0 && h > 0 && w <= 8192 && h <= 8192) {
                if (SUCCEEDED(factory->CreateFormatConverter(&conv)) && conv) {
                    if (SUCCEEDED(conv->Initialize(frame, kGUID_WICPixelFormat32bppRGBA,
                                                   WICBitmapDitherTypeNone, nullptr, 0.0,
                                                   WICBitmapPaletteTypeCustom))) {
                        std::vector<uint8_t> pixels((size_t)w * h * 4);
                        if (SUCCEEDED(conv->CopyPixels(nullptr, w * 4, (UINT)pixels.size(), pixels.data()))) {
                            D3D11_TEXTURE2D_DESC td{};
                            td.Width = w;
                            td.Height = h;
                            td.MipLevels = 0;
                            td.ArraySize = 1;
                            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                            td.SampleDesc.Count = 1;
                            td.Usage = D3D11_USAGE_DEFAULT;
                            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                            td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

                            if (SUCCEEDED(m_dev->CreateTexture2D(&td, nullptr, &outTex.tex)) && outTex.tex) {
                                D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
                                srvd.Format = td.Format;
                                srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                                srvd.Texture2D.MipLevels = (UINT)-1;
                                srvd.Texture2D.MostDetailedMip = 0;
                                if (SUCCEEDED(m_dev->CreateShaderResourceView(outTex.tex, &srvd, &outTex.srv)) && outTex.srv) {
                                    m_immCtx->UpdateSubresource(outTex.tex, 0, nullptr, pixels.data(), w * 4, 0);
                                    m_immCtx->GenerateMips(outTex.srv);
                                    outTex.width = w;
                                    outTex.height = h;
                                    outTex.path = filePath;
                                    ok = true;
                                } else {
                                    outTex.Release();
                                }
                            }
                        }
                    }
                    conv->Release();
                }
            }
            frame->Release();
        }
        decoder->Release();
    }

    factory->Release();
    if (didInit) CoUninitialize();
    return ok;
}

void BorderRenderer::RequestReloadImages() {
    m_needReloadAll.store(true);
    m_needInvalidateBlur.store(true);
}

void BorderRenderer::RequestFrameSwitch() {
    m_needSwitchFrame.store(true);
}

void BorderRenderer::RequestOverlaySwitch() {
    m_needSwitchOverlay.store(true);
}

void BorderRenderer::InvalidateBlurCache() {
    m_needInvalidateBlur.store(true);
}

SceneTheme BorderRenderer::ClassifyTextureOnImmLocked(ID3D11ShaderResourceView* srv) {
    if (!srv || !m_immCtx || !m_thumbRtv || !m_thumbStaging) return m_activeTheme;

    D3D11StateGuard guard(m_immCtx);
    D3D11_VIEWPORT vp{0.f, 0.f, (float)THUMB_W, (float)THUMB_H, 0.f, 1.f};
    FLOAT bf[4] = {0, 0, 0, 0};

    m_immCtx->IASetInputLayout(nullptr);
    m_immCtx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_immCtx->VSSetShader(m_vs, nullptr, 0);
    m_immCtx->VSSetConstantBuffers(0, 1, &m_cbParams);
    m_immCtx->PSSetShader(m_psThumb, nullptr, 0);
    m_immCtx->PSSetSamplers(0, 1, &m_sampler);
    m_immCtx->OMSetBlendState(m_blendOpaque, bf, 0xFFFFFFFF);
    m_immCtx->OMSetDepthStencilState(m_dsDisable, 0);
    m_immCtx->RSSetState(m_rsNoCull);
    m_immCtx->RSSetViewports(1, &vp);

    float params[12] = { 1, 0, 0, 0,  0, 0, 0, 0,  1.0f, (float)THUMB_W, (float)THUMB_H, 0 };
    UploadCB(m_immCtx, params);

    ID3D11ShaderResourceView* nullSrv = nullptr;
    m_immCtx->OMSetRenderTargets(1, &m_thumbRtv, nullptr);
    m_immCtx->PSSetShaderResources(0, 1, &srv);
    m_immCtx->Draw(3, 0);
    m_immCtx->PSSetShaderResources(0, 1, &nullSrv);
    m_immCtx->OMSetRenderTargets(2, guard.rtvs, guard.dsv);

    m_immCtx->CopyResource(m_thumbStaging, m_thumbTex);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_immCtx->Map(m_thumbStaging, 0, D3D11_MAP_READ, 0, &mapped)) || !mapped.pData) {
        return m_activeTheme;
    }

    double sumL = 0, sumSat = 0, sumWarm = 0, sumRG = 0, sumGreen = 0;
    double topL = 0, topBmR = 0, topSat = 0;
    int whiteCount = 0;
    const int total = (int)(THUMB_W * THUMB_H);
    const int topRows = 4;
    const int topTotal = (int)(THUMB_W * topRows);

    // Build 8x6 RGB fingerprint (144 bytes) by averaging each 2x2 block of 16x12 box-sampled pixels
    int sigAccum[48 * 3] = {};

    const uint8_t* base = static_cast<const uint8_t*>(mapped.pData);
    for (UINT y = 0; y < THUMB_H; ++y) {
        const uint8_t* row = base + y * mapped.RowPitch;
        UINT by = y / 2;
        for (UINT x = 0; x < THUMB_W; ++x) {
            UINT bx = x / 2;
            uint8_t r8 = row[x * 4 + 0];
            uint8_t g8 = row[x * 4 + 1];
            uint8_t b8 = row[x * 4 + 2];
            int cellIdx = (int)(by * 8 + bx) * 3;
            sigAccum[cellIdx + 0] += r8;
            sigAccum[cellIdx + 1] += g8;
            sigAccum[cellIdx + 2] += b8;

            float r = r8 / 255.0f;
            float g = g8 / 255.0f;
            float b = b8 / 255.0f;
            float lum = 0.299f * r + 0.587f * g + 0.114f * b;
            float mx = std::max(r, std::max(g, b));
            float mn = std::min(r, std::min(g, b));
            float sat = mx - mn;
            sumL += lum;
            sumSat += sat;
            sumWarm += (r - b);
            sumRG += (r - g);
            sumGreen += (g - 0.5f * (r + b));
            if (lum > 0.90f) ++whiteCount;
            if ((int)y < topRows) {
                topL += lum;
                topBmR += (b - r);
                topSat += sat;
            }
        }
    }
    m_immCtx->Unmap(m_thumbStaging, 0);

    float whiteRatio = (float)whiteCount / (float)total;
    if (whiteRatio > 0.72f) return SceneTheme::SnowDay;

    // 1. Exact 130-BG fingerprint matching (100% accurate for every Kanon daily background!)
    uint8_t sig8x6[144];
    for (int i = 0; i < 144; ++i) {
        sig8x6[i] = (uint8_t)((sigAccum[i] + 2) / 4);
    }
    int bestIdx = -1;
    int bestDist = 0x7FFFFFFF;
    for (int i = 0; i < kBgSignatureCount; ++i) {
        int d = 0;
        const uint8_t* ref = kBgSignatures[i].rgb;
        for (int k = 0; k < 144; ++k) {
            int diff = (int)sig8x6[k] - (int)ref[k];
            d += (diff < 0) ? -diff : diff;
        }
        if (d < bestDist) {
            bestDist = d;
            bestIdx = i;
        }
    }
    // Cross-theme closest pair in all 130 BGs is 15.53/255 (~2236); exact matches are < 3/255 (< 430)
    if (bestIdx >= 0 && bestDist < 11 * 144) {
        return static_cast<SceneTheme>(kBgSignatures[bestIdx].theme);
    }

    // 2. Tuned fallback color/luminance classifier for 97 EVENTCG.PAK story CGs
    float avgL = (float)(sumL / total);
    float avgSat = (float)(sumSat / total);
    float warmth = (float)(sumWarm / total);
    float rg = (float)(sumRG / total);
    float greenish = (float)(sumGreen / total);
    float avgTopL = (float)(topL / topTotal);
    float avgTopBmR = (float)(topBmR / topTotal);
    float avgTopRmB = -avgTopBmR;
    float avgTopSat = (float)(topSat / topTotal);

    if (avgL < 0.34f) {
        if (-warmth > 0.08f && (avgTopSat > 0.14f || avgSat > 0.20f)) return SceneTheme::NightSnow;
        return SceneTheme::NightIndoor;
    }
    if ((warmth > 0.22f && rg > 0.06f) || (avgTopRmB > 0.20f && rg > 0.07f)) return SceneTheme::SunsetDusk;
    if (greenish > 0.015f && avgTopBmR < 0.14f) return SceneTheme::IndoorSchool;
    if (avgTopBmR > 0.11f && avgTopL > 0.45f) return SceneTheme::SnowDay;
    if (warmth > 0.06f && avgTopBmR < 0.06f) return SceneTheme::IndoorWarm;
    return SceneTheme::SnowCloudy;
}

void BorderRenderer::ServicePendingLoadsOnImmThread() {
    if (!m_ready) return;
    bool reloadAll = m_needReloadAll.exchange(false);
    bool switchFrame = m_needSwitchFrame.exchange(false);
    bool switchOverlay = m_needSwitchOverlay.exchange(false);
    bool invBlur = m_needInvalidateBlur.exchange(false);

    AcquireSRWLockExclusive(&m_lock);
    if (!m_ready) { ReleaseSRWLockExclusive(&m_lock); return; }

    if (invBlur) {
        for (auto& s : m_blurSlots) s.cachedCgSrv = nullptr;
    }

    auto& cfg = GetConfig();
    if (reloadAll || switchFrame) {
        if (!cfg.frameFiles.empty()) {
            int idx = cfg.frameIndex % (int)cfg.frameFiles.size();
            if (idx < 0) idx = 0;
            const auto& want = cfg.frameFiles[idx];
            if (reloadAll || want != m_loadedFrameName) {
                m_loadedFrameName = want;
                LoadTextureWIC(cfg.framesDir + L"\\" + want, m_frameTex);
            }
        } else {
            m_frameTex.Release();
            m_loadedFrameName.clear();
        }
    }

    if (reloadAll || switchOverlay) {
        std::wstring wantOv = cfg.overlayFile;
        if (!cfg.overlayFiles.empty()) {
            int idx = cfg.overlayIndex % (int)cfg.overlayFiles.size();
            if (idx < 0) idx = 0;
            wantOv = cfg.overlayFiles[idx];
        }
        if (!wantOv.empty()) {
            if (reloadAll || wantOv != m_loadedOverlayName) {
                m_loadedOverlayName = wantOv;
                LoadTextureWIC(cfg.framesDir + L"\\" + wantOv, m_overlayTex);
            }
        } else {
            m_overlayTex.Release();
            m_loadedOverlayName.clear();
        }
    }

    if (reloadAll) {
        for (int i = 0; i < 7; ++i) {
            if (!cfg.themeFiles[i].empty()) {
                LoadTextureWIC(cfg.framesDir + L"\\" + cfg.themeFiles[i], m_themeTex[i]);
            } else {
                m_themeTex[i].Release();
            }
        }
        // Load Lite-edition scene-matched bezel fallbacks (Frost / Gold / Low-Brightness Night)
        LoadTextureWIC(cfg.framesDir + L"\\overlay_01_kanon_frost_lace.png", m_autoBezelTex[0]);
        LoadTextureWIC(cfg.framesDir + L"\\overlay_02_retro_gold_filigree.png", m_autoBezelTex[1]);
        if (!LoadTextureWIC(cfg.framesDir + L"\\overlay_05_night_snow_dim.png", m_autoBezelTex[2])) {
            LoadTextureWIC(cfg.framesDir + L"\\overlay_03_midnight_crystal.png", m_autoBezelTex[2]);
        }
    }

    // Service 1 pending AutoTheme scene classification on ImmediateContext (takes ~0.05ms once per new BG/CG!)
    if (m_pendingClassifySrv) {
        ID3D11ShaderResourceView* srv = m_pendingClassifySrv;
        uint64_t gen = m_pendingClassifyGen;
        m_pendingClassifySrv = nullptr;
        m_pendingClassifyGen = 0;
        if (m_themeCache.find(gen) == m_themeCache.end()) {
            if (m_themeCache.size() > 512) m_themeCache.clear();
            SceneTheme t = ClassifyTextureOnImmLocked(srv);
            m_themeCache[gen] = t;
            if (t != m_activeTheme) {
                m_prevTheme = m_activeTheme;
                m_activeTheme = t;
                m_themeFadeStartMs = GetTickCount64();
            }
        }
        srv->Release();
    }

    ReleaseSRWLockExclusive(&m_lock);
}

void BorderRenderer::UploadCB(ID3D11DeviceContext* realCtx, const float params[12]) {
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(realCtx->Map(m_cbParams, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)) && mapped.pData) {
        memcpy(mapped.pData, params, 48);
        realCtx->Unmap(m_cbParams, 0);
    }
}

ID3D11ShaderResourceView* BorderRenderer::GetOrUpdateBlurSlot(ID3D11DeviceContext* realCtx, ID3D11ShaderResourceView* cgSrv, uint64_t cgSrvGen) {
    if (!cgSrv) return nullptr;
    auto& cfg = GetConfig();
    ++m_tick;

    for (auto& s : m_blurSlots) {
        if (s.cachedCgSrv == cgSrv && s.cachedCgGen == cgSrvGen &&
            fabsf(cfg.blurDarken - s.cachedDarken) < 0.001f &&
            fabsf(cfg.blurSaturation - s.cachedSat) < 0.001f &&
            fabsf(cfg.vignetteStrength - s.cachedVig) < 0.001f) {
            s.lastUsedTick = m_tick;
            return s.finalSrv;
        }
    }

    BlurSlot& s = (m_blurSlots[0].lastUsedTick <= m_blurSlots[1].lastUsedTick) ? m_blurSlots[0] : m_blurSlots[1];

    D3D11_VIEWPORT bvp{0.f, 0.f, (float)BLUR_W, (float)BLUR_H, 0.f, 1.f};
    FLOAT bf[4] = {0, 0, 0, 0};

    realCtx->IASetInputLayout(nullptr);
    realCtx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    realCtx->VSSetShader(m_vs, nullptr, 0);
    realCtx->VSSetConstantBuffers(0, 1, &m_cbParams);
    realCtx->PSSetConstantBuffers(0, 1, &m_cbParams);
    realCtx->PSSetSamplers(0, 1, &m_sampler);
    realCtx->OMSetBlendState(m_blendOpaque, bf, 0xFFFFFFFF);
    realCtx->OMSetDepthStencilState(m_dsDisable, 0);
    realCtx->RSSetState(m_rsNoCull);
    realCtx->RSSetViewports(1, &bvp);

    float params[12] = {
        1.0f, 0.0f, cfg.blurDarken, cfg.blurSaturation,
        cfg.vignetteStrength, cfg.drawDividerLine ? 1.0f : 0.0f, 1.0f / BLUR_W, 1.0f / BLUR_H,
        1.0f, (float)BLUR_W, (float)BLUR_H, 0.0f
    };
    UploadCB(realCtx, params);

    ID3D11ShaderResourceView* nullSrv = nullptr;
    realCtx->PSSetShaderResources(0, 1, &nullSrv);
    realCtx->OMSetRenderTargets(1, &s.tempRtv, nullptr);
    realCtx->PSSetShader(m_psBlurH, nullptr, 0);
    realCtx->PSSetShaderResources(0, 1, &cgSrv);
    realCtx->Draw(3, 0);

    realCtx->PSSetShaderResources(0, 1, &nullSrv);
    realCtx->OMSetRenderTargets(1, &s.finalRtv, nullptr);
    realCtx->PSSetShader(m_psBlurV, nullptr, 0);
    realCtx->PSSetShaderResources(0, 1, &s.tempSrv);
    realCtx->Draw(3, 0);
    realCtx->PSSetShaderResources(0, 1, &nullSrv);

    s.cachedCgSrv = cgSrv;
    s.cachedCgGen = cgSrvGen;
    s.cachedDarken = cfg.blurDarken;
    s.cachedSat = cfg.blurSaturation;
    s.cachedVig = cfg.vignetteStrength;
    s.lastUsedTick = m_tick;
    return s.finalSrv;
}

void BorderRenderer::DrawSideQuads(
    ID3D11DeviceContext* realCtx,
    ID3D11PixelShader* ps,
    ID3D11ShaderResourceView* srv0,
    const float params[12])
{
    UploadCB(realCtx, params);
    realCtx->IASetInputLayout(nullptr);
    realCtx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    realCtx->VSSetShader(m_vs, nullptr, 0);
    realCtx->VSSetConstantBuffers(0, 1, &m_cbParams);
    realCtx->PSSetShader(ps, nullptr, 0);
    realCtx->PSSetConstantBuffers(0, 1, &m_cbParams);
    realCtx->PSSetSamplers(0, 1, &m_sampler);
    ID3D11ShaderResourceView* srvs[2] = { srv0, nullptr };
    realCtx->PSSetShaderResources(0, 2, srvs);
    FLOAT bf[4] = {0, 0, 0, 0};
    realCtx->OMSetBlendState(m_blendAlpha, bf, 0xFFFFFFFF);
    realCtx->OMSetDepthStencilState(m_dsDisable, 0);
    realCtx->RSSetState(m_rsNoCull);
    realCtx->Draw(12, 0);
}

void BorderRenderer::RenderBorders(
    ID3D11DeviceContext* realCtx,
    ID3D11ShaderResourceView* cgSrv,
    uint64_t cgSrvGen,
    float cgAlpha,
    const D3D11_VIEWPORT& activeVp)
{
    if (!m_ready || !realCtx || cgAlpha <= 0.001f) return;
    if (cgAlpha > 1.0f) cgAlpha = 1.0f;

    AcquireSRWLockExclusive(&m_lock);
    if (!m_ready) { ReleaseSRWLockExclusive(&m_lock); return; }

    auto& cfg = GetConfig();
    D3D11StateGuard guard(realCtx);

    // Update AutoTheme scene classification if needed (only schedule when primary layer alpha >= 0.75)
    bool hasAnyThemeTex = false;
    for (int i = 0; i < 7; ++i) {
        if (m_themeTex[i].srv) { hasAnyThemeTex = true; break; }
    }
    if (cfg.mode == BorderMode::AutoTheme && cgSrv != nullptr && cgSrvGen != 0 && cgAlpha >= 0.75f) {
        auto it = m_themeCache.find(cgSrvGen);
        if (it != m_themeCache.end()) {
            if (it->second != m_activeTheme) {
                m_prevTheme = m_activeTheme;
                m_activeTheme = it->second;
                m_themeFadeStartMs = GetTickCount64();
            }
        } else if (m_pendingClassifyGen != cgSrvGen) {
            if (m_pendingClassifySrv) m_pendingClassifySrv->Release();
            m_pendingClassifySrv = cgSrv;
            m_pendingClassifySrv->AddRef();
            m_pendingClassifyGen = cgSrvGen;
        }
    }

    bool needBlur = (cfg.mode == BorderMode::AmbientBlur || cfg.mode == BorderMode::Hybrid ||
                     (cfg.mode == BorderMode::AutoTheme && !hasAnyThemeTex));
    ID3D11ShaderResourceView* blurSrv = nullptr;
    if (needBlur && cgSrv != nullptr) {
        blurSrv = GetOrUpdateBlurSlot(realCtx, cgSrv, cgSrvGen);
        realCtx->OMSetRenderTargets(2, guard.rtvs, guard.dsv);
    }
    realCtx->RSSetViewports(1, &activeVp);

    float vpW = activeVp.Width > 1.0f ? activeVp.Width : 1280.0f;
    float vpH = activeVp.Height > 1.0f ? activeVp.Height : 720.0f;

    if (cfg.mode == BorderMode::BlackBars) {
        float params[12] = { cgAlpha, 0, 0, 0,  0, 0, 0, 0,  0, vpW, vpH, 0 };
        DrawSideQuads(realCtx, m_psSolid, nullptr, params);
    } else if (cfg.mode == BorderMode::AutoTheme) {
        int curIdx = (int)m_activeTheme;
        int prevIdx = (int)m_prevTheme;
        if (hasAnyThemeTex && m_themeTex[curIdx].srv) {
            float fadeT = 1.0f;
            if (m_themeFadeStartMs > 0 && curIdx != prevIdx && m_themeTex[prevIdx].srv) {
                ULONGLONG dt = GetTickCount64() - m_themeFadeStartMs;
                if (dt < 450) {
                    float raw = (float)dt / 450.0f;
                    fadeT = raw * raw * (3.0f - 2.0f * raw);
                }
            }
            if (fadeT < 0.999f && m_themeTex[prevIdx].srv) {
                bool isStripP = (m_themeTex[prevIdx].width < m_themeTex[prevIdx].height);
                float pPrev[12] = { cgAlpha, isStripP ? 1.0f : 0.0f, 0, 0,  0, 0, 0, 0,  0, vpW, vpH, 0 };
                DrawSideQuads(realCtx, m_psFrame, m_themeTex[prevIdx].srv, pPrev);
            }
            bool isStripC = (m_themeTex[curIdx].width < m_themeTex[curIdx].height);
            float pCur[12] = { cgAlpha * fadeT, isStripC ? 1.0f : 0.0f, 0, 0,  0, 0, 0, 0,  0, vpW, vpH, 0 };
            DrawSideQuads(realCtx, m_psFrame, m_themeTex[curIdx].srv, pCur);
        } else {
            // Lite-edition graceful fallback: Live Game Blur + Scene-Matched 2000s Bezel Overlay!
            int bezelIdx = 0; // Frost Lace (SnowDay, SnowCloudy, IndoorSchool)
            if (m_activeTheme == SceneTheme::IndoorWarm || m_activeTheme == SceneTheme::SunsetDusk) bezelIdx = 1; // Vintage Gold
            else if (m_activeTheme == SceneTheme::NightSnow || m_activeTheme == SceneTheme::NightIndoor) bezelIdx = 2; // Midnight Crystal
            ID3D11ShaderResourceView* bezelSrv = m_autoBezelTex[bezelIdx].srv ? m_autoBezelTex[bezelIdx].srv : m_overlayTex.srv;
            if (blurSrv) {
                float pBlur[12] = {
                    cgAlpha, 0, cfg.blurDarken, cfg.blurSaturation,
                    cfg.vignetteStrength, bezelSrv ? 0.0f : (cfg.drawDividerLine ? 1.0f : 0.0f), 0, 0,
                    0, vpW, vpH, 0
                };
                DrawSideQuads(realCtx, m_psBlit, blurSrv, pBlur);
            }
            if (bezelSrv) {
                float pOv[12] = { cgAlpha, 0, 0, 0,  0, 0, 0, 0,  0, vpW, vpH, 0 };
                DrawSideQuads(realCtx, m_psFrame, bezelSrv, pOv);
            }
        }
    } else if (cfg.mode == BorderMode::FrameImage) {
        if (m_frameTex.srv) {
            bool isStrip = (m_frameTex.width < m_frameTex.height);
            float params[12] = { cgAlpha, isStrip ? 1.0f : 0.0f, 0, 0,  0, 0, 0, 0,  0, vpW, vpH, 0 };
            DrawSideQuads(realCtx, m_psFrame, m_frameTex.srv, params);
        } else {
            float params[12] = { cgAlpha, 0, 0, 0,  0, 0, 0, 0,  0, vpW, vpH, 0 };
            DrawSideQuads(realCtx, m_psSolid, nullptr, params);
        }
    } else if (cfg.mode == BorderMode::AmbientBlur) {
        if (blurSrv) {
            float params[12] = {
                cgAlpha, 0, cfg.blurDarken, cfg.blurSaturation,
                cfg.vignetteStrength, cfg.drawDividerLine ? 1.0f : 0.0f, 0, 0,
                0, vpW, vpH, 0
            };
            DrawSideQuads(realCtx, m_psBlit, blurSrv, params);
        } else {
            float params[12] = { cgAlpha, 0, 0, 0,  0, 0, 0, 0,  0, vpW, vpH, 0 };
            DrawSideQuads(realCtx, m_psSolid, nullptr, params);
        }
    } else if (cfg.mode == BorderMode::Hybrid) {
        if (blurSrv) {
            float params[12] = {
                cgAlpha, 0, cfg.blurDarken, cfg.blurSaturation,
                cfg.vignetteStrength, m_overlayTex.srv ? 0.0f : (cfg.drawDividerLine ? 1.0f : 0.0f), 0, 0,
                0, vpW, vpH, 0
            };
            DrawSideQuads(realCtx, m_psBlit, blurSrv, params);
        }
        if (m_overlayTex.srv) {
            bool isStrip = (m_overlayTex.width < m_overlayTex.height);
            float params2[12] = { cgAlpha, isStrip ? 1.0f : 0.0f, 0, 0,  0, 0, 0, 0,  0, vpW, vpH, 0 };
            DrawSideQuads(realCtx, m_psFrame, m_overlayTex.srv, params2);
        }
    }

    ReleaseSRWLockExclusive(&m_lock);
}
