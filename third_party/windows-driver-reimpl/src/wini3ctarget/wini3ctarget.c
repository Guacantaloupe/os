/*
 * wini3ctarget.c — Clean-room C reimplementation of Microsoft's wini3ctarget.sys
 *                     ("WinI3C Target Driver", 81.5 KB, recovered from the DriverStore)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: KMDF, fourteen Unicode strings and sixty ASCII symbols. The Unicode strings give a device interface class GUID and an idle timeout; the ASCII symbols are almost entirely the
 *    bucket-index telemetry facility - AssertWithArgs, assertVersion, timestamp, imageSize, imageName, originatingBinary, totalHits, bucketArgument1 and bucketArgument2.
 * 2. That makes this the EIGHTH appearance of the bucket counter here, after afunix, spaceparser, wimmount, fse, FltMgr, mrxsmb20 and nvdimm - and the smallest yet, at sixty ASCII
 *    symbols with half of them belonging to the facility. Which settles its nature: a generic internal telemetry mechanism that any driver pulls in, unrelated to what the driver
 *    does, and cheap enough to appear in an 81 KB component.
 * 3. The driver itself is I3C's TARGET side - the responder - where I3CHost is the initiator that assigns addresses and issues transactions. Having both is unusual in this project:
 *    most buses here have only a host-side driver. It makes sense because I3C often runs inside one package, two SoC subsystems addressing each other.
 * 4. The version is 10.0.26100.9278, the newest build number recorded in this project - 26100 being Windows 11 24H2.
 * 5. Three master/slave pairs now exist here: I3C with this and I3CHost, USB with Ucx01000 and UfxChipidea, and Hyper-V with vpcivsp and storvsc. Only the I3C pair sits entirely
 *    inside one machine, because only I3C routinely does not cross a cable.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The target-side state machine.
 *  - The device interface's IOCTLs.
 *  - What the idle timeout does.
 *  - The protocol with I3CHost.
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

#define WT_POOL_TAG 0x33746977u   /* 'wit3' */
#define WT_MAX_REQUESTS 8
#define WT_DEFAULT_IDLE_SECONDS 30

/* The two Unicode strings that are not API names. */
static const WCHAR g_InterfaceClassGuid[] = L"WinI3CDeviceInterfaceClassGUID";
static const WCHAR g_ValueIdleTimeout[] = L"WinI3CIdleTimeoutSeconds";

/* The bucket counter's own member names - the eighth sighting in this project. */
static const char g_BucketAssert[] = "AssertWithArgs";
static const char g_BucketVersion[] = "assertVersion";
static const char g_BucketTimestamp[] = "timestamp";
static const char g_BucketImageSize[] = "imageSize";
static const char g_BucketImageName[] = "imageName";
static const char g_BucketOrigin[] = "originatingBinary";
static const char g_BucketHits[] = "totalHits";
static const char g_BucketArg1[] = "bucketArgument1";
static const char g_BucketArg2[] = "bucketArgument2";

/* The target's own state: it does not initiate, it waits to be addressed. */
typedef enum _WT_STATE_ENUM {
    WtIdle = 0,                     /* unaddressed, listening */
    WtAddressed,                    /* the controller assigned a dynamic address */
    WtReceiving,
    WtTransmitting
} WT_STATE_ENUM;

typedef struct _WT_REQUEST {
    ULONG       RequestId;
    ULONG       Command;
    ULONG       Length;
    ULONG64     Timestamp;
    BOOLEAN     Handled;
    BOOLEAN     Active;
} WT_REQUEST, *PWT_REQUEST;

typedef struct _WT_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WT_STATE_ENUM   State;
    UCHAR           DynamicAddress;
    WT_REQUEST      Requests[WT_MAX_REQUESTS];
    ULONG           RequestCount;
    ULONG           AddressAssignments;
    ULONG           InBandInterruptsRaised;
    ULONG           CommandsHandled;
    ULONG           IdleTransitions;
    ULONG           IdleTimeoutSeconds;
    /* The bucket counter: private failure counts, reported as telemetry only. */
    ULONG           AssertFailures;
    ULONG           BucketHits;
    ULONG           BucketArg1;
    ULONG           BucketArg2;
    EX_RUNDOWN_REF  Rundown;
} WT_STATE, *PWT_STATE;

static WT_STATE g_Wt;

/* ------------------------------------------------------------------ */
/* Addressing                                                        */
/* ------------------------------------------------------------------ */

/*
 * The target does not choose its address - the controller assigns one through DAA. Before that the target is unaddressed and must not transmit, which is the whole difference between
 * this side and I3CHost.
 * GAP: the target-side state machine and the device interface's IOCTLs.
 */
static NTSTATUS
WtAcceptAddress(_Inout_ PWT_STATE State, _In_ UCHAR AssignedAddress)
{
    KIRQL irql;

    if (AssignedAddress == 0 || AssignedAddress >= 128) {
        return STATUS_INVALID_PARAMETER;    /* outside the 7-bit dynamic range */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->State != WtIdle) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_UNSUCCESSFUL;         /* already addressed */
    }
    State->DynamicAddress = AssignedAddress;
    State->State = WtAddressed;
    State->AddressAssignments++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_InterfaceClassGuid;
    (VOID)g_ValueIdleTimeout;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Requests                                                          */
