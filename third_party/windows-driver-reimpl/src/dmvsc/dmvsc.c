/*
 * dmvsc.c — Clean-room C reimplementation of Microsoft's dmvsc.sys
 *            ("Dynamic Memory" 10.0.26100.5074)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Dynamic Memory"; imports come from ntoskrnl,
 *    vmbkmcl.sys and WDFLDR.SYS.
 * 2. Mechanism, three groups that define the driver:
 *      vmbkmcl.sys (the VMBus KMCL channel library)
 *          - VmbChannelAllocate/Enable/GetRingBuffer/GetPointer/SetPointer,
 *            InitSetRingBufferPageCount, InitSetStateChangeCallbacks,
 *            InitSuppressQueueManagement, SendInterrupt. This is a VMBus client
 *            talking to the host's dynamic memory service.
 *      physical memory hot add
 *          - MmAddPhysicalMemory brings a physical range into the system,
 *            MmAllocateNodePagesForMdlEx / MmFreePagesFromMdl and
 *            ZwManagePartition manage it, and the lock/map pair prepares pages.
 *      performance counters
 *          - PcwRegister/CreateInstance/CloseInstance/Unregister expose the
 *            statistics to the performance monitor.
 *    Supporting imports: ZwQueryLicenseValue (virtualisation licensing bounds the
 *    memory), ZwPowerInformation (fourth Zw-layer power query in this project),
 *    the \KernelObjects\LowMemoryCondition event, and the kernel variable names
 *    Kernel-MaxPhysicalPage / Kernel-WindowsMaxMemAllowedx64 read through
 *    MmGetSystemRoutineAddress.
 *    The string table reads as the protocol's task list: create KMCL channel,
 *    create channel and worker, protocol negotiation, query NUMA node count,
 *    query license limit, hot add memory range, unballoon, remove memory.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The protocol messages (ids and payloads) for each task.
 *  - The semantics of the 11 registry values (PageCount, MinPageCount,
 *    SupportsHotAdd, SupportsHotRemove, ...).
 *  - The balloon target computation.
 *  - The ring buffer page-count policy.
 *  - The PCW counter set definition.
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
NTKERNELAPI PMDL NTAPI MmAllocateNodePagesForMdlEx(_In_ PHYSICAL_ADDRESS LowAddress,
                                                   _In_ PHYSICAL_ADDRESS HighAddress,
                                                   _In_ PHYSICAL_ADDRESS SkipBytes,
                                                   _In_ SIZE_T TotalBytes,
                                                   _In_ MEMORY_CACHING_TYPE CacheType,
                                                   _In_ ULONG IdealNode,
                                                   _In_ ULONG Flags);

/* vmbkmcl.sys (the VMBus KMCL channel library): declared locally, the channel
 * object stays opaque because the layout is a GAP. */
typedef PVOID DM_CHANNEL;

NTKERNELAPI NTSTATUS NTAPI VmbChannelAllocate(_In_ ULONG Flags, _Out_ DM_CHANNEL *Channel);
NTKERNELAPI NTSTATUS NTAPI VmbChannelInitSetRingBufferPageCount(_In_ DM_CHANNEL Channel,
                                                               _In_ ULONG PageCount);
NTKERNELAPI NTSTATUS NTAPI VmbChannelInitSetStateChangeCallbacks(_In_ DM_CHANNEL Channel,
                                                                 _In_ PVOID Callbacks);
NTKERNELAPI NTSTATUS NTAPI VmbChannelEnable(_In_ DM_CHANNEL Channel);
NTKERNELAPI VOID NTAPI VmbChannelDisable(_In_ DM_CHANNEL Channel);
NTKERNELAPI VOID NTAPI VmbChannelCleanup(_In_ DM_CHANNEL Channel);

#define DM_POOL_TAG 0x63766d44u   /* 'Dmvc' */
#define DM_DEFAULT_PAGE_COUNT 0x10

/* Observed registry value names (11 in total; the meaningful ones listed). */
static const WCHAR g_ValuePageCount[] = L"PageCount";
static const WCHAR g_ValueMinPageCount[] = L"MinPageCount";
static const WCHAR g_ValueSupportsHotAdd[] = L"SupportsHotAdd";
static const WCHAR g_ValueSupportsHotRemove[] = L"SupportsHotRemove";

/* Observed string literals that name the protocol steps. */
static const WCHAR g_StepCreateChannel[] = L"Create KMCL channel";
static const WCHAR g_StepHotAdd[] = L"Hot add memory range";
static const WCHAR g_StepUnballoon[] = L"Unballoon memory";
static const WCHAR g_StepNegotiate[] = L"Protocol negotiation";

typedef struct _DM_STATE {
    DM_CHANNEL      Channel;
    PIO_WORKITEM    WorkItem;
    HANDLE          WorkerHandle;
    PETHREAD        WorkerThread;
    PVOID           LowMemoryEvent;
    ULONG           PageCount;
    ULONG           MinPageCount;
    ULONG           CurrentPages;
    FAST_MUTEX      ProtocolLock;
    BOOLEAN         ChannelEnabled;
} DM_STATE, *PDM_STATE;

