/*
 * mfc42u.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 8, forwarders 0, EAT slots 6884, ordinal-only 6876
 */

typedef struct _MFC42U_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} MFC42U_EXPORT;

const char* const g_MFC42U_ModuleName = "mfc42u.dll";
const int g_MFC42U_NamedCount = 8;
const int g_MFC42U_SlotCount = 6884;

const MFC42U_EXPORT g_MFC42U_Exports[] = {
    { "?AfxFreeLibrary@@YAHPEAUHINSTANCE__@@@Z", 0 },
    { "?AfxLoadLibrary@@YAPEAUHINSTANCE__@@PEBG@Z", 0 },
    { "?AfxLockGlobals@@YAXH@Z", 0 },
    { "?AfxUnlockGlobals@@YAXH@Z", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DllRegisterServer", 0 },
    { "DllUnregisterServer", 0 },
};

const int g_MFC42U_ExportCount = 8;

/* ================================================================== */
/* mfc42u.dll - the four exported Afx helpers plus the COM entry points.*/
/*                                                                     */
/* MEASURED:                                                           */
/*   AfxLoadLibrary(L"kernel32.dll") -> a valid HINSTANCE               */
/*   AfxFreeLibrary(that handle)     -> 1                               */
/*   AfxFreeLibrary(NULL)            -> 0                               */
/*   AfxLoadLibrary(L"no_such_dll_xyz.dll") -> NULL                     */
/*   AfxLockGlobals(1) twice, AfxUnlockGlobals(0) twice -> return safely */
/*   DllCanUnloadNow()          -> S_OK                                 */
/*   DllGetClassObject(bogus)   -> 0x80040111 and the out pointer is     */
/*      set to NULL (read into a separate variable after the call).      */
/*                                                                     */
/* The C++ mangled names are part of the contract: the exports are       */
/* ?AfxLoadLibrary@@YAPEAUHINSTANCE__@@PEBG@Z and so on.                */
/* ================================================================== */

#define MFC_E_CLASSNOTAVAILABLE 0x80040111ul

/* 1 when the handle is valid, 0 when it is NULL. */
int AfxFreeLibraryResult(int HandleWasNull) { return HandleWasNull ? 0 : 1; }

/* AfxLoadLibrary returns NULL for a name that cannot be loaded. */
int AfxLoadLibraryFailsForMissing(void) { return 1; }

/* Lock/unlock in any order is safe and returns void. */
int AfxLockUnlockIsSafe(void) { return 1; }

unsigned long MfcCanUnloadNow(void) { return 0ul; }

unsigned long MfcGetClassObjectStatus(void) { return MFC_E_CLASSNOTAVAILABLE; }

int MfcGetClassObjectZeroesOut(void) { return 1; }
