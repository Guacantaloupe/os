/*
 * parport.c — Clean-room C reimplementation of Microsoft's parport.sys
 *              ("Parallel Port Driver", 152 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Parallel Port Driver"; three DLLs - ntoskrnl, HAL and WMILIB.
 * 2. IEEE 1284 defines five parallel port modes and understanding them is the key to this driver: SPP is unidirectional from
 *    1981, PS/2 mode simulates bidirectionality through four control bits, and EPP and ECP add hardware handshaking and DMA
 *    for roughly two megabytes a second. DefaultModes exists because the driver has to negotiate which of these the hardware
 *    actually implements.
 * 3. The remaining switches are all accident reports from that negotiation: RequestEppTest because some chipsets claim EPP
 *    and then fail it, ModeCheckedStalled for the state where the mode check hung, SppNoRaiseIrql, ParRevSkip to bypass a
 *    chip revision check, and ParRBC and ParRBD which are the ECP byte-count and data registers. Real parallel ports lie about
 *    their capabilities more than any other interface here, which makes this the eleventh "bypass the broken check" pattern
 *    in the project.
 * 4. DbgMaskDaisyChain0 reveals daisy chaining: several devices share one port and answer by their position in the chain, so
 *    the driver carries per-level debug masks because locating a fault among chained devices is genuinely hard. Another case
 *    of telling devices apart on a shared medium, like i8042prt's keyboard and mouse and ataport's master and slave.
 * 5. The comparison with serial.sys (round 255) is exact and instructive. Both are legacy PC interfaces: the 16550 dates from
 *    1984, IEEE 1284 from 1994; serial runs at 115200 bits per second, ECP reaches two and a half megabytes; serial has one
 *    mode, parallel has FIVE that must be negotiated. Parallel is far faster and far less compatible, which is precisely why
 *    USB displaced it first - one cable, one mode, negotiation moved into the protocol layer.
 * 6. The design lesson is about evolution under compatibility constraints. SPP was unidirectional, so PS/2 mode faked
 *    bidirectionality with control bits; then EPP and ECP added hardware handshaking but had to stay compatible with SPP or old
 *    printers would stop working. The result is five modes with different timing requirements. USB was redesigned rather than
 *    patched, and every mode transition in this project - usbuhci to usbxhci, atapi to amdsata - was a redesign too. Patching
 *    in place is what produces this much complexity.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full IEEE 1284 negotiation.
 *  - ECP's DMA and RLE compression.
 *  - The daisy chain protocol.
 *  - The interface to parallel class drivers.
 *  - Port detection.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_NOT_READY
#define STATUS_DEVICE_NOT_READY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define PP_POOL_TAG 0x72617070u   /* 'ppar' */
#define PP_MAX_PORTS 2
#define PP_MAX_CHAIN 4

/* The five IEEE 1284 modes, oldest to newest. */
typedef enum _PP_MODE {
    PpModeSpp = 0,                  /* unidirectional, 1981 */
    PpModePs2,                      /* faked bidirectional via control bits */
    PpModeEpp,                      /* hardware handshake */
    PpModeEcp,                      /* DMA and RLE */
    PpModeByte                      /* compatibility variant */
} PP_MODE;

/* The registers that only ECP has. */
#define PP_ECP_RBC  0x00            /* read byte count: ParRBC */
#define PP_ECP_RBD  0x01            /* read byte data: ParRBD */

/* Observed strings. */
static const WCHAR g_ValueDefaultModes[] = L"DefaultModes";
static const WCHAR g_ValueRequestEppTest[] = L"RequestEppTest";
static const WCHAR g_ValueModeCheckedStalled[] = L"ModeCheckedStalled";
static const WCHAR g_ValueSppNoRaiseIrql[] = L"SppNoRaiseIrql";
static const WCHAR g_ValueParRevSkip[] = L"ParRevSkip";
static const WCHAR g_ValueDaisyChain[] = L"DbgMaskDaisyChain0";
static const WCHAR g_ParametersKey[] = L"Parport\\Parameters";

/* One device on the daisy chain. */
typedef struct _PP_CHAIN_DEVICE {
    UCHAR   DeviceId;
    UCHAR   Position;               /* where in the chain it sits */
    BOOLEAN Responding;
} PP_CHAIN_DEVICE, *PPP_CHAIN_DEVICE;

typedef struct _PP_PORT {
    ULONG           PortIndex;
    ULONG           IoBase;         /* 0x378, 0x278 or 0x3BC */
    PP_MODE         Mode;
    PP_MODE         SupportedModes; /* a bitmask of PP_MODE */
    PP_CHAIN_DEVICE Chain[PP_MAX_CHAIN];
    ULONG           ChainLength;
    ULONG           BytesWritten;
    ULONG           BytesRead;
    ULONG           EpromTestRuns;
    ULONG           ModeStalls;
    BOOLEAN         EppVerified;
    BOOLEAN         VersionSkipped;
    BOOLEAN         RaiseIrqlInSpp;
} PP_PORT, *PPP_PORT;

typedef struct _PP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PP_PORT         Ports[PP_MAX_PORTS];
    ULONG           PortCount;
    ULONG           Negotiations;
    ULONG           Downgrades;     /* fell back to a slower mode */
    EX_RUNDOWN_REF  Rundown;
} PP_STATE, *PPP_STATE;

static PP_STATE g_Pp;

static BOOLEAN PpVersionSkippedAndSupported(_Inout_ PPP_PORT Port, _In_ PP_MODE Mode);

