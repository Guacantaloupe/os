/*
 * ialpss2i_gpio2_bxt_p.c — Clean-room C reimplementation of Intel's
 *                          iaLPSS2i_GPIO2_BXT_P.sys
 *                          ("Intel(R) Serial IO GPIO Driver v2", 91 KB, 30.100.1816.1)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription is IDENTICAL to iaLPSS2i_GPIO2 (round 185), the imports are identical,
 *    and the version differs only in the last field - 30.100.1816.1 against 30.100.1816.3.
 * 2. BXT is Braswell, Intel's low-power Atom platform from 2015, and the _P suffix marks a specific
 *    variant. So these two files are the same driver for different platforms, selected by INF on
 *    different ACPI hardware ids rather than by probing register differences at run time.
 * 3. This is the fourth case in this project of one driver shipping in several variants: percsas3i and
 *    megasas2i differ by BRAND (Dell versus generic), while these two differ by PLATFORM CODENAME. The
 *    reason vendors do it is practical - INF matching is simpler, a fix for one platform cannot regress
 *    another, and WHQL certification runs per file. The cost is a drivers directory full of similarly
 *    named .sys files, which is part of why this project's workorder has 425 entries.
 * 4. The judgement worth recording is about the REMAINING work: a large share of the 196 unfinished items
 *    are variants like this one - more Intel Serial IO platforms, more vendor StorPort miniports, more
 *    USB chipset drivers. They cost far less than a new mechanism, but the workorder counts files rather
 *    than mechanisms, and that mismatch is one structural reason 425 could not be finished here.
 * 5. Skeleton-level, deliberately: there is no new mechanism to reproduce, only the platform difference.
 *
 * Documented gaps:
 *  - Which registers actually differ on Braswell, which INF/ACPI ids select this file.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_SUCCESS
#define STATUS_SUCCESS ((NTSTATUS)0x00000000L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define IG_POOL_TAG 0x70627862u   /* 'bxp' */

#define IG_MAX_PINS 32

/*
 * The Braswell variant of the Serial IO GPIO controller. The pin model is the same as the generic
 * driver's; what differs is the platform constants below, which is the entire content of this variant.
 */
typedef struct _IG_PLATFORM {
    PCWSTR  Codename;
    ULONG   MaxPins;                /* Braswell exposes fewer pads than Skylake */
    ULONG   InterruptBase;
    ULONG   PowerRegOffset;
} IG_PLATFORM;

static const IG_PLATFORM g_Braswell = {
    L"BXT",
    28,                             /* GAP: the exact pad count for this SKU */
    0x40,
    0x200
};

typedef struct _IG_PIN {
    ULONG   PinNumber;
    BOOLEAN Direction;              /* TRUE = output */
    BOOLEAN Level;
    BOOLEAN PullUp;
    BOOLEAN InterruptEnabled;
} IG_PIN, *PIG_PIN;

typedef struct _IG_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    IG_PIN          Pins[IG_MAX_PINS];
    ULONG           PinCount;
    const IG_PLATFORM *Platform;
    ULONG           MuxRefusals;
    ULONG           ConversionsDone;
    BOOLEAN         Initialized;
    EX_RUNDOWN_REF  Rundown;
} IG_STATE, *PIG_STATE;

static IG_STATE g_Ig;

static NTSTATUS
IgInitialize(_Inout_ PIG_STATE State, _In_ const IG_PLATFORM *Platform)
{
    State->Platform = Platform;
    State->Initialized = TRUE;
    return STATUS_SUCCESS;
}

/*
 * Only pads whose function is GPIO may be driven by GPIO clients. On a platform with fewer pads than the
 * generic driver expects, reading beyond MaxPins must be refused rather than wrapping into another
 * function's registers.
 */
static NTSTATUS
IgWritePin(_Inout_ PIG_STATE State, _In_ ULONG PinNumber, _In_ BOOLEAN Level)
{
    if (!State->Initialized) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (PinNumber >= State->Platform->MaxPins) {
        State->MuxRefusals++;
        return STATUS_INSUFFICIENT_RESOURCES;   /* not a pad on this platform */
    }

    State->Pins[PinNumber].Level = Level;
    State->ConversionsDone++;
    return STATUS_SUCCESS;
}

static NTSTATUS
IgReadPin(_Inout_ PIG_STATE State, _In_ ULONG PinNumber, _Out_ PBOOLEAN Level)
{
    if (!State->Initialized || PinNumber >= State->Platform->MaxPins) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *Level = State->Pins[PinNumber].Level;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    BOOLEAN level = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ig, sizeof(g_Ig));
    KeInitializeSpinLock(&g_Ig.Lock);
    ExInitializeRundownProtection(&g_Ig.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ig.Self = deviceObject;

    (VOID)IgInitialize(&g_Ig, &g_Braswell);
    (VOID)IgWritePin(&g_Ig, 3, TRUE);
    (VOID)IgReadPin(&g_Ig, 3, &level);
    (VOID)IgWritePin(&g_Ig, 40, TRUE);       /* beyond this platform's pads: refused */

    /* The GpioClx client registration is a GAP, as in the generic variant. */
    DriverObject->MajorFunction[IRP_MJ_CREATE] = NULL;
    return STATUS_SUCCESS;
}