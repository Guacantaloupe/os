/*
 * ucmucsiacpiclient.c — Clean-room C reimplementation of Microsoft's
 *                       ucmucsiacpiclient.sys ("UCM-UCSI ACPI Client Driver"
 *                       10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "UCM-UCSI ACPI Client Driver"; three DLLs - ntoskrnl,
 *    WppRecorder and WDFLDR (KMDF). The only substantive string is UcmUcsiCx.
 * 2. The name unpacks as: UCM is the USB Connector Manager, UCSI is the USB Type-C
 *    Connector System Software Interface, ACPI Client means it talks to firmware over
 *    ACPI, and Cx means class extension. So this is a client of the UcmUcsiCx class
 *    extension, and its piece of the work is "how to send UCSI commands over ACPI".
 * 3. UCSI matters because Type-C has CC pins that have to be negotiated: is the thing
 *    plugged in a device or a charger, is the plug upside down, which power level can
 *    be delivered (USB PD), and does this run USB 2, USB 3 or DisplayPort. Before UCSI
 *    every OEM invented private embedded-controller commands and the OS understood
 *    none of them; UCSI makes them standard - GET_CONNECTOR_STATUS,
 *    GET_CONNECTOR_CAPABILITY, GET_CABLE_PROPERTY, SET_NOTIFICATION_ENABLE, PPM_RESET.
 * 4. That is why UcmUcsiCx is the only real string: the COMMAND SEMANTICS belong to the
 *    class extension and this driver only carries them to ACPI. The same division appears
 *    repeatedly in this project - hidbatt imports only BATTC and HIDPARSE, percsas3i
 *    imports only storport. The class layer takes the semantics; the client keeps the
 *    transport.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The _DSM argument format carrying a UCSI command.
 *  - The notification path.
 *  - The UCM state machine.
 *  - The division of labour with UcmCx and UcmTcpciCx.
 *  - Where power negotiation decisions are actually made.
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

#define UC_POOL_TAG 0x63756375u   /* 'uccu' */
#define UC_MAX_CONNECTORS 4

/* Observed string: the class extension this driver serves. */
static const WCHAR g_ClassExtension[] = L"UcmUcsiCx";

/* The UCSI commands this client has to carry. */
typedef enum _UC_COMMAND {
    UcPpmReset = 0,
    UcGetConnectorCapability,
    UcGetConnectorStatus,
    UcGetCableProperty,
    UcSetNotificationEnable,
    UcGetAlternateModes,
    UcCommandCount
} UC_COMMAND;

/* The parts of Type-C state that have to be negotiated. */
typedef enum _UC_ORIENTATION {
    UcOrientationNormal = 0,
    UcOrientationFlipped          /* Type-C plugs in either way up */
} UC_ORIENTATION;

typedef enum _UC_POWER_ROLE {
    UcPowerRoleSink = 0,
    UcPowerRoleSource
} UC_POWER_ROLE;

typedef enum _UC_DATA_ROLE {
    UcDataRoleDevice = 0,
    UcDataRoleHost
} UC_DATA_ROLE;

typedef struct _UC_CONNECTOR {
    ULONG               ConnectorIndex;
    BOOLEAN             Connected;
    UC_ORIENTATION      Orientation;
    UC_POWER_ROLE       PowerRole;
    UC_DATA_ROLE        DataRole;
    ULONG               VoltageMv;
    ULONG               CurrentMa;
    BOOLEAN             AlternateModeActive;    /* DisplayPort over Type-C */
    ULONG               NotificationsEnabled;
} UC_CONNECTOR, *PUC_CONNECTOR;

typedef struct _UC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UC_CONNECTOR    Connectors[UC_MAX_CONNECTORS];
    ULONG           ConnectorCount;
    ULONG           CommandsIssued;
    ULONG           Notifications;
    ULONG           AcpiFailures;
    BOOLEAN         PpmReady;
    EX_RUNDOWN_REF  Rundown;
} UC_STATE, *PUC_STATE;

static UC_STATE g_Uc;

/* ------------------------------------------------------------------ */
/* ACPI transport                                                    */
/* ------------------------------------------------------------------ */

/*
 * Every UCSI command becomes an ACPI _DSM invocation. The command byte and its payload
 * travel in the argument package; the length of that package is the gap.
 * GAP: the _DSM argument layout and its guid.
 */
