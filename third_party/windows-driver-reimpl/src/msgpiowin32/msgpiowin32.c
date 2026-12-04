/*
 * msgpiowin32.c — Clean-room C reimplementation of Microsoft's msgpiowin32.sys
 *                  ("GPIO Button Driver", 93 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "GPIO Button Driver"; four DLLs - ntoskrnl, WppRecorder, CEA and WDFLDR.
 * 2. ROOT\PNP0C40 is the string that identifies it: PNP0C40 is the ACPI-defined hardware id for a FIXED
 *    BUTTON device, and the ROOT prefix says it hangs off the root enumerator rather than PCI or USB.
 *    That makes it the traditional counterpart of hidinterrupt (round 231): fixed ACPI buttons here,
 *    GPIO pin interrupts there, both present in one system because old machines use the former and
 *    tablets the latter.
 * 3. The SDDL is wider than most here:
 *        D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GR;;;WD)(A;;GRGW;;;UD)
 *    Everyone gets READ ONLY - any program may ask which button is pressed - while user-mode drivers get
 *    read AND write, because they need to change button behaviour. Compare qWave, where UD was granted
 *    read only. The width of the grant tracks what the consumer legitimately needs to do.
 * 4. ButtonDeviceExclusiveAccess names a concept rare in the input stack: EXCLUSIVE access, letting one
 *    component take the button device and lock others out. Input is normally broadcast to whoever asks,
 *    so exclusivity exists for the security-sensitive cases such as handling a power button while the
 *    machine is locked.
 * 5. CEA appears for the FOURTH time, after pdc (round 163), cnghwassist (round 196) and buttonconverter
 *    (round 224) - power, cryptography, HID input and now buttons. Four domains settle its nature: a
 *    generic kernel event aggregation facility, not a component of any one subsystem.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Which buttons PNP0C40 covers.
 *  - How exclusive access is implemented.
 *  - Lid switch handling.
 *  - The interaction with CEA.
 *  - The interface method set.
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
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define GW_POOL_TAG 0x7770676du   /* 'mgpw' */
#define GW_MAX_BUTTONS 8

/* Observed strings. */
static const WCHAR g_HardwareId[] = L"ROOT\\PNP0C40";
static const WCHAR g_ValueExclusiveAccess[] = L"ButtonDeviceExclusiveAccess";
static const WCHAR g_InterfaceGuidText[] = L"{30ebfbf8-df5f-4d4d-9fc5-a26c7fd1df4a}\\GPIO Buttons";
static const WCHAR g_Sddl[] =
    L"D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GR;;;WD)(A;;GRGW;;;UD)";
static const WCHAR g_WindowsKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Windows";

/* The fixed buttons ACPI defines for a PNP0C40 device. */
typedef enum _GW_BUTTON {
    GwPowerButton = 0,
    GwSleepButton,
    GwLidSwitch,
    GwTabletModeSwitch
} GW_BUTTON;

/* Who may do what: Everyone reads, user-mode drivers may also write, one may take exclusive access. */
typedef enum _GW_PRINCIPAL {
    GwSystem = 0,
    GwAdministrators,
    GwEveryone,                     /* read only */
    GwUserModeDriver                /* read and write */
} GW_PRINCIPAL;

typedef struct _GW_BUTTON_STATE {
    GW_BUTTON   Button;
    BOOLEAN     Pressed;
    ULONG       PressCount;
    ULONG       LastChangeTick;
} GW_BUTTON_STATE, *PGW_BUTTON_STATE;

typedef struct _GW_STATE {
    PDEVICE_OBJECT      Self;
    KSPIN_LOCK          Lock;
    GW_BUTTON_STATE     Buttons[GW_MAX_BUTTONS];
    ULONG               ButtonCount;
    ULONG64             CurrentTick;
    ULONG               ExclusiveOwnerPid;   /* 0 = not exclusive */
    ULONG               DeniedChanges;
    ULONG               SuppressedReads;
    BOOLEAN             Attached;
    EX_RUNDOWN_REF      Rundown;
} GW_STATE, *PGW_STATE;

static GW_STATE g_Gw;

/* ------------------------------------------------------------------ */
/* Buttons                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS
GwAddButton(_Inout_ PGW_STATE State, _In_ GW_BUTTON Button)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ButtonCount >= GW_MAX_BUTTONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Buttons[State->ButtonCount].Button = Button;
    State->ButtonCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_HardwareId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Access                                                            */
