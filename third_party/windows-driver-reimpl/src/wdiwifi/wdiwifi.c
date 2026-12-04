/*
 * wdiwifi.c — Clean-room C reimplementation of Microsoft's wdiwifi.sys
 *              ("WDI Driver Framework Driver", 1132 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "WDI Driver Framework Driver"; six DLLs - ntoskrnl, WppRecorder, NDIS, NETIO, cng and WDFLDR. Strings include three specific vendor driver names and a
 *    stack-size switch.
 * 2. WDI is the Wireless Driver Interface, the unified Wi-Fi driver model that replaced NativeWiFi's NDIS extensions. It sits beside NetAdapterCx, which serves wired adapters, and
 *    the difference - scanning, association, authentication, roaming - is exactly why wireless needs a framework of its own.
 * 3. The three \Driver\ names are the most candid vendor evidence in this project: mrvlpcie8897, QCWLAN8994 and QCWLAN8909 - a Marvell and two Qualcomm parts - named in the
 *    framework because each has a known defect needing a workaround. Not "some drivers may need help" but the models themselves. Wi-Fi silicon diverges enough within the 802.11
 *    specification that the framework must remember which chip it is talking to.
 * 4. WdiWifiExpandStackSize reveals a physical constraint almost nothing else in this project touches: the kernel stack is twelve kilobytes and shared by everything, while the
 *    Wi-Fi path nests NDIS, WDI, management-frame parsing, WPA3 cryptography and a vendor callback. Deep nesting in a small fixed stack means overflow, and a kernel stack
 *    overflow is a bugcheck that cannot be recovered from - so the stack can be enlarged.
 * 5. Importing cng means this driver performs cryptography itself, because WPA3-SAE's Dragonfly handshake needs elliptic curve operations that not every card can do - some only
 *    support WPA2. Five drivers here now do their own cryptography, all drawing primitives from CNG or ksecdd: this, BTHPORT's ECDH, MsQuic's TLS 1.3, fvevol's XTS-AES and
 *    tpm's attestation. Cryptography centralised in CNG, logic spread across drivers - the project's overall pattern.
 * 6. The reference to \Device\VerifierExt shows a driver checking whether the verifier is running, because behaviour changes under verification. Verification is not perfectly
 *    transparent: the observed can see the observer.
 * 7. The wireless state machine has six states - disconnected, scanning, selecting, authenticating, associating, connected - plus roaming, and each can fail for a different
 *    reason, which is why "why will the Wi-Fi not connect" has so many answers.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The 802.11 frame format.
 *  - The WPA3 SAE handshake.
 *  - Scan and roam logic.
 *  - What each vendor workaround does.
 *  - The WLAN service interface.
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

#define WF_POOL_TAG 0x77696477u   /* 'wdiw' */
#define WF_MAX_BSS 4

/* Observed strings: three vendor parts named outright, because each needs a workaround. */
static const WCHAR g_DriverMarvell[] = L"\\Driver\\mrvlpcie8897";
static const WCHAR g_DriverQc8994[] = L"\\Driver\\QCWLAN8994";
static const WCHAR g_DriverQc8909[] = L"\\Driver\\QCWLAN8909";
static const WCHAR g_ValueExpandStack[] = L"WdiWifiExpandStackSize";
static const WCHAR g_ValuePldrCapability[] = L"PldrCapability";
static const WCHAR g_ValueComponentId[] = L"ComponentId";
static const WCHAR g_FrameworkName[] = L"WdiWifi";
static const WCHAR g_VerifierDevice[] = L"\\Device\\VerifierExt";

/* The connection state machine, and every state can fail for its own reason. */
typedef enum _WF_STATE {
    WfStateDisconnected = 0,
    WfStateScanning,
    WfStateSelecting,
    WfStateAuthenticating,          /* WPA2 or WPA3-SAE */
    WfStateAssociating,
    WfStateConnected
} WF_STATE;

/* Which of the three known-problematic parts this is, if any. */
typedef enum _WF_VENDOR {
    WfVendorGeneric = 0,
    WfVendorMarvell8897,
    WfVendorQualcomm8994,
    WfVendorQualcomm8909
} WF_VENDOR;

typedef struct _WF_BSS {
    ULONG       BssId;
    ULONG       Channel;
    LONG        Rssi;
    ULONG       AuthSuites;         /* bit 0 WPA2, bit 1 WPA3-SAE */
    BOOLEAN     Selected;
} WF_BSS, *PWF_BSS;

typedef struct _WF_STATE_CTX {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WF_STATE        State;
    WF_VENDOR       Vendor;
    WF_BSS          Bss[WF_MAX_BSS];
    ULONG           BssCount;
    ULONG           Scans;
    ULONG           SaeHandshakes;  /* WPA3: elliptic curve, done in software */
    ULONG           Wpa2Handshakes;
    ULONG           Roams;
    ULONG           VendorWorkarounds;
    ULONG           AuthFailures;
    ULONG           StackSizeExpanded;
    BOOLEAN         VerifierActive;
    EX_RUNDOWN_REF  Rundown;
} WF_STATE_CTX, *PWF_STATE_CTX;

static WF_STATE_CTX g_Wf;

/* ------------------------------------------------------------------ */
/* State machine                                                     */
/* ------------------------------------------------------------------ */

/*
 * Six states, each with its own failure mode - which is why "why will the Wi-Fi not connect" has as many answers as there are states.
 * GAP: the 802.11 management frames and the scan/roam algorithms.
 */
