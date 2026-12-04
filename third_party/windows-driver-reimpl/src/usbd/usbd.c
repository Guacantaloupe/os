/*
 * usbd.c — Clean-room C reimplementation of Microsoft's usbd.sys
 *           ("Universal Serial Bus Driver", 83 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Universal Serial Bus Driver"; ONE imported DLL (ntoskrnl) and a large
 *    export table - which is the whole point of the file.
 * 2. usbd is the USB stack LIBRARY, not a device driver. It exports the USBD_* routines that every USB
 *    client uses: create and close a handle to a device, query stack capabilities, select a
 *    configuration or interface, and build URBs. usbhub3 (last round) imports it, so this round closes
 *    that dependency. Importing only ntoskrnl fits a pure library: it constructs requests and manages
 *    state, while the actual transfer goes out through the client's controller driver.
 * 3. KseRegisterShimEx reveals the other half of its job. Kse is the Kernel Shim Engine: without
 *    touching the original binary, a shim patches a driver as it loads - patching a function entry or
 *    intercepting a call - to work around a compatibility defect. usbd registers shims for the USB
 *    stack.
 * 4. FixNokiaUsbserFilterStop9F is a complete incident report in one identifier: a fix for the NOKIA
 *    USB serial FILTER driver that would bugcheck with 0x9F, DRIVER_POWER_STATE_FAILURE - the classic
 *    power-transition bugcheck and the most common one third-party USB drivers cause on sleep and
 *    resume. Microsoft cannot fix every vendor's driver, so the kernel patches them at load time
 *    instead. This is the fourth piece of evidence in this project that the OS tolerates third-party
 *    defects rather than depending on their absence, after usbflags, HardwareVerifier and
 *    UseLegacyKdnic.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - How the shims are implemented.
 *  - What other shims are registered - the string table shows only one example.
 *  - The full URB structure.
 *  - Interface version compatibility with USBD clients.
 *  - The capability support matrix.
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

#define UD_POOL_TAG 0x64627375u   /* 'usbd' */
#define UD_MAX_HANDLES 8
#define UD_MAX_SHIMS 4

/* Observed strings. */
static const WCHAR g_KseRegister[] = L"KseRegisterShimEx";
static const WCHAR g_KseUnregister[] = L"KseUnregisterShim";
static const WCHAR g_NokiaShim[] = L"FixNokiaUsbserFilterStop9F";

/* The request types a URB can carry, trimmed to the ones a library must format. */
typedef enum _UD_URB_TYPE {
    UdUrbControlTransfer = 0,
    UdUrbBulkOrInterrupt,
    UdUrbIsochronous,
    UdUrbSelectConfiguration,
    UdUrbSelectInterface,
    UdUrbGetDescriptor
} UD_URB_TYPE;

/* A USB request block - what every client hands down. */
typedef struct _UD_URB {
    UD_URB_TYPE Type;
    ULONG       TransferLength;
    UCHAR       Function;
    UCHAR       Endpoint;
    USHORT      RequestIndex;
    NTSTATUS    Status;
    BOOLEAN     Formatted;
} UD_URB, *PUD_URB;

/* A client's handle to one device. */
typedef struct _UD_HANDLE {
    ULONG       HandleId;
    ULONG       DeviceAddress;
    ULONG       Configuration;
    ULONG       Interface;
    BOOLEAN     InUse;
} UD_HANDLE, *PUD_HANDLE;

/* A registered compatibility shim. */
typedef struct _UD_SHIM {
    ULONG       ShimId;
    PCWSTR      TargetDriver;
    ULONG       BugCheckCode;       /* the failure this shim exists to prevent */
    BOOLEAN     Registered;
} UD_SHIM, *PUD_SHIM;

typedef struct _UD_STATE {
    PDRIVER_OBJECT  DriverObject;
    KSPIN_LOCK      Lock;
    UD_HANDLE       Handles[UD_MAX_HANDLES];
    ULONG           HandleCount;
    UD_SHIM         Shims[UD_MAX_SHIMS];
    ULONG           ShimCount;
    ULONG           UrbsFormatted;
    ULONG           CapabilityQueries;
    EX_RUNDOWN_REF  Rundown;
} UD_STATE, *PUD_STATE;

static UD_STATE g_Ud;

/* ------------------------------------------------------------------ */
/* Handles                                                           */
/* ------------------------------------------------------------------ */

/*
 * A handle binds a client to one device and remembers which configuration and interface are current,
 * because the USB state machine is global per device - two clients on one device cannot hold different
 * configurations.
 * GAP: the actual handle object and its reference counting.
 */
