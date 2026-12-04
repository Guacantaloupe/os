/*
 * ufxchipidea.c — Clean-room C reimplementation of Microsoft's UfxChipidea.sys
 *                   ("UFX Chipidea Client Driver", 137.3 KB, recovered from the DriverStore)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: four imports - ntoskrnl, HAL, WppRecorder and WDFLDR - nineteen Unicode strings and fifty ASCII symbols. The strings PORTSC1 and OTGSC are register names, and the
 *    symbols name UFXDEVICE_PRIVCONTEXT, UFXENDPOINT_PRIVCONTEXT, CHIPIDEAINTERRUPTDATA, ChipIdeaTransferPrime, EPQUEUEDATA and PROPRIETARY_CHARGER_CONTEXT.
 * 2. UFX is USB Function eXtension - the DEVICE side class extension, where Ucx01000 is the host side. So this project now has both ends of one USB stack, and this one lets a
 *    Windows machine act as a USB peripheral.
 * 3. Chipidea is a USB controller IP core that Synopsys acquired in 2009, and ufxsynopsys is the later core from the same vendor. PORTSC1 is an EHCI port register and OTGSC is
 *    On-The-Go status: so this silicon is EHCI-compatible with OTG, which is what lets one physical connector change roles at runtime.
 * 4. PROPRIETARY_CHARGER_CONTEXT is a problem the host side never has: is the thing just plugged in a charger or a host? Vendors signal chargers with non-standard voltages on D+
 *    and D-, so detection has to be proprietary. A private protocol that exists only on the device side.
 * 5. PoFxPowerControl shows dependency in power management: a function controller does not decide to suspend, the host decides - so this driver responds rather than chooses, the
 *    inverse of intelpep coordinating SoC power domains as the authority.
 * 6. Two master/slave pairs are now complete, USB and I3C, and the USB one is the dynamic case, because the same connector can run either role and which driver is active depends on
 *    the role currently negotiated.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The UFX class extension interface.
 *  - The Chipidea register set.
 *  - OTG role switching.
 *  - The charger detection voltage table.
 *  - Endpoint queueing.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_BUSY
#define STATUS_DEVICE_BUSY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define UF_POOL_TAG 0x33636675u   /* 'ufc3' */
#define UF_MAX_ENDPOINTS 8
#define UF_EP0 0

/* Observed strings: register names, transfer tracing, and the charger context. */
static const WCHAR g_RegPortSc1[] = L"PORTSC1";
static const WCHAR g_RegOtgSc[] = L"OTGSC";
static const WCHAR g_TraceCompleted[] = L"TransferCompleted";
static const WCHAR g_TraceCancelled[] = L"TransferCancelled";
static const WCHAR g_TraceBegin[] = L"Begin transfer";
static const WCHAR g_TraceRenew[] = L"Renewing timer";
static const char g_SymCharger[] = "PROPRIETARY_CHARGER_CONTEXT";
static const char g_SymPrime[] = "ChipIdeaTransferPrime";
static const char g_SymQueue[] = "EPQUEUEDATA";
static const char g_SymInterrupt[] = "CHIPIDEAINTERRUPTDATA";

/* Which role the connector currently plays. OTG is what allows the change. */
typedef enum _UF_ROLE {
    UfRoleFunction = 0,             /* we are the device: this driver drives it */
    UfRoleHost,                     /* we are the host: Ucx01000 drives it instead */
    UfRoleNone                      /* nothing attached */
} UF_ROLE;

/* What the charger detector concluded from the D+/D- voltages. */
typedef enum _UF_CHARGER {
    UfChargerNone = 0,
    UfChargerStandardDownstream,    /* an ordinary host port */
    UfChargerDedicated,             /* a wall charger with data lines shorted */
    UfChargerProprietary            /* a vendor charger, voltages only it uses */
} UF_CHARGER;

/* One endpoint: on the device side each is primed with a buffer the host will fill or drain. */
typedef struct _UF_ENDPOINT {
    ULONG       EndpointId;
    ULONG       MaxPacket;
    ULONG64     BytesTransferred;
    ULONG       Primes;
    ULONG       Completions;
    ULONG       Cancellations;
    ULONG       Timeouts;           /* the renewing-timer path */
    BOOLEAN     Active;
    BOOLEAN     Stalled;
} UF_ENDPOINT, *PUF_ENDPOINT;

