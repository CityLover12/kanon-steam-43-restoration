#include "hook.h"
#include "config.h"
#include "border_renderer.h"
#include "d3d11_context_base.h"
#include <algorithm>
#include <cstdio>
#include <cstdarg>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <atomic>

// ============================================================================
// Kanon Steam CG & BG 4:3 Uncrop + Customizable Border Mod (v2.1 Hook)
// ============================================================================

struct SrwLock {
    SRWLOCK l = SRWLOCK_INIT;
    void lock() { AcquireSRWLockExclusive(&l); }
    void unlock() { ReleaseSRWLockExclusive(&l); }
};
struct SrwGuard {
    SrwLock& m;
    explicit SrwGuard(SrwLock& x) : m(x) { m.lock(); }
    ~SrwGuard() { m.unlock(); }
};

static SrwLock g_logMtx;
static FILE* g_logFile = nullptr;

static void DebugLog(const char* fmt, ...) {
    if (!GetConfig().debugLog) return;
    SrwGuard lk(g_logMtx);
    if (!g_logFile) {
        std::wstring p = GetConfig().gameDir + L"\\kanon_cg_frame.log";
        g_logFile = _wfopen(p.c_str(), L"w");
        if (!g_logFile) return;
    }
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_logFile, fmt, ap);
    va_end(ap);
    fprintf(g_logFile, "\n");
    fflush(g_logFile);
}

static bool PatchSlot(void** vtbl, size_t index, void* hookFn, void** outOrig) {
    if (!vtbl || vtbl[index] == hookFn) return false;
    DWORD oldProt = 0;
    if (!VirtualProtect(&vtbl[index], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProt)) return false;
    if (outOrig) *outOrig = vtbl[index];
    vtbl[index] = hookFn;
    VirtualProtect(&vtbl[index], sizeof(void*), oldProt, &oldProt);
    return true;
}

// All 46 differential overlays in EVENTCG.PAK + 1 in BGCG.PAK (CGYK00A)
struct OverlaySig {
    UINT w, h;
    int offX, offY;
    bool freePos; // true for CGYK00A whose CZ offset is (0,0)
};

static const OverlaySig kEventOverlays[] = {
    {296,296,136,112,false}, {280,296,136,112,false}, {832,800,144,160,false},
    {824,720,432, 24,false}, {504,952,408,  8,false}, {280,280,792,144,false},
    {416,456,384,280,false}, {472,424,336,216,false}, {496,488,336,216,false},
    {504,840,432, 72,false}, {608,328,168,168,false}, {208,184,568,168,false},
    {448,736,296,224,false}, {456,736,288,224,false}, {624,424,312,296,false},
    {600,736,248,176,false}, {416,392,432,160,false}, {416,384,432,168,false},
    {392,280,232,  0,false}, {376,256,376,424,false}, {728,544,344,160,false},
    {240,224,792,112,false}, {408,432,200,176,false}, {616,616,408, 96,false},
    {616,600,408,112,false}, {480,736,544,200,false}, {536,696,528,264,false},
    {256,232,864, 72,false}, {328,312,632,120,false}, {368,352,704,152,false},
    {392,384,728,168,false}, {400,384,720,168,false}, {352,360,232,240,false},
    {528,544,304,416,false}, {656,400,168,152,false}, {424,304,312, 96,false},
    {304,344,136, 80,false}, {312,344,128, 80,false}, {608,592,312,144,false},
    {296,218,  0,  0,true }
};

struct TexInfo {
    UINT width = 0;
    UINT height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    UINT bindFlags = 0;
};

static inline bool Is43SceneTex(const TexInfo& t) {
    if (t.width < 1276 || t.width > 1284 || t.height < 956 || t.height > 964) return false;
    // Exclude 8-bit single-channel rule/alpha wipe masks (R8_UNORM / A8_UNORM)
    if (t.format == DXGI_FORMAT_R8_UNORM || t.format == DXGI_FORMAT_A8_UNORM) return false;
    return true;
}

struct BufShadow {
    UINT byteWidth = 0;
    UINT bindFlags = 0;
    D3D11_USAGE usage = D3D11_USAGE_DEFAULT;
    std::vector<uint8_t> data;
    void* mappedPtr = nullptr;
};

struct LayoutOffsets {
    int posOff = -1;
    int uv0Off = -1;
    int uv1Off = -1;
    int color0Off = -1;
    UINT posSlot = 0;
    UINT uv0Slot = 0;
    UINT uv1Slot = 0;
    UINT color0Slot = 0;
};

struct SrvEntry {
    ID3D11Resource* res = nullptr;
    uint64_t gen = 0;
};

struct PendingDraw {
    bool isIndexed = false;
    bool isOverlayCandidate = false;
    UINT count = 0;
    UINT startLoc = 0;
    INT baseVertex = 0;
    UINT vbSlot = 0;
    ID3D11Buffer* vb = nullptr;
    UINT vbStride = 0;
    UINT vbOffset = 0;
    ID3D11Buffer* ib = nullptr;
    DXGI_FORMAT ibFmt = DXGI_FORMAT_UNKNOWN;
    UINT ibOffset = 0;
    LayoutOffsets lay;
    int primSlot = -1;
    int secSlot = -1;
    ID3D11ShaderResourceView* primSrv = nullptr;
    TexInfo primTex;
    TexInfo overlayTex;
    ID3D11RenderTargetView* rtv = nullptr;
    TexInfo rtTex;
    D3D11_VIEWPORT vp = {};
};

static SrwLock g_stateMtx;
static std::atomic<uint64_t> g_nextSrvGen{1};
static thread_local bool g_inInternalCreate = false;
static std::unordered_map<ID3D11Resource*, TexInfo> g_textures;
static std::unordered_map<ID3D11ShaderResourceView*, SrvEntry> g_srvToRes;
static std::unordered_map<ID3D11RenderTargetView*, ID3D11Resource*> g_rtvToRes;
static std::unordered_map<ID3D11Buffer*, BufShadow> g_buffers;
static std::unordered_map<ID3D11InputLayout*, LayoutOffsets> g_layouts;
static std::unordered_map<ID3D11CommandList*, std::vector<PendingDraw>> g_cmdListDraws;
static std::unordered_set<ID3D11ShaderResourceView*> g_suppressBorderSrvs;
static std::atomic<ULONGLONG> g_suppressBordersUntilMs{0};
static std::atomic<uint64_t> g_frameLastSceneGen{0};
static std::atomic<uint64_t> g_commitThemeGen{0};

static D3D11_VIEWPORT Compute169BorderViewport(const D3D11_VIEWPORT& vp) {
    D3D11_VIEWPORT out = vp;
    if (vp.Width < 1.0f || vp.Height < 1.0f) return out;
    float aspect = vp.Width / vp.Height;
    constexpr float k169 = 16.0f / 9.0f;
    if (aspect < k169 - 0.02f) {
        float h169 = vp.Width * (9.0f / 16.0f);
        out.TopLeftY = vp.TopLeftY + (vp.Height - h169) * 0.5f;
        out.Height = h169;
    } else if (aspect > k169 + 0.02f) {
        float w169 = vp.Height * k169;
        out.TopLeftX = vp.TopLeftX + (vp.Width - w169) * 0.5f;
        out.Width = w169;
    }
    return out;
}

static ID3D11Device* g_device = nullptr;
static ID3D11DeviceContext* g_realImmCtx = nullptr;
static ID3D11RasterizerState* g_rsScissor = nullptr;
static BorderRenderer g_borderRenderer;

static void EnsureDeviceResources(ID3D11Device* dev, ID3D11DeviceContext* realImm) {
    if (!dev || !realImm) return;
    g_inInternalCreate = true;
    if (!g_rsScissor) {
        D3D11_RASTERIZER_DESC rsd{};
        rsd.FillMode = D3D11_FILL_SOLID;
        rsd.CullMode = D3D11_CULL_NONE;
        rsd.DepthClipEnable = TRUE;
        rsd.ScissorEnable = TRUE;
        dev->CreateRasterizerState(&rsd, &g_rsScissor);
    }
    g_borderRenderer.Init(dev, realImm);
    g_inInternalCreate = false;
}

static void ReleaseDeviceResources() {
    g_borderRenderer.Shutdown();
    if (g_rsScissor) { g_rsScissor->Release(); g_rsScissor = nullptr; }
    DebugLog("[ExitClean] Released all mod D3D11 resources cleanly");
}

class CgHookContext;
static CgHookContext* g_wrappedImm = nullptr;

// Forward declaration of original CreateBuffer so internal scratch VBs bypass g_buffers shadowing
using PFN_CreateBuffer = HRESULT(WINAPI*)(ID3D11Device*, const D3D11_BUFFER_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Buffer**);
static PFN_CreateBuffer o_CreateBuffer = nullptr;

// Window title toast state
static HWND g_gameHwnd = nullptr;
static std::wstring g_origWindowTitle;
static ULONGLONG g_titleHintExpireMs = 0;
static bool g_titleHintActive = false;

static void ShowTitleToast(const std::wstring& msg) {
    if (!GetConfig().showWindowTitleHint || !g_gameHwnd || !IsWindow(g_gameHwnd)) return;
    if (!g_titleHintActive) {
        wchar_t buf[256] = {};
        GetWindowTextW(g_gameHwnd, buf, 256);
        g_origWindowTitle = buf[0] ? buf : L"Kanon";
    }
    std::wstring full = g_origWindowTitle + L"  |  " + msg;
    SetWindowTextW(g_gameHwnd, full.c_str());
    g_titleHintExpireMs = GetTickCount64() + 3500;
    g_titleHintActive = true;
}

static void TickTitleToast() {
    if (g_titleHintActive && GetTickCount64() >= g_titleHintExpireMs) {
        if (g_gameHwnd && IsWindow(g_gameHwnd) && !g_origWindowTitle.empty()) {
            SetWindowTextW(g_gameHwnd, g_origWindowTitle.c_str());
        }
        g_titleHintActive = false;
    }
}

static TexInfo LookupSrvTexLocked(ID3D11ShaderResourceView* srv, uint64_t* outGen = nullptr) {
    TexInfo out;
    if (!srv) return out;
    auto it = g_srvToRes.find(srv);
    if (it == g_srvToRes.end()) return out;
    if (outGen) *outGen = it->second.gen;
    auto tit = g_textures.find(it->second.res);
    if (tit != g_textures.end()) out = tit->second;
    return out;
}

static void RecordResourceTexInfo(ID3D11Resource* res) {
    if (!res) return;
    ID3D11Texture2D* tex2d = nullptr;
    if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex2d))) && tex2d) {
        D3D11_TEXTURE2D_DESC td{};
        tex2d->GetDesc(&td);
        tex2d->Release();
        SrwGuard lk(g_stateMtx);
        g_textures[res] = TexInfo{td.Width, td.Height, td.Format, td.BindFlags};
    }
}

static TexInfo LookupRtvTexLocked(ID3D11RenderTargetView* rtv) {
    TexInfo out;
    if (!rtv) return out;
    auto it = g_rtvToRes.find(rtv);
    if (it != g_rtvToRes.end()) {
        auto tit = g_textures.find(it->second);
        if (tit != g_textures.end()) return tit->second;
    }
    return out;
}

static TexInfo LookupRtvTexSafe(ID3D11RenderTargetView* rtv) {
    if (!rtv) return TexInfo{};
    {
        SrwGuard lk(g_stateMtx);
        TexInfo t = LookupRtvTexLocked(rtv);
        if (t.width > 0 && t.height > 0) return t;
    }
    ID3D11Resource* res = nullptr;
    rtv->GetResource(&res);
    if (res) {
        RecordResourceTexInfo(res);
        {
            SrwGuard lk(g_stateMtx);
            g_rtvToRes[rtv] = res;
        }
        res->Release();
        SrwGuard lk(g_stateMtx);
        return LookupRtvTexLocked(rtv);
    }
    return TexInfo{};
}

// ============================================================================
// Wrapped ID3D11DeviceContext (handles Immediate + all DeferredContexts)
// ============================================================================
class CgHookContext final : public WrappedD3D11ContextBase {
public:
    static constexpr UINT kMaxRemapVerts = 1024;
    static constexpr UINT kMaxStride = 128;
    static constexpr UINT kRemapVbBytes = kMaxRemapVerts * kMaxStride; // 128 KB

    ID3D11ShaderResourceView* psSrvs[8] = {};
    ID3D11InputLayout* inputLayout = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    ID3D11Buffer* vbSlots[16] = {};
    UINT vbStrides[16] = {};
    UINT vbOffsets[16] = {};
    ID3D11Buffer* ib = nullptr;
    DXGI_FORMAT ibFormat = DXGI_FORMAT_UNKNOWN;
    UINT ibOffset = 0;
    ID3D11RenderTargetView* rtv0 = nullptr;
    D3D11_VIEWPORT vp0 = {};

