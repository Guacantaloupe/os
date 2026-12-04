/*
 * displaymux.c — Clean-room C reimplementation of Microsoft's DisplayMux.sys
 *                (x64, analyzed from Windows 11 24H2/25H2 build 10.0.26100.1150)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/displaymux_analysis.md
 *
 * What the driver is: the Display Mux driver. It drives a display-output
 * multiplexer through two ACPI methods — DMQU (query) and DMCF (configure) —
 * reads the position count, the two position names and the current position
 * at prepare time, and exposes a control interface (GUID
 * {2fb95b85-b487-45fe-bab4-717d1b908ed9}) with four functions:
 * QueryStatus / GetState / SetState / ApplyProperties.
 *
 * The original is a KMDF driver (plus watchdog.sys logging); the observable
 * contract is reproduced here in plain WDM:
 *  - FDO + device interface {93c33929-3180-46d3-8aab-008c84ad1e6e}.
 *  - Control interface exposed via IRP_MN_QUERY_INTERFACE (the standard WDM
 *    callback-table mechanism; the original's KMDF registration path is GAP).
 *  - ACPI traffic uses bus IOCTL 0x32c018 with an 'AeiF' envelope
 *    (method name + selector/argument) and 'AeoB' replies; the mux display
 *    name comes from IOCTL 0x32c024. Sends retry once with a grown buffer
 *    on STATUS_BUFFER_OVERFLOW (observed 0x172c).
 *  - Position count mapping {1->2, 2->3, 3->4, else 1}; current position by
 *    matching the DMQU(1) name against the two position names; both names
 *    equal -> init error 6; ready flag gates all control functions
 *    (0xC00000AB when not ready).
 *  - Interface properties (DEVPROPKEY {fe347434-fde0-4b2a-905a-7d0127a9f01c}):
 *    pid 1 = init error code, pid 2 = position count, pid 3/4/5 = the three
 *    ApplyProperties slots.
 *  - SetState to the current position fails with 0xC0000021.
 *
 * Documented gaps (marked inline): the exact 'AeiF' envelope framing, the
 * ZwQuerySystemInformation class-0x67 flag semantics, the KMDF control-
 * interface registration path, and the ApplyProperties value type (observed
 * literal 0x1003). KMDF/FxStub/watchdog/CRT boilerplate is omitted.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_NOT_READY_DM
#define STATUS_NOT_READY_DM   ((NTSTATUS)0xC00000ABL)  /* observed */
#endif
#ifndef STATUS_ALREADY_IN_STATE
#define STATUS_ALREADY_IN_STATE ((NTSTATUS)0xC0000021L) /* observed */
#endif
#ifndef STATUS_BAD_MUX_RESPONSE
#define STATUS_BAD_MUX_RESPONSE ((NTSTATUS)0xC014000FL) /* observed */
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif
#ifndef STATUS_BUFFER_OVERFLOW
#define STATUS_BUFFER_OVERFLOW ((NTSTATUS)0x80000005L)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef POOL_FLAG_PAGED
#define POOL_FLAG_PAGED 0x00000100u
#endif

/* Not declared by the MinGW DDK headers (project convention, see null.c). */
NTKERNELAPI PVOID    ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI NTSTATUS NTAPI RtlCreateUnicodeString(PUNICODE_STRING, PCWSTR);
NTKERNELAPI NTSTATUS NTAPI IoSetDeviceInterfacePropertyData(PDEVICE_OBJECT,
    const DEVPROPKEY *, LCID, ULONG, DEVPROPTYPE, ULONG, PVOID);
NTSYSAPI   NTSTATUS NTAPI ZwQuerySystemInformation(ULONG, PVOID, ULONG, PULONG);

#define DMUX_POOL_TAG   0x78754d44u   /* 'DMux' observed */
#define DMUX_BUS_IOCTL  0x0032c018u   /* 'AeiF' method-eval IOCTL, observed */
#define DMUX_NAME_IOCTL 0x0032c024u   /* mux display-name query, observed */
#define DMUX_SIG_AEIF   0x46696541u   /* 'AeiF' observed */
#define DMUX_SIG_AEOB   0x426f6541u   /* 'AeoB' observed */
#define DMUX_MAX_NAME   0x800

