/*
 * verifierext.c — Clean-room C reimplementation of Microsoft's VerifierExt.sys
 *                   ("Driver Verifier Extension", 275 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Driver Verifier Extension"; two DLLs - ntoskrnl and HAL. The string table is nine XDV option names plus the device name and a "tip stop time".
 * 2. Those nine are XDV's check categories, and the list is itself a taxonomy of driver verification: object tracking, plugin testing, driver isolation, information disclosure,
 *    standard and extended DDI compliance, automatic failure injection, ETW logging and additional DDI checks. Note how far above the classic verifier this sits - Special
 *    Pool and IRQL Checking watch memory, while XDV watches whether the driver used the API correctly.
 * 3. ObjTrkDemo's "Demo" suffix is interesting: reference-count leak detection is hard to understand from its output, so there is a mode that manufactures a leak on purpose to show
 *    the developer what the report looks like. Teaching diagnostics, shipped in a production binary - because reading verifier output is part of developing a driver.
 * 4. DrvIso matters most in practice. A driver is one instance serving many clients, so state kept in a global variable - "the current request" - is destroyed by the second
 *    client. As a verifier option this must be checking re-entrancy, which is among the most common driver bugs and invisible until two callers overlap.
 * 5. InfoDisc checks the kernel-to-user boundary: a driver allocates a structure, fills some of it, copies the whole thing out, and the uninitialised remainder leaks kernel
 *    data - pointers, other processes' contents. This project now has information-leak defence at three levels: application DLP in MsSecFlt, content protection in PEAuth, and
 *    the kernel's own carelessness here. All three stop data going where it should not; this one is the lowest level of the three.
 * 6. AutoFail is the same mechanism as Wdf01000's VerifierAllocateFailCount, and XdvTipStopTime's "stop time" mirrors BTHPORT's DebugModeExpiry: verification and debug modes
 *    expire, because production should not sit in them. The second time-limited mode in this project, for the same reason.
 * 7. Verification has three layers and XDV is the middle one: the classic verifier owns memory, XDV owns API contracts, and Wdf01000's verifier owns WDF objects. Layers of
 *    abstraction, layers of verification - and the principle is that verification cannot cross layers, because a higher layer does not know a lower one's internals. Five kinds
 *    of verifier now appear here, one per layer.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Each XDV check's implementation.
 *  - The DDI compliance table.
 *  - Cooperation with the classic verifier.
 *  - The ETW event format.
 *  - What TIP means.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define VE_POOL_TAG 0x74657678u   /* 'xvet' */
#define VE_MAX_CHECKS 9
#define VE_MAX_OBJECTS 8

/* Observed strings: XDV's nine check categories. */
static const WCHAR g_OptObjTrkDemo[] = L"ObjTrkDemo";
static const WCHAR g_OptPluginTest[] = L"PluginTest";
static const WCHAR g_OptDrvIso[] = L"DrvIso";
static const WCHAR g_OptInfoDisc[] = L"InfoDisc";
static const WCHAR g_OptDdiStd[] = L"DdiStd";
static const WCHAR g_OptDdiMore[] = L"DdiMore";
static const WCHAR g_OptAutoFail[] = L"AutoFail";
static const WCHAR g_OptEtwLog[] = L"EtwLog";
static const WCHAR g_OptDdiAdd[] = L"DdiAdd";
static const WCHAR g_DeviceName[] = L"\\DosDevices\\VerifierExt";
static const WCHAR g_ValueTipStopTime[] = L"XdvTipStopTime";
static const WCHAR g_ValueVerifierOptions[] = L"XdvVerifierOptions";

/* The nine checks, in the order the options appear. */
typedef enum _VE_CHECK {
    VeCheckObjectTracking = 0,      /* reference count leaks */
    VeCheckPluginTest,              /* the plugin mechanism itself */
    VeCheckDriverIsolation,         /* re-entrancy of shared state */
    VeCheckInfoDisclosure,          /* uninitialised data copied to user mode */
    VeCheckDdiStandard,             /* standard API contracts */
    VeCheckDdiExtended,             /* extended API contracts */
    VeCheckAutoFail,                /* fail an allocation on request */
    VeCheckEtwLog,
    VeCheckDdiAdditional
} VE_CHECK;

