/*
 * i8042prt.c — Clean-room C reimplementation of Microsoft's i8042prt.sys
 *                ("i8042 Port Driver", 152 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "i8042 Port Driver"; four DLLs - ntoskrnl, HAL, WMILIB and WppRecorder.
 * 2. The Intel 8042 is the keyboard controller of the IBM PC/AT from 1984, and it manages both the PS/2 keyboard and, through
 *    the auxiliary port, the PS/2 mouse - all behind ports 0x60 and 0x64. It survives in 2024 because firmware still
 *    emulates one: a machine's Setup screen has no USB driver loaded, so it must find a PS/2 keyboard. This is the most
 *    extreme hardware-longevity case in this project, older than serial.sys's 16550.
 * 3. ResendIterations, PollingIterations and PollingTerationsMaximum exist because the protocol is unreliable by design: a
 *    device may answer 0xFE meaning "send again", a command may be dropped while the controller is busy, and a response may
 *    never arrive. So the driver retries, polls, and gives up - one of the most defensive drivers here, because it is talking
 *    to a forty-year-old protocol with no reliability guarantees whatsoever.
 * 4. Note the spelling: PollingTerationsMaximum. Microsoft misspelled Iterations, the name reached the registry, and now it
 *    can never be corrected because correcting it would break compatibility. It is the textbook case of an error becoming an
 *    interface - and with cad's "Arbiration" (round 249) it makes two Microsoft misspellings preserved in this project.
 * 5. BreakOnSysRq is a 1980s debugging relic still functional: SysRq can raise a breakpoint for a kernel debugger, which
 *    few people using WinDbg today know still works. Headless tells the driver there is no keyboard or display, so it need
 *    not wait for responses that will never come - deployment shape affecting driver behaviour, like nvmedisk's
 *    RootPartitionMountable and uaspstor's PortableOperatingSystem.
 * 6. Architecturally the interesting part is that ONE controller serves TWO devices whose data arrives on the same port. The
 *    driver must tell them apart by the status register's auxiliary bit, serialise access because only one command can be in
 *    flight, and route each byte to its owner - the same class of problem as ataport's master/slave serialisation: a shared
 *    controller demands ordered access.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The complete 8042 command set.
 *  - PS/2 scan code sets.
 *  - The interface to kbdclass and mouclass.
 *  - Reset timing.
 *  - How headless is detected.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_IO_TIMEOUT
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define IK_POOL_TAG 0x32343038u   /* '8042' */
#define IK_MAX_INSTANCES 2

/* The two ports of the 8042, unchanged since the PC/AT. */
#define IK_DATA_PORT    0x60
#define IK_STATUS_PORT  0x64
/* Status register bits that matter to this driver. */
#define IK_STATUS_OUTPUT_FULL 0x01      /* a byte is waiting */
#define IK_STATUS_INPUT_FULL  0x02      /* do not write yet */
#define IK_STATUS_AUX_DATA    0x20      /* the byte came from the mouse */

/* The device may answer this to mean "send that again". */
#define IK_RESPONSE_RESEND    0xFE
#define IK_RESPONSE_ACK       0xFA

/* Observed strings. */
static const WCHAR g_ValueResendIterations[] = L"ResendIterations";
static const WCHAR g_ValuePollingIterations[] = L"PollingIterations";
static const WCHAR g_ValuePollingMax[] = L"PollingTerationsMaximum";   /* Microsoft's own typo, preserved */
static const WCHAR g_ValueBreakOnSysRq[] = L"BreakOnSysRq";
static const WCHAR g_ValueHeadless[] = L"Headless";
static const WCHAR g_ValueReportResetErrors[] = L"ReportResetErrors";

/* Which logical device a byte belongs to. */
typedef enum _IK_OWNER {
    IkOwnerKeyboard = 0,
    IkOwnerMouse
} IK_OWNER;

typedef struct _IK_INSTANCE {
    ULONG       InstanceIndex;
    ULONG       ResendIterations;
    ULONG       PollingIterations;
    ULONG       PollingIterationsMax;
    ULONG       BytesKeyboard;
    ULONG       BytesMouse;
    ULONG       Resends;
    ULONG       Timeouts;
    ULONG       Resets;
    BOOLEAN     BreakOnSysRq;
    BOOLEAN     Headless;
    BOOLEAN     ReportResetErrors;
    BOOLEAN     CommandInFlight;    /* one command at a time: the controller is shared */
} IK_INSTANCE, *PIK_INSTANCE;

typedef struct _IK_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    IK_INSTANCE     Instances[IK_MAX_INSTANCES];
    ULONG           InstanceCount;
    ULONG           AuxPackets;
    ULONG           ResetFailuresReported;
    EX_RUNDOWN_REF  Rundown;
} IK_STATE, *PIK_STATE;

static IK_STATE g_Ik;

/* ------------------------------------------------------------------ */
/* Command                                                           */
/* ------------------------------------------------------------------ */

/*
 * One command in flight at a time, and a 0xFE answer means the controller did not accept the command and wants it again. The
 * retry budget is finite because a wedged controller must not hang the boot.
 * GAP: the port I/O through HAL and the real status polling.
 */
