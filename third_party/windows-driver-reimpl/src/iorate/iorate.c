/*
 * iorate.c — Clean-room C reimplementation of Microsoft's iorate.sys
 *             ("I/O rate control Filter")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "I/O rate control Filter"; ONE imported DLL only
 *    (ntoskrnl).
 * 2. The string table is the whole design: a list of critical-process paths -
 *      \system32\smss.exe, csrss.exe, wininit.exe, services.exe, lsass.exe,
 *      winlogon.exe, audiodg.exe, sihost.exe, dwm.exe, logonui.exe, svchost.exe
 *    - and the argument "-k dcomlaunch".
 *    That list is almost the boot order: session manager, subsystem, init,
 *    services, security authority, logon UI. It is an EXEMPTION LIST.
 * 3. What the driver does: Windows lets a process declare an I/O priority, and low
 *    priority work (background copy, indexing, cloud sync) must not saturate the
 *    disk and freeze the UI. iorate throttles low-priority I/O. But the processes
 *    above must never be throttled - throttle smss or lsass and the machine stops
 *    responding or becomes impossible to log into. Hence the list.
 *    "-k dcomlaunch" shows matching is not name-only: svchost hosts many services
 *    under different -k groups and the DCOM launcher group needs its own treatment.
 * 4. Why only ntoskrnl: this driver does not FORWARD I/O, it observes and delays.
 *    Throttling needs a delay on the path, not a lower driver to talk to. (Where the
 *    hook sits is a gap: I/O manager layer, or a filter that does not use FltMgr.)
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The attach point.
 *  - The throttling algorithm (token bucket? injected delay?).
 *  - The priority-to-rate mapping.
 *  - Whether the whitelist match normalises paths.
 *  - Where the policy lives in the registry.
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

#define IR_POOL_TAG 0x61726f69u   /* 'iora' */

/* The exemption list, verbatim from the string table. */
typedef struct _IR_EXEMPT {
    PCWSTR  ImagePath;
    PCWSTR  RequiredArgument;   /* NULL when the name alone is enough */
} IR_EXEMPT;

static const IR_EXEMPT g_Exempt[] = {
    { L"\\system32\\smss.exe",     NULL },
    { L"\\system32\\csrss.exe",    NULL },
    { L"\\system32\\wininit.exe",  NULL },
    { L"\\system32\\services.exe", NULL },
    { L"\\system32\\lsass.exe",    NULL },
    { L"\\system32\\winlogon.exe", NULL },
    { L"\\system32\\logonui.exe",  NULL },
    { L"\\system32\\sihost.exe",   NULL },
    { L"\\system32\\dwm.exe",      NULL },
    { L"\\system32\\audiodg.exe",  NULL },
    { L"\\system32\\svchost.exe",  L"-k dcomlaunch" }
};

typedef struct _IR_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    ULONG64         Tokens;
    ULONG64         TokenCapacity;
    ULONG64         RefillPerTick;
    ULONG64         CurrentTick;
    ULONG           ThrottledIoCount;
    ULONG           ExemptIoCount;
    BOOLEAN         Enabled;
    EX_RUNDOWN_REF  Rundown;
} IR_STATE, *PIR_STATE;

static IR_STATE g_Ir;

/* ------------------------------------------------------------------ */
/* Exemption matching                                                */
/* ------------------------------------------------------------------ */

/*
 * Both the path and, for svchost, the command line are compared. Matching on the
 * image name alone would exempt every svchost instance, which is wrong: only the
 * DCOM launcher group needs to skip throttling.
 */
static BOOLEAN
IrContains(_In_ PCWSTR Haystack, _In_ PCWSTR Needle)
{
    ULONG i;
    ULONG j;

    if (Haystack == NULL || Needle == NULL) {
        return FALSE;
    }

    for (i = 0; Haystack[i] != L'\0'; i++) {
        for (j = 0; Needle[j] != L'\0' && Haystack[i + j] == Needle[j]; j++) {
            /* character-wise scan */
        }
        if (Needle[j] == L'\0') {
            return TRUE;
        }
    }
    return FALSE;
}

static BOOLEAN
IrIsExempt(_In_ PCWSTR ImagePath, _In_opt_ PCWSTR CommandLine)
{
    ULONG i;

    if (ImagePath == NULL) {
        return FALSE;
    }

    for (i = 0; i < sizeof(g_Exempt) / sizeof(g_Exempt[0]); i++) {
        if (!IrContains(ImagePath, g_Exempt[i].ImagePath)) {
            continue;
        }
        if (g_Exempt[i].RequiredArgument == NULL) {
            return TRUE;                /* name is enough */
        }
        if (CommandLine != NULL && IrContains(CommandLine, g_Exempt[i].RequiredArgument)) {
            return TRUE;                /* name AND argument matched */
        }
    }
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Token bucket throttle                                             */
/* ------------------------------------------------------------------ */

/*
 * Throttling is a token bucket: each low-priority I/O consumes a token, and tokens
 * refill at a fixed rate. When the bucket is empty the request waits.
 * GAP: the refill rate and the capacity the original uses.
 */
static BOOLEAN
IrTakeToken(_Inout_ PIR_STATE State)
{
    KIRQL irql;
    BOOLEAN allowed = FALSE;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->Tokens == 0) {
        State->Tokens += State->RefillPerTick;      /* refill on demand */
        if (State->Tokens > State->TokenCapacity) {
            State->Tokens = State->TokenCapacity;
        }
    }
    if (State->Tokens > 0) {
        State->Tokens--;
        State->ThrottledIoCount++;
        allowed = TRUE;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    return allowed;
}

/* ------------------------------------------------------------------ */
/* Rate decision                                                     */
/* ------------------------------------------------------------------ */

/*
 * The decision order matters: exemption is checked FIRST, so a critical process is
 * never even considered for throttling regardless of how empty the bucket is.
 */
static BOOLEAN
IrMayProceed(_Inout_ PIR_STATE State, _In_ PCWSTR ImagePath, _In_opt_ PCWSTR CommandLine,
             _In_ BOOLEAN LowPriority)
{
    if (!State->Enabled) {
        return TRUE;
    }

    if (IrIsExempt(ImagePath, CommandLine)) {
        State->ExemptIoCount++;
        return TRUE;                    /* never throttled */
    }

    if (!LowPriority) {
        return TRUE;                    /* only low-priority I/O is shaped */
    }

    return IrTakeToken(State);
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
IrDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the configuration IOCTL set. */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
IrPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ir, sizeof(g_Ir));
    KeInitializeSpinLock(&g_Ir.Lock);
    ExInitializeRundownProtection(&g_Ir.Rundown);
    g_Ir.Enabled = TRUE;
    g_Ir.TokenCapacity = 100;
    g_Ir.RefillPerTick = 10;
    g_Ir.Tokens = g_Ir.TokenCapacity;

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_DISK_FILE_SYSTEM, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ir.Self = deviceObject;

    /* A critical process passes; a normal low-priority writer is shaped. */
    (VOID)IrMayProceed(&g_Ir, L"\\Device\\HarddiskVolume3\\Windows\\System32\\lsass.exe",
                       NULL, TRUE);
    (VOID)IrMayProceed(&g_Ir, L"\\Device\\HarddiskVolume3\\Windows\\System32\\svchost.exe",
                       L"-k dcomlaunch", TRUE);
    (VOID)IrMayProceed(&g_Ir, L"\\Device\\HarddiskVolume3\\App\\copy.exe", NULL, TRUE);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IrPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IrPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = IrDeviceControl;
    return STATUS_SUCCESS;
}