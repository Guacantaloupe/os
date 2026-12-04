/*
 * ndproxy.c — Clean-room C reimplementation of Microsoft's ndproxy.sys
 *              ("NDIS Proxy", 128 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "NDIS Proxy"; two DLLs - ntoskrnl and NDIS.
 * 2. The string table lists WAN line types: GENERIC, SERIAL, FRAMERELAY, PARALLEL, PPTP VPN, L2TP VPN and AGILE VPN. That
 *    range is the finding - Frame Relay is a 1990s technology retired in favour of MPLS and ethernet, while an agile VPN
 *    is a Windows 10 feature that survives network changes. Twenty-five years of technology history in a 128 KB file.
 * 3. Its job is to bridge TAPI and NDIS. TAPI lives in user mode and speaks telephone: dial, hang up, query the line.
 *    The line is an NDIS device in the kernel. ndproxy translates line semantics into NDIS OID requests, which makes it
 *    a protocol translator rather than anything to do with security.
 * 4. "Proxy" here means proxying the line's PHYSICAL properties: user mode asks for the transmit rate and ndproxy asks
 *    the NDIS driver and relays the answer, which is what the TxRate and RxRate parameters are. Note the same word in
 *    pvhdparser (round 236) means a remote parsing proxy - identical term, unrelated meaning.
 * 5. Five translators now stand in this project: bthmodem maps RFCOMM to a COM port, circlass maps IR pulses,
 *    afunix maps sockets onto local IPC, ndproxy maps telephony onto NDIS OIDs, and usbd maps URBs onto controller
 *    operations. High-level abstraction over low-level mechanism is one of the central jobs of the driver layer.
 * 6. Why the ancient entries persist is worth saying: Windows' WAN framework has not been rewritten, keeping a string
 *    costs nothing, and removing one risks an old device that someone still runs. Operating systems are sedimentary
 *    rock, every layer retaining traces of the one below - the same reason serial.sys still speaks 16550 and lsi_sas
 *    still carries an NT4 build string.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The TAPI interface definition.
 *  - The OID translation map.
 *  - The line state machine.
 *  - What setting a rate actually does.
 *  - The relationship to raspppoe and ndiswan.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define NP_POOL_TAG 0x72706e64u   /* 'dnpr' */
#define NP_MAX_LINES 4

/* Observed strings: the WAN line types, oldest to newest. */
static const WCHAR g_TypeGeneric[] = L"GENERIC";
static const WCHAR g_TypeSerial[] = L"SERIAL";
static const WCHAR g_TypeFrameRelay[] = L"FRAMERELAY";
static const WCHAR g_TypeParallel[] = L"PARALLEL";
static const WCHAR g_TypePptp[] = L"PPTP VPN";
static const WCHAR g_TypeL2tp[] = L"L2TP VPN";
static const WCHAR g_TypeAgile[] = L"AGILE VPN";

/* The line types, which is what the driver has to translate for. */
typedef enum _NP_LINE_TYPE {
    NpLineGeneric = 0,
    NpLineSerial,
    NpLineFrameRelay,
    NpLineParallel,
    NpLinePptp,
    NpLineL2tp,
    NpLineAgile
} NP_LINE_TYPE;

/* The telephony-side state a TAPI caller sees. */
typedef enum _NP_LINE_STATE {
    NpLineIdle = 0,
    NpLineDialing,
    NpLineConnected,
    NpLineDisconnecting
} NP_LINE_STATE;

typedef struct _NP_LINE {
    ULONG           LineId;
    NP_LINE_TYPE    Type;
    NP_LINE_STATE   State;
    ULONG           TxRateBps;
    ULONG           RxRateBps;
    ULONG           Dials;
    ULONG           RemoteHangups;
    BOOLEAN         RemoteHangupPending;
} NP_LINE, *PNP_LINE;

typedef struct _NP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NP_LINE         Lines[NP_MAX_LINES];
    ULONG           LineCount;
    ULONG           OidRequests;
    ULONG           RateQueries;
    ULONG           UnsupportedTypes;
    BOOLEAN         TapiRegistered;
    EX_RUNDOWN_REF  Rundown;
} NP_STATE, *PNP_STATE;

static NP_STATE g_Np;

/* ------------------------------------------------------------------ */
/* Lines                                                             */
/* ------------------------------------------------------------------ */

/*
 * A line carries its type because the translation differs: a serial WAN has a real baud rate, while a VPN's "rate" is
 * whatever the tunnel manages. Accepting a type the framework does not know would produce a line nobody can query.
 * GAP: the NDIS miniport binding for each line.
 */
