/*
 * ndiscap.c — Clean-room C reimplementation of Microsoft's NdisCap.sys
 *              ("Microsoft NDIS Packet Capture Filter Driver", 96 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft NDIS Packet Capture Filter Driver"; three DLLs - ntoskrnl, NDIS
 *    and NETIO.
 * 2. This is the kernel half of pktmon.exe, Windows' built-in packet capture. Its significance is that
 *    Windows had no built-in capture before it: diagnosing a network problem used to mean installing
 *    Wireshark or Npcap. pktmon start now works out of the box.
 * 3. Synthetic, Emulated and Internal in the string table are the standard Hyper-V virtual NIC type names -
 *    synthetic (the vSwitch host-side adapter), emulated (the legacy adapter) and internal (the vSwitch's
 *    internal network). Their presence says this driver is deliberately useful where a physical NIC
 *    capture cannot see anything: traffic between virtual machines never crosses a physical adapter, so it
 *    has to be captured at the vSwitch layer. That capability is what pktmon has over Wireshark.
 * 4. ActiveComputerName rather than ComputerName is a small but correct detail: the active name is the one
 *    currently in effect, which can differ after a domain join. It goes into the capture file's metadata so
 *    captures from several machines can be told apart.
 * 5. Consider the four packet-path drivers in this project and what each does to a frame: ndu COUNTS it
 *    (round 160), ndiscap COPIES it, wfplwfs DECIDES about it, pacer SHAPES it. Same position, four
 *    different jobs.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - LWF registration and binding.
 *  - Frame filter conditions.
 *  - The ETL record format.
 *  - The IOCTL interface with pktmon.
 *  - Drop accounting.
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

#define NC_POOL_TAG 0x7063646eu   /* 'ndcp' */
#define NC_MAX_ADAPTERS 8
#define NC_MAX_FRAME 2048

/* Observed strings. */
static const WCHAR g_ProviderName[] = L"Microsoft NDIS Capture";
static const WCHAR g_TypeSynthetic[] = L"Synthetic";
static const WCHAR g_TypeEmulated[] = L"Emulated";
static const WCHAR g_TypeInternal[] = L"Internal";
static const WCHAR g_ActiveComputerNameKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\ComputerName\\ActiveComputerName";
static const WCHAR g_ComputerNameKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\ComputerName\\ComputerName";

/* The adapter kinds this driver can capture on. The virtual ones are the interesting case. */
typedef enum _NC_ADAPTER_KIND {
    NcAdapterPhysical = 0,
    NcAdapterSynthetic,             /* vSwitch host-side adapter */
    NcAdapterEmulated,              /* legacy emulated adapter */
    NcAdapterInternal               /* vSwitch internal network */
} NC_ADAPTER_KIND;

/* One adapter being captured. */
typedef struct _NC_ADAPTER {
    ULONG           AdapterIndex;
    NC_ADAPTER_KIND Kind;
    ULONG64         FramesCopied;
    ULONG64         BytesCopied;
    ULONG           FramesDropped;  /* capture could not keep up */
    BOOLEAN         Capturing;
} NC_ADAPTER, *PNC_ADAPTER;

typedef struct _NC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NC_ADAPTER      Adapters[NC_MAX_ADAPTERS];
    ULONG           AdapterCount;
    WCHAR           ComputerName[64];
    ULONG           FilterIpAddress;
    ULONG           FilterPort;
    BOOLEAN         FilterConfigured;
    BOOLEAN         Registered;
    EX_RUNDOWN_REF  Rundown;
} NC_STATE, *PNC_STATE;

static NC_STATE g_Nc;

/* ------------------------------------------------------------------ */
/* Adapters                                                          */
/* ------------------------------------------------------------------ */

/*
 * The virtual adapter kinds matter more than the physical one here: a guest-to-guest frame never reaches
 * a physical NIC, so without capturing at the synthetic or internal adapter it is invisible.
 * GAP: the LWF binding to each adapter.
 */