/* ------------------------------------------------------------------ */

/*
 * Reading is open to everyone; changing a button's state requires write access; and if somebody holds
 * exclusive access, even reads are withheld from the others. Exclusivity is the interesting case: input is
 * normally broadcast, so taking the device away from everyone else is reserved for the situation that
 * needs it, such as handling the power button while the session is locked.
 */
static BOOLEAN
GwMayRead(_Inout_ PGW_STATE State, _In_ ULONG CallerPid)
{
    if (State->ExclusiveOwnerPid != 0 && State->ExclusiveOwnerPid != CallerPid) {
        State->SuppressedReads++;
        return FALSE;
    }
    return (TRUE);
}

static BOOLEAN
GwMayChange(_Inout_ PGW_STATE State, _In_ GW_PRINCIPAL Principal)
{
    if (Principal == GwSystem || Principal == GwAdministrators ||
        Principal == GwUserModeDriver) {
        return TRUE;                /* GA, GRGWGX and GRGW respectively */
    }
    State->DeniedChanges++;
    return FALSE;                   /* Everyone had only GR */
}

/* ------------------------------------------------------------------ */
/* Exclusive access                                                  */
/* ------------------------------------------------------------------ */

/*
 * One owner at a time, and a request while taken is refused rather than queued: the whole point is that
 * the other caller cannot wait for a button it may never receive.
 * GAP: how ownership is released on process exit.
 */
static NTSTATUS
GwAcquireExclusive(_Inout_ PGW_STATE State, _In_ ULONG CallerPid, _In_ GW_PRINCIPAL Principal)
{
    if (!GwMayChange(State, Principal)) {
        return STATUS_ACCESS_DENIED;
    }
    if (State->ExclusiveOwnerPid != 0) {
        return STATUS_UNSUCCESSFUL;     /* already taken */
    }

    State->ExclusiveOwnerPid = CallerPid;
    (VOID)g_ValueExclusiveAccess;
    return STATUS_SUCCESS;
}

static VOID
GwReleaseExclusive(_Inout_ PGW_STATE State, _In_ ULONG CallerPid)
{
    if (State->ExclusiveOwnerPid == CallerPid) {
        State->ExclusiveOwnerPid = 0;
    }
}

/* ------------------------------------------------------------------ */
/* Events                                                            */
/* ------------------------------------------------------------------ */

/*
 * A button edge is reported to whoever may read it. Note that the lid switch is a button here: closing a
 * lid is an input event like any other, and the power policy acts on it.
 */
static NTSTATUS
GwOnEdge(_Inout_ PGW_STATE State, _In_ GW_BUTTON Button, _In_ BOOLEAN Pressed,
         _In_ ULONG CallerPid)
{
    ULONG i;

    if (!GwMayRead(State, CallerPid)) {
        return STATUS_ACCESS_DENIED;
    }

    for (i = 0; i < State->ButtonCount; i++) {
        PGW_BUTTON_STATE entry = &State->Buttons[i];

        if (entry->Button != Button) {
            continue;
        }
        entry->Pressed = Pressed;
        if (Pressed) {
            entry->PressCount++;
        }
        entry->LastChangeTick = State->CurrentTick;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
GwPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Gw, sizeof(g_Gw));
    KeInitializeSpinLock(&g_Gw.Lock);
    ExInitializeRundownProtection(&g_Gw.Rundown);
    g_Gw.CurrentTick = 1000;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_KEYBOARD,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Gw.Self = deviceObject;
    g_Gw.Attached = TRUE;

    /* A laptop's fixed buttons: power, sleep and lid. */
    (VOID)GwAddButton(&g_Gw, GwPowerButton);
    (VOID)GwAddButton(&g_Gw, GwSleepButton);
    (VOID)GwAddButton(&g_Gw, GwLidSwitch);

    (VOID)GwOnEdge(&g_Gw, GwPowerButton, TRUE, 100);
    (VOID)GwAcquireExclusive(&g_Gw, 100, GwUserModeDriver);
    (VOID)GwOnEdge(&g_Gw, GwPowerButton, FALSE, 200);       /* suppressed: not the owner */
    GwReleaseExclusive(&g_Gw, 100);

    (VOID)g_InterfaceGuidText;
    (VOID)g_Sddl;
    (VOID)g_WindowsKey;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = GwPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = GwPassThrough;
    return STATUS_SUCCESS;
}