typedef struct _UF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UF_ENDPOINT     Endpoints[UF_MAX_ENDPOINTS];
    ULONG           EndpointCount;
    UF_ROLE         Role;
    UF_CHARGER      Charger;
    ULONG           RoleSwitches;
    ULONG           Interrupts;
    ULONG           Suspends;
    ULONG           Resumes;
    ULONG           InvalidPrimes;  /* priming a stalled or inactive endpoint */
    BOOLEAN         Suspended;
    EX_RUNDOWN_REF  Rundown;
} UF_STATE, *PUF_STATE;

static UF_STATE g_Uf;

/* ------------------------------------------------------------------ */
/* Role                                                              */
/* ------------------------------------------------------------------ */

/*
 * OTG lets one connector be either end, and OTGSC is the register that says which. The same physical port can run this driver or the host class extension, and which one is active
 * depends on the role currently negotiated - the only place in this project where the answer changes at runtime.
 * GAP: the UFX class extension interface and the Chipidea register set.
 */
static NTSTATUS
UfSetRole(_Inout_ PUF_STATE State, _In_ UF_ROLE Role)
{
    KIRQL irql;

    if (Role > UfRoleNone) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->Role == Role) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_SUCCESS;      /* no change */
    }
    if (Role == UfRoleFunction && State->Role == UfRoleHost) {
        /* Going from host to device: every endpoint has to be re-primed from scratch. */
        for (ULONG i = 0; i < State->EndpointCount; i++) {
            State->Endpoints[i].Active = FALSE;
            State->Endpoints[i].Stalled = FALSE;
        }
    }
    State->Role = Role;
    State->RoleSwitches++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_RegOtgSc;
    (VOID)g_RegPortSc1;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Charger                                                           */
/* ------------------------------------------------------------------ */

/*
 * A device-side controller must answer a question the host never asks: is the thing just plugged in a charger or a host? Chargers are distinguished by non-standard voltages on the
 * data lines, so the table is proprietary by construction.
 */
