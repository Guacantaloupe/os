/*
 * userdatatypehelperutil.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 47, forwarders 0, EAT slots 47, ordinal-only 0
 */

typedef struct _USERDATATYPEHELPERUTIL_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} USERDATATYPEHELPERUTIL_EXPORT;

const char* const g_USERDATATYPEHELPERUTIL_ModuleName = "userdatatypehelperutil.dll";
const int g_USERDATATYPEHELPERUTIL_NamedCount = 47;
const int g_USERDATATYPEHELPERUTIL_SlotCount = 47;

const USERDATATYPEHELPERUTIL_EXPORT g_USERDATATYPEHELPERUTIL_Exports[] = {
    { "BytesToDigits", 0 },
    { "ComparePropVals", 0 },
    { "CompressWhitespaceNW", 0 },
    { "ConvertUnicodeToUtf8", 0 },
    { "ConvertUnicodeToUtf8Sz", 0 },
    { "ConvertUtf8ToUnicode", 0 },
    { "CopyPropValue", 0 },
    { "CopyStream", 0 },
    { "CreateTempFileStm", 0 },
    { "CreateWrapFileNameStm", 0 },
    { "CreateWrapFileStm", 0 },
    { "CreateWrapFileStreamFromDssToken", 0 },
    { "DupString", 0 },
    { "DupStringA", 0 },
    { "DupStringNA", 0 },
    { "DupStringRes", 0 },
    { "DuplicateCEPROPVALArray", 0 },
    { "DuplicateCEPROPVALArrayNoAlloc", 0 },
    { "EcGlobalObjIdToUid", 0 },
    { "EcUidToGlobalObjId", 0 },
    { "EscapeURL", 0 },
    { "FileTimeToISO8601String", 0 },
    { "FindProp", 0 },
    { "FormatPoomIdToString", 0 },
    { "GetFilePathFromStream", 0 },
    { "GetPropMemSize", 0 },
    { "GetStreamSize", 0 },
    { "ISO8601StringToFileTime", 0 },
    { "ISO8601StringToSystemTime", 0 },
    { "MapiIdToEmailUdmId", 0 },
    { "ParseDelimitedString", 0 },
    { "ParsePoomIdFromString", 0 },
    { "ReadStreamContent", 0 },
    { "ReadStreamContentA", 0 },
    { "RemoveLeadingAndTrailingSpace", 0 },
    { "ReplaceChar", 0 },
    { "SafeLPWSTR", 0 },
    { "SafeStrDup", 0 },
    { "SplitString", 0 },
    { "StreamCopyTo", 0 },
    { "StreamFromStringW", 0 },
    { "StringToBytes", 0 },
    { "SystemTimeToISO8601String", 0 },
    { "TrimWhiteSpaces", 0 },
    { "UsOidToCalendarUdmId", 0 },
    { "UsOidToContactUdmId", 0 },
    { "UsOidToTaskUdmId", 0 },
};

const int g_USERDATATYPEHELPERUTIL_ExportCount = 47;
