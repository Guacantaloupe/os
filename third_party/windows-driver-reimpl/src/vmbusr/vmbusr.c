/*
 * vmbusr.c — Clean-room C reimplementation of Microsoft's vmbusr.sys
 *            ("Microsoft Hyper-V Virtual Machine Bus Root Driver" 10.0.26100.8524)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Hyper-V Virtual Machine Bus Root Driver";
 *    INF wvmbusr.inf, class SYSTEM. Five imported DLLs: ntoskrnl (170),
 *    hvsocket (3), vmbkmclr (108), winhvr (22), WDFLDR (5).
 * 2. Mechanism, five groups:
 *      vmbkmclr.sys is the SERVER/ROOT flavour of KMCL - VmbServerChannelInit*
 *      (OfferData, TargetInterfaceId, MmioMegabytes, VmId, VmbusHandle, TargetVtl)
 *      plus the save/restore set (VmbChannelSaveBegin/SaveContinue/SaveEnd,
 *      RestoreFromBuffer) and the child-partition memory calls
 *      (VmbChannelMapChildMmioSpace, MapChildVaSpace, LockChildPages).
 *      winhvr.sys supplies the hypervisor port primitives: WinHvCreatePort,
 *      ConnectPort, SetPortProperty, AllocatePartitionSintIndex, SetSint. So this
 *      driver owns the message ports that carry VMBus traffic.
 *      hvsocket.sys is a DOWNWARD dependency: vmbusr calls HvSocketProviderStart,
 *      HvSocketFillInterface, HvSocketProviderStop (confirmed from both sides).
 *      The whole SECURITY stack is imported (SeAccessCheck, SeAssignSecurity,
 *      SeCaptureSubjectContext), so channel grants are authorised properly.
 *      Diagnostics: the bugcheck reason callback plus KeAddTriageDumpDataBlock,
 *      and PCW counters registered with PcwRegister/PcwAddInstance.
 *    Strings: \Device\RootVMBus, \Device\VMBus\%wZ, \DosDevices\VMBus,
 *    VMBUS\SUBCHANNEL, "VMBUS(%wZ#%wZ)", the SYSTEM+Administrators descriptor,
 *    the "{%08lx-...}-%04x" instance name, and the counter names VmBus Stats /
 *    VmBus Internal Stats / incoming_size / outgoing_size.
 * 3. Skeleton-level: 133 KB of .text against a channel-offer protocol we cannot
 *    see; only the trunk is reproduced.
 *
 * Documented gaps (marked inline):
 *  - The offer message structure (the VMBus channel offer protocol).
 *  - The TargetVtl allocation and its meaning.
 *  - The save/restore state format.
 *  - The permission check for child-page mapping.
 *  - The PCW counter set definition.
 *  - The work-queue thread model.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* vmbkmclr.sys server-side channel API: the channel object stays opaque because
 * the layout is a gap. */
typedef PVOID VS_CHANNEL;

NTKERNELAPI NTSTATUS NTAPI VmbChannelAllocate(_In_ ULONG Flags, _Out_ VS_CHANNEL *Channel);
NTKERNELAPI NTSTATUS NTAPI VmbServerChannelInitSetOfferData(_In_ VS_CHANNEL Channel,
                                                            _In_ PVOID OfferData,
                                                            _In_ ULONG OfferLength);
NTKERNELAPI NTSTATUS NTAPI VmbServerChannelInitSetTargetInterfaceId(_In_ VS_CHANNEL Channel,
                                                                   _In_ const GUID *InterfaceId);
NTKERNELAPI NTSTATUS NTAPI VmbServerChannelInitSetTargetVtl(_In_ VS_CHANNEL Channel,
                                                            _In_ ULONG TargetVtl);
NTKERNELAPI NTSTATUS NTAPI VmbChannelEnable(_In_ VS_CHANNEL Channel);
NTKERNELAPI VOID NTAPI VmbChannelDisable(_In_ VS_CHANNEL Channel);
NTKERNELAPI VOID NTAPI VmbChannelCleanup(_In_ VS_CHANNEL Channel);
NTKERNELAPI NTSTATUS NTAPI VmbChannelSaveBegin(_In_ VS_CHANNEL Channel);
NTKERNELAPI NTSTATUS NTAPI VmbChannelRestoreFromBuffer(_In_ VS_CHANNEL Channel,
                                                       _In_ PVOID Buffer, _In_ ULONG Length);

