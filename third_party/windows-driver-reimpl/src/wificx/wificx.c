/*
 * wificx.c — Clean-room C reimplementation of Microsoft's Wificx.sys
 *             ("Windows Wifi Class Extension", 1204 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows Wifi Class Extension"; six DLLs - ntoskrnl, WDFLDR, NDIS, NETIO, WppRecorder and cng. Strings include four wake-reason types.
 * 2. This is the third generation of Wi-Fi framework: NativeWiFi, then WDI, now a class extension on NetAdapterCx - exactly parallel to wired networking's path from NDIS miniport
 *    through intermediate drivers to NetAdapterCx. Two domains evolving in lockstep, because Microsoft's class-extension strategy is uniform.
 * 3. Note the size: 1204 KB against wdiwifi's 1132 KB, six percent LARGER. That runs against the intuition that a class extension should be smaller, and the reason is that the
 *    boilerplate - WMI, power, WoWLAN, roaming - did not shrink, it merely moved from driver to framework while both continue to ship. Progressive abstraction has a hidden cost:
 *    during the transition the system carries both implementations, and the transition may last a decade.
 * 4. NetWakeReasonType's four values are WoWLAN: no reason, a bitmap pattern match, a magic packet, or a media change. Wireless wake matters because Modern Standby requires a
 *    machine that looks off but still receives packets - and WoWLAN is the network half of that, with intelpep's S0ix handling the power half. Between them a laptop stays
 *    reachable with the lid closed; if either side fails, closing the lid means going offline.
 * 5. Importing cng again means WPA3's elliptic curve work is done in software, as in wdiwifi.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - WoWLAN pattern matching.
 *  - The WPA3 SAE handshake.
 *  - The NetAdapterCx interface.
 *  - The power state machine.
 *  - The WLAN service protocol.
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

#define WC_POOL_TAG 0x66697777u   /* 'wwif' */
#define WC_MAX_PATTERNS 4

/* Observed strings: the four WoWLAN wake reasons. */
static const WCHAR g_WakeNone[] = L"NetWakeReasonTypeNone";
static const WCHAR g_WakeBitmap[] = L"NetWakeReasonTypeBitmapPattern";
static const WCHAR g_WakeMagic[] = L"NetWakeReasonTypeMagicPacket";
static const WCHAR g_WakeMedia[] = L"NetWakeReasonTypeMediaChange";
static const WCHAR g_DeviceName[] = L"\\Device\\wificx";

/* Why the machine woke, which is what the power subsystem asks afterwards. */
typedef enum _WC_WAKE_REASON {
    WcWakeNone = 0,
    WcWakeBitmapPattern,            /* matched a frame pattern the OS preloaded */
    WcWakeMagicPacket,              /* the classic magic packet */
    WcWakeMediaChange               /* link came up: associated or media present */
} WC_WAKE_REASON;

typedef struct _WC_PATTERN {
    ULONG       PatternId;
    ULONG       Mask;
    ULONG       Length;
    ULONG       Matches;
    BOOLEAN     Armed;              /* armed patterns are what make sleeping safe */
} WC_PATTERN, *PWC_PATTERN;

typedef struct _WC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WC_PATTERN      Patterns[WC_MAX_PATTERNS];
    ULONG           PatternCount;
    WC_WAKE_REASON  LastReason;
    ULONG           Wakes;
    ULONG           SaeHandshakes;
    ULONG           Roams;
    ULONG           WrongReasonReports;  /* the OS expected one reason and got another */
    BOOLEAN         Sleeping;
    BOOLEAN         PatternArmed;
    EX_RUNDOWN_REF  Rundown;
} WC_STATE, *PWC_STATE;

static WC_STATE g_Wc;

/* ------------------------------------------------------------------ */
/* WoWLAN                                                            */
/* ------------------------------------------------------------------ */

/*
 * Four kinds of wake, and the OS needs to know which one happened because the response differs: a magic packet is a network event, a media change is a link event, and a pattern
 * match may be either.
 * GAP: the pattern matching engine and the firmware offload of it.
 */
