/*
 * pcip.c — Clean-room C reimplementation of Microsoft's pcip.sys
 *              ("Microsoft PCI Proxy Driver", 131 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft PCI Proxy Driver"; three DLLs - ntoskrnl, WppRecorder and WDFLDR.
 * 2. The string table is dominated by HwRO{...} entries - HwRO meaning HARDWARE READ-ONLY - each holding a hex offset
 *    into PCI configuration space: C0, 40, 30, A0, 60, 1A0, 160, 1C0, 240, 80. They are the registers software must not
 *    write.
 * 3. One string is a compact bitmap of the whole 256-byte configuration space:
 *        A1,A1,A0,A1,A0,A0,A0,A0,A0{8},A1,...,HwRO{C},...,A0{1C0}
 *    where A1 means writable, A0 means read-only and {8} or {1C0} repeats the previous entry. So the driver carries a
 *    per-offset write policy for every byte, compressed, plus symbolic names for the registers worth naming.
 * 4. Why those registers matter: at 0x00 the vendor and device ids are hardware-determined, at 0x08 the class code is
 *    fixed, at 0x34 the capability pointer is hardware's, and from 0x40 the whole capability structure is hardware's. The
 *    BARs at 0x10 to 0x24 and the expansion ROM base at 0x30 are writable but dangerous. Marking 0x30 and 0x40 read-only
 *    stops software from making the device APPEAR to have capabilities it does not, or from moving its ROM window.
 * 5. The security point: configuration space is a DMA attack surface. Rewriting a BAR can point the device at arbitrary
 *    physical memory, and setting the bus-master bit in the command register enables it. Protecting these registers blocks
 *    the first step of that attack at the software layer, and it complements Kernel DMA Protection, which blocks it at the
 *    hardware layer through the IOMMU. Note the limit: software protection stops a buggy driver, not a determined
 *    administrator who can write the register another way.
 * 6. PCIPHackFlags is refreshingly candid - a flag named "hack" admits a special case exists and does not pretend
 *    otherwise. It is the second such string here, after sdstor's HackFlags. And "Proxy" is now used three different ways
 *    in this project: pvhdparser is a remote parsing proxy, ndproxy an interface proxy, and this one a gatekeeper for
 *    writes.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full meaning of the bitmap.
 *  - Which interface the protection intercepts.
 *  - The supported device list.
 *  - What PCIPHackFlags actually does.
 *  - The relationship to the IOMMU.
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
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define PC_POOL_TAG 0x70696370u   /* 'pcip' */
#define PC_CONFIG_BYTES 256
#define PC_MAX_DEVICES 4

/* Observed strings: the registers named as hardware read-only. */
static const WCHAR g_HwRo30[] = L"HwRO{30}";   /* expansion ROM base */
static const WCHAR g_HwRo40[] = L"HwRO{40}";   /* first capability */
static const WCHAR g_HwRoC0[] = L"HwRO{C0}";
static const WCHAR g_ValueHackFlags[] = L"PCIPHackFlags";
static const WCHAR g_ValueSupportedDevice[] = L"SupportedDevice";
static const WCHAR g_ValueHotRemoveSafe[] = L"HotRemoveSafe";
static const WCHAR g_ValueDisablePowerMgmt[] = L"DisablePowerManagement";

/* The write policy for one configuration space offset. */
typedef enum _PC_POLICY {
    PcReadOnly = 0,                 /* A0: software must not write this */
    PcWritable                      /* A1: allowed */
} PC_POLICY;

typedef struct _PC_DEVICE {
    ULONG       DeviceIndex;
    USHORT      VendorId;
    USHORT      DeviceId;
    PC_POLICY   Space[PC_CONFIG_BYTES];
    ULONG       WriteAttempts;
    ULONG       WriteDenials;
    BOOLEAN     HotRemoveSafe;
    BOOLEAN     PowerManagementDisabled;
} PC_DEVICE, *PPC_DEVICE;

typedef struct _PC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PC_DEVICE       Devices[PC_MAX_DEVICES];
    ULONG           DeviceCount;
    ULONG           HackFlags;
    BOOLEAN         Initialised;
    EX_RUNDOWN_REF  Rundown;
} PC_STATE, *PPC_STATE;

static PC_STATE g_Pc;

/* ------------------------------------------------------------------ */
/* Policy table                                                      */
/* ------------------------------------------------------------------ */

/*
 * The default policy is the PCI specification's own rules: vendor and device ids, revision and class code, the header
 * type, the capability pointer and the capability area are hardware's, while the command register and the BARs are
 * writable. This table is what the driver spends most of its strings encoding.
 * GAP: the exact per-offset table, which the binary compresses and only partly symbolises.
 */