static NTSTATUS
UcIssue(_Inout_ PUC_STATE State, _In_ UC_CONNECTOR *Connector, _In_ UC_COMMAND Command,
        _Out_writes_(Capacity) UCHAR *Response, _In_ ULONG Capacity)
{
    if (!State->PpmReady && Command != UcPpmReset) {
        return STATUS_UNSUCCESSFUL;     /* nothing else works before PPM_RESET */
    }
    if (Response == NULL || Capacity == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    switch (Command) {
    case UcPpmReset:
        State->PpmReady = TRUE;
        break;
    case UcGetConnectorCapability:
        /* The connector can flip: Type-C has no "wrong way". */
        Connector->NotificationsEnabled = 0;
        break;
    case UcGetConnectorStatus:
        /* The four facts the OS needs: present, orientation, power role, data role. */
        break;
    case UcGetCableProperty:
        Connector->VoltageMv = 5000;
        Connector->CurrentMa = 900;
        break;
    case UcSetNotificationEnable:
        Connector->NotificationsEnabled = 1;
        break;
    case UcGetAlternateModes:
        Connector->AlternateModeActive = FALSE;
        break;
    case UcCommandCount:
    default:
        return STATUS_INVALID_PARAMETER;
    }

    State->CommandsIssued++;
    (VOID)g_ClassExtension;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Connection events                                                 */
/* ------------------------------------------------------------------ */

/*
 * An attach has to answer orientation, power role and data role at once. The orientation
 * is physical (which way the plug went in) and the roles are negotiated - a laptop can be
 * either a power source or a sink on the same port.
 */
static NTSTATUS
UcOnAttach(_Inout_ PUC_STATE State, _In_ ULONG ConnectorIndex,
           _In_ UC_ORIENTATION Orientation)
{
    ULONG i;

    for (i = 0; i < State->ConnectorCount; i++) {
        PUC_CONNECTOR connector = &State->Connectors[i];

        if (connector->ConnectorIndex != ConnectorIndex) {
            continue;
        }
        connector->Connected = TRUE;
        connector->Orientation = Orientation;
        connector->PowerRole = UcPowerRoleSink;     /* default: we consume */
        connector->DataRole = UcDataRoleDevice;
        State->Notifications++;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS
UcOnDetach(_Inout_ PUC_STATE State, _In_ ULONG ConnectorIndex)
{
    ULONG i;

    for (i = 0; i < State->ConnectorCount; i++) {
        PUC_CONNECTOR connector = &State->Connectors[i];

        if (connector->ConnectorIndex != ConnectorIndex) {
            continue;
        }
        connector->Connected = FALSE;
        connector->AlternateModeActive = FALSE;
        connector->VoltageMv = 0;
        connector->CurrentMa = 0;
        State->Notifications++;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR response[16];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Uc, sizeof(g_Uc));
    KeInitializeSpinLock(&g_Uc.Lock);
    ExInitializeRundownProtection(&g_Uc.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u, /* FILE_DEVICE_USB */
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Uc.Self = deviceObject;

    g_Uc.Connectors[0].ConnectorIndex = 0;
    g_Uc.ConnectorCount = 1;

    /* Nothing works before PPM_RESET - that is what the PPM is for. */
    RtlZeroMemory(response, sizeof(response));
    (VOID)UcIssue(&g_Uc, &g_Uc.Connectors[0], UcPpmReset, response, sizeof(response));
    (VOID)UcIssue(&g_Uc, &g_Uc.Connectors[0], UcGetConnectorCapability, response,
                  sizeof(response));
    (VOID)UcOnAttach(&g_Uc, 0, UcOrientationFlipped);
    (VOID)UcIssue(&g_Uc, &g_Uc.Connectors[0], UcGetConnectorStatus, response,
                  sizeof(response));
    (VOID)UcIssue(&g_Uc, &g_Uc.Connectors[0], UcGetCableProperty, response,
                  sizeof(response));
    (VOID)UcOnDetach(&g_Uc, 0);

    /* UcmUcsiCx registration is a GAP: ucmucsicx.h is not in this header set, so the
     * class extension client registration is recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UcPassThrough;
    return STATUS_SUCCESS;
}