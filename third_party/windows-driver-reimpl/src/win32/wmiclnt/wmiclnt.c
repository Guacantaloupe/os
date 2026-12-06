/*
 * wmiclnt.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 29, forwarders 0, EAT slots 29, ordinal-only 0
 */

typedef struct _WMICLNT_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WMICLNT_EXPORT;

const char* const g_WMICLNT_ModuleName = "wmiclnt.dll";
const int g_WMICLNT_NamedCount = 29;
const int g_WMICLNT_SlotCount = 29;

const WMICLNT_EXPORT g_WMICLNT_Exports[] = {
    { "WmiCloseBlock", 0 },
    { "WmiDevInstToInstanceNameA", 0 },
    { "WmiDevInstToInstanceNameW", 0 },
    { "WmiEnumerateGuids", 0 },
    { "WmiExecuteMethodA", 0 },
    { "WmiExecuteMethodW", 0 },
    { "WmiFileHandleToInstanceNameA", 0 },
    { "WmiFileHandleToInstanceNameW", 0 },
    { "WmiFreeBuffer", 0 },
    { "WmiMofEnumerateResourcesA", 0 },
    { "WmiMofEnumerateResourcesW", 0 },
    { "WmiNotificationRegistrationA", 0 },
    { "WmiNotificationRegistrationW", 0 },
    { "WmiOpenBlock", 0 },
    { "WmiQueryAllDataA", 0 },
    { "WmiQueryAllDataMultipleA", 0 },
    { "WmiQueryAllDataMultipleW", 0 },
    { "WmiQueryAllDataW", 0 },
    { "WmiQueryGuidInformation", 0 },
    { "WmiQuerySingleInstanceA", 0 },
    { "WmiQuerySingleInstanceMultipleA", 0 },
    { "WmiQuerySingleInstanceMultipleW", 0 },
    { "WmiQuerySingleInstanceW", 0 },
    { "WmiReceiveNotificationsA", 0 },
    { "WmiReceiveNotificationsW", 0 },
    { "WmiSetSingleInstanceA", 0 },
    { "WmiSetSingleInstanceW", 0 },
    { "WmiSetSingleItemA", 0 },
    { "WmiSetSingleItemW", 0 },
};

const int g_WMICLNT_ExportCount = 29;
