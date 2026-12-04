/*
 * ucmucsicx.c — Clean-room C reimplementation of Microsoft's UcmUcsiCx.sys
 *                ("UCM-UCSI KMDF Class Extension")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "UCM-UCSI KMDF Class Extension"; three DLLs - ntoskrnl,
 *    WDFLDR and WppRecorder.
 * 2. This is the counterpart of the driver done last round. The layering is:
 *      UcmUcsiCx        this driver - the state machine and the command semantics
 *      ucmucsiacpiclient  the client - sends those commands out over ACPI _DSM
 *    That confirms last round's inference. There the only substantive string was
 *    UcmUcsiCx, because the semantics were elsewhere; here the string table is the FULL
 *    COMMAND SET.
 * 3. The commands are PpmReset, ConnectorReset, SetNotificationEnable, GetCapability,
 *    GetConnectorCapability and GetAlternateModes - and two that stand out:
 *      GetCamSupported and GetCurrentCam. CAM is the Configured Alternate Mode. They exist
 *      because a Type-C port can carry more than USB: DisplayPort, Thunderbolt or HDMI over
 *      the same connector. That alternate-mode negotiation is the most valuable and the most
 *      complicated capability Type-C has - one cable, both data and a monitor.
 * 4. PpmReset being first is structural: the Platform Policy Manager is global state and
 *    nothing else is valid before it is reset.
 * 5. The full stack, which is the deepest class-extension chain in this project:
 *      UcmCx (connector abstraction) <- UcmUcsiCx (UCSI protocol, this driver)
 *          <- ucmucsiacpiclient (ACPI transport) <- firmware
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The client callback interface.
 *  - Every transition of the connector state machine.
 *  - The alternate-mode negotiation sequence.
 *  - The PPM's global state.
 *  - The interface to UcmCx.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define UX_POOL_TAG 0x63787563u   /* 'cuxc' */
#define UX_MAX_CONNECTORS 4
#define UX_MAX_CAM 4

/* The full UCSI command surface, as the strings name it. */
typedef enum _UX_COMMAND {
    UxPpmReset = 0,
    UxConnectorReset,
    UxSetNotificationEnable,
    UxGetCapability,
    UxGetConnectorCapability,
    UxGetAlternateModes,
    UxGetCamSupported,              /* CAM = Configured Alternate Mode */
    UxGetCurrentCam,
    UxCommandCount
} UX_COMMAND;

/* Connector state machine. NEGOTIATING is where alternate modes get decided. */
typedef enum _UX_CONNECTOR_STATE {
    UxStateDisconnected = 0,
    UxStateConnected,
    UxStateNegotiating,
    UxStateConfigured,
    UxStateError
} UX_CONNECTOR_STATE;

/* One alternate mode a port can carry. */
typedef struct _UX_CAM {
    ULONG   Svid;                   /* Standard or Vendor ID */
    ULONG   ModeIndex;
    BOOLEAN Supported;
    BOOLEAN Active;
} UX_CAM, *PUX_CAM;

typedef struct _UX_CONNECTOR {
    ULONG               Index;
    UX_CONNECTOR_STATE  State;
    UX_CAM              Cams[UX_MAX_CAM];
    ULONG               CamCount;
    ULONG               NotificationsEnabled;
    ULONG               CommandsIssued[UxCommandCount];
} UX_CONNECTOR, *PUX_CONNECTOR;

typedef struct _UX_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UX_CONNECTOR    Connectors[UX_MAX_CONNECTORS];
    ULONG           ConnectorCount;
    ULONG64         CurrentTick;
    ULONG           AlternateModeNegotiations;
    BOOLEAN         PpmReady;
    EX_RUNDOWN_REF  Rundown;
} UX_STATE, *PUX_STATE;

static UX_STATE g_Ux;

/* ------------------------------------------------------------------ */
/* Command dispatch                                                  */
/* ------------------------------------------------------------------ */

/*
 * Every command is issued on behalf of a connector, and the PPM check comes first because
 * the platform policy manager holds the global state. Issuing anything before it is reset
 * would be answered with garbage by firmware.
 * GAP: the client callback invocation that actually carries the command.
 */