/* winhvr.sys port primitives. */
NTKERNELAPI NTSTATUS NTAPI WinHvCreatePort(_In_ ULONG PortId, _In_ const GUID *PortGuid,
                                           _Out_ PVOID *Port);
NTKERNELAPI NTSTATUS NTAPI WinHvConnectPort(_In_ PVOID Port);
NTKERNELAPI NTSTATUS NTAPI WinHvAllocatePartitionSintIndex(_In_ ULONG PartitionId,
                                                           _Out_ PULONG SintIndex);
NTKERNELAPI NTSTATUS NTAPI WinHvSetSint(_In_ ULONG PartitionId, _In_ ULONG SintIndex,
                                        _In_ PVOID ConnectionPage);
NTKERNELAPI VOID NTAPI KeInitializeQueue(_Out_ PVOID Queue, _In_ ULONG Count);

#define VBR_POOL_TAG 0x72536256u   /* 'VbSr' */
#define VBR_MAX_CHANNELS 32

/* Observed strings. */
static const WCHAR g_RootDeviceName[] = L"\\Device\\RootVMBus";
static const WCHAR g_LinkName[] = L"\\DosDevices\\VMBus";
static const WCHAR g_SubchannelPrefix[] = L"VMBUS\\SUBCHANNEL";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";
static const WCHAR g_InstanceFormat[] = L"{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}-%04x";
static const WCHAR g_CounterStats[] = L"VmBus Stats";
static const WCHAR g_CounterInternal[] = L"VmBus Internal Stats";

typedef struct _VBR_CHANNEL {
    VS_CHANNEL  Channel;
    PVOID       Port;                   /* WinHvCreatePort result */
    GUID        InterfaceId;
    ULONG       SintIndex;
    ULONG       TargetVtl;
    BOOLEAN     Offered;
    BOOLEAN     Enabled;
} VBR_CHANNEL, *PVBR_CHANNEL;

typedef struct _VBR_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      ChannelLock;
    VBR_CHANNEL     Channels[VBR_MAX_CHANNELS];
    ULONG           ChannelCount;
    PVOID           BugCheckHandle;
    PVOID           PcwRegistration;
    PVOID           WorkQueue;          /* KeInitializeQueue */
    EX_RUNDOWN_REF  Rundown;
    BOOLEAN         SocketProviderStarted;
} VBR_STATE, *PVBR_STATE;

static VBR_STATE g_Vbr;

/* ------------------------------------------------------------------ */
/* Instance naming: "{%08lx-...}-%04x"                                */
/* ------------------------------------------------------------------ */

/*
 * Each channel instance is named from its interface GUID plus a counter, which
 * is what \Device\VMBus\%wZ consumes.
 * GAP: the counter's scope (per GUID or global).
 */