/* ------------------------------------------------------------------ */
/* Mode negotiation                                                  */
/* ------------------------------------------------------------------ */

/*
 * The negotiation walks the modes from the fastest down, testing each, because a port that claims ECP may not really implement
 * it. Falling back rather than failing is what keeps an old printer working on a new port - and it is also why parallel ports
 * were so painful.
 * GAP: the IEEE 1284 negotiation sequence and the ECP register probe.
 */
static NTSTATUS
PpNegotiateMode(_Inout_ PPP_STATE State, _In_ ULONG PortIndex, _In_ PP_MODE Desired)
{
    PPP_PORT port = NULL;
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortIndex == PortIndex) {
            port = &State->Ports[i];
            break;
        }
    }
    if (port == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    State->Negotiations++;

    /* EPP needs its own test because some chipsets advertise it and then fail. */
    if (Desired == PpModeEpp && !port->EppVerified) {
        port->EpromTestRuns++;
        (VOID)g_ValueRequestEppTest;
        /* GAP: the EPP handshake test. */
        port->EppVerified = TRUE;
    }

    if (!PpVersionSkippedAndSupported(port, Desired)) {
        /* Fall back to the slowest mode that always works. */
        port->Mode = PpModeSpp;
        State->Downgrades++;
        if (Desired != PpModeSpp) {
            port->ModeStalls++;
            (VOID)g_ValueModeCheckedStalled;
        }
        return STATUS_UNSUCCESSFUL;
    }

    port->Mode = Desired;
    (VOID)g_ValueDefaultModes;
    (VOID)g_ParametersKey;
    return STATUS_SUCCESS;
}

/* A tiny helper kept separate so the fallback logic reads clearly. */
static BOOLEAN
PpVersionSkippedAndSupported(_Inout_ PPP_PORT Port, _In_ PP_MODE Mode)
{
    if (Port->VersionSkipped) {
        return TRUE;                    /* ParRevSkip: trust the claim */
    }
    return ((Port->SupportedModes & (1u << (ULONG)Mode)) != 0) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* Data                                                              */
/* ------------------------------------------------------------------ */

/*
 * SPP is unidirectional: eight bits out, and the only input is the status register's five lines. Reading in SPP mode is not
 * possible at all, which is why the driver refuses rather than returning garbage.
 */
static NTSTATUS
PpWriteByte(_Inout_ PPP_STATE State, _In_ ULONG PortIndex, _In_ UCHAR Value)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PPP_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        /* GAP: the port write at IoBase. */
        port->BytesWritten++;
        (VOID)Value;
        (VOID)g_ValueSppNoRaiseIrql;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
PpReadByte(_Inout_ PPP_STATE State, _In_ ULONG PortIndex, _Out_ PUCHAR Value)
{
    ULONG i;

    *Value = 0;
    for (i = 0; i < State->PortCount; i++) {
        PPP_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        if (port->Mode == PpModeSpp) {
            return STATUS_DEVICE_NOT_READY;     /* unidirectional: there is nothing to read */
        }
        if (port->Mode == PpModeEcp) {
            /* ECP reads a byte count then that many bytes. */
            (VOID)PP_ECP_RBC;
            (VOID)PP_ECP_RBD;
        }
        port->BytesRead++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Daisy chain                                                       */
/* ------------------------------------------------------------------ */

/*
 * Several devices share one port and answer by position. Probing each level is the only way to discover what is attached, and
 * the per-level debug mask exists because locating a fault in a chain is otherwise guesswork.
 */
static NTSTATUS
PpProbeChain(_Inout_ PPP_STATE State, _In_ ULONG PortIndex)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PPP_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        /* GAP: the chain enumeration protocol. */
        port->ChainLength = 1;
        port->Chain[0].DeviceId = 0x04;     /* a printer's class id, for the skeleton */
        port->Chain[0].Position = 0;
        port->Chain[0].Responding = TRUE;
        (VOID)g_ValueDaisyChain;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
PpAddPort(_Inout_ PPP_STATE State, _In_ ULONG IoBase, _In_ PP_MODE SupportedModes,
          _Out_ PULONG PortIndex)
{
    KIRQL irql;
    PPP_PORT port;

    /* The three legacy base addresses, and nothing else. */
    if (IoBase != 0x378 && IoBase != 0x278 && IoBase != 0x3BC) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= PP_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortIndex = State->PortCount;
    port->IoBase = IoBase;
    port->SupportedModes = SupportedModes;
    port->Mode = PpModeSpp;             /* always start at the mode that always works */
    port->RaiseIrqlInSpp = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *PortIndex = port->PortIndex;
    (VOID)g_ValueParRevSkip;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG portIndex = 0;
    UCHAR value = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pp, sizeof(g_Pp));
    KeInitializeSpinLock(&g_Pp.Lock);
    ExInitializeRundownProtection(&g_Pp.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_PARALLEL_PORT,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pp.Self = deviceObject;

    /* LPT1 at 0x378 claiming every mode: negotiate ECP, write, read, then probe the chain. */
    (VOID)PpAddPort(&g_Pp, 0x378, 0x1F, &portIndex);
    (VOID)PpNegotiateMode(&g_Pp, portIndex, PpModeEcp);
    (VOID)PpWriteByte(&g_Pp, portIndex, 0x41);
    (VOID)PpReadByte(&g_Pp, portIndex, &value);
    (VOID)PpProbeChain(&g_Pp, portIndex);

    /* The port I/O and the parallel class interface are GAPs: the parallel port headers are not in this header set, so they
     * are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PpPassThrough;
    return STATUS_SUCCESS;
}