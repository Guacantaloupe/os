/*
 * ucmcx.c — Clean-room C reimplementation of Microsoft's UcmCx.sys
 *            ("USB Connector Manager KMDF Class Extension")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Connector Manager KMDF Class Extension"; four DLLs -
 *    ntoskrnl, WDFLDR, WppRecorder and ksecdd.
 * 2. UCM is Windows' abstraction of a USB Type-C dual-role port. Dual role means one port
 *    can be a HOST (a flash drive plugs in) or a DEVICE (a laptop takes it over); the CC
 *    pins negotiate which, and UCM's job is to make that negotiation visible to the system
 *    and to drive the consequences. This is the top of the three-layer chain finished in
 *    this project: UcmCx here, UcmUcsiCx below it, ucmucsiacpiclient below that, firmware
 *    at the bottom.
 * 3. Two strings are worth the attention:
 *      DualRoleFeatures is a capability mask: can this port host, can it be a device, can
 *          it do both.
 *      TestOverrideLoadUsbHostForPartnerUfpNoUsbData unpacks as TestOverride +
 *          LoadUsbHostForPartner + Ufp + NoUsbData: load the USB host stack even when the
 *          partner is an upstream-facing port and NO USB data role exists. Chargers and
 *          some docks supply power only, and the default is not to load a host stack for
 *          them in order to save power - the switch forces it, for compatibility triage.
 *    It belongs to the same family as the other escape hatches in this project.
 * 4. Why ksecdd: a Type-C port can be told which devices it may accept, as an enterprise
 *    control over pluggable storage. Enforcing that needs certificate and hash checks,
 *    which is the BCrypt path inside ksecdd - the eighth distinct use of ksecdd in this
 *    project, after storport's SED keys, wof and classpnp's hashing, and the rest.
 * 5. The connector state that all three layers together maintain has FIVE dimensions:
 *    connected, orientation, power role, data role and alternate mode. Getting all five
 *    right at once is what makes Type-C support hard.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The role-switch policy.
 *  - The bits in DualRoleFeatures.
 *  - The device-policy verification path.
 *  - Coordination with loading the host and device stacks.
 *  - The complete list of test overrides.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define UCX_POOL_TAG 0x78636d75u   /* 'umcx' */
#define UCX_MAX_CONNECTORS 4

/* Observed strings. */
static const WCHAR g_DeviceFormat[] = L"\\Device\\UcmCx%u";
static const WCHAR g_ValueDualRoleFeatures[] = L"DualRoleFeatures";
static const WCHAR g_TestOverrideHostNoData[] =
    L"TestOverrideLoadUsbHostForPartnerUfpNoUsbData";

/* Dual role capability bits. */
#define UCX_CAP_HOST        0x0001u     /* can act as a host (DFP) */
#define UCX_CAP_DEVICE      0x0002u     /* can act as a device (UFP) */
#define UCX_CAP_DUAL        0x0004u     /* both at once is NOT implied */
#define UCX_CAP_TRY_SRC     0x0008u     /* prefers to source power */
#define UCX_CAP_TRY_SNK     0x0010u     /* prefers to sink power */

typedef enum _UCX_POWER_ROLE {
    UcxPowerRoleSink = 0,
    UcxPowerRoleSource
} UCX_POWER_ROLE;

typedef enum _UCX_DATA_ROLE {
    UcxDataRoleDevice = 0,      /* UFP: we are the device */
    UcxDataRoleHost             /* DFP: we are the host */
} UCX_DATA_ROLE;

typedef struct _UCX_CONNECTOR {
    ULONG           Index;
    ULONG           DualRoleFeatures;
    UCX_POWER_ROLE  PowerRole;
    UCX_DATA_ROLE   DataRole;
    BOOLEAN         Connected;
    BOOLEAN         HostStackLoaded;
    BOOLEAN         DeviceStackLoaded;
    ULONG           SwitchCount;
    PDEVICE_OBJECT  DeviceObject;
} UCX_CONNECTOR, *PUCX_CONNECTOR;

typedef struct _UCX_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UCX_CONNECTOR   Connectors[UCX_MAX_CONNECTORS];
    ULONG           ConnectorCount;
    ULONG           PolicyRejections;
    BOOLEAN         TestOverrideHostNoData;
    EX_RUNDOWN_REF  Rundown;
} UCX_STATE, *PUCX_STATE;

static UCX_STATE g_Ucx;

/* ------------------------------------------------------------------ */
/* Role switching                                                    */
/* ------------------------------------------------------------------ */

/*
 * Switching the data role is not a flag flip: the host stack and the device stack are
 * different drivers, so one has to be unloaded before the other is loaded. Doing it in the
 * wrong order leaves both attached to one port.
 * GAP: the unload/load sequence and the quiesce point between them.
 */