/* ------------------------------------------------------------------ */

/*
 * Commands arrive unsolicited, so each is recorded with its timestamp before handling - the target cannot queue them the way a host can, because the controller decides when to talk.
 */
static NTSTATUS
WtHandleCommand(_Inout_ PWT_STATE State, _In_ ULONG Command, _In_ ULONG Length, _In_ ULONG64 Now,
                _Out_ PULONG RequestId)
{
    KIRQL irql;
    PWT_REQUEST req;

    if (Length == 0) {
        State->AssertFailures++;
        (VOID)g_BucketAssert;
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->State == WtIdle) {
        /* Unaddressed targets cannot be commanded. */
        KeReleaseSpinLock(&State->Lock, irql);
        State->AssertFailures++;
        return STATUS_UNSUCCESSFUL;
    }
    if (State->RequestCount >= WT_MAX_REQUESTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    req = &State->Requests[State->RequestCount++];
    RtlZeroMemory(req, sizeof(*req));
    req->RequestId = State->RequestCount;
    req->Command = Command;
    req->Length = Length;
    req->Timestamp = Now;
    req->Active = TRUE;
    State->CommandsHandled++;
    *RequestId = req->RequestId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_BucketVersion;
    (VOID)g_BucketTimestamp;
    return STATUS_SUCCESS;
}

/*
 * In-band interrupt from the target side: this is how a target says "I have something", and it is the feature that removed I2C's extra wire. Only an addressed target may raise one.
 */
static NTSTATUS
WtRaiseInBandInterrupt(_Inout_ PWT_STATE State)
{
    if (State->State == WtIdle) {
        /* An unaddressed target has no identity to attach the interrupt to. */
        State->AssertFailures++;
        (VOID)g_BucketArg1;
        return STATUS_UNSUCCESSFUL;
    }
    State->InBandInterruptsRaised++;
    return STATUS_SUCCESS;
}

static NTSTATUS
WtCompleteRequest(_Inout_ PWT_STATE State, _In_ ULONG RequestId)
{
    ULONG i;

    for (i = 0; i < State->RequestCount; i++) {
        PWT_REQUEST req = &State->Requests[i];

        if (req->RequestId != RequestId || !req->Active) {
            continue;
        }
        if (req->Handled) {
            State->AssertFailures++;
            (VOID)g_BucketArg2;
            return STATUS_UNSUCCESSFUL;     /* completed twice */
        }
        req->Handled = TRUE;
        req->Active = FALSE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Idle and telemetry                                                */
/* ------------------------------------------------------------------ */

/*
 * An idle target is dropped back to unaddressed so the controller can reallocate its address - which is why the timeout exists rather than being a power-saving nicety.
 */
static NTSTATUS
WtOnIdle(_Inout_ PWT_STATE State)
{
    if (State->State == WtIdle) {
        return STATUS_SUCCESS;      /* already idle */
    }
    State->State = WtIdle;
    State->DynamicAddress = 0;
    State->IdleTransitions++;
    return STATUS_SUCCESS;
}

/*
 * The bucket counter reports private failure counts rather than logging them, which is why it appears even here, in a driver whose own strings say almost nothing.
 */
static VOID
WtReportBucket(_Inout_ PWT_STATE State, _In_ ULONG ImageSize, _In_ ULONG Arg)
{
    State->BucketHits++;
    State->BucketArg1 = Arg;
    State->BucketArg2 = ImageSize;
    (VOID)g_BucketImageSize;
    (VOID)g_BucketImageName;
    (VOID)g_BucketOrigin;
    (VOID)g_BucketHits;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
WtPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG requestId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wt, sizeof(g_Wt));
    KeInitializeSpinLock(&g_Wt.Lock);
    ExInitializeRundownProtection(&g_Wt.Rundown);
    g_Wt.State = WtIdle;
    g_Wt.IdleTimeoutSeconds = WT_DEFAULT_IDLE_SECONDS;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wt.Self = deviceObject;

    /* A command refused while unaddressed, an address accepted, a command then handled, an in-band interrupt raised, and the target dropped back to idle. */
    (VOID)WtHandleCommand(&g_Wt, 1, 8, 100, &requestId);   /* refused: unaddressed */
    (VOID)WtAcceptAddress(&g_Wt, 0x30);
    (VOID)WtHandleCommand(&g_Wt, 1, 8, 200, &requestId);
    (VOID)WtRaiseInBandInterrupt(&g_Wt);
    (VOID)WtCompleteRequest(&g_Wt, requestId);
    (VOID)WtOnIdle(&g_Wt);
    WtReportBucket(&g_Wt, 83558, 1);

    /* The target state machine, the interface IOCTLs and the timeout's effect are GAPs: the WinI3C interface is not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WtPassThrough;
    return STATUS_SUCCESS;
}