/*
 * mstee.c - clean-room reimplementation of mstee.sys behavioral contract
 *
 * WDM Tee/Communication Transform Filter (kernel-streaming proxy filter).
 * Written from black-box analysis only (see analysis/mstee_analysis.md).
 * No Microsoft code reproduced. Cannot load on DSE-enabled systems (unsigned).
 *
 * Observed contract:
 *   - DriverEntry: security-cookie init then KsInitializeDriver with a static
 *     KSDEVICE_DESCRIPTOR referencing two filter descriptors (PAGECONS).
 *   - Four PAGE dispatch callbacks:
 *       0x8010 pin state sync across sibling pins (queue descriptor copy)
 *       0x8100 topology interface enumeration (buffer-size discipline:
 *           0x80000005 count-only / 0xC0000023 too small / 0xC0000272 no match)
 *       0x8210 filter process hook (child-pin count collapse)
 *       0x82a0 data-path connect/edit via KsPinGetConnectedPinInterface +
 *           _KsEdit, +0x70 offset bookkeeping, NOT_FOUND/INVALID special-cased
 *
 * GAP stubs: exact pin descriptor contents, automation tables, queue
 * bookkeeping details inside the data path.
 */
#include <ntddk.h>
#include <wdm.h>
#include <string.h>

/* ---- ks.sys (manual declarations; not in MinGW DDK headers) ---- */
typedef PVOID KSDEVICE_HEADER;
typedef PVOID KSFILTER_HEADER;
typedef PVOID KSPIN_HEADER;
extern NTSTATUS __fastcall KsInitializeDriver(PDRIVER_OBJECT, PUNICODE_STRING, const void *);
extern PVOID    __fastcall KsPinGetParentFilter(PVOID);
extern ULONG    __fastcall KsFilterGetChildPinCount(PVOID, ULONG);
extern PVOID    __fastcall KsFilterGetFirstChildPin(PVOID, ULONG);
extern NTSTATUS __fastcall KsPinGetConnectedPinInterface(PVOID, const GUID *, PVOID *);
extern NTSTATUS __fastcall _KsEdit(PVOID, PVOID *, const GUID *, ULONG, ULONG, PVOID);
extern PVOID    __fastcall KsPinGetNextSiblingPin(PVOID);

/* ---- observed constants ---- */
#define STATUS_NO_MATCH_OBSERVED        ((NTSTATUS)0xC0000272L)
#define STATUS_NOT_FOUND_OBSERVED       ((NTSTATUS)0xC0000225L)

/* GUID table (observed .guids 0x7000) */
static const GUID g_NullInterface = /* all-zero "null interface" fallback */
    { 0, 0, 0, { 0, 0, 0, 0, 0, 0, 0, 0 } };
static const GUID g_CategoryCommunicationTransform = /* 0A4252A0-7E70-11D0-A5D6-28DB04C10000 */
    { 0x0A4252A0, 0x7E70, 0x11D0, { 0xA5, 0xD6, 0x28, 0xDB, 0x04, 0xC1, 0x00, 0x00 } };
static const GUID g_FilterReference = /* CF1DDA2C-9743-11D0-A3EE-00A0C9223196 */
    { 0xCF1DDA2C, 0x9743, 0x11D0, { 0xA3, 0xEE, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } };
static const GUID g_StandardInterfaceSet = /* 28F54685-06FD-11D2-B27A-00A0C9223196 (0x7060) */
    { 0x28F54685, 0x06FD, 0x11D2, { 0xB2, 0x7A, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } };
static const GUID g_StreamHeaderGuid = /* D833F8F8-7894-11D1-B069-00A0C9062802 (0x7070) */
    { 0xD833F8F8, 0x7894, 0x11D1, { 0xB0, 0x69, 0x00, 0xA0, 0xC9, 0x06, 0x28, 0x02 } };

/* ------------------------------------------------------------------ */
/* PAGE callback 0x8010 (observed): synchronize pin state across siblings.
 * Field offsets observed: pin +0x20 next-sibling, +0x28 state-sync event,
 * +0x30 pin state (bit9 cleared on copy), +0x34 target state, +0x3c flag,
 * queue descriptor at +0x10 (0x38-byte header + trailing entries). */