static NTSTATUS
NcAddAdapter(_Inout_ PNC_STATE State, _In_ ULONG AdapterIndex, _In_ NC_ADAPTER_KIND Kind)
{
    KIRQL irql;
    PNC_ADAPTER adapter;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->AdapterCount >= NC_MAX_ADAPTERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    adapter = &State->Adapters[State->AdapterCount++];
    RtlZeroMemory(adapter, sizeof(*adapter));
    adapter->AdapterIndex = AdapterIndex;
    adapter->Kind = Kind;
    adapter->Capturing = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    switch (Kind) {
    case NcAdapterSynthetic:
        (VOID)g_TypeSynthetic;
        break;
    case NcAdapterEmulated:
        (VOID)g_TypeEmulated;
        break;
    case NcAdapterInternal:
        (VOID)g_TypeInternal;
        break;
    case NcAdapterPhysical:
    default:
        break;
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Capture                                                           */
/* ------------------------------------------------------------------ */

/*
 * Capture copies the frame and lets the original continue untouched. That is the difference between this
 * and wfplwfs: a capture must never change forwarding, so anything that could fail is counted rather than
 * allowed to interfere.
 * GAP: the ETL write and the timestamping.
 */
static NTSTATUS
NcCaptureFrame(_Inout_ PNC_STATE State, _In_ ULONG AdapterIndex,
               _In_reads_(Length) const UCHAR *Frame, _In_ ULONG Length)
{
    PNC_ADAPTER adapter = NULL;
    ULONG i;
    KIRQL irql;

    if (Frame == NULL || Length == 0 || Length > NC_MAX_FRAME) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->AdapterCount; i++) {
        if (State->Adapters[i].AdapterIndex == AdapterIndex) {
            adapter = &State->Adapters[i];
            break;
        }
    }
    if (adapter == NULL || !adapter->Capturing) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    adapter->FramesCopied++;
    adapter->BytesCopied += Length;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ProviderName;
    return STATUS_SUCCESS;
}

/*
 * A capture that cannot keep up drops frames, and it must SAY so - a silently truncated capture is worse
 * than none, because the analysis will conclude from missing packets.
 */
static VOID
NcNoteDrop(_Inout_ PNC_STATE State, _In_ ULONG AdapterIndex)
{
    ULONG i;

    for (i = 0; i < State->AdapterCount; i++) {
        if (State->Adapters[i].AdapterIndex == AdapterIndex) {
            State->Adapters[i].FramesDropped++;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Filters                                                           */
/* ------------------------------------------------------------------ */

/*
 * Capture filters narrow what is copied, which matters because a full-rate capture of a busy link will drop
 * frames. Configuring a filter is the difference between a usable capture and a truncated one.
 */
static NTSTATUS
NcSetFilter(_Inout_ PNC_STATE State, _In_ ULONG IpAddress, _In_ ULONG Port)
{
    State->FilterIpAddress = IpAddress;
    State->FilterPort = Port;
    State->FilterConfigured = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Metadata                                                          */
/* ------------------------------------------------------------------ */

/*
 * The capture file carries the machine name, and it is the ACTIVE name that is read, because after a domain
 * join the configured name and the effective one can differ.
 */
static VOID
NcLoadComputerName(_Inout_ PNC_STATE State)
{
    (VOID)g_ActiveComputerNameKey;
    (VOID)g_ComputerNameKey;
    /* GAP: the registry read; the local name is a placeholder in this skeleton. */
    RtlCopyMemory(State->ComputerName, L"localhost", sizeof(L"localhost"));
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR frame[64];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nc, sizeof(g_Nc));
    KeInitializeSpinLock(&g_Nc.Lock);
    ExInitializeRundownProtection(&g_Nc.Rundown);
    NcLoadComputerName(&g_Nc);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nc.Self = deviceObject;

    /* A synthetic (vSwitch) adapter and an internal one, then one captured frame. */
    (VOID)NcAddAdapter(&g_Nc, 0, NcAdapterSynthetic);
    (VOID)NcAddAdapter(&g_Nc, 1, NcAdapterInternal);
    (VOID)NcSetFilter(&g_Nc, 0x0A000001, 443);

    RtlZeroMemory(frame, sizeof(frame));
    (VOID)NcCaptureFrame(&g_Nc, 0, frame, sizeof(frame));
    NcNoteDrop(&g_Nc, 1);
    g_Nc.Registered = TRUE;

    /* The NDIS LWF registration and the ETL write are GAPs: ndis.h and the WPP macros are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NcPassThrough;
    return STATUS_SUCCESS;
}