/* An object under tracking, which is how reference leaks become visible. */
typedef struct _VE_OBJECT {
    ULONG       ObjectId;
    ULONG       References;
    ULONG       Allocations;
    ULONG       Releases;
    BOOLEAN     Live;
    BOOLEAN     DemoLeak;           /* deliberately leaked to demonstrate the report */
} VE_OBJECT, *PVE_OBJECT;

typedef struct _VE_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VE_OBJECT       Objects[VE_MAX_OBJECTS];
    ULONG           ObjectCount;
    ULONG           Enabled[VE_MAX_CHECKS];
    ULONG           ObjectLeaks;
    ULONG           ReentrancyConflicts;
    ULONG           DisclosureBlocks;
    ULONG           DdiViolations;
    ULONG           InjectedFailures;
    ULONG64         StopTime;       /* verification modes expire */
    ULONG           DemoRuns;
    BOOLEAN         Active;
    EX_RUNDOWN_REF  Rundown;
} VE_STATE, *PVE_STATE;

static VE_STATE g_Ve;

/* ------------------------------------------------------------------ */
/* Object tracking                                                   */
/* ------------------------------------------------------------------ */

/*
 * A live object with no references left is a leak, and the demo mode manufactures exactly that so a developer can see what the report looks like - teaching diagnostics inside a
 * verifier.
 */
static NTSTATUS
VeTrackObject(_Inout_ PVE_STATE State, _In_ BOOLEAN DemoLeak, _Out_ PULONG ObjectId)
{
    KIRQL irql;
    PVE_OBJECT object;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ObjectCount >= VE_MAX_OBJECTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    object = &State->Objects[State->ObjectCount++];
    RtlZeroMemory(object, sizeof(*object));
    object->ObjectId = State->ObjectCount;
    object->References = 1;
    object->Allocations = 1;
    object->Live = TRUE;
    object->DemoLeak = DemoLeak;
    if (DemoLeak) {
        State->DemoRuns++;
    }
    *ObjectId = object->ObjectId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_OptObjTrkDemo;
    return STATUS_SUCCESS;
}

