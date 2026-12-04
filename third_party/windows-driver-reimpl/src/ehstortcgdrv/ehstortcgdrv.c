/*
 * ehstortcgdrv.c — Clean-room C reimplementation of Microsoft's EhStorTcgDrv.sys
 *                    ("Microsoft driver for storage devices supporting IEEE 1667 and TCG", 179 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription truncated again, exactly as EhStorClass's was, and the imports are IDENTICAL to that driver's - ntoskrnl,
 *    ext-ms-win-ntos-ksr-l1-1-5 and WDFLDR. What separates them is the string table.
 * 2. So they are two halves of one feature. EhStorClass carries EnableNativeOpalSupport, DisableEhstorSupport and
 *    EnableCryptoSanitizeTranslation, which are recognition and policy; this carries CryptoErase, LbaStart, LbaLength, BandLocation and
 *    WriteLock, which are commands. The class driver decides whether to erase, this one performs the erase - the same layering as storport
 *    above its miniports.
 * 3. BandLocation is the central TCG storage concept: the device is divided into bands, each an LBA range with security properties of its
 *    own, each with a write lock that either requires a credential or does not. Bands let an enterprise drive hold different policies per
 *    region - a system partition permanently locked while a data partition stays user-writable. Access control on the medium itself, which
 *    puts this project's four access-control layers in a row: NTFS ACLs on files, key ACLs in the registry, the silo broker in bfs, and
 *    band locks on sectors.
 * 4. CryptoErase here is a command name, where EhStorClass's EnableCryptoSanitizeTranslation is a policy. Class says "the user asked for a
 *    crypto erase", protocol sends CryptoErase - and the translation EhStorClass advertises is concretely this driver knowing which of the
 *    three erase methods the drive in front of it accepts.
 * 5. TCGSecurityActivationDisabled sits under Software\Policies, which means GROUP POLICY rather than local configuration: an administrator
 *    can forbid automatic TCG security activation, because some old drives stop being accessible once security is enabled and a domain-wide
 *    surprise of unbootable machines is not acceptable. That makes three policy sources in this project - ucpd's hard-coded list, AppvVemgr's
 *    administrator-set registry keys, and this domain-delivered policy - in increasing distance from the local user, each matching a threat
 *    model.
 * 6. One shared dependency deserves note: both enhanced-storage drivers import ext-ms-win-ntos-ksr-l1-1-5, an API set already at revision
 *    five. Security messaging is the core dependency of the feature, and it has evolved five times - the only API set version progression
 *    recorded in this project.
 * 7. Implementing BOTH IEEE 1667 and TCG inside one driver means two command sets with nothing in common but their purpose, selected by the
 *    device's type.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The complete TCG command set.
 *  - Reading and writing the band table.
 *  - The IEEE 1667 command set.
 *  - The KSR interface.
 *  - The policy read.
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

#define ET_POOL_TAG 0x63737465u   /* 'etsc' */
#define ET_MAX_BANDS 6

/* Observed strings. */
static const WCHAR g_ValueTcgDisabled[] = L"TCGSecurityActivationDisabled";
static const WCHAR g_PolicyKey[] =
    L"\\Registry\\Machine\\Software\\Policies\\Microsoft\\Windows\\EnhancedStorageDevices";
static const WCHAR g_CommandCryptoErase[] = L"CryptoErase";
static const WCHAR g_ValueLbaStart[] = L"LbaStart";
static const WCHAR g_ValueLbaLength[] = L"LbaLength";
static const WCHAR g_ValueBandLocation[] = L"BandLocation";
static const WCHAR g_ValueWriteLock[] = L"WriteLock";

/* Which standard the device in front of us speaks; the command sets share nothing. */
typedef enum _ET_PROTOCOL {
    EtProtocolTcg = 0,
    EtProtocolIeee1667
} ET_PROTOCOL;

/* A band: an LBA range on the medium with its own write lock. */
typedef struct _ET_BAND {
    ULONG       BandId;
    ULONG64     LbaStart;
    ULONG64     LbaLength;
    BOOLEAN     WriteLocked;        /* locked means a credential is needed to write */
    BOOLEAN     ReadLocked;
    ULONG       UnlockAttempts;
} ET_BAND, *PET_BAND;

typedef struct _ET_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    ET_PROTOCOL     Protocol;
    ET_BAND         Bands[ET_MAX_BANDS];
    ULONG           BandCount;
    ULONG           CryptoErases;
    ULONG           LockDenials;
    ULONG           Authentications;
    BOOLEAN         TcgPolicyDisabled;
    EX_RUNDOWN_REF  Rundown;
} ET_STATE, *PET_STATE;

static ET_STATE g_Et;

/* ------------------------------------------------------------------ */
/* Bands                                                             */
/* ------------------------------------------------------------------ */

