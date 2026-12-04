/*
 * sbp2port.c — Clean-room C reimplementation of Microsoft's sbp2port.sys
 *                ("SBP-2 Protocol Driver", 163 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "SBP-2 Protocol Driver"; ONE imported DLL (ntoskrnl). Strings include \Device\Sbp2Port%x, the
 *    GenDisk name, and device instance templates with UNKNOWN_VENDOR and UNKNOWN_MODEL fallbacks.
 * 2. SBP-2 is Serial Bus Protocol 2: SCSI commands carried over IEEE 1394, which is FireWire. So this driver translates SCSI
 *    CDBs into SBP-2 requests, and GenDisk is the evidence that it presents a SCSI disk upward.
 * 3. FireWire's defining property is that it is PEER TO PEER: any node may read and write any other node's memory without
 *    the CPU's involvement. That is why it was fast - and it is the classic DMA attack vector, the one where a laptop
 *    plugged into a locked machine reads keys straight out of memory. SBP-2 is one of the protocols that permits an external
 *    device to initiate DMA, which makes this the most direct case in this project of a driver built on a performance-over-
 *    security protocol.
 * 4. The instance-name templates read the vendor and model from the device's CONFIGURATION ROM, with UNKNOWN_VENDOR and
 *    UNKNOWN_MODEL as the fallback - because a FireWire device describes itself and that description can be garbage. The two
 *    32-bit fields are the EUI-64 device address split in half.
 * 5. Three "SCSI over X" transports now appear here: usbstor and uaspstor over USB, atapi and ataport over ATA, and this over
 *    IEEE 1394. All three treat SCSI as the universal command layer because SCSI is the de facto standard for storage, and
 *    everything that differs lives in the transport - USB is master/slave, ATA is master/slave, and 1394 is peer to peer.
 *    Peering is precisely why FireWire was fast and unsafe.
 * 6. That gives a THIRD reason for a technology to be retired, which is worth distinguishing: bowser was replaced by something
 *    better, nvraid died with its hardware platform, and this one was abandoned FOR ITS SECURITY PROPERTIES - Windows has not
 *    shipped the 1394 stack by default since Windows 8, and installing it comes with an explicit DMA-attack warning.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The SBP-2 ORB structure.
 *  - The login and reconnect sequence.
 *  - The configuration ROM parse.
 *  - The interface to the 1394 OHCI controller.
 *  - The page table mechanism.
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

#define SB_POOL_TAG 0x32706273u   /* 'sbp2' */
#define SB_MAX_TARGETS 4

/* Observed strings. */
static const WCHAR g_PortNameFormat[] = L"\\Device\\Sbp2Port%x";
static const WCHAR g_InstanceTemplate[] = L"\\Device\\Sbp2\\%ws&%ws&%x&%08x_%08x_Instance%02d";
static const WCHAR g_UnknownVendor[] = L"UNKNOWN_VENDOR";
static const WCHAR g_UnknownModel[] = L"UNKNOWN_MODEL";
static const WCHAR g_GenericDisk[] = L"GenDisk";

/* The SBP-2 login state, which must succeed before a single command moves. */
typedef enum _SB_LOGIN {
    SbLoginNone = 0,
    SbLoginRequested,
    SbLoggedIn,
    SbLoginFailed
} SB_LOGIN;

/* One FireWire storage target. */
typedef struct _SB_TARGET {
    ULONG       TargetId;
    ULONG64     Eui64;              /* the device address, split into two 32-bit fields for the name */
    WCHAR       Vendor[16];         /* from the configuration ROM, which the device fills in */
    WCHAR       Model[16];
    BOOLEAN     VendorKnown;
    BOOLEAN     ModelKnown;
    SB_LOGIN    Login;
    ULONG       OrbsIssued;
    ULONG       Logins;
    ULONG       Reconnects;
    ULONG64     CapacityInSectors;
} SB_TARGET, *PSB_TARGET;

typedef struct _SB_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SB_TARGET       Targets[SB_MAX_TARGETS];
    ULONG           TargetCount;
    ULONG           Commands;
    ULONG           FallbackNames;  /* how often the ROM was unusable */
    BOOLEAN         DiskExposed;
    EX_RUNDOWN_REF  Rundown;
} SB_STATE, *PSB_STATE;

static SB_STATE g_Sb;

/* ------------------------------------------------------------------ */
/* Identity                                                          */
/* ------------------------------------------------------------------ */

/*
 * The vendor and model come from the device's configuration ROM - the device describing ITSELF - so either can be nonsense or
 * absent, which is what the UNKNOWN fallbacks are for. The instance name is built from them plus the two halves of the EUI-64
 * address, so a bad ROM produces an ugly but unique name rather than a driver failure.
 * GAP: the configuration ROM parse and the name construction.
 */