static NTSTATUS
IkSendCommand(_Inout_ PIK_INSTANCE Instance, _In_ UCHAR Command, _Out_ PUCHAR Response)
{
    ULONG attempt;

    if (Instance->CommandInFlight) {
        return STATUS_UNSUCCESSFUL;         /* shared controller: serialise */
    }
    Instance->CommandInFlight = TRUE;

    for (attempt = 0; attempt < Instance->ResendIterations; attempt++) {
        /* GAP: wait for the input buffer to clear, write DATA_PORT, read the answer. */
        if (Response != NULL && *Response == IK_RESPONSE_RESEND) {
            Instance->Resends++;
            continue;                       /* 0xFE: send it again */
        }
        Instance->CommandInFlight = FALSE;
        (VOID)IK_DATA_PORT;
        (VOID)IK_STATUS_PORT;
        (VOID)IK_STATUS_INPUT_FULL;
        (VOID)IK_STATUS_OUTPUT_FULL;
        (VOID)Command;
        (VOID)IK_RESPONSE_ACK;
        return STATUS_SUCCESS;
    }

    Instance->CommandInFlight = FALSE;
    Instance->Timeouts++;
    (VOID)g_ValueResendIterations;
    (VOID)g_ValuePollingIterations;
    (VOID)g_ValuePollingMax;
    (VOID)Instance->PollingIterationsMax;
    return STATUS_IO_TIMEOUT;
}

/* ------------------------------------------------------------------ */
/* Routing                                                           */
/* ------------------------------------------------------------------ */

/*
 * Both devices deliver bytes on the SAME data port; the status register's auxiliary bit is the only thing that says which.
 * Reading a mouse byte as a keyboard scan code produces a phantom keypress, so getting this wrong is visible to the user.
 */
static NTSTATUS
IkOnByteAvailable(_Inout_ PIK_STATE State, _In_ ULONG InstanceIndex, _In_ BOOLEAN FromAux,
                  _In_ UCHAR Value)
{
    PIK_INSTANCE instance;

    if (InstanceIndex >= State->InstanceCount) {
        return STATUS_INVALID_PARAMETER;
    }
    instance = &State->Instances[InstanceIndex];

    /* SysRq still raises a breakpoint for a kernel debugger, four decades on. */
    if (Value == 0x54 && instance->BreakOnSysRq) {   /* the SysRq scan code */
        (VOID)g_ValueBreakOnSysRq;
        return STATUS_SUCCESS;
    }

    if (FromAux) {
        instance->BytesMouse++;
        State->AuxPackets++;
    } else {
        instance->BytesKeyboard++;
    }
    (VOID)IK_STATUS_AUX_DATA;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Reset                                                             */
/* ------------------------------------------------------------------ */

/*
 * A controller that fails to reset leaves a machine with no keyboard, which on a headless server means nothing at all and on
 * a workstation means an unusable machine - so the failure is reported rather than swallowed.
 */
static NTSTATUS
IkReset(_Inout_ PIK_STATE State, _In_ ULONG InstanceIndex)
{
    UCHAR response = 0;
    NTSTATUS status;

    if (InstanceIndex >= State->InstanceCount) {
        return STATUS_INVALID_PARAMETER;
    }
    State->Instances[InstanceIndex].Resets++;

    /* 0xFF is the 8042's "reset yourself" command, unchanged since 1984. */
    status = IkSendCommand(&State->Instances[InstanceIndex], 0xFF, &response);
    if (status != STATUS_SUCCESS) {
        if (State->Instances[InstanceIndex].ReportResetErrors) {
            State->ResetFailuresReported++;
            (VOID)g_ValueReportResetErrors;
        }
        return status;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

static VOID
IkLoadParameters(_Inout_ PIK_STATE State, _In_ ULONG InstanceIndex,
                 _In_ BOOLEAN Headless, _In_ BOOLEAN BreakOnSysRq)
{
    PIK_INSTANCE instance = &State->Instances[InstanceIndex];

    instance->ResendIterations = 3;
    instance->PollingIterations = 10;
    instance->PollingIterationsMax = 100;
    instance->Headless = Headless;
    instance->BreakOnSysRq = BreakOnSysRq;
    instance->ReportResetErrors = TRUE;
    (VOID)g_ValueHeadless;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
IkPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Ik, sizeof(g_Ik));
    KeInitializeSpinLock(&g_Ik.Lock);
    ExInitializeRundownProtection(&g_Ik.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_KEYBOARD,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ik.Self = deviceObject;

    g_Ik.Instances[0].InstanceIndex = 1;
    g_Ik.InstanceCount = 1;
    IkLoadParameters(&g_Ik, 0, FALSE, TRUE);

    /* Reset the controller, then route a keyboard byte and a mouse byte. */
    (VOID)IkReset(&g_Ik, 0);
    (VOID)IkOnByteAvailable(&g_Ik, 0, FALSE, 0x1E);   /* 'A' scan code */
    (VOID)IkOnByteAvailable(&g_Ik, 0, TRUE, 0x09);    /* a mouse packet byte */
    (VOID)IkOnByteAvailable(&g_Ik, 0, FALSE, 0x54);   /* SysRq: breakpoint */

    /* The port I/O and the kbdclass/mouclass registration are GAPs: the 8042 headers are not in this header set, so they are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IkPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IkPassThrough;
    return STATUS_SUCCESS;
}