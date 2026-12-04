/*
 * vdrvroot.c — Clean-room C reimplementation of Microsoft's vdrvroot.sys
 *               ("Virtual Drive Root Enumerator", 121 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Virtual Drive Root Enumerator"; two DLLs - ntoskrnl and WDFLDR.
 * 2. "Root Enumerator" means it plays the root node of a BUS: it invents a fictional VHD bus (the string is literally
 *    "VHD Bus 0") and enumerates child devices on it. That is what makes a mounted VHD appear as a disk - vhdmp parses
 *    the file, asks this driver for a slot, and the storage stack then sees a new disk, a partition manager reads its
 *    partitions and a volume mounts.
 * 3. It needs a fictional parent because PnP is strict about the device tree: every device but the root has a parent,
 *    and a VHD appears from nowhere. This is the third fictional bus in this project, after swenum for software
 *    devices and umbus for user-mode drivers to create devices on.
 * 4. The two interface guids differ by one word: MsVhdHba and MsCompatibleVhdHba, a native interface and a
 *    compatibility one for older or third-party VHD tools. "HBA" is the telling part - a host bus adapter - because a
 *    VHD is exposed as a virtual SCSI adapter, which puts this in the same tradition as the storport miniports: use a
 *    standard storage protocol to expose virtual media.
 * 5. Reading FsDepends is not incidental. That driver tracks volume dependencies - which volume depends on which -
 *    and a VHD must not be removed while a volume on it is still in use, or a live disk is yanked out from under its
 *    file system. EnableVhdopDriver is one more feature switch, a pattern this project has seen from usbflags all the
 *    way to the Rtl*Feature* family.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The child device creation path.
 *  - The two interfaces' methods.
 *  - When the dependency check runs.
 *  - The interface to vhdmp.
 *  - What Vhdop actually means.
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
#ifndef STATUS_DEVICE_BUSY
#define STATUS_DEVICE_BUSY ((NTSTATUS)0xC00000A1L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define VR_POOL_TAG 0x76647672u   /* 'rvdr' */
#define VR_MAX_CHILDREN 4

/* Observed strings. */
static const WCHAR g_BusName[] = L"VHD Bus 0";
static const WCHAR g_InterfaceNative[] = L"{8e7bd593-6e6c-4c52-86a6-77175494dd8e}\\MsVhdHba";
static const WCHAR g_InterfaceCompat[] = L"{8e7bd593-6e6c-4c52-86a6-77175494dd8e}\\MsCompatibleVhdHba";
static const WCHAR g_FsDependsKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\FsDepends";
static const WCHAR g_ValueEnableVhdop[] = L"EnableVhdopDriver";

/* The PnP state of a child, which the enumerator has to track because it owns the arrivals and removals. */
typedef enum _VR_CHILD_STATE {
    VrChildAbsent = 0,
    VrChildStarted,
    VrChildSurpriseRemoved           /* the file disappeared under us */
} VR_CHILD_STATE;

/* One mounted VHD, as a child of the fictional bus. */
typedef struct _VR_CHILD {
    ULONG           ChildId;
    ULONG           SlotNumber;
    VR_CHILD_STATE  State;
    UCHAR           VhdFileName[64];
    BOOLEAN         InUse;           /* a volume on it is mounted */
    ULONG           StartCount;
    ULONG           Removals;
} VR_CHILD, *PVR_CHILD;

typedef struct _VR_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VR_CHILD        Children[VR_MAX_CHILDREN];
    ULONG           ChildCount;
    ULONG           NextSlot;
    ULONG           Arrivals;
    ULONG           RefusedRemovals;  /* still in use */
    BOOLEAN         NativeInterface;
    BOOLEAN         CompatInterface;
    BOOLEAN         VhdopEnabled;
    EX_RUNDOWN_REF  Rundown;
} VR_STATE, *PVR_STATE;

static VR_STATE g_Vr;

/* ------------------------------------------------------------------ */
/* Children                                                          */
/* ------------------------------------------------------------------ */

/*
 * Creating a child is how a VHD becomes a device. The enumerator must produce a PDO with an id the storage stack
 * recognises, or the disk never appears and the mount silently does nothing.
 * GAP: the PDO creation and the report to the PnP manager.
 */
