/*
 * ktmw32.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 44, forwarders 0, EAT slots 44, ordinal-only 0
 */

typedef struct _KTMW32_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} KTMW32_EXPORT;

const char* const g_KTMW32_ModuleName = "ktmw32.dll";
const int g_KTMW32_NamedCount = 44;
const int g_KTMW32_SlotCount = 44;

const KTMW32_EXPORT g_KTMW32_Exports[] = {
    { "CommitComplete", 0 },
    { "CommitEnlistment", 0 },
    { "CommitTransaction", 0 },
    { "CommitTransactionAsync", 0 },
    { "CreateEnlistment", 0 },
    { "CreateResourceManager", 0 },
    { "CreateTransaction", 0 },
    { "CreateTransactionManager", 0 },
    { "GetCurrentClockTransactionManager", 0 },
    { "GetEnlistmentId", 0 },
    { "GetEnlistmentRecoveryInformation", 0 },
    { "GetNotificationResourceManager", 0 },
    { "GetNotificationResourceManagerAsync", 0 },
    { "GetTransactionId", 0 },
    { "GetTransactionInformation", 0 },
    { "GetTransactionManagerId", 0 },
    { "OpenEnlistment", 0 },
    { "OpenResourceManager", 0 },
    { "OpenTransaction", 0 },
    { "OpenTransactionManager", 0 },
    { "OpenTransactionManagerById", 0 },
    { "PrePrepareComplete", 0 },
    { "PrePrepareEnlistment", 0 },
    { "PrepareComplete", 0 },
    { "PrepareEnlistment", 0 },
    { "PrivCreateTransaction", 0 },
    { "PrivIsLogWritableTransactionManager", 0 },
    { "PrivPropagationComplete", 0 },
    { "PrivPropagationFailed", 0 },
    { "PrivRegisterProtocolAddressInformation", 0 },
    { "ReadOnlyEnlistment", 0 },
    { "RecoverEnlistment", 0 },
    { "RecoverResourceManager", 0 },
    { "RecoverTransactionManager", 0 },
    { "RenameTransactionManager", 0 },
    { "RollbackComplete", 0 },
    { "RollbackEnlistment", 0 },
    { "RollbackTransaction", 0 },
    { "RollbackTransactionAsync", 0 },
    { "RollforwardTransactionManager", 0 },
    { "SetEnlistmentRecoveryInformation", 0 },
    { "SetResourceManagerCompletionPort", 0 },
    { "SetTransactionInformation", 0 },
    { "SinglePhaseReject", 0 },
};

const int g_KTMW32_ExportCount = 44;