static NTSTATUS
VeDereferenceObject(_Inout_ PVE_STATE State, _In_ ULONG ObjectId)
{
    ULONG i;

    for (i = 0; i < State->ObjectCount; i++) {
        PVE_OBJECT object = &State->Objects[i];

        if (object->ObjectId != ObjectId) {
            continue;
        }
        if (object->References == 0) {
            /* Dereferencing below zero is as much a bug as leaking. */
            return STATUS_UNSUCCESSFUL;
        }
        object->References--;
        object->Releases++;
        if (object->References == 0) {
            object->Live = FALSE;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * The report: objects still live after the driver unloaded are leaks, and the demo ones are there so the format is recognisable.
 */
static ULONG
VeReportLeaks(_Inout_ PVE_STATE State)
{
    ULONG i;
    ULONG leaks = 0;

    for (i = 0; i < State->ObjectCount; i++) {
        if (State->Objects[i].Live && State->Objects[i].References > 0) {
            leaks++;
            if (!State->Objects[i].DemoLeak) {
                State->ObjectLeaks++;
            }
        }
    }
    return leaks;
}

/* ------------------------------------------------------------------ */
/* Re-entrancy                                                       */
/* ------------------------------------------------------------------ */

/*
 * A driver is one instance serving many clients. State in a global variable - "the current request" - is destroyed by the second client, and the bug is invisible until two
 * callers overlap, which is what this check watches for.
 */
static NTSTATUS
VeEnterRoutine(_Inout_ PVE_STATE State, _In_ ULONG RoutineId, _In_ BOOLEAN *Busy)
{
    if (Busy == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (*Busy) {
        /* Two callers inside the same routine: whatever global it uses is already corrupted. */
        State->ReentrancyConflicts++;
        (VOID)g_OptDrvIso;
        return STATUS_UNSUCCESSFUL;
    }
    *Busy = TRUE;
    (VOID)RoutineId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Information disclosure                                            */
/* ------------------------------------------------------------------ */

/*
 * The commonest form: a structure partially filled and then copied wholesale to user mode, with the uninitialised remainder leaking kernel pointers and other processes' data.
 */
static NTSTATUS
VeCheckUserBuffer(_Inout_ PVE_STATE State, _In_ ULONG BufferLength, _In_ ULONG InitialisedLength)
{
    if (InitialisedLength > BufferLength) {
        return STATUS_INVALID_PARAMETER;
    }
    if (InitialisedLength < BufferLength) {
        /* Refuse rather than return uninitialised kernel memory. */
        State->DisclosureBlocks++;
        (VOID)g_OptInfoDisc;
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DDI compliance                                                    */
/* ------------------------------------------------------------------ */

/*
 * XDV's core: was the API called correctly - right IRQL, right locking, right order. This is a layer above the classic verifier, which only watches memory.
 */
static NTSTATUS
VeCheckDdiCall(_Inout_ PVE_STATE State, _In_ VE_CHECK Check, _In_ BOOLEAN ContractSatisfied)
{
    if (Check != VeCheckDdiStandard && Check != VeCheckDdiExtended && Check != VeCheckDdiAdditional) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!ContractSatisfied) {
        State->DdiViolations++;
        (VOID)g_OptDdiStd;
        (VOID)g_OptDdiMore;
        (VOID)g_OptDdiAdd;
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

/*
 * Failure injection, the same mechanism as Wdf01000's allocation-failure counter.
 */
static NTSTATUS
VeInjectFailure(_Inout_ PVE_STATE State, _In_ BOOLEAN ShouldFail)
{
    if (!ShouldFail) {
        return STATUS_SUCCESS;
    }
    State->InjectedFailures++;
    (VOID)g_OptAutoFail;
    return STATUS_INSUFFICIENT_RESOURCES;
}

/* ------------------------------------------------------------------ */
/* Lifetime                                                          */
/* ------------------------------------------------------------------ */

/*
 * Verification modes expire, because production should not sit in them - the same reasoning as BTHPORT's debug mode.
 */
static NTSTATUS
VeEnable(_Inout_ PVE_STATE State, _In_ ULONG Options, _In_ ULONG64 Now, _In_ ULONG Duration)
{
    ULONG i;

    if (Duration == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < VE_MAX_CHECKS; i++) {
        State->Enabled[i] = (Options & (1u << i)) ? 1u : 0u;
    }
    State->StopTime = Now + Duration;
    State->Active = TRUE;

    (VOID)g_DeviceName;
    (VOID)g_ValueVerifierOptions;
    (VOID)g_ValueTipStopTime;
    (VOID)g_OptPluginTest;
    (VOID)g_OptEtwLog;
    return STATUS_SUCCESS;
}

static VOID
VeTick(_Inout_ PVE_STATE State, _In_ ULONG64 Now)
{
    if (State->Active && Now >= State->StopTime) {
        /* Back to production: the verifier had its window. */
        State->Active = FALSE;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
VePassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG objectId = 0;
    BOOLEAN busy = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ve, sizeof(g_Ve));
    KeInitializeSpinLock(&g_Ve.Lock);
    ExInitializeRundownProtection(&g_Ve.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ve.Self = deviceObject;

    /* All checks on for a window: an object tracked and released, a demo leak, a re-entrancy, a partial buffer refused, a DDI violation and an injected failure. */
    (VOID)VeEnable(&g_Ve, 0x1FF, 1000, 500);
    (VOID)VeTrackObject(&g_Ve, FALSE, &objectId);
    (VOID)VeDereferenceObject(&g_Ve, objectId);
    (VOID)VeTrackObject(&g_Ve, TRUE, &objectId);       /* the demo leak */
    (VOID)VeReportLeaks(&g_Ve);
    (VOID)VeEnterRoutine(&g_Ve, 1, &busy);
    (VOID)VeEnterRoutine(&g_Ve, 1, &busy);             /* re-entered */
    (VOID)VeCheckUserBuffer(&g_Ve, 64, 32);            /* refused: partially initialised */
    (VOID)VeCheckDdiCall(&g_Ve, VeCheckDdiStandard, FALSE);
    (VOID)VeInjectFailure(&g_Ve, TRUE);
    VeTick(&g_Ve, 2000);                               /* the window closed */

    /* The XDV implementations, the DDI compliance table and the ETW format are GAPs: the verifier headers are not in this header set, and TIP's expansion is unknown, so
     * they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VePassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VePassThrough;
    return STATUS_SUCCESS;
}