    // Per-context dynamic scratch VB (128 KB, used for immediate-context draws)
    ID3D11Buffer* m_remapVb = nullptr;
    std::vector<uint8_t> m_scratchVerts;

    // Per-DeferredContext isolated shadow buffers & pending draws (patched at ExecuteCommandList
    // right AFTER Luca System uploads the pass's vertices via ImmediateContext::UpdateSubresource!)
    std::unordered_map<ID3D11Buffer*, BufShadow> m_localBuffers;
    std::vector<PendingDraw> m_pendingDraws;
    ID3D11RenderTargetView* m_deferredCgRtv = nullptr;

    // Active gameplay CG state for aligning immediate differential expression overlays
    bool m_cgActive = false;
    ID3D11RenderTargetView* m_cgRtv = nullptr;
    float m_cgYCam = 0.0f;
    float m_cgTexH = 960.0f;
    float m_cgOriginX = 0.0f;
    float m_cgOriginY = 0.0f;
    float m_cgQuadW = 1280.0f;
    float m_cgQuadH = 720.0f;

    // Per-pass border dedup (prevents drawing borders 16x during single-strip blinds loops)
    bool m_borderDrawnThisPass = false;
    ID3D11RenderTargetView* m_borderRtv = nullptr;
    ID3D11ShaderResourceView* m_borderSrv = nullptr;

    CgHookContext(ID3D11DeviceContext* real, bool isDeferred)
        : WrappedD3D11ContextBase(real, isDeferred) {
        m_scratchVerts.reserve(64 * 64);
        if (g_device) {
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = kRemapVbBytes;
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (o_CreateBuffer) {
                o_CreateBuffer(g_device, &bd, nullptr, &m_remapVb);
            } else {
                g_device->CreateBuffer(&bd, nullptr, &m_remapVb);
            }
        }
    }

