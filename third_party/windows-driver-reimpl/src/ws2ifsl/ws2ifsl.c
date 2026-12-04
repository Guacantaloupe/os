/*
 * ws2ifsl.c — Clean-room C reimplementation of Microsoft's ws2ifsl.sys
 *             ("Winsock2 IFS Layer" 10.0.26100.9974)
 *
 * Methodology: import table driven. No Microsoft source or decompiler output
 * used. Evidence: ../../analysis/ws2ifsl_analysis.md
 *
 * What the driver is: the Winsock2 installable-file-system layer. What makes it
 * unusual is what it does NOT import: there is no IoCreateDevice, no
 * IoAttachDeviceToDeviceStack and no IofCallDriver, so it does not own a device
 * stack at all. Instead it is called through an interface and answers requests:
 *
 *     ExGetPreviousMode                 - decide whether an incoming request came
 *                                         from user or kernel mode before
 *                                         touching the caller's buffers
 *     RtlInitUnicodeString              - its published name
 *     IofCompleteRequest                - completes the requests it is handed
 *     the seven Wil Rtl*Feature* entries - staged rollout plus usage accounting
 *                                         (fourth hit of methodology item 20,
 *                                         after acpidev, msisadrv and devmap)
 *
 * Documented gaps (marked inline):
 *  - The registering party and the callback table layout.
 *  - The request kinds and their argument encoding.
 *  - Which buffer fields are probed after ExGetPreviousMode.
 *  - The Wil feature ids.
 *  - How it relates to afd.sys and tcpip.sys.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* Wil feature management: absent from the shipped DDK headers. */
NTKERNELAPI NTSTATUS NTAPI RtlRegisterFeatureUsageProvider(PVOID Provider, PVOID Context);
NTKERNELAPI NTSTATUS NTAPI RtlUnregisterFeatureUsageProvider(PVOID Provider);
NTKERNELAPI NTSTATUS NTAPI RtlArmFeatureUsageProviderFlushNotification(PVOID Provider);
NTKERNELAPI NTSTATUS NTAPI RtlRecordFeatureUsage(PVOID Provider, ULONG FeatureId);
NTKERNELAPI NTSTATUS NTAPI RtlQueryFeatureConfiguration(ULONG FeatureId, PVOID Configuration,
                                                        PVOID State);
NTKERNELAPI ULONGLONG NTAPI RtlQueryFeatureConfigurationChangeStamp(VOID);
NTKERNELAPI NTSTATUS NTAPI RtlRegisterFeatureConfigurationChangeNotification(PVOID Callback,
                                                                             PVOID Context,
                                                                             PVOID Registration);
NTKERNELAPI NTSTATUS NTAPI RtlUnregisterFeatureConfigurationChangeNotification(PVOID Registration);

#define WS_POOL_TAG 0x32467357u   /* 'Ws2F' */

typedef struct _WS_REQUEST {
    ULONG   Operation;
    PVOID   UserBuffer;
    ULONG   UserLength;
} WS_REQUEST, *PWS_REQUEST;

typedef struct _WS_STATE {
    UNICODE_STRING  PublishedName;
    PVOID           FeatureUsageProvider;
    PVOID           FeatureChangeRegistration;
} WS_STATE, *PWS_STATE;

static WS_STATE g_Ws;

/* ------------------------------------------------------------------ */
/* Caller-mode handling                                               */
/* ------------------------------------------------------------------ */

/*
 * The one thing the import list says about request handling: the driver asks
 * for the previous mode before touching caller memory. That is the standard
 * ProbeForRead / ProbeForWrite gate.
 * GAP: which request fields are actually probed.
 */
static NTSTATUS
WsValidateRequest(_In_ PWS_REQUEST Request)
{
    KPROCESSOR_MODE previousMode;
    NTSTATUS status = STATUS_SUCCESS;

    previousMode = ExGetPreviousMode();
    if (previousMode == KernelMode) {
        return STATUS_SUCCESS;      /* trusted caller, no probing */
    }

    if (Request->UserBuffer == NULL || Request->UserLength == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    /* GAP: the original probes specific fields per operation. */
    return status;
}

/* ------------------------------------------------------------------ */
/* Request dispatch                                                   */
/* ------------------------------------------------------------------ */

/*
 * Complete one request handed in by the front end.
 * GAP: the operation table and the argument encoding.
 */
static NTSTATUS
WsDispatchRequest(_In_ PIRP Irp, _In_ PWS_REQUEST Request)
{
    NTSTATUS status;

    status = WsValidateRequest(Request);
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    switch (Request->Operation) {
    default:
        status = STATUS_INVALID_PARAMETER;   /* GAP: operation table */
        break;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* ------------------------------------------------------------------ */
/* Wil feature provider                                               */
/* ------------------------------------------------------------------ */

static NTSTATUS
WsRegisterFeatures(_Inout_ PWS_STATE State)
{
    NTSTATUS status;

    status = RtlRegisterFeatureUsageProvider(&State->FeatureUsageProvider, State);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    (VOID)RtlArmFeatureUsageProviderFlushNotification(&State->FeatureUsageProvider);
    (VOID)RtlRegisterFeatureConfigurationChangeNotification(NULL, State,
                                                            &State->FeatureChangeRegistration);
    return STATUS_SUCCESS;
}

static VOID
WsUnregisterFeatures(_Inout_ PWS_STATE State)
{
    if (State->FeatureChangeRegistration != NULL) {
        (VOID)RtlUnregisterFeatureConfigurationChangeNotification(&State->FeatureChangeRegistration);
        State->FeatureChangeRegistration = NULL;
    }
    if (State->FeatureUsageProvider != NULL) {
        (VOID)RtlUnregisterFeatureUsageProvider(&State->FeatureUsageProvider);
        State->FeatureUsageProvider = NULL;
    }
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ws, sizeof(g_Ws));
    RtlInitUnicodeString(&g_Ws.PublishedName, L"\\Device\\Ws2Ifsl");

    /* No device stack is created: the layer is reached through its interface,
     * which is why no IoCreateDevice appears in the imports. */
    (VOID)WsRegisterFeatures(&g_Ws);
    (VOID)&WsDispatchRequest;
    (VOID)&WsUnregisterFeatures;
    (VOID)DriverObject;
    (VOID)g_Ws.PublishedName;

    return STATUS_SUCCESS;
}