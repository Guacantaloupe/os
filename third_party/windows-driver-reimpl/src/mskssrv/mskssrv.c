/*
 * mskssrv.c — Clean-room C reimplementation of Microsoft's mskssrv.sys
 *              ("MS KS Server" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MS KS Server"; two DLLs - ntoskrnl and ks.sys. The string table is
 *    FilterData, one GUID, and \DosDevices.
 * 2. That GUID dates the framework: {3C0D501A-140B-11D1-B40F-00A0C9223196}. The 11D1 version field
 *    is July 1996 and 00A0C9 is Microsoft's OUI from that era, so this is a KSCATEGORY identifier
 *    allocated in the DirectShow period - the same family as the 146F1A80-4791-11D0 guid seen in
 *    ksthunk (round 165).
 * 3. The architecture is client and server: the client is user-mode ksproxy.ax or Media
 *    Foundation, the server is a kernel KS device. mskssrv is a GENERIC server, which means it
 *    lets user mode create a virtual KS device without any real multimedia hardware. That is how
 *    DirectShow gets things like a stereo mix or a screen capture source, how the media stack can
 *    be tested with no hardware, and how a software codec can be plugged into a KS pipeline.
 * 4. The short string table is itself the judgement: this is a framework shell. What it does is
 *    determined by the filter descriptions user mode hands it, so there is nothing to configure
 *    locally.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The filter description format.
 *  - Pins and data flow.
 *  - Which KSCATEGORY this guid names.
 *  - The protocol with user-mode ksproxy.
 *  - Clocking and synchronisation.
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

#define MK_POOL_TAG 0x73736b6du   /* 'mkss' */
#define MK_MAX_FILTERS 4
#define MK_MAX_PINS 4

/* The observed KSCATEGORY guid from the DirectShow era. */
static const GUID g_CategoryGuid =
    { 0x3C0D501A, 0x140B, 0x11D1, { 0xB4, 0x0F, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } };

/* Observed strings. */
static const WCHAR g_ValueFilterData[] = L"FilterData";
static const WCHAR g_DosDevicesRoot[] = L"\\DosDevices";

/* A pin is a stream endpoint on a filter. */
typedef struct _MK_PIN {
    ULONG   PinId;
    ULONG   DataFormat;             /* what this pin carries */
    ULONG   DataRate;
    BOOLEAN Connected;
    BOOLEAN Output;                 /* direction */
} MK_PIN, *PMK_PIN;

/* A filter is a device instance: one capture source, one renderer, and so on. */
typedef struct _MK_FILTER {
    GUID        FilterGuid;
    WCHAR       FilterName[32];
    MK_PIN      Pins[MK_MAX_PINS];
    ULONG       PinCount;
    ULONG       BytesStreamed;
    BOOLEAN     Active;
} MK_FILTER, *PMK_FILTER;

typedef struct _MK_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MK_FILTER       Filters[MK_MAX_FILTERS];
    ULONG           FilterCount;
    ULONG           PropertySets;
    ULONG           StreamStarts;
    BOOLEAN         Registered;
    EX_RUNDOWN_REF  Rundown;
} MK_STATE, *PMK_STATE;

static MK_STATE g_Mk;

/* ------------------------------------------------------------------ */
/* Filters                                                           */
/* ------------------------------------------------------------------ */

/*
 * A filter arrives as a description from user mode; the driver instantiates it. That is why the
 * driver needs almost no strings: the description carries the meaning.
 * GAP: the description format and the KsCreateFilter equivalent.
 */
static NTSTATUS
MkCreateFilter(_Inout_ PMK_STATE State, _In_ const GUID *FilterGuid, _In_ PCWSTR Name)
{
    KIRQL irql;
    PMK_FILTER filter;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->FilterCount >= MK_MAX_FILTERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    filter = &State->Filters[State->FilterCount++];
    RtlZeroMemory(filter, sizeof(*filter));
    filter->FilterGuid = *FilterGuid;
    for (i = 0; i < 31 && Name[i] != L'\0'; i++) {
        filter->FilterName[i] = Name[i];
    }
    filter->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueFilterData;
    return STATUS_SUCCESS;
}