    ~CgHookContext() {
        if (m_remapVb) { m_remapVb->Release(); m_remapVb = nullptr; }
    }

    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = m_ref.fetch_sub(1) - 1;
        if (r == 0) {
            ID3D11DeviceContext* real = m_real;
            bool isImm = (this == g_wrappedImm);
            if (isImm) {
                g_wrappedImm = nullptr;
                ReleaseDeviceResources();
            }
            delete this;
            real->Release();
            return 0;
        }
        m_real->Release();
        return (ULONG)r;
    }

    void ResetPassFlags() {
        m_cgActive = false;
        m_cgRtv = nullptr;
        m_deferredCgRtv = nullptr;
        m_borderDrawnThisPass = false;
        m_borderRtv = nullptr;
        m_borderSrv = nullptr;
    }

    void ResetTrackedState() {
        memset(psSrvs, 0, sizeof(psSrvs));
        inputLayout = nullptr;
        topology = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        memset(vbSlots, 0, sizeof(vbSlots));
        memset(vbStrides, 0, sizeof(vbStrides));
        memset(vbOffsets, 0, sizeof(vbOffsets));
        ib = nullptr; ibFormat = DXGI_FORMAT_UNKNOWN; ibOffset = 0;
        rtv0 = nullptr;
        memset(&vp0, 0, sizeof(vp0));
        ResetPassFlags();
    }

    void DrawRemappedVerts(UINT vbSlot, ID3D11Buffer* origVb, UINT origStride, UINT origOffset,
                           const uint8_t* verts, UINT vertCount, UINT stride, bool useScissor, const D3D11_RECT& scRect) {
        if (!m_remapVb || vertCount == 0 || (size_t)vertCount * stride > kRemapVbBytes) return;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(m_real->Map(m_remapVb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)) || !mapped.pData) return;
        memcpy(mapped.pData, verts, (size_t)vertCount * stride);
        m_real->Unmap(m_remapVb, 0);

        ID3D11RasterizerState* prevRs = nullptr;
        D3D11_RECT prevSc[4] = {};
        UINT numPrevSc = 4;
        if (useScissor && g_rsScissor) {
            m_real->RSGetState(&prevRs);
            m_real->RSGetScissorRects(&numPrevSc, prevSc);
            m_real->RSSetState(g_rsScissor);
            m_real->RSSetScissorRects(1, &scRect);
        }

        UINT zeroOff = 0;
        m_real->IASetVertexBuffers(vbSlot, 1, &m_remapVb, &stride, &zeroOff);
        m_real->Draw(vertCount, 0);
        m_real->IASetVertexBuffers(vbSlot, 1, &origVb, &origStride, &origOffset);

        if (useScissor && g_rsScissor) {
            m_real->RSSetState(prevRs);
            m_real->RSSetScissorRects(numPrevSc, prevSc);
            if (prevRs) prevRs->Release();
        }
    }

    void LogSkipped43(const char* reason, const char* callName, UINT count, int slot, UINT vbSlot, UINT stride,
                      D3D11_PRIMITIVE_TOPOLOGY curTopo, ID3D11ShaderResourceView* srv, const TexInfo& t,
                      const TexInfo& rt, const D3D11_VIEWPORT& vp, float minX, float maxX, float minY, float maxY,
                      float z, float du, float dv) {
        if (!GetConfig().debugLog) return;
        static UINT s_skipCount = 0;
        static ID3D11ShaderResourceView* s_lastSrv = nullptr;
        static UINT s_lastCnt = 0;
        if ((srv != s_lastSrv || count != s_lastCnt) && s_skipCount < 60) {
            s_lastSrv = srv;
            s_lastCnt = count;
            ++s_skipCount;
            DebugLog("[Skip43:%s] %s cnt=%u topo=%d pslot=%d vbslot=%u srv=%p %ux%u rt=%ux%u vp=(%.0f,%.0f,%.0fx%.0f) q=(%.1f..%.1f,%.1f..%.1f) z=%.1f du=%.3f dv=%.3f stride=%u",
                reason, callName, count, (int)curTopo, slot, vbSlot, srv, t.width, t.height, rt.width, rt.height,
                vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, minX, maxX, minY, maxY, z, du, dv, stride);
        }
    }

    struct LiveDrawState {
        ID3D11ShaderResourceView* srvs[4] = {};
        ID3D11InputLayout* il = nullptr;
        ID3D11Buffer* vb = nullptr;
        UINT vbStride = 0;
        UINT vbOffset = 0;
        ID3D11Buffer* ib = nullptr;
        DXGI_FORMAT ibFmt = DXGI_FORMAT_UNKNOWN;
        UINT ibOffset = 0;
        ID3D11RenderTargetView* rtv = nullptr;
        D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
        D3D11_VIEWPORT vp = {};

        ~LiveDrawState() {
            for (int i = 0; i < 4; ++i) { if (srvs[i]) srvs[i]->Release(); }
            if (il) il->Release();
            if (vb) vb->Release();
            if (ib) ib->Release();
            if (rtv) rtv->Release();
        }
    };

    // ========================================================================
    // ExecuteCommandList Vertex Patcher (runs on ImmediateContext right AFTER
    // Luca System uploads the pass's fresh vertices via UpdateSubresource!)
    // ========================================================================
    void PatchPendingDrawsForCommandList(const std::vector<PendingDraw>& draws) {
        if (draws.empty() || !GetConfig().enabled) return;

        bool cgActive = false;
        ID3D11RenderTargetView* cgRtv = nullptr;
        float cgYCam = 0.0f;
        float cgOriginX = 0.0f, cgOriginY = 0.0f;
        float cgQuadW = 1280.0f, cgQuadH = 720.0f;

        std::vector<uint32_t> uniqVidx;
        std::vector<uint8_t> slice;

        for (const auto& d : draws) {
            if (!d.vb || d.vbStride < 20 || d.vbStride > kMaxStride || d.count < 3) continue;
            if (d.isIndexed && !d.ib) continue;

            // Collect unique vertex indices & copy contiguous vertex span from fresh g_buffers[d.vb]
            uniqVidx.clear();
            UINT minVidx = 0xFFFFFFFFu, maxVidx = 0;
            D3D11_USAGE vbUsage = D3D11_USAGE_DEFAULT;
            size_t patchStart = 0;
            size_t patchBytes = 0;
            bool readOk = false;

            {
                SrwGuard lk(g_stateMtx);
                auto vbit = g_buffers.find(d.vb);
                if (vbit == g_buffers.end() || vbit->second.data.empty()) continue;
                vbUsage = vbit->second.usage;
                const uint8_t* vbBytes = vbit->second.data.data();
                size_t vbLen = vbit->second.data.size();

                if (d.isIndexed) {
                    auto ibit = g_buffers.find(d.ib);
                    if (ibit == g_buffers.end() || ibit->second.data.empty()) continue;
                    size_t esz = (d.ibFmt == DXGI_FORMAT_R32_UINT) ? 4 : 2;
                    const uint8_t* ibBytes = ibit->second.data.data();
                    size_t ibLen = ibit->second.data.size();
                    bool idxOk = true;
                    for (UINT i = 0; i < d.count; ++i) {
                        size_t ioff = d.ibOffset + (d.startLoc + i) * esz;
                        if (ioff + esz > ibLen) { idxOk = false; break; }
                        uint32_t idx = (esz == 4)
                            ? *reinterpret_cast<const uint32_t*>(ibBytes + ioff)
                            : *reinterpret_cast<const uint16_t*>(ibBytes + ioff);
                        int64_t vidx = (int64_t)idx + d.baseVertex;
                        if (vidx < 0) { idxOk = false; break; }
                        uint32_t uv = (uint32_t)vidx;
                        if (uv < minVidx) minVidx = uv;
                        if (uv > maxVidx) maxVidx = uv;
                        bool dup = false;
                        for (uint32_t e : uniqVidx) if (e == uv) { dup = true; break; }
                        if (!dup) uniqVidx.push_back(uv);
                    }
                    if (!idxOk || uniqVidx.empty()) continue;
                } else {
                    minVidx = d.startLoc;
                    maxVidx = d.startLoc + d.count - 1;
                    for (UINT i = 0; i < d.count; ++i) uniqVidx.push_back(d.startLoc + i);
                }

                // Cap contiguous patch span to 128 KB
                if (maxVidx < minVidx || (uint64_t)(maxVidx - minVidx + 1) * d.vbStride > kRemapVbBytes) continue;
                patchStart = (size_t)d.vbOffset + (size_t)minVidx * d.vbStride;
                patchBytes = (size_t)(maxVidx - minVidx + 1) * d.vbStride;
                if (patchStart + patchBytes > vbLen) continue;

                slice.resize(patchBytes);
                memcpy(slice.data(), vbBytes + patchStart, patchBytes);
                readOk = true;
            }

            if (!readOk || uniqVidx.empty()) continue;

            const UINT stride = d.vbStride;
            auto getPos = [&](uint32_t vidx) -> float* {
                return reinterpret_cast<float*>(slice.data() + (size_t)(vidx - minVidx) * stride + d.lay.posOff);
            };
            auto getUvAt = [&](uint32_t vidx, int off) -> float* {
                return reinterpret_cast<float*>(slice.data() + (size_t)(vidx - minVidx) * stride + off);
            };

            bool hasUv1InSlot = (d.lay.uv1Off >= 0 && d.lay.uv1Slot == d.vbSlot);
            int primUvOff = (!d.isOverlayCandidate && d.primSlot > 0 && hasUv1InSlot) ? d.lay.uv1Off : d.lay.uv0Off;
            int secUvOff = (!d.isOverlayCandidate && d.secSlot > 0 && hasUv1InSlot && primUvOff != d.lay.uv1Off) ? d.lay.uv1Off : -1;

            float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
            float minU = 1e9f, maxU = -1e9f, minV = 1e9f, maxV = -1e9f;
            bool finiteOk = true;
            for (uint32_t v : uniqVidx) {
                float* p = getPos(v);
                float* uv = getUvAt(v, primUvOff);
                if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) { finiteOk = false; break; }
                if (p[0] < minX) minX = p[0];
                if (p[0] > maxX) maxX = p[0];
                if (p[1] < minY) minY = p[1];
                if (p[1] > maxY) maxY = p[1];
                if (uv[0] < minU) minU = uv[0];
                if (uv[0] > maxU) maxU = uv[0];
                if (uv[1] < minV) minV = uv[1];
                if (uv[1] > maxV) maxV = uv[1];
            }
            if (!finiteOk) continue;

            float z = getPos(uniqVidx[0])[2];
            float quadW = maxX - minX;
            float quadH = maxY - minY;
            float du = maxU - minU;
            float dv = maxV - minV;
            bool modified = false;

            if (!d.isOverlayCandidate) {
                bool isVpNon1280 = (fabsf(d.vp.Width - 1280.0f) > 8.0f || fabsf(d.vp.Height - 720.0f) > 8.0f);
                bool isVirtual1280 = (fabsf(minX) < 4.0f && fabsf(maxX - 1280.0f) < 4.0f &&
                                      fabsf(minY) < 4.0f && fabsf(maxY - 720.0f) < 4.0f);
                bool isVpScaled169 = false;
                if (isVpNon1280 && !isVirtual1280 && quadW >= 316.0f && quadH >= 176.0f) {
                    float aspect = quadW / quadH;
                    bool is169 = (fabsf(aspect - (16.0f / 9.0f)) < 0.08f);
                    bool coversVp =
                        (fabsf(quadW - d.vp.Width) < 8.0f && quadH <= d.vp.Height + 8.0f) ||
                        (fabsf(quadH - d.vp.Height) < 8.0f && quadW <= d.vp.Width + 8.0f);
                    if (is169 && coversVp) isVpScaled169 = true;
                }

                float canvasOriginX = isVpScaled169 ? minX : 0.0f;
                float canvasOriginY = isVpScaled169 ? minY : 0.0f;
                float canvasW = isVpScaled169 ? quadW : 1280.0f;
                float canvasH = isVpScaled169 ? quadH : 720.0f;

                // Exclusion 1: CGGallery (z in [59940..59951]) -> preserve user mouse zoom
                if (z >= 59940.0f && z <= 59951.0f) {
                    bool isGalleryCentered = (fabsf(minX - (canvasOriginX + canvasW * 0.125f)) < 6.0f &&
                                              fabsf(maxX - (canvasOriginX + canvasW * 0.875f)) < 6.0f);
                    if (!isGalleryCentered) {
                        SrwGuard lk(g_stateMtx);
                        if (g_suppressBorderSrvs.size() > 128) g_suppressBorderSrvs.clear();
                        g_suppressBorderSrvs.insert(d.primSrv);
                    }
                    continue;
                }

                // Exclusion 2: Save/Load & Gallery Thumbnails
                bool isSmallBox = (quadW < canvasW * 0.40f && quadH < canvasH * 0.42f);
                bool isThumbnail = isSmallBox && ((du > 0.60f && dv > 0.45f) || (z >= 59952.0f && z <= 59959.0f));
                if (isThumbnail) {
                    g_suppressBordersUntilMs.store(GetTickCount64() + 180);
                    SrwGuard lk(g_stateMtx);
                    if (g_suppressBorderSrvs.size() > 128) g_suppressBorderSrvs.clear();
                    g_suppressBorderSrvs.insert(d.primSrv);
                    continue;
                }

                // Exclusion 3: Degenerate, absurdly huge, or completely off-canvas geometry
                if (quadW < 0.5f || quadH < 0.5f || quadW > canvasW * 8.0f || quadH > canvasH * 8.0f ||
                    maxX <= canvasOriginX - canvasW || minX >= canvasOriginX + canvasW * 2.0f ||
                    maxY <= canvasOriginY - canvasH || minY >= canvasOriginY + canvasH * 2.0f) {
                    continue;
                }

                // Exclusion 4: Already centered 4:3 full-height uncropped draw
                float winLeft = canvasOriginX + canvasW * 0.125f;
                float winRight = canvasOriginX + canvasW * 0.875f;
                bool isAlready43 = (fabsf(minX - winLeft) < 3.0f && fabsf(maxX - winRight) < 3.0f &&
                                    fabsf(minY - canvasOriginY) < 3.0f && fabsf(maxY - (canvasOriginY + canvasH)) < 3.0f &&
                                    dv >= 0.96f);
                if (isAlready43) {
                    continue;
                }

                bool isFullLikeQuad = (quadW >= canvasW * 0.90f && quadH >= canvasH * 0.90f);
                float expectedSteamDv = (quadH / canvasH) * (720.0f / (float)d.primTex.height);
                float yCamEst = minV * (float)d.primTex.height - (minY - canvasOriginY) * (720.0f / canvasH);
                bool is1To1PixelDensity = (dv > 1e-5f && fabsf(dv - expectedSteamDv) < 0.045f &&
                                           yCamEst >= -28.0f && yCamEst <= 268.0f);
                bool isScreenClippedZoom = (!is1To1PixelDensity && isFullLikeQuad &&
                                            du > 0.05f && du < 0.96f && dv >= 0.10f && dv < 0.73f);

                float zoomVLo = 0.0f, zoomVHi = 1.0f;
                if (isScreenClippedZoom) {
                    float dvTarget = std::min(1.0f, dv * (4.0f / 3.0f));
                    float vc = 0.5f * (minV + maxV);
                    zoomVLo = vc - 0.5f * dvTarget;
                    zoomVHi = vc + 0.5f * dvTarget;
                    if (zoomVLo < 0.0f) { zoomVHi = std::min(1.0f, zoomVHi - zoomVLo); zoomVLo = 0.0f; }
                    if (zoomVHi > 1.0f) { zoomVLo = std::max(0.0f, zoomVLo - (zoomVHi - 1.0f)); zoomVHi = 1.0f; }
                }

                float secMinV = 1e9f, secMaxV = -1e9f;
                if (secUvOff >= 0) {
                    for (uint32_t v : uniqVidx) {
                        float v2 = getUvAt(v, secUvOff)[1];
                        if (v2 < secMinV) secMinV = v2;
                        if (v2 > secMaxV) secMaxV = v2;
                    }
                }
                float secDv = secMaxV - secMinV;

                float newMinX = 1e9f, newMaxX = -1e9f;
                for (uint32_t v : uniqVidx) {
                    float* p = getPos(v);
                    float origX = p[0];
                    float origY = p[1];
                    float newX = winLeft + (origX - canvasOriginX) * 0.75f;
                    p[0] = newX;
                    if (newX < newMinX) newMinX = newX;
                    if (newX > newMaxX) newMaxX = newX;

                    float* uv = getUvAt(v, primUvOff);
                    float nv = uv[1];
                    if (is1To1PixelDensity) {
                        nv = (origY - canvasOriginY) / canvasH;
                    } else if (isScreenClippedZoom && dv > 1e-5f) {
                        nv = zoomVLo + ((uv[1] - minV) / dv) * (zoomVHi - zoomVLo);
                    } else if (dv >= 0.45f && quadH >= canvasH * 0.85f) {
                        nv = (uv[1] - minV) / dv;
                    } else if (yCamEst >= -28.0f && yCamEst <= 268.0f) {
                        nv = (origY - canvasOriginY) / canvasH;
                    } else {
                        nv = (uv[1] - 0.125f) / 0.75f;
                    }
                    uv[1] = std::max(0.0f, std::min(1.0f, nv));

                    if (secUvOff >= 0) {
                        float* uv2 = getUvAt(v, secUvOff);
                        float nv2 = is1To1PixelDensity
                            ? ((origY - canvasOriginY) / canvasH)
                            : ((secDv > 0.45f) ? ((uv2[1] - secMinV) / secDv) : ((origY - canvasOriginY) / canvasH));
                        uv2[1] = std::max(0.0f, std::min(1.0f, nv2));
                    }
                }

                // Exact axis-aligned X/U clipping to [winLeft .. winRight] so zoomed/shaken/sliding quads NEVER bleed over borders!
                if (newMinX < winLeft - 0.5f || newMaxX > winRight + 0.5f) {
                    float spanX = newMaxX - newMinX;
                    if (spanX > 1.0f) {
                        bool isAxisAligned = true;
                        float uL = 0.0f, uR = 0.0f, u2L = 0.0f, u2R = 0.0f;
                        bool hasL = false, hasR = false;
                        for (uint32_t v : uniqVidx) {
                            float x = getPos(v)[0];
                            if (fabsf(x - newMinX) < 0.5f) {
                                uL = getUvAt(v, primUvOff)[0];
                                if (secUvOff >= 0) u2L = getUvAt(v, secUvOff)[0];
                                hasL = true;
                            } else if (fabsf(x - newMaxX) < 0.5f) {
                                uR = getUvAt(v, primUvOff)[0];
                                if (secUvOff >= 0) u2R = getUvAt(v, secUvOff)[0];
                                hasR = true;
                            } else {
                                isAxisAligned = false;
                                break;
                            }
                        }
                        if (isAxisAligned && hasL && hasR) {
                            float cMinX = std::max(winLeft, newMinX);
                            float cMaxX = std::min(winRight, newMaxX);
                            if (cMaxX <= cMinX) cMinX = cMaxX = winLeft;
                            float tL = (cMinX - newMinX) / spanX;
                            float tR = (cMaxX - newMinX) / spanX;
                            float cUL = uL + tL * (uR - uL);
                            float cUR = uL + tR * (uR - uL);
                            float cU2L = u2L + tL * (u2R - u2L);
                            float cU2R = u2L + tR * (u2R - u2L);
                            for (uint32_t v : uniqVidx) {
                                float* p = getPos(v);
                                float* uv = getUvAt(v, primUvOff);
                                bool isR = (fabsf(p[0] - newMaxX) < 0.5f);
                                p[0] = isR ? cMaxX : cMinX;
                                uv[0] = isR ? cUR : cUL;
                                if (secUvOff >= 0) getUvAt(v, secUvOff)[0] = isR ? cU2R : cU2L;
                            }
                        }
                    }
                }

                modified = true;
                if (isFullLikeQuad) {
                    cgActive = true;
                    cgRtv = d.rtv;
                    cgYCam = minV * (float)d.primTex.height;
                    cgOriginX = canvasOriginX;
                    cgOriginY = canvasOriginY;
                    cgQuadW = canvasW;
                    cgQuadH = canvasH;
                }

                static ID3D11ShaderResourceView* s_lastExecSrv = nullptr;
                static UINT s_lastExecVbOff = 0xFFFFFFFFu;
                static BorderMode s_lastExecMode = BorderMode::Count;
                if (d.primSrv != s_lastExecSrv || d.vbOffset != s_lastExecVbOff || GetConfig().mode != s_lastExecMode) {
                    s_lastExecSrv = d.primSrv;
                    s_lastExecVbOff = d.vbOffset;
                    s_lastExecMode = GetConfig().mode;
                    DebugLog("[ExecPatch43] vbOff=%u stride=%u srv=%p %ux%u rtv=%p(%ux%u) q=(%.0f..%.0f,%.0f..%.0f) z=%.1f dv=%.3f 1to1=%d mode=%s",
                        d.vbOffset, stride, d.primSrv, d.primTex.width, d.primTex.height, d.rtv, d.rtTex.width, d.rtTex.height,
                        minX, maxX, minY, maxY, z, dv, (int)is1To1PixelDensity, BorderModeName(GetConfig().mode));
                }
            } else if (cgActive && cgRtv == d.rtv && (z < 59940.0f || z > 59958.0f)) {
                const TexInfo& t0 = d.overlayTex;
                float sx = cgQuadW / 1280.0f;
                float sy = cgQuadH / 720.0f;
                float locMinX = (minX - cgOriginX) / sx;
                float locMinY = (minY - cgOriginY) / sy;
                float locQuadW = quadW / sx;
                float locQuadH = quadH / sy;
                const OverlaySig* matched = nullptr;
                float cgOffX = 0.0f, cgOffY = 0.0f;

                for (const auto& ov : kEventOverlays) {
                    if (ov.w == t0.width && ov.h == t0.height) {
                        if (ov.freePos) {
                            if (fabsf(locQuadW - (float)ov.w) < 6.0f && fabsf(locQuadH - (float)ov.h) < 6.0f) {
                                matched = &ov;
                                cgOffX = locMinX;
                                cgOffY = locMinY + cgYCam - minV * (float)ov.h;
                                break;
                            }
                        } else {
                            float estOffY = locMinY + cgYCam - minV * (float)ov.h;
                            if (fabsf(locMinX - (float)ov.offX) < 6.0f &&
                                fabsf(locQuadW - (float)ov.w) < 6.0f &&
                                fabsf(estOffY - (float)ov.offY) < 6.0f) {
                                matched = &ov;
                                cgOffX = (float)ov.offX;
                                cgOffY = (float)ov.offY;
                                break;
                            }
                        }
                    }
                }

                if (matched) {
                    float newX0 = cgOriginX + cgQuadW * 0.125f + (cgOffX * sx) * 0.75f;
                    float newX1 = cgOriginX + cgQuadW * 0.125f + ((cgOffX + (float)matched->w) * sx) * 0.75f;
                    float newY0 = cgOriginY + (cgOffY * sy) * 0.75f;
                    float newY1 = cgOriginY + ((cgOffY + (float)matched->h) * sy) * 0.75f;
                    float midX = (minX + maxX) * 0.5f;
                    float midY = (minY + maxY) * 0.5f;

                    for (uint32_t v : uniqVidx) {
                        float* p = getPos(v);
                        float* uv = getUvAt(v, d.lay.uv0Off);
                        bool isRight = (p[0] > midX);
                        bool isBottom = (p[1] > midY);
                        p[0] = isRight ? newX1 : newX0;
                        p[1] = isBottom ? newY1 : newY0;
                        uv[0] = isRight ? 1.0f : 0.0f;
                        uv[1] = isBottom ? 1.0f : 0.0f;
                    }
                    modified = true;
                    static ID3D11ShaderResourceView* s_lastExecOv = nullptr;
                    if (d.primSrv != s_lastExecOv) {
                        s_lastExecOv = d.primSrv;
                        DebugLog("[ExecPatchOv] %ux%u vbOff=%u cgPos=(%.0f,%.0f) -> (%.1f,%.1f)-(%.1f,%.1f)",
                            matched->w, matched->h, d.vbOffset, cgOffX, cgOffY, newX0, newY0, newX1, newY1);
                    }
                }
            }

            if (modified) {
                if (vbUsage == D3D11_USAGE_DEFAULT) {
                    D3D11_BOX box{ (UINT)patchStart, 0, 0, (UINT)(patchStart + patchBytes), 1, 1 };
                    m_real->UpdateSubresource(d.vb, 0, &box, slice.data(), 0, 0);
                } else if (vbUsage == D3D11_USAGE_DYNAMIC) {
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    if (SUCCEEDED(m_real->Map(d.vb, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped)) && mapped.pData) {
                        memcpy(static_cast<uint8_t*>(mapped.pData) + patchStart, slice.data(), patchBytes);
                        m_real->Unmap(d.vb, 0);
                    }
                }
                SrwGuard lk(g_stateMtx);
                auto vbit = g_buffers.find(d.vb);
                if (vbit != g_buffers.end() && patchStart + patchBytes <= vbit->second.data.size()) {
                    memcpy(vbit->second.data.data() + patchStart, slice.data(), patchBytes);
                }
            }
        }
    }

    bool TryInterceptDrawCommon(bool isIndexed, UINT count, UINT startLoc, INT baseVertex, const char* callName) {
        if (!GetConfig().enabled) return false;
        // Fast check on tracked PS SRVs (0 overhead for UI, text, character sprites)
        TexInfo slotTex[4];
        uint64_t slotGen[4] = {};
        int primSlot = -1;
        int secSlot = -1;
        bool isCandidateOverlay = false;

        {
            SrwGuard lk(g_stateMtx);
            for (int s = 0; s < 4; ++s) {
                if (psSrvs[s]) {
                    slotTex[s] = LookupSrvTexLocked(psSrvs[s], &slotGen[s]);
                    if (Is43SceneTex(slotTex[s])) {
                        if (primSlot < 0) primSlot = s;
                        else if (secSlot < 0) secSlot = s;
                    }
                }
            }
            if (primSlot < 0) {
                bool cgCtxActive = m_cgActive || (m_isDeferred && m_deferredCgRtv != nullptr);
                if (cgCtxActive && (count == 6 || count == 4) &&
                    slotTex[0].width > 0 && slotTex[0].width < 1276 && slotTex[0].width >= 150 && slotTex[0].height >= 150) {
                    isCandidateOverlay = true;
                }
            }
        }

        if (primSlot < 0 && !isCandidateOverlay) return false;
        if (count < 3 || count > kMaxRemapVerts) return false;

        // Query 100%-authoritative live D3D11 pipeline state directly from m_real
        LiveDrawState live;
        m_real->PSGetShaderResources(0, 4, live.srvs);
        m_real->IAGetInputLayout(&live.il);
        m_real->IAGetPrimitiveTopology(&live.topo);
        if (isIndexed) {
            m_real->IAGetIndexBuffer(&live.ib, &live.ibFmt, &live.ibOffset);
        }

        // Re-verify live InputLayout first, then scan live PS SRVs (only check slots > 0 when layout has TEXCOORD1!)
        primSlot = -1;
        secSlot = -1;
        LayoutOffsets lay;
        bool hasLayout = false;
        {
            SrwGuard lk(g_stateMtx);
            auto lit = g_layouts.find(live.il);
            if (lit != g_layouts.end()) {
                lay = lit->second;
                hasLayout = (lay.posOff >= 0 && lay.uv0Off >= 0 && lay.posSlot == lay.uv0Slot && lay.posSlot < 16);
            }
            int maxScanSlot = (hasLayout && lay.uv1Off >= 0) ? 4 : 1;
            for (int s = 0; s < maxScanSlot; ++s) {
                slotTex[s] = TexInfo{};
                slotGen[s] = 0;
                if (live.srvs[s]) {
                    slotTex[s] = LookupSrvTexLocked(live.srvs[s], &slotGen[s]);
                    if (Is43SceneTex(slotTex[s])) {
                        if (primSlot < 0) primSlot = s;
                        else if (secSlot < 0) secSlot = s;
                    }
                }
            }
        }

        if (primSlot < 0 && !isCandidateOverlay) return false;
        if (!hasLayout) return false;

        UINT vbSlot = lay.posSlot;
        m_real->IAGetVertexBuffers(vbSlot, 1, &live.vb, &live.vbStride, &live.vbOffset);

        bool isList = (live.topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        bool isStrip = (live.topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        if (!isList && !isStrip) return false;
        if (isList && (count % 3) != 0) return false;
        if (isStrip && count < 4) return false;

        if (!live.vb || live.vbStride < 20 || live.vbStride > kMaxStride) return false;
        if (isIndexed && !live.ib) return false;

        UINT nvp = 1;
        m_real->RSGetViewports(&nvp, &live.vp);
        D3D11_VIEWPORT curVp = (nvp > 0 && live.vp.Width >= 1.0f && live.vp.Height >= 1.0f) ? live.vp : vp0;
        if (curVp.Width < 320.0f || curVp.Height < 180.0f) return false;

        m_real->OMGetRenderTargets(1, &live.rtv, nullptr);
        ID3D11RenderTargetView* curRtv = live.rtv ? live.rtv : rtv0;
        TexInfo rt = LookupRtvTexSafe(curRtv);
        if (rt.width < 320 || rt.height < 180) return false;

        // --------------------------------------------------------------------
        // DeferredContext Path (Luca System uploads VB on ImmediateContext AFTER
        // recording DeferredContext draws, right before ExecuteCommandList!):
        //   -> Record draw for exact post-upload patching in ExecuteCommandList!
        //   -> Render decorative borders RIGHT HERE inside the command list so
        //      borders stay underneath Character Sprites, Date Badge & Textbox!
        // --------------------------------------------------------------------
        if (m_isDeferred && m_localBuffers.find(live.vb) == m_localBuffers.end()) {
            if (primSlot >= 0) {
                ID3D11ShaderResourceView* primSrv = live.srvs[primSlot];
                uint64_t primGen = slotGen[primSlot];
                bool suppressBorder = (GetTickCount64() < g_suppressBordersUntilMs.load());
                if (!suppressBorder) {
                    SrwGuard lk(g_stateMtx);
                    suppressBorder = (g_suppressBorderSrvs.find(primSrv) != g_suppressBorderSrvs.end());
                }
                if (!suppressBorder && !(m_borderDrawnThisPass && m_borderRtv == curRtv)) {
                    D3D11_VIEWPORT borderVp = Compute169BorderViewport(curVp);
                    g_frameLastSceneGen.store(primGen);
                    uint64_t commitGen = g_commitThemeGen.load();
                    uint64_t borderGen = (GetConfig().mode == BorderMode::AutoTheme && commitGen != 0 && primGen != commitGen) ? 0 : primGen;
                    g_borderRenderer.RenderBorders(m_real, primSrv, borderGen, 1.0f, borderVp);
                    m_borderDrawnThisPass = true;
                    m_borderRtv = curRtv;
                    m_borderSrv = primSrv;
                }

                PendingDraw pd;
                pd.isIndexed = isIndexed;
                pd.isOverlayCandidate = false;
                pd.count = count;
                pd.startLoc = startLoc;
                pd.baseVertex = baseVertex;
                pd.vbSlot = vbSlot;
                pd.vb = live.vb;
                pd.vbStride = live.vbStride;
                pd.vbOffset = live.vbOffset;
                pd.ib = live.ib;
                pd.ibFmt = live.ibFmt;
                pd.ibOffset = live.ibOffset;
                pd.lay = lay;
                pd.primSlot = primSlot;
                pd.secSlot = secSlot;
                pd.primSrv = primSrv;
                pd.primTex = slotTex[primSlot];
                pd.rtv = curRtv;
                pd.rtTex = rt;
                pd.vp = curVp;
                m_pendingDraws.push_back(pd);
                m_deferredCgRtv = curRtv;
                return false; // Let m_real record the original draw; ExecuteCommandList will patch its fresh VB slice!
            } else if (isCandidateOverlay && curRtv == m_deferredCgRtv) {
                PendingDraw pd;
                pd.isIndexed = isIndexed;
                pd.isOverlayCandidate = true;
                pd.count = count;
                pd.startLoc = startLoc;
                pd.baseVertex = baseVertex;
                pd.vbSlot = vbSlot;
                pd.vb = live.vb;
                pd.vbStride = live.vbStride;
                pd.vbOffset = live.vbOffset;
                pd.ib = live.ib;
                pd.ibFmt = live.ibFmt;
                pd.ibOffset = live.ibOffset;
                pd.lay = lay;
                pd.primSrv = live.srvs[0];
                pd.overlayTex = slotTex[0];
                pd.rtv = curRtv;
                pd.rtTex = rt;
                pd.vp = curVp;
                m_pendingDraws.push_back(pd);
                return false;
            }
            return false;
        }

        if (isCandidateOverlay && m_cgRtv != curRtv) return false;

        // ImmediateContext (or self-uploaded DeferredContext) direct remap path
        const UINT curStride = live.vbStride;
        m_scratchVerts.resize((size_t)count * curStride);
        {
            SrwGuard lk(g_stateMtx);
            const BufShadow* vbShd = nullptr;
            if (m_isDeferred) {
                auto lit = m_localBuffers.find(live.vb);
                if (lit != m_localBuffers.end() && !lit->second.data.empty()) vbShd = &lit->second;
            }
            if (!vbShd) {
                auto vbit = g_buffers.find(live.vb);
                if (vbit != g_buffers.end() && !vbit->second.data.empty()) vbShd = &vbit->second;
            }
            if (!vbShd) return false;
            const uint8_t* vbBytes = vbShd->data.data();
            size_t vbLen = vbShd->data.size();

            if (isIndexed) {
                const BufShadow* ibShd = nullptr;
                if (m_isDeferred) {
                    auto lit = m_localBuffers.find(live.ib);
                    if (lit != m_localBuffers.end() && !lit->second.data.empty()) ibShd = &lit->second;
                }
                if (!ibShd) {
                    auto ibit = g_buffers.find(live.ib);
                    if (ibit != g_buffers.end() && !ibit->second.data.empty()) ibShd = &ibit->second;
                }
                if (!ibShd) return false;
                size_t esz = (live.ibFmt == DXGI_FORMAT_R32_UINT) ? 4 : 2;
                const uint8_t* ibBytes = ibShd->data.data();
                size_t ibLen = ibShd->data.size();
                for (UINT i = 0; i < count; ++i) {
                    size_t ioff = live.ibOffset + (startLoc + i) * esz;
                    if (ioff + esz > ibLen) return false;
                    uint32_t idx = (esz == 4)
                        ? *reinterpret_cast<const uint32_t*>(ibBytes + ioff)
                        : *reinterpret_cast<const uint16_t*>(ibBytes + ioff);
                    int64_t vidx = (int64_t)idx + baseVertex;
                    if (vidx < 0) return false;
                    size_t voff = live.vbOffset + (size_t)vidx * curStride;
                    if (voff + curStride > vbLen) return false;
                    memcpy(m_scratchVerts.data() + (size_t)i * curStride, vbBytes + voff, curStride);
                }
            } else {
                for (UINT i = 0; i < count; ++i) {
                    size_t voff = live.vbOffset + (size_t)(startLoc + i) * curStride;
                    if (voff + curStride > vbLen) return false;
                    memcpy(m_scratchVerts.data() + (size_t)i * curStride, vbBytes + voff, curStride);
                }
            }
        }

        uint8_t* vbuf = m_scratchVerts.data();
        auto getPos = [&](UINT i) -> float* { return reinterpret_cast<float*>(vbuf + (size_t)i * curStride + lay.posOff); };
        auto getUvAt = [&](UINT i, int off) -> float* { return reinterpret_cast<float*>(vbuf + (size_t)i * curStride + off); };
        auto getAlpha = [&]() -> float {
            if (lay.color0Off < 0 || lay.color0Slot != vbSlot) return 1.0f;
            float maxA = 0.0f;
            for (UINT i = 0; i < count; ++i) {
                uint32_t rgba = *reinterpret_cast<const uint32_t*>(vbuf + (size_t)i * curStride + lay.color0Off);
                float a = ((rgba >> 24) & 0xFF) / 255.0f;
                if (a > maxA) maxA = a;
            }
            return maxA;
        };

        bool hasUv1InSlot = (lay.uv1Off >= 0 && lay.uv1Slot == vbSlot);
        int primUvOff = (primSlot > 0 && hasUv1InSlot) ? lay.uv1Off : lay.uv0Off;
        int secUvOff = (secSlot > 0 && hasUv1InSlot && primUvOff != lay.uv1Off) ? lay.uv1Off : -1;

        float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
        float minU = 1e9f, maxU = -1e9f, minV = 1e9f, maxV = -1e9f;
        for (UINT i = 0; i < count; ++i) {
            float* p = getPos(i);
            float* uv = getUvAt(i, primUvOff);
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return false;
            if (p[0] < minX) minX = p[0];
            if (p[0] > maxX) maxX = p[0];
            if (p[1] < minY) minY = p[1];
            if (p[1] > maxY) maxY = p[1];
            if (uv[0] < minU) minU = uv[0];
            if (uv[0] > maxU) maxU = uv[0];
            if (uv[1] < minV) minV = uv[1];
            if (uv[1] > maxV) maxV = uv[1];
        }
        float z = getPos(0)[2];
        float alpha = getAlpha();
        float quadW = maxX - minX;
        float quadH = maxY - minY;
        float du = maxU - minU;
        float dv = maxV - minV;

        // --------------------------------------------------------------------
        // Case 1: 4:3 Base CG or Daily 4:3 BG (1280x960) — including ALL transitions,
        //         fades, zoomed/shifted layers, mask_vs blinds/rule wipes, & offscreen RTs!
        // --------------------------------------------------------------------
        if (primSlot >= 0) {
            const TexInfo& tPrim = slotTex[primSlot];
            ID3D11ShaderResourceView* primSrv = live.srvs[primSlot];
            uint64_t primGen = slotGen[primSlot];
            bool hasRuleMask = hasUv1InSlot && ((live.srvs[1] != nullptr && secSlot < 0) || (primSlot > 0 && live.srvs[0] != nullptr));

            // Determine coordinate space: Virtual 1280x720 vs direct Viewport-Scaled pixel coords
            bool isVpNon1280 = (fabsf(curVp.Width - 1280.0f) > 8.0f || fabsf(curVp.Height - 720.0f) > 8.0f);
            bool isVirtual1280 = (fabsf(minX) < 4.0f && fabsf(maxX - 1280.0f) < 4.0f &&
                                  fabsf(minY) < 4.0f && fabsf(maxY - 720.0f) < 4.0f);
            bool isVpScaled169 = false;
            if (isVpNon1280 && !isVirtual1280 && quadW >= 316.0f && quadH >= 176.0f) {
                float aspect = quadW / quadH;
                bool is169 = (fabsf(aspect - (16.0f / 9.0f)) < 0.08f);
                bool coversVp =
                    (fabsf(quadW - curVp.Width) < 8.0f && quadH <= curVp.Height + 8.0f) ||
                    (fabsf(quadH - curVp.Height) < 8.0f && quadW <= curVp.Width + 8.0f);
                if (is169 && coversVp) {
                    isVpScaled169 = true;
                }
            }

            float canvasOriginX = isVpScaled169 ? minX : 0.0f;
            float canvasOriginY = isVpScaled169 ? minY : 0.0f;
            float canvasW = isVpScaled169 ? quadW : 1280.0f;
            float canvasH = isVpScaled169 ? quadH : 720.0f;

            D3D11_VIEWPORT borderVp = curVp;
            if (isVpScaled169) {
                borderVp.TopLeftX = curVp.TopLeftX + minX;
                borderVp.TopLeftY = curVp.TopLeftY + minY;
                borderVp.Width = quadW;
                borderVp.Height = quadH;
            }

            // Exclusion 1: CGGallery (z in [59940..59951]) -> preserve user's gallery mouse zoom, optional borders only
            if (z >= 59940.0f && z <= 59951.0f) {
                bool isGalleryVirtual = (fabsf(minX - 160.0f) < 3.0f && fabsf(maxX - 1120.0f) < 3.0f &&
                                         fabsf(minY) < 3.0f && fabsf(maxY - 720.0f) < 3.0f);
                bool isGalleryScaled = false;
                D3D11_VIEWPORT galBorderVp = curVp;
                if (!isGalleryVirtual && quadW >= 240.0f && quadH >= 180.0f) {
                    float full169W = quadH * (16.0f / 9.0f);
                    float expectedMargin = full169W * 0.125f;
                    if (fabsf((quadW / quadH) - (4.0f / 3.0f)) < 0.05f &&
                        fabsf(minX - expectedMargin) < 8.0f &&
                        fabsf(quadH - curVp.Height) < 8.0f) {
                        isGalleryScaled = true;
                        galBorderVp.TopLeftX = curVp.TopLeftX + (minX - expectedMargin);
                        galBorderVp.TopLeftY = curVp.TopLeftY + minY;
                        galBorderVp.Width = full169W;
                        galBorderVp.Height = quadH;
                    }
                }
                if (GetConfig().borderInGallery && (isGalleryVirtual || isGalleryScaled)) {
                    g_borderRenderer.RenderBorders(m_real, primSrv, primGen, alpha, galBorderVp);
                }
                return false;
            }

            // Exclusion 2: Save/Load & Gallery Thumbnails (small box packing most of the texture)
            bool isSmallBox = (quadW < canvasW * 0.40f && quadH < canvasH * 0.42f);
            bool isThumbnail = isSmallBox && ((du > 0.60f && dv > 0.45f) || (z >= 59952.0f && z <= 59959.0f));
            if (isThumbnail) {
                if (z < 59952.0f || z > 59959.0f) {
                    LogSkipped43("thumb", callName, count, primSlot, vbSlot, curStride, live.topo, primSrv, tPrim, rt, curVp, minX, maxX, minY, maxY, z, du, dv);
                }
                return false;
            }

            // Exclusion 3: Degenerate, absurdly huge, or completely off-canvas geometry
            if (quadW < 0.5f || quadH < 0.5f || quadW > canvasW * 8.0f || quadH > canvasH * 8.0f ||
                maxX <= canvasOriginX - canvasW || minX >= canvasOriginX + canvasW * 2.0f ||
                maxY <= canvasOriginY - canvasH || minY >= canvasOriginY + canvasH * 2.0f) {
                LogSkipped43("bounds", callName, count, primSlot, vbSlot, curStride, live.topo, primSrv, tPrim, rt, curVp, minX, maxX, minY, maxY, z, du, dv);
                return false;
            }

            // Exclusion 4: Already centered 4:3 full-height uncropped draw -> render borders only, don't double-shrink
            float winLeft = canvasOriginX + canvasW * 0.125f;
            float winRight = canvasOriginX + canvasW * 0.875f;
            bool isAlready43 = (fabsf(minX - winLeft) < 3.0f && fabsf(maxX - winRight) < 3.0f &&
                                fabsf(minY - canvasOriginY) < 3.0f && fabsf(maxY - (canvasOriginY + canvasH)) < 3.0f &&
                                dv >= 0.96f);
            if (isAlready43) {
                if (!(m_borderDrawnThisPass && m_borderRtv == curRtv && (m_borderSrv == primSrv || hasRuleMask))) {
                    g_borderRenderer.RenderBorders(m_real, primSrv, primGen, alpha, borderVp);
                    m_borderDrawnThisPass = true;
                    m_borderRtv = curRtv;
                    m_borderSrv = primSrv;
                }
                return false;
            }

            // Render borders underneath:
            // - Skip redundant border pass on multi-strip draws of same SRV OR masked blinds/wipe overlays
            //   drawn on top of an already-bordered base scene (prevents AutoTheme ping-pong & border flicker!).
            bool isFullLikeQuad = (quadW >= canvasW * 0.90f && quadH >= canvasH * 0.90f);
            bool skipRedundantBorder = (m_borderDrawnThisPass && m_borderRtv == curRtv) &&
                                       (hasRuleMask || (!isFullLikeQuad && m_borderSrv == primSrv));
            if (!skipRedundantBorder) {
                g_borderRenderer.RenderBorders(m_real, primSrv, primGen, alpha, borderVp);
                m_borderDrawnThisPass = true;
                m_borderRtv = curRtv;
                m_borderSrv = primSrv;
            }

            // Determine V-uncrop mode cleanly from physical pixel density
            float expectedSteamDv = (quadH / canvasH) * (720.0f / (float)tPrim.height);
            float yCamEst = minV * (float)tPrim.height - (minY - canvasOriginY) * (720.0f / canvasH);
            bool is1To1PixelDensity = (dv > 1e-5f && fabsf(dv - expectedSteamDv) < 0.045f &&
                                       yCamEst >= -28.0f && yCamEst <= 268.0f);
            bool isScreenClippedZoom = (!is1To1PixelDensity && isFullLikeQuad &&
                                        du > 0.05f && du < 0.96f && dv >= 0.10f && dv < 0.73f);

            float zoomVLo = 0.0f, zoomVHi = 1.0f;
            if (isScreenClippedZoom) {
                float dvTarget = std::min(1.0f, dv * (4.0f / 3.0f));
                float vc = 0.5f * (minV + maxV);
                zoomVLo = vc - 0.5f * dvTarget;
                zoomVHi = vc + 0.5f * dvTarget;
                if (zoomVLo < 0.0f) { zoomVHi = std::min(1.0f, zoomVHi - zoomVLo); zoomVLo = 0.0f; }
                if (zoomVHi > 1.0f) { zoomVLo = std::max(0.0f, zoomVLo - (zoomVHi - 1.0f)); zoomVHi = 1.0f; }
            }

            // Precompute secondary UV bounds if a second 1280x960 texture is also bound on TEXCOORD1
            float secMinV = 1e9f, secMaxV = -1e9f;
            if (secUvOff >= 0) {
                for (UINT i = 0; i < count; ++i) {
                    float v2 = getUvAt(i, secUvOff)[1];
                    if (v2 < secMinV) secMinV = v2;
                    if (v2 > secMaxV) secMaxV = v2;
                }
            }
            float secDv = secMaxV - secMinV;

            bool needScissor = false;
            for (UINT i = 0; i < count; ++i) {
                float* p = getPos(i);
                float origX = p[0];
                float origY = p[1];

                // Remap X cleanly into centered 4:3 window [winLeft .. winRight]
                float newX = winLeft + (origX - canvasOriginX) * 0.75f;
                p[0] = newX;
                if (newX < winLeft - 0.5f || newX > winRight + 0.5f) {
                    needScissor = true;
                }

                // Remap primary V
                float* uv = getUvAt(i, primUvOff);
                float nv = uv[1];
                if (is1To1PixelDensity) {
                    nv = (origY - canvasOriginY) / canvasH;
                } else if (isScreenClippedZoom && dv > 1e-5f) {
                    nv = zoomVLo + ((uv[1] - minV) / dv) * (zoomVHi - zoomVLo);
                } else if (dv >= 0.45f && quadH >= canvasH * 0.85f) {
                    nv = (uv[1] - minV) / dv;
                } else if (yCamEst >= -28.0f && yCamEst <= 268.0f) {
                    nv = (origY - canvasOriginY) / canvasH;
                } else {
                    nv = (uv[1] - 0.125f) / 0.75f;
                }
                uv[1] = std::max(0.0f, std::min(1.0f, nv));

                // Remap secondary 1280x960 V if dual-scene crossfade shader uses TEXCOORD1
                if (secUvOff >= 0) {
                    float* uv2 = getUvAt(i, secUvOff);
                    float nv2 = is1To1PixelDensity
                        ? ((origY - canvasOriginY) / canvasH)
                        : ((secDv > 0.45f) ? ((uv2[1] - secMinV) / secDv) : ((origY - canvasOriginY) / canvasH));
                    uv2[1] = std::max(0.0f, std::min(1.0f, nv2));
                }
            }

            // Compute exact 4:3 window pixel scissor rect so zoomed/shaken/shifted transitions NEVER bleed over borders!
            D3D11_RECT scRect{};
            scRect.left   = (LONG)floorf(borderVp.TopLeftX + borderVp.Width * 0.125f + 0.5f);
            scRect.right  = (LONG)floorf(borderVp.TopLeftX + borderVp.Width * 0.875f + 0.5f);
            scRect.top    = (LONG)floorf(borderVp.TopLeftY);
            scRect.bottom = (LONG)floorf(borderVp.TopLeftY + borderVp.Height + 0.5f);

            DrawRemappedVerts(vbSlot, live.vb, live.vbStride, live.vbOffset, vbuf, count, curStride, needScissor, scRect);

            if (isFullLikeQuad) {
                m_cgActive = true;
                m_cgRtv = curRtv;
                m_cgYCam = minV * (float)tPrim.height;
                m_cgTexH = (float)tPrim.height;
                m_cgOriginX = canvasOriginX;
                m_cgOriginY = canvasOriginY;
                m_cgQuadW = canvasW;
                m_cgQuadH = canvasH;
            }

            static ID3D11ShaderResourceView* s_lastLoggedCg = nullptr;
            static BorderMode s_lastLoggedMode = BorderMode::Count;
            static UINT s_lastStride = 0;
            static bool s_lastMask = false;
            if (primSrv != s_lastLoggedCg || GetConfig().mode != s_lastLoggedMode || curStride != s_lastStride || hasRuleMask != s_lastMask) {
                s_lastLoggedCg = primSrv;
                s_lastLoggedMode = GetConfig().mode;
                s_lastStride = curStride;
                s_lastMask = hasRuleMask;
                DebugLog("[Remap43] %s cnt=%u pslot=%d vbslot=%u stride=%u mask=%d srv=%p %ux%u rt=%ux%u q=(%.0f..%.0f,%.0f..%.0f) z=%.1f dv=%.3f 1to1=%d sc=%d a=%.2f mode=%s",
                    callName, count, primSlot, vbSlot, curStride, (int)hasRuleMask, primSrv, tPrim.width, tPrim.height, rt.width, rt.height,
                    minX, maxX, minY, maxY, z, dv, (int)is1To1PixelDensity, (int)needScissor, alpha, BorderModeName(GetConfig().mode));
            }
            return true;
        }

        // --------------------------------------------------------------------
        // Case 2: Differential Expression Overlay immediately following a remapped 4:3 CG!
        // --------------------------------------------------------------------
        if (isCandidateOverlay && m_cgActive && m_cgRtv == curRtv && (z < 59940.0f || z > 59958.0f)) {
            const TexInfo& t0 = slotTex[0];
            float sx = m_cgQuadW / 1280.0f;
            float sy = m_cgQuadH / 720.0f;
            float locMinX = (minX - m_cgOriginX) / sx;
            float locMinY = (minY - m_cgOriginY) / sy;
            float locQuadW = quadW / sx;
            float locQuadH = quadH / sy;
            const OverlaySig* matched = nullptr;
            float cgOffX = 0.0f, cgOffY = 0.0f;

            for (const auto& ov : kEventOverlays) {
                if (ov.w == t0.width && ov.h == t0.height) {
                    if (ov.freePos) {
                        if (fabsf(locQuadW - (float)ov.w) < 6.0f && fabsf(locQuadH - (float)ov.h) < 6.0f) {
                            matched = &ov;
                            cgOffX = locMinX;
                            cgOffY = locMinY + m_cgYCam - minV * (float)ov.h;
                            break;
                        }
                    } else {
                        float estOffY = locMinY + m_cgYCam - minV * (float)ov.h;
                        if (fabsf(locMinX - (float)ov.offX) < 6.0f &&
                            fabsf(locQuadW - (float)ov.w) < 6.0f &&
                            fabsf(estOffY - (float)ov.offY) < 6.0f)
                        {
                            matched = &ov;
                            cgOffX = (float)ov.offX;
                            cgOffY = (float)ov.offY;
                            break;
                        }
                    }
                }
            }

            if (matched) {
                float newX0 = m_cgOriginX + m_cgQuadW * 0.125f + (cgOffX * sx) * 0.75f;
                float newX1 = m_cgOriginX + m_cgQuadW * 0.125f + ((cgOffX + (float)matched->w) * sx) * 0.75f;
                float newY0 = m_cgOriginY + (cgOffY * sy) * 0.75f;
                float newY1 = m_cgOriginY + ((cgOffY + (float)matched->h) * sy) * 0.75f;
                float midX = (minX + maxX) * 0.5f;
                float midY = (minY + maxY) * 0.5f;

                for (UINT i = 0; i < count; ++i) {
                    float* p = getPos(i);
                    float* uv = getUvAt(i, lay.uv0Off);
                    bool isRight = (p[0] > midX);
                    bool isBottom = (p[1] > midY);
                    p[0] = isRight ? newX1 : newX0;
                    p[1] = isBottom ? newY1 : newY0;
                    uv[0] = isRight ? 1.0f : 0.0f;
                    uv[1] = isBottom ? 1.0f : 0.0f;
                }

                D3D11_RECT dummySc{};
                DrawRemappedVerts(vbSlot, live.vb, live.vbStride, live.vbOffset, vbuf, count, curStride, false, dummySc);
                static ID3D11ShaderResourceView* s_lastLoggedOv = nullptr;
                if (live.srvs[0] != s_lastLoggedOv) {
                    s_lastLoggedOv = live.srvs[0];
                    DebugLog("[RemapOverlay] %ux%u cgPos=(%.0f,%.0f) -> (%.1f,%.1f)-(%.1f,%.1f)",
                        matched->w, matched->h, cgOffX, cgOffY, newX0, newY0, newX1, newY1);
                }
                return true;
            }
        }

        return false;
    }

    // Tracked D3D11Context overrides
    void STDMETHODCALLTYPE PSSetShaderResources(UINT StartSlot, UINT NumViews, ID3D11ShaderResourceView *const *ppShaderResourceViews) override {
        for (UINT i = 0; i < NumViews; ++i) {
            if (StartSlot + i < 8) psSrvs[StartSlot + i] = ppShaderResourceViews ? ppShaderResourceViews[i] : nullptr;
        }
        m_real->PSSetShaderResources(StartSlot, NumViews, ppShaderResourceViews);
    }
    void STDMETHODCALLTYPE IASetInputLayout(ID3D11InputLayout *pInputLayout) override {
        inputLayout = pInputLayout;
        m_real->IASetInputLayout(pInputLayout);
    }
    void STDMETHODCALLTYPE IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY Topology) override {
        topology = Topology;
        m_real->IASetPrimitiveTopology(Topology);
    }
    void STDMETHODCALLTYPE IASetVertexBuffers(UINT StartSlot, UINT NumBuffers, ID3D11Buffer *const *ppVertexBuffers, const UINT *pStrides, const UINT *pOffsets) override {
        for (UINT i = 0; i < NumBuffers; ++i) {
            UINT s = StartSlot + i;
            if (s < 16) {
                vbSlots[s] = ppVertexBuffers ? ppVertexBuffers[i] : nullptr;
                vbStrides[s] = pStrides ? pStrides[i] : 0;
                vbOffsets[s] = pOffsets ? pOffsets[i] : 0;
            }
        }
        m_real->IASetVertexBuffers(StartSlot, NumBuffers, ppVertexBuffers, pStrides, pOffsets);
    }
    void STDMETHODCALLTYPE IASetIndexBuffer(ID3D11Buffer *pIndexBuffer, DXGI_FORMAT Format, UINT Offset) override {
        ib = pIndexBuffer; ibFormat = Format; ibOffset = Offset;
        m_real->IASetIndexBuffer(pIndexBuffer, Format, Offset);
    }
    void STDMETHODCALLTYPE OMSetRenderTargets(UINT NumViews, ID3D11RenderTargetView *const *ppRenderTargetViews, ID3D11DepthStencilView *pDepthStencilView) override {
        ID3D11RenderTargetView* newRtv = (NumViews > 0 && ppRenderTargetViews) ? ppRenderTargetViews[0] : nullptr;
        if (newRtv != rtv0) {
            rtv0 = newRtv;
            ResetPassFlags();
        }
        m_real->OMSetRenderTargets(NumViews, ppRenderTargetViews, pDepthStencilView);
    }
    void STDMETHODCALLTYPE OMSetRenderTargetsAndUnorderedAccessViews(
        UINT NumRTVs, ID3D11RenderTargetView *const *ppRenderTargetViews, ID3D11DepthStencilView *pDepthStencilView,
        UINT UAVStartSlot, UINT NumUAVs, ID3D11UnorderedAccessView *const *ppUnorderedAccessViews, const UINT *pUAVInitialCounts) override {
        if (NumRTVs != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) {
            ID3D11RenderTargetView* newRtv = (NumRTVs > 0 && ppRenderTargetViews) ? ppRenderTargetViews[0] : nullptr;
            if (newRtv != rtv0) {
                rtv0 = newRtv;
                ResetPassFlags();
            }
        }
        m_real->OMSetRenderTargetsAndUnorderedAccessViews(NumRTVs, ppRenderTargetViews, pDepthStencilView, UAVStartSlot, NumUAVs, ppUnorderedAccessViews, pUAVInitialCounts);
    }
    void STDMETHODCALLTYPE ClearRenderTargetView(ID3D11RenderTargetView *pRenderTargetView, const FLOAT ColorRGBA[4]) override {
        if (pRenderTargetView == rtv0 || pRenderTargetView == m_borderRtv) {
            ResetPassFlags();
        }
        m_real->ClearRenderTargetView(pRenderTargetView, ColorRGBA);
    }
    void STDMETHODCALLTYPE RSSetViewports(UINT NumViewports, const D3D11_VIEWPORT *pViewports) override {
        if (NumViewports > 0 && pViewports) vp0 = pViewports[0];
        m_real->RSSetViewports(NumViewports, pViewports);
    }
    HRESULT STDMETHODCALLTYPE Map(ID3D11Resource *pResource, UINT Subresource, D3D11_MAP MapType, UINT MapFlags, D3D11_MAPPED_SUBRESOURCE *pMappedResource) override {
        HRESULT hr = m_real->Map(pResource, Subresource, MapType, MapFlags, pMappedResource);
        if (SUCCEEDED(hr) && pResource && pMappedResource && pMappedResource->pData) {
            ID3D11Buffer* buf = reinterpret_cast<ID3D11Buffer*>(pResource);
            SrwGuard lk(g_stateMtx);
            auto it = g_buffers.find(buf);
            if (it != g_buffers.end()) {
                if (m_isDeferred) {
                    auto& loc = m_localBuffers[buf];
                    if (loc.data.empty()) {
                        loc.byteWidth = it->second.byteWidth;
                        loc.bindFlags = it->second.bindFlags;
                        loc.usage = it->second.usage;
                        loc.data.resize(it->second.byteWidth, 0);
                    }
                    loc.mappedPtr = pMappedResource->pData;
                } else {
                    it->second.mappedPtr = pMappedResource->pData;
                }
            }
        }
        return hr;
    }
    void STDMETHODCALLTYPE Unmap(ID3D11Resource *pResource, UINT Subresource) override {
        if (pResource) {
            ID3D11Buffer* buf = reinterpret_cast<ID3D11Buffer*>(pResource);
            if (m_isDeferred) {
                auto lit = m_localBuffers.find(buf);
                if (lit != m_localBuffers.end() && lit->second.mappedPtr && !lit->second.data.empty()) {
                    if (lit->second.byteWidth <= 16 * 1024 * 1024) {
                        memcpy(lit->second.data.data(), lit->second.mappedPtr, lit->second.data.size());
                    }
                    lit->second.mappedPtr = nullptr;
                }
            } else {
                SrwGuard lk(g_stateMtx);
                auto it = g_buffers.find(buf);
                if (it != g_buffers.end() && it->second.mappedPtr && !it->second.data.empty()) {
                    if (it->second.byteWidth <= 16 * 1024 * 1024) {
                        memcpy(it->second.data.data(), it->second.mappedPtr, it->second.data.size());
                    }
                    it->second.mappedPtr = nullptr;
                }
            }
        }
        m_real->Unmap(pResource, Subresource);
    }
    void STDMETHODCALLTYPE UpdateSubresource(ID3D11Resource *pDstResource, UINT DstSubresource, const D3D11_BOX *pDstBox, const void *pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch) override {
        if (pDstResource && pSrcData) {
            ID3D11Buffer* buf = reinterpret_cast<ID3D11Buffer*>(pDstResource);
            SrwGuard lk(g_stateMtx);
            auto it = g_buffers.find(buf);
            if (it != g_buffers.end() && !it->second.data.empty()) {
                BufShadow* target = &it->second;
                if (m_isDeferred) {
                    auto& loc = m_localBuffers[buf];
                    if (loc.data.empty()) {
                        loc.byteWidth = it->second.byteWidth;
                        loc.bindFlags = it->second.bindFlags;
                        loc.usage = it->second.usage;
                        loc.data = it->second.data;
                    }
                    target = &loc;
                }
                if (!pDstBox) {
                    memcpy(target->data.data(), pSrcData, target->data.size());
                } else if (pDstBox->right > pDstBox->left && pDstBox->right <= target->data.size()) {
                    memcpy(target->data.data() + pDstBox->left, pSrcData, pDstBox->right - pDstBox->left);
                }
            }
        }
        m_real->UpdateSubresource(pDstResource, DstSubresource, pDstBox, pSrcData, SrcRowPitch, SrcDepthPitch);
    }
    void STDMETHODCALLTYPE DrawIndexed(UINT IndexCount, UINT StartIndexLocation, INT BaseVertexLocation) override {
        if (TryInterceptDrawCommon(true, IndexCount, StartIndexLocation, BaseVertexLocation, "DrawIdx")) {
            return;
        }
        m_real->DrawIndexed(IndexCount, StartIndexLocation, BaseVertexLocation);
    }
    void STDMETHODCALLTYPE Draw(UINT VertexCount, UINT StartVertexLocation) override {
        if (TryInterceptDrawCommon(false, VertexCount, StartVertexLocation, 0, "Draw")) {
            return;
        }
        m_real->Draw(VertexCount, StartVertexLocation);
    }
    void STDMETHODCALLTYPE DrawIndexedInstanced(UINT IndexCountPerInstance, UINT InstanceCount, UINT StartIndexLocation, INT BaseVertexLocation, UINT StartInstanceLocation) override {
        if (InstanceCount == 1 && StartInstanceLocation == 0 &&
            TryInterceptDrawCommon(true, IndexCountPerInstance, StartIndexLocation, BaseVertexLocation, "DrawIdxInst")) {
            return;
        }
        m_real->DrawIndexedInstanced(IndexCountPerInstance, InstanceCount, StartIndexLocation, BaseVertexLocation, StartInstanceLocation);
    }
    void STDMETHODCALLTYPE DrawInstanced(UINT VertexCountPerInstance, UINT InstanceCount, UINT StartVertexLocation, UINT StartInstanceLocation) override {
        if (InstanceCount == 1 && StartInstanceLocation == 0 &&
            TryInterceptDrawCommon(false, VertexCountPerInstance, StartVertexLocation, 0, "DrawInst")) {
            return;
        }
        m_real->DrawInstanced(VertexCountPerInstance, InstanceCount, StartVertexLocation, StartInstanceLocation);
    }
    void STDMETHODCALLTYPE CopySubresourceRegion(ID3D11Resource *pDstResource, UINT DstSubresource, UINT DstX, UINT DstY, UINT DstZ, ID3D11Resource *pSrcResource, UINT SrcSubresource, const D3D11_BOX *pSrcBox) override {
        if (pDstResource && pSrcResource) {
            SrwGuard lk(g_stateMtx);
            auto db = g_buffers.find(reinterpret_cast<ID3D11Buffer*>(pDstResource));
            auto sb = g_buffers.find(reinterpret_cast<ID3D11Buffer*>(pSrcResource));
            if (db != g_buffers.end() && sb != g_buffers.end() && !db->second.data.empty() && !sb->second.data.empty()) {
                size_t srcOff = pSrcBox ? pSrcBox->left : 0;
                size_t copyLen = pSrcBox ? (pSrcBox->right > pSrcBox->left ? pSrcBox->right - pSrcBox->left : 0) : sb->second.data.size();
                if (srcOff + copyLen <= sb->second.data.size() && DstX + copyLen <= db->second.data.size()) {
                    memcpy(db->second.data.data() + DstX, sb->second.data.data() + srcOff, copyLen);
                }
            }
        }
        m_real->CopySubresourceRegion(pDstResource, DstSubresource, DstX, DstY, DstZ, pSrcResource, SrcSubresource, pSrcBox);
    }
    void STDMETHODCALLTYPE CopyResource(ID3D11Resource *pDstResource, ID3D11Resource *pSrcResource) override {
        if (pDstResource && pSrcResource) {
            SrwGuard lk(g_stateMtx);
            auto db = g_buffers.find(reinterpret_cast<ID3D11Buffer*>(pDstResource));
            auto sb = g_buffers.find(reinterpret_cast<ID3D11Buffer*>(pSrcResource));
            if (db != g_buffers.end() && sb != g_buffers.end() && db->second.data.size() == sb->second.data.size() && !db->second.data.empty()) {
                memcpy(db->second.data.data(), sb->second.data.data(), db->second.data.size());
            }
        }
        m_real->CopyResource(pDstResource, pSrcResource);
    }
    void STDMETHODCALLTYPE ExecuteCommandList(ID3D11CommandList *pCommandList, WINBOOL RestoreContextState) override {
        if (pCommandList && !m_isDeferred) {
            std::vector<PendingDraw> draws;
            {
                SrwGuard lk(g_stateMtx);
                auto it = g_cmdListDraws.find(pCommandList);
                if (it != g_cmdListDraws.end()) {
                    draws = std::move(it->second);
                    g_cmdListDraws.erase(it);
                }
            }
            if (!draws.empty()) {
                PatchPendingDrawsForCommandList(draws);
            }
        }
        m_real->ExecuteCommandList(pCommandList, RestoreContextState);
        if (!RestoreContextState) ResetTrackedState();
    }
    void STDMETHODCALLTYPE ClearState() override {
        ResetTrackedState();
        m_real->ClearState();
    }
    HRESULT STDMETHODCALLTYPE FinishCommandList(WINBOOL RestoreDeferredContextState, ID3D11CommandList **ppCommandList) override {
        HRESULT hr = m_real->FinishCommandList(RestoreDeferredContextState, ppCommandList);
        if (SUCCEEDED(hr) && ppCommandList && *ppCommandList && !m_pendingDraws.empty()) {
            SrwGuard lk(g_stateMtx);
            if (g_cmdListDraws.size() > 128) g_cmdListDraws.clear();
            g_cmdListDraws[*ppCommandList] = std::move(m_pendingDraws);
        }
        m_pendingDraws.clear();
        m_localBuffers.clear();
        if (!RestoreDeferredContextState) ResetTrackedState();
        else ResetPassFlags();
        return hr;
    }
};

