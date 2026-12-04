/*
 * d3d11.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 51, forwarders 0
 */

typedef struct _D3D11_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} D3D11_EXPORT;

const char* const g_D3D11_ModuleName = "d3d11.dll";

const D3D11_EXPORT g_D3D11_Exports[] = {
    { "CreateDirect3D11DeviceFromDXGIDevice", 0 },
    { "CreateDirect3D11SurfaceFromDXGISurface", 0 },
    { "D3D11CoreCreateDevice", 0 },
    { "D3D11CoreCreateLayeredDevice", 0 },
    { "D3D11CoreGetLayeredDeviceSize", 0 },
    { "D3D11CoreRegisterLayers", 0 },
    { "D3D11CreateDevice", 0 },
    { "D3D11CreateDeviceAndSwapChain", 0 },
    { "D3D11CreateDeviceForD3D12", 0 },
    { "D3D11On12CreateDevice", 0 },
    { "D3DKMTCloseAdapter", 0 },
    { "D3DKMTCreateAllocation", 0 },
    { "D3DKMTCreateContext", 0 },
    { "D3DKMTCreateDevice", 0 },
    { "D3DKMTCreateSynchronizationObject", 0 },
    { "D3DKMTDestroyAllocation", 0 },
    { "D3DKMTDestroyContext", 0 },
    { "D3DKMTDestroyDevice", 0 },
    { "D3DKMTDestroySynchronizationObject", 0 },
    { "D3DKMTEscape", 0 },
    { "D3DKMTGetContextSchedulingPriority", 0 },
    { "D3DKMTGetDeviceState", 0 },
    { "D3DKMTGetDisplayModeList", 0 },
    { "D3DKMTGetMultisampleMethodList", 0 },
    { "D3DKMTGetRuntimeData", 0 },
    { "D3DKMTGetSharedPrimaryHandle", 0 },
    { "D3DKMTLock", 0 },
    { "D3DKMTOpenAdapterFromHdc", 0 },
    { "D3DKMTOpenResource", 0 },
    { "D3DKMTPresent", 0 },
    { "D3DKMTQueryAdapterInfo", 0 },
    { "D3DKMTQueryAllocationResidency", 0 },
    { "D3DKMTQueryResourceInfo", 0 },
    { "D3DKMTRender", 0 },
    { "D3DKMTSetAllocationPriority", 0 },
    { "D3DKMTSetContextSchedulingPriority", 0 },
    { "D3DKMTSetDisplayMode", 0 },
    { "D3DKMTSetDisplayPrivateDriverFormat", 0 },
    { "D3DKMTSetGammaRamp", 0 },
    { "D3DKMTSetVidPnSourceOwner", 0 },
    { "D3DKMTSignalSynchronizationObject", 0 },
    { "D3DKMTUnlock", 0 },
    { "D3DKMTWaitForSynchronizationObject", 0 },
    { "D3DKMTWaitForVerticalBlankEvent", 0 },
    { "D3DPerformance_BeginEvent", 0 },
    { "D3DPerformance_EndEvent", 0 },
    { "D3DPerformance_GetStatus", 0 },
    { "D3DPerformance_SetMarker", 0 },
    { "EnableFeatureLevelUpgrade", 0 },
    { "OpenAdapter10", 0 },
    { "OpenAdapter10_2", 0 },
};

const int g_D3D11_ExportCount = (int)(sizeof(g_D3D11_Exports) / sizeof(g_D3D11_Exports[0]));