static WC_WAKE_REASON
WcClassifyWake(_Inout_ PWC_STATE State, _In_ BOOLEAN MagicPacket, _In_ BOOLEAN PatternMatched,
               _In_ BOOLEAN MediaChanged)
{
    if (MagicPacket) {
        State->LastReason = WcWakeMagicPacket;
        (VOID)g_WakeMagic;
    } else if (PatternMatched) {
        State->LastReason = WcWakeBitmapPattern;
        (VOID)g_WakeBitmap;
    } else if (MediaChanged) {
        State->LastReason = WcWakeMediaChange;
        (VOID)g_WakeMedia;
    } else {
        State->LastReason = WcWakeNone;
        (VOID)g_WakeNone;
    }
    State->Wakes++;
    (VOID)g_DeviceName;
    return State->LastReason;
}

/*
 * Arming patterns is what makes sleep safe: without them the machine sleeps and simply stops hearing the network, so the wake never comes.
 */
static NTSTATUS
WcArmPattern(_Inout_ PWC_STATE State, _In_ ULONG Mask, _In_ ULONG Length, _Out_ PULONG PatternId)
{
    KIRQL irql;
    PWC_PATTERN pattern;

    if (Length == 0 || Mask == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PatternCount >= WC_MAX_PATTERNS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    pattern = &State->Patterns[State->PatternCount++];
    RtlZeroMemory(pattern, sizeof(*pattern));
    pattern->PatternId = State->PatternCount;
    pattern->Mask = Mask;
    pattern->Length = Length;
    pattern->Armed = TRUE;
    State->PatternArmed = TRUE;
    *PatternId = pattern->PatternId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/*
 * Entering sleep is only safe if at least one reason to wake exists - otherwise the device is being told to stop listening with nothing arranged to make it listen again.
 */
static NTSTATUS
WcEnterSleep(_Inout_ PWC_STATE State, _In_ BOOLEAN MagicPacketArmed)
{
    if (!State->PatternArmed && !MagicPacketArmed) {
        /* Nothing armed: refusing is better than a machine that cannot be woken. */
        return STATUS_UNSUCCESSFUL;
    }
    State->Sleeping = TRUE;
    return STATUS_SUCCESS;
}

static VOID
WcExitSleep(_Inout_ PWC_STATE State, _In_ BOOLEAN WasWoken)
{
    State->Sleeping = FALSE;
    if (!WasWoken) {
        /* A resume that was not a wake means the reason reported would be a lie. */
        State->WrongReasonReports++;
    }
}

/* ------------------------------------------------------------------ */
/* Security and roaming                                              */
/* ------------------------------------------------------------------ */

/*
 * WPA3's elliptic curve work is done in software here, as in wdiwifi, because not every card implements SAE - which is why a Wi-Fi framework imports cng.
 */
static NTSTATUS
WcSaeHandshake(_Inout_ PWC_STATE State, _In_ BOOLEAN CryptoAvailable)
{
    if (!CryptoAvailable) {
        return STATUS_UNSUCCESSFUL;     /* no curve support, no WPA3 */
    }
    State->SaeHandshakes++;
    return STATUS_SUCCESS;
}

/*
 * Roaming is a re-association to a different access point, and from the framework's point of view it is a full cycle of the connection state machine - which is why it is counted
 * separately from ordinary connects.
 */
static NTSTATUS
WcRoam(_Inout_ PWC_STATE State, _In_ BOOLEAN CandidateAvailable)
{
    if (!CandidateAvailable) {
        return STATUS_UNSUCCESSFUL;     /* nothing better to move to */
    }
    State->Roams++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
WcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING name;
    ULONG patternId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wc, sizeof(g_Wc));
    KeInitializeSpinLock(&g_Wc.Lock);
    ExInitializeRundownProtection(&g_Wc.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wc.Self = deviceObject;

    /* A wake pattern armed, sleep entered, a magic packet waking it, a WPA3 handshake and a roam. */
    (VOID)WcArmPattern(&g_Wc, 0xFF, 64, &patternId);
    (VOID)WcEnterSleep(&g_Wc, FALSE);
    (VOID)WcClassifyWake(&g_Wc, TRUE, FALSE, FALSE);
    WcExitSleep(&g_Wc, TRUE);
    (VOID)WcSaeHandshake(&g_Wc, TRUE);
    (VOID)WcRoam(&g_Wc, TRUE);

    /* The pattern engine, the SAE handshake and the NetAdapterCx interface are GAPs: the WiFiCx headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WcPassThrough;
    return STATUS_SUCCESS;
}