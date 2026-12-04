/*
 * ucmtcpcicx.c — Clean-room C reimplementation of Microsoft's UcmTcpciCx.sys
 *                 ("UCM-TCPCI KMDF Class Extension")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "UCM-TCPCI KMDF Class Extension"; three DLLs - ntoskrnl,
 *    WDFLDR and WppRecorder.
 * 2. This is the third branch of the UCM family in this project. UcmCx (round 194) is the
 *    connector abstraction; below it there are two ways to reach the CC pins:
 *      UcmUcsiCx  -> ucmucsiacpiclient -> ACPI/EC -> firmware
 *      UcmTcpciCx -> I2C -> TCPC chip  (this driver)
 *    UCSI goes through the embedded controller, which is what a laptop or tablet has; TCPCI
 *    talks directly to a Type-C Port Controller over I2C, which is what servers and SoCs
 *    without an EC do. The two are complements, not alternatives.
 * 3. TCPCI is the Type-C Port Controller Interface from the Type-C specification. A TCPC is
 *    a small chip that owns the physical layer of the CC pins: detect the attach, work out
 *    the orientation, run USB PD message exchange. TCPCI says how software reads and writes
 *    that chip's registers over I2C. So this driver translates registers into a connector
 *    state machine and back.
 * 4. HardwareRequestQueue names the binding constraint: I2C is a SHARED SERIAL bus, and
 *    several TCPCs may sit on one bus, so register access has to be queued rather than
 *    concurrent. Config->Identification and Config->Capabilities are how a known TCPC's
 *    VID/PID and feature set are taken into account.
 * 5. The reason UcmCx exists as its own layer now reads clearly: the interface above it does
 *    not care whether the road below is UCSI or TCPCI.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The TCPCI register layout.
 *  - How PD messages are encapsulated.
 *  - The queue serialisation.
 *  - VCONN control.
 *  - The interface to the I2C bus driver.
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

#define UT_POOL_TAG 0x63747475u   /* 'uttc' */
#define UT_MAX_PORTS 4
#define UT_MAX_REQUESTS 8

/* Observed strings. */
static const WCHAR g_DeviceFormat[] = L"\\Device\\UcmTcpciCx%u";
static const WCHAR g_ConfigCapabilities[] = L"Config->Capabilities";
static const WCHAR g_ConfigIdentification[] = L"Config->Identification";

/* A register access, queued because I2C is one wire. */
typedef enum _UT_REQUEST_KIND {
    UtRequestRead = 0,
    UtRequestWrite
} UT_REQUEST_KIND;

typedef struct _UT_REQUEST {
    UT_REQUEST_KIND Kind;
    UCHAR           RegisterAddress;
    UCHAR           Value;
    ULONG           RequestId;
    BOOLEAN         Completed;
} UT_REQUEST, *PUT_REQUEST;

/* The TCPC identity and capability, read from the chip at start. */
typedef struct _UT_TCPC {
    ULONG       PortIndex;
    ULONG       VendorId;               /* from the VID register */
    ULONG       ProductId;              /* from the PID register */
    ULONG       DeviceId;               /* from the DID register */
    ULONG       Capabilities;           /* Config->Capabilities */
    UCHAR       LastStatus;             /* raw status register */
    BOOLEAN     VconnOn;                /* power to the cable's e-marker */
    BOOLEAN     Present;
} UT_TCPC, *PUT_TCPC;

typedef struct _UT_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UT_TCPC         Ports[UT_MAX_PORTS];
    ULONG           PortCount;
    UT_REQUEST      Requests[UT_MAX_REQUESTS];  /* HardwareRequestQueue */
    ULONG           RequestCount;
    ULONG           I2cTransactions;
    ULONG           QueueHighWaterMark;
    EX_RUNDOWN_REF  Rundown;
} UT_STATE, *PUT_STATE;

static UT_STATE g_Ut;

/* ------------------------------------------------------------------ */
/* Register access queue                                             */
/* ------------------------------------------------------------------ */

/*
 * Every register touch is queued. On a bus where several TCPCs share one pair of wires,
 * concurrency would interleave transactions and corrupt them.
 * GAP: the actual I2C transfer and the completion mechanism.
 */
