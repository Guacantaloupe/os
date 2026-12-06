/*
 * hid.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 47, forwarders 0, EAT slots 47, ordinal-only 0
 */

typedef struct _HID_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} HID_EXPORT;

const char* const g_HID_ModuleName = "hid.dll";
const int g_HID_NamedCount = 47;
const int g_HID_SlotCount = 47;

const HID_EXPORT g_HID_Exports[] = {
    { "HidD_FlushQueue", 0 },
    { "HidD_FreePreparsedData", 0 },
    { "HidD_GetAttributes", 0 },
    { "HidD_GetConfiguration", 0 },
    { "HidD_GetFeature", 0 },
    { "HidD_GetHidGuid", 0 },
    { "HidD_GetIndexedString", 0 },
    { "HidD_GetInputReport", 0 },
    { "HidD_GetManufacturerString", 0 },
    { "HidD_GetMsGenreDescriptor", 0 },
    { "HidD_GetNumInputBuffers", 0 },
    { "HidD_GetPhysicalDescriptor", 0 },
    { "HidD_GetPreparsedData", 0 },
    { "HidD_GetProductString", 0 },
    { "HidD_GetSerialNumberString", 0 },
    { "HidD_Hello", 0 },
    { "HidD_SetConfiguration", 0 },
    { "HidD_SetFeature", 0 },
    { "HidD_SetNumInputBuffers", 0 },
    { "HidD_SetOutputReport", 0 },
    { "HidP_GetButtonArray", 0 },
    { "HidP_GetButtonCaps", 0 },
    { "HidP_GetCaps", 0 },
    { "HidP_GetData", 0 },
    { "HidP_GetExtendedAttributes", 0 },
    { "HidP_GetLinkCollectionNodes", 0 },
    { "HidP_GetScaledUsageValue", 0 },
    { "HidP_GetSpecificButtonCaps", 0 },
    { "HidP_GetSpecificValueCaps", 0 },
    { "HidP_GetUsageValue", 0 },
    { "HidP_GetUsageValueArray", 0 },
    { "HidP_GetUsages", 0 },
    { "HidP_GetUsagesEx", 0 },
    { "HidP_GetValueCaps", 0 },
    { "HidP_GetVersionInternal", 0 },
    { "HidP_InitializeReportForID", 0 },
    { "HidP_MaxDataListLength", 0 },
    { "HidP_MaxUsageListLength", 0 },
    { "HidP_SetButtonArray", 0 },
    { "HidP_SetData", 0 },
    { "HidP_SetScaledUsageValue", 0 },
    { "HidP_SetUsageValue", 0 },
    { "HidP_SetUsageValueArray", 0 },
    { "HidP_SetUsages", 0 },
    { "HidP_TranslateUsagesToI8042ScanCodes", 0 },
    { "HidP_UnsetUsages", 0 },
    { "HidP_UsageListDifference", 0 },
};

const int g_HID_ExportCount = 47;