static NTSTATUS
MkAddPin(_Inout_ PMK_STATE State, _In_ ULONG FilterIndex, _In_ ULONG PinId,
         _In_ BOOLEAN Output, _In_ ULONG DataFormat)
{
    PMK_FILTER filter;
    PMK_PIN pin;

    if (FilterIndex >= State->FilterCount) {
        return STATUS_INVALID_PARAMETER;
    }
    filter = &State->Filters[FilterIndex];
    if (filter->PinCount >= MK_MAX_PINS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    pin = &filter->Pins[filter->PinCount++];
    RtlZeroMemory(pin, sizeof(*pin));
    pin->PinId = PinId;
    pin->Output = Output;
    pin->DataFormat = DataFormat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Streaming                                                         */
/* ------------------------------------------------------------------ */

/*
 * Streaming is what a KS pipeline exists for: pins connect, and data moves between them. Note
 * that the connection check comes first - feeding a pin that is not connected is a bug that
 * would otherwise look like a data corruption downstream.
 * GAP: the actual data movement and the clock.
 */
static NTSTATUS
MkStream(_Inout_ PMK_STATE State, _In_ ULONG FilterIndex, _In_ ULONG PinId,
         _In_ ULONG Bytes)
{
    PMK_FILTER filter;
    ULONG i;

    if (FilterIndex >= State->FilterCount) {
        return STATUS_INVALID_PARAMETER;
    }
    filter = &State->Filters[FilterIndex];
    if (!filter->Active) {
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < filter->PinCount; i++) {
        if (filter->Pins[i].PinId != PinId) {
            continue;
        }
        if (!filter->Pins[i].Connected) {
            return STATUS_INVALID_PARAMETER;    /* nothing attached to stream to */
        }
        filter->BytesStreamed += Bytes;
        State->StreamStarts++;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Property sets                                                     */
/* ------------------------------------------------------------------ */

/*
 * KS speaks in property sets: a guid plus an id plus a value. Everything the framework exposes -
 * formats, rates, controls - is reached this way rather than through its own IOCTLs.
 * GAP: the property set table for this category.
 */
static NTSTATUS
MkPropertySet(_Inout_ PMK_STATE State, _In_ const GUID *Set, _In_ ULONG PropertyId,
              _Out_writes_(Capacity) PVOID Buffer, _In_ ULONG Capacity)
{
    if (Set == NULL || Buffer == NULL || Capacity == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    State->PropertySets++;
    (VOID)PropertyId;
    (VOID)g_CategoryGuid;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MkPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR propertyBuffer[16];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Mk, sizeof(g_Mk));
    KeInitializeSpinLock(&g_Mk.Lock);
    ExInitializeRundownProtection(&g_Mk.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_KS,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mk.Self = deviceObject;

    /* One virtual filter with an input pin and an output pin, both connected. */
    (VOID)MkCreateFilter(&g_Mk, &g_CategoryGuid, L"Virtual Source");
    (VOID)MkAddPin(&g_Mk, 0, 0, FALSE, 1);
    (VOID)MkAddPin(&g_Mk, 0, 1, TRUE, 1);
    g_Mk.Filters[0].Pins[0].Connected = TRUE;
    g_Mk.Filters[0].Pins[1].Connected = TRUE;

    (VOID)MkStream(&g_Mk, 0, 1, 4096);
    RtlZeroMemory(propertyBuffer, sizeof(propertyBuffer));
    (VOID)MkPropertySet(&g_Mk, &g_CategoryGuid, 1, propertyBuffer, sizeof(propertyBuffer));

    (VOID)g_DosDevicesRoot;
    g_Mk.Registered = TRUE;
    /* The ks.sys registration is a GAP: ks.h is not in this header set, so it is recorded rather
     * than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MkPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MkPassThrough;
    return STATUS_SUCCESS;
}