static NTSTATUS
UfDetectCharger(_Inout_ PUF_STATE State, _In_ ULONG DpMillivolts, _In_ ULONG DmMillivolts,
                _Out_ UF_CHARGER* Charger)
{
    if (DpMillivolts == 0 && DmMillivolts == 0) {
        /* Both lines low: nothing attached, not even a charger. */
        State->Charger = UfChargerNone;
        *Charger = UfChargerNone;
        return STATUS_UNSUCCESSFUL;
    }
    if (DpMillivolts == DmMillivolts && DpMillivolts > 0) {
        /* Data lines held at the same level: a dedicated charger with them shorted. */
        State->Charger = UfChargerDedicated;
    } else if (DpMillivolts < 400) {
        /* Ordinary host signalling levels. */
        State->Charger = UfChargerStandardDownstream;
    } else {
        /* Neither pattern: a vendor charger using voltages only it knows. */
        State->Charger = UfChargerProprietary;
        (VOID)g_SymCharger;
    }
    *Charger = State->Charger;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Endpoints                                                         */
/* ------------------------------------------------------------------ */

static NTSTATUS
UfOpenEndpoint(_Inout_ PUF_STATE State, _In_ ULONG MaxPacket, _Out_ PULONG EndpointId)
{
    KIRQL irql;
    PUF_ENDPOINT ep;

    if (MaxPacket == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EndpointCount >= UF_MAX_ENDPOINTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ep = &State->Endpoints[State->EndpointCount];
    RtlZeroMemory(ep, sizeof(*ep));
    ep->EndpointId = State->EndpointCount;
    ep->MaxPacket = MaxPacket;
    ep->Active = TRUE;
    *EndpointId = State->EndpointCount;
    State->EndpointCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_SymQueue;
    (VOID)g_SymInterrupt;
    return STATUS_SUCCESS;
}

/*
 * Priming is what a device does instead of issuing: it hands the controller a buffer and waits for the host to move data. Priming a stalled endpoint is a bug, so it is counted
 * rather than ignored.
 */
static NTSTATUS
UfPrimeEndpoint(_Inout_ PUF_STATE State, _In_ ULONG EndpointId, _In_ ULONG Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (State->Role != UfRoleFunction) {
        /* Not the device any more: there is nothing to prime. */
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < State->EndpointCount; i++) {
        PUF_ENDPOINT ep = &State->Endpoints[i];

        if (ep->EndpointId != EndpointId) {
            continue;
        }
        if (!ep->Active || ep->Stalled) {
            State->InvalidPrimes++;
            return STATUS_UNSUCCESSFUL;
        }
        ep->Primes++;
        (VOID)g_SymPrime;
        (VOID)g_TraceBegin;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
UfOnTransferComplete(_Inout_ PUF_STATE State, _In_ ULONG EndpointId, _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < State->EndpointCount; i++) {
        PUF_ENDPOINT ep = &State->Endpoints[i];

        if (ep->EndpointId != EndpointId) {
            continue;
        }
        if (ep->Primes == 0) {
            /* A completion with no prime: the queue accounting is already wrong. */
            return STATUS_UNSUCCESSFUL;
        }
        ep->BytesTransferred += Length;
        ep->Completions++;
        (VOID)g_TraceCompleted;
        (VOID)g_TraceRenew;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
UfCancelTransfer(_Inout_ PUF_STATE State, _In_ ULONG EndpointId)
{
    ULONG i;

    for (i = 0; i < State->EndpointCount; i++) {
        PUF_ENDPOINT ep = &State->Endpoints[i];

        if (ep->EndpointId != EndpointId) {
            continue;
        }
        if (ep->Primes == 0) {
            return STATUS_UNSUCCESSFUL;     /* nothing in flight */
        }
        ep->Primes--;
        ep->Cancellations++;
        (VOID)g_TraceCancelled;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
UfOnInterrupt(_Inout_ PUF_STATE State, _In_ BOOLEAN TimeoutRenewed)
{
    State->Interrupts++;
    if (TimeoutRenewed) {
        /* The controller asks for the timer to be rescheduled rather than reporting progress. */
        for (ULONG i = 0; i < State->EndpointCount; i++) {
            State->Endpoints[i].Timeouts++;
        }
        (VOID)g_TraceRenew;
    }
}

/* ------------------------------------------------------------------ */
/* Power                                                             */
/* ------------------------------------------------------------------ */

/*
 * A function controller does not decide to suspend - the host does. So this responds to PoFx rather than choosing, the inverse of a PEP coordinating power domains as the
 * authority.
 */
static NTSTATUS
UfSetSuspended(_Inout_ PUF_STATE State, _In_ BOOLEAN Suspend)
{
    if (State->Role != UfRoleFunction) {
        return STATUS_UNSUCCESSFUL;     /* host role: power is the host extension business */
    }
    if (Suspend == State->Suspended) {
        return STATUS_UNSUCCESSFUL;     /* already in that state */
    }
    State->Suspended = Suspend;
    if (Suspend) {
        State->Suspends++;
    } else {
        State->Resumes++;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */
static NTSTATUS NTAPI
UfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG ep0 = 0;
    ULONG ep1 = 0;
    UF_CHARGER charger = UfChargerNone;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Uf, sizeof(g_Uf));
    KeInitializeSpinLock(&g_Uf.Lock);
    ExInitializeRundownProtection(&g_Uf.Rundown);
    g_Uf.Role = UfRoleNone;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Uf.Self = deviceObject;

    /* Nothing attached, then a dedicated charger detected, then the role becomes function, two endpoints open, one prime completes and one is cancelled. */
    (VOID)UfSetRole(&g_Uf, UfRoleFunction);
    (VOID)UfDetectCharger(&g_Uf, 200, 200, &charger);      /* data lines shorted: dedicated */
    (VOID)UfOpenEndpoint(&g_Uf, 64, &ep0);
    (VOID)UfOpenEndpoint(&g_Uf, 512, &ep1);
    (VOID)UfPrimeEndpoint(&g_Uf, ep0, 8);
    (VOID)UfPrimeEndpoint(&g_Uf, ep1, 512);
    (VOID)UfOnTransferComplete(&g_Uf, ep1, 512);
    (VOID)UfCancelTransfer(&g_Uf, ep0);
    UfOnInterrupt(&g_Uf, TRUE);
    (VOID)UfSetSuspended(&g_Uf, TRUE);

    /* The UFX interface, the Chipidea registers, OTG role switching and the charger voltage table are GAPs: the IP is licensed and its registers are not published, so they are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UfPassThrough;
    return STATUS_SUCCESS;
}
