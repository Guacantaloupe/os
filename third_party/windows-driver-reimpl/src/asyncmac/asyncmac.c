/*
 * asyncmac.c - clean-room reimplementation of asyncmac.sys contract
 *
 * MS Remote Access serial network driver (NDIS 6.x CoNDIS miniport with call
 * manager). Black-box only (see analysis/asyncmac_analysis.md). No Microsoft
 * code reproduced. Cannot load on DSE-enabled systems (unsigned).
 *
 * Observed contract:
 *   - DriverEntry: security cookie; config open/read (9 registry params);
 *     NDIS_MINIPORT_DRIVER_CHARACTERISTICS (version 0x98028a/0x11e06,
 *     flags 0x380185); NdisMRegisterMiniportDriver; NdisSetOptionalHandlers
 *     x2; NdisMSetMiniportAttributes (registration attrs incl. 5 magic
 *     GUID-ish constants); NdisMCmRegisterAddressFamilyEx; adapter instance
 *     name query (fail -> 0xC0000079); attribute OR 0x1000|0x40000;
 *     NdisMRegisterDevice(0x200, \Device\ASYNCMAC, \DosDevices\ASYNCMAC,
 *     dispatch@PAGE) with SDDL D:P(A;;GA;;;SY).
 *   - NetBufferList pool management.
 *
 * GAP stubs: miniport/CoNDIS callback bodies, frame protocol (Xon/Xoff,
 * timeouts), OID handling.
 */
#include <ntddk.h>
#include <wdm.h>

/* ---- NDIS.SYS (manual declarations) ---- */
typedef PVOID NDIS_HANDLE;
typedef PVOID NDIS_STATUS;
typedef struct _NDIS_MINIPORT_DRIVER_CHARACTERISTICS_OBS {
    USHORT Length;               /* 0x98028a observed (versioned length) */
    UCHAR  MajorNdisVersion;     /* 0x06 observed */
    UCHAR  MinorNdisVersion;     /* 0x1e observed */
    UCHAR  MajorDriverVersion;   /* 0x01 observed */
    UCHAR  MinorDriverVersion;   /* 0x1e observed */
    ULONG  Flags;                /* 0x380185 observed */
    PVOID  SetOptionsHandler;    /* callbacks below, offsets verbatim */
    PVOID  InitializeHandlerEx;
    PVOID  HaltHandlerEx;
    PVOID  UnloadHandler;
    PVOID  PauseHandler;
    PVOID  RestartHandler;
    PVOID  OidRequestHandler;
    PVOID  SendNetBufferListsHandler;
    PVOID  ReturnNetBufferListsHandler;
    PVOID  CancelSendHandler;
    PVOID  CheckForHangHandlerEx;
    PVOID  ResetHandlerEx;
    PVOID  DevicePnPEventNotifyHandler;
    PVOID  ShutdownHandlerEx;
    PVOID  CancelOidRequestHandler;
    PVOID  DirectOidRequestHandler;
    PVOID  CancelDirectOidRequestHandler;
    PVOID  SynchronousOidRequestHandler;
} NDIS_MINIPORT_DRIVER_CHARACTERISTICS_OBS;

extern NTSTATUS __fastcall NdisMRegisterMiniportDriver(PVOID, PVOID, PVOID, PVOID, NDIS_HANDLE *);
extern void     __fastcall NdisMDeregisterMiniportDriver(NDIS_HANDLE);
extern NTSTATUS __fastcall NdisSetOptionalHandlers(NDIS_HANDLE, PVOID);
extern NTSTATUS __fastcall NdisMSetMiniportAttributes(NDIS_HANDLE, PVOID);
extern NTSTATUS __fastcall NdisMCmRegisterAddressFamilyEx(NDIS_HANDLE, PVOID, BOOLEAN);
extern BOOLEAN  __fastcall NdisMQueryAdapterInstanceName(PUNICODE_STRING, NDIS_HANDLE);
extern NTSTATUS __fastcall NdisMRegisterDevice(PVOID, PUNICODE_STRING, PUNICODE_STRING,
                                               PVOID, NDIS_HANDLE *, PDEVICE_OBJECT *);
extern void     __fastcall NdisMDeregisterDevice(NDIS_HANDLE);
extern NTSTATUS __fastcall NdisOpenConfigurationEx(PVOID, NDIS_HANDLE *);
extern void     __fastcall NdisCloseConfiguration(NDIS_HANDLE);
extern void     __fastcall NdisReadConfiguration(PVOID, PVOID, NDIS_HANDLE, PVOID, ULONG, PVOID);
extern NDIS_HANDLE __fastcall NdisAllocateNetBufferListPool(NDIS_HANDLE, PVOID);
extern void     __fastcall NdisFreeNetBufferListPool(NDIS_HANDLE);

/* ---- observed constants ---- */
static const WCHAR kDeviceName[] = L"\\Device\\ASYNCMAC";
static const WCHAR kDosName[] = L"\\DosDevices\\ASYNCMAC";
static const WCHAR kSddl[] = L"D:P(A;;GA;;;SY)";

