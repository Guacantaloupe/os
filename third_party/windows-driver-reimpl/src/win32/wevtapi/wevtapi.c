/*
 * wevtapi.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 45, forwarders 2, EAT slots 45, ordinal-only 0
 */

typedef struct _WEVTAPI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WEVTAPI_EXPORT;

const char* const g_WEVTAPI_ModuleName = "wevtapi.dll";
const int g_WEVTAPI_NamedCount = 45;
const int g_WEVTAPI_SlotCount = 45;

const WEVTAPI_EXPORT g_WEVTAPI_Exports[] = {
    { "EvtArchiveExportedLog", 0 },
    { "EvtCancel", 0 },
    { "EvtClearLog", 0 },
    { "EvtClose", 0 },
    { "EvtCreateBookmark", 0 },
    { "EvtCreateRenderContext", 0 },
    { "EvtExportLog", 0 },
    { "EvtFormatMessage", 0 },
    { "EvtGetChannelConfigProperty", 0 },
    { "EvtGetEventInfo", 0 },
    { "EvtGetEventMetadataProperty", 0 },
    { "EvtGetExtendedStatus", 0 },
    { "EvtGetLogInfo", 0 },
    { "EvtGetObjectArrayProperty", 0 },
    { "EvtGetObjectArraySize", 0 },
    { "EvtGetPublisherMetadataProperty", 0 },
    { "EvtGetQueryInfo", 0 },
    { "EvtIntAssertConfig", 0 },
    { "EvtIntCreateBinXMLFromCustomXML", 0 },
    { "EvtIntCreateLocalLogfile", 0 },
    { "EvtIntGetClassicLogDisplayName", 0 },
    { "EvtIntRenderResourceEventTemplate", 0 },
    { "EvtIntReportAuthzEventAndSourceAsync", "ntdll.EvtIntReportAuthzEventAndSourceAsync" },
    { "EvtIntReportEventAndSourceAsync", "ntdll.EvtIntReportEventAndSourceAsync" },
    { "EvtIntRetractConfig", 0 },
    { "EvtIntSysprepCleanup", 0 },
    { "EvtIntWriteXmlEventToLocalLogfile", 0 },
    { "EvtNext", 0 },
    { "EvtNextChannelPath", 0 },
    { "EvtNextEventMetadata", 0 },
    { "EvtNextPublisherId", 0 },
    { "EvtOpenChannelConfig", 0 },
    { "EvtOpenChannelEnum", 0 },
    { "EvtOpenEventMetadataEnum", 0 },
    { "EvtOpenLog", 0 },
    { "EvtOpenPublisherEnum", 0 },
    { "EvtOpenPublisherMetadata", 0 },
    { "EvtOpenSession", 0 },
    { "EvtQuery", 0 },
    { "EvtRender", 0 },
    { "EvtSaveChannelConfig", 0 },
    { "EvtSeek", 0 },
    { "EvtSetChannelConfigProperty", 0 },
    { "EvtSubscribe", 0 },
    { "EvtUpdateBookmark", 0 },
};

const int g_WEVTAPI_ExportCount = 45;
