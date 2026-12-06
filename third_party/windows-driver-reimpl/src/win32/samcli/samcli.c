/*
 * samcli.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 36, forwarders 0, EAT slots 36, ordinal-only 0
 */

typedef struct _SAMCLI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} SAMCLI_EXPORT;

const char* const g_SAMCLI_ModuleName = "samcli.dll";
const int g_SAMCLI_NamedCount = 36;
const int g_SAMCLI_SlotCount = 36;

const SAMCLI_EXPORT g_SAMCLI_Exports[] = {
    { "NetGetDisplayInformationIndex", 0 },
    { "NetGroupAdd", 0 },
    { "NetGroupAddUser", 0 },
    { "NetGroupDel", 0 },
    { "NetGroupDelUser", 0 },
    { "NetGroupEnum", 0 },
    { "NetGroupGetInfo", 0 },
    { "NetGroupGetUsers", 0 },
    { "NetGroupSetInfo", 0 },
    { "NetGroupSetUsers", 0 },
    { "NetLocalGroupAdd", 0 },
    { "NetLocalGroupAddMember", 0 },
    { "NetLocalGroupAddMembers", 0 },
    { "NetLocalGroupDel", 0 },
    { "NetLocalGroupDelMember", 0 },
    { "NetLocalGroupDelMembers", 0 },
    { "NetLocalGroupEnum", 0 },
    { "NetLocalGroupGetInfo", 0 },
    { "NetLocalGroupGetMembers", 0 },
    { "NetLocalGroupSetInfo", 0 },
    { "NetLocalGroupSetMembers", 0 },
    { "NetQueryDisplayInformation", 0 },
    { "NetUserAdd", 0 },
    { "NetUserChangePassword", 0 },
    { "NetUserDel", 0 },
    { "NetUserEnum", 0 },
    { "NetUserGetGroups", 0 },
    { "NetUserGetInfo", 0 },
    { "NetUserGetInternetIdentityInfo", 0 },
    { "NetUserGetLocalGroups", 0 },
    { "NetUserModalsGet", 0 },
    { "NetUserModalsSet", 0 },
    { "NetUserSetGroups", 0 },
    { "NetUserSetInfo", 0 },
    { "NetValidatePasswordPolicy", 0 },
    { "NetValidatePasswordPolicyFree", 0 },
};

const int g_SAMCLI_ExportCount = 36;