static NTSTATUS
NpAddLine(_Inout_ PNP_STATE State, _In_ NP_LINE_TYPE Type, _In_ ULONG TxRateBps,
          _In_ ULONG RxRateBps, _Out_ PULONG LineId)
{
    KIRQL irql;
    PNP_LINE line;

    if (Type > NpLineAgile) {
        State->UnsupportedTypes++;
        return STATUS_NOT_SUPPORTED;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->LineCount >= NP_MAX_LINES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    line = &State->Lines[State->LineCount++];
    RtlZeroMemory(line, sizeof(*line));
    line->LineId = State->LineCount;
    line->Type = Type;
    line->State = NpLineIdle;
    line->TxRateBps = TxRateBps;
    line->RxRateBps = RxRateBps;
    KeReleaseSpinLock(&State->Lock, irql);

    *LineId = line->LineId;

    switch (Type) {
    case NpLineGeneric:   (VOID)g_TypeGeneric; break;
    case NpLineSerial:    (VOID)g_TypeSerial; break;
    case NpLineFrameRelay:(VOID)g_TypeFrameRelay; break;   /* a 1990s technology, still enumerated */
    case NpLineParallel:  (VOID)g_TypeParallel; break;
    case NpLinePptp:      (VOID)g_TypePptp; break;
    case NpLineL2tp:      (VOID)g_TypeL2tp; break;
    case NpLineAgile:     (VOID)g_TypeAgile; break;
    default: break;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Translation                                                       */
/* ------------------------------------------------------------------ */

/*
 * The telephony verbs map onto NDIS OIDs. The mapping is one-to-one in intent but not in mechanics: TAPI's "dial" has no
 * single OID behind it on a VPN line, because there is no number to dial.
 * GAP: the OID translation table.
 */
static NTSTATUS
NpOidRequest(_Inout_ PNP_STATE State, _In_ ULONG LineId, _In_ ULONG Oid)
{
    ULONG i;

    for (i = 0; i < State->LineCount; i++) {
        if (State->Lines[i].LineId != LineId) {
            continue;
        }
        State->OidRequests++;
        (VOID)Oid;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
NpDial(_Inout_ PNP_STATE State, _In_ ULONG LineId)
{
    ULONG i;

    for (i = 0; i < State->LineCount; i++) {
        PNP_LINE line = &State->Lines[i];

        if (line->LineId != LineId) {
            continue;
        }
        if (line->State != NpLineIdle) {
            return STATUS_UNSUCCESSFUL;     /* already busy */
        }
        line->State = NpLineDialing;
        line->Dials++;
        /* GAP: the NDIS set-request that actually establishes the link. */
        line->State = NpLineConnected;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
NpHangup(_Inout_ PNP_STATE State, _In_ ULONG LineId, _In_ BOOLEAN Remote)
{
    ULONG i;

    for (i = 0; i < State->LineCount; i++) {
        PNP_LINE line = &State->Lines[i];

        if (line->LineId != LineId) {
            continue;
        }
        line->State = NpLineDisconnecting;
        if (Remote) {
            line->RemoteHangups++;
        }
        line->State = NpLineIdle;
        line->RemoteHangupPending = FALSE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Rates                                                             */
/* ------------------------------------------------------------------ */

/*
 * A rate query is a proxy in the plainest sense: user mode asks, this driver asks the miniport, and the answer is relayed.
 * A VPN's rate is advisory - the tunnel does not guarantee it.
 */
static NTSTATUS
NpQueryRates(_Inout_ PNP_STATE State, _In_ ULONG LineId, _Out_ PULONG TxBps, _Out_ PULONG RxBps)
{
    ULONG i;

    for (i = 0; i < State->LineCount; i++) {
        PNP_LINE line = &State->Lines[i];

        if (line->LineId != LineId) {
            continue;
        }
        State->RateQueries++;
        *TxBps = line->TxRateBps;
        *RxBps = line->RxRateBps;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG lineId = 0;
    ULONG tx = 0;
    ULONG rx = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Np, sizeof(g_Np));
    KeInitializeSpinLock(&g_Np.Lock);
    ExInitializeRundownProtection(&g_Np.Rundown);
    g_Np.TapiRegistered = TRUE;         /* GAP: the TAPI provider registration */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Np.Self = deviceObject;

    /* A 2 Mbit serial WAN line and an agile VPN: the oldest and newest entries side by side. */
    (VOID)NpAddLine(&g_Np, NpLineSerial, 2048000, 2048000, &lineId);
    (VOID)NpDial(&g_Np, lineId);
    (VOID)NpQueryRates(&g_Np, lineId, &tx, &rx);
    (VOID)NpHangup(&g_Np, lineId, TRUE);        /* the far end dropped */

    (VOID)NpAddLine(&g_Np, NpLineAgile, 100000000, 100000000, &lineId);
    (VOID)NpOidRequest(&g_Np, lineId, 0x00010101);

    /* The TAPI provider interface and the NDIS binding are GAPs: the TAPI kernel headers are not in this header set, so
     * they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NpPassThrough;
    return STATUS_SUCCESS;
}