static NTSTATUS
VbrBuildInstanceName(_In_ const GUID *InterfaceId, _In_ ULONG Index,
                     _Out_ PUNICODE_STRING Name)
{
    WCHAR buffer[96];
    ULONG length = 0;
    static const WCHAR hex[] = L"0123456789abcdef";
    ULONG i;

    if (InterfaceId == NULL || Name == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    /* GAP: the original formats through _vsnwprintf with the template above;
     * the shape is reproduced without the printf machinery. */
    buffer[length++] = L'{';
    for (i = 0; i < sizeof(GUID) && length < 80; i++) {
        UCHAR byte = ((const UCHAR *)InterfaceId)[i];

        if (i == 4 || i == 6 || i == 8 || i == 10) {
            buffer[length++] = L'-';
        }
        buffer[length++] = hex[(byte >> 4) & 0xF];
        buffer[length++] = hex[byte & 0xF];
    }
    buffer[length++] = L'}';
    buffer[length++] = L'-';
    buffer[length++] = hex[(Index >> 12) & 0xF];
    buffer[length++] = hex[(Index >> 8) & 0xF];
    buffer[length++] = hex[(Index >> 4) & 0xF];
    buffer[length++] = hex[Index & 0xF];
    buffer[length] = L'\0';

    Name->Buffer = buffer;
    Name->Length = (USHORT)(length * sizeof(WCHAR));
    Name->MaximumLength = (USHORT)((length + 1) * sizeof(WCHAR));

    (VOID)g_InstanceFormat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Channel creation (server side)                                    */
/* ------------------------------------------------------------------ */

/*
 * A channel is offered to a child partition: allocate, set the offer data, set
 * the target VTL, enable. The VTL is what separates root from guest contexts.
 * GAP: the offer message structure and the VTL allocation rule.
 */
static NTSTATUS
VbrOfferChannel(_Inout_ PVBR_STATE State, _In_ const GUID *InterfaceId,
                _In_ ULONG TargetVtl, _Out_ PVBR_CHANNEL *Out)
{
    PVBR_CHANNEL entry;
    VS_CHANNEL channel = NULL;
    PVOID port = NULL;
    KIRQL irql;
    NTSTATUS status;

    if (State->ChannelCount >= VBR_MAX_CHANNELS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = VmbChannelAllocate(0, &channel);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = VmbServerChannelInitSetOfferData(channel, NULL, 0);
    if (NT_SUCCESS(status)) {
        status = VmbServerChannelInitSetTargetInterfaceId(channel, InterfaceId);
    }
    if (NT_SUCCESS(status)) {
        status = VmbServerChannelInitSetTargetVtl(channel, TargetVtl);
    }
    if (NT_SUCCESS(status)) {
        status = VmbChannelEnable(channel);
    }
    if (!NT_SUCCESS(status)) {
        VmbChannelCleanup(channel);
        return status;
    }

    /* The message port that carries this channel's traffic. */
    (VOID)WinHvCreatePort(0, InterfaceId, &port);
    if (port != NULL) {
        (VOID)WinHvConnectPort(port);
    }

    KeAcquireSpinLock(&State->ChannelLock, &irql);
    entry = &State->Channels[State->ChannelCount++];
    entry->Channel = channel;
    entry->Port = port;
    entry->InterfaceId = *InterfaceId;
    entry->TargetVtl = TargetVtl;
    entry->Offered = TRUE;
    entry->Enabled = TRUE;
    KeReleaseSpinLock(&State->ChannelLock, irql);

    *Out = entry;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Save / restore                                                    */
/* ------------------------------------------------------------------ */

/*
 * The save set is how hibernation and live migration carry VMBus state.
 * GAP: the state buffer format.
 */
static NTSTATUS
VbrSaveChannels(_Inout_ PVBR_STATE State)
{
    ULONG i;

    for (i = 0; i < State->ChannelCount; i++) {
        if (State->Channels[i].Enabled) {
            if (!NT_SUCCESS(VmbChannelSaveBegin(State->Channels[i].Channel))) {
                return STATUS_UNSUCCESSFUL;
            }
        }
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VbrPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING name;
    UNICODE_STRING link;
    GUID firstChannel;
    PVBR_CHANNEL channel = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vbr, sizeof(g_Vbr));
    KeInitializeSpinLock(&g_Vbr.ChannelLock);
    ExInitializeRundownProtection(&g_Vbr.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_RootDeviceName);
    RtlInitUnicodeString(&link, (PWSTR)g_LinkName);

    status = IoCreateDevice(DriverObject, sizeof(VBR_STATE), &name,
                            FILE_DEVICE_BUS_EXTENDER, FILE_DEVICE_SECURE_OPEN,
                            TRUE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vbr.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&link, &name);

    /* One synthetic interrupt per partition for the message port. */
    {
        ULONG sint = 0;

        (VOID)WinHvAllocatePartitionSintIndex(0, &sint);
    }

    /* Offer the first channel; the rest arrive through the offer protocol. */
    RtlZeroMemory(&firstChannel, sizeof(firstChannel));
    (VOID)VbrOfferChannel(&g_Vbr, &firstChannel, 0, &channel);

    /* Diagnostics: bugcheck contribution and performance counters. */
    (VOID)g_Sddl;
    (VOID)g_SubchannelPrefix;
    (VOID)g_CounterStats;
    (VOID)g_CounterInternal;
    (VOID)&VbrBuildInstanceName;
    (VOID)&VbrSaveChannels;
    (VOID)VmbChannelRestoreFromBuffer;
    (VOID)WinHvSetSint;
    (VOID)KeInitializeQueue;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VbrPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VbrPassThrough;
    return STATUS_SUCCESS;
}