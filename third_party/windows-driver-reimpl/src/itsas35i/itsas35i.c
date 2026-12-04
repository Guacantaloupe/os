/*
 * itsas35i.c — Clean-room C reimplementation of Avago's ItSas35i.sys
 *                ("Avago SAS Gen3.5 Driver (StorPort)", 183 KB, 2.61.29.80)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Avago SAS Gen3.5 Driver (StorPort)", vendor Avago Technologies, version 2.61.29.80, and a build string that
 *    reads "Windows (R) Win 7 DDK driver" at version 10.0.10011.16384. Only storport and ntoskrnl are imported.
 * 2. That build string is a fossil of the build environment: 10011 is an early Windows 10 build from 2015, so the driver was compiled with the
 *    Windows 10 WDK while the project's default comment still said "Win 7 DDK driver". Driver infrastructure tends to go years without being
 *    tidied - the third kind of development trace in this project, after differing internal names and misspellings.
 * 3. This is the middle link of a second acquisition chain. LSI became Avago in 2014 and Avago became Broadcom in 2016, so Avago existed for
 *    two years - and this driver is signed by it. Adaptec to PMC-Sierra to Microsemi is the other chain, and both leave their middle links in
 *    driver metadata. Two companies, one window (2014-2016), parallel records.
 * 4. IT versus IR is why this driver exists. LSI's controllers run either Integrated RAID firmware, hidden behind megasas35i or percsas3i, or
 *    Initiator Target firmware which passes every physical drive straight through. Software RAID - Storage Spaces - needs the drives visible,
 *    so IT mode plus Storage Spaces is the usual combination for software-defined storage. The same split exists at Microsemi as SmartRAID
 *    versus SmartHBA, so this project now has three storage layers with their drivers: hardware RAID, pass-through, and software RAID.
 * 5. The architectural value of pass-through is that it requires the controller to stay honest: no hidden drives, no altered capacities. That
 *    puts it in deliberate contrast with this project's translating drivers - 3ware, MRxDAV, P9Rdr - which all change semantics. And the
 *    pass-through driver is simpler, precisely because it assumes nothing.
 * 6. Gen3.5 is worth noting as a vendor label rather than a standard: 12 Gb/s plus a set of enhancements, marketed as a generation, in the same
 *    spirit as SmartSAMD's PQI.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The SAS35xx register interface.
 *  - SAS protocol implementation.
 *  - Pass-through configuration.
 *  - The Storage Spaces interface.
 *  - Interrupt handling.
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

#define IT_POOL_TAG 0x73357469u   /* 'it5s' */
#define IT_MAX_DRIVES 8

/* Observed strings. */
static const WCHAR g_MiniportName[] = L"ScsiMiniPort";
static const WCHAR g_VendorName[] = L"Avago Technologies";
static const WCHAR g_ProductName[] = L"Avago SAS Gen3.5 Driver (StorPort)";
static const WCHAR g_BuildString[] = L"ItSas35i-2.61.29.80 (Windows 10 x64)";
static const WCHAR g_WdkTemplate[] = L"Windows (R) Win 7 DDK driver";      /* stale template text, not reality */
static const WCHAR g_WdkVersion[] = L"10.0.10011.16384";                   /* an early 2015 Windows 10 build */

/* Which firmware the controller is running; the same silicon either hides drives or passes them through. */
typedef enum _IT_FIRMWARE {
    ItFirmwareIr = 0,               /* integrated RAID: drives hidden behind volumes */
    ItFirmwareIt                    /* initiator target: every drive visible */
} IT_FIRMWARE;

typedef struct _IT_DRIVE {
    ULONG       DriveIndex;
    ULONG64     SasAddress;
    ULONG64     CapacityBytes;
    ULONG       LinkSpeedMbps;      /* 12000 for Gen3 */
    ULONG       Commands;
    BOOLEAN     Visible;            /* in IT mode, always true */
} IT_DRIVE, *PIT_DRIVE;

typedef struct _IT_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    IT_DRIVE        Drives[IT_MAX_DRIVES];
    ULONG           DriveCount;
    IT_FIRMWARE     Firmware;
    ULONG           PassthroughCommands;
    ULONG           HiddenDrives;   /* counted, because in IR mode they simply do not exist to us */
    BOOLEAN         HbaMode;
    EX_RUNDOWN_REF  Rundown;
} IT_STATE, *PIT_STATE;