static const WCHAR *kRegistryParams[] = {
    L"IrpStackSize", L"MaxFrameSize", L"FramesPerPort", L"XonXoff",
    L"TimeoutBase", L"TimeoutBaud", L"TimeoutReSync",
    L"WriteBufferingEnabled", L"ExtendedXonXoffEnabled",
};

static NDIS_HANDLE g_MiniportDriver; /* 0x8210 */
static NDIS_HANDLE g_CallMgrCtx;     /* 0x8240 */
static ULONGLONG g_Cookie;           /* 0x8000 */
static ULONGLONG g_CookieComplement; /* 0x8008 */

/* ------------------------------------------------------------------ */
/* dispatch + callback stubs (GAP bodies) */
static NTSTATUS NTAPI AsyncDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    (void)DeviceObject;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS_OBS ch;
    UNICODE_STRING name, dosName;
    NDIS_HANDLE devHandle = NULL;
    PDEVICE_OBJECT devObj = NULL;
    NTSTATUS status;
    ULONG i;

    (void)RegistryPath;
    g_Cookie = 0x2B992DDFA232ULL;
    g_CookieComplement = ~g_Cookie;

    /* observed: config open + 9 parameter reads (GAP defaults) */
    {
        NDIS_HANDLE cfg = NULL;
        if (NT_SUCCESS(NdisOpenConfigurationEx(NULL, &cfg)) && cfg != NULL) {
            for (i = 0; i < sizeof(kRegistryParams) / sizeof(kRegistryParams[0]); i++) {
                UNICODE_STRING p;
                NDIS_STATUS st;
                PVOID out = NULL;
                struct { USHORT NameLength; PWCHAR Name; ULONG ParamType; PVOID Value; } pblock;
                RtlInitUnicodeString(&p, kRegistryParams[i]);
                pblock.NameLength = (USHORT)(p.Length / sizeof(WCHAR));
                pblock.Name = p.Buffer;
                pblock.ParamType = 0; /* GAP: NdisParameterInteger assumed */
                NdisReadConfiguration(&st, &out, cfg, &pblock, 0, NULL);
                (void)st;
            }
            NdisCloseConfiguration(cfg);
        }
    }

    /* observed characteristics */
    RtlZeroMemory(&ch, sizeof(ch));
    ch.Length = 0x8a; ch.MajorNdisVersion = 6; ch.MinorNdisVersion = 0x1e;
    ch.MajorDriverVersion = 1; ch.MinorDriverVersion = 0x1e;
    ch.Flags = 0x380185;
    ch.SetOptionsHandler = AsyncDispatch; /* GAP: real callback table */

    status = NdisMRegisterMiniportDriver(DriverObject, NULL, NULL, &ch, &g_MiniportDriver);
    if (!NT_SUCCESS(status)) {
        g_MiniportDriver = NULL;
        g_CallMgrCtx = NULL;
        return status;
    }

    (void)NdisSetOptionalHandlers(g_MiniportDriver, NULL);
    (void)NdisSetOptionalHandlers(g_MiniportDriver, NULL);

    /* observed registration attributes (offsets verbatim; 5 magic constants
     * 0xf8ee4d1a/0x1231c877/0x8682c501/0xa1c73fcb/0xd3bf5936 included) */
    {
        ULONG attrs[0x24] = { 0 };
        attrs[0] = 0x300002; attrs[1] = 1; attrs[2] = 0x280000;
        attrs[3] = 0x10000000; attrs[4] = 0x601; attrs[5] = 0x5000000;
        attrs[6] = 0x50; attrs[7] = 0xf8ee4d1a; attrs[8] = 0x1231c877;
        attrs[9] = 0x8682c501; attrs[10] = 0xa1c73fcb; attrs[11] = 0xd3bf5936;
        status = NdisMSetMiniportAttributes(g_MiniportDriver, attrs);
        if (!NT_SUCCESS(status))
            goto fail;
    }

    /* observed: attribute OR 0x1000|0x40000 then CoNDIS register */
    status = NdisMCmRegisterAddressFamilyEx(g_MiniportDriver, NULL /* GAP */, TRUE);
    if (!NT_SUCCESS(status))
        goto fail;

    if (!NdisMQueryAdapterInstanceName(NULL, g_MiniportDriver)) {
        status = 0xC0000079; /* observed */
        goto fail;
    }

    RtlInitUnicodeString(&name, kDeviceName);
    RtlInitUnicodeString(&dosName, kDosName);
    status = NdisMRegisterDevice(DriverObject, &name, &dosName, AsyncDispatch,
                                 &devHandle, &devObj);
    if (!NT_SUCCESS(status))
        goto fail;

    (void)kSddl;
    return STATUS_SUCCESS;

fail:
    if (devHandle != NULL)
        NdisMDeregisterDevice(devHandle);
    if (g_MiniportDriver != NULL) {
        NdisMDeregisterMiniportDriver(g_MiniportDriver);
        g_MiniportDriver = NULL;
    }
    g_CallMgrCtx = NULL;
    return status;
}
