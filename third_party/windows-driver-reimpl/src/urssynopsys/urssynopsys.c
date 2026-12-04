/*
 * urssynopsys.c — Clean-room C reimplementation of Microsoft's urssynopsys.sys
 *                 ("USB Role-Switch Driver for Synopsys Core")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Role-Switch Driver for Synopsys Core", INF
 *    class USB, and a string table carrying only version and ETW data - so the
 *    imports carry the design.
 * 2. Mechanism:
 *      MmUnmapIoSpace + IoDisconnectInterruptEx
 *          - the driver maps a register block and registers an ISR, which is
 *            exactly what a role-switch controller does: the hardware signals
 *            the role change, the driver reacts.
 *      KeDelayExecutionThread
 *          - after programming the role the PHY needs to settle. Neither a spin
 *            loop nor a sleep is right at PASSIVE, so a short timed delay is
 *            used - this is the signature of hardware sequencing.
 *      KeInitializeSpinLock
 *          - the role state is shared between the ISR and the switch path.
 * Evidence: ../../analysis/urssynopsys_analysis.md
 *
 * Documented gaps (marked inline):
 *  - Register offsets and the role-control bits.
 *  - The event bits the ISR handles.
 *  - The settle delay value.
 *  - How it connects to the URS framework.
 *  - Where the role indication comes from (ACPI _DSM / GPIO).
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI PVOID NTAPI MmMapIoSpaceEx(_In_ PHYSICAL_ADDRESS PhysicalAddress,
                                       _In_ SIZE_T NumberOfBytes,
                                       _In_ ULONG Protect);

#define UR_POOL_TAG 0x53737255u   /* 'UrsS' */
#define UR_REGISTER_LENGTH 0x1000
#define UR_SETTLE_DELAY_MS 5      /* GAP: provisional settle time */

/* Register offsets: GAP, named so they can be filled from disassembly. */
#define UR_ROLE_CONTROL   0x00
#define UR_ROLE_STATUS    0x04
#define UR_INT_STATUS     0x08
#define UR_INT_ENABLE     0x0C

#define UR_ROLE_HOST      0x1
#define UR_ROLE_DEVICE    0x2

typedef struct _UR_STATE {
    PDEVICE_OBJECT  Self;
    PVOID           Registers;          /* MmMapIoSpaceEx result */
    PKINTERRUPT     Interrupt;
    KSPIN_LOCK      StateLock;
    ULONG           CurrentRole;
    BOOLEAN         InterruptConnected;
} UR_STATE, *PUR_STATE;

static UR_STATE g_Urs;

/* ------------------------------------------------------------------ */
/* Register access                                                    */
/* ------------------------------------------------------------------ */

static ULONG
UrRead(_In_ PUR_STATE State, _In_ ULONG Offset)
{
    if (State->Registers == NULL) {
        return 0;
    }
    return *(volatile ULONG *)((PUCHAR)State->Registers + Offset);
}

static VOID
UrWrite(_Inout_ PUR_STATE State, _In_ ULONG Offset, _In_ ULONG Value)
{
    if (State->Registers == NULL) {
        return;
    }
    *(volatile ULONG *)((PUCHAR)State->Registers + Offset) = Value;
}

/* ------------------------------------------------------------------ */
/* Settle delay (hardware sequencing)                                 */
/* ------------------------------------------------------------------ */

static VOID
UrSettleDelay(VOID)
{
    LARGE_INTEGER interval;

    /* Relative, in 100 ns units: the PHY needs a few milliseconds after the
     * role bits change before the status register is trustworthy. */
    interval.QuadPart = -((LONGLONG)UR_SETTLE_DELAY_MS * 10000);
    (VOID)KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

/* ------------------------------------------------------------------ */
/* Role switch                                                        */
/* ------------------------------------------------------------------ */

static NTSTATUS
UrSwitchRole(_Inout_ PUR_STATE State, _In_ ULONG NewRole)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->StateLock, &irql);
    if (State->CurrentRole == NewRole) {
        KeReleaseSpinLock(&State->StateLock, irql);
        return STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&State->StateLock, irql);

    /* Program the role, then let the PHY settle before trusting the status. */
    UrWrite(State, UR_ROLE_CONTROL, NewRole);
    UrSettleDelay();

    if ((UrRead(State, UR_ROLE_STATUS) & 0x3) != NewRole) {
        return STATUS_UNSUCCESSFUL;   /* GAP: the real mismatch handling */
    }

    KeAcquireSpinLock(&State->StateLock, &irql);
    State->CurrentRole = NewRole;
    KeReleaseSpinLock(&State->StateLock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* ISR                                                               */
/* ------------------------------------------------------------------ */

static BOOLEAN
UrInterruptService(_In_ PKINTERRUPT Interrupt, _In_opt_ PVOID Context)
{
    PUR_STATE state = (PUR_STATE)Context;
    ULONG statusBits;

    UNREFERENCED_PARAMETER(Interrupt);

    statusBits = UrRead(state, UR_INT_STATUS);
    if (statusBits == 0) {
        return FALSE;               /* not ours */
    }
    UrWrite(state, UR_INT_STATUS, statusBits);   /* acknowledge */

    /* GAP: the event bits and the resulting role changes. */
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PHYSICAL_ADDRESS base;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Urs, sizeof(g_Urs));
    KeInitializeSpinLock(&g_Urs.StateLock);

    /* GAP: the register base comes from the translated resources. */
    base.QuadPart = 0;
    g_Urs.Registers = MmMapIoSpaceEx(base, UR_REGISTER_LENGTH, PAGE_READWRITE);

    if (g_Urs.Registers != NULL) {
        /* Enable the role-change interrupt (GAP: the event bit assignment). */
        UrWrite(&g_Urs, UR_INT_ENABLE, 0x1);
        (VOID)UrSwitchRole(&g_Urs, UR_ROLE_DEVICE);
        UrRead(&g_Urs, UR_ROLE_STATUS);
        MmUnmapIoSpace(g_Urs.Registers, UR_REGISTER_LENGTH);
        g_Urs.Registers = NULL;
    }

    (VOID)&UrInterruptService;
    (VOID)DriverObject;
    (VOID)status;
    return STATUS_SUCCESS;
}