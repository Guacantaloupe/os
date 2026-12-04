/*
 * dxgi.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 20, forwarders 0
 */

typedef struct _DXGI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} DXGI_EXPORT;

const char* const g_DXGI_ModuleName = "dxgi.dll";

const DXGI_EXPORT g_DXGI_Exports[] = {
    { "ApplyCompatResolutionQuirking", 0 },
    { "CompatString", 0 },
    { "CompatValue", 0 },
    { "CreateDXGIFactory", 0 },
    { "CreateDXGIFactory1", 0 },
    { "CreateDXGIFactory2", 0 },
    { "DXGID3D10CreateDevice", 0 },
    { "DXGID3D10CreateLayeredDevice", 0 },
    { "DXGID3D10GetLayeredDeviceSize", 0 },
    { "DXGID3D10RegisterLayers", 0 },
    { "DXGIDeclareAdapterRemovalSupport", 0 },
    { "DXGIDisableVBlankVirtualization", 0 },
    { "DXGIDumpJournal", 0 },
    { "DXGIGetDebugInterface1", 0 },
    { "DXGIReportAdapterConfiguration", 0 },
    { "PIXBeginCapture", 0 },
    { "PIXEndCapture", 0 },
    { "PIXGetCaptureState", 0 },
    { "SetAppCompatStringPointer", 0 },
    { "UpdateHMDEmulationStatus", 0 },
};

const int g_DXGI_ExportCount = (int)(sizeof(g_DXGI_Exports) / sizeof(g_DXGI_Exports[0]));
/* ================================================================== */
/* Part 2: the factory entry points and a stateful one-shot call.      */
/*                                                                     */
/* MEASURED:                                                           */
/*   CreateDXGIFactory (valid IID, NULL)   -> 0x80004003 E_POINTER     */
/*   CreateDXGIFactory (valid IID, &p)     -> S_OK, *p != NULL         */
/*   CreateDXGIFactory1(valid IID, NULL)   -> 0x80004003               */
/*   CreateDXGIFactory1(valid IID, &p)     -> S_OK, *p != NULL         */
/*   DXGIDeclareAdapterRemovalSupport()    -> S_OK  FIRST TIME         */
/*                                          -> 0x887A0036 second time  */
/*                                                                     */
/* AND ONE THING THAT IS NOT A RETURN VALUE: passing a NULL REFIID to  */
/* CreateDXGIFactory crashes the process instead of returning an error. */
/* Two probes died on it, so that case is excluded from the harness -   */
/* "we could not test it" is different from "it returns ok".            */
/*                                                                     */
/* The pointers themselves are opaque: the harness checks that they are */
/* non-NULL, not what they point at.                                   */
/* ================================================================== */

#define DX_E_POINTER        0x80004003ul
#define DX_S_OK             0x00000000ul
#define DX_ALREADY_EXISTS   0x887A0036ul

static int g_dxDeclared = 0;
static int g_dxFactorySentinel = 0;

unsigned long
DxCreateFactory(const void* Iid, void** Factory)
{
    if (Iid == 0) {
        /* Not modelled: the real function crashes here. See the comment above. */
        return DX_E_POINTER;
    }
    if (Factory == 0) {
        return DX_E_POINTER;
    }
    *Factory = (void*)&g_dxFactorySentinel;
    return DX_S_OK;
}

unsigned long
DxCreateFactory1(const void* Iid, void** Factory)
{
    return DxCreateFactory(Iid, Factory);
}

unsigned long
DxDeclareAdapterRemovalSupport(void)
{
    /* MEASURED: the call is not idempotent - the second one reports 0x887A0036. */
    if (g_dxDeclared) {
        return DX_ALREADY_EXISTS;
    }
    g_dxDeclared = 1;
    return DX_S_OK;
}
