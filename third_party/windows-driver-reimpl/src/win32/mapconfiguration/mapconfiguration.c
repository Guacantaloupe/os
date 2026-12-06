/*
 * mapconfiguration.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 4, forwarders 0, EAT slots 4, ordinal-only 0
 */

typedef struct _MAPCONFIGURATION_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} MAPCONFIGURATION_EXPORT;

const char* const g_MAPCONFIGURATION_ModuleName = "mapconfiguration.dll";
const int g_MAPCONFIGURATION_NamedCount = 4;
const int g_MAPCONFIGURATION_SlotCount = 4;

const MAPCONFIGURATION_EXPORT g_MAPCONFIGURATION_Exports[] = {
    { "ConfigurationManager_Create", 0 },
    { "ConfigurationManager_GetLocaleMapConfiguration", 0 },
    { "ConfigurationManager_SetCustomStorageFolder", 0 },
    { "ConfigurationManager_SetServiceCallbacks", 0 },
};

const int g_MAPCONFIGURATION_ExportCount = 4;

/* ================================================================== */
/* mapconfiguration.dll - the three measurable contracts.              */
/*                                                                     */
/* MEASURED (stable across 10 runs):                                   */
/*   ConfigurationManager_Create(&p) -> 0x8000FFFF (E_UNEXPECTED) and   */
/*      the out pointer is set to NULL. There is therefore no manager to */
/*      obtain, which is why GetLocaleMapConfiguration crashes when it  */
/*      is handed NULL and is NOT modelled.                             */
/*   ConfigurationManager_SetCustomStorageFolder(NULL) -> S_OK.         */
/*   ConfigurationManager_SetServiceCallbacks(NULL,NULL) FAILS, but the  */
/*      exact code is NOT STABLE: ten consecutive runs gave 0xE58AC4B0  */
/*      and a later run gave 0xE57EC4B0 - the low bits look like an     */
/*      uninitialised or pointer-derived value. The model therefore     */
/*      claims only "it fails", not a specific code.                    */
/* ================================================================== */

#define MAPCFG_E_UNEXPECTED      0x8000FFFFul
#define MAPCFG_E_CALLBACKS       0xE58AC4B0ul

unsigned long
MapCfgCreateStatus(void)
{
    return MAPCFG_E_UNEXPECTED;
}

/* MEASURED: the out pointer IS written, and it is set to NULL. The first probe reported
 * "left alone" only because it printed the pointer and called the function in the same printf,
 * where argument evaluation order is unspecified - the fourth time that trap has appeared here. */
int
MapCfgCreateWritesOut(void)
{
    return 1;
}

int
MapCfgCreateOutIsNull(void)
{
    return 1;
}

unsigned long
MapCfgSetCustomFolderStatus(void)
{
    return 0ul;
}

/* MEASURED: the call fails, but the code varies between runs, so only the failure is modelled. */
int
MapCfgSetServiceCallbacksFails(void)
{
    return 1;
}