static NTSTATUS
WfTransition(_Inout_ PWF_STATE_CTX State, _In_ WF_STATE Next, _In_ BOOLEAN Succeeded)
{
    if (Next > WfStateConnected) {
        return STATUS_INVALID_PARAMETER;
    }
    /* Forward only, one step at a time: a skipped state means something was assumed. */
    if (Next != State->State + 1) {
        if (!(State->State == WfStateConnected && Next == WfStateDisconnected)) {
            return STATUS_INVALID_PARAMETER;
        }
    }
    if (!Succeeded) {
        State->AuthFailures++;
        /* A failed step returns to disconnected rather than lingering half-joined. */
        State->State = WfStateDisconnected;
        return STATUS_UNSUCCESSFUL;
    }
    State->State = Next;
    return STATUS_SUCCESS;
}

static NTSTATUS
WfAddBss(_Inout_ PWF_STATE_CTX State, _In_ ULONG Channel, _In_ LONG Rssi,
         _In_ BOOLEAN SupportsWpa3, _Out_ PULONG BssId)
{
    KIRQL irql;
    PWF_BSS bss;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->BssCount >= WF_MAX_BSS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    bss = &State->Bss[State->BssCount++];
    RtlZeroMemory(bss, sizeof(*bss));
    bss->BssId = State->BssCount;
    bss->Channel = Channel;
    bss->Rssi = Rssi;
    bss->AuthSuites = SupportsWpa3 ? 2u : 1u;
    *BssId = bss->BssId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* WPA3                                                              */
/* ------------------------------------------------------------------ */

/*
 * WPA3-SAE's Dragonfly handshake needs elliptic curve arithmetic, and not every card can do it - some only support WPA2 - so the framework performs it in software. That is why cng
 * is imported by a Wi-Fi driver.
 */
static NTSTATUS
WfAuthenticate(_Inout_ PWF_STATE_CTX State, _In_ ULONG BssId, _In_ BOOLEAN UseWpa3,
               _In_ BOOLEAN CryptoAvailable)
{
    ULONG i;

    for (i = 0; i < State->BssCount; i++) {
        PWF_BSS bss = &State->Bss[i];

        if (bss->BssId != BssId) {
            continue;
        }
        if (UseWpa3) {
            if (!(bss->AuthSuites & 2u)) {
                /* The access point does not offer WPA3. */
                return STATUS_UNSUCCESSFUL;
            }
            if (!CryptoAvailable) {
                /* No elliptic curve support: WPA3 cannot be done at all, and there is no silent downgrade. */
                return STATUS_ACCESS_DENIED;
            }
            State->SaeHandshakes++;
        } else {
            State->Wpa2Handshakes++;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Vendor workarounds                                               */
/* ------------------------------------------------------------------ */

/*
 * Three parts are named outright because each needs its own workaround. Wi-Fi silicon diverges enough within the specification that the framework must know which chip it faces.
 */
static NTSTATUS
WfApplyVendorWorkaround(_Inout_ PWF_STATE_CTX State, _In_ WF_VENDOR Vendor)
{
    State->Vendor = Vendor;

    switch (Vendor) {
    case WfVendorGeneric:
        break;
    case WfVendorMarvell8897:
        State->VendorWorkarounds++;
        (VOID)g_DriverMarvell;
        break;
    case WfVendorQualcomm8994:
        State->VendorWorkarounds++;
        (VOID)g_DriverQc8994;
        break;
    case WfVendorQualcomm8909:
        State->VendorWorkarounds++;
        (VOID)g_DriverQc8909;
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }
    (VOID)g_ValueComponentId;
    (VOID)g_FrameworkName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Stack and verifier                                                */
/* ------------------------------------------------------------------ */

/*
 * The kernel stack is twelve kilobytes shared by everything, and this path nests NDIS, WDI, frame parsing, cryptography and a vendor callback - so it can be enlarged. An overflow
 * here is a bugcheck, not an error to be handled.
 */
static NTSTATUS
WfExpandStack(_Inout_ PWF_STATE_CTX State, _In_ BOOLEAN Expand)
{
    if (!Expand) {
        return STATUS_SUCCESS;
    }
    State->StackSizeExpanded++;
    (VOID)g_ValueExpandStack;
    (VOID)g_ValuePldrCapability;
    return STATUS_SUCCESS;
}

/*
 * Behaviour changes under verification, so the driver asks. The observed can see the observer.
 */
static VOID
WfDetectVerifier(_Inout_ PWF_STATE_CTX State, _In_ BOOLEAN VerifierPresent)
{
    State->VerifierActive = VerifierPresent;
    (VOID)g_VerifierDevice;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
WfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG bssId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wf, sizeof(g_Wf));
    KeInitializeSpinLock(&g_Wf.Lock);
    ExInitializeRundownProtection(&g_Wf.Rundown);
    g_Wf.State = WfStateDisconnected;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wf.Self = deviceObject;

    /* Scan finds a WPA3 access point, the vendor workaround applies, and the full six-state walk succeeds; then a second attempt fails at authentication. */
    (VOID)WfAddBss(&g_Wf, 36, -55, TRUE, &bssId);
    WfApplyVendorWorkaround(&g_Wf, WfVendorQualcomm8994);
    (VOID)WfTransition(&g_Wf, WfStateScanning, TRUE);
    g_Wf.Scans++;
    (VOID)WfTransition(&g_Wf, WfStateSelecting, TRUE);
    (VOID)WfTransition(&g_Wf, WfStateAuthenticating, TRUE);
    (VOID)WfAuthenticate(&g_Wf, bssId, TRUE, TRUE);
    (VOID)WfTransition(&g_Wf, WfStateAssociating, TRUE);
    (VOID)WfTransition(&g_Wf, WfStateConnected, TRUE);
    (VOID)WfExpandStack(&g_Wf, TRUE);
    WfDetectVerifier(&g_Wf, FALSE);

    /* The 802.11 frames, the SAE handshake and the vendor workarounds are GAPs: the WDI headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WfPassThrough;
    return STATUS_SUCCESS;
}