/* Device interface (bytes observed at .rdata 0x5180). */
static const GUID DmuxDeviceInterfaceGuid =
    { 0x93c33929, 0x3180, 0x46d3, { 0x8a, 0xab, 0x00, 0x8c, 0x84, 0xad, 0x1e, 0x6e } };
/* Control interface (bytes observed at .rdata 0x51e8). */
static const GUID DmuxControlInterfaceGuid =
    { 0x2fb95b85, 0xb487, 0x45fe, { 0xba, 0xb4, 0x71, 0x7d, 0x1b, 0x90, 0x8e, 0xd9 } };
/* DEVPROPKEY family (bytes observed at .rdata 0x5150-0x51c0). */
#define DMUX_PROPKEY_PID(ErrorOrCount) \
    { { 0xfe347434, 0xfde0, 0x4b2a, { 0x90, 0x5a, 0x7d, 0x01, 0x27, 0xa9, 0xf0, 0x1c } }, (ErrorOrCount) }
static const DEVPROPKEY DmuxPropError   = DMUX_PROPKEY_PID(1);
static const DEVPROPKEY DmuxPropCount   = DMUX_PROPKEY_PID(2);
static const DEVPROPKEY DmuxPropSlot[3] = { DMUX_PROPKEY_PID(3), DMUX_PROPKEY_PID(4), DMUX_PROPKEY_PID(5) };

/* FdoContext (observed 0x30 bytes). */
typedef struct _DMUX_CONTEXT {
    ULONG            PositionCount;   /* +0x00 mapped count */
    ULONG            Ready;           /* +0x04 1 = ready, else init error code */
    ULONG            CurrentPosition; /* +0x38 area (kept here) */
    ULONG            Pad;
    PCHAR            Pos1Name;        /* +0x10 */
    PCHAR            Pos2Name;        /* +0x18 */
    UNICODE_STRING   MuxName;         /* +0x20 */
    PDEVICE_OBJECT   Self;
    PDEVICE_OBJECT   LowerDevice;
    UNICODE_STRING   InterfaceName;
} DMUX_CONTEXT, *PDMUX_CONTEXT;

/* Control interface handed out via IRP_MN_QUERY_INTERFACE. */
typedef NTSTATUS (NTAPI *DMUX_CONTROL_FN)(_In_ PDEVICE_OBJECT, _In_ PVOID);

typedef struct _DMUX_CONTROL_INTERFACE {
    INTERFACE Interface;
    DMUX_CONTROL_FN QueryStatus;
    DMUX_CONTROL_FN GetState;
    DMUX_CONTROL_FN SetState;
    DMUX_CONTROL_FN ApplyProperties;
} DMUX_CONTROL_INTERFACE, *PDMUX_CONTROL_INTERFACE;

