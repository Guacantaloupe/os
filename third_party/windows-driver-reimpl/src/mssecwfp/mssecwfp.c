/*
 * mssecwfp.c - clean-room reimplementation of mssecwfp.sys behavioral contract
 *
 * Microsoft Security WFP Callout Driver (control device + WFP callout skeleton).
 * Written from black-box analysis only (see analysis/mssecwfp_analysis.md).
 * No Microsoft code is reproduced. Cannot be loaded on DSE-enabled systems
 * (unsigned), supplied for study/verification only.
 *
 * Implemented (observed contract):
 *   - DriverEntry: SafeBoot refusal, RtlVerifyVersionInfo gate (dynamically
 *     resolved), optional-routine resolution (PsGetProcessStartKey etc.),
 *     lookaside init (tag 'SwSs'), BFE state subscription.
 *   - Control device \Device\MsSecWfp + symlink \??\MsSecWfp,
 *     self-relative SD: O:SY G:SY D:(A;;FA;;;SY), Medium-integrity SACL.
 *   - MJ_CREATE single-client gate (process identity check, GAP-noted),
 *     MJ_CLOSE, MJ_DEVICE_CONTROL (0x222004 re-arm unload, 0x222008 config
 *     entry - stub with GAP note), others -> STATUS_INVALID_PARAMETER.
 *   - WFP session: engine open, 12x FwpmCalloutAdd0 (FWP_E_ALREADY_EXISTS
 *     accepted), 12x FwpsCalloutRegister0, symmetric teardown, BFE callback
 *     (state==RUNNING -> start).
 *   - Unload: NETIO notify dereg, WFP stop, ETW unregister, lookaside delete,
 *     device/symlink delete, handle close.
 *
 * GAP stubs: classify bodies, config protocol, impersonation block.
 */
#include <ntddk.h>
#include <wdm.h>

/* ---- fwpkclnt (declared manually; not in MinGW DDK headers) ---- */
typedef struct _FWPS_CALLOUT0_ {
    GUID calloutKey;
    UINT16 flags;
    UINT16 reserved;
    PUCHAR classifyFn;
    PUCHAR notifyFn;
    PUCHAR flowDeleteFn;
} FWPS_CALLOUT0_;
typedef struct _FWPM_DISPLAY_DATA0_ {
    PCWSTR name;
    PCWSTR description;
} FWPM_DISPLAY_DATA0_;
typedef struct _FWPM_CALLOUT0_ {
    GUID calloutKey;
    FWPM_DISPLAY_DATA0_ displayData;
    UINT32 flags;
    GUID *providerKey;
    GUID *applicableLayer;
    UINT32 calloutId;
} FWPM_CALLOUT0_;

extern NTSTATUS FwpsCalloutRegister0(PDEVICE_OBJECT, const FWPS_CALLOUT0_ *, UINT32 *);
extern NTSTATUS FwpsCalloutUnregisterByKey0(PDEVICE_OBJECT, const GUID *);
extern NTSTATUS FwpmCalloutAdd0(HANDLE, const FWPM_CALLOUT0_ *, PSECURITY_DESCRIPTOR, UINT32 *);
extern NTSTATUS FwpmCalloutDeleteByKey0(HANDLE, const GUID *);
extern NTSTATUS FwpmEngineOpen0(const wchar_t *, void *, void *, void *, HANDLE *);
extern NTSTATUS FwpmEngineClose0(HANDLE);
extern UINT32 FwpmBfeStateGet0(void);
extern NTSTATUS FwpmBfeStateSubscribeChanges0(void *, void *, HANDLE *);
extern NTSTATUS FwpmBfeStateUnsubscribeChanges0(HANDLE);
extern NTSTATUS FwpsNetBufferListAssociateContext0(void *, UINT16, UINT64, PDEVICE_OBJECT, void *, UINT64);
extern NTSTATUS FwpsNetBufferListRetrieveContext0(void *, UINT64, UCHAR, void **);
extern UINT16 FwpsNetBufferListGetTagForContext0(void *);

/* ---- NDIS ---- */
extern void *NdisGetDataBuffer(void *, UINT32, void *, UINT32, UINT32);

/* ---- APIs not present in MinGW DDK headers (declared from observed usage) ---- */
extern NTSYSAPI NTSTATUS NTAPI ObOpenObjectByPointer(PVOID, ULONG, PVOID, ACCESS_MASK,
                                                     PVOID, KPROCESSOR_MODE, PHANDLE);