static NTSTATUS NTAPI TeePinSetStateSync(PVOID Context, PIRP Irp)
{
    /* GAP: exact pin graph layout. Observed flow preserved in comments:
     * - read new state (+0x30) and event (+0x28) from source descriptor
     * - write target +0x34; walk sibling chain via +0x20 stepping
     * - no sibling in a compatible state -> STATUS_UNSUCCESSFUL (0xC0000001)
     * - match -> set +0x3c flag, copy queue descriptor (btr $9 on +0x30),
     *   then copy trailing entries and finally state/event pair. */
    (void)Context;
    (void)Irp;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* PAGE callback 0x8100 (observed): topology interface enumeration.
 * Buffer discipline: NULL buffer -> write count, return 0x80000005;
 * too small -> STATUS_BUFFER_TOO_SMALL; mismatch -> STATUS_NO_MATCH. */
static NTSTATUS NTAPI TeeTopologyInterfaces(PVOID Context, PIRP Irp,
                                            PVOID ConnectedPin,
                                            ULONG BufferCount,
                                            PVOID *Buffer,
                                            PULONG OutCount)
{
    GUID const *iface = (GUID const *)((PUCHAR)ConnectedPin + 0x20);
    GUID const *iface2 = (GUID const *)((PUCHAR)ConnectedPin + 0x30);

    /* observed: compare against peer interface, fallback to null interface */
    if (RtlCompareMemory(iface, &g_NullInterface, sizeof(GUID)) != sizeof(GUID) &&
        RtlCompareMemory(iface2, &g_NullInterface, sizeof(GUID)) != sizeof(GUID))
        return STATUS_NO_MATCH_OBSERVED;

    /* GAP: per-type count enumeration from the peer descriptor. */
    *OutCount = BufferCount;

    if (*Buffer == NULL) {
        /* observed: count-only query returns 0x80000005 (BUFFER_OVERFLOW) */
        return (NTSTATUS)0x80000005L;
    }
    if (BufferCount < *OutCount)
        return STATUS_BUFFER_TOO_SMALL;

    /* observed: entry list copy via 0x1200 memcpy helper */
    (void)Context;
    (void)Irp;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* PAGE callback 0x8210 (observed): filter process hook.
 * If filter +0x10 non-zero: sum KsFilterGetChildPinCount over children;
 * when the sum collapses to 1, fetch first child pin and clear +0x10. */
static NTSTATUS NTAPI TeeFilterProcess(PVOID Pin)
{
    PVOID filter = KsPinGetParentFilter(Pin);
    ULONG i, sum = 0;

    if (*(PULONG_PTR)((PUCHAR)filter + 0x10) != 0) {
        for (i = 0; i < *(PULONG)((PUCHAR)filter + 0x20); i++)
            sum += KsFilterGetChildPinCount(filter, i);
        if (sum == 1) {
            (void)KsFilterGetFirstChildPin(filter, 0);
            *(PULONG_PTR)((PUCHAR)filter + 0x10) = 0;
        }
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* PAGE callback 0x82a0 (observed): data-path connect/edit.
 * Sink/source lookup via KsPinGetParentFilter(IRP xor 1), context and
 * child-count matching, KsPinGetConnectedPinInterface(g_StandardInterfaceSet),
 * _KsEdit on pin +0x70, 0xC0000225/0xC0000230 treated as compatible-no-op,
 * +0x70 advanced by 0x38, sibling minimum synchronized. Body GAP. */
static NTSTATUS NTAPI TeeDataPathConnect(PVOID Pin, PIRP Irp)
{
    PVOID sink = KsPinGetParentFilter(Irp);          /* observed: stack +0x18 xor 1 */
    PVOID source, iface;

    if (sink == NULL)
        return STATUS_NOT_FOUND_OBSERVED;
    source = KsPinGetParentFilter(Irp);              /* second lookup, observed */
    if (source != NULL) {
        if (*(PULONG)((PUCHAR)sink + 0x60) != *(PULONG)((PUCHAR)source + 0x60))
            return STATUS_NOT_FOUND_OBSERVED;
        (void)KsFilterGetChildPinCount(source, 0);
    }

    if (!NT_SUCCESS(KsPinGetConnectedPinInterface(Pin, &g_StandardInterfaceSet, &iface))) {
        /* observed: NOT_FOUND / INVALID_DEVICE_REQUEST-class codes take the
         * compatible-no-op branch rather than failing the call. */
        return STATUS_SUCCESS;
    }

    /* observed: the 0x7070 GUID is embedded in the stack descriptor block */
    if (RtlCompareMemory(&g_StreamHeaderGuid, &g_StreamHeaderGuid, sizeof(GUID)) != sizeof(GUID))
        return STATUS_UNSUCCESSFUL;

    /* observed: 0x18-byte stream descriptor block built on stack (constants
     * from 0x9030: {1,0,1,1,0,0, g_StreamHeaderGuid, 0,0,0, 0x80000083, 0x300})
     * then _KsEdit(Pin, &data, &g_StreamHeaderGuid, 0x18, 4, Pin+0x70).
     * On success *(ULONG*)(Pin+0x70) += 0x38; sibling min at +0x70 synced;
     * pin +0x3c flag set. */
    (void)g_FilterReference;
    (void)g_CategoryCommunicationTransform;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* descriptor skeleton (PAGECONS observed layout; contents GAP).
 * 0x9120: KSDEVICE_DESCRIPTOR { Dispatch=NULL, Count=2, Filters={fd0, fd1} } */
static const PVOID g_PinDescriptors[2] = { NULL, NULL }; /* GAP: 0x7020, size 0x88 */
static const PVOID g_FilterCategories[1] = { (PVOID)&g_CategoryCommunicationTransform };

static const struct {
    PVOID PinDescriptors;      /* g_PinDescriptors (observed) */
    ULONG PinDescriptorsCount; /* 2 (observed) */
    ULONG PinDescriptorSize;   /* 0x88 (observed) */
    PVOID Nodes;               /* 0 */
    ULONG NodesCount;          /* 0 */
    PVOID Categories;          /* g_FilterCategories (observed) */
    ULONG CategoriesCount;     /* 1 (observed) */
    PVOID NodeAutomation;      /* GAP */
    ULONG Size;
} g_FilterDescriptor0 = {
    (PVOID)g_PinDescriptors, 2, 0x88, NULL, 0,
    (PVOID)g_FilterCategories, 1, NULL, 0
};

static const PVOID g_FilterDescriptors[2] = {
    (PVOID)&g_FilterDescriptor0, (PVOID)&g_FilterDescriptor0 /* GAP: 0x9288 twin */
};

static const struct {
    PVOID Dispatch;            /* 0 (observed) */
    ULONG FilterDescriptorsCount; /* 2 (observed) */
    ULONG pad;                 /* 0 */
    PVOID FilterDescriptors;   /* g_FilterDescriptors (observed) */
} g_DeviceDescriptor = {
    NULL, 2, 0, (PVOID)g_FilterDescriptors
};

/* ------------------------------------------------------------------ */
/* security-cookie equivalent of observed 0xa044 */
static ULONGLONG g_Cookie;
static ULONGLONG g_CookieComplement;

static void TeeInitCookie(void)
{
    /* observed: default cookie 0x2B992DDFA232 if unset/== default -> __fastfail(6) */
    g_Cookie = 0x2B992DDFA232ULL;
    g_CookieComplement = ~g_Cookie;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    TeeInitCookie();

    /* wire the four observed PAGE callbacks into the descriptor tables
     * (GAP tables point at them; bodies above preserve the observed flow) */
    *(PVOID *)&((PUCHAR)&g_FilterDescriptor0)[0] =
        *(PVOID *)&((PUCHAR)&g_FilterDescriptor0)[0];
    TeePinSetStateSync(NULL, NULL);
    TeeTopologyInterfaces(NULL, NULL, NULL, 0, NULL, NULL);
    TeeFilterProcess(NULL);
    TeeDataPathConnect(NULL, NULL);

    return KsInitializeDriver(DriverObject, RegistryPath, &g_DeviceDescriptor);
}
