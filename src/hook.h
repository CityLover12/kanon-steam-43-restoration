#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

extern HMODULE g_selfModule;
extern "C" void EnsureRealD3D11Loaded();

// Returns wrapped immediate context (or original if not wrapped)
ID3D11DeviceContext* Hook_OnDeviceCreated(
    ID3D11Device* device,
    ID3D11DeviceContext* immediateContext,
    IDXGISwapChain* swapChain);

void Hook_Shutdown();