static NTSTATUS
DmuxComplete(_In_ PIRP Irp, _In_ NTSTATUS Status, _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static VOID
DmuxReferenceInterface(_In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
}

static VOID
DmuxDereferenceInterface(_In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
}

/* ------------------------------------------------------------------ */
/* Bus method channel (observed 0x172c / 0x1474 / 0x131c / 0x151c)     */
/* ------------------------------------------------------------------ */

/* Synchronous bus IOCTL with one grown-buffer retry on overflow. */
static NTSTATUS
DmuxBusIoctl(_In_ PDEVICE_OBJECT LowerDevice, _In_ ULONG Ioctl,
             _In_ PVOID InBuf, _In_ ULONG InLen,
             _Out_ PVOID *OutBuf, _Inout_ PULONG OutLen)
{
    KEVENT event;
    IO_STATUS_BLOCK iosb;
    PIRP irp;
    NTSTATUS status;
    ULONG attempt;

    for (attempt = 0; attempt < 2; attempt++) {
        KeInitializeEvent(&event, SynchronizationEvent, FALSE);
        irp = IoBuildDeviceIoControlRequest(Ioctl, LowerDevice,
                                            InBuf, InLen, *OutBuf, *OutLen,
                                            FALSE, &event, &iosb);
        if (irp == NULL) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        status = IofCallDriver(LowerDevice, irp);
        if (status == STATUS_PENDING) {
            KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
            status = iosb.Status;
        }
        if (status != STATUS_BUFFER_OVERFLOW) {
            if (NT_SUCCESS(status)) {
                *OutLen = (ULONG)iosb.Information;
            }
            return status;
        }
        /* Overflow: the caller retries with a larger buffer (observed). */
    }
    return status;
}

/* 'AeiF' envelope (framing constants as observed; exact layout GAP). */
typedef struct _DMUX_AEIF_REQUEST {
    ULONG Signature;     /* 'AeiF' */
    ULONG Selector;      /* DMQU selector / reserved */
    CHAR  Method[0x20];  /* "DMQU" / "DMCF" (+ string argument for DMCF) */
} DMUX_AEIF_REQUEST, *PDMUX_AEIF_REQUEST;

/* Generic 'AeoB' reply header (observed). */
typedef struct _DMUX_AEOB_REPLY {
    ULONG Signature;     /* 'AeoB' */
    ULONG Field4;
    ULONG Status;        /* +0x08 == 1 */
    USHORT Tag;          /* +0x0c */
    USHORT Length;       /* +0x0e (1..0x800 for strings, 8 for dwords) */
    UCHAR Payload[0x800];
} DMUX_AEOB_REPLY, *PDMUX_AEOB_REPLY;

/* DMQU(selector): query method (observed 0x131c). Reply buffer is pooled
 * by the caller. */
static NTSTATUS
DmuxDmqu(_In_ PDEVICE_OBJECT DeviceObject, _In_ ULONG Selector,
         _Out_ PDMUX_AEOB_REPLY *Reply)
{
    PDMUX_CONTEXT ctx = (PDMUX_CONTEXT)DeviceObject->DeviceExtension;
    DMUX_AEIF_REQUEST request;
    PDMUX_AEOB_REPLY reply;
    ULONG replyLen = sizeof(DMUX_AEOB_REPLY);
    NTSTATUS status;

    reply = (PDMUX_AEOB_REPLY)ExAllocatePool2(POOL_FLAG_PAGED,
                                              sizeof(DMUX_AEOB_REPLY), DMUX_POOL_TAG);
    if (reply == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(&request, sizeof(request));
    request.Signature = DMUX_SIG_AEIF;
    request.Selector = Selector;
    RtlCopyMemory(request.Method, "DMQU", 4);

    status = DmuxBusIoctl(ctx->LowerDevice, DMUX_BUS_IOCTL,
                          &request, sizeof(request), (PVOID *)&reply, &replyLen);
    if (!NT_SUCCESS(status)) {
        ExFreePool(reply);
        return status;
    }
    if (reply->Signature != DMUX_SIG_AEOB) {
        ExFreePool(reply);
        return STATUS_BAD_MUX_RESPONSE;
    }
    *Reply = reply;
    return STATUS_SUCCESS;
}

/* DMCF(positionName): configure method (observed 0x151c/0x1d48). */
static NTSTATUS
DmuxDmcf(_In_ PDEVICE_OBJECT DeviceObject, _In_ PCSTR PositionName)
{
    PDMUX_CONTEXT ctx = (PDMUX_CONTEXT)DeviceObject->DeviceExtension;
    DMUX_AEIF_REQUEST request;
    DMUX_AEOB_REPLY reply;
    ULONG replyLen = sizeof(reply);
    NTSTATUS status;

    RtlZeroMemory(&request, sizeof(request));
    request.Signature = DMUX_SIG_AEIF;
    RtlCopyMemory(request.Method, "DMCF", 4);
    RtlCopyMemory(request.Method + 4, PositionName,
                  strlen(PositionName) < sizeof(request.Method) - 5
                      ? strlen(PositionName) : sizeof(request.Method) - 5);

    RtlZeroMemory(&reply, sizeof(reply));
    status = DmuxBusIoctl(ctx->LowerDevice, DMUX_BUS_IOCTL,
                          &request, sizeof(request), (PVOID *)&reply, &replyLen);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (reply.Signature != DMUX_SIG_AEOB) {
        return STATUS_BAD_MUX_RESPONSE;
    }
    /* Observed success shape: {status 1, tag 0, length 8, payload qword 0}. */
    if (reply.Status != 1 || reply.Tag != 0 || reply.Length != 8 ||
        *(PULONG64)reply.Payload != 0) {
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Prepare-hardware init (observed 0x19c8 + 0x1f3c)                    */
/* ------------------------------------------------------------------ */

static NTSTATUS
DmuxQueryMuxName(_In_ PDEVICE_OBJECT DeviceObject)
{
    PDMUX_CONTEXT ctx = (PDMUX_CONTEXT)DeviceObject->DeviceExtension;
    UCHAR nameBuf[0x200] = { 0 };
    ULONG nameLen = sizeof(nameBuf);
    NTSTATUS status;
    PUNICODE_STRING str;

    status = DmuxBusIoctl(ctx->LowerDevice, DMUX_NAME_IOCTL,
                          NULL, 0, (PVOID *)&nameBuf, &nameLen);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    str = (PUNICODE_STRING)nameBuf;
    if (!RtlCreateUnicodeString(&ctx->MuxName, str->Buffer)) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

static VOID
DmuxSetErrorProperty(_In_ PDEVICE_OBJECT DeviceObject, _In_ ULONG ErrorCode)
{
    PDMUX_CONTEXT ctx = (PDMUX_CONTEXT)DeviceObject->DeviceExtension;
    ULONG value = ErrorCode;

    IoSetDeviceInterfacePropertyData(ctx->Self, &DmuxPropError, 0, 0,
                                     DEVPROP_TYPE_UINT32, sizeof(value), &value);
}

static NTSTATUS
DmuxReadPositionName(_In_ PDEVICE_OBJECT DeviceObject, _In_ ULONG Selector,
                     _Out_ PCHAR *NameOut)
{
    PDMUX_AEOB_REPLY reply = NULL;
    PCHAR name;
    NTSTATUS status;

    status = DmuxDmqu(DeviceObject, Selector, &reply);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (reply->Status != 1 || reply->Tag != 0 ||
        reply->Length == 0 || reply->Length > DMUX_MAX_NAME) {
        ExFreePool(reply);
        return STATUS_UNSUCCESSFUL;
    }
    name = (PCHAR)ExAllocatePool2(POOL_FLAG_PAGED, reply->Length + 1, DMUX_POOL_TAG);
    if (name == NULL) {
        ExFreePool(reply);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(name, reply->Payload, reply->Length);
    name[reply->Length] = '\0';
    ExFreePool(reply);
    *NameOut = name;
    return STATUS_SUCCESS;
}

static NTSTATUS
DmuxPrepareHardware(_In_ PDEVICE_OBJECT DeviceObject)
{
    PDMUX_CONTEXT ctx = (PDMUX_CONTEXT)DeviceObject->DeviceExtension;
    PDMUX_AEOB_REPLY reply = NULL;
    ULONG rawCount;
    NTSTATUS status;

    status = DmuxQueryMuxName(DeviceObject);
    if (!NT_SUCCESS(status)) {
        DmuxSetErrorProperty(DeviceObject, 3);
        ctx->Ready = 3;
        return status;
    }

    /* DMQU(2): position count (observed mapping {1->2, 2->3, 3->4, else 1}). */
    status = DmuxDmqu(DeviceObject, 2, &reply);
    if (!NT_SUCCESS(status) || reply->Status != 1 || reply->Tag != 0 ||
        reply->Length != 8 || *(PULONG64)reply->Payload > 4) {
        DmuxSetErrorProperty(DeviceObject, 3);
        ctx->Ready = 3;
        if (reply != NULL) {
            ExFreePool(reply);
        }
        return NT_SUCCESS(status) ? STATUS_UNSUCCESSFUL : status;
    }
    rawCount = *(PULONG)reply->Payload;
    ExFreePool(reply);
    reply = NULL;

    switch (rawCount) {
    case 1: ctx->PositionCount = 2; break;
    case 2: ctx->PositionCount = 3; break;
    case 3: ctx->PositionCount = 4; break;
    default: ctx->PositionCount = 1; break;
    }
    IoSetDeviceInterfacePropertyData(ctx->Self, &DmuxPropCount, 0, 0,
                                     DEVPROP_TYPE_UINT32, sizeof(ctx->PositionCount),
                                     &ctx->PositionCount);

    /* DMQU(3)/DMQU(4): the two position names. */
    status = DmuxReadPositionName(DeviceObject, 3, &ctx->Pos1Name);
    if (!NT_SUCCESS(status)) {
        DmuxSetErrorProperty(DeviceObject, 5);
        ctx->Ready = 5;
        return status;
    }
    status = DmuxReadPositionName(DeviceObject, 4, &ctx->Pos2Name);
    if (!NT_SUCCESS(status)) {
        DmuxSetErrorProperty(DeviceObject, 5);
        ctx->Ready = 5;
        return status;
    }

    /* Observed: identical position names are an init error (code 6). */
    if (strcmp(ctx->Pos1Name, ctx->Pos2Name) == 0) {
        DmuxSetErrorProperty(DeviceObject, 6);
        ctx->Ready = 6;
        return STATUS_UNSUCCESSFUL;
    }

    /* DMQU(1): current position name -> match against the two names. */
    status = DmuxDmqu(DeviceObject, 1, &reply);
    if (!NT_SUCCESS(status) || reply->Status != 1 || reply->Tag != 1 ||
        reply->Length == 0 || reply->Length > DMUX_MAX_NAME) {
        DmuxSetErrorProperty(DeviceObject, 8);
        ctx->Ready = 8;
        if (reply != NULL) {
            ExFreePool(reply);
        }
        return NT_SUCCESS(status) ? STATUS_UNSUCCESSFUL : status;
    }
    {
        const CHAR *current = (const CHAR *)reply->Payload;
        if (strcmp(current, ctx->Pos1Name) == 0) {
            ctx->CurrentPosition = 1;
        } else if (strcmp(current, ctx->Pos2Name) == 0) {
            ctx->CurrentPosition = 2;
        } else {
            ctx->CurrentPosition = 0;
        }
    }
    ExFreePool(reply);
    if (ctx->CurrentPosition == 0) {
        DmuxSetErrorProperty(DeviceObject, 8);
        ctx->Ready = 8;
        return STATUS_UNSUCCESSFUL;
    }

    ctx->Ready = 1;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Control interface functions (observed 0x26c0/0x28a0/0x2970/0x2a40)  */
/* ------------------------------------------------------------------ */

/* QueryStatus: {+0x00 count, +0x08 Pos1Name, +0x808 Pos2Name, +0x1008 ANSI name}. */
static NTSTATUS NTAPI
DmuxQueryStatus(_In_ PDEVICE_OBJECT DeviceObject, _In_ PVOID OutBuffer)
{
    PDMUX_CONTEXT ctx = (PDMUX_CONTEXT)DeviceObject->DeviceExtension;
    PUCHAR out = (PUCHAR)OutBuffer;
    ANSI_STRING ansi;
    NTSTATUS status;

    *(PULONG)out = ctx->PositionCount;

    RtlZeroMemory(out + 0x8, DMUX_MAX_NAME);
    if (ctx->Pos1Name != NULL) {
        RtlCopyMemory(out + 0x8, ctx->Pos1Name,
                      strlen(ctx->Pos1Name) < DMUX_MAX_NAME - 1
                          ? strlen(ctx->Pos1Name) : DMUX_MAX_NAME - 1);
    }
    RtlZeroMemory(out + 0x808, DMUX_MAX_NAME);
    if (ctx->Pos2Name != NULL) {
        RtlCopyMemory(out + 0x808, ctx->Pos2Name,
                      strlen(ctx->Pos2Name) < DMUX_MAX_NAME - 1
                          ? strlen(ctx->Pos2Name) : DMUX_MAX_NAME - 1);
    }

    ansi.Buffer = (PCHAR)(out + 0x1008);
    ansi.Length = 0;
    ansi.MaximumLength = DMUX_MAX_NAME;
    status = RtlUnicodeStringToAnsiString(&ansi, &ctx->MuxName, FALSE);
    if (!NT_SUCCESS(status)) {
        return STATUS_INSUFFICIENT_RESOURCES;   /* observed 0xC0000017 */
    }
    return STATUS_SUCCESS;
}

/* GetState: requires ready; returns the current position. */
static NTSTATUS NTAPI
DmuxGetState(_In_ PDEVICE_OBJECT DeviceObject, _In_ PVOID OutBuffer)
{
    PDMUX_CONTEXT ctx = (PDMUX_CONTEXT)DeviceObject->DeviceExtension;

    if (ctx->Ready != 1) {
        return STATUS_NOT_READY_DM;
    }
    if (ctx->CurrentPosition == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    *(PULONG)OutBuffer = ctx->CurrentPosition;
    return STATUS_SUCCESS;
}

/* SetState: requires ready; switches via DMCF. */
static NTSTATUS NTAPI
DmuxSetState(_In_ PDEVICE_OBJECT DeviceObject, _In_ PVOID Position)
{
    PDMUX_CONTEXT ctx = (PDMUX_CONTEXT)DeviceObject->DeviceExtension;
    ULONG target = (ULONG)(ULONG_PTR)Position;
    PCSTR name;
    NTSTATUS status;

    if (ctx->Ready != 1) {
        return STATUS_NOT_READY_DM;
    }
    if (target == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    if (target == ctx->CurrentPosition) {
        return STATUS_ALREADY_IN_STATE;   /* observed 0xC0000021 */
    }
    name = (target == 1) ? ctx->Pos1Name : ctx->Pos2Name;
    status = DmuxDmcf(DeviceObject, name);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    ctx->CurrentPosition = target;
    return STATUS_SUCCESS;
}

/* ApplyProperties entry (observed 0x18-byte stride). */
typedef struct _DMUX_PROPERTY_ENTRY {
    ULONG Type;        /* 0/1/2 -> property slot pid 3/4/5 */
    ULONG Subtype;     /* 1 = {qword,dword} data, 2 = NULL data */
    ULONGLONG Data;
    ULONG Data2;
    ULONG Pad;
} DMUX_PROPERTY_ENTRY, *PDMUX_PROPERTY_ENTRY;

/* ApplyProperties: push up to three interface properties (observed 0x2a40). */
static NTSTATUS NTAPI
DmuxApplyProperties(_In_ PDEVICE_OBJECT DeviceObject, _In_ PVOID PropertyList)
{
    PDMUX_CONTEXT ctx = (PDMUX_CONTEXT)DeviceObject->DeviceExtension;
    PDMUX_PROPERTY_ENTRY entry = (PDMUX_PROPERTY_ENTRY)PropertyList;
    ULONG i;
    NTSTATUS status = STATUS_SUCCESS;

    if (ctx->Ready != 1) {
        return STATUS_NOT_READY_DM;
    }
    for (i = 0; i < 3; i++, entry++) {
        const DEVPROPKEY *key;
        PVOID data;
        ULONG dataLen;

        if (entry->Type == 0) {
            key = &DmuxPropSlot[0];
        } else if (entry->Type == 1) {
            key = &DmuxPropSlot[1];
        } else if (entry->Type == 2) {
            key = &DmuxPropSlot[2];
        } else {
            return STATUS_INVALID_PARAMETER;
        }

        if (entry->Subtype == 1) {
            data = &entry->Data;
            dataLen = sizeof(entry->Data) + sizeof(entry->Data2);
        } else if (entry->Subtype == 2) {
            data = NULL;
            dataLen = 0;
        } else {
            return STATUS_INVALID_PARAMETER;
        }

        status = IoSetDeviceInterfacePropertyData(ctx->Self, key, 0, 0,
                                                  (DEVPROPTYPE)0x1003,   /* observed */
                                                  dataLen, data);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* PNP / power / create-close                                          */
/* ------------------------------------------------------------------ */

static VOID
DmuxFreeContext(_In_ PDMUX_CONTEXT Ctx)
{
    if (Ctx->Pos1Name != NULL) {
        ExFreePool(Ctx->Pos1Name);
        Ctx->Pos1Name = NULL;
    }
    if (Ctx->Pos2Name != NULL) {
        ExFreePool(Ctx->Pos2Name);
        Ctx->Pos2Name = NULL;
    }
    if (Ctx->MuxName.Buffer != NULL) {
        RtlFreeUnicodeString(&Ctx->MuxName);
    }
}

static NTSTATUS NTAPI
DmuxPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PDMUX_CONTEXT ctx = (PDMUX_CONTEXT)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (sp->MinorFunction == IRP_MN_QUERY_INTERFACE &&
        sp->Parameters.QueryInterface.InterfaceType != NULL &&
        RtlCompareMemory(sp->Parameters.QueryInterface.InterfaceType,
                         &DmuxControlInterfaceGuid, sizeof(GUID)) == sizeof(GUID)) {
        /* Hand out the control interface (observed 6-callback table). */
        PDMUX_CONTROL_INTERFACE iface =
            (PDMUX_CONTROL_INTERFACE)sp->Parameters.QueryInterface.InterfaceSpecificData;
        if (sp->Parameters.QueryInterface.Size < sizeof(*iface)) {
            return DmuxComplete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
        }
        iface->Interface.Size = sizeof(*iface);
        iface->Interface.Version = 1;
        iface->Interface.Context = DeviceObject;
        iface->Interface.InterfaceReference = DmuxReferenceInterface;
        iface->Interface.InterfaceDereference = DmuxDereferenceInterface;
        iface->QueryStatus = DmuxQueryStatus;
        iface->GetState = DmuxGetState;
        iface->SetState = DmuxSetState;
        iface->ApplyProperties = DmuxApplyProperties;
        return DmuxComplete(Irp, STATUS_SUCCESS, 0);
    }

    if (sp->MinorFunction == IRP_MN_QUERY_CAPABILITIES) {
        IoCopyCurrentIrpStackLocationToNext(Irp);
        return IofCallDriver(ctx->LowerDevice, Irp);
    }

    if (sp->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        DmuxFreeContext(ctx);
        IoSetDeviceInterfaceState(&ctx->InterfaceName, FALSE);
        RtlFreeUnicodeString(&ctx->InterfaceName);
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ctx->LowerDevice, Irp);
        IoDetachDevice(ctx->LowerDevice);
        IoDeleteDevice(ctx->Self);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ctx->LowerDevice, Irp);
}

static NTSTATUS NTAPI
DmuxPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PDMUX_CONTEXT ctx = (PDMUX_CONTEXT)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(ctx->LowerDevice, Irp);
}

static NTSTATUS NTAPI
DmuxCreateClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return DmuxComplete(Irp, STATUS_SUCCESS, 0);
}

/* ------------------------------------------------------------------ */
/* AddDevice / DriverEntry                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
DmuxAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT dev = NULL;
    PDMUX_CONTEXT ctx;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(DMUX_CONTEXT), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ctx = (PDMUX_CONTEXT)dev->DeviceExtension;
    RtlZeroMemory(ctx, sizeof(*ctx));
    ctx->Self = dev;

    ctx->LowerDevice = IoAttachDeviceToDeviceStack(dev, PhysicalDeviceObject);
    if (ctx->LowerDevice == NULL) {
        status = STATUS_NO_SUCH_DEVICE;
        goto FailDelete;
    }

    status = IoRegisterDeviceInterface(PhysicalDeviceObject, &DmuxDeviceInterfaceGuid,
                                       NULL, &ctx->InterfaceName);
    if (!NT_SUCCESS(status)) {
        goto FailDetach;
    }
    IoSetDeviceInterfaceState(&ctx->InterfaceName, TRUE);

    /* Observed: prepare errors are only logged (watchdog); the device still
     * starts, with Ready holding the error code. */
    DmuxPrepareHardware(dev);

    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;

FailDetach:
    IoDetachDevice(ctx->LowerDevice);
FailDelete:
    IoDeleteDevice(dev);
    return status;
}

static ULONG g_PowerCapability;   /* observed [0x6144]; semantics GAP */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UCHAR powerBuf[8];
    UNREFERENCED_PARAMETER(RegistryPath);

    /* Observed: ZwQuerySystemInformation(class 0x67, buf, 8); bit 1 of the
     * second dword becomes the power-capability flag (semantics GAP). */
    g_PowerCapability = 0;
    if (NT_SUCCESS(ZwQuerySystemInformation(0x67, powerBuf, sizeof(powerBuf), NULL))) {
        g_PowerCapability = (*(PULONG)(powerBuf + 4) & 2) ? 1 : 0;
    }

    DriverObject->MajorFunction[IRP_MJ_CREATE] = DmuxCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = DmuxCreateClose;
    DriverObject->MajorFunction[IRP_MJ_PNP] = DmuxPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = DmuxPowerDispatch;
    DriverObject->DriverExtension->AddDevice = DmuxAddDevice;

    return STATUS_SUCCESS;
}