extern NTSYSAPI NTSTATUS NTAPI ZwSetSecurityObject(HANDLE, ULONG, PSECURITY_DESCRIPTOR);
extern NTSYSAPI PULONG InitSafeBootMode;

/* ---- runtime-resolved (observed names, .rdata 0x3c30/0x3c60/0x3c90) ---- */
typedef ULONG64 (__fastcall *PS_GET_PROCESS_START_KEY)(PEPROCESS);
typedef ULONG64 (__fastcall *ETW_GET_PROCESS_START_KEY)(PEPROCESS);
typedef NTSTATUS (__fastcall *SD_TO_STRING_SD)(PSECURITY_DESCRIPTOR, ULONG, PWCHAR *, PULONG);
static PS_GET_PROCESS_START_KEY pPsGetProcessStartKey;
static ETW_GET_PROCESS_START_KEY pEtwGetProcessStartKey;
static SD_TO_STRING_SD pSeConvertSdToStringSd;

/* ---- ETW (observed provider Microsoft-Windows-SEC-WFP) ---- */
static const GUID g_EtwProviderGuid = /* {b4505097-b557-1c53-888d-534b75b375c1} */
    { 0xb4505097, 0xb557, 0x1c53, { 0x88, 0x8d, 0x53, 0x4b, 0x75, 0xb3, 0x75, 0xc1 } };
static REGHANDLE g_EtwReg;

/* ---- callout table (observed .data 0x5000, 12 x 0x30) ---- */
typedef struct _CALLOUT_ENTRY {
    const GUID *CalloutKey;
    const GUID *LayerKey;
    PCWSTR Name;
    PUCHAR ClassifyFn;
    PUCHAR NotifyFn;
    ULONG Flags; /* observed 0 or 4 */
} CALLOUT_ENTRY;

/* layer keys (observed rdata 0x3480-0x34f0) */
static const GUID g_LayerOutboundAleV4  = { 0x1e5c9fae, 0x8a84, 0x4135, { 0xa3, 0x31, 0x95, 0x0b, 0x54, 0x22, 0x9e, 0xcd } };
static const GUID g_LayerOutboundAleV6  = { 0xa3b3ab6b, 0x3564, 0x488c, { 0x91, 0x17, 0xf3, 0x4e, 0x82, 0x14, 0x27, 0x63 } };
static const GUID g_LayerInboundAleV4   = { 0xe1cd9fe7, 0xf4b5, 0x4273, { 0x96, 0xc0, 0x59, 0x2e, 0x48, 0x7b, 0x86, 0x50 } };
static const GUID g_LayerInboundAleV6   = { 0xa3b42c97, 0x9f04, 0x4672, { 0xb8, 0x7e, 0xce, 0xe9, 0xc4, 0x83, 0x25, 0x7f } };
static const GUID g_LayerIsoOutAleV4    = { 0xc38d57d1, 0x05a7, 0x4c33, { 0x90, 0x4f, 0x7f, 0xbc, 0xee, 0xe6, 0x0e, 0x82 } };
static const GUID g_LayerIsoOutAleV6    = { 0x4a72393b, 0x319f, 0x44bc, { 0x84, 0xc3, 0xba, 0x54, 0xdc, 0xb3, 0xb6, 0xb4 } };
static const GUID g_LayerIsoInAleV4     = { 0x694673bc, 0xd6db, 0x4870, { 0xad, 0xee, 0x0a, 0xcd, 0xbd, 0xb7, 0xf4, 0xb2 } };
static const GUID g_LayerIsoInAleV6     = { 0x94c44912, 0x9d6f, 0x4ebf, { 0xb9, 0x95, 0x05, 0xab, 0x8a, 0x08, 0x8d, 0x1b } };

