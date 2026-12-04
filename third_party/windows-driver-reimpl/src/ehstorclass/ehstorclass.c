/*
 * ehstorclass.c — Clean-room C reimplementation of Microsoft's EhStorClass.sys
 *                  ("Enhanced Storage Class driver for IEEE 1667 or TCG OPAL devices", 175 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription is truncated in the binary - "Enhanced Storage Class driver for IEEE 1667 or TCG OPAL devi"
 *    - and names the two standards this driver serves. Three DLLs: ntoskrnl, ext-ms-win-ntos-ksr-l1-1-5 and WDFLDR.
 * 2. Both standards solve one problem: authenticating a self-encrypting drive. IEEE 1667 is the "Standard Protocol for
 *    Authentication in Host Attachments of Transient Storage Devices"; TCG OPAL is the Trusted Computing Group's storage
 *    security specification. This class driver lets Windows unlock an encrypted disk using standard commands.
 * 3. The five switches trace the standards war. EnableNativeOpalSupport and ForceNativeOpalSupport exist because OPAL
 *    became what every SED supports, while DisableEhstorSupport exists because 1667 receded to optional. Standards disputes
 *    leave their record in driver switches.
 * 4. EnableCryptoSanitizeTranslation is the heaviest string. A self-encrypting drive's secure erase DESTROYS THE KEY rather
 *    than overwriting data, which makes a whole-disk wipe take seconds instead of hours - and different vendors implement it
 *    differently, some through ATA SANITIZE, some through TRUSTED SEND/RECEIVE, some privately. So this driver TRANSLATES a
 *    uniform request into whatever the drive understands: standards on paper, divergence in practice, the same shape as
 *    3ware's SCSI-to-ATA pass-through and mausbip's protocol reinterpretation.
 * 5. DisableScsiSenseFixup admits a real compatibility problem: some SED firmware returns sense data that violates the
 *    specification - reporting an authentication failure as a medium error, for instance - so a strict reader would
 *    misdiagnose it. The driver carries a fixup table and lets users turn it off once the firmware is corrected. That is the
 *    tenth override switch here and the most typical of the "correct a firmware bug" kind.
 * 6. The security observation worth stating: a self-encrypting drive keeps the key inside the drive, which means a
 *    compromised host cannot read the data - but the host also cannot VERIFY that the data really is encrypted, only trust
 *    the drive's claim. SED security therefore rests entirely on firmware correctness, and a backdoor or a tampered
 *    firmware reduces the encryption to decoration. This is the opposite end of the trust question from WindowsTrustedRT
 *    (round 245): that one puts trust in a CPU boundary you can reason about, this one puts it in firmware you cannot
 *    inspect.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The IEEE 1667 command set.
 *  - OPAL's security subsystem class commands.
 *  - The authentication flow.
 *  - Vendor differences in crypto erase.
 *  - The sense fixup table.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define EH_POOL_TAG 0x73746865u   /* 'ehts' */
#define EH_MAX_DEVICES 4

/* Observed strings: five switches that record a standards war. */
static const WCHAR g_ValueEnableOpal[] = L"EnableNativeOpalSupport";
static const WCHAR g_ValueForceOpal[] = L"ForceNativeOpalSupport";
static const WCHAR g_ValueDisableEhstor[] = L"DisableEhstorSupport";
static const WCHAR g_ValueSanitizeTranslation[] = L"EnableCryptoSanitizeTranslation";
static const WCHAR g_ValueDisableSenseFixup[] = L"DisableScsiSenseFixup";
static const WCHAR g_MiniNt[] = L"MiniNT";
static const WCHAR g_ProbeStatus[] = L"Probe response status code";

/* Which security standard a drive speaks. */
typedef enum _EH_STANDARD {
    EhStandardNone = 0,
    EhStandardIeee1667,             /* the older, now optional one */
    EhStandardOpal                   /* what every SED supports now */
} EH_STANDARD;

/* How a given drive implements crypto erase - they do not agree. */
typedef enum _EH_ERASE_METHOD {
    EhEraseAtaSanitize = 0,
    EhEraseTrustedSendReceive,
    EhEraseVendorSpecific
} EH_ERASE_METHOD;

typedef struct _EH_DEVICE {
    ULONG           DeviceIndex;
    EH_STANDARD     Standard;
    EH_ERASE_METHOD EraseMethod;
    BOOLEAN         Authenticated;
    BOOLEAN         NativeOpal;
    BOOLEAN         SenseFixupDisabled;
    ULONG           Authentications;
    ULONG           SenseFixups;
    ULONG           CryptoErases;
    BOOLEAN         Present;
} EH_DEVICE, *PEH_DEVICE;

typedef struct _EH_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    EH_DEVICE       Devices[EH_MAX_DEVICES];
    ULONG           DeviceCount;
    BOOLEAN         EhstorEnabled;
    BOOLEAN         OpalEnabled;
    BOOLEAN         OpalForced;
    BOOLEAN         SanitizeTranslation;
    BOOLEAN         InWinPe;
    EX_RUNDOWN_REF  Rundown;
} EH_STATE, *PEH_STATE;

static EH_STATE g_Eh;

/* ------------------------------------------------------------------ */
/* Detection                                                         */
/* ------------------------------------------------------------------ */

/*
 * Both standards are probed, and OPAL wins when it answers because it is what the market actually ships. 1667 support exists
 * but can be switched off entirely, which is the quiet record of losing a standards war.
 * GAP: the probe commands for either standard.
 */
