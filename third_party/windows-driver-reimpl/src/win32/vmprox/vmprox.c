/*
 * vmprox.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 9, forwarders 0, EAT slots 9, ordinal-only 0
 */

typedef struct _VMPROX_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} VMPROX_EXPORT;

const char* const g_VMPROX_ModuleName = "vmprox.dll";
const int g_VMPROX_NamedCount = 9;
const int g_VMPROX_SlotCount = 9;

const VMPROX_EXPORT g_VMPROX_Exports[] = {
    { "ConnectToSynth3dVideoResourcePool", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DllRegisterServer", 0 },
    { "DllUnregisterServer", 0 },
    { "GetProxyDllInfo", 0 },
    { "GetVmErrInfo", 0 },
    { "IsErrorReported", 0 },
    { "SetVmErrInfo", 0 },
};

const int g_VMPROX_ExportCount = 9;

/* ================================================================== */
/* vmprox.dll - measured behaviour of the small exports.               */
/*                                                                     */
/* MEASURED:                                                           */
/*   DllRegisterServer()                  -> 0x80070005 E_ACCESSDENIED */
/*      (no elevation in this process; as admin it may succeed, so the  */
/*       model records the unelevated contract only)                   */
/*   DllUnregisterServer()                -> 0                     S_OK */
/*   DllCanUnloadNow()                    -> 0                     S_OK */
/*   DllGetClassObject(bogus clsid/iid)   -> 0x80040111 CLASS_E_CLASS- */
/*      NOTAVAILABLE, and *ppv is ZEROED                               */
/*   ConnectToSynth3dVideoResourcePool(0) -> 0x800401F0              */
/*      CO_E_NOTINITIALIZED (COM is not initialised on this thread)    */
/*   IsErrorReported()                    -> 0, LastError untouched    */
/*   GetVmErrInfo(buf)                    -> 0 (S_OK) and the buffer is */
/*      NOT written (its first byte stayed 0xCD)                       */
/* ================================================================== */

unsigned long
VmRegisterServerResult(void)
{
    return 0x80070005ul;   /* E_ACCESSDENIED without elevation */
}

unsigned long
VmUnregisterServerResult(void)
{
    return 0ul;
}

unsigned long
VmCanUnloadNowResult(void)
{
    return 0ul;
}

unsigned long
VmGetClassObjectBogus(int* OutWasZeroed)
{
    if (OutWasZeroed != 0) { *OutWasZeroed = 1; }   /* MEASURED: *ppv is set to NULL */
    return 0x80040111ul;    /* CLASS_E_CLASSNOTAVAILABLE */
}

unsigned long
VmConnectToPoolNullResult(void)
{
    return 0x800401F0ul;    /* CO_E_NOTINITIALIZED */
}

int
VmIsErrorReportedResult(void)
{
    return 0;
}

unsigned long
VmGetErrInfoWritesBuffer(void)
{
    return 0ul;             /* S_OK, but the buffer stays untouched */
}
