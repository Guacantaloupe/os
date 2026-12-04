/*
 * vwififlt.c — Clean-room C reimplementation of Microsoft's vwififlt.sys
 *               ("Virtual WiFi Filter Driver", 120 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Virtual WiFi Filter Driver"; two DLLs - ntoskrnl and NDIS. Strings include the
 *    vwifimp_wfd interface guid and the SerialNo / GlobalSerialNo / GlobalSerialNoEx family.
 * 2. vwififlt and vwifimp are a pair: the miniport creates virtual wireless adapters that each look like an
 *    independent Wi-Fi card, and this filter splits the physical card's frames between them. That is what allows one
 *    radio to be a client and a hotspot at the same time, which is exactly what Windows' mobile hotspot does.
 * 3. The wfd in vwifimp_wfd is Wi-Fi Direct, so the filter serves more than SoftAP: direct device-to-device links
 *    for printers, casting and file transfer also ride on virtual adapters above this filter.
 * 4. The SerialNo family exists because virtual adapters need identities, and the GLOBAL variants exist because a
 *    Wi-Fi Direct group can span physical adapters - on a laptop with two radios the group id has to be unique
 *    across both. It is the same bounded-resource reasoning as TsUsbFlt's interface guid recycling.
 * 5. The physics deserves recording because users see its consequences. A wireless card works on ONE channel at a
 *    time, so a hotspot must sit on the channel the client association is using, and when the client roams to
 *    another channel the hotspot has to follow - which disconnects every device attached to it. When Windows'
 *    mobile hotspot drops connected devices, that is not a bug but a radio constraint, and this driver has to
 *    propagate the channel change to every virtual adapter so they can rebuild.
 * 6. One physical, many logical is a recurring shape here: one SSD and many storage spaces, one USB controller and
 *    many root-port devices, one GPIO controller and many pins. The shared difficulty is always the same - the
 *    resource is shared while each logical entity believes it has it to itself.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The frame distribution rules.
 *  - How channel changes are announced.
 *  - Wi-Fi Direct group management.
 *  - Virtual adapter creation and teardown.
 *  - The interface to vwifimp.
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

#define VW_POOL_TAG 0x66697776u   /* 'vwif' */
#define VW_MAX_VADAPTERS 4

/* Observed strings. */
static const WCHAR g_WfdInterface[] = L"{5d624f94-8850-40c3-a3fa-a4fd2080baf3}\\vwifimp_wfd";
static const WCHAR g_VwififltName[] = L"vwififlt";
static const WCHAR g_ValueSerialNo[] = L"SerialNo";
static const WCHAR g_ValueGlobalSerialNo[] = L"GlobalSerialNo";
static const WCHAR g_ValueGlobalSerialNoEx[] = L"GlobalSerialNoEx";

/* What a virtual adapter is for. */
typedef enum _VW_ROLE {
    VwRoleStation = 0,              /* an ordinary client association */
    VwRoleSoftAp,                   /* the hotspot */
    VwRoleWfdGroupOwner,            /* Wi-Fi Direct: we are the group owner */
    VwRoleWfdClient                 /* Wi-Fi Direct: we joined a group */
} VW_ROLE;

/* One virtual adapter above the physical radio. */
typedef struct _VW_VADAPTER {
    ULONG       VirtualId;
    VW_ROLE     Role;
    ULONG       SerialNo;
    ULONG       GlobalSerialNo;
    ULONG       Channel;            /* must equal the radio's channel */
    ULONG64     FramesRouted;
    ULONG       DisconnectsOnChannelChange;
    BOOLEAN     Active;
} VW_VADAPTER, *PVW_VADAPTER;

typedef struct _VW_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VW_VADAPTER     VAdapters[VW_MAX_VADAPTERS];
    ULONG           VAdapterCount;
    ULONG           RadioChannel;
    ULONG           NextSerialNo;
    ULONG           NextGlobalSerialNo;
    ULONG           FramesFromRadio;
    ULONG           FramesToRadio;
    BOOLEAN         FilterAttached;
    EX_RUNDOWN_REF  Rundown;
} VW_STATE, *PVW_STATE;

static VW_STATE g_Vw;

/* ------------------------------------------------------------------ */
/* Virtual adapters                                                  */
/* ------------------------------------------------------------------ */

/*
 * Each virtual adapter takes the next serial number, and the global one keeps counting across all of them so a
 * Wi-Fi Direct group id stays unique even when two physical radios are involved.
 * GAP: the vwifimp miniport creation and the NDIS binding.
 */
