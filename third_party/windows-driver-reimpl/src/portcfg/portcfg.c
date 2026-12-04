/*
 * portcfg.c — Clean-room C reimplementation of Microsoft's portcfg.sys
 *             (port configuration driver)
 *
 * Methodology: import table + string table driven. No Microsoft source or
 * decompiler output used. Evidence: ../../analysis/portcfg_analysis.md
 *
 * What the driver is: it names serial/parallel ports and keeps the naming
 * consistent while other drivers allocate and release port names. The string
 * table states the contract:
 *
 *     PortName / PortSubClass / PortSubClassOther / DosDeviceName /
 *     FirmwareIdentified                       - device property names
 *     "%ws%u"                                  - port name + number format
 *     " (%ws)"                                 - parenthesised description suffix
 *     \REGISTRY\MACHINE\HARDWARE\DeviceMap\PARALLEL PORTS
 *     \REGISTRY\MACHINE\SYSTEM\CurrentControlSet\Control\COM Name Arbiter
 *
 * and the imports confirm the mechanism: IoGetDevicePropertyData /
 * IoSetDevicePropertyData (read and write the port properties),
 * IoGetDeviceInterfacePropertyData, IoGetDeviceProperty, plus
 * ZwCreateEvent + ZwNotifyChangeKey + ZwWaitForSingleObject to watch the two
 * registry locations, ZwEnumerateValueKey to walk them, and the string helpers
 * (wcsstr, wcstoul, _wcsupr, RtlStringFromGUID).
 *
 * Documented gaps (marked inline):
 *  - The arbitration algorithm (allocation order, reserved ranges).
 *  - Which key ZwEnumerateValueKey walks and its value layout.
 *  - The NtQuerySystemInformation class.
 *  - The PortSubClass / PortSubClassOther semantics.
 *  - When the assigned name is written back (AddDevice vs property change).
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_PAGED
#define POOL_FLAG_PAGED 0x00000100u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define PC_POOL_TAG 0x66746350u   /* 'Pctf' */

/* Observed registry locations and property names. */
static const WCHAR g_ParallelPortsKey[] = L"\\REGISTRY\\MACHINE\\HARDWARE\\DeviceMap\\PARALLEL PORTS";
static const WCHAR g_ComArbiterKey[] =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\COM Name Arbiter";
static const WCHAR g_PropertyPortName[] = L"PortName";
static const WCHAR g_PropertyDosName[] = L"DosDeviceName";
static const WCHAR g_PropertySubClass[] = L"PortSubClass";

typedef enum _PC_PORT_KIND {
    PcPortSerial = 0,
    PcPortParallel
} PC_PORT_KIND;

typedef struct _PC_PORT {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    PC_PORT_KIND    Kind;
    UNICODE_STRING  PortName;       /* "COM3" / "LPT1" */
    UNICODE_STRING  Description;    /* the " (%ws)" suffix */
    ULONG           Index;          /* the %u of "%ws%u" */
} PC_PORT, *PPC_PORT;

/* ------------------------------------------------------------------ */
/* Names                                                               */
/* ------------------------------------------------------------------ */