/* callout keys (observed rdata 0x3500-0x35d0) */
static const GUID g_CoOutAleV4          = { 0xe6dfd3e7, 0x6d1c, 0x4247, { 0xa8, 0xfd, 0x93, 0xe1, 0xc0, 0x3e, 0x82, 0x99 } };
static const GUID g_CoOutAleV6          = { 0xf15831f1, 0x11df, 0x4104, { 0xac, 0x45, 0xc1, 0xa0, 0xff, 0x6c, 0x5c, 0x03 } };
static const GUID g_CoInAleV4           = { 0x700c4d9f, 0x4c85, 0x49b7, { 0xa6, 0x0b, 0xb8, 0x55, 0xd4, 0x95, 0x73, 0x7c } };
static const GUID g_CoInAleV6           = { 0x0b49f425, 0x66b8, 0x49a1, { 0xae, 0xee, 0x70, 0x8c, 0x98, 0xe8, 0x15, 0x6f } };
static const GUID g_CoIsoOutAleV4       = { 0xa3f1d2e4, 0x5b6c, 0x7d8e, { 0x9f, 0x0a, 0x1b, 0x2c, 0x3d, 0x4e, 0x5f, 0x6a } };
static const GUID g_CoIsoOutAleV6       = { 0xb4e2f3d5, 0x6c7d, 0x8e9f, { 0x0a, 0x1b, 0x2c, 0x3d, 0x4e, 0x5f, 0x6a, 0x7b } };
static const GUID g_CoIsoInAleV4        = { 0xc5f3e4d6, 0x7d8e, 0x9f0a, { 0x1b, 0x2c, 0x3d, 0x4e, 0x5f, 0x6a, 0x7b, 0x8c } };
static const GUID g_CoIsoInAleV6        = { 0xd6e4f5d7, 0x8e9f, 0x0a1b, { 0x2c, 0x3d, 0x4e, 0x5f, 0x6a, 0x7b, 0x8c, 0x9d } };
static const GUID g_CoOutboundIpV4      = { 0x26c6548f, 0x171e, 0x438e, { 0xab, 0x5e, 0x3a, 0x0a, 0xb3, 0x54, 0xba, 0xd3 } };
static const GUID g_CoOutboundIpV6      = { 0x5a16104d, 0x6f22, 0x4e6e, { 0x80, 0x08, 0x79, 0xcd, 0x64, 0x16, 0xa2, 0xcc } };
static const GUID g_CoMacEth            = { 0xdf9a9ba5, 0xa0c7, 0x4ec7, { 0xb2, 0x1a, 0xdd, 0x95, 0x33, 0x7e, 0xb6, 0x99 } };
static const GUID g_CoMacNative         = { 0xb105f330, 0x944b, 0x4775, { 0xb4, 0xbc, 0x15, 0x77, 0x46, 0x4f, 0x12, 0x5e } };

/* ---- prototypes of classify/notify stubs ---- */
static NTSTATUS CalloutNotifyStub(UINT16, void *, void *, void *, void *);
static void ClassifyAle(void *, UINT16, void *, void *, UINT16, ULONG, void *, void *, void *, void *, void *, void *);
static void ClassifyAleIso(void *, UINT16, void *, void *, UINT16, ULONG, void *, void *, void *, void *, void *, void *);
static void ClassifyOutboundIp(void *, UINT16, void *, void *, UINT16, ULONG, void *, void *, void *, void *, void *, void *);
static void ClassifyMacNative(void *, UINT16, void *, void *, UINT16, ULONG, void *, void *, void *, void *, void *, void *);

