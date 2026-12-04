/*
 * bthhfenum.c — Clean-room C reimplementation of Microsoft's BthHFEnum.sys
 *                 ("Bluetooth Hands-Free Audio and Call Control HID Enumerator", 208 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Bluetooth Hands-Free Audio and Call Control HID Enumerator"; six DLLs - ntoskrnl, HAL, btampm.sys, WppRecorder,
 *    ksecdd.sys and WDFLDR. Two of those imports are surprising for an audio device and are the interesting part.
 * 2. HFP is Bluetooth's hands-free profile, and to Windows a headset must appear as TWO devices: an audio device for sound and a HID device for
 *    the answer, hang-up and volume buttons. This driver is the enumerator that splits one Bluetooth connection into both, which is the same
 *    translation trick as bthpan making a NIC and bthmodem making a COM port - four translators in the Bluetooth family now.
 * 3. ksecdd is the most unexpected import in this project for a while. A headset needs cryptography because pairing produces link keys that
 *    must be stored securely, and ksecdd is the kernel's key service. Note that hidbth, already done here, also imports ksecdd - so link key
 *    management is a shared need of both the HID and audio paths, not a quirk of one.
 * 4. btampm is the Bluetooth AMP manager, which handles Alternate MAC/PHY: Bluetooth 3.0+HS carries data over 802.11 while Bluetooth keeps
 *    control. HFP itself needs only tens of kilobits, so AMP is not required for it - importing the manager is groundwork for the same device
 *    stack handling A2DP, i.e. a dependency kept for the case where the fast path exists.
 * 5. RolePreference shows that HFP roles are negotiated rather than fixed: one side is the Audio Gateway providing the call and the other the
 *    Hands-Free device, and a preference is only that, because the peer has a preference too and two Audio Gateways negotiate to nothing.
 * 6. The architectural point is device splitting. One physical headset becomes audio plus HID because those are two unrelated classes -
 *    audio goes through portcls while HID goes through hidclass - and merging them would mean teaching one class driver about the other.
 *    Splitting with an enumerator is what usbccgp does for composite USB devices and what acpi does for multi-function ACPI nodes. A device in
 *    Windows is a set of functions, not a mirror of hardware.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The HFP AT command set.
 *  - SCO link audio setup.
 *  - HID report formats.
 *  - The interface to bthport.
 *  - Role negotiation.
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

#define HF_POOL_TAG 0x6e666862u   /* 'bhfn' */
#define HF_MAX_HEADSETS 4

/* Observed strings. */
static const WCHAR g_HardwareIdAudio[] = L"BTHHFENUM\\BthHFPAudio";
static const WCHAR g_ValueRolePreference[] = L"RolePreference";
static const WCHAR g_RoleHandsFree[] = L"HandsFree";
static const WCHAR g_RoleAudioGateway[] = L"AudioGateway";
static const WCHAR g_ValueEnabled[] = L"Enabled";
static const WCHAR g_ImagePath[] = L"@System32\\drivers\\bthhfenum.sys";
static const WCHAR g_ImageName[] = L"BthHfEnum.sys";

/* The two roles HFP negotiates; neither side may simply insist. */
typedef enum _HF_ROLE {
    HfRoleHandsFree = 0,            /* the headset: buttons and microphone */
    HfRoleAudioGateway              /* the phone or PC that carries the call */
} HF_ROLE;

/* A HFP link, which becomes two Windows devices. */
typedef struct _HF_HEADSET {
    ULONG       HeadsetId;
    ULONG64     RemoteAddress;
    HF_ROLE     LocalRole;
    HF_ROLE     PeerRole;
    ULONG64     LinkKeyStored;      /* via ksecdd, not in the clear */
    BOOLEAN     AudioChildCreated;
    BOOLEAN     HidChildCreated;
    BOOLEAN     AmpCapable;         /* 3.0+HS: data could go over 802.11 */
    BOOLEAN     ScoLinkUp;          /* the synchronous audio channel */
    ULONG       ButtonEvents;
} HF_HEADSET, *PHF_HEADSET;

typedef struct _HF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    HF_HEADSET      Headsets[HF_MAX_HEADSETS];
    ULONG           HeadsetCount;
    HF_ROLE         RolePreference;
    BOOLEAN         Enabled;
    ULONG           RoleNegotiations;
    ULONG           RoleConflicts;
    ULONG           AudioDevices;
    ULONG           HidDevices;
    EX_RUNDOWN_REF  Rundown;
} HF_STATE, *PHF_STATE;

static HF_STATE g_Hf;

/* ------------------------------------------------------------------ */
/* Role negotiation                                                  */
/* ------------------------------------------------------------------ */

/*
 * A preference, not a command: if both ends prefer to be the Audio Gateway there is no valid assignment, and the connection has to be refused
 * rather than resolved by force.
 * GAP: the HFP role exchange over the AT channel.
 */
