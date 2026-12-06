/*
 * userdataplatformhelperutil.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 68, forwarders 0, EAT slots 68, ordinal-only 0
 */

typedef struct _USERDATAPLATFORMHELPERUTIL_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} USERDATAPLATFORMHELPERUTIL_EXPORT;

const char* const g_USERDATAPLATFORMHELPERUTIL_ModuleName = "userdataplatformhelperutil.dll";
const int g_USERDATAPLATFORMHELPERUTIL_NamedCount = 68;
const int g_USERDATAPLATFORMHELPERUTIL_SlotCount = 68;

const USERDATAPLATFORMHELPERUTIL_EXPORT g_USERDATAPLATFORMHELPERUTIL_Exports[] = {
    { "??0CalculateSize@Comms@@QEAA@_N0@Z", 0 },
    { "??0Deserializer@Comms@@QEAA@PEBE0_N1@Z", 0 },
    { "??0RpcClient@Comms@@QEAA@XZ", 0 },
    { "??0SecureRpcClient@Comms@@QEAA@XZ", 0 },
    { "??0SerializeBuffer@Comms@@QEAA@AEBVCalculateSize@1@_N1@Z", 0 },
    { "??1Deserializer@Comms@@QEAA@XZ", 0 },
    { "??1RpcClient@Comms@@QEAA@XZ", 0 },
    { "??1SecureRpcClient@Comms@@UEAA@XZ", 0 },
    { "?CopyBytesIn@CalculateSize@Comms@@UEAAXPEBX_KAEBVtype_info@@@Z", 0 },
    { "?CopyBytesIn@SerializeBuffer@Comms@@UEAAXPEBX_KAEBVtype_info@@@Z", 0 },
    { "?CopyBytesOut@Deserializer@Comms@@QEAA_NPEAX_KAEBVtype_info@@@Z", 0 },
    { "?DeserializeObject@Comms@@YA_NAEAVDeserializer@1@AEAPEAD@Z", 0 },
    { "?DeserializeObject@Comms@@YA_NAEAVDeserializer@1@AEAPEAG@Z", 0 },
    { "?DeserializeObject@Comms@@YA_NAEAVDeserializer@1@AEAPEBD@Z", 0 },
    { "?DeserializeObject@Comms@@YA_NAEAVDeserializer@1@AEAPEBG@Z", 0 },
    { "?DeserializeObject@Comms@@YA_NAEAVDeserializer@1@AEAV?$basic_string@GU?$char_traits@G@utl@@V?$allocator@G@2@@utl@@@Z", 0 },
    { "?DeserializeObject@Comms@@YA_NAEAVDeserializer@1@AEAV?$vector@EV?$allocator@E@utl@@@utl@@@Z", 0 },
    { "?DeserializeObject@Comms@@YA_NAEAVDeserializer@1@AEAVNullType@detail@1@@Z", 0 },
    { "?DeserializeObject@Comms@@YA_NAEAVDeserializer@1@AEBVNullType@detail@1@@Z", 0 },
    { "?GetBuffer@Deserializer@Comms@@QEAAPEAX_K@Z", 0 },
    { "?GetBuffer@SerializeBuffer@Comms@@QEAAXAEAV?$vector@EV?$allocator@E@utl@@@utl@@@Z", 0 },
    { "?GetBuffer@SerializeBuffer@Comms@@QEBAPEBV?$vector@EV?$allocator@E@utl@@@utl@@XZ", 0 },
    { "?GetTotal@CalculateSize@Comms@@QEBA_KXZ", 0 },
    { "?Initialize@SerializeBuffer@Comms@@QEAA_NXZ", 0 },
    { "?InitializeBinding@RpcClient@Comms@@QEAAJPEBGAEAPEAX@Z", 0 },
    { "?ReleaseBuffer@Deserializer@Comms@@QEAAXPEBX@Z", 0 },
    { "?SerializeObject@Comms@@YAXAEAVSerializeBase@1@AEBV?$basic_string@GU?$char_traits@G@utl@@V?$allocator@G@2@@utl@@@Z", 0 },
    { "?SerializeObject@Comms@@YAXAEAVSerializeBase@1@AEBV?$vector@EV?$allocator@E@utl@@@utl@@@Z", 0 },
    { "?SerializeObject@Comms@@YAXAEAVSerializeBase@1@AEBVNullType@detail@1@@Z", 0 },
    { "?SerializeObject@Comms@@YAXAEAVSerializeBase@1@PEBD@Z", 0 },
    { "?SerializeObject@Comms@@YAXAEAVSerializeBase@1@PEBG@Z", 0 },
    { "?_InitializeSecureRpcBinding@SecureRpcClient@Comms@@IEAAJPEBG0@Z", 0 },
    { "ConvertHtmlStringToPlainTextStringOneCore", 0 },
    { "ConvertPlainTextStringToHtmlStringOneCore", 0 },
    { "CreateKnownFolderPath", 0 },
    { "DefaultMakeHresultFromJetError", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "FreeEnumColumn", 0 },
    { "GenerateUserModeServiceName", 0 },
    { "GetCalendarColors", 0 },
    { "GetCombinedTransientObjectSecurityDescriptor", 0 },
    { "GetContentTypeFromFilePath", 0 },
    { "GetFileExtensionFromContentType", 0 },
    { "GetNextNewCalendarColor", 0 },
    { "GetQueryProcessHandle", 0 },
    { "GetRpcClientThreadToken", 0 },
    { "GetSupportedImageFileExtensions", 0 },
    { "GetTempFileNameWithExt", 0 },
    { "GetThreadIOPriority", 0 },
    { "GetUserContextFromHandle", 0 },
    { "GetUserTokenFromContext", 0 },
    { "IsActiveDebugger", 0 },
    { "IsCommsSystemService", 0 },
    { "IsImageExtension", 0 },
    { "JetReallocMethod", 0 },
    { "PrependHtmlOneCore", 0 },
    { "ResizeImageBySizeInMemory", 0 },
    { "ResizeImageBySizeToStream", 0 },
    { "RunServicesInProc", 0 },
    { "SetCommsServiceJetGlobalSystemParameters", 0 },
    { "SetPoolThreadBasePriority", 0 },
    { "SetThreadIOPriority", 0 },
    { "StartAndWaitForService", 0 },
    { "StartAndWaitForServiceForUser", 0 },
    { "StopAndWaitForFullyNamedService", 0 },
    { "StopAndWaitForService", 0 },
    { "UT_UninitializeTrident", 0 },
};

const int g_USERDATAPLATFORMHELPERUTIL_ExportCount = 68;