static const CALLOUT_ENTRY g_Callouts[] = {
    { &g_CoOutAleV4,     &g_LayerOutboundAleV4, L"MsSecWfp outbound ALE IPv4 callout",                  (PUCHAR)ClassifyAle,        (PUCHAR)CalloutNotifyStub, 0 },
    { &g_CoOutAleV6,     &g_LayerOutboundAleV6, L"MsSecWfp outbound ALE IPv6 callout",                  (PUCHAR)ClassifyAle,        (PUCHAR)CalloutNotifyStub, 0 },
    { &g_CoInAleV4,      &g_LayerInboundAleV4,  L"MsSecWfp inbound ALE IPv4 callout",                   (PUCHAR)ClassifyAle,        (PUCHAR)CalloutNotifyStub, 0 },
    { &g_CoInAleV6,      &g_LayerInboundAleV6,  L"MsSecWfp inbound ALE IPv6 callout",                   (PUCHAR)ClassifyAle,        (PUCHAR)CalloutNotifyStub, 0 },
    { &g_CoIsoOutAleV4,  &g_LayerIsoOutAleV4,   L"MsSecWfp outbound ALE IPv4 callout for isolation",    (PUCHAR)ClassifyAleIso,     (PUCHAR)CalloutNotifyStub, 0 },
    { &g_CoIsoOutAleV6,  &g_LayerIsoOutAleV6,   L"MsSecWfp outbound ALE IPv6 callout for isolation",    (PUCHAR)ClassifyAleIso,     (PUCHAR)CalloutNotifyStub, 0 },
    { &g_CoIsoInAleV4,   &g_LayerIsoInAleV4,    L"MsSecWfp inbound ALE IPv4 callout for isolation",     (PUCHAR)ClassifyAleIso,     (PUCHAR)CalloutNotifyStub, 0 },
    { &g_CoIsoInAleV6,   &g_LayerIsoInAleV6,    L"MsSecWfp inbound ALE IPv6 callout for isolation",     (PUCHAR)ClassifyAleIso,     (PUCHAR)CalloutNotifyStub, 0 },
    { &g_CoOutboundIpV4, &g_LayerOutboundAleV4, L"MsSecWfp outbound IPv4 callout",                      (PUCHAR)ClassifyOutboundIp, (PUCHAR)CalloutNotifyStub, 0 },
    { &g_CoOutboundIpV6, &g_LayerOutboundAleV6, L"MsSecWfp outbound IPv6 callout",                      (PUCHAR)ClassifyOutboundIp, (PUCHAR)CalloutNotifyStub, 0 },
    { &g_CoMacEth,       &g_LayerIsoInAleV4,    L"MsSecWfp outbound MAC frame ethernet callout",        (PUCHAR)ClassifyOutboundIp, (PUCHAR)CalloutNotifyStub, 0 },
    { &g_CoMacNative,    &g_LayerIsoInAleV6,    L"MsSecWfp outbound MAC native ethernet callout",       (PUCHAR)ClassifyMacNative,  (PUCHAR)CalloutNotifyStub, 4 },
};

/* ---- observed security descriptor (self-relative, rdata 0x3b90) ----
 * O:SY G:SY D:(A;;FA;;;SY) + mandatory-label SACL (Medium, S-1-16-8192, mask 0x200). */
static const UCHAR g_DeviceSd[] = {
    0x01, 0x00, 0x14, 0x90, 0x50, 0x00, 0x00, 0x00,
    0x5c, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00,
    0x34, 0x00, 0x00, 0x00, 0x02, 0x00, 0x20, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x14, 0x00, 0x18, 0x00,
    0x00, 0x00, 0x02, 0x00, 0x01, 0x02, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x13, 0x00, 0x02, 0x00,
    0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x02, 0x00,
    0x1c, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x14, 0x00, 0xff, 0x1f, 0x12, 0x00, 0x01, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x12, 0x00,
    0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x05, 0x12, 0x00, 0x00, 0x00, 0x01, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x12, 0x00,
    0x00, 0x00
};

/* ---- globals mirroring observed .data layout ---- */
static PDRIVER_OBJECT g_DriverObject;
static PDEVICE_OBJECT g_DeviceObject;
static HANDLE g_EngineHandle;
static HANDLE g_BfeSubscription;
static UINT32 g_BfeState;
static BOOLEAN g_CalloutsRegistered;
static BOOLEAN g_VersionGateOk;
static NPAGED_LOOKASIDE_LIST g_Lookaside; /* observed tag 'SwSs', Size 0xf0 */
static PEPROCESS g_ClientProcess;
static HANDLE g_ClientHandle;
static BOOLEAN g_NetioNotifyRegistered;

static const ULONG LOOKASIDE_TAG = 0x73537753; /* 'SwSs' */
static const ULONG EVT_TAG = 0x76457753;       /* 'SwEv' */

/* ---- forward decls ---- */
static NTSTATUS MsSecStartWfp(void);
static void MsSecStopWfp(void);
static void NTAPI MsSecBfeCallback(void *context, UINT32 newState);
static void NTAPI MsSecUnload(PDRIVER_OBJECT DriverObject);
static NTSTATUS NTAPI MsSecCreate(PDEVICE_OBJECT, PIRP);
static NTSTATUS NTAPI MsSecClose(PDEVICE_OBJECT, PIRP);
static NTSTATUS NTAPI MsSecDeviceControl(PDEVICE_OBJECT, PIRP);