// ============================================================================
// Device & SwapChain VTable Hooks
// ============================================================================
using PFN_CreateTexture2D = HRESULT(WINAPI*)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);
using PFN_CreateSRV = HRESULT(WINAPI*)(ID3D11Device*, ID3D11Resource*, const D3D11_SHADER_RESOURCE_VIEW_DESC*, ID3D11ShaderResourceView**);
using PFN_CreateRTV = HRESULT(WINAPI*)(ID3D11Device*, ID3D11Resource*, const D3D11_RENDER_TARGET_VIEW_DESC*, ID3D11RenderTargetView**);
using PFN_CreateInputLayout = HRESULT(WINAPI*)(ID3D11Device*, const D3D11_INPUT_ELEMENT_DESC*, UINT, const void*, SIZE_T, ID3D11InputLayout**);
using PFN_CreateDeferredContext = HRESULT(WINAPI*)(ID3D11Device*, UINT, ID3D11DeviceContext**);
using PFN_GetImmediateContext = void(WINAPI*)(ID3D11Device*, ID3D11DeviceContext**);
using PFN_CreateSwapChain = HRESULT(WINAPI*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using PFN_Present = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
using PFN_ResizeBuffers = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

static PFN_CreateTexture2D o_CreateTexture2D = nullptr;
static PFN_CreateSRV o_CreateSRV = nullptr;
static PFN_CreateRTV o_CreateRTV = nullptr;
static PFN_CreateInputLayout o_CreateInputLayout = nullptr;
static PFN_CreateDeferredContext o_CreateDeferredContext = nullptr;
static PFN_GetImmediateContext o_GetImmediateContext = nullptr;
static PFN_CreateSwapChain o_CreateSwapChain = nullptr;
static PFN_Present o_Present = nullptr;
static PFN_ResizeBuffers o_ResizeBuffers = nullptr;

static HRESULT WINAPI hk_CreateBuffer(ID3D11Device* dev, const D3D11_BUFFER_DESC* desc, const D3D11_SUBRESOURCE_DATA* init, ID3D11Buffer** out) {
    HRESULT hr = o_CreateBuffer(dev, desc, init, out);
    if (!g_inInternalCreate && SUCCEEDED(hr) && desc && out && *out) {
        bool want = (((desc->BindFlags & (D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER)) != 0) && desc->ByteWidth <= 16 * 1024 * 1024)
                 || (desc->Usage == D3D11_USAGE_STAGING && desc->ByteWidth <= 4 * 1024 * 1024);
        if (want && desc->ByteWidth > 0) {
            SrwGuard lk(g_stateMtx);
            BufShadow bs;
            bs.byteWidth = desc->ByteWidth;
            bs.bindFlags = desc->BindFlags;
            bs.usage = desc->Usage;
            bs.data.resize(desc->ByteWidth, 0);
            if (init && init->pSysMem) memcpy(bs.data.data(), init->pSysMem, desc->ByteWidth);
            g_buffers[*out] = std::move(bs);
        }
    }
    return hr;
}

static HRESULT WINAPI hk_CreateTexture2D(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC* desc, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture2D** out) {
    HRESULT hr = o_CreateTexture2D(dev, desc, init, out);
    if (!g_inInternalCreate && SUCCEEDED(hr) && desc && out && *out) {
        SrwGuard lk(g_stateMtx);
        g_textures[*out] = TexInfo{desc->Width, desc->Height, desc->Format, desc->BindFlags};
    }
    return hr;
}

static HRESULT WINAPI hk_CreateSRV(ID3D11Device* dev, ID3D11Resource* res, const D3D11_SHADER_RESOURCE_VIEW_DESC* desc, ID3D11ShaderResourceView** out) {
    HRESULT hr = o_CreateSRV(dev, res, desc, out);
    if (!g_inInternalCreate && SUCCEEDED(hr) && res && out && *out) {
        SrwGuard lk(g_stateMtx);
        g_srvToRes[*out] = SrvEntry{res, g_nextSrvGen.fetch_add(1)};
    }
    return hr;
}

static HRESULT WINAPI hk_CreateRTV(ID3D11Device* dev, ID3D11Resource* res, const D3D11_RENDER_TARGET_VIEW_DESC* desc, ID3D11RenderTargetView** out) {
    HRESULT hr = o_CreateRTV(dev, res, desc, out);
    if (!g_inInternalCreate && SUCCEEDED(hr) && res && out && *out) {
        RecordResourceTexInfo(res);
        SrwGuard lk(g_stateMtx);
        g_rtvToRes[*out] = res;
    }
    return hr;
}

static HRESULT WINAPI hk_CreateInputLayout(ID3D11Device* dev, const D3D11_INPUT_ELEMENT_DESC* elems, UINT num, const void* bc, SIZE_T bcLen, ID3D11InputLayout** out) {
    HRESULT hr = o_CreateInputLayout(dev, elems, num, bc, bcLen, out);
    if (!g_inInternalCreate && SUCCEEDED(hr) && elems && out && *out) {
        LayoutOffsets lay;
        UINT runningOff[16] = {};
        for (UINT i = 0; i < num; ++i) {
            UINT slot = (elems[i].InputSlot < 16) ? elems[i].InputSlot : 0;
            UINT off = (elems[i].AlignedByteOffset == D3D11_APPEND_ALIGNED_ELEMENT)
                ? runningOff[slot] : elems[i].AlignedByteOffset;
            if (_stricmp(elems[i].SemanticName, "POSITION") == 0 && elems[i].SemanticIndex == 0) {
                lay.posOff = (int)off;
                lay.posSlot = slot;
            } else if (_stricmp(elems[i].SemanticName, "TEXCOORD") == 0 && elems[i].SemanticIndex == 0) {
                lay.uv0Off = (int)off;
                lay.uv0Slot = slot;
            } else if (_stricmp(elems[i].SemanticName, "TEXCOORD") == 0 && elems[i].SemanticIndex == 1) {
                lay.uv1Off = (int)off;
                lay.uv1Slot = slot;
            } else if (_stricmp(elems[i].SemanticName, "COLOR") == 0 && elems[i].SemanticIndex == 0 &&
                       (elems[i].Format == DXGI_FORMAT_R8G8B8A8_UNORM || elems[i].Format == DXGI_FORMAT_B8G8R8A8_UNORM)) {
                lay.color0Off = (int)off;
                lay.color0Slot = slot;
            }
            UINT sz = 4;
            if (elems[i].Format == DXGI_FORMAT_R32G32_FLOAT ||
                elems[i].Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
                elems[i].Format == DXGI_FORMAT_R16G16B16A16_UNORM) sz = 8;
            else if (elems[i].Format == DXGI_FORMAT_R32G32B32_FLOAT) sz = 12;
            else if (elems[i].Format == DXGI_FORMAT_R32G32B32A32_FLOAT) sz = 16;
            runningOff[slot] = off + sz;
        }
        SrwGuard lk(g_stateMtx);
        g_layouts[*out] = lay;
        if (GetConfig().debugLog) {
            static uint64_t s_seenSig[32] = {};
            static int s_seenCnt = 0;
            uint64_t sig = ((uint64_t)(num & 0xF))
                         | ((uint64_t)((lay.posOff + 2) & 0xFF) << 4)
                         | ((uint64_t)(lay.posSlot & 0xF) << 12)
                         | ((uint64_t)((lay.uv0Off + 2) & 0xFF) << 16)
                         | ((uint64_t)(lay.uv0Slot & 0xF) << 24)
                         | ((uint64_t)((lay.uv1Off + 2) & 0xFF) << 28)
                         | ((uint64_t)(lay.uv1Slot & 0xF) << 36)
                         | ((uint64_t)((lay.color0Off + 2) & 0xFF) << 40);
            bool seen = false;
            for (int k = 0; k < s_seenCnt; ++k) if (s_seenSig[k] == sig) { seen = true; break; }
            if (!seen && s_seenCnt < 32) {
                s_seenSig[s_seenCnt++] = sig;
                DebugLog("[CreateIL] num=%u pos=%d(s%u) uv0=%d(s%u) uv1=%d(s%u) col0=%d(s%u)",
                    num, lay.posOff, lay.posSlot, lay.uv0Off, lay.uv0Slot, lay.uv1Off, lay.uv1Slot, lay.color0Off, lay.color0Slot);
            }
        }
    }
    return hr;
}

static HRESULT WINAPI hk_CreateDeferredContext(ID3D11Device* dev, UINT flags, ID3D11DeviceContext** out) {
    ID3D11DeviceContext* realDef = nullptr;
    HRESULT hr = o_CreateDeferredContext(dev, flags, &realDef);
    if (SUCCEEDED(hr) && realDef && out) {
        *out = new CgHookContext(realDef, true);
    } else if (out) {
        *out = realDef;
    }
    return hr;
}

static void WINAPI hk_GetImmediateContext(ID3D11Device* dev, ID3D11DeviceContext** out) {
    if (!out) return;
    if (g_wrappedImm) {
        g_wrappedImm->AddRef();
        *out = g_wrappedImm;
        return;
    }
    ID3D11DeviceContext* realCtx = nullptr;
    o_GetImmediateContext(dev, &realCtx);
    if (realCtx) {
        g_realImmCtx = realCtx;
        EnsureDeviceResources(dev, realCtx);
        g_wrappedImm = new CgHookContext(realCtx, false);
        *out = g_wrappedImm;
    } else {
        *out = nullptr;
    }
}

static void PollHotkeys() {
    auto& cfg = GetConfig();
    static bool wasToggle = false, wasMode = false, wasFrame = false, wasReload = false, wasAutoTheme = false;

    // React whenever ANY window belonging to this game process is focused (works across fullscreen/windowed HWND changes!)
    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    if (!fg || fgPid != GetCurrentProcessId()) {
        wasToggle = wasMode = wasFrame = wasReload = wasAutoTheme = false;
        return;
    }

    auto pressed = [](int vk, bool& prev) -> bool {
        bool now = (vk > 0) && ((GetAsyncKeyState(vk) & 0x8000) != 0);
        bool edge = now && !prev;
        prev = now;
        return edge;
    };

    if (pressed(cfg.keyToggleMod, wasToggle)) {
        cfg.enabled = !cfg.enabled;
        Config_Save();
        ShowTitleToast(cfg.enabled ? (std::wstring(L"4:3 CG 已开启 - ") + BorderModeNameW(cfg.mode)) : L"已切回原版 16:9 模式");
        DebugLog("[Hotkey] ToggleMod -> %d", (int)cfg.enabled);
    }
    if (pressed(cfg.keyToggleAutoTheme, wasAutoTheme)) {
        cfg.enabled = true;
        if (cfg.mode != BorderMode::AutoTheme) {
            cfg.prevManualMode = cfg.mode;
            cfg.mode = BorderMode::AutoTheme;
            Config_Save();
            ShowTitleToast(std::wstring(L"已开启：场景自动匹配边框 [") + SceneThemeNameW(g_borderRenderer.GetActiveTheme()) + L"]");
        } else {
            cfg.mode = (cfg.prevManualMode != BorderMode::AutoTheme) ? cfg.prevManualMode : BorderMode::Hybrid;
            Config_Save();
            ShowTitleToast(std::wstring(L"已切回手动模式 - ") + BorderModeNameW(cfg.mode));
        }
        DebugLog("[Hotkey] ToggleAutoTheme -> %s", BorderModeName(cfg.mode));
    }
    if (pressed(cfg.keyCycleMode, wasMode)) {
        cfg.enabled = true;
        int next = ((int)cfg.mode + 1) % (int)BorderMode::Count;
        cfg.mode = static_cast<BorderMode>(next);
        if (cfg.mode != BorderMode::AutoTheme) cfg.prevManualMode = cfg.mode;
        Config_Save();
        std::wstring hint = BorderModeNameW(cfg.mode);
        if (cfg.mode == BorderMode::AutoTheme) {
            hint += L" [" + std::wstring(SceneThemeNameW(g_borderRenderer.GetActiveTheme())) + L"]";
        } else if (cfg.mode == BorderMode::FrameImage && !cfg.frameFiles.empty()) {
            hint += L" [" + cfg.frameFiles[cfg.frameIndex % cfg.frameFiles.size()] + L"]";
        } else if (cfg.mode == BorderMode::Hybrid && !cfg.overlayFiles.empty()) {
            hint += L" [" + cfg.overlayFiles[cfg.overlayIndex % cfg.overlayFiles.size()] + L"]";
        }
        ShowTitleToast(hint);
        DebugLog("[Hotkey] CycleMode -> %s", BorderModeName(cfg.mode));
    }
    if (pressed(cfg.keyCycleFrame, wasFrame)) {
        cfg.enabled = true;
        if (cfg.mode == BorderMode::Hybrid) {
            if (cfg.overlayFiles.empty()) Config_ScanFrames();
            if (!cfg.overlayFiles.empty()) {
                cfg.overlayIndex = (cfg.overlayIndex + 1) % (int)cfg.overlayFiles.size();
                cfg.overlayFile = cfg.overlayFiles[cfg.overlayIndex];
                Config_Save();
                g_borderRenderer.RequestOverlaySwitch();
                ShowTitleToast(L"复古边框样式: " + cfg.overlayFile);
                DebugLog("[Hotkey] CycleOverlay -> idx=%d", cfg.overlayIndex);
            }
        } else {
            if (cfg.frameFiles.empty()) Config_ScanFrames();
            if (!cfg.frameFiles.empty()) {
                if (cfg.mode != BorderMode::FrameImage) {
                    cfg.mode = BorderMode::FrameImage;
                    cfg.prevManualMode = BorderMode::FrameImage;
                } else {
                    cfg.frameIndex = (cfg.frameIndex + 1) % (int)cfg.frameFiles.size();
                }
                Config_Save();
                g_borderRenderer.RequestFrameSwitch();
                ShowTitleToast(L"边框图: " + cfg.frameFiles[cfg.frameIndex]);
                DebugLog("[Hotkey] CycleFrame -> idx=%d", cfg.frameIndex);
            }
        }
    }
    if (pressed(cfg.keyReload, wasReload)) {
        Config_Load();
        Config_ScanFrames();
        g_borderRenderer.RequestReloadImages();
        ShowTitleToast(L"已热重载配置与 cg_frames 边框图");
        DebugLog("[Hotkey] Reloaded config & %zu frames", cfg.frameFiles.size());
    }
}

static HRESULT WINAPI hk_Present(IDXGISwapChain* sc, UINT sync, UINT flags) {
    PollHotkeys();
    TickTitleToast();
    uint64_t lastGen = g_frameLastSceneGen.load();
    if (lastGen != 0) g_commitThemeGen.store(lastGen);
    g_borderRenderer.ServicePendingLoadsOnImmThread();
    if (g_wrappedImm) g_wrappedImm->ResetPassFlags();
    return o_Present(sc, sync, flags);
}

static HRESULT WINAPI hk_ResizeBuffers(IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    g_borderRenderer.InvalidateBlurCache();
    DebugLog("[SwapChain] ResizeBuffers %ux%u fmt=%u flags=0x%X", w, h, (UINT)fmt, flags);
    HRESULT hr = o_ResizeBuffers(sc, count, w, h, fmt, flags);
    if (SUCCEEDED(hr) && sc) {
        DXGI_SWAP_CHAIN_DESC desc{};
        if (SUCCEEDED(sc->GetDesc(&desc))) {
            g_gameHwnd = desc.OutputWindow;
        }
    }
    return hr;
}

static void HookSwapChainVTable(IDXGISwapChain* sc) {
    if (!sc) return;
    DXGI_SWAP_CHAIN_DESC desc{};
    if (SUCCEEDED(sc->GetDesc(&desc))) {
        g_gameHwnd = desc.OutputWindow;
    }
    void** v = *reinterpret_cast<void***>(sc);
    PatchSlot(v, 8,  (void*)&hk_Present,       (void**)&o_Present);
    PatchSlot(v, 13, (void*)&hk_ResizeBuffers, (void**)&o_ResizeBuffers);
}

static HRESULT WINAPI hk_CreateSwapChain(IDXGIFactory* fac, IUnknown* dev, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** out) {
    HRESULT hr = o_CreateSwapChain(fac, dev, desc, out);
    if (SUCCEEDED(hr) && out && *out) HookSwapChainVTable(*out);
    return hr;
}

ID3D11DeviceContext* Hook_OnDeviceCreated(ID3D11Device* device, ID3D11DeviceContext* immediateContext, IDXGISwapChain* swapChain) {
    Config_Init(g_selfModule);
    if (g_device && g_device != device) {
        DebugLog("[Device] Recreated D3D11 device (%p -> %p), resetting state", g_device, device);
        ReleaseDeviceResources();
        SrwGuard lk(g_stateMtx);
        g_textures.clear();
        g_srvToRes.clear();
        g_rtvToRes.clear();
        g_buffers.clear();
        g_layouts.clear();
        g_cmdListDraws.clear();
        g_suppressBorderSrvs.clear();
    }
    g_device = device;

    ID3D11DeviceContext* initCtx = immediateContext;
    bool releaseInitCtx = false;
    if (!initCtx && device) {
        device->GetImmediateContext(&initCtx);
        releaseInitCtx = (initCtx != nullptr);
    }
    g_realImmCtx = initCtx;

    DebugLog("=== Kanon CG 4:3 Frame Mod v2.2 initialized (mode=%s, frames=%zu, overlays=%zu) ===",
        BorderModeName(GetConfig().mode), GetConfig().frameFiles.size(), GetConfig().overlayFiles.size());

    if (device && initCtx) {
        // Initialize BorderRenderer & scissor state BEFORE hooking device vtable
        EnsureDeviceResources(device, initCtx);
    }

    void** dv = *reinterpret_cast<void***>(device);
    PatchSlot(dv, 3,  (void*)&hk_CreateBuffer,          (void**)&o_CreateBuffer);
    PatchSlot(dv, 5,  (void*)&hk_CreateTexture2D,       (void**)&o_CreateTexture2D);
    PatchSlot(dv, 7,  (void*)&hk_CreateSRV,             (void**)&o_CreateSRV);
    PatchSlot(dv, 9,  (void*)&hk_CreateRTV,             (void**)&o_CreateRTV);
    PatchSlot(dv, 11, (void*)&hk_CreateInputLayout,     (void**)&o_CreateInputLayout);
    PatchSlot(dv, 27, (void*)&hk_CreateDeferredContext, (void**)&o_CreateDeferredContext);
    PatchSlot(dv, 40, (void*)&hk_GetImmediateContext,   (void**)&o_GetImmediateContext);

    if (immediateContext) {
        // Caller directly takes ownership of 1 ref on wrapped immediate context
        g_wrappedImm = new CgHookContext(immediateContext, false);
    } else if (releaseInitCtx && initCtx) {
        // Caller passed ppImmediateContext==nullptr; release temporary ref so hk_GetImmediateContext wraps cleanly with ref=1
        initCtx->Release();
        g_wrappedImm = nullptr;
    }

    if (swapChain) {
        HookSwapChainVTable(swapChain);
    } else {
        IDXGIDevice* dxgiDev = nullptr;
        if (SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev)) && dxgiDev) {
            IDXGIAdapter* adapter = nullptr;
            if (SUCCEEDED(dxgiDev->GetParent(__uuidof(IDXGIAdapter), (void**)&adapter)) && adapter) {
                IDXGIFactory* factory = nullptr;
                if (SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory), (void**)&factory)) && factory) {
                    void** fv = *reinterpret_cast<void***>(factory);
                    PatchSlot(fv, 10, (void*)&hk_CreateSwapChain, (void**)&o_CreateSwapChain);
                    factory->Release();
                }
                adapter->Release();
            }
            dxgiDev->Release();
        }
    }
    return g_wrappedImm ? static_cast<ID3D11DeviceContext*>(g_wrappedImm) : immediateContext;
}

void Hook_Shutdown() {
    ReleaseDeviceResources();
    SrwGuard lk(g_logMtx);
    if (g_logFile) {
        fprintf(g_logFile, "=== Mod shutdown ===\n");
        fclose(g_logFile);
        g_logFile = nullptr;
    }
}