static NTSTATUS
UcxSwitchDataRole(_Inout_ PUCX_STATE State, _Inout_ PUCX_CONNECTOR Connector,
                  _In_ UCX_DATA_ROLE Role)
{
    ULONG requiredCap = (Role == UcxDataRoleHost) ? UCX_CAP_HOST : UCX_CAP_DEVICE;

    if ((Connector->DualRoleFeatures & requiredCap) == 0) {
        return STATUS_UNSUCCESSFUL;     /* this port cannot do that role */
    }
    if (Connector->DataRole == Role) {
        return STATUS_SUCCESS;
    }

    /* Stop the current stack first - never have two attached at once. */
    Connector->HostStackLoaded = FALSE;
    Connector->DeviceStackLoaded = FALSE;

    if (Role == UcxDataRoleHost) {
        Connector->HostStackLoaded = TRUE;
    } else {
        Connector->DeviceStackLoaded = TRUE;
    }

    Connector->DataRole = Role;
    Connector->SwitchCount++;
    (VOID)State;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Attach handling                                                   */
/* ------------------------------------------------------------------ */

/*
 * The power-only case is what the test override exists for. A charger has no data role, so
 * the default is to leave the host stack unloaded and save power; the override forces it
 * loaded so a compatibility problem can be observed.
 */
static NTSTATUS
UcxOnAttach(_Inout_ PUCX_STATE State, _In_ ULONG ConnectorIndex, _In_ BOOLEAN PartnerHasData)
{
    ULONG i;

    for (i = 0; i < State->ConnectorCount; i++) {
        PUCX_CONNECTOR connector = &State->Connectors[i];

        if (connector->Index != ConnectorIndex) {
            continue;
        }

        connector->Connected = TRUE;

        if (!PartnerHasData) {
            /* Power only. Loading a host stack here would be pure waste - unless the test
             * override says otherwise. */
            if (State->TestOverrideHostNoData) {
                connector->HostStackLoaded = TRUE;
                (VOID)g_TestOverrideHostNoData;
            }
            return STATUS_SUCCESS;
        }

        /* A partner that presents data as a device makes us the host. */
        return UcxSwitchDataRole(State, connector, UcxDataRoleHost);
    }
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS
UcxSetPowerRole(_Inout_ PUCX_STATE State, _In_ ULONG ConnectorIndex, _In_ UCX_POWER_ROLE Role)
{
    ULONG i;

    for (i = 0; i < State->ConnectorCount; i++) {
        PUCX_CONNECTOR connector = &State->Connectors[i];

        if (connector->Index != ConnectorIndex) {
            continue;
        }
        connector->PowerRole = Role;
        connector->SwitchCount++;
        (VOID)State;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Device policy                                                     */
/* ------------------------------------------------------------------ */

/*
 * Enterprise policy can restrict which devices a port accepts, which is enforced with the
 * ksecdd certificate and hash path. This is the eighth distinct use of ksecdd in the
 * project.
 * GAP: what the policy evaluates and where it is configured.
 */
static BOOLEAN
UcxDeviceAllowed(_Inout_ PUCX_STATE State, _In_ PCWSTR DeviceId)
{
    if (DeviceId == NULL) {
        State->PolicyRejections++;
        return FALSE;
    }
    /* GAP: the ksecdd-backed verification. */
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UcxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ucx, sizeof(g_Ucx));
    KeInitializeSpinLock(&g_Ucx.Lock);
    ExInitializeRundownProtection(&g_Ucx.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ucx.Self = deviceObject;

    /* A dual-role port that prefers to source power. */
    g_Ucx.Connectors[0].Index = 0;
    g_Ucx.Connectors[0].DualRoleFeatures = UCX_CAP_HOST | UCX_CAP_DEVICE | UCX_CAP_TRY_SRC;
    g_Ucx.ConnectorCount = 1;

    (VOID)UcxSetPowerRole(&g_Ucx, 0, UcxPowerRoleSource);
    (VOID)UcxOnAttach(&g_Ucx, 0, TRUE);         /* a real device: we host it */
    (VOID)UcxDeviceAllowed(&g_Ucx, L"USB\\VID_1234&PID_5678");
    (VOID)UcxOnAttach(&g_Ucx, 0, FALSE);        /* a charger: no data, no host stack */

    (VOID)g_DeviceFormat;
    (VOID)g_ValueDualRoleFeatures;
    /* The class extension registration with KMDF is a GAP: ucmcx.h is not in this header
     * set, so it is recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UcxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UcxPassThrough;
    return STATUS_SUCCESS;
}