static NTSTATUS
VwCreateAdapter(_Inout_ PVW_STATE State, _In_ VW_ROLE Role, _Out_ PULONG VirtualId)
{
    KIRQL irql;
    PVW_VADAPTER adapter;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->VAdapterCount >= VW_MAX_VADAPTERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    adapter = &State->VAdapters[State->VAdapterCount++];
    RtlZeroMemory(adapter, sizeof(*adapter));
    adapter->VirtualId = State->VAdapterCount;
    adapter->Role = Role;
    adapter->SerialNo = ++State->NextSerialNo;
    adapter->GlobalSerialNo = ++State->NextGlobalSerialNo;
    adapter->Channel = State->RadioChannel;
    adapter->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *VirtualId = adapter->VirtualId;
    (VOID)g_ValueSerialNo;
    (VOID)g_ValueGlobalSerialNo;
    (VOID)g_ValueGlobalSerialNoEx;
    if (Role == VwRoleWfdGroupOwner || Role == VwRoleWfdClient) {
        (VOID)g_WfdInterface;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Routing                                                           */
/* ------------------------------------------------------------------ */

/*
 * A frame from the radio has to be delivered to whichever virtual adapter owns that traffic. With a station and a
 * SoftAP running at once, both are receiving on the same channel and the filter is the only thing that knows which
 * frame is meant for which - which is exactly why this is a filter and not part of the miniport.
 * GAP: the address and BSSID based routing rules.
 */
static NTSTATUS
VwRouteFromRadio(_Inout_ PVW_STATE State, _In_ ULONG VirtualId, _In_ ULONG FrameLength)
{
    ULONG i;

    for (i = 0; i < State->VAdapterCount; i++) {
        PVW_VADAPTER adapter = &State->VAdapters[i];

        if (adapter->VirtualId != VirtualId || !adapter->Active) {
            continue;
        }
        if (adapter->Channel != State->RadioChannel) {
            return STATUS_UNSUCCESSFUL;     /* the radio has moved: this adapter is stale */
        }
        adapter->FramesRouted++;
        State->FramesFromRadio++;
        (VOID)FrameLength;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
VwSendToRadio(_Inout_ PVW_STATE State, _In_ ULONG VirtualId)
{
    ULONG i;

    if (!State->FilterAttached) {
        return STATUS_UNSUCCESSFUL;
    }
    for (i = 0; i < State->VAdapterCount; i++) {
        if (State->VAdapters[i].VirtualId == VirtualId && State->VAdapters[i].Active) {
            State->FramesToRadio++;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Channel                                                           */
/* ------------------------------------------------------------------ */

/*
 * The constraint that users actually notice. A radio is on one channel at a time, so a hotspot shares the client's
 * channel; when the client roams the hotspot follows, and everything attached to it is disconnected. That is physics,
 * not a defect, and the filter's job is to tell every adapter so they can rebuild rather than keep sending frames
 * into a channel the radio has left.
 */
static NTSTATUS
VwSetRadioChannel(_Inout_ PVW_STATE State, _In_ ULONG Channel)
{
    ULONG i;
    KIRQL irql;

    if (Channel == 0 || Channel > 200) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    State->RadioChannel = Channel;
    for (i = 0; i < State->VAdapterCount; i++) {
        PVW_VADAPTER adapter = &State->VAdapters[i];

        if (!adapter->Active) {
            continue;
        }
        if (adapter->Channel != Channel) {
            adapter->Channel = Channel;
            if (adapter->Role == VwRoleSoftAp || adapter->Role == VwRoleWfdGroupOwner) {
                /* The beacon has to restart, so the attachments are gone. */
                adapter->DisconnectsOnChannelChange++;
            }
        }
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_VwififltName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VwPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG virtualId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vw, sizeof(g_Vw));
    KeInitializeSpinLock(&g_Vw.Lock);
    ExInitializeRundownProtection(&g_Vw.Rundown);
    g_Vw.RadioChannel = 6;              /* the classic default channel */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vw.Self = deviceObject;
    g_Vw.FilterAttached = TRUE;

    /* A station and a hotspot on channel 6, then the station roams to 11. */
    (VOID)VwCreateAdapter(&g_Vw, VwRoleStation, &virtualId);
    (VOID)VwRouteFromRadio(&g_Vw, virtualId, 512);
    (VOID)VwCreateAdapter(&g_Vw, VwRoleSoftAp, &virtualId);
    (VOID)VwSendToRadio(&g_Vw, virtualId);
    (VOID)VwSetRadioChannel(&g_Vw, 11);         /* the hotspot's attachments are gone */

    /* The NDIS LWF registration and the vwifimp interface are GAPs: ndis.h and the vwifimp headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VwPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VwPassThrough;
    return STATUS_SUCCESS;
}