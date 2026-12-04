/*
 * prm.c — Clean-room C reimplementation of Microsoft's prm.sys
 *             ("Windows PRM Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows PRM Driver"; two DLLs - ntoskrnl and WDFLDR
 *    (KMDF).
 * 2. PRM is the Platform Runtime Mechanism, introduced in ACPI 6.4. The problem it
 *    attacks: firmware contains a lot of platform-specific code - read a temperature,
 *    change a power policy, handle a vendor event - and traditionally the only way to
 *    run it was an SMI, which is a black box: unpreemptable, undebuggable, and able to
 *    stall the machine for milliseconds. PRM replaces that with ordinary executable
 *    modules that the OS calls in normal context.
 *    Which explains the two API imports: MmLoadSystemImage and MmUnloadSystemImage.
 *    A PRM module is a separate PE image, not a set of exported driver functions, so
 *    the driver loads it like a kernel module, calls a handler, and unloads it.
 * 3. The rest of the strings follow from that:
 *      \SystemRoot\System32\PRMModules is where the modules live, and \Scratch is the
 *          staging area - a module is likely validated there before being loaded.
 *      HandlerMaxDuration is the whole point of PRM expressed as a parameter. An SMI
 *          may take as long as it likes; a PRM handler is REQUIRED to be bounded, and
 *          exceeding this is a violation to be detected rather than tolerated.
 *      the SDDL allows only SYSTEM and Administrators, because a handler runs in
 *          kernel context.
 * 4. The architectural difference in one table:
 *          SMI                      PRM
 *          invisible firmware ctx   ordinary kernel context
 *          not preemptable          preemptable
 *          not debuggable           debuggable
 *          unbounded latency        bounded
 *          crash = no dump          crash = catchable
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The ACPI PRM table structure and its parse.
 *  - The handler calling convention.
 *  - The default for HandlerMaxDuration and what happens on breach.
 *  - Module signature validation.
 *  - The purpose of the scratch area.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define PR_POOL_TAG 0x6d727070u   /* 'pprm' */
#define PR_MAX_MODULES 8
#define PR_MAX_HANDLERS 8

/* Observed strings. */
static const WCHAR g_ModulesDir[] = L"\\SystemRoot\\System32\\PRMModules";
static const WCHAR g_ScratchDir[] = L"\\SystemRoot\\System32\\PRMModules\\Scratch";
static const WCHAR g_ValueHandlerMaxDuration[] = L"HandlerMaxDuration";
static const WCHAR g_ValueTelemetryFlags[] = L"TelemetryFlags";
static const WCHAR g_PathFormat[] = L"%s\\%08x\\%s";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";

/* One handler exported by a module. */
typedef struct _PR_HANDLER {
    ULONG   HandlerIndex;
    GUID    HandlerGuid;
    ULONG   PolicyMask;             /* which platform policies it observes */
} PR_HANDLER, *PPR_HANDLER;

/* One loaded PRM module: a separate PE image, hence load/unload image. */
typedef struct _PR_MODULE {
    GUID        ModuleGuid;
    WCHAR       ImagePath[96];
    PVOID       LoadedImage;
    ULONG       HandlerCount;
    PR_HANDLER  Handlers[PR_MAX_HANDLERS];
    BOOLEAN     Loaded;
} PR_MODULE, *PPR_MODULE;

typedef struct _PR_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PR_MODULE       Modules[PR_MAX_MODULES];
    ULONG           ModuleCount;
    ULONG           HandlerMaxDurationMs;
    ULONG64         CurrentTickMs;
    ULONG           DurationViolations;
    ULONG           Invocations;
    ULONG           TelemetryFlags;
    EX_RUNDOWN_REF  Rundown;
} PR_STATE, *PPR_STATE;

static PR_STATE g_Pr;

/* ------------------------------------------------------------------ */
/* Module loading                                                    */
/* ------------------------------------------------------------------ */