static NTSTATUS
HfNegotiateRole(_Inout_ PHF_STATE State, _In_ HF_ROLE LocalPref, _In_ HF_ROLE PeerPref,
                _Out_ HF_ROLE* Agreed)
{
    State->RoleNegotiations++;

    if (LocalPref != PeerPref) {
        /* Different preferences: the obvious assignment works. */
        *Agreed = LocalPref;
        return STATUS_SUCCESS;
    }

    /* Both want the same role. Hands-Free versus Hands-Free is hopeless; Audio Gateway versus Audio Gateway likewise. */
    State->RoleConflicts++;
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Device splitting                                                  */
/* ------------------------------------------------------------------ */

/*
 * One connection, two devices. Audio is created with the BTHHFENUM hardware id so the audio class picks it up, and HID is created separately so
 * the button reports go to hidclass. Each class driver sees only what it understands.
 * GAP: the PDO creation for both children.
 */
static NTSTATUS
HfCreateChildren(_Inout_ PHF_STATE State, _In_ ULONG HeadsetId)
{
    ULONG i;

    for (i = 0; i < State->HeadsetCount; i++) {
        PHF_HEADSET headset = &State->Headsets[i];

        if (headset->HeadsetId != HeadsetId) {
            continue;
        }
        if (!State->Enabled) {
            return STATUS_UNSUCCESSFUL;
        }

        /* The audio child: speakers and microphone, presented as a normal audio device. */
        headset->AudioChildCreated = TRUE;
        State->AudioDevices++;

        /* The HID child: the answer, hang-up and volume buttons. */
        headset->HidChildCreated = TRUE;
        State->HidDevices++;

        (VOID)g_HardwareIdAudio;
        (VOID)g_ImagePath;
        (VOID)g_ImageName;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
HfAddHeadset(_Inout_ PHF_STATE State, _In_ ULONG64 RemoteAddress, _In_ BOOLEAN AmpCapable,
             _Out_ PULONG HeadsetId)
{
    KIRQL irql;
    PHF_HEADSET headset;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->HeadsetCount >= HF_MAX_HEADSETS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    headset = &State->Headsets[State->HeadsetCount++];
    RtlZeroMemory(headset, sizeof(*headset));
    headset->HeadsetId = State->HeadsetCount;
    headset->RemoteAddress = RemoteAddress;
    headset->AmpCapable = AmpCapable;
    headset->LocalRole = State->RolePreference;
    KeReleaseSpinLock(&State->Lock, irql);

    *HeadsetId = headset->HeadsetId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Audio and buttons                                                 */
/* ------------------------------------------------------------------ */

/*
 * The synchronous channel carries the call audio - narrowband, low rate, and entirely separate from any AMP path, because a voice call does not
 * need 802.11.
 */
static NTSTATUS
HfOpenScoLink(_Inout_ PHF_STATE State, _In_ ULONG HeadsetId)
{
    ULONG i;

    for (i = 0; i < State->HeadsetCount; i++) {
        if (State->Headsets[i].HeadsetId != HeadsetId) {
            continue;
        }
        if (State->Headsets[i].LocalRole != HfRoleAudioGateway) {
            return STATUS_UNSUCCESSFUL;     /* only the gateway establishes the voice channel */
        }
        State->Headsets[i].ScoLinkUp = TRUE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
HfOnButton(_Inout_ PHF_STATE State, _In_ ULONG HeadsetId, _In_ ULONG Button)
{
    ULONG i;

    for (i = 0; i < State->HeadsetCount; i++) {
        if (State->Headsets[i].HeadsetId != HeadsetId) {
            continue;
        }
        if (!State->Headsets[i].HidChildCreated) {
            return;                         /* no HID device: the button has nowhere to go */
        }
        State->Headsets[i].ButtonEvents++;
        (VOID)Button;
        return;
    }
}

/*
 * Pairing produces a link key. BthHFEnum imports ksecdd for this reason, not for the audio: the key must live in the kernel's protected store
 * rather than anywhere it could be read out.
 */
static NTSTATUS
HfStoreLinkKey(_Inout_ PHF_STATE State, _In_ ULONG HeadsetId, _In_ ULONG64 KeyMaterial)
{
    ULONG i;

    for (i = 0; i < State->HeadsetCount; i++) {
        if (State->Headsets[i].HeadsetId != HeadsetId) {
            continue;
        }
        /* GAP: the ksecdd secret store. */
        State->Headsets[i].LinkKeyStored = KeyMaterial;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG headsetId = 0;
    HF_ROLE agreed = HfRoleHandsFree;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Hf, sizeof(g_Hf));
    KeInitializeSpinLock(&g_Hf.Lock);
    ExInitializeRundownProtection(&g_Hf.Rundown);
    g_Hf.RolePreference = HfRoleHandsFree;  /* the PC usually plays the headset for a phone */
    g_Hf.Enabled = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Hf.Self = deviceObject;

    /* A headset pairs, the roles are negotiated, both children appear, the voice channel opens, a button is pressed. */
    (VOID)HfAddHeadset(&g_Hf, 0x001122334455ULL, TRUE, &headsetId);
    (VOID)HfNegotiateRole(&g_Hf, HfRoleHandsFree, HfRoleAudioGateway, &agreed);
    (VOID)HfCreateChildren(&g_Hf, headsetId);
    (VOID)HfStoreLinkKey(&g_Hf, headsetId, 0xDEADBEEFCAFEF00DULL);
    (VOID)HfOpenScoLink(&g_Hf, headsetId);      /* refused: we are the HF, not the AG */
    HfOnButton(&g_Hf, headsetId, 1 /* answer */);

    (VOID)g_ValueRolePreference;
    (VOID)g_ValueEnabled;
    (VOID)g_RoleHandsFree;
    (VOID)g_RoleAudioGateway;

    /* The HFP AT channel, the SCO audio path, the PDO creation and the ksecdd store calls are GAPs: the Bluetooth headers are not in this header
     * set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HfPassThrough;
    return STATUS_SUCCESS;
}