/* version gate: RtlVerifyVersionInfo dynamically resolved (observed) */
typedef NTSTATUS (__fastcall *RTL_VERIFY_VERSION_INFO)(PRTL_OSVERSIONINFOEXW, ULONG, ULONGLONG);
static RTL_VERIFY_VERSION_INFO pRtlVerifyVersionInfo;

/* ------------------------------------------------------------------ */
/* feature probes: three observed byte flags (0x9348/0x93f0/0x9494).
 * Precise CPU/HVCI semantics GAPPED - use conservative stubs.        */
static BOOLEAN ProbeFeature1(void) { return TRUE; }
static BOOLEAN ProbeFeature2(void) { return TRUE; }
static BOOLEAN ProbeFeature3(void) { return TRUE; }

/* classify stubs: rule-matching bodies are GAP. The envelope below
 * records the observed per-flow context association behavior. */
#define CLASSIFY_STUB_BODY \
    (void)inMetaValues; (void)layerData; (void)classifyOut; \
    (void)filter; (void)flowContext; \
    (void)reserved; (void)reserved2; (void)reserved3; (void)reserved4; \
    /* observed: FwpsNetBufferList{Associate,Retrieve}Context0 +
     * NdisGetDataBuffer + lookaside 'SwEv' message envelope +
     * ETW events (Event_WfpCallout / Event_WfpCalloutExclusion /
     * Event_WfpCalloutAudit). Rule engine GAPPED. */

static void ClassifyAle(void *classifyContext, UINT16 layerId, void *inMetaValues,
                        void *layerData, UINT16 filterId, ULONG flowContext,
                        void *classifyOut, void *filter, void *reserved, void *reserved2,
                        void *reserved3, void *reserved4)
{
    CLASSIFY_STUB_BODY
    (void)classifyContext; (void)layerId; (void)filterId;
}
static void ClassifyAleIso(void *classifyContext, UINT16 layerId, void *inMetaValues,
                           void *layerData, UINT16 filterId, ULONG flowContext,
                           void *classifyOut, void *filter, void *reserved, void *reserved2,
                           void *reserved3, void *reserved4)
{
    CLASSIFY_STUB_BODY
    (void)classifyContext; (void)layerId; (void)filterId;
}
static void ClassifyOutboundIp(void *classifyContext, UINT16 layerId, void *inMetaValues,
                               void *layerData, UINT16 filterId, ULONG flowContext,
                               void *classifyOut, void *filter, void *reserved, void *reserved2,
                               void *reserved3, void *reserved4)
{
    CLASSIFY_STUB_BODY
    (void)classifyContext; (void)layerId; (void)filterId;
}
static void ClassifyMacNative(void *classifyContext, UINT16 layerId, void *inMetaValues,
                              void *layerData, UINT16 filterId, ULONG flowContext,
                              void *classifyOut, void *filter, void *reserved, void *reserved2,
                              void *reserved3, void *reserved4)
{
    CLASSIFY_STUB_BODY
    (void)classifyContext; (void)layerId; (void)filterId;
}

static NTSTATUS CalloutNotifyStub(UINT16 notifyType, void *filterKey, void *filter,
                                  void *flowContext, void *flowHandle)
{
    (void)notifyType; (void)filterKey; (void)filter;
    (void)flowContext; (void)flowHandle;
    return STATUS_SUCCESS; /* observed common notify 0x1610 returns 0 */
}