static NTSTATUS
UxIssue(_Inout_ PUX_STATE State, _Inout_ PUX_CONNECTOR Connector, _In_ UX_COMMAND Command)
{
    if (!State->PpmReady && Command != UxPpmReset) {
        return STATUS_UNSUCCESSFUL;
    }
    if (Command >= UxCommandCount) {
        return STATUS_INVALID_PARAMETER;
    }

    switch (Command) {
    case UxPpmReset:
        State->PpmReady = TRUE;
        break;
    case UxConnectorReset:
        Connector->State = UxStateDisconnected;
        break;
    case UxSetNotificationEnable:
        Connector->NotificationsEnabled = 1;
        break;
    case UxGetCapability:
    case UxGetConnectorCapability:
        /* Capability tells us the port can do alternate modes at all. */
        break;
    case UxGetAlternateModes:
        Connector->State = UxStateNegotiating;
        break;
    case UxGetCamSupported:
        State->AlternateModeNegotiations++;
        break;
    case UxGetCurrentCam:
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }

    Connector->CommandsIssued[Command]++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Alternate modes                                                   */
/* ------------------------------------------------------------------ */

/*
 * An alternate mode is identified by an SVID - a Standard or Vendor ID - and a mode index
 * within it. DisplayPort has a standard SVID; Thunderbolt and vendor docks have theirs.
 * Only one mode can be active on a connector at a time, which is why activating one
 * deactivates the others.
 */
static NTSTATUS
UxAddCam(_Inout_ PUX_STATE State, _Inout_ PUX_CONNECTOR Connector, _In_ ULONG Svid,
         _In_ ULONG ModeIndex)
{
    KIRQL irql;
    PUX_CAM cam;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (Connector->CamCount >= UX_MAX_CAM) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    cam = &Connector->Cams[Connector->CamCount++];
    RtlZeroMemory(cam, sizeof(*cam));
    cam->Svid = Svid;
    cam->ModeIndex = ModeIndex;
    cam->Supported = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

static NTSTATUS
UxActivateCam(_Inout_ PUX_STATE State, _Inout_ PUX_CONNECTOR Connector, _In_ ULONG Svid)
{
    ULONG i;

    for (i = 0; i < Connector->CamCount; i++) {
        PUX_CAM cam = &Connector->Cams[i];

        if (!cam->Supported) {
            continue;
        }
        cam->Active = (cam->Svid == Svid) ? TRUE : FALSE;
        if (cam->Active) {
            Connector->State = UxStateConfigured;
            (VOID)UxIssue(State, Connector, UxGetCurrentCam);
            return STATUS_SUCCESS;
        }
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    PUX_CONNECTOR connector;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ux, sizeof(g_Ux));
    KeInitializeSpinLock(&g_Ux.Lock);
    ExInitializeRundownProtection(&g_Ux.Rundown);
    g_Ux.CurrentTick = 1000;

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ux.Self = deviceObject;

    g_Ux.Connectors[0].Index = 0;
    g_Ux.Connectors[0].State = UxStateDisconnected;
    g_Ux.ConnectorCount = 1;
    connector = &g_Ux.Connectors[0];

    /* PPM first, then capability, then the alternate-mode dance. */
    (VOID)UxIssue(&g_Ux, connector, UxPpmReset);
    (VOID)UxIssue(&g_Ux, connector, UxGetCapability);
    (VOID)UxAddCam(&g_Ux, connector, 0xFF01, 0);     /* DisplayPort standard SVID */
    (VOID)UxAddCam(&g_Ux, connector, 0x8087, 1);     /* a vendor dock mode */
    (VOID)UxIssue(&g_Ux, connector, UxGetAlternateModes);
    (VOID)UxActivateCam(&g_Ux, connector, 0xFF01);

    /* The class extension registration with KMDF and the client callback table are GAPs:
     * ucmucsicx.h is not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UxPassThrough;
    return STATUS_SUCCESS;
}