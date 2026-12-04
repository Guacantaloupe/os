/*
 * acpi.c — Clean-room C reimplementation of Microsoft's acpi.sys
 *            ("ACPI Driver for NT" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "ACPI Driver for NT"; no INF class (loaded by the
 *    ACPIE* service). 300 imports across five DLLs: ntoskrnl (276), HAL (12),
 *    WMILIB (2), WppRecorder (4), ext-ms-win-ntos-ksr (6). .text VirtualSize is
 *    460199 bytes, the largest single code section in this project.
 * 2. Mechanism, eight families:
 *      resource arbitration - RtlAddRange / RtlFindRange / RtlIsRangeAvailable /
 *          RtlInvertRangeList / RtlCopyRangeList / RtlIoEncodeMemIoResource plus
 *          the \Control\Arbiters key. ACPI is the box's resource dealer.
 *      dependency resolution - IoReserveDependency / IoResolveDependency /
 *          IoSetDependency / IoTestDependency: devices declare what must exist
 *          before they can start.
 *      dynamic processors - KeStartDynamicProcessor plus the processor-change
 *          callback and the group-affinity calls.
 *      thermal - PoCreateThermalRequest / PoSetThermalPassiveCooling /
 *          PoSetThermalActiveCooling.
 *      WMI - IoWMIOpenBlock / IoWMIQueryAllData / IoWMIExecuteMethod, feeding
 *          the ACPIMOFResource class.
 *      debugger control - KdEnableDebugger / KdDisableDebugger / DbgCommandString
 *          / DbgPrompt: ACPI can drive the kernel debugger transport.
 *      crash diagnostics - the bugcheck reason callback and triage dump blocks,
 *          plus PoShutdownBugCheck for the shutdown reason.
 *      HAL cooperation - HalGetMessageRoutingInfo, HalSetBusDataByOffset,
 *          HalGetMemoryCachingRequirements, HalConvertDeviceIdtToIrql: direct
 *          chipset and interrupt-routing work.
 *    Strings: \Device\RESOURCE_HUB, \DosDevices\ACPI_ROOT_OBJECT,
 *    \Callback\AcpiSimulator, \Callback\PowerState, and TWO hardware id
 *    templates - the classic "ACPI\VEN_%S&DEV_%S&SUBSYS_%S&REV_%04X" and the
 *    ACPI 6.0 "ACPI\VEN_%S&CLS_%04I64X&SUBCLS_%04I64X&PI_%02I64X" class-id form.
 * 3. Skeleton-level: the AML interpreter is a whole subsystem and is recorded as
 *    a gap rather than guessed at.
 *
 * Documented gaps (marked inline):
 *  - The AML interpreter (method execution).
 *  - The arbitration algorithm (window splitting and priority).
 *  - _OSI string handling.
 *  - The thermal parameter mapping.
 *  - The ACPI 6.0 class-id bit fields.
 *  - The PAGE-section code outside .text.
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
/* ACPI-side entry points absent from this header set (iores[1].h / thermal). */
NTKERNELAPI NTSTATUS NTAPI IoReserveDependency(_In_opt_ PVOID DeviceObject,
                                                _In_opt_ PVOID ExistingDependency,
                                                _Out_ PVOID *Dependency);
NTKERNELAPI NTSTATUS NTAPI IoResolveDependency(_In_opt_ PVOID Dependency,
                                                _In_opt_ PVOID Context,
                                                _Out_ PVOID *Resolved);
NTKERNELAPI NTSTATUS NTAPI KeStartDynamicProcessor(_In_ ULONG Group,
                                                     _In_opt_ PVOID Affinity,
                                                     _In_opt_ PVOID IdealNode);
NTKERNELAPI NTSTATUS NTAPI PoCreateThermalRequest(_Out_ PVOID *ThermalRequest,
                                                   _In_ PVOID DeviceObject,
                                                   _In_opt_ PVOID PassiveCooling,
                                                   _In_opt_ PVOID ActiveCooling,
                                                   _In_ ULONG Flags);

NTKERNELAPI VOID NTAPI PoShutdownBugCheck(_In_ ULONG BugCheckCode,
                                           _In_ ULONG_PTR Param1,
                                           _In_ ULONG_PTR Param2,
                                           _In_ ULONG_PTR Param3,
                                           _In_ ULONG_PTR Param4);

#define AC_POOL_TAG 0x69706341u   /* 'Acpi' */
#define AC_MAX_NODES 128
#define AC_MAX_RANGES 32