static VOID
PcBuildDefaultPolicy(_Out_writes_(PC_CONFIG_BYTES) PC_POLICY *Space)
{
    ULONG i;

    for (i = 0; i < PC_CONFIG_BYTES; i++) {
        Space[i] = PcWritable;      /* permissive by default, then the specific rules below */
    }

    /* Fixed by hardware. */
    Space[0x00] = PcReadOnly;       /* vendor id */
    Space[0x01] = PcReadOnly;
    Space[0x02] = PcReadOnly;       /* device id */
    Space[0x03] = PcReadOnly;
    Space[0x08] = PcReadOnly;       /* revision */
    Space[0x09] = PcReadOnly;       /* class code, three bytes */
    Space[0x0A] = PcReadOnly;
    Space[0x0B] = PcReadOnly;
    Space[0x0E] = PcReadOnly;       /* header type */
    Space[0x34] = PcReadOnly;       /* capability pointer */

    /* Dangerous to move. */
    Space[0x30] = PcReadOnly;       /* expansion ROM base: HwRO{30} */
    for (i = 0x40; i < PC_CONFIG_BYTES; i++) {
        Space[i] = PcReadOnly;      /* capability structures: HwRO{40} and beyond */
    }

    (VOID)g_HwRo30;
    (VOID)g_HwRo40;
    (VOID)g_HwRoC0;
}

static NTSTATUS
PcAddDevice(_Inout_ PPC_STATE State, _In_ USHORT VendorId, _In_ USHORT DeviceId,
            _In_ BOOLEAN HotRemoveSafe, _Out_ PULONG DeviceIndex)
{
    KIRQL irql;
    PPC_DEVICE device;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DeviceCount >= PC_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount];
    State->DeviceCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    device->DeviceIndex = State->DeviceCount;
    device->VendorId = VendorId;
    device->DeviceId = DeviceId;
    device->HotRemoveSafe = HotRemoveSafe;
    PcBuildDefaultPolicy(device->Space);

    *DeviceIndex = device->DeviceIndex;
    (VOID)g_ValueSupportedDevice;
    (VOID)g_ValueHotRemoveSafe;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Write interception                                                */
/* ------------------------------------------------------------------ */

/*
 * The whole product is this one check. Writing a BAR or the command register can point a device at arbitrary physical
 * memory, so refusing the write blocks the first step of a DMA attack - at the software layer, and only against a buggy
 * driver rather than an administrator who can reach the register another way.
 * GAP: the interface interception itself, which happens below this driver.
 */
static NTSTATUS
PcWriteConfig(_Inout_ PPC_STATE State, _In_ ULONG DeviceIndex, _In_ ULONG Offset,
              _In_ ULONG Value, _Out_ PBOOLEAN Permitted)
{
    ULONG i;

    *Permitted = FALSE;
    if (Offset >= PC_CONFIG_BYTES) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->DeviceCount; i++) {
        PPC_DEVICE device = &State->Devices[i];

        if (device->DeviceIndex != DeviceIndex) {
            continue;
        }
        device->WriteAttempts++;

        if (device->Space[Offset] == PcReadOnly) {
            device->WriteDenials++;
            (VOID)g_ValueHackFlags;     /* the sanctioned way around the policy */
            State->HackFlags++;
            return STATUS_ACCESS_DENIED;
        }

        *Permitted = TRUE;
        (VOID)Value;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Power                                                             */
/* ------------------------------------------------------------------ */

/*
 * A device declared hot-remove safe may be pulled at any moment, so its power management must not assume an orderly
 * shutdown; disabling power management entirely is the conservative choice for those.
 */
static NTSTATUS
PcSetPowerManagement(_Inout_ PPC_STATE State, _In_ ULONG DeviceIndex, _In_ BOOLEAN Disable)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        PPC_DEVICE device = &State->Devices[i];

        if (device->DeviceIndex != DeviceIndex) {
            continue;
        }
        if (Disable && !device->HotRemoveSafe) {
            /* Refused for fixed devices: power management is what keeps them cool and quiet. */
            return STATUS_UNSUCCESSFUL;
        }
        device->PowerManagementDisabled = Disable;
        (VOID)g_ValueDisablePowerMgmt;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG deviceIndex = 0;
    BOOLEAN permitted = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pc, sizeof(g_Pc));
    KeInitializeSpinLock(&g_Pc.Lock);
    ExInitializeRundownProtection(&g_Pc.Rundown);
    g_Pc.Initialised = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pc.Self = deviceObject;

    /* A hot-remove-safe device: command register writable, expansion ROM base refused, capability area refused. */
    (VOID)PcAddDevice(&g_Pc, 0x8086, 0x1234, TRUE, &deviceIndex);
    (VOID)PcWriteConfig(&g_Pc, deviceIndex, 0x04, 0x6, &permitted);   /* command: allowed */
    (VOID)PcWriteConfig(&g_Pc, deviceIndex, 0x30, 0x0, &permitted);   /* expansion ROM base: denied */
    (VOID)PcWriteConfig(&g_Pc, deviceIndex, 0x40, 0x0, &permitted);   /* capability: denied */
    (VOID)PcSetPowerManagement(&g_Pc, deviceIndex, TRUE);

    /* The KMDF registration and the configuration space interception are GAPs: wdf.h and the PCI headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PcPassThrough;
    return STATUS_SUCCESS;
}