/*
 * MmLoadSystemImage is what makes a PRM module usable: it is a PE image on disk, not
 * an export table. Note the staging directory - a module is placed under Scratch
 * before being loaded for real.
 * GAP: the ACPI table that supplies the module guid and path, and the signature
 * check.
 */
static NTSTATUS
PrLoadModule(_Inout_ PPR_STATE State, _In_ const GUID *ModuleGuid, _In_ PCWSTR FileName)
{
    KIRQL irql;
    PPR_MODULE module;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ModuleCount >= PR_MAX_MODULES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    module = &State->Modules[State->ModuleCount++];
    RtlZeroMemory(module, sizeof(*module));
    module->ModuleGuid = *ModuleGuid;
    for (i = 0; i < 95 && FileName[i] != L'\0'; i++) {
        module->ImagePath[i] = FileName[i];
    }

    /* GAP: MmLoadSystemImage on the combined path; the image handle is what proves
     * the load happened. */
    module->LoadedImage = NULL;
    module->Loaded = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ModulesDir;
    (VOID)g_ScratchDir;
    (VOID)g_PathFormat;
    return STATUS_SUCCESS;
}

static NTSTATUS
PrUnloadModule(_Inout_ PPR_MODULE Module)
{
    if (Module == NULL || !Module->Loaded) {
        return STATUS_NOT_FOUND;
    }
    /* GAP: MmUnloadSystemImage(Module->LoadedImage). */
    Module->LoadedImage = NULL;
    Module->Loaded = FALSE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Handler invocation                                                */
/* ------------------------------------------------------------------ */

/*
 * The measurement is the feature. A handler that exceeds HandlerMaxDuration is a
 * violation to be recorded, because the entire reason PRM exists is to replace
 * unbounded SMI latency with bounded calls. Allowing the overrun silently would give
 * back the very property being bought.
 * GAP: the calling convention and how the duration is actually measured.
 */
static NTSTATUS
PrInvokeHandler(_Inout_ PPR_STATE State, _Inout_ PPR_MODULE Module, _In_ ULONG HandlerIndex)
{
    ULONG64 startedAt;
    ULONG64 elapsed;

    if (Module == NULL || !Module->Loaded || HandlerIndex >= Module->HandlerCount) {
        return STATUS_NOT_FOUND;
    }

    startedAt = State->CurrentTickMs;
    State->Invocations++;

    /* GAP: the actual call into the module's handler. */

    elapsed = State->CurrentTickMs - startedAt;
    if (State->HandlerMaxDurationMs != 0 && elapsed > State->HandlerMaxDurationMs) {
        State->DurationViolations++;    /* recorded, not tolerated */
    }

    (VOID)g_ValueHandlerMaxDuration;
    (VOID)g_ValueTelemetryFlags;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PrPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    GUID sampleGuid;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pr, sizeof(g_Pr));
    KeInitializeSpinLock(&g_Pr.Lock);
    ExInitializeRundownProtection(&g_Pr.Rundown);
    g_Pr.HandlerMaxDurationMs = 100;    /* a bound, which is the point */
    g_Pr.CurrentTickMs = 1000;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pr.Self = deviceObject;

    RtlZeroMemory(&sampleGuid, sizeof(sampleGuid));
    if (NT_SUCCESS(PrLoadModule(&g_Pr, &sampleGuid, L"SamplePrmModule.dll"))) {
        PPR_MODULE module = &g_Pr.Modules[0];

        /* One handler, invoked once, then unloaded. */
        module->HandlerCount = 1;
        module->Handlers[0].HandlerIndex = 0;
        RtlZeroMemory(&module->Handlers[0].HandlerGuid, sizeof(GUID));
        (VOID)PrInvokeHandler(&g_Pr, module, 0);
        (VOID)PrUnloadModule(module);
    }

    (VOID)g_Sddl;
    (VOID)g_ScratchDir;
    (VOID)g_ValueTelemetryFlags;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PrPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PrPassThrough;
    return STATUS_SUCCESS;
}