static NTSTATUS
UtQueueRequest(_Inout_ PUT_STATE State, _In_ UT_REQUEST_KIND Kind, _In_ UCHAR RegisterAddress,
               _In_ UCHAR Value, _Out_ PULONG RequestId)
{
    KIRQL irql;
    PUT_REQUEST request;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RequestCount >= UT_MAX_REQUESTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    request = &State->Requests[State->RequestCount++];
    RtlZeroMemory(request, sizeof(*request));
    request->Kind = Kind;
    request->RegisterAddress = RegisterAddress;
    request->Value = Value;
    request->RequestId = State->RequestCount;
    if (State->RequestCount > State->QueueHighWaterMark) {
        State->QueueHighWaterMark = State->RequestCount;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    *RequestId = request->RequestId;
    return STATUS_SUCCESS;
}

static NTSTATUS
UtDrainQueue(_Inout_ PUT_STATE State)
{
    ULONG i;

    for (i = 0; i < State->RequestCount; i++) {
        if (State->Requests[i].Completed) {
            continue;
        }
        /* GAP: perform the I2C read or write here. */
        State->Requests[i].Completed = TRUE;
        State->I2cTransactions++;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Identity                                                          */
/* ------------------------------------------------------------------ */

/*
 * VID/PID/DID identify the chip, and the capability word says what it can do. Both matter
 * because TCPC implementations differ in ways the specification allows.
 */
static NTSTATUS
UtIdentify(_Inout_ PUT_STATE State, _In_ ULONG PortIndex, _In_ ULONG VendorId,
           _In_ ULONG ProductId, _In_ ULONG Capabilities)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PUT_TCPC port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        port->VendorId = VendorId;
        port->ProductId = ProductId;
        port->Capabilities = Capabilities;
        port->Present = TRUE;
        (VOID)g_ConfigIdentification;
        (VOID)g_ConfigCapabilities;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* State translation                                                 */
/* ------------------------------------------------------------------ */

/*
 * The status register is a bit field, and the interesting bits are attach, orientation and
 * the current power and data roles - the same five dimensions UcmCx reasons about. This
 * driver's job is to turn bits into that state and nothing more.
 * GAP: the bit positions, which differ between TCPC revisions.
 */
typedef struct _UT_CONNECTOR_STATE {
    BOOLEAN Connected;
    BOOLEAN Flipped;
    BOOLEAN WeSourcePower;
    BOOLEAN WeAreHost;
} UT_CONNECTOR_STATE, *PUT_CONNECTOR_STATE;

static NTSTATUS
UtTranslateStatus(_In_ PUT_TCPC Port, _Out_ PUT_CONNECTOR_STATE State)
{
    if (Port == NULL || State == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(State, sizeof(*State));
    State->Connected = ((Port->LastStatus & 0x01u) != 0) ? TRUE : FALSE;
    State->Flipped = ((Port->LastStatus & 0x02u) != 0) ? TRUE : FALSE;
    State->WeSourcePower = ((Port->LastStatus & 0x04u) != 0) ? TRUE : FALSE;
    State->WeAreHost = ((Port->LastStatus & 0x08u) != 0) ? TRUE : FALSE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* VCONN                                                            */
/* ------------------------------------------------------------------ */

/*
 * VCONN powers the cable's e-marker chip, which is how a cable declares its current rating.
 * Without it a 5A cable can be mistaken for a 3A one - which is a safety matter, not a
 * performance one.
 */
static NTSTATUS
UtSetVconn(_Inout_ PUT_STATE State, _In_ ULONG PortIndex, _In_ BOOLEAN On)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortIndex != PortIndex) {
            continue;
        }
        State->Ports[i].VconnOn = On;
        /* GAP: the VCONN command register write, queued like everything else. */
        (VOID)UtQueueRequest(State, UtRequestWrite, 0x0C, On ? 1 : 0, &i);
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UtPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UT_CONNECTOR_STATE connectorState;
    ULONG requestId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ut, sizeof(g_Ut));
    KeInitializeSpinLock(&g_Ut.Lock);
    ExInitializeRundownProtection(&g_Ut.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ut.Self = deviceObject;

    g_Ut.Ports[0].PortIndex = 0;
    g_Ut.PortCount = 1;

    (VOID)UtIdentify(&g_Ut, 0, 0x1234, 0x5678, 0x1F);
    (VOID)UtQueueRequest(&g_Ut, UtRequestRead, 0x00, 0, &requestId);
    (VOID)UtDrainQueue(&g_Ut);

    g_Ut.Ports[0].LastStatus = 0x0B;        /* connected, not flipped, source, host */
    (VOID)UtTranslateStatus(&g_Ut.Ports[0], &connectorState);
    (VOID)UtSetVconn(&g_Ut, 0, TRUE);

    (VOID)g_DeviceFormat;
    (VOID)g_ConfigCapabilities;
    /* The class extension registration is a GAP: ucmtcpcicx.h is not in this header set, so
     * it is recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UtPassThrough;
    return STATUS_SUCCESS;
}