static NTSTATUS
VrCreateChild(_Inout_ PVR_STATE State, _In_ PCWSTR VhdFileName, _Out_ PULONG ChildId)
{
    KIRQL irql;
    PVR_CHILD child;
    ULONG i;

    if (VhdFileName == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ChildCount >= VR_MAX_CHILDREN) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    child = &State->Children[State->ChildCount++];
    RtlZeroMemory(child, sizeof(*child));
    child->ChildId = State->ChildCount;
    child->SlotNumber = ++State->NextSlot;
    child->State = VrChildStarted;
    for (i = 0; i < 63 && VhdFileName[i] != L'\0'; i++) {
        child->VhdFileName[i] = (UCHAR)VhdFileName[i];      /* GAP: real path storage is UTF-16 */
    }
    child->StartCount++;
    State->Arrivals++;
    KeReleaseSpinLock(&State->Lock, irql);

    *ChildId = child->ChildId;
    (VOID)g_BusName;
    (VOID)g_InterfaceNative;
    (VOID)g_InterfaceCompat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Removal                                                           */
/* ------------------------------------------------------------------ */

/*
 * The dependency check is why FsDepends is consulted: removing a VHD whose volume is mounted destroys a live file
 * system. The safe answer to "may I remove this" while it is in use is no, not "probably".
 */
static NTSTATUS
VrRemoveChild(_Inout_ PVR_STATE State, _In_ ULONG ChildId)
{
    ULONG i;

    for (i = 0; i < State->ChildCount; i++) {
        PVR_CHILD child = &State->Children[i];

        if (child->ChildId != ChildId) {
            continue;
        }
        if (child->InUse) {
            State->RefusedRemovals++;
            (VOID)g_FsDependsKey;
            return STATUS_DEVICE_BUSY;      /* a volume still depends on it */
        }
        child->State = VrChildAbsent;
        child->Removals++;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/*
 * A surprise removal is different from an ordered one: the backing file vanished, so the child cannot be shut down
 * gracefully and the volumes above it have already lost their medium.
 */
static NTSTATUS
VrSurpriseRemove(_Inout_ PVR_STATE State, _In_ ULONG ChildId)
{
    ULONG i;

    for (i = 0; i < State->ChildCount; i++) {
        if (State->Children[i].ChildId != ChildId) {
            continue;
        }
        State->Children[i].State = VrChildSurpriseRemoved;
        State->Children[i].Removals++;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

static VOID
VrMarkInUse(_Inout_ PVR_STATE State, _In_ ULONG ChildId, _In_ BOOLEAN InUse)
{
    ULONG i;

    for (i = 0; i < State->ChildCount; i++) {
        if (State->Children[i].ChildId == ChildId) {
            State->Children[i].InUse = InUse;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Interfaces                                                        */
/* ------------------------------------------------------------------ */

/*
 * Two interfaces, one native and one compatible. The compatible one exists because third-party VHD tools were written
 * against the older contract and cannot be told to change.
 */
static NTSTATUS
VrRegisterInterfaces(_Inout_ PVR_STATE State, _In_ BOOLEAN IncludeCompat)
{
    State->NativeInterface = TRUE;
    State->CompatInterface = IncludeCompat;
    State->VhdopEnabled = TRUE;
    (VOID)g_ValueEnableVhdop;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VrPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG childId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vr, sizeof(g_Vr));
    KeInitializeSpinLock(&g_Vr.Lock);
    ExInitializeRundownProtection(&g_Vr.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vr.Self = deviceObject;

    (VOID)VrRegisterInterfaces(&g_Vr, TRUE);

    /* A mounted VHD whose removal is refused while a volume uses it, then allowed once released. */
    (VOID)VrCreateChild(&g_Vr, L"\\??\\C:\\images\\test.vhdx", &childId);
    VrMarkInUse(&g_Vr, childId, TRUE);
    (VOID)VrRemoveChild(&g_Vr, childId);
    VrMarkInUse(&g_Vr, childId, FALSE);
    (VOID)VrRemoveChild(&g_Vr, childId);
    (VOID)VrSurpriseRemove(&g_Vr, childId);   /* the backing file vanished */

    /* The KMDF registration and the PDO creation are GAPs: wdf.h and the PnP headers are not in this header set, so
     * they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VrPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VrPassThrough;
    return STATUS_SUCCESS;
}