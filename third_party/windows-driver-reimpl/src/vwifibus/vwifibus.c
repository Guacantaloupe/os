/*
 * vwifibus.c — Clean-room C reimplementation of Microsoft's vwifibus.sys
 *              (Virtual WiFi Bus)
 *
 * Methodology: import table driven. No Microsoft source or decompiler output
 * used. Evidence: ../../analysis/vwifibus_analysis.md
 *
 * What the driver is: the bus behind virtual WiFi interfaces (SoftAP / Wi-Fi
 * Direct). It is a small enumerator whose child list comes from the registry
 * rather than from hardware:
 *
 *   IoOpenDeviceRegistryKey + ZwQueryValueKey
 *                                - the virtual interface list lives in the
 *                                  device's registry key
 *   KeInitializeSpinLock         - the child device list is published under a
 *                                  spin lock
 *   RtlAnsiCharToUnicodeChar     - the registry stores short ANSI identifiers
 *                                  (interface role characters) that have to be
 *                                  converted one character at a time
 *   ExAllocatePool2 / DbgPrintEx / WMI / ETW - bookkeeping and diagnostics
 *
 * Children are handed to the PnP manager through
 * IRP_MN_QUERY_DEVICE_RELATIONS (BusRelations).
 *
 * Documented gaps (marked inline):
 *  - The registry value names and the list item layout.
 *  - The hardware id composition (VWIFIBUS\...).
 *  - The maximum number of virtual interfaces.
 *  - How it cooperates with the wlan/NDIS side.
 *  - What the ANSI character actually denotes (role vs class).
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI WCHAR NTAPI RtlAnsiCharToUnicodeChar(_Inout_ PUCHAR AnsiChar);

#define VW_POOL_TAG 0x42467756u   /* 'VwFB' */
#define VW_MAX_CHILDREN 16

typedef struct _VW_CHILD {
    PDEVICE_OBJECT  Pdo;
    WCHAR           Role;           /* RtlAnsiCharToUnicodeChar of the role byte */
    BOOLEAN         Present;
} VW_CHILD, *PVW_CHILD;

typedef struct _VW_BUS {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      ChildLock;
    VW_CHILD        Children[VW_MAX_CHILDREN];
    ULONG           ChildCount;
} VW_BUS, *PVW_BUS;

static VW_BUS g_VwBus;

/* ------------------------------------------------------------------ */
/* Registry-derived child list                                        */
/* ------------------------------------------------------------------ */

/*
 * Read the virtual interface list from the bus device's registry key.
 * GAP: the value names and item layout are not recovered; the read path and the
 * ANSI-to-Unicode conversion are.
 */
static NTSTATUS
VwReadChildList(_In_ PDEVICE_OBJECT DeviceObject)
{
    HANDLE key = NULL;
    NTSTATUS status;

    status = IoOpenDeviceRegistryKey(DeviceObject, PLUGPLAY_REGKEY_DEVICE, KEY_READ, &key);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* GAP: ZwQueryValueKey on the recovered value name(s). The role character in
     * the original arrives as ANSI and is widened here. */
    {
        UCHAR roleByte = (UCHAR)'S';
        WCHAR roleWide = (WCHAR)RtlAnsiCharToUnicodeChar(&roleByte);

        KeAcquireSpinLockAtDpcLevel(&g_VwBus.ChildLock);
        if (g_VwBus.ChildCount < VW_MAX_CHILDREN) {
            g_VwBus.Children[g_VwBus.ChildCount].Role = roleWide;
            g_VwBus.Children[g_VwBus.ChildCount].Present = FALSE;
            g_VwBus.ChildCount++;
        }
        KeReleaseSpinLockFromDpcLevel(&g_VwBus.ChildLock);
    }

    ZwClose(key);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Bus relations                                                      */
/* ------------------------------------------------------------------ */

static NTSTATUS
VwQueryBusRelations(_Inout_ PVW_BUS Bus, _In_ PIRP Irp)
{
    PDEVICE_RELATIONS relations;
    ULONG count = 0;
    ULONG size;
    ULONG i;
    KIRQL irql;

    KeAcquireSpinLock(&Bus->ChildLock, &irql);
    for (i = 0; i < Bus->ChildCount; i++) {
        if (Bus->Children[i].Present && Bus->Children[i].Pdo != NULL) {
            count++;
        }
    }
    KeReleaseSpinLock(&Bus->ChildLock, irql);

    size = FIELD_OFFSET(DEVICE_RELATIONS, Objects) + count * sizeof(PDEVICE_OBJECT);
    relations = (PDEVICE_RELATIONS)ExAllocatePool2(POOL_FLAG_NON_PAGED, size, VW_POOL_TAG);
    if (relations == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    relations->Count = 0;

    KeAcquireSpinLock(&Bus->ChildLock, &irql);
    for (i = 0; i < Bus->ChildCount; i++) {
        if (Bus->Children[i].Present && Bus->Children[i].Pdo != NULL) {
            relations->Objects[relations->Count++] = Bus->Children[i].Pdo;
            ObReferenceObject(Bus->Children[i].Pdo);
        }
    }
    KeReleaseSpinLock(&Bus->ChildLock, irql);

    Irp->IoStatus.Information = (ULONG_PTR)relations;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VwPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PVW_BUS bus = (PVW_BUS)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    if (stack->MinorFunction == IRP_MN_QUERY_DEVICE_RELATIONS &&
        stack->Parameters.QueryDeviceRelations.Type == BusRelations) {
        status = VwQueryBusRelations(bus, Irp);
    }

    Irp->IoStatus.Status = status;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_VwBus, sizeof(g_VwBus));
    KeInitializeSpinLock(&g_VwBus.ChildLock);

    status = IoCreateDevice(DriverObject, sizeof(VW_BUS), NULL,
                            FILE_DEVICE_BUS_EXTENDER, FILE_DEVICE_SECURE_OPEN,
                            TRUE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_VwBus.Self = deviceObject;

    (VOID)VwReadChildList(deviceObject);

    /* GAP: the child PDOs (hardware id composition) are not created here; the
     * list is populated from the registry in the original. */
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    DriverObject->MajorFunction[IRP_MJ_PNP] = VwPnpDispatch;

    (VOID)RtlAnsiCharToUnicodeChar;
    (VOID)g_VwBus.ChildCount;
    return STATUS_SUCCESS;
}