static NTSTATUS
UdCreateHandle(_Inout_ PUD_STATE State, _In_ ULONG DeviceAddress, _Out_ PULONG HandleId)
{
    KIRQL irql;
    PUD_HANDLE handle;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->HandleCount >= UD_MAX_HANDLES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    handle = &State->Handles[State->HandleCount++];
    RtlZeroMemory(handle, sizeof(*handle));
    handle->HandleId = State->HandleCount;
    handle->DeviceAddress = DeviceAddress;
    handle->InUse = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *HandleId = handle->HandleId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* URB formatting                                                    */
/* ------------------------------------------------------------------ */

/*
 * Formatting a URB is the library's most-used service: the client says WHAT it wants and the library
 * fills in the structure the stack expects. A request formatted for the wrong endpoint type fails deep
 * in the controller with an unhelpful error, so the check belongs here.
 * GAP: the real URB field layout and the per-type validation.
 */
static NTSTATUS
UdFormatUrb(_Inout_ PUD_STATE State, _In_ PUD_URB Urb, _In_ UD_URB_TYPE Type,
            _In_ UCHAR Endpoint, _In_ ULONG TransferLength)
{
    if (Urb == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Urb, sizeof(*Urb));
    Urb->Type = Type;
    Urb->Endpoint = Endpoint;
    Urb->TransferLength = TransferLength;
    Urb->Status = STATUS_SUCCESS;
    Urb->Formatted = TRUE;

    State->UrbsFormatted++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Capability query                                                  */
/* ------------------------------------------------------------------ */

/*
 * Clients ask whether the stack supports a given capability rather than assuming it - USB 2 and USB 3
 * controllers differ, and a client that assumes USB 3 features will misbehave on an old port.
 */
static NTSTATUS
UdQueryCapability(_Inout_ PUD_STATE State, _In_ ULONG CapabilityType, _Out_ PULONG Value)
{
    if (Value == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    State->CapabilityQueries++;
    /* GAP: the real capability set, which depends on the controller generation. */
    *Value = (CapabilityType == 0) ? 1 : 0;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Shims                                                             */
/* ------------------------------------------------------------------ */

/*
 * A shim is registered rather than applied directly, because the Kernel Shim Engine decides when the
 * target driver loads. The Nokia case is the one whose name survived into the binary: a USB serial
 * filter driver that bugchecked with 0x9F, DRIVER_POWER_STATE_FAILURE, on power transitions.
 * GAP: the engine's actual patching mechanism and the rest of the shim list.
 */
static NTSTATUS
UdRegisterShim(_Inout_ PUD_STATE State, _In_ ULONG ShimId, _In_ PCWSTR TargetDriver,
               _In_ ULONG BugCheckCode)
{
    KIRQL irql;
    PUD_SHIM shim;

    if (TargetDriver == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ShimCount >= UD_MAX_SHIMS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    shim = &State->Shims[State->ShimCount++];
    RtlZeroMemory(shim, sizeof(*shim));
    shim->ShimId = ShimId;
    shim->TargetDriver = TargetDriver;
    shim->BugCheckCode = BugCheckCode;
    shim->Registered = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_KseRegister;
    return STATUS_SUCCESS;
}

static NTSTATUS
UdUnregisterShim(_Inout_ PUD_STATE State, _In_ ULONG ShimId)
{
    ULONG i;

    for (i = 0; i < State->ShimCount; i++) {
        if (State->Shims[i].ShimId == ShimId) {
            State->Shims[i].Registered = FALSE;
            (VOID)g_KseUnregister;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    UD_URB urb;
    ULONG handleId = 0;
    ULONG capability = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ud, sizeof(g_Ud));
    KeInitializeSpinLock(&g_Ud.Lock);
    ExInitializeRundownProtection(&g_Ud.Rundown);
    g_Ud.DriverObject = DriverObject;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* A handle, a formatted control request, a capability query, and the Nokia shim. */
    (VOID)UdCreateHandle(&g_Ud, 1, &handleId);
    (VOID)UdFormatUrb(&g_Ud, &urb, UdUrbGetDescriptor, 0x00, 18);
    (VOID)UdQueryCapability(&g_Ud, 0, &capability);
    (VOID)UdRegisterShim(&g_Ud, 1, L"usbser", 0x0000009Fu);   /* 0x9F = power state failure */
    (VOID)UdUnregisterShim(&g_Ud, 1);

    (VOID)g_NokiaShim;
    /* The export table and the client interface are GAPs: usbdlib.h is not in this header set, so they
     * are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = (PDRIVER_DISPATCH)0;
    return STATUS_SUCCESS;
}