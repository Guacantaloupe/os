/*
 * nvstor.c — Clean-room C reimplementation of NVIDIA's nvstor.sys
 *             ("NVIDIA nForce(TM) SATA Driver", 163 KB, 10.6.0.23)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: this is the most information-poor driver in the project and therefore the most instructive. FileDescription is just
 *    "NVIDIA"; the product name lives in the version resource as "NVIDIA nForce(TM) SATA Driver", version 10.6.0.23, build stamp
 *    131021 (21 October 2013), copyright 2001-2011. Two imports: ntoskrnl and storport. The string table holds nothing but the version
 *    resource, and there are no public PDB symbols for OEM drivers like this one.
 * 2. It completes a three-way relationship with two drivers already done. nvraid (round 288) is nForce's RAID driver on classpnp;
 *    this is nForce's SATA/AHCI driver on Storport; and storahci (round 313) is Microsoft's generic AHCI driver, which can replace this
 *    one on most nForce chipsets. The vendor driver is only required for NVIDIA-specific behaviour - which makes this the replaced half
 *    of the pattern storahci's analysis had just described.
 * 3. The version resource tells the whole history on its own. Copyright 2001-2011 says the driver was maintained for a decade, the build
 *    stamp says the last build was October 2013, and NVIDIA left the chipset business around 2010-2011 when nForce was discontinued. So
 *    this is a dead driver's final release - and it is the same 2013 end point nvraid recorded, two independent pieces of evidence for
 *    one conclusion.
 * 4. The empty string table is the fifth cause again - a vendor miniport needs only a version resource - but it is really the sixth and
 *    seventh superimposed: vendor miniport AND abandoned. That overlay is itself worth recording, because "no strings" usually has more
 *    than one reason.
 * 5. The architectural observation is the twin-driver arrangement. An nForce chipset's storage mode is set in firmware, and the mode picks
 *    the driver: IDE goes to pciidex, AHCI to this or storahci, RAID to nvraid. One physical controller, several drivers, chosen by a
 *    BIOS setting - which is the root of the famous Windows problem where switching from IDE to AHCI in the BIOS produces a boot
 *    bluescreen, because the wrong driver was loaded.
 * 6. And the methodological point this driver exists to make: this is the LOWER BOUND of black-box analysis. Two imports, no strings, no
 *    symbols, and everything that can be learned comes from a version resource. Yet that alone establishes who wrote it, when, for what
 *    hardware, and under which framework - which is to say that absence of information is itself information.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The nForce SATA registers.
 *  - The proprietary modes.
 *  - Port multiplier support.
 *  - How the handover to nvraid works.
 *  - Hotplug handling.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_NOT_CONNECTED
#define STATUS_DEVICE_NOT_CONNECTED ((NTSTATUS)0xC000009FL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define NV_POOL_TAG 0x7473766eu   /* 'nvst' */
#define NV_MAX_PORTS 4

/* The only strings this driver has: its version resource. */
static const WCHAR g_ProductName[] = L"NVIDIA nForce(TM) SATA Driver";
static const WCHAR g_Copyright[] = L"Copyright(C) 2001-2011 NVIDIA Corporation";
static const WCHAR g_BuildStamp[] = L"10.6.0.23 (PART_L3.131021-1012)";   /* last build: 21 Oct 2013 */
static const WCHAR g_ImageName[] = L"nvstor.sys";

/* The storage mode the chipset was configured for in firmware decides who drives it. */
typedef enum _NV_MODE {
    NvModeIde = 0,                  /* not ours: pciidex handles it */
    NvModeAhci,                     /* this driver, or storahci */
    NvModeRaid                      /* handed to nvraid */
} NV_MODE;

/* A port multiplier lets one SATA port carry several drives. */
typedef struct _NV_PORT {
    ULONG       PortIndex;
    ULONG       DeviceCount;        /* more than one means a port multiplier */
    ULONG       Commands;
    ULONG       HotplugEvents;
    BOOLEAN     LinkUp;
    BOOLEAN     HandedToRaid;
} NV_PORT, *PNV_PORT;

typedef struct _NV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NV_PORT         Ports[NV_MAX_PORTS];
    ULONG           PortCount;
    NV_MODE         Mode;
    BOOLEAN         ProprietaryFeatures;    /* why anyone would still need this driver */
    EX_RUNDOWN_REF  Rundown;
} NV_STATE, *PNV_STATE;

static NV_STATE g_Nv;

/* ------------------------------------------------------------------ */
/* Mode                                                              */
/* ------------------------------------------------------------------ */

/*
 * The firmware chose the mode, and the mode chose the driver. That is the whole reason a BIOS switch from IDE to AHCI produces a boot
 * bluescreen: the driver loaded at boot no longer matches the controller's mode, and nothing in the system renegotiates it.
 * GAP: reading the chipset's mode register.
 */
static NTSTATUS
NvDetermineMode(_Inout_ PNV_STATE State, _In_ NV_MODE Mode)
{
    State->Mode = Mode;

    if (Mode == NvModeIde) {
        /* Not our hardware to drive: pciidex owns it in this configuration. */
        return STATUS_UNSUCCESSFUL;
    }
    if (Mode == NvModeRaid) {
        /* nvraid takes over; this driver's ports are handed across. */
        for (ULONG i = 0; i < State->PortCount; i++) {
            State->Ports[i].HandedToRaid = TRUE;
        }
        return STATUS_SUCCESS;
    }
    State->ProprietaryFeatures = TRUE;  /* AHCI with NVIDIA extensions, which is what storahci cannot do */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
NvAddPort(_Inout_ PNV_STATE State, _In_ ULONG DeviceCount, _Out_ PULONG PortIndex)
{
    KIRQL irql;
    PNV_PORT port;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= NV_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortIndex = State->PortCount;
    port->DeviceCount = (DeviceCount == 0) ? 1 : DeviceCount;
    port->LinkUp = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *PortIndex = port->PortIndex;
    return STATUS_SUCCESS;
}

static NTSTATUS
NvSubmitCommand(_Inout_ PNV_STATE State, _In_ ULONG PortIndex)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PNV_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        if (!port->LinkUp) {
            return STATUS_DEVICE_NOT_CONNECTED;
        }
        if (port->HandedToRaid) {
            return STATUS_UNSUCCESSFUL;     /* nvraid owns this port now */
        }
        port->Commands++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
NvOnHotplug(_Inout_ PNV_STATE State, _In_ ULONG PortIndex, _In_ BOOLEAN Arrival)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortIndex != PortIndex) {
            continue;
        }
        State->Ports[i].LinkUp = Arrival;
        State->Ports[i].HotplugEvents++;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG portIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nv, sizeof(g_Nv));
    KeInitializeSpinLock(&g_Nv.Lock);
    ExInitializeRundownProtection(&g_Nv.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nv.Self = deviceObject;

    /* AHCI mode with a port multiplier, one command, then a drive arriving on hotplug. */
    (VOID)NvDetermineMode(&g_Nv, NvModeAhci);
    (VOID)NvAddPort(&g_Nv, 2, &portIndex);   /* two drives behind a multiplier */
    (VOID)NvSubmitCommand(&g_Nv, portIndex);
    NvOnHotplug(&g_Nv, portIndex, FALSE);
    NvOnHotplug(&g_Nv, portIndex, TRUE);

    (VOID)g_ProductName;
    (VOID)g_Copyright;
    (VOID)g_BuildStamp;
    (VOID)g_ImageName;

    /* The nForce registers, the proprietary modes and the handover to nvraid are GAPs: NVIDIA never published this interface and there
     * are no public symbols, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NvPassThrough;
    return STATUS_SUCCESS;
}