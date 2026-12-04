/*
 * umbus.c — Clean-room C reimplementation of Microsoft's umbus.sys
 *            ("User-Mode Bus Enumerator")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "User-Mode Bus Enumerator"; service group
 *    "Extended Base", demand start. NOTE: the binary is NOT in
 *    system32\drivers - it exists only in the DriverStore repository, which is the
 *    kind of path trap this project has hit before. Imports: ntoskrnl (15) and
 *    WDFLDR (5), and .text is only 9386 bytes.
 * 2. The small import count is a KMDF signature, not an incomplete dump: the
 *    driver binds through WdfVersionBind / WdfLdrQueryInterface and then calls the
 *    WDF API through that bind table, so almost nothing appears as a static
 *    import.
 * 3. What it does: UMB (User-Mode Bus) lets a user-mode component declare "I have
 *    a virtual bus with these devices on it". umbus turns each declared node into
 *    a real PDO so PnP can load a driver onto it. The strings are the whole data
 *    model: UMB\UMBUS is the hardware id prefix, NodeID identifies a node,
 *    Identity carries its description, InterfaceGUIDs are the interfaces it
 *    exposes, and RootBus / UMBROOT(0) name the root instance.
 * 4. The ntoskrnl imports that matter: ExUuidCreate with RtlStringFromGUID /
 *    RtlGUIDFromString (node identities), IoSetDevicePropertyData (publishing the
 *    identity as device properties), and IoReportTargetDeviceChangeAsynchronous -
 *    node changes are reported ASYNCHRONOUSLY so the enumeration path never blocks
 *    on the PnP re-enumeration it triggers.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The node description's binary format (Identity and InterfaceGUIDs layout).
 *  - The full PDO hardware-id / compatible-id construction.
 *  - Node lifetime - who decides removal.
 *  - How the KMDF queues map onto PDO creation.
 *  - The protocol with the UMDF host process.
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

#define UB_POOL_TAG 0x73756275u   /* 'ubus' */
#define UB_MAX_NODES 32

/* Observed strings. */
static const WCHAR g_HardwareIdPrefix[] = L"UMB\\UMBUS";
static const WCHAR g_RootInstanceId[] = L"UMBROOT(0)";
static const WCHAR g_ValueIdentity[] = L"Identity";
static const WCHAR g_ValueInterfaceGuids[] = L"InterfaceGUIDs";
static const WCHAR g_ValueNodeId[] = L"NodeID";

/* One declared node on the user-mode bus. */
typedef struct _UB_NODE {
    ULONG           NodeId;             /* NodeID */
    GUID            Identity;           /* Identity, as a GUID */
    WCHAR           Description[64];
    PDEVICE_OBJECT  Pdo;                /* created for this node */
    BOOLEAN         Present;
} UB_NODE, *PUB_NODE;

typedef struct _UB_BUS {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UNICODE_STRING  RootBusName;        /* RootBus / UMBROOT(0) */
    UB_NODE         Nodes[UB_MAX_NODES];
    ULONG           NodeCount;
    EX_RUNDOWN_REF  Rundown;
} UB_BUS, *PUB_BUS;

static UB_BUS g_Ub;

/* ------------------------------------------------------------------ */
/* Hardware id                                                       */
/* ------------------------------------------------------------------ */

/*
 * Every node gets a hardware id built from the UMB\UMBUS prefix plus its node
 * identity; that id is what the PnP match uses to pick the driver.
 * GAP: the full compatible-id set and any instance-specific suffix.
 */
static ULONG
UbBuildHardwareId(_In_ PCUNICODE_STRING Prefix, _In_ ULONG NodeId,
                  _Out_writes_(Capacity) PWSTR Buffer, _In_ ULONG Capacity)
{
    ULONG written = 0;
    ULONG i;

    if (Buffer == NULL || Prefix == NULL || Capacity < 8) {
        return 0;
    }

    /* Prefix, then '\\', then the decimal node id. */
    for (i = 0; i < Prefix->Length / sizeof(WCHAR) && written + 8 < Capacity; i++) {
        Buffer[written++] = Prefix->Buffer[i];
    }
    Buffer[written++] = L'\\';
    if (NodeId >= 10) {
        Buffer[written++] = (WCHAR)(L'0' + (NodeId / 10) % 10);
    }
    Buffer[written++] = (WCHAR)(L'0' + (NodeId % 10));
    Buffer[written] = L'\0';

    (VOID)g_HardwareIdPrefix;
    return written;
}

/* ------------------------------------------------------------------ */
/* Node creation                                                     */
/* ------------------------------------------------------------------ */

/*
 * A node becomes a PDO. Its identity is generated as a GUID and published as a
 * device property, which is how user mode later recognises it.
 * GAP: the node description layout and the PDO device name.
 */
static NTSTATUS
UbAddNode(_Inout_ PUB_BUS Bus, _In_ ULONG NodeId, _Out_ PUB_NODE *Added)
{
    PUB_NODE node;
    KIRQL irql;
    NTSTATUS status;

    KeAcquireSpinLock(&Bus->Lock, &irql);
    if (Bus->NodeCount >= UB_MAX_NODES) {
        KeReleaseSpinLock(&Bus->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    node = &Bus->Nodes[Bus->NodeCount++];
    RtlZeroMemory(node, sizeof(*node));
    node->NodeId = NodeId;
    KeReleaseSpinLock(&Bus->Lock, irql);

    status = ExUuidCreate(&node->Identity);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* GAP: WdfPdoInitAllocate / WdfDeviceCreatePdo for this node. The PDO is what
     * PnP actually enumerates. */
    node->Present = TRUE;

    (VOID)g_ValueIdentity;
    (VOID)g_ValueNodeId;
    (VOID)g_ValueInterfaceGuids;
    *Added = node;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Asynchronous change notification                                  */
/* ------------------------------------------------------------------ */

/*
 * A node appearing or leaving has to reach PnP, but the enumeration path must not
 * block waiting for the re-enumeration it triggers - hence the ASYNCHRONOUS
 * variant.
 * GAP: what the change record carries.
 */
static VOID
UbReportNodeChange(_Inout_ PUB_BUS Bus, _In_ PUB_NODE Node)
{
    if (Bus->Self == NULL || Node == NULL) {
        return;
    }
    /* GAP: IoReportTargetDeviceChangeAsynchronous with a UMB change record. */
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UbDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the interface the user-mode component uses to declare nodes. */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
UbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    PUB_NODE node = NULL;
    UNICODE_STRING prefix;
    WCHAR idBuffer[64];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ub, sizeof(g_Ub));
    KeInitializeSpinLock(&g_Ub.Lock);
    ExInitializeRundownProtection(&g_Ub.Rundown);
    RtlInitUnicodeString(&g_Ub.RootBusName, (PWSTR)g_RootInstanceId);

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_BUS_EXTENDER, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ub.Self = deviceObject;

    (VOID)UbAddNode(&g_Ub, 0, &node);
    RtlInitUnicodeString(&prefix, (PWSTR)g_HardwareIdPrefix);
    (VOID)UbBuildHardwareId(&prefix, 0, idBuffer, 64);
    UbReportNodeChange(&g_Ub, node);

    (VOID)g_RootInstanceId;
    /* KMDF registration is a GAP: wdf.h is not in this header set, so
     * WdfDriverCreate / WdfDeviceCreate / WdfPdoInitAllocate are recorded rather
     * than approximated. The bus model above is the part that can be verified. */
    (VOID)RtlStringFromGUID;
    (VOID)RtlGUIDFromString;
    (VOID)IoSetDevicePropertyData;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = UbDeviceControl;
    return STATUS_SUCCESS;
}