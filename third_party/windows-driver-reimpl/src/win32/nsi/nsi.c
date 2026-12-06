/*
 * nsi.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 26, forwarders 0, EAT slots 26, ordinal-only 0
 */

typedef struct _NSI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} NSI_EXPORT;

const char* const g_NSI_ModuleName = "nsi.dll";
const int g_NSI_NamedCount = 26;
const int g_NSI_SlotCount = 26;

const NSI_EXPORT g_NSI_Exports[] = {
    { "NsiAllocateAndGetPersistentDataWithMaskTable", 0 },
    { "NsiAllocateAndGetTable", 0 },
    { "NsiCancelChangeNotification", 0 },
    { "NsiDeregisterChangeNotification", 0 },
    { "NsiDeregisterChangeNotificationEx", 0 },
    { "NsiEnumerateObjectsAllParameters", 0 },
    { "NsiEnumerateObjectsAllParametersEx", 0 },
    { "NsiEnumerateObjectsAllPersistentParametersWithMask", 0 },
    { "NsiFreePersistentDataWithMaskTable", 0 },
    { "NsiFreeTable", 0 },
    { "NsiGetAllParameters", 0 },
    { "NsiGetAllParametersEx", 0 },
    { "NsiGetAllPersistentParametersWithMask", 0 },
    { "NsiGetObjectSecurity", 0 },
    { "NsiGetParameter", 0 },
    { "NsiGetParameterEx", 0 },
    { "NsiRegisterChangeNotification", 0 },
    { "NsiRegisterChangeNotificationEx", 0 },
    { "NsiRequestChangeNotification", 0 },
    { "NsiRequestChangeNotificationEx", 0 },
    { "NsiSetAllParameters", 0 },
    { "NsiSetAllParametersEx", 0 },
    { "NsiSetAllPersistentParametersWithMask", 0 },
    { "NsiSetObjectSecurity", 0 },
    { "NsiSetParameter", 0 },
    { "NsiSetParameterEx", 0 },
};

const int g_NSI_ExportCount = 26;
