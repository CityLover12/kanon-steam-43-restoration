.text

.macro PROXY_THUNK name
.globl \name
\name:
    cmpq $0, real_\name(%rip)
    jne 1f
    // Save volatile registers + 16-byte align stack + 32-byte shadow space
    // Entry rsp % 16 == 8; subq $152 -> rsp % 16 == 0. Offsets 80..143 hold xmm0..xmm3.
    subq $152, %rsp
    movq %rcx, 32(%rsp)
    movq %rdx, 40(%rsp)
    movq %r8,  48(%rsp)
    movq %r9,  56(%rsp)
    movq %r10, 64(%rsp)
    movq %r11, 72(%rsp)
    movdqu %xmm0, 80(%rsp)
    movdqu %xmm1, 96(%rsp)
    movdqu %xmm2, 112(%rsp)
    movdqu %xmm3, 128(%rsp)
    call EnsureRealD3D11Loaded
    movdqu 128(%rsp), %xmm3
    movdqu 112(%rsp), %xmm2
    movdqu 96(%rsp),  %xmm1
    movdqu 80(%rsp),  %xmm0
    movq 72(%rsp), %r11
    movq 64(%rsp), %r10
    movq 56(%rsp), %r9
    movq 48(%rsp), %r8
    movq 40(%rsp), %rdx
    movq 32(%rsp), %rcx
    addq $152, %rsp
1:
    jmp *real_\name(%rip)
.endm

PROXY_THUNK D3D11CreateDeviceForD3D12
PROXY_THUNK D3DKMTCloseAdapter
PROXY_THUNK D3DKMTDestroyAllocation
PROXY_THUNK D3DKMTDestroyContext
PROXY_THUNK D3DKMTDestroyDevice
PROXY_THUNK D3DKMTDestroySynchronizationObject
PROXY_THUNK D3DKMTPresent
PROXY_THUNK D3DKMTQueryAdapterInfo
PROXY_THUNK D3DKMTSetDisplayPrivateDriverFormat
PROXY_THUNK D3DKMTSignalSynchronizationObject
PROXY_THUNK D3DKMTUnlock
PROXY_THUNK D3DKMTWaitForSynchronizationObject
PROXY_THUNK EnableFeatureLevelUpgrade
PROXY_THUNK OpenAdapter10
PROXY_THUNK OpenAdapter10_2
PROXY_THUNK CreateDirect3D11DeviceFromDXGIDevice
PROXY_THUNK CreateDirect3D11SurfaceFromDXGISurface
PROXY_THUNK D3D11CoreCreateDevice
PROXY_THUNK D3D11CoreCreateLayeredDevice
PROXY_THUNK D3D11CoreGetLayeredDeviceSize
PROXY_THUNK D3D11CoreRegisterLayers
PROXY_THUNK D3D11On12CreateDevice
PROXY_THUNK D3DKMTCreateAllocation
PROXY_THUNK D3DKMTCreateContext
PROXY_THUNK D3DKMTCreateDevice
PROXY_THUNK D3DKMTCreateSynchronizationObject
PROXY_THUNK D3DKMTEscape
PROXY_THUNK D3DKMTGetContextSchedulingPriority
PROXY_THUNK D3DKMTGetDeviceState
PROXY_THUNK D3DKMTGetDisplayModeList
PROXY_THUNK D3DKMTGetMultisampleMethodList
PROXY_THUNK D3DKMTGetRuntimeData
PROXY_THUNK D3DKMTGetSharedPrimaryHandle
PROXY_THUNK D3DKMTLock
PROXY_THUNK D3DKMTOpenAdapterFromHdc
PROXY_THUNK D3DKMTOpenResource
PROXY_THUNK D3DKMTQueryAllocationResidency
PROXY_THUNK D3DKMTQueryResourceInfo
PROXY_THUNK D3DKMTRender
PROXY_THUNK D3DKMTSetAllocationPriority
PROXY_THUNK D3DKMTSetContextSchedulingPriority
PROXY_THUNK D3DKMTSetDisplayMode
PROXY_THUNK D3DKMTSetGammaRamp
PROXY_THUNK D3DKMTSetVidPnSourceOwner
PROXY_THUNK D3DKMTWaitForVerticalBlankEvent
PROXY_THUNK D3DPerformance_BeginEvent
PROXY_THUNK D3DPerformance_EndEvent
PROXY_THUNK D3DPerformance_GetStatus
PROXY_THUNK D3DPerformance_SetMarker