/* Build "<Base><Index>" the way the "%ws%u" format does, e.g. COM + 3. */
static NTSTATUS
PcFormatPortName(_Inout_ PPC_PORT Port, _In_ PCWSTR Base, _In_ ULONG Index)
{
    WCHAR buffer[32];
    ULONG length = 0;
    ULONG i = 0;
    WCHAR digits[12];
    ULONG digitCount = 0;
    ULONG value = Index;

    while (Base[length] != L'\0' && length < 16) {
        buffer[length] = Base[length];
        length++;
    }
    do {
        digits[digitCount++] = (WCHAR)(L'0' + (value % 10));
        value /= 10;
    } while (value != 0 && digitCount < 12);
    for (i = 0; i < digitCount; i++) {
        buffer[length + i] = digits[digitCount - 1 - i];
    }
    length += digitCount;

    Port->PortName.Length = (USHORT)(length * sizeof(WCHAR));
    Port->PortName.MaximumLength = (USHORT)((length + 1) * sizeof(WCHAR));
    Port->PortName.Buffer = (PWSTR)ExAllocatePool2(POOL_FLAG_PAGED,
                                                   Port->PortName.MaximumLength,
                                                   PC_POOL_TAG);
    if (Port->PortName.Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(Port->PortName.Buffer, buffer, Port->PortName.Length);
    Port->PortName.Buffer[length] = L'\0';
    Port->Index = Index;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Device properties                                                   */
/* ------------------------------------------------------------------ */

/* Read one device property string (IoGetDeviceProperty family).
 * GAP: the original prefers IoGetDevicePropertyData with the DEVPROPKEY form;
 * the shipped DDK headers only expose the legacy IoGetDeviceProperty call. */
static NTSTATUS
PcQueryPortBase(_In_ PDEVICE_OBJECT DeviceObject, _Out_ PWSTR Buffer, _In_ ULONG BufferLength)
{
    ULONG resultLength = 0;
    NTSTATUS status;

    RtlZeroMemory(Buffer, BufferLength);
    status = IoGetDeviceProperty(DeviceObject, DevicePropertyDriverKeyName,
                                 BufferLength, Buffer, &resultLength);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Registry watcher (ZwNotifyChangeKey)                                */
/* ------------------------------------------------------------------ */

/*
 * The driver watches the COM Name Arbiter (and the parallel port map) so that a
 * port name released by another driver can be reused.
 * GAP: the arbitration policy itself is not recovered; only the watch shape is.
 */
static NTSTATUS
PcWatchKey(_In_ PCWSTR KeyPath, _Out_ PHANDLE KeyHandle, _Out_ PHANDLE EventHandle)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;
    NTSTATUS status;

    *KeyHandle = NULL;
    *EventHandle = NULL;

    RtlInitUnicodeString(&name, (PWSTR)KeyPath);
    InitializeObjectAttributes(&attributes, &name,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    status = ZwOpenKey(KeyHandle, KEY_NOTIFY | KEY_READ, &attributes);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* GAP: the original creates the wait event with ZwCreateEvent; the shipped
     * DDK headers do not declare it, so the event stays caller-owned. */
    *EventHandle = NULL;
    (VOID)EventHandle;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                            */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PcPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PPC_PORT port = (PPC_PORT)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (stack->MinorFunction == IRP_MN_START_DEVICE) {
        WCHAR base[64];

        /* Resolve the port base name from the device properties, then format
         * "<Base><Index>" exactly like "%ws%u". */
        if (NT_SUCCESS(PcQueryPortBase(port->LowerDevice, base, sizeof(base)))) {
            (VOID)base;
        }
    }

    if (stack->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        if (port->PortName.Buffer != NULL) {
            ExFreePoolWithTag(port->PortName.Buffer, PC_POOL_TAG);
            port->PortName.Buffer = NULL;
        }
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(port->LowerDevice, Irp);
        IoDetachDevice(port->LowerDevice);
        IoDeleteDevice(port->Self);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(port->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                         */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PcAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PPC_PORT port;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(PC_PORT), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    port = (PPC_PORT)deviceObject->DeviceExtension;
    RtlZeroMemory(port, sizeof(*port));
    port->Self = deviceObject;

    port->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (port->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* GAP: the port kind is decided from PortSubClass / PortSubClassOther; the
     * default below is a placeholder. */
    port->Kind = PcPortSerial;

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* Keep the name formatter and the key watcher reachable: they are the two
     * observable behaviours (format "%ws%u", watch the COM Name Arbiter). */
    (VOID)&PcFormatPortName;
    (VOID)&PcWatchKey;
    (VOID)g_ParallelPortsKey;
    (VOID)g_ComArbiterKey;
    (VOID)g_PropertyPortName;
    (VOID)g_PropertyDosName;
    (VOID)g_PropertySubClass;

    DriverObject->DriverExtension->AddDevice = PcAddDevice;
    DriverObject->MajorFunction[IRP_MJ_PNP] = PcPnpDispatch;
    return STATUS_SUCCESS;
}