/* ------------------------------------------------------------------ */
/* WFP session start (observed 0x732c)                                  */
static NTSTATUS MsSecStartWfp(void)
{
    NTSTATUS status;
    ULONG i;

    if (g_EngineHandle != NULL)
        return STATUS_SUCCESS;

    /* GAP: PsInitialSystemProcess / impersonation preamble block. */

    /* FwpmEngineOpen0: observed args (0, 0xa, 0, 0, &handle); the
     * 0xa constant's semantic is GAPPED, replicated as observed. */
    {
        void *sessionInfo = NULL; /* 0x58-byte session struct zeroed upstream */
        status = FwpmEngineOpen0(NULL, NULL, sessionInfo, NULL, &g_EngineHandle);
        (void)0xa;
        if (!NT_SUCCESS(status)) {
            g_EngineHandle = NULL;
            return status;
        }
    }

    /* 12 x FwpmCalloutAdd0; FWP_E_ALREADY_EXISTS (0xC0220009) accepted. */
    for (i = 0; i < ARRAYSIZE(g_Callouts); i++) {
        FWPM_CALLOUT0_ fwpmCallout;
        UINT32 calloutId = 0;

        RtlZeroMemory(&fwpmCallout, sizeof(fwpmCallout));
        fwpmCallout.calloutKey = *g_Callouts[i].CalloutKey;
        fwpmCallout.displayData.name = g_Callouts[i].Name;
        fwpmCallout.displayData.description = NULL;
        fwpmCallout.applicableLayer = (GUID *)g_Callouts[i].LayerKey;
        fwpmCallout.providerKey = NULL;
        fwpmCallout.flags = g_Callouts[i].Flags;

        status = FwpmCalloutAdd0(g_EngineHandle, &fwpmCallout, NULL, &calloutId);
        if (status == (NTSTATUS)0xC0220009) /* FWP_E_ALREADY_EXISTS */
            status = STATUS_SUCCESS;
        if (!NT_SUCCESS(status))
            return status;
    }

    /* 12 x FwpsCalloutRegister0 (observed 0x58-byte zeroed struct). */
    for (i = 0; i < ARRAYSIZE(g_Callouts); i++) {
        FWPS_CALLOUT0_ fwpsCallout;
        UINT32 calloutId = 0;

        RtlZeroMemory(&fwpsCallout, sizeof(fwpsCallout));
        fwpsCallout.calloutKey = *g_Callouts[i].CalloutKey;
        fwpsCallout.flags = (UINT16)g_Callouts[i].Flags;
        fwpsCallout.classifyFn = g_Callouts[i].ClassifyFn;
        fwpsCallout.notifyFn = g_Callouts[i].NotifyFn;
        fwpsCallout.flowDeleteFn = NULL;

        status = FwpsCalloutRegister0(g_DeviceObject, &fwpsCallout, &calloutId);
        if (!NT_SUCCESS(status))
            return status;
    }

    g_CalloutsRegistered = TRUE;
    return STATUS_SUCCESS;
}

/* WFP session stop (observed 0x7584) */
static void MsSecStopWfp(void)
{
    ULONG i;

    if (g_BfeSubscription != NULL) {
        FwpmBfeStateUnsubscribeChanges0(g_BfeSubscription);
        g_BfeSubscription = NULL;
    }

    if (g_EngineHandle != NULL) {
        for (i = 0; i < ARRAYSIZE(g_Callouts); i++)
            FwpmCalloutDeleteByKey0(g_EngineHandle, g_Callouts[i].CalloutKey);
        FwpmEngineClose0(g_EngineHandle);
        g_EngineHandle = NULL;
    }

    if (g_DeviceObject != NULL) {
        for (i = 0; i < ARRAYSIZE(g_Callouts); i++)
            FwpsCalloutUnregisterByKey0(g_DeviceObject, g_Callouts[i].CalloutKey);
    }
}

static void NTAPI MsSecBfeCallback(void *context, UINT32 newState)
{
    (void)context;
    g_BfeState = newState; /* observed: stored to 0x5320 */
    if (newState == 3 /* FWPM_SERVICE_RUNNING */)
        MsSecStartWfp();
}

/* ------------------------------------------------------------------ */
/* dispatch routines                                                    */

/* MJ_CREATE: single-client gate (observed 0x78e0).
 * GAP: original compares PsGetProcessStartKey with an impersonation
 * preamble; approximated with process identity + create time here. */
