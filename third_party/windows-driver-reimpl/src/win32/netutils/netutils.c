/*
 * netutils.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 22, forwarders 0, EAT slots 22, ordinal-only 0
 */

typedef struct _NETUTILS_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} NETUTILS_EXPORT;

const char* const g_NETUTILS_ModuleName = "netutils.dll";
const int g_NETUTILS_NamedCount = 22;
const int g_NETUTILS_SlotCount = 22;

const NETUTILS_EXPORT g_NETUTILS_Exports[] = {
    { "NetApiBufferAllocate", 0 },
    { "NetApiBufferFree", 0 },
    { "NetApiBufferReallocate", 0 },
    { "NetApiBufferSize", 0 },
    { "NetRemoteComputerSupports", 0 },
    { "NetapipBufferAllocate", 0 },
    { "NetpIsComputerNameValid", 0 },
    { "NetpIsDomainNameValid", 0 },
    { "NetpIsGroupNameValid", 0 },
    { "NetpIsRemote", 0 },
    { "NetpIsRemoteNameValid", 0 },
    { "NetpIsShareNameValid", 0 },
    { "NetpIsUncComputerNameValid", 0 },
    { "NetpIsUserNameValid", 0 },
    { "NetpwListCanonicalize", 0 },
    { "NetpwListTraverse", 0 },
    { "NetpwNameCanonicalize", 0 },
    { "NetpwNameCompare", 0 },
    { "NetpwNameValidate", 0 },
    { "NetpwPathCanonicalize", 0 },
    { "NetpwPathCompare", 0 },
    { "NetpwPathType", 0 },
};

const int g_NETUTILS_ExportCount = 22;
