/*
 * msseccore.c — Clean-room C reimplementation of Microsoft's msseccore.sys
 *                ("Microsoft Security Core Boot Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Security Core Boot Driver"; ONE imported DLL
 *    (ntoskrnl). The string table holds only three substantive entries:
 *      \Callback\542875F90F9B47F497B64BA219CACF69
 *      MmProtectDriverSection
 *      ExAllocatePool2
 *    A string table that small means a driver that does one very small thing.
 * 2. The three strings tell the story between them:
 *      \Callback\{guid} is a kernel CALLBACK OBJECT - \Callback\ is the
 *          ExCreateCallback namespace (rspndr in this project uses the same
 *          mechanism). Something else registers with this callback, and this driver
 *          invokes the registrations at the right moment.
 *      MmProtectDriverSection is the important one: it makes a SECTION of a driver
 *          read-only or otherwise protected. Its purpose is to prevent running code
 *          from being modified - typically it locks this driver's own code section so
 *          that even a kernel write primitive cannot alter the protection layer.
 *      ExAllocatePool2 is there because the callback registrations need memory.
 * 3. "Security core" refers to Windows Secure Core, the set of protections built on
 *    Virtualisation Based Security: hypervisor-enforced code integrity, Credential
 *    Guard, System Guard. msseccore loads at Boot - before the other components - and
 *    does two things: establish the callback channel, then protect its own code so the
 *    channel cannot be subverted.
 * 4. A detail worth recording: its FileVersion is 10.8837.26100.9278, where every other
 *    driver in this project reads 10.0.26100.x. The 8837 build line is not an ordinary
 *    Windows build number, which suggests the component is versioned and shipped
 *    independently of the OS build.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Who uses the callback object and when.
 *  - Which section MmProtectDriverSection covers and with what attributes.
 *  - The relationship to VBS and HVCI.
 *  - The signing requirement along the Secure Boot chain.
 *  - The version numbering scheme.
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

#define MS_POOL_TAG 0x6373736du   /* 'mssc' */
#define MS_MAX_REGISTRATIONS 8

/* Observed string: a callback object named by a guid. */
static const WCHAR g_CallbackName[] =
    L"\\Callback\\542875F90F9B47F497B64BA219CACF69";

/* What a registration provides: a function to run when the security core reaches the
 * point of interest. */
typedef struct _MS_REGISTRATION {
    PVOID       CallbackFunction;
    PVOID       Context;
    ULONG       RegistrationId;
    BOOLEAN     Active;
} MS_REGISTRATION, *PMS_REGISTRATION;

typedef struct _MS_STATE {
    PDEVICE_OBJECT      Self;
    KSPIN_LOCK          Lock;
    PVOID               CallbackObject;     /* ExCreateCallback result */
    MS_REGISTRATION     Registrations[MS_MAX_REGISTRATIONS];
    ULONG               RegistrationCount;
    ULONG               NotificationsSent;
    BOOLEAN             SectionProtected;
    EX_RUNDOWN_REF      Rundown;
} MS_STATE, *PMS_STATE;

static MS_STATE g_Ms;

/* ------------------------------------------------------------------ */
/* Callback object                                                   */
/* ------------------------------------------------------------------ */

/*
 * The callback is the only channel this driver offers. ExCreateCallback with
 * Create=TRUE creates the object and tells the caller whether it was the first - which
 * is how a boot driver knows it owns the channel this time.
 * GAP: the call itself (the prototype needs a PCALLBACK_OBJECT, as rspndr found) and
 * who the expected registrants are.
 */
static NTSTATUS
MsCreateCallback(_Inout_ PMS_STATE State)
{
    State->CallbackObject = NULL;       /* GAP: ExCreateCallback(&State->CallbackObject, */

    (VOID)g_CallbackName;               /*   &name, TRUE, FALSE) */
    return STATUS_SUCCESS;
}

static NTSTATUS
MsRegister(_Inout_ PMS_STATE State, _In_ PVOID Function, _In_ PVOID Context,
           _Out_ PULONG RegistrationId)
{
    KIRQL irql;
    PMS_REGISTRATION registration;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RegistrationCount >= MS_MAX_REGISTRATIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    registration = &State->Registrations[State->RegistrationCount++];
    RtlZeroMemory(registration, sizeof(*registration));
    registration->RegistrationId = State->RegistrationCount;
    registration->CallbackFunction = Function;
    registration->Context = Context;
    registration->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *RegistrationId = registration->RegistrationId;
    return STATUS_SUCCESS;
}

static VOID
MsNotifyAll(_Inout_ PMS_STATE State, _In_ PVOID Argument1, _In_ PVOID Argument2)
{
    ULONG i;

    for (i = 0; i < State->RegistrationCount; i++) {
        if (!State->Registrations[i].Active) {
            continue;
        }
        /* GAP: the indirect call through CallbackFunction(Context, Argument1, Argument2). */
        State->NotificationsSent++;
        (VOID)Argument1;
        (VOID)Argument2;
    }
}

/* ------------------------------------------------------------------ */
/* Section protection                                                */
/* ------------------------------------------------------------------ */

/*
 * This is the driver's real purpose: make its own code unmodifiable. Everything else
 * exists to make that guarantee hold - if the code could be patched, the callback
 * channel it hands out could be subverted too.
 * GAP: which section and with what attributes.
 */
static NTSTATUS
MsProtectSection(_Inout_ PMS_STATE State)
{
    State->SectionProtected = TRUE;
    /* GAP: MmProtectDriverSection(DriverSection, ...) on this image's text. */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG registrationId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ms, sizeof(g_Ms));
    KeInitializeSpinLock(&g_Ms.Lock);
    ExInitializeRundownProtection(&g_Ms.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ms.Self = deviceObject;

    /* Establish the channel, protect the code that serves it, then notify. Order
     * matters: protecting after handing out the channel would leave a window. */
    (VOID)MsCreateCallback(&g_Ms);
    (VOID)MsProtectSection(&g_Ms);
    (VOID)MsRegister(&g_Ms, NULL, NULL, &registrationId);
    MsNotifyAll(&g_Ms, NULL, NULL);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MsPassThrough;
    return STATUS_SUCCESS;
}