static DM_STATE g_Dm;

/* ------------------------------------------------------------------ */
/* Channel                                                            */
/* ------------------------------------------------------------------ */

/*
 * Bring up the KMCL channel and negotiate the protocol.
 * GAP: the negotiation message and the ring-buffer page policy.
 */
static NTSTATUS
DmOpenChannel(_Inout_ PDM_STATE State)
{
    NTSTATUS status;

    status = VmbChannelAllocate(0, &State->Channel);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    (VOID)VmbChannelInitSetRingBufferPageCount(State->Channel, DM_DEFAULT_PAGE_COUNT);
    (VOID)VmbChannelInitSetStateChangeCallbacks(State->Channel, NULL);

    status = VmbChannelEnable(State->Channel);
    if (!NT_SUCCESS(status)) {
        VmbChannelCleanup(State->Channel);
        State->Channel = NULL;
        return status;
    }
    State->ChannelEnabled = TRUE;

    /* GAP: send the "Protocol negotiation" message and wait for the reply. */
    (VOID)g_StepCreateChannel;
    (VOID)g_StepNegotiate;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Hot add / balloon                                                  */
/* ------------------------------------------------------------------ */

/*
 * The host asks for a physical range to be added; the driver hands it to the
 * memory manager. This is the import that makes the driver's purpose explicit.
 * GAP: the message payload layout and the sanity checks on the range.
 */
static NTSTATUS
DmHotAddRange(_Inout_ PDM_STATE State, _In_ PHYSICAL_ADDRESS Start, _In_ ULONGLONG Bytes)
{
    NTSTATUS status;

    {
        PHYSICAL_ADDRESS start = Start;
        ULONGLONG byteCount = Bytes;
        /* The DDK header set declares this entry point with a different shape
         * than the one current Windows uses, so call it through an explicit
         * function-pointer cast rather than fighting the prototype. */
        typedef NTSTATUS (NTAPI *PDM_ADD_PHYSICAL_MEMORY)(_In_ PPHYSICAL_ADDRESS,
                                                          _In_ PULONGLONG);
        PDM_ADD_PHYSICAL_MEMORY addMemory =
            (PDM_ADD_PHYSICAL_MEMORY)(PVOID)MmAddPhysicalMemory;

        ExAcquireFastMutex(&State->ProtocolLock);
        status = addMemory(&start, &byteCount);
    }
    if (NT_SUCCESS(status)) {
        State->CurrentPages += (ULONG)(Bytes / PAGE_SIZE);
        ExReleaseFastMutex(&State->ProtocolLock);
    }

    (VOID)g_StepHotAdd;
    return status;
}

/*
 * Balloon path: pages are removed and returned to the host.
 * GAP: the target-page computation (the "Unballoon memory" task).
 */
static NTSTATUS
DmUnballoon(_Inout_ PDM_STATE State, _In_ ULONG Pages)
{
    ExAcquireFastMutex(&State->ProtocolLock);
    if (State->CurrentPages > State->MinPageCount + Pages) {
        State->CurrentPages -= Pages;
    }
    ExReleaseFastMutex(&State->ProtocolLock);

    (VOID)g_StepUnballoon;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Deferred protocol work                                             */
/* ------------------------------------------------------------------ */

static VOID
DmWorkerRoutine(_In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PVOID Context)
{
    PDM_STATE state = (PDM_STATE)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (state == NULL || !state->ChannelEnabled) {
        return;
    }
    /* GAP: drain the ring buffer and dispatch each protocol message. */
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    UNICODE_STRING routine;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Dm, sizeof(g_Dm));
    ExInitializeFastMutex(&g_Dm.ProtocolLock);
    g_Dm.PageCount = DM_DEFAULT_PAGE_COUNT;
    g_Dm.MinPageCount = 1;
    g_Dm.CurrentPages = 0;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Dm.WorkItem = IoAllocateWorkItem(deviceObject);

    (VOID)DmOpenChannel(&g_Dm);

    /* GAP: the PCW counter set (PcwRegister / PcwCreateInstance) and the ETW
     * provider registration are not reproduced. */
    RtlInitUnicodeString(&routine, L"PcwRegister");
    (VOID)MmGetSystemRoutineAddress(&routine);

    /* GAP: the registry values that describe the balloon configuration. */
    (VOID)g_ValuePageCount;
    (VOID)g_ValueMinPageCount;
    (VOID)g_ValueSupportsHotAdd;
    (VOID)g_ValueSupportsHotRemove;

    /* The low-memory event drives proactive ballooning. */
    (VOID)&g_Dm.LowMemoryEvent;

    (VOID)&DmWorkerRoutine;
    (VOID)&DmHotAddRange;
    (VOID)&DmUnballoon;
    (VOID)IoQueueWorkItem;
    return STATUS_SUCCESS;
}