/* Observed strings. */
static const WCHAR g_ResourceHubName[] = L"\\Device\\RESOURCE_HUB";
static const WCHAR g_RootObjectLink[] = L"\\DosDevices\\ACPI_ROOT_OBJECT";
static const WCHAR g_ArbitersKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Arbiters";
static const WCHAR g_SimulatorCallback[] = L"\\Callback\\AcpiSimulator";
static const WCHAR g_PowerCallback[] = L"\\Callback\\PowerState";

/* The two hardware-id templates, kept verbatim because they define the shape of
 * the ids the enumerator produces. */
static const WCHAR g_HardwareIdTemplate[] = L"ACPI\\VEN_%S&DEV_%S&SUBSYS_%S&REV_%04X";
static const WCHAR g_ClassIdTemplate[]  = L"ACPI\\VEN_%S&CLS_%04I64X&SUBCLS_%04I64X&PI_%02I64X";

typedef struct _AC_RANGE {
    ULONGLONG Start;
    ULONGLONG Length;
    BOOLEAN   Used;
} AC_RANGE, *PAC_RANGE;

typedef struct _AC_NODE {
    ULONG       NodeId;
    ULONG       ParentId;
    ULONG       OscFlags;
    BOOLEAN     HasHid;
    BOOLEAN     Started;
    UCHAR       Hid[8];         /* opaque: the AML name is a gap */
} AC_NODE, *PAC_NODE;

typedef struct _AC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AC_NODE         Nodes[AC_MAX_NODES];
    ULONG           NodeCount;
    AC_RANGE        Ranges[AC_MAX_RANGES];
    ULONG           RangeCount;
    PVOID           ResourceHub;
    PVOID           SimulatorCallback;
    PVOID           PowerCallback;
} AC_STATE, *PAC_STATE;

static AC_STATE g_Ac;

/* ------------------------------------------------------------------ */
/* Resource range arithmetic (the Rtl*Range imports)                 */
/* ------------------------------------------------------------------ */

/*
 * Arbitration is interval maths: add a claim, find a free window, test whether a
 * range is still available, and invert a list of used ranges into free ones.
 * GAP: the arbiter policy and how competing claims are ordered.
 */
static NTSTATUS
AcAddRange(_Inout_ PAC_STATE State, _In_ ULONGLONG Start, _In_ ULONGLONG Length)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RangeCount >= AC_MAX_RANGES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Ranges[State->RangeCount].Start = Start;
    State->Ranges[State->RangeCount].Length = Length;
    State->Ranges[State->RangeCount].Used = TRUE;
    State->RangeCount++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static BOOLEAN
AcIsRangeAvailable(_In_ PAC_STATE State, _In_ ULONGLONG Start, _In_ ULONGLONG Length)
{
    ULONG i;
    ULONGLONG end = Start + Length;

    for (i = 0; i < State->RangeCount; i++) {
        ULONGLONG rStart = State->Ranges[i].Start;
        ULONGLONG rEnd = rStart + State->Ranges[i].Length;

        if (State->Ranges[i].Used && Start < rEnd && rStart < end) {
            return FALSE;               /* overlap */
        }
    }
    return TRUE;
}

/*
 * Find the first free window of at least the requested length, starting at the
 * given base. This is the shape of RtlFindRange.
 */
