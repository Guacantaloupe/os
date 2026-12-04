/*
 * hnswfpdriver.c - clean-room reimplementation of hnswfpdriver.sys contract
 *
 * HNS WFP proxy outbound connect-redirect callout. Written from black-box
 * analysis only (see analysis/hnswfpdriver_analysis.md). No Microsoft code
 * reproduced. Cannot load on DSE-enabled systems (unsigned).
 *
 * Observed contract:
 *   - DriverEntry: security-cookie init, Unload hook, registration:
 *     FwpsInjectionHandleCreate0 -> FwpmEngineOpen0 -> TransactionBegin ->
 *     FwpmSubLayerAdd0 (tolerates 0xC0220009) -> 2x FwpmCalloutAdd0 loop
 *     (tolerates 0xC0220009) -> TransactionCommit/Abort.
 *   - Unload: filter-enum cleanup, FwpsCalloutUnregisterById0 +
 *     FwpmCalloutDeleteById0, engine close, FwpsInjectionHandleDestroy0.
 *   - classify (0x1020): layer-key table match, QueryConnectionRedirectState
 *     early-permit, AcquireClassifyHandle + AcquireWritableLayerDataPointer,
 *     pool alloc tag 'Wptc', redirect-to-loopback rewrite (127.0.0.1 /
 *     port ror 8), ApplyModifiedLayerData, action 0x1002 ok / 0x1001 block.
 *   - notify (0x12b0): lazy FwpsRedirectHandleCreate0 + interlocked publish.
 *
 * GAP stubs: layer GUID match table, pool block layout (0x17*8 entries),
 * per-flag policy internals of the writable-data rewrite.
 */
#include <ntddk.h>
#include <wdm.h>
#include <stdarg.h>
#include <stdio.h>

/* ---- fwpkclnt.sys (manual declarations; not in MinGW DDK headers) ---- */
typedef PVOID HANDLE64;
typedef struct _FWPS_INCOMING_VALUES0     { ULONG dummy; } FWPS_INCOMING_VALUES0;
typedef struct _FWPS_INCOMING_METADATA_VALUES0 { ULONG dummy; } FWPS_INCOMING_METADATA_VALUES0;
typedef struct _FWPS_CLASSIFY_OUT0        { ULONG dummy[16]; } FWPS_CLASSIFY_OUT0;

extern NTSTATUS FwpsInjectionHandleCreate0(USHORT, ULONG, PVOID *);
extern NTSTATUS FwpsInjectionHandleDestroy0(PVOID);
extern NTSTATUS FwpmEngineOpen0(const WCHAR *, ULONG, PVOID, PVOID, PVOID *);
extern NTSTATUS FwpmEngineClose0(PVOID);
extern NTSTATUS FwpmTransactionBegin0(PVOID, ULONG);
extern NTSTATUS FwpmTransactionCommit0(PVOID);
extern NTSTATUS FwpmTransactionAbort0(PVOID);
extern NTSTATUS FwpmSubLayerAdd0(PVOID, const void *, PVOID, PVOID);
extern NTSTATUS FwpmSubLayerDeleteByKey0(PVOID, const GUID *);
extern NTSTATUS FwpmCalloutAdd0(PVOID, const void *, PVOID, ULONG *);
extern NTSTATUS FwpmCalloutDeleteById0(PVOID, ULONG);
extern NTSTATUS FwpsCalloutRegisterWithoutDevice0(PVOID, const void *, ULONG *);
extern NTSTATUS FwpsCalloutUnregisterById0(ULONG);
extern NTSTATUS FwpmFilterCreateEnumHandle0(PVOID, const void *, PVOID *);
extern NTSTATUS FwpmFilterEnum0(PVOID, PVOID, ULONG, PVOID *, ULONG *);
extern NTSTATUS FwpmFilterDeleteByKey0(PVOID, const GUID *);
extern NTSTATUS FwpsRedirectHandleCreate0(const GUID *, ULONG, PVOID *);
extern NTSTATUS FwpsQueryConnectionRedirectState0(PVOID, PVOID, PVOID, ULONG *);
extern NTSTATUS FwpsAcquireClassifyHandle0(PVOID, ULONG, PVOID *);
extern NTSTATUS FwpsAcquireWritableLayerDataPointer0(PVOID, PVOID, ULONG, PVOID *);
extern void     FwpsApplyModifiedLayerData0(PVOID, PVOID, ULONG);
extern void     FwpsReleaseClassifyHandle0(PVOID);

/* ---- observed constants ---- */
#define FWP_E_ALREADY_EXISTS_OBSERVED ((NTSTATUS)0xC0220009L)
#define ACTION_BLOCK_OBSERVED   0x1001   /* classifyOut action on error (observed) */
#define ACTION_PERMIT_OBSERVED  0x1002   /* classifyOut action on success (observed) */
#define POOL_TAG_WPTC ((ULONG)0x63747057UL)  /* 'Wptc' observed */

