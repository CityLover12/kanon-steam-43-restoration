#include "hook.h"
#include <cstdio>

HMODULE g_selfModule = nullptr;
static INIT_ONCE g_initOnce = INIT_ONCE_STATIC_INIT;
static HMODULE g_realD3D11 = nullptr;

using PFN_D3D11CreateDevice = HRESULT(WINAPI*)(
    IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
    const D3D_FEATURE_LEVEL*, UINT, UINT,
    ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

using PFN_D3D11CreateDeviceAndSwapChain = HRESULT(WINAPI*)(
    IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
    const D3D_FEATURE_LEVEL*, UINT, UINT,
    const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**,
    ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

static PFN_D3D11CreateDevice g_realCreateDevice = nullptr;
static PFN_D3D11CreateDeviceAndSwapChain g_realCreateDeviceAndSwapChain = nullptr;

extern "C" {
#define DECL_REAL(name) FARPROC real_##name = nullptr;

DECL_REAL(D3D11CreateDeviceForD3D12)
DECL_REAL(D3DKMTCloseAdapter)
DECL_REAL(D3DKMTDestroyAllocation)
DECL_REAL(D3DKMTDestroyContext)
DECL_REAL(D3DKMTDestroyDevice)
DECL_REAL(D3DKMTDestroySynchronizationObject)
DECL_REAL(D3DKMTPresent)
DECL_REAL(D3DKMTQueryAdapterInfo)
DECL_REAL(D3DKMTSetDisplayPrivateDriverFormat)
DECL_REAL(D3DKMTSignalSynchronizationObject)
DECL_REAL(D3DKMTUnlock)
DECL_REAL(D3DKMTWaitForSynchronizationObject)
DECL_REAL(EnableFeatureLevelUpgrade)
DECL_REAL(OpenAdapter10)
DECL_REAL(OpenAdapter10_2)
DECL_REAL(CreateDirect3D11DeviceFromDXGIDevice)
DECL_REAL(CreateDirect3D11SurfaceFromDXGISurface)
DECL_REAL(D3D11CoreCreateDevice)
DECL_REAL(D3D11CoreCreateLayeredDevice)
DECL_REAL(D3D11CoreGetLayeredDeviceSize)
DECL_REAL(D3D11CoreRegisterLayers)
DECL_REAL(D3D11On12CreateDevice)
DECL_REAL(D3DKMTCreateAllocation)
DECL_REAL(D3DKMTCreateContext)
DECL_REAL(D3DKMTCreateDevice)
DECL_REAL(D3DKMTCreateSynchronizationObject)
DECL_REAL(D3DKMTEscape)
DECL_REAL(D3DKMTGetContextSchedulingPriority)
DECL_REAL(D3DKMTGetDeviceState)
DECL_REAL(D3DKMTGetDisplayModeList)
DECL_REAL(D3DKMTGetMultisampleMethodList)
DECL_REAL(D3DKMTGetRuntimeData)
DECL_REAL(D3DKMTGetSharedPrimaryHandle)
DECL_REAL(D3DKMTLock)
DECL_REAL(D3DKMTOpenAdapterFromHdc)
DECL_REAL(D3DKMTOpenResource)
DECL_REAL(D3DKMTQueryAllocationResidency)
DECL_REAL(D3DKMTQueryResourceInfo)
DECL_REAL(D3DKMTRender)
DECL_REAL(D3DKMTSetAllocationPriority)
DECL_REAL(D3DKMTSetContextSchedulingPriority)
DECL_REAL(D3DKMTSetDisplayMode)
DECL_REAL(D3DKMTSetGammaRamp)
DECL_REAL(D3DKMTSetVidPnSourceOwner)
DECL_REAL(D3DKMTWaitForVerticalBlankEvent)
DECL_REAL(D3DPerformance_BeginEvent)
DECL_REAL(D3DPerformance_EndEvent)
DECL_REAL(D3DPerformance_GetStatus)
DECL_REAL(D3DPerformance_SetMarker)
} // extern "C"

#define LOAD_REAL(name) real_##name = GetProcAddress(g_realD3D11, #name);

static BOOL CALLBACK InitRealD3D11Callback(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t sysPath[MAX_PATH] = {};
    UINT len = GetSystemDirectoryW(sysPath, MAX_PATH);
    if (len == 0 || len + 16 >= MAX_PATH) return FALSE;
    lstrcatW(sysPath, L"\\d3d11.dll");

    g_realD3D11 = LoadLibraryW(sysPath);
    if (!g_realD3D11) return FALSE;

    g_realCreateDevice = reinterpret_cast<PFN_D3D11CreateDevice>(
        GetProcAddress(g_realD3D11, "D3D11CreateDevice"));
    g_realCreateDeviceAndSwapChain = reinterpret_cast<PFN_D3D11CreateDeviceAndSwapChain>(
        GetProcAddress(g_realD3D11, "D3D11CreateDeviceAndSwapChain"));

    LOAD_REAL(D3D11CreateDeviceForD3D12)
    LOAD_REAL(D3DKMTCloseAdapter)
    LOAD_REAL(D3DKMTDestroyAllocation)
    LOAD_REAL(D3DKMTDestroyContext)
    LOAD_REAL(D3DKMTDestroyDevice)
    LOAD_REAL(D3DKMTDestroySynchronizationObject)
    LOAD_REAL(D3DKMTPresent)
    LOAD_REAL(D3DKMTQueryAdapterInfo)
    LOAD_REAL(D3DKMTSetDisplayPrivateDriverFormat)
    LOAD_REAL(D3DKMTSignalSynchronizationObject)
    LOAD_REAL(D3DKMTUnlock)
    LOAD_REAL(D3DKMTWaitForSynchronizationObject)
    LOAD_REAL(EnableFeatureLevelUpgrade)
    LOAD_REAL(OpenAdapter10)
    LOAD_REAL(OpenAdapter10_2)
    LOAD_REAL(CreateDirect3D11DeviceFromDXGIDevice)
    LOAD_REAL(CreateDirect3D11SurfaceFromDXGISurface)
    LOAD_REAL(D3D11CoreCreateDevice)
    LOAD_REAL(D3D11CoreCreateLayeredDevice)
    LOAD_REAL(D3D11CoreGetLayeredDeviceSize)
    LOAD_REAL(D3D11CoreRegisterLayers)
    LOAD_REAL(D3D11On12CreateDevice)
    LOAD_REAL(D3DKMTCreateAllocation)
    LOAD_REAL(D3DKMTCreateContext)
    LOAD_REAL(D3DKMTCreateDevice)
    LOAD_REAL(D3DKMTCreateSynchronizationObject)
    LOAD_REAL(D3DKMTEscape)
    LOAD_REAL(D3DKMTGetContextSchedulingPriority)
    LOAD_REAL(D3DKMTGetDeviceState)
    LOAD_REAL(D3DKMTGetDisplayModeList)
    LOAD_REAL(D3DKMTGetMultisampleMethodList)
    LOAD_REAL(D3DKMTGetRuntimeData)
    LOAD_REAL(D3DKMTGetSharedPrimaryHandle)
    LOAD_REAL(D3DKMTLock)
    LOAD_REAL(D3DKMTOpenAdapterFromHdc)
    LOAD_REAL(D3DKMTOpenResource)
    LOAD_REAL(D3DKMTQueryAllocationResidency)
    LOAD_REAL(D3DKMTQueryResourceInfo)
    LOAD_REAL(D3DKMTRender)
    LOAD_REAL(D3DKMTSetAllocationPriority)
    LOAD_REAL(D3DKMTSetContextSchedulingPriority)
    LOAD_REAL(D3DKMTSetDisplayMode)
    LOAD_REAL(D3DKMTSetGammaRamp)
    LOAD_REAL(D3DKMTSetVidPnSourceOwner)
    LOAD_REAL(D3DKMTWaitForVerticalBlankEvent)
    LOAD_REAL(D3DPerformance_BeginEvent)
    LOAD_REAL(D3DPerformance_EndEvent)
    LOAD_REAL(D3DPerformance_GetStatus)
    LOAD_REAL(D3DPerformance_SetMarker)
    return TRUE;
}

extern "C" void EnsureRealD3D11Loaded() {
    InitOnceExecuteOnce(&g_initOnce, InitRealD3D11Callback, nullptr, nullptr);
}

extern "C" HRESULT WINAPI Proxy_D3D11CreateDevice(
    IDXGIAdapter* pAdapter,
    D3D_DRIVER_TYPE DriverType,
    HMODULE Software,
    UINT Flags,
    const D3D_FEATURE_LEVEL* pFeatureLevels,
    UINT FeatureLevels,
    UINT SDKVersion,
    ID3D11Device** ppDevice,
    D3D_FEATURE_LEVEL* pFeatureLevel,
    ID3D11DeviceContext** ppImmediateContext)
{
    EnsureRealD3D11Loaded();
    if (!g_realCreateDevice) return E_FAIL;

    HRESULT hr = g_realCreateDevice(
        pAdapter, DriverType, Software, Flags,
        pFeatureLevels, FeatureLevels, SDKVersion,
        ppDevice, pFeatureLevel, ppImmediateContext);

    if (SUCCEEDED(hr) && ppDevice && *ppDevice) {
        ID3D11DeviceContext* ctx = (ppImmediateContext && *ppImmediateContext) ? *ppImmediateContext : nullptr;
        ID3D11DeviceContext* wrapped = Hook_OnDeviceCreated(*ppDevice, ctx, nullptr);
        if (ppImmediateContext && *ppImmediateContext && wrapped) {
            *ppImmediateContext = wrapped;
        }
    }
    return hr;
}

extern "C" HRESULT WINAPI Proxy_D3D11CreateDeviceAndSwapChain(
    IDXGIAdapter* pAdapter,
    D3D_DRIVER_TYPE DriverType,
    HMODULE Software,
    UINT Flags,
    const D3D_FEATURE_LEVEL* pFeatureLevels,
    UINT FeatureLevels,
    UINT SDKVersion,
    const DXGI_SWAP_CHAIN_DESC* pSwapChainDesc,
    IDXGISwapChain** ppSwapChain,
    ID3D11Device** ppDevice,
    D3D_FEATURE_LEVEL* pFeatureLevel,
    ID3D11DeviceContext** ppImmediateContext)
{
    EnsureRealD3D11Loaded();
    if (!g_realCreateDeviceAndSwapChain) return E_FAIL;

    HRESULT hr = g_realCreateDeviceAndSwapChain(
        pAdapter, DriverType, Software, Flags,
        pFeatureLevels, FeatureLevels, SDKVersion,
        pSwapChainDesc, ppSwapChain,
        ppDevice, pFeatureLevel, ppImmediateContext);

    if (SUCCEEDED(hr) && ppDevice && *ppDevice) {
        ID3D11DeviceContext* ctx = (ppImmediateContext && *ppImmediateContext) ? *ppImmediateContext : nullptr;
        IDXGISwapChain* sc = (ppSwapChain && *ppSwapChain) ? *ppSwapChain : nullptr;
        ID3D11DeviceContext* wrapped = Hook_OnDeviceCreated(*ppDevice, ctx, sc);
        if (ppImmediateContext && *ppImmediateContext && wrapped) {
            *ppImmediateContext = wrapped;
        }
    }
    return hr;
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        g_selfModule = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
    } else if (fdwReason == DLL_PROCESS_DETACH) {
        // NEVER release D3D11/COM objects during process termination (lpvReserved != nullptr):
        // worker/GPU threads are already killed and OS Loader Lock is held -> deadlocks ExitProcess!
        if (lpvReserved == nullptr) {
            Hook_Shutdown();
        }
    }
    return TRUE;
}
