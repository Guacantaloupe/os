/*
 * iassvcs.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 24, forwarders 0, EAT slots 24, ordinal-only 0
 */

typedef struct _IASSVCS_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} IASSVCS_EXPORT;

const char* const g_IASSVCS_ModuleName = "iassvcs.dll";
const int g_IASSVCS_NamedCount = 24;
const int g_IASSVCS_SlotCount = 24;

const IASSVCS_EXPORT g_IASSVCS_Exports[] = {
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DllRegisterServer", 0 },
    { "DllUnregisterServer", 0 },
    { "IASAdler32", 0 },
    { "IASAllocateUniqueID", 0 },
    { "IASGetDictionary", 0 },
    { "IASGetHostByName", 0 },
    { "IASGetLocalDictionary", 0 },
    { "IASGetProductLimits", 0 },
    { "IASGlobalLock", 0 },
    { "IASGlobalUnlock", 0 },
    { "IASInitialize", 0 },
    { "IASRadiusCrypt", 0 },
    { "IASRegisterComponent", 0 },
    { "IASReportEvent", 0 },
    { "IASReportLicenseViolation", 0 },
    { "IASReportSecurityEvent", 0 },
    { "IASRequestThread", 0 },
    { "IASSetMaxNumberOfThreads", 0 },
    { "IASSetMaxThreadIdle", 0 },
    { "IASShutdown", 0 },
    { "IASUninitialize", 0 },
    { "IASVariantChangeType", 0 },
};

const int g_IASSVCS_ExportCount = 24;