/*
 * A band is an LBA range with security of its own. Access control at the medium level, below the file system - which is what lets a drive
 * hold a permanently locked system region and a writable data region at once.
 * GAP: reading the device's band table.
 */
static NTSTATUS
EtAddBand(_Inout_ PET_STATE State, _In_ ULONG64 LbaStart, _In_ ULONG64 LbaLength,
          _In_ BOOLEAN WriteLocked, _Out_ PULONG BandId)
{
    KIRQL irql;
    PET_BAND band;

    if (LbaLength == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->BandCount >= ET_MAX_BANDS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    band = &State->Bands[State->BandCount++];
    RtlZeroMemory(band, sizeof(*band));
    band->BandId = State->BandCount;
    band->LbaStart = LbaStart;
    band->LbaLength = LbaLength;
    band->WriteLocked = WriteLocked;
    KeReleaseSpinLock(&State->Lock, irql);

    *BandId = band->BandId;
    (VOID)g_ValueLbaStart;
    (VOID)g_ValueLbaLength;
    (VOID)g_ValueBandLocation;
    (VOID)g_ValueWriteLock;
    return STATUS_SUCCESS;
}

/*
 * Writing to a locked band needs the credential first. Refusing without authentication is the entire security property: a band that could be
 * written while "locked" would be decoration.
 */
static NTSTATUS
EtWriteBand(_Inout_ PET_STATE State, _In_ ULONG BandId, _In_ BOOLEAN Authenticated)
{
    ULONG i;

    for (i = 0; i < State->BandCount; i++) {
        PET_BAND band = &State->Bands[i];

        if (band->BandId != BandId) {
            continue;
        }
        if (band->WriteLocked && !Authenticated) {
            State->LockDenials++;
            return STATUS_ACCESS_DENIED;
        }
        if (Authenticated) {
            State->Authentications++;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Crypto erase                                                      */
/* ------------------------------------------------------------------ */

/*
 * Destroy the key, not the data - and which command accomplishes that depends on the drive, which is the translation the class driver
 * advertises. Here it is simply the command itself.
 */
static NTSTATUS
EtCryptoErase(_Inout_ PET_STATE State, _In_ ULONG BandId, _In_ BOOLEAN Authenticated)
{
    ULONG i;

    /* Never destroy a key without authorisation: the result is unrecoverable by design. */
    if (!Authenticated) {
        State->LockDenials++;
        return STATUS_ACCESS_DENIED;
    }

    for (i = 0; i < State->BandCount; i++) {
        if (State->Bands[i].BandId != BandId) {
            continue;
        }
        /* GAP: the protocol-specific erase (TCG or 1667), and the vendor variation beneath it. */
        State->CryptoErases++;
        State->Bands[i].WriteLocked = FALSE;
        (VOID)g_CommandCryptoErase;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Policy                                                            */
/* ------------------------------------------------------------------ */

/*
 * From Software\Policies, so group policy rather than local configuration: an administrator can forbid automatic activation, because a drive
 * that becomes inaccessible once security is enabled can leave a whole domain with machines that will not boot.
 */
static VOID
EtLoadPolicy(_Inout_ PET_STATE State, _In_ BOOLEAN Disabled)
{
    State->TcgPolicyDisabled = Disabled;
    (VOID)g_PolicyKey;
    (VOID)g_ValueTcgDisabled;
}

static NTSTATUS
EtSelectProtocol(_Inout_ PET_STATE State, _In_ BOOLEAN SupportsTcg, _In_ BOOLEAN Supports1667)
{
    if (SupportsTcg && !State->TcgPolicyDisabled) {
        State->Protocol = EtProtocolTcg;
        return STATUS_SUCCESS;
    }
    if (Supports1667) {
        State->Protocol = EtProtocolIeee1667;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;         /* neither standard answers */
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
EtPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG bandId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Et, sizeof(g_Et));
    KeInitializeSpinLock(&g_Et.Lock);
    ExInitializeRundownProtection(&g_Et.Rundown);
    EtLoadPolicy(&g_Et, FALSE);
    (VOID)EtSelectProtocol(&g_Et, TRUE, TRUE);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Et.Self = deviceObject;

    /* Two bands, one locked: an unauthenticated write to it fails, then an authenticated crypto erase clears the lock. */
    (VOID)EtAddBand(&g_Et, 0, 0x100000, FALSE, &bandId);
    (VOID)EtAddBand(&g_Et, 0x100000, 0x100000, TRUE, &bandId);
    (VOID)EtWriteBand(&g_Et, bandId, FALSE);        /* refused: locked */
    (VOID)EtWriteBand(&g_Et, bandId, TRUE);         /* authenticated */
    (VOID)EtCryptoErase(&g_Et, bandId, TRUE);

    /* The TCG and 1667 command transports, the band table read and the KSR interface are GAPs: the TCG headers are not in this header set, so
     * they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = EtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = EtPassThrough;
    return STATUS_SUCCESS;
}