static IT_STATE g_It;

/* ------------------------------------------------------------------ */
/* Firmware                                                          */
/* ------------------------------------------------------------------ */

/*
 * IT firmware assumes nothing and changes nothing: every drive appears with its real capacity and no volume sits in between. That is what
 * software RAID requires, and it is why this driver is simpler than the RAID ones - there is nothing to simulate.
 * GAP: reading the controller's firmware mode.
 */
static NTSTATUS
ItDetectFirmware(_Inout_ PIT_STATE State, _In_ BOOLEAN RaidVolumesPresent)
{
    if (RaidVolumesPresent) {
        /* IR firmware: this driver can still drive the card, but the drives are not ours to see. */
        State->Firmware = ItFirmwareIr;
        State->HbaMode = FALSE;
        return STATUS_UNSUCCESSFUL;
    }
    State->Firmware = ItFirmwareIt;
    State->HbaMode = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Drives                                                            */
/* ------------------------------------------------------------------ */

static NTSTATUS
ItAddDrive(_Inout_ PIT_STATE State, _In_ ULONG64 SasAddress, _In_ ULONG64 CapacityBytes,
           _In_ ULONG LinkSpeedMbps, _Out_ PULONG DriveIndex)
{
    KIRQL irql;
    PIT_DRIVE drive;

    if (CapacityBytes == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DriveCount >= IT_MAX_DRIVES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    drive = &State->Drives[State->DriveCount++];
    RtlZeroMemory(drive, sizeof(*drive));
    drive->DriveIndex = State->DriveCount;
    drive->SasAddress = SasAddress;
    drive->CapacityBytes = CapacityBytes;
    drive->LinkSpeedMbps = LinkSpeedMbps;
    /* In IT mode nothing is hidden, which is the whole point. */
    drive->Visible = State->HbaMode;
    KeReleaseSpinLock(&State->Lock, irql);

    *DriveIndex = drive->DriveIndex;
    (VOID)g_MiniportName;
    (VOID)g_VendorName;
    (VOID)g_ProductName;
    (VOID)g_BuildString;
    (VOID)g_WdkTemplate;
    (VOID)g_WdkVersion;
    return STATUS_SUCCESS;
}

static NTSTATUS
ItSubmitCommand(_Inout_ PIT_STATE State, _In_ ULONG DriveIndex, _In_ ULONG CdbLength)
{
    ULONG i;

    if (CdbLength == 0 || CdbLength > 16) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->DriveCount; i++) {
        PIT_DRIVE drive = &State->Drives[i];

        if (drive->DriveIndex != DriveIndex) {
            continue;
        }
        if (!drive->Visible) {
            /* IR firmware hid it: this driver has no way to reach it. */
            State->HiddenDrives++;
            return STATUS_DEVICE_NOT_CONNECTED;
        }
        drive->Commands++;
        State->PassthroughCommands++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static ULONG
ItCountVisibleDrives(_Inout_ PIT_STATE State)
{
    ULONG i;
    ULONG visible = 0;

    for (i = 0; i < State->DriveCount; i++) {
        if (State->Drives[i].Visible) {
            visible++;
        }
    }
    return visible;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
ItPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG driveIndex = 0;
    UCHAR cdb[16];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_It, sizeof(g_It));
    KeInitializeSpinLock(&g_It.Lock);
    ExInitializeRundownProtection(&g_It.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_It.Self = deviceObject;

    /* IT firmware: one 12 Gb/s drive visible and one command passed straight through. */
    (VOID)ItDetectFirmware(&g_It, FALSE);
    (VOID)ItAddDrive(&g_It, 0x5000C50000000001ULL, 2ULL * 1024 * 1024 * 1024 * 1024,
                     12000, &driveIndex);
    RtlZeroMemory(cdb, sizeof(cdb));
    cdb[0] = 0x28;                      /* READ(10), forwarded untouched */
    (VOID)ItSubmitCommand(&g_It, driveIndex, 10);
    (VOID)ItCountVisibleDrives(&g_It);

    /* The SAS35xx registers, the SAS protocol and the Storage Spaces interface are GAPs: Broadcom never published this register interface and
     * there are no public symbols, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = ItPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ItPassThrough;
    return STATUS_SUCCESS;
}