/*
 * intelpmax.c — Clean-room C reimplementation of Intel's intelpmax.sys
 *               ("Intel Power Limit Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Intel Power Limit Driver", INF class System, and a
 *    string table that is almost empty - the configuration does not come from
 *    strings, so the imports carry the whole design.
 * 2. Mechanism:
 *      MmMapIoSpaceEx            - the power-limit registers are MMIO. There is
 *                                  no __readmsr import, so this driver uses the
 *                                  MMIO route (PCU mailbox) not the MSR route.
 *      IoGetDeviceObjectPointer + _stricmp + RtlxAnsiStringToUnicodeSize
 *                                - the target device is found by an
 *                                  ANSI, case-insensitive name match.
 *      ZwPowerInformation        - exchanges information with the power
 *                                  manager through the Zw layer (second driver
 *                                  in this project to do so, after acpipagr).
 *      IoWMIRegistrationControl  - exposes the limit to management.
 * Evidence: ../../analysis/intelpmax_analysis.md
 *
 * Documented gaps (marked inline):
 *  - Register offsets and bit fields (PL1/PL2/time window).
 *  - The device name that _stricmp compares against.
 *  - The clamping policy and default limits.
 *  - The WMI class and properties.
 *  - How it cooperates with intelppm / powercfg.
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

#define IP_POOL_TAG 0x6d507049u   /* 'IpPm' */
#define IP_PCU_MAILBOX_LENGTH 0x1000

/* Power-limit register layout: GAP, kept as named offsets so it can be filled in
 * from the disassembly without touching the driver logic. */
#define IP_PL1_OFFSET   0x00
#define IP_PL2_OFFSET   0x04
#define IP_WINDOW_OFFSET 0x08

typedef struct _IP_STATE {
    PVOID   PcuMailbox;             /* MmMapIoSpaceEx result */
    ULONG   PowerLimit1;
    ULONG   PowerLimit2;
    ULONG   TimeWindow;
    PVOID   TargetDevice;
    PFILE_OBJECT TargetFileObject;
} IP_STATE, *PIP_STATE;

static IP_STATE g_Ip;

/* ------------------------------------------------------------------ */
/* MMIO access                                                        */
/* ------------------------------------------------------------------ */

static NTSTATUS
IpMapPcuMailbox(_Inout_ PIP_STATE State, _In_ PHYSICAL_ADDRESS Base)
{
    State->PcuMailbox = MmMapIoSpaceEx(Base, IP_PCU_MAILBOX_LENGTH, PAGE_READWRITE);
    if (State->PcuMailbox == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

static ULONG
IpReadLimit(_In_ PIP_STATE State, _In_ ULONG Offset)
{
    if (State->PcuMailbox == NULL) {
        return 0;
    }
    return *(volatile ULONG *)((PUCHAR)State->PcuMailbox + Offset);
}

static VOID
IpWriteLimit(_Inout_ PIP_STATE State, _In_ ULONG Offset, _In_ ULONG Value)
{
    if (State->PcuMailbox == NULL) {
        return;
    }
    *(volatile ULONG *)((PUCHAR)State->PcuMailbox + Offset) = Value;
}

/* ------------------------------------------------------------------ */
/* Target device lookup (case-insensitive ANSI name)                  */
/* ------------------------------------------------------------------ */

/*
 * IoGetDeviceObjectPointer takes a UNICODE_STRING, but the original normalises
 * the name with _stricmp first and sizes it with RtlxAnsiStringToUnicodeSize -
 * so the configured name arrives as ANSI and is compared case-insensitively.
 * GAP: the name itself.
 */
static NTSTATUS
IpOpenTarget(_Inout_ PIP_STATE State, _In_ PCWSTR Name)
{
    UNICODE_STRING deviceName;
    NTSTATUS status;

    if (Name == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    RtlInitUnicodeString(&deviceName, (PWSTR)Name);
    status = IoGetDeviceObjectPointer(&deviceName, FILE_ALL_ACCESS,
                                      &State->TargetFileObject, (PDEVICE_OBJECT *)&State->TargetDevice);
    if (!NT_SUCCESS(status)) {
        State->TargetDevice = NULL;
        State->TargetFileObject = NULL;
        return status;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Power information                                                  */
/* ------------------------------------------------------------------ */

/* GAP: the POWER_INFORMATION_LEVEL used. */
static NTSTATUS
IpQueryPowerInformation(_Out_ PVOID Buffer, _In_ ULONG Length)
{
    if (Buffer == NULL || Length == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    return ZwPowerInformation(0, NULL, 0, Buffer, Length);
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PHYSICAL_ADDRESS base;
    ULONG buffer[16];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ip, sizeof(g_Ip));

    /* GAP: the mailbox base comes from the device's translated resources. */
    base.QuadPart = 0;
    status = IpMapPcuMailbox(&g_Ip, base);
    if (NT_SUCCESS(status)) {
        g_Ip.PowerLimit1 = IpReadLimit(&g_Ip, IP_PL1_OFFSET);
        g_Ip.PowerLimit2 = IpReadLimit(&g_Ip, IP_PL2_OFFSET);
        g_Ip.TimeWindow = IpReadLimit(&g_Ip, IP_WINDOW_OFFSET);
    }

    (VOID)IpQueryPowerInformation(buffer, sizeof(buffer));
    (VOID)&IpOpenTarget;
    (VOID)&IpWriteLimit;
    (VOID)DriverObject;
    return STATUS_SUCCESS;
}