static NTSTATUS
SbAddTarget(_Inout_ PSB_STATE State, _In_ ULONG64 Eui64, _In_ BOOLEAN VendorKnown,
            _In_ BOOLEAN ModelKnown, _Out_ PULONG TargetId)
{
    KIRQL irql;
    PSB_TARGET target;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->TargetCount >= SB_MAX_TARGETS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    target = &State->Targets[State->TargetCount++];
    RtlZeroMemory(target, sizeof(*target));
    target->TargetId = State->TargetCount;
    target->Eui64 = Eui64;
    target->VendorKnown = VendorKnown;
    target->ModelKnown = ModelKnown;
    target->Login = SbLoginNone;

    if (!VendorKnown) {
        for (i = 0; i < 15 && g_UnknownVendor[i] != L'\0'; i++) {
            target->Vendor[i] = g_UnknownVendor[i];
        }
        State->FallbackNames++;
    }
    if (!ModelKnown) {
        for (i = 0; i < 15 && g_UnknownModel[i] != L'\0'; i++) {
            target->Model[i] = g_UnknownModel[i];
        }
        State->FallbackNames++;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    *TargetId = target->TargetId;
    (VOID)g_PortNameFormat;
    (VOID)g_InstanceTemplate;
    (VOID)g_GenericDisk;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Login                                                             */
/* ------------------------------------------------------------------ */

/*
 * SBP-2 requires an explicit login before any command: the target allocates resources for the initiator and only then will it
 * accept ORBs. A reconnect restores that state after a bus reset, which on 1394 happens whenever a device is added or removed -
 * so reconnecting is routine, not exceptional.
 * GAP: the login ORB and the reconnect ORB.
 */
static NTSTATUS
SbLogin(_Inout_ PSB_STATE State, _In_ ULONG TargetId)
{
    ULONG i;

    for (i = 0; i < State->TargetCount; i++) {
        PSB_TARGET target = &State->Targets[i];

        if (target->TargetId != TargetId) {
            continue;
        }
        if (target->Login == SbLoggedIn) {
            return STATUS_SUCCESS;      /* already logged in */
        }
        target->Login = SbLoginRequested;
        /* GAP: the login ORB exchange. */
        target->Login = SbLoggedIn;
        target->Logins++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
SbOnBusReset(_Inout_ PSB_STATE State)
{
    ULONG i;

    for (i = 0; i < State->TargetCount; i++) {
        if (State->Targets[i].Login != SbLoggedIn) {
            continue;
        }
        /* A bus reset invalidates every login; reconnecting is the normal response. */
        State->Targets[i].Login = SbLoginNone;
        State->Targets[i].Reconnects++;
        (VOID)SbLogin(State, State->Targets[i].TargetId);
    }
}

/* ------------------------------------------------------------------ */
/* Commands                                                          */
/* ------------------------------------------------------------------ */

/*
 * A SCSI command becomes an ORB. No login, no ORB - the target will simply ignore it, so checking first turns a silent hang
 * into an error the upper layer can report.
 */
static NTSTATUS
SbSubmitScsi(_Inout_ PSB_STATE State, _In_ ULONG TargetId, _In_ ULONG CdbLength)
{
    ULONG i;

    if (CdbLength == 0 || CdbLength > 16) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->TargetCount; i++) {
        PSB_TARGET target = &State->Targets[i];

        if (target->TargetId != TargetId) {
            continue;
        }
        if (target->Login != SbLoggedIn) {
            return STATUS_UNSUCCESSFUL;     /* no login: the target would ignore this */
        }
        /* GAP: the command ORB and the data descriptors. */
        target->OrbsIssued++;
        State->Commands++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
SbPublishDisk(_Inout_ PSB_STATE State, _In_ ULONG TargetId, _In_ ULONG64 CapacityInSectors)
{
    ULONG i;

    for (i = 0; i < State->TargetCount; i++) {
        if (State->Targets[i].TargetId != TargetId) {
            continue;
        }
        State->Targets[i].CapacityInSectors = CapacityInSectors;
        State->DiskExposed = TRUE;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG targetId = 0;
    UCHAR cdb[16];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sb, sizeof(g_Sb));
    KeInitializeSpinLock(&g_Sb.Lock);
    ExInitializeRundownProtection(&g_Sb.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sb.Self = deviceObject;

    /* A FireWire disk with a blank configuration ROM, logged in, one command, then a bus reset. */
    (VOID)SbAddTarget(&g_Sb, 0x0001234500006789ULL, FALSE, FALSE, &targetId);
    (VOID)SbLogin(&g_Sb, targetId);
    RtlZeroMemory(cdb, sizeof(cdb));
    cdb[0] = 0x28;                      /* READ(10) */
    (VOID)SbSubmitScsi(&g_Sb, targetId, 10);
    SbPublishDisk(&g_Sb, targetId, 976773168ULL);
    SbOnBusReset(&g_Sb);

    /* The 1394 OHCI interface and the ORB transport are GAPs: the IEEE 1394 headers are not in this header set, so they are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SbPassThrough;
    return STATUS_SUCCESS;
}