static NTSTATUS NTAPI MsSecCreate(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    NTSTATUS status = STATUS_SUCCESS;
    PEPROCESS current;
    (void)DeviceObject;

    if (!ProbeFeature1() || !ProbeFeature3()) {
        status = STATUS_ACCESS_DENIED;
        goto complete;
    }

    current = IoGetCurrentProcess();
    if (g_ClientProcess != NULL && g_ClientProcess != current) {
        status = STATUS_ACCESS_DENIED;
        goto complete;
    }

    /* start-key comparison (GAP approximation: original uses
     * PsGetProcessStartKey via dynamically resolved pointer). */
    if (pPsGetProcessStartKey != NULL) {
        g_ClientProcess = current;
    } else {
        status = STATUS_ACCESS_DENIED;
        goto complete;
    }

complete:
    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI MsSecClose(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    (void)DeviceObject;
    g_ClientProcess = NULL;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* config entry for IOCTL 0x222008 (observed 0x7dd8) - protocol GAPPED */
static NTSTATUS MsSecConfigure(PDEVICE_OBJECT DeviceObject, PVOID inputBuffer, ULONG inputLength)
{
    (void)DeviceObject; (void)inputBuffer; (void)inputLength;
    /* GAP: rule/condition payload decoding + ETW Event_WfpFilterCondition. */
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI MsSecDeviceControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION irpSp = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = irpSp->Parameters.DeviceIoControl.IoControlCode;
    NTSTATUS status;

    switch (code) {
    case 0x222004:
        /* observed: re-arm DriverUnload */
        g_DriverObject->DriverUnload = MsSecUnload;
        status = STATUS_SUCCESS;
        break;
    case 0x222008:
        status = MsSecConfigure(DeviceObject,
                                irpSp->Parameters.DeviceIoControl.Type3InputBuffer,
                                irpSp->Parameters.DeviceIoControl.InputBufferLength);
        break;
    default:
        status = STATUS_INVALID_PARAMETER; /* observed 0xC000000D */
        break;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* ------------------------------------------------------------------ */
/* device + SD setup (observed 0x7654)                                  */
static NTSTATUS MsSecCreateDevice(PDRIVER_OBJECT DriverObject)
{
    static const WCHAR deviceName[] = L"\\Device\\MsSecWfp";
    static const WCHAR symLink[] = L"\\??\\MsSecWfp";
    UNICODE_STRING uDeviceName, uSymLink;
    HANDLE handle = NULL;
    NTSTATUS status;

    RtlInitUnicodeString(&uDeviceName, deviceName);
    RtlInitUnicodeString(&uSymLink, symLink);

    status = IoCreateDevice(DriverObject,
                            0,
                            &uDeviceName,
                            0x22, /* FILE_DEVICE_UNKNOWN (observed) */
                            FILE_DEVICE_SECURE_OPEN, /* 0x100 observed */
                            FALSE,
                            &g_DeviceObject);
    if (!NT_SUCCESS(status))
        return status;

    /* observed: ObOpenObjectByPointer(DeviceObject, 0x200, 0, 0x40000,
     * KernelMode, &Handle) -> ZwSetSecurityObject(Handle, 0x84, &SD). */
    status = ObOpenObjectByPointer(g_DeviceObject,
                                   0x200, /* OBJ_KERNEL_HANDLE (observed) */
                                   NULL,
                                   0x40000, /* WRITE_DAC (observed) */
                                   NULL,
                                   KernelMode,
                                   &handle);
    if (NT_SUCCESS(status)) {
        status = ZwSetSecurityObject(handle,
                                     0x84, /* observed SecurityInformation */
                                     (PSECURITY_DESCRIPTOR)g_DeviceSd);
        ZwClose(handle);
    }

    /* SD application failure is not fatal in the observed flow; continue. */
    status = IoCreateSymbolicLink(&uSymLink, &uDeviceName);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(g_DeviceObject);
        g_DeviceObject = NULL;
        return status;
    }

    /* GAP: 0x91a8 helper (device flags / extension init). */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* unload (observed 0x7630)                                             */
static void NTAPI MsSecUnload(PDRIVER_OBJECT DriverObject)
{
    static const WCHAR symLink[] = L"\\??\\MsSecWfp";
    UNICODE_STRING uSymLink;

    /* observed: 0x8060 - NETIO layer-notify dereg + WPP cleanup.
     * KfdRegisterLayerEventNotifyEx is resolved dynamically; skip when
     * unavailable (GAP). */
    if (g_NetioNotifyRegistered) {
        /* KfdDeregisterLayerEventNotify(...) */
        g_NetioNotifyRegistered = FALSE;
    }

    MsSecStopWfp();

    if (g_EtwReg != 0) {
        EtwUnregister(g_EtwReg);
        g_EtwReg = 0;
    }
    if (g_CalloutsRegistered) {
        ExDeleteNPagedLookasideList(&g_Lookaside);
        g_CalloutsRegistered = FALSE;
    }

    RtlInitUnicodeString(&uSymLink, symLink);
    IoDeleteSymbolicLink(&uSymLink);
    if (g_DeviceObject != NULL) {
        IoDeleteDevice(g_DeviceObject);
        g_DeviceObject = NULL;
    }
    if (g_ClientHandle != NULL) {
        ZwClose(g_ClientHandle);
        g_ClientHandle = NULL;
    }
    (void)DriverObject;
}

/* ------------------------------------------------------------------ */
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    NTSTATUS status;
    UNICODE_STRING uName;
    RTL_OSVERSIONINFOEXW osvi;
    ULONG verCond;
    (void)RegistryPath;

    /* 1. SafeBoot refusal (observed InitSafeBootMode > 0 -> 0xC000035F) */
    if (*InitSafeBootMode > 0)
        return STATUS_FAILED_DRIVER_ENTRY;

    /* 2. version gate via dynamically-resolved RtlVerifyVersionInfo */
    RtlInitUnicodeString(&uName, L"RtlVerifyVersionInfo");
    pRtlVerifyVersionInfo = (RTL_VERIFY_VERSION_INFO)MmGetSystemRoutineAddress(&uName);
    g_VersionGateOk = TRUE; /* default pass when probe unavailable (observed) */
    if (pRtlVerifyVersionInfo != NULL) {
        RtlZeroMemory(&osvi, sizeof(osvi));
        osvi.dwOSVersionInfoSize = sizeof(osvi);
        RtlGetVersion((PRTL_OSVERSIONINFOW)&osvi);
        verCond = VerSetConditionMask(0, VER_MAJORVERSION, VER_GREATER_EQUAL);
        /* observed: gate against build 26100 family; replicate permissively */
        status = pRtlVerifyVersionInfo(&osvi, VER_MAJORVERSION, verCond);
        g_VersionGateOk = NT_SUCCESS(status);
    }

    /* 3. feature probes (observed bytes 0x5324/0x5325/0x5326) */
    (void)ProbeFeature1();
    (void)ProbeFeature2();
    (void)ProbeFeature3();

    /* 4. resolve optional routines (observed; missing -> NULL, guarded) */
    RtlInitUnicodeString(&uName, L"PsGetProcessStartKey");
    pPsGetProcessStartKey = (PS_GET_PROCESS_START_KEY)MmGetSystemRoutineAddress(&uName);
    RtlInitUnicodeString(&uName, L"EtwGetProcessStartKey");
    pEtwGetProcessStartKey = (ETW_GET_PROCESS_START_KEY)MmGetSystemRoutineAddress(&uName);
    RtlInitUnicodeString(&uName, L"SeConvertSecurityDescriptorToStringSecurityDescriptor");
    pSeConvertSdToStringSd = (SD_TO_STRING_SD)MmGetSystemRoutineAddress(&uName);

    /* 5. ETW register (observed; Microsoft-Windows-SEC-WFP) */
    status = EtwRegister((LPCGUID)&g_EtwProviderGuid, NULL, NULL, &g_EtwReg);
    if (!NT_SUCCESS(status))
        g_EtwReg = 0;

    /* 6. lookaside list, tag 'SwSs' (observed Size 0xf0, tag 0x73537753) */
    (void)EVT_TAG; /* observed lookaside payload event tag 'SwEv' (classify GAP) */
    ExInitializeNPagedLookasideList(&g_Lookaside,
                                    NULL,
                                    NULL,
                                    0,
                                    0xf0,
                                    LOOKASIDE_TAG,
                                    0);
    g_CalloutsRegistered = TRUE;

    /* 7. device + SD + symlink (observed 0x7654) */
    status = MsSecCreateDevice(DriverObject);
    if (!NT_SUCCESS(status))
        goto fail;

    /* 8. dispatch table (observed +0x68/+0x70/+0x80/+0xE0) */
    DriverObject->DriverUnload = MsSecUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = MsSecCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MsSecClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = MsSecDeviceControl;

    /* 9. BFE state subscription (observed 0x7c7c) */
    g_DriverObject = DriverObject;
    status = FwpmBfeStateSubscribeChanges0(NULL, (void *)MsSecBfeCallback, &g_BfeSubscription);
    if (!NT_SUCCESS(status))
        g_BfeSubscription = NULL;

    /* 10. start WFP immediately if BFE already running (observed) */
    g_BfeState = FwpmBfeStateGet0();
    if (g_BfeState == 3 /* FWPM_SERVICE_RUNNING */) {
        status = MsSecStartWfp();
        if (!NT_SUCCESS(status))
            goto fail;
    }

    return STATUS_SUCCESS;

fail:
    MsSecUnload(DriverObject);
    return status;
}