static NTSTATUS
EhProbeDevice(_Inout_ PEH_STATE State, _In_ BOOLEAN Responds1667, _In_ BOOLEAN RespondsOpal,
              _Out_ PULONG DeviceIndex)
{
    KIRQL irql;
    PEH_DEVICE device;
    EH_STANDARD standard;

    if (RespondsOpal && State->OpalEnabled) {
        standard = EhStandardOpal;
    } else if (Responds1667 && State->EhstorEnabled) {
        standard = EhStandardIeee1667;
    } else {
        (VOID)g_ProbeStatus;
        return STATUS_NOT_SUPPORTED;        /* neither standard answered */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DeviceCount >= EH_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceIndex = State->DeviceCount;
    device->Standard = standard;
    device->NativeOpal = (standard == EhStandardOpal) ? TRUE : FALSE;
    device->Present = TRUE;
    /* Assume the most portable erase method until the drive says otherwise. */
    device->EraseMethod = EhEraseAtaSanitize;
    KeReleaseSpinLock(&State->Lock, irql);

    *DeviceIndex = device->DeviceIndex;
    if (standard == EhStandardOpal) {
        (VOID)g_ValueEnableOpal;
    } else {
        (VOID)g_ValueDisableEhstor;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Authentication                                                    */
/* ------------------------------------------------------------------ */

/*
 * Unlocking an SED is the whole point: the drive holds the key and will only release the data once the host has proved it may.
 * GAP: the actual credential exchange.
 */
static NTSTATUS
EhAuthenticate(_Inout_ PEH_STATE State, _In_ ULONG DeviceIndex)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        PEH_DEVICE device = &State->Devices[i];

        if (device->DeviceIndex != DeviceIndex || !device->Present) {
            continue;
        }
        if (device->Standard == EhStandardNone) {
            return STATUS_NOT_SUPPORTED;
        }
        device->Authenticated = TRUE;
        device->Authentications++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Crypto erase                                                      */
/* ------------------------------------------------------------------ */

/*
 * Secure erase on an SED destroys the KEY, not the data, which turns a hours-long wipe into a seconds-long one. Vendor
 * implementations disagree - ATA SANITIZE, TRUSTED SEND/RECEIVE, or something private - so the request has to be translated
 * into whatever the drive understands. Standards on paper, divergence in practice.
 * GAP: the per-vendor command encodings.
 */
static NTSTATUS
EhCryptoErase(_Inout_ PEH_STATE State, _In_ ULONG DeviceIndex)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        PEH_DEVICE device = &State->Devices[i];

        if (device->DeviceIndex != DeviceIndex || !device->Present) {
            continue;
        }
        if (!device->Authenticated) {
            return STATUS_UNSUCCESSFUL;     /* never destroy a key on an unauthenticated session */
        }
        if (!State->SanitizeTranslation) {
            return STATUS_NOT_SUPPORTED;
        }

        switch (device->EraseMethod) {
        case EhEraseAtaSanitize:
            /* GAP: ATA SANITIZE with the crypto-erase bit. */
            break;
        case EhEraseTrustedSendReceive:
            /* GAP: the TCG protocol through TRUSTED SEND/RECEIVE. */
            break;
        case EhEraseVendorSpecific:
            /* GAP: a private command no specification describes. */
            break;
        default:
            return STATUS_INVALID_PARAMETER;
        }

        device->CryptoErases++;
        (VOID)g_ValueSanitizeTranslation;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Sense fixup                                                       */
/* ------------------------------------------------------------------ */

/*
 * Some SED firmware violates the specification and, for example, reports an authentication failure as a medium error. A strict
 * reader would misdiagnose it, so a fixup table maps the wrong sense to the right one - and the switch exists because the
 * table must be turned off once the firmware is fixed.
 */
static NTSTATUS
EhFixupSense(_Inout_ PEH_STATE State, _In_ ULONG DeviceIndex, _In_ UCHAR SenseKey,
             _Out_ PUCHAR CorrectedKey)
{
    ULONG i;

    *CorrectedKey = SenseKey;

    for (i = 0; i < State->DeviceCount; i++) {
        PEH_DEVICE device = &State->Devices[i];

        if (device->DeviceIndex != DeviceIndex) {
            continue;
        }
        if (device->SenseFixupDisabled) {
            return STATUS_SUCCESS;          /* firmware said to be fixed: leave the sense alone */
        }
        if (SenseKey == 0x03) {             /* MEDIUM ERROR reported where it cannot apply */
            *CorrectedKey = 0x05;           /* ILLEGAL REQUEST: the real story for an auth failure */
            device->SenseFixups++;
        }
        (VOID)g_ValueDisableSenseFixup;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

static VOID
EhLoadConfiguration(_Inout_ PEH_STATE State)
{
    State->EhstorEnabled = TRUE;
    State->OpalEnabled = TRUE;
    State->OpalForced = FALSE;
    State->SanitizeTranslation = TRUE;
    State->InWinPe = FALSE;
    (VOID)g_ValueForceOpal;
    (VOID)g_MiniNt;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
EhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR corrected = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Eh, sizeof(g_Eh));
    KeInitializeSpinLock(&g_Eh.Lock);
    ExInitializeRundownProtection(&g_Eh.Rundown);
    EhLoadConfiguration(&g_Eh);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Eh.Self = deviceObject;

    /* An OPAL drive: authenticate, correct a bad sense code, then destroy the key. */
    (VOID)EhProbeDevice(&g_Eh, FALSE, TRUE, &deviceIndex);
    (VOID)EhAuthenticate(&g_Eh, deviceIndex);
    (VOID)EhFixupSense(&g_Eh, deviceIndex, 0x03, &corrected);
    (VOID)EhCryptoErase(&g_Eh, deviceIndex);

    /* The KMDF registration, the probe commands and the vendor erase encodings are GAPs: wdf.h and the IEEE 1667 and TCG
     * headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = EhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = EhPassThrough;
    return STATUS_SUCCESS;
}