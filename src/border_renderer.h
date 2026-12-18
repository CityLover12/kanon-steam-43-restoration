#pragma once
#include "config.h"
#include <d3d11.h>
#include <cstdint>
#include <string>
#include <atomic>
#include <unordered_map>

struct LoadedTexture {
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    UINT width = 0;
    UINT height = 0;
    std::wstring path;

    void Release() {
        if (srv) { srv->Release(); srv = nullptr; }
        if (tex) { tex->Release(); tex = nullptr; }
        width = height = 0;
        path.clear();
    }
};

class BorderRenderer {
public:
    bool Init(ID3D11Device* device, ID3D11DeviceContext* realImmCtx);
    void Shutdown();

    // Call from Present() thread (safe to use realImmCtx for WIC upload, GenerateMips, & 16x12 staging readback!)
    void ServicePendingLoadsOnImmThread();
    void RequestReloadImages();
    void RequestFrameSwitch();
    void RequestOverlaySwitch();
    void InvalidateBlurCache();
    SceneTheme GetActiveTheme() const { return m_activeTheme; }

    // Call from ANY context (Immediate or Deferred, passing the REAL unhooked ID3D11DeviceContext*)
    void RenderBorders(
        ID3D11DeviceContext* realCtx,
        ID3D11ShaderResourceView* cgSrv,
        uint64_t cgSrvGen,
        float cgAlpha,
        const D3D11_VIEWPORT& activeVp);

private:
    bool CreateShaders();
    bool CreateStatesAndBuffers();
    bool CreateBlurTargets();
    bool CreateClassifyTargets();
    bool LoadTextureWIC(const std::wstring& filePath, LoadedTexture& outTex);
    void UploadCB(ID3D11DeviceContext* realCtx, const float params[12]);
    SceneTheme ClassifyTextureOnImmLocked(ID3D11ShaderResourceView* srv);

    static constexpr UINT BLUR_W = 512;
    static constexpr UINT BLUR_H = 288;
    static constexpr UINT THUMB_W = 16;
    static constexpr UINT THUMB_H = 12;

    struct BlurSlot {
        ID3D11Texture2D* tempTex = nullptr;
        ID3D11RenderTargetView* tempRtv = nullptr;
        ID3D11ShaderResourceView* tempSrv = nullptr;

        ID3D11Texture2D* finalTex = nullptr;
        ID3D11RenderTargetView* finalRtv = nullptr;
        ID3D11ShaderResourceView* finalSrv = nullptr;

        ID3D11ShaderResourceView* cachedCgSrv = nullptr;
        uint64_t cachedCgGen = 0;
        float cachedDarken = -1.f;
        float cachedSat = -1.f;
        float cachedVig = -1.f;
        uint64_t lastUsedTick = 0;

        void Release() {
            auto r = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
            r(tempSrv); r(tempRtv); r(tempTex);
            r(finalSrv); r(finalRtv); r(finalTex);
            cachedCgSrv = nullptr;
        }
    };

    ID3D11ShaderResourceView* GetOrUpdateBlurSlot(ID3D11DeviceContext* realCtx, ID3D11ShaderResourceView* cgSrv, uint64_t cgSrvGen);
    void DrawSideQuads(
        ID3D11DeviceContext* realCtx,
        ID3D11PixelShader* ps,
        ID3D11ShaderResourceView* srv0,
        const float params[12]);

    ID3D11Device* m_dev = nullptr;
    ID3D11DeviceContext* m_immCtx = nullptr;
    bool m_ready = false;

    SRWLOCK m_lock = SRWLOCK_INIT;
    std::atomic<bool> m_needReloadAll{true};
    std::atomic<bool> m_needSwitchFrame{false};
    std::atomic<bool> m_needSwitchOverlay{false};
    std::atomic<bool> m_needInvalidateBlur{false};
    uint64_t m_tick = 0;

    ID3D11VertexShader* m_vs = nullptr;
    ID3D11PixelShader* m_psFrame = nullptr;
    ID3D11PixelShader* m_psBlurH = nullptr;
    ID3D11PixelShader* m_psBlurV = nullptr;
    ID3D11PixelShader* m_psBlit = nullptr;
    ID3D11PixelShader* m_psSolid = nullptr;
    ID3D11PixelShader* m_psThumb = nullptr;

    ID3D11Buffer* m_cbParams = nullptr;
    ID3D11SamplerState* m_sampler = nullptr;
    ID3D11BlendState* m_blendAlpha = nullptr;
    ID3D11BlendState* m_blendOpaque = nullptr;
    ID3D11DepthStencilState* m_dsDisable = nullptr;
    ID3D11RasterizerState* m_rsNoCull = nullptr;

    BlurSlot m_blurSlots[2];

    // 16x12 thumbnail readback targets for AutoTheme scene classification (ImmediateContext only!)
    ID3D11Texture2D* m_thumbTex = nullptr;
    ID3D11RenderTargetView* m_thumbRtv = nullptr;
    ID3D11Texture2D* m_thumbStaging = nullptr;
    ID3D11ShaderResourceView* m_pendingClassifySrv = nullptr; // AddRef'd until processed on Imm thread
    uint64_t m_pendingClassifyGen = 0;
    std::unordered_map<uint64_t, SceneTheme> m_themeCache;
    SceneTheme m_activeTheme = SceneTheme::SnowDay;
    SceneTheme m_prevTheme = SceneTheme::SnowDay;
    ULONGLONG m_themeFadeStartMs = 0;

    LoadedTexture m_frameTex;
    LoadedTexture m_overlayTex;
    LoadedTexture m_themeTex[7];
    LoadedTexture m_autoBezelTex[3]; // Fallback bezels for Lite edition AutoTheme: 0=Frost, 1=Gold, 2=Midnight
    std::wstring m_loadedFrameName;
    std::wstring m_loadedOverlayName;
};