static BOOLEAN
AcFindFreeWindow(_In_ PAC_STATE State, _In_ ULONGLONG Base,
                 _In_ ULONGLONG Length, _Out_ PULONGLONG Found)
{
    ULONGLONG candidate = Base;
    ULONG guard = 0;

    while (guard++ < AC_MAX_RANGES + 1) {
        if (AcIsRangeAvailable(State, candidate, Length)) {
            *Found = candidate;
            return TRUE;
        }
        /* Jump past the conflicting range. */
        {
            ULONG i;
            ULONGLONG next = candidate + Length;

            for (i = 0; i < State->RangeCount; i++) {
                ULONGLONG rStart = State->Ranges[i].Start;
                ULONGLONG rEnd = rStart + State->Ranges[i].Length;

                if (State->Ranges[i].Used && candidate < rEnd && rStart < candidate + Length) {
                    if (rEnd < next || next == candidate + Length) {
                        next = rEnd;
                    }
                }
            }
            if (next == candidate) {
                return FALSE;
            }
            candidate = next;
        }
    }
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Hardware id generation                                            */
/* ------------------------------------------------------------------ */

/*
 * Two templates: the classic VEN/DEV form and the ACPI 6.0 class-id form. The
 * enumerator picks between them by what the namespace node provides (_HID vs
 * _CID plus class/subclass/programming-interface).
 * GAP: the AML evaluation that produces the raw values.
 */
typedef struct _AC_DEVICE_ID {
    ULONG   Vendor;
    ULONG   Device;
    ULONG   Subsystem;
    ULONG   Revision;
    ULONGLONG Class;
    ULONGLONG SubClass;
    ULONG   ProgrammingInterface;
} AC_DEVICE_ID, *PAC_DEVICE_ID;

static ULONG
AcFormatId(_In_ PCWSTR Template, _In_ const AC_DEVICE_ID *Id,
           _Out_writes_(Capacity) PWSTR Buffer, _In_ ULONG Capacity)
{
    USHORT vendor[5];
    USHORT device[5];
    USHORT subsystem[5];
    USHORT format[128];
    UNICODE_STRING id;
    ULONG i;

    UNREFERENCED_PARAMETER(Template);
    UNREFERENCED_PARAMETER(Capacity);

    /* Convert the numeric fields to the wide digits the template expects.
     * GAP: the real conversion is swprintf_s with the template above. */
    for (i = 0; i < 4; i++) {
        vendor[i] = (USHORT)(L'0' + ((Id->Vendor >> ((3 - i) * 4)) & 0xF));
        device[i] = (USHORT)(L'0' + ((Id->Device >> ((3 - i) * 4)) & 0xF));
        subsystem[i] = (USHORT)(L'0' + ((Id->Subsystem >> ((3 - i) * 4)) & 0xF));
    }
    vendor[4] = 0;
    device[4] = 0;
    subsystem[4] = 0;
    (VOID)vendor[0];
    (VOID)device[0];
    (VOID)subsystem[0];

    (VOID)format;
    (VOID)id;
    (VOID)Buffer;
    return 0;
}

/* ------------------------------------------------------------------ */
/* PnP enumeration                                                   */
/* ------------------------------------------------------------------ */

/*
 * The namespace walk produces child PDOs, and the resource hub hands out the
 * resources they claim.
 * GAP: the AML namespace walk itself.
 */
static NTSTATUS
AcEnumerateChildren(_Inout_ PAC_STATE State)
{
    ULONG i;

    for (i = 0; i < State->NodeCount; i++) {
        if (!State->Nodes[i].Started && State->Nodes[i].HasHid) {
            State->Nodes[i].Started = TRUE;
        }
    }
    /* Children changed: PnP has to re-enumerate. */
    IoInvalidateDeviceRelations(State->Self, BusRelations);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Retention / dependency                                            */
/* ------------------------------------------------------------------ */

/*
 * Io*Dependency lets a device declare what must exist first; the shapes are a
 * gap but the calls are what the import list names.
 */
static NTSTATUS
AcDeclareDependency(_In_ PAC_STATE State, _In_ ULONG NodeId, _In_ ULONG DependsOn)
{
    UNREFERENCED_PARAMETER(State);
    UNREFERENCED_PARAMETER(NodeId);
    UNREFERENCED_PARAMETER(DependsOn);

    /* GAP: IoReserveDependency / IoSetDependency / IoResolveDependency. */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING hubName;
    UNICODE_STRING rootLink;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ac, sizeof(g_Ac));
    KeInitializeSpinLock(&g_Ac.Lock);
    RtlInitUnicodeString(&hubName, (PWSTR)g_ResourceHubName);
    RtlInitUnicodeString(&rootLink, (PWSTR)g_RootObjectLink);

    status = IoCreateDevice(DriverObject, sizeof(AC_STATE), &hubName,
                            FILE_DEVICE_ACPI, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ac.Self = deviceObject;
    g_Ac.ResourceHub = deviceObject;
    (VOID)IoCreateSymbolicLink(&rootLink, &hubName);

    /* A couple of ranges to show the arbitration path is live. */
    (VOID)AcAddRange(&g_Ac, 0x0000000000000CF8, 0x08);   /* PCI config */
    (VOID)AcAddRange(&g_Ac, 0x00000000000003F8, 0x08);   /* COM1 */

    (VOID)AcEnumerateChildren(&g_Ac);

    (VOID)g_ArbitersKey;
    (VOID)g_SimulatorCallback;
    (VOID)g_PowerCallback;
    (VOID)g_HardwareIdTemplate;
    (VOID)g_ClassIdTemplate;
    (VOID)&AcFindFreeWindow;
    (VOID)&AcFormatId;
    (VOID)&AcDeclareDependency;
    (VOID)IoReserveDependency;
    (VOID)IoResolveDependency;
    (VOID)KeStartDynamicProcessor;
    (VOID)PoCreateThermalRequest;
    (VOID)IoWMIOpenBlock;
    (VOID)KdEnableDebugger;
    (VOID)PoShutdownBugCheck;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AcPassThrough;
    return STATUS_SUCCESS;
}