/* GUIDs (rdata, 16-byte LE decode) */
static const GUID g_SubLayerGuid = /* {10000000-0000-0000-0000-EF9D6B4B168C} */
    { 0x10000000, 0x0000, 0x0000, { 0x00, 0x00, 0xEF, 0x9D, 0x6B, 0x4B, 0x16, 0x8C } };
static const GUID g_AuxGuid = /* {10000000-0000-0000-0000-FC78E1762067} */
    { 0x10000000, 0x0000, 0x0000, { 0x00, 0x00, 0xFC, 0x78, 0xE1, 0x76, 0x20, 0x67 } };
static const GUID g_RedirectProviderGuid = /* {10000000-0000-0000-0000-DB93106F3A2C} */
    { 0x10000000, 0x0000, 0x0000, { 0x00, 0x00, 0xDB, 0x93, 0x10, 0x6F, 0x3A, 0x2C } };

/* ---- globals mirroring observed .data ---- */
static PVOID g_EngineHandle;         /* 0x51c0 */
static PVOID g_InjectionHandle;      /* 0x51c8 */
static PVOID g_RedirectHandle;       /* 0x50c0 (interlocked publish) */
static ULONGLONG g_Cookie;           /* 0x5040 */
static ULONGLONG g_CookieComplement; /* 0x5048 */

/* ------------------------------------------------------------------ */
static void HnsLogError(PCSTR fmt, NTSTATUS status)
{
    DbgPrintEx(0, 0, fmt, status);
}

/* ------------------------------------------------------------------ */
/* classify (observed 0x1020). Bodies of the policy rewrite GAP. */
static void NTAPI HnsClassify(const FWPS_INCOMING_VALUES0 *fixedValues,
                              const FWPS_INCOMING_METADATA_VALUES0 *metaValues,
                              PVOID layerData,
                              PVOID context,
                              PVOID filter,
                              ULONG64 flowHandle,
                              FWPS_CLASSIFY_OUT0 *classifyOut)
{
    PVOID classifyHandle = NULL;
    PUCHAR writable;
    NTSTATUS status;
    PUCHAR meta = (PUCHAR)metaValues;
    PUCHAR out = (PUCHAR)classifyOut;
    ULONG redirectState;

    (void)fixedValues; (void)layerData; (void)flowHandle;

    /* GAP: 16-entry layer-key table match (r15 = matched context). */

    /* observed: metaValues+0x98 bit2 set or af != 0x42 -> permit path */
    if ((*(PULONG)(meta + 0x98) & 4) != 0 || *(PUSHORT)meta != 0x42) {
        *(PULONG)(out + 0x00) = ACTION_PERMIT_OBSERVED;
        return;
    }

    /* observed: already redirected -> permit */
    status = FwpsQueryConnectionRedirectState0(g_RedirectHandle, context, NULL, &redirectState);
    if (NT_SUCCESS(status) && (redirectState == 0 || redirectState == 2)) {
        *(PULONG)(out + 0x00) = ACTION_PERMIT_OBSERVED;
        return;
    }

    status = FwpsAcquireClassifyHandle0(filter, 0, &classifyHandle);
    if (!NT_SUCCESS(status)) {
        HnsLogError("FwpsAcquireClassifyHandle failed with %d\n", status);
        goto block;
    }
    status = FwpsAcquireWritableLayerDataPointer0(classifyHandle, classifyOut, 0, (PVOID *)&writable);
    if (!NT_SUCCESS(status)) {
        HnsLogError("FwpsAcquireWritableLayerDataPointer failed with %d\n", status);
        goto block;
    }

    {
        PVOID block = ExAllocatePoolWithTag(0x600, 0x17 * 8, POOL_TAG_WPTC);
        if (block == NULL) {
            HnsLogError("ExAllocatePoolZero failed. INSUFFICIENT_RESOURCES \n", 0);
            goto block;
        }
        /* GAP: observed loopback rewrite:
         * writable+0x80==0x17 ? keep : (0x80=AF_INET, 0x84=127.0.0.1, 0x88=0);
         * +0x82 = remote port ror 8; +0x108 = local port; +0x120 = redirect ctx;
         * +0x128 = pool block; +0x130 = IPPROTO_TCP(6). */
        ExFreePool(block);
    }

    FwpsApplyModifiedLayerData0(classifyHandle, writable, 0);
    *(PULONG)(out + 0x18) &= ~1u;              /* observed */
    *(PULONG)(out + 0x00) = ACTION_PERMIT_OBSERVED;
    goto done;

block:
    *(PULONG)(out + 0x18) &= ~1u;              /* observed */
    *(PULONG)(out + 0x00) = ACTION_BLOCK_OBSERVED;
done:
    if (classifyHandle != NULL)
        FwpsReleaseClassifyHandle0(classifyHandle);
}

/* ------------------------------------------------------------------ */
/* notify (observed 0x12b0): lazy redirect handle create + publish. */
static NTSTATUS NTAPI HnsNotify(ULONG notifyType, const GUID *layerKey, BOOL *notifyFeasible)
{
    PVOID handle = NULL;
    NTSTATUS status;

    (void)notifyType; (void)layerKey;
    status = FwpsRedirectHandleCreate0(&g_RedirectProviderGuid, 0, &handle);
    if (!NT_SUCCESS(status)) {
        HnsLogError("FwpsRedirectHandleCreate failed with %d.\n", status);
        return status;
    }
    if (InterlockedCompareExchangePointer(&g_RedirectHandle, handle, NULL) != NULL) {
        /* another path published first */
        return STATUS_SUCCESS;
    }
    if (notifyFeasible != NULL)
        *notifyFeasible = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* callout 注册循环（observed 0x1478）：0x30 步长表 2 项 */
static NTSTATUS HnsAddCallouts(void)
{
    NTSTATUS status = STATUS_SUCCESS;
    ULONG i;

    for (i = 0; i < 2; i++) {
        ULONG id = 0;
        /* GAP: per-entry FWPM_CALLOUT0 descriptor from table 0x5010. */
        status = FwpmCalloutAdd0(g_EngineHandle, NULL, NULL, &id);
        if (!NT_SUCCESS(status) && status != FWP_E_ALREADY_EXISTS_OBSERVED) {
            HnsLogError("FwpmCalloutAdd failed with %d\n", status);
            return status;
        }
        (void)FwpmSubLayerDeleteByKey0(g_EngineHandle, &g_SubLayerGuid); /* observed call site */
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* 注册（observed 0x15d4） */
static NTSTATUS HnsRegister(void)
{
    NTSTATUS status;

    status = FwpsInjectionHandleCreate0(0, 0, &g_InjectionHandle);
    if (!NT_SUCCESS(status)) {
        HnsLogError("injection create failed\n", status);
        return status;
    }
    status = FwpmEngineOpen0(NULL, 0xA, NULL, NULL, &g_EngineHandle);
    if (!NT_SUCCESS(status)) {
        HnsLogError("engine open failed\n", status);
        return status;
    }
    status = FwpmTransactionBegin0(g_EngineHandle, 0);
    if (!NT_SUCCESS(status))
        return status;
    status = FwpmSubLayerAdd0(g_EngineHandle, NULL, NULL, NULL); /* GAP: sublayer struct */
    if (!NT_SUCCESS(status) && status != FWP_E_ALREADY_EXISTS_OBSERVED) {
        HnsLogError("FwpmSubLayerAdd failed with %d\n", status);
        FwpmTransactionAbort0(g_EngineHandle);
        return status;
    }
    status = HnsAddCallouts();
    if (!NT_SUCCESS(status)) {
        FwpmTransactionAbort0(g_EngineHandle);
        return status;
    }
    return FwpmTransactionCommit0(g_EngineHandle);
}

/* ------------------------------------------------------------------ */
/* 过滤器枚举清理（observed 0x178c）GAP：枚举句柄循环删 filter */
static void HnsDeleteFilters(void)
{
    PVOID enumHandle = NULL;

    if (NT_SUCCESS(FwpmFilterCreateEnumHandle0(g_EngineHandle, NULL, &enumHandle))) {
        PVOID filters[16];
        ULONG count = 0;
        while (NT_SUCCESS(FwpmFilterEnum0(g_EngineHandle, enumHandle, 16, filters, &count)) && count != 0) {
            ULONG i;
            for (i = 0; i < count; i++)
                (void)filters[i]; /* GAP: FwpmFilterDeleteByKey0 per entry */
        }
    }
    (void)HnsClassify;
    (void)HnsNotify;
}

/* ------------------------------------------------------------------ */
static void NTAPI HnsUnload(PDRIVER_OBJECT DriverObject)
{
    NTSTATUS status;

    (void)DriverObject;
    HnsDeleteFilters();
    if (g_EngineHandle != NULL) {
        status = FwpsCalloutUnregisterById0(0); /* GAP: per-callout ids */
        if (!NT_SUCCESS(status))
            HnsLogError("unregister_callouts failed with %d\n", status);
        (void)FwpmCalloutDeleteById0(g_EngineHandle, 0);
        (void)FwpmEngineClose0(g_EngineHandle);
        g_EngineHandle = NULL;
    }
    if (g_InjectionHandle != NULL) {
        (void)FwpsInjectionHandleDestroy0(g_InjectionHandle);
        g_InjectionHandle = NULL;
    }
    (void)g_AuxGuid;
}

/* ------------------------------------------------------------------ */
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    NTSTATUS status;

    (void)RegistryPath;
    g_Cookie = 0x2B992DDFA232ULL;           /* observed default */
    g_CookieComplement = ~g_Cookie;

    DriverObject->DriverUnload = HnsUnload;
    status = HnsRegister();
    if (!NT_SUCCESS(status))
        HnsUnload(DriverObject);
    return status;
}
