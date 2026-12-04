/*
 * acpitime.c — Clean-room C reimplementation of Microsoft's acpitime.sys
 *              (x64, analyzed from Windows 11 24H2/25H2 build 10.0.26100.1150)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/acpitime_analysis.md
 *
 * What the driver is: the ACPI Wake Alarm driver. It implements the ACPI
 * wake-alarm control-method set (_GCP/_GRT/_SRT/_STV/_STP/_TIV/_TIP/_GWS/_CWS)
 * by forwarding evaluation requests to the ACPI bus driver through the bus
 * method-evaluation IOCTL 0x32c004, and exposes RTC get/set, two wake timers
 * (arm/query), and capability reporting to user mode. An ACPI notify
 * callback maintains the PoSetFixedWakeSource mask.
 *
 * The original is a KMDF driver; every observable behavior is reproduced here
 * in plain WDM idiom:
 *  - FDO + device interface {97f99bf6-4497-4f18-bb22-4b9fb2fbef9c}.
 *  - IRP_MN_QUERY_CAPABILITIES is preprocessed: forwarded with a completion
 *    routine that snoops a dword from the bus DEVICE_CAPABILITIES (+0x2c)
 *    into a global (g_WakeCaps).
 *  - Prepare-hardware: _GCP capability query (default 0xff when the method
 *    is absent, STATUS_OBJECT_NAME_NOT_FOUND), wake-source arming when
 *    (caps & 0x10) && g_WakeCaps == 6.
 *  - IOCTL contract (all lengths enforced, unknown code -> 0xC0000010,
 *    bad length -> 0xC0000004):
 *      0x294210 _GRT  -> 0x10-byte RTC time (accuracy forced to 0x1f4 when
 *                        !(caps & 8))
 *      0x294214 _SRT  <- 0x10-byte RTC time (needs caps & 4)
 *      0x294218       -> g_WakeCaps dword
 *      0x29421c       -> 0x14-byte capability struct (bit expansion of _GCP)
 *      0x298200 _STV  <- {index,value} (armed-mask update: value==-1 clears)
 *      0x298204 _STP  <- {index,value}
 *      0x29c208 _TIV  <- {index} -> {index,info} (8 bytes)
 *      0x29c20c _TIP  <- {index} -> {index,info} (8 bytes)
 *    Timer methods need (caps & 0x1f3) != 0; index must be 0 or 1.
 *  - WaAcpiNotifyCallback logic (notify code 2): query _GWS on both timers,
 *    clear fired ones with _CWS, otherwise verify armed timers via
 *    _TIV/_TIP, then PoSetFixedWakeSource(bit3=timer0, bit4=timer1).
 *
 * Documented gaps (marked inline): the ACPI-bus notification registration
 * channel (a bus-private callback transport) is not reproducible in WDM —
 * the callback logic is fully implemented and kept wired to an explicit GAP
 * hook. The semantics of the snooped capabilities dword and the power-cap
 * config {0x14,5,1,1,0} are unrecovered. Envelope framing constants are as
 * observed.
 *
 * KMDF/FxStub boilerplate and CRT noise are omitted per project methodology.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef STATUS_INFO_LENGTH_MISMATCH
#define STATUS_INFO_LENGTH_MISMATCH ((NTSTATUS)0xC0000004L)
#endif
#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef STATUS_OBJECT_NAME_NOT_FOUND
#define STATUS_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034L)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif

/* Not declared by the MinGW DDK headers (project convention, see null.c). */
NTKERNELAPI VOID NTAPI PoSetFixedWakeSource(ULONG WakeSource);

#define AT_POOL_TAG   0x634D6957u   /* 'WiMc' (ours; original is KMDF) */
#define AT_BUS_IOCTL  0x0032c004u   /* ACPI method-evaluation IOCTL, observed */

/* User-facing IOCTL codes (observed switch in EvtIoDeviceControl). */
#define AT_IOCTL_GRT  0x00294210u   /* get real time */
#define AT_IOCTL_SRT  0x00294214u   /* set real time */
#define AT_IOCTL_CAPS_DWORD 0x00294218u
#define AT_IOCTL_CAPS_STRUCT 0x0029421cu
#define AT_IOCTL_STV  0x00298200u   /* set timer value */
#define AT_IOCTL_STP  0x00298204u   /* set timer period */
#define AT_IOCTL_TIV  0x0029c208u   /* timer info value */
#define AT_IOCTL_TIP  0x0029c20cu   /* timer info period */

/* Envelope signatures (observed). */
#define AT_SIG_AEIB 0x42696541u   /* 'AeiB' */
#define AT_SIG_AEII 0x49696541u   /* 'AeiI' */
#define AT_SIG_AEIC 0x43696541u   /* 'AeiC' */
#define AT_SIG_AEOB 0x426f6541u   /* 'AeoB' */

/* ACPI wake-alarm method names (observed dwords). */
#define AT_M_GCP 0x5043475fu
#define AT_M_GRT 0x5452475fu
#define AT_M_SRT 0x5452535fu
#define AT_M_STV 0x5654535fu
#define AT_M_STP 0x5054535fu
#define AT_M_TIV 0x5649545fu
#define AT_M_TIP 0x5049545fu
#define AT_M_GWS 0x5357475fu
#define AT_M_CWS 0x5357435fu

/* Device interface GUID (bytes observed at .rdata 0x4188):
 * {97f99bf6-4497-4f18-bb22-4b9fb2fbef9c}. */
static const GUID AtInterfaceGuid =
    { 0x97f99bf6, 0x4497, 0x4f18, { 0xbb, 0x22, 0x4b, 0x9f, 0xb2, 0xfb, 0xef, 0x9c } };

/* Snooped bus capabilities dword (observed global 0x1c0005370). */
static ULONG g_WakeCaps;

typedef struct _AT_EXTENSION {
    PDEVICE_OBJECT   Self;
    PDEVICE_OBJECT   LowerDevice;
    UNICODE_STRING   InterfaceName;
    ULONG            AcpiCapabilities;   /* _GCP result (0xff default) */
    ULONG            ArmedMask;          /* wake-timer armed bits 0x08/0x10 */
    BOOLEAN          NotifyRegistered;   /* GAP: bus transport not reproducible */
} AT_EXTENSION, *PAT_EXTENSION;

/* Generic 0x14-byte method reply (observed layout). */
typedef struct _AT_REPLY {
    ULONG  Signature;    /* 'AeoB' */
    ULONG  Status;       /* 1 = ok */
    USHORT Reserved;     /* 0 */
    USHORT Tag;          /* 0 / 2 / 0x10 depending on method */
    ULONG  Value;        /* method result */
} AT_REPLY, *PAT_REPLY;

static NTSTATUS
AtComplete(_In_ PIRP Irp, _In_ NTSTATUS Status, _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* ------------------------------------------------------------------ */
/* ACPI bus method evaluation (observed WdfIoTargetSendIoctlSynchronously) */
/* ------------------------------------------------------------------ */

static NTSTATUS
AtBusEvaluate(_In_ PAT_EXTENSION Ext, _In_ PVOID InBuf, _In_ ULONG InLen,
              _Out_ PVOID OutBuf, _In_ ULONG OutLen)
{
    KEVENT event;
    IO_STATUS_BLOCK iosb;
    PIRP irp;
    NTSTATUS status;

    KeInitializeEvent(&event, SynchronizationEvent, FALSE);
    irp = IoBuildDeviceIoControlRequest(AT_BUS_IOCTL, Ext->LowerDevice,
                                        InBuf, InLen, OutBuf, OutLen,
                                        FALSE, &event, &iosb);
    if (irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = IofCallDriver(Ext->LowerDevice, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
        status = iosb.Status;
    }
    return status;
}

/* _GCP: capabilities dword; 0xff default when the method does not exist
 * (observed 0x87d4: STATUS_OBJECT_NAME_NOT_FOUND -> *caps = 0xff, SUCCESS). */
static NTSTATUS
AtGetAcpiCapabilities(_In_ PAT_EXTENSION Ext, _Out_ PULONG Caps)
{
    struct { ULONG Sig; ULONG Name; } input = { AT_SIG_AEIB, AT_M_GCP };
    AT_REPLY reply;
    NTSTATUS status;

    RtlZeroMemory(&reply, sizeof(reply));
    status = AtBusEvaluate(Ext, &input, sizeof(input), &reply, sizeof(reply));
    if (status == STATUS_OBJECT_NAME_NOT_FOUND) {
        *Caps = 0xff;
        return STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (reply.Signature != AT_SIG_AEOB || reply.Status != 1 || reply.Reserved != 0) {
        return STATUS_UNSUCCESSFUL;
    }
    *Caps = reply.Value;
    return STATUS_SUCCESS;
}

/* _GRT: 16-byte RTC time (observed 0x8afc). */
static NTSTATUS
AtGetRealTime(_In_ PAT_EXTENSION Ext, _Out_ PVOID TimeBuf)
{
    struct { ULONG Sig; ULONG Name; ULONG Field8; ULONG FieldC; } input =
        { AT_SIG_AEIB, AT_M_GRT, 1, 8 };
    struct {
        ULONG  Signature;   /* 'AeoB' */
        ULONG  Status;      /* 1 */
        USHORT Tag;         /* 2 */
        USHORT Length;      /* 0x10 */
        UCHAR  Time[0x10];
        UCHAR  Valid;       /* nonzero */
    } reply;
    NTSTATUS status;

    RtlZeroMemory(&reply, sizeof(reply));
    status = AtBusEvaluate(Ext, &input, sizeof(input), &reply, sizeof(reply));
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (reply.Signature != AT_SIG_AEOB || reply.Status != 1 ||
        reply.Tag != 2 || reply.Length != 0x10 || reply.Valid == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    RtlCopyMemory(TimeBuf, reply.Time, 0x10);
    /* Observed: without caps bit 3 the accuracy field is forced to 0x1f4. */
    if (!(Ext->AcpiCapabilities & 0x8)) {
        *(PUSHORT)((PUCHAR)TimeBuf + 0x8) = 0x1f4;
    }
    return STATUS_SUCCESS;
}

/* _SRT: set RTC time (observed 0x8ca0; needs caps & 4). */
static NTSTATUS
AtSetRealTime(_In_ PAT_EXTENSION Ext, _In_ PVOID TimeBuf)
{
    struct {
        ULONG Sig;    /* 'AeiC' */
        ULONG Name;   /* '_SRT' */
        UCHAR Time[0x10];
    } input;
    AT_REPLY reply;
    NTSTATUS status;

    if (!(Ext->AcpiCapabilities & 0x4)) {
        return STATUS_NOT_SUPPORTED;
    }
    input.Sig = AT_SIG_AEIC;
    input.Name = AT_M_SRT;
    RtlCopyMemory(input.Time, TimeBuf, 0x10);

    RtlZeroMemory(&reply, sizeof(reply));
    status = AtBusEvaluate(Ext, &input, sizeof(input), &reply, sizeof(reply));
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (reply.Signature != AT_SIG_AEOB || reply.Status != 1 ||
        reply.Reserved != 0 || reply.Value != 0) {
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

/* _STV/_STP/_TIV/_TIP shared invoker (observed 0x8e58).
 * Envelope: {sig 'AeiC', name, size, count, flags 0x40000, index[, value]}.
 * Timer index must be 0 or 1; needs (caps & 0x1f3) != 0. */
static NTSTATUS
AtInvokeTimerMethod(_In_ PAT_EXTENSION Ext, _In_ ULONG MethodName,
                    _In_ ULONG Index, _In_ ULONG Value, _In_ BOOLEAN HasValue,
                    _Out_ PULONG Result)
{
    struct {
        ULONG Sig;
        ULONG Name;
        ULONG Size;
        ULONG Count;
        ULONG Flags;
        ULONG Index;
        ULONG Value;
    } input;
    AT_REPLY reply;
    NTSTATUS status;

    if (Index > 1) {
        return STATUS_INVALID_PARAMETER;
    }
    if ((Ext->AcpiCapabilities & 0x1f3) == 0) {
        return STATUS_NOT_SUPPORTED;
    }

    input.Sig = AT_SIG_AEIC;
    input.Name = MethodName;
    input.Count = HasValue ? 2 : 1;
    input.Size = HasValue ? 0x20 : 0x18;   /* observed */
    input.Flags = 0x40000;                 /* observed constant */
    input.Index = Index;
    input.Value = Value;

    RtlZeroMemory(&reply, sizeof(reply));
    status = AtBusEvaluate(Ext, &input, input.Size, &reply, sizeof(reply));
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (reply.Signature != AT_SIG_AEOB || reply.Status != 1 || reply.Reserved != 0) {
        return STATUS_UNSUCCESSFUL;
    }
    *Result = reply.Value;

    if (HasValue) {
        /* Observed armed-mask bookkeeping (0x905e-0x9089): the set/period
         * methods update ArmedMask — value -1 disarms the timer. */
        ULONG bit = (Index == 0) ? 0x8 : 0x10;
        if (Value == 0xffffffffu) {
            Ext->ArmedMask &= ~bit;
        } else {
            Ext->ArmedMask |= bit;
        }
        if (reply.Value != 0) {
            return STATUS_NOT_SUPPORTED;
        }
    }
    return STATUS_SUCCESS;
}

/* _GWS: wake status of a timer (observed 0x8910; bit1 = fired). */
static NTSTATUS
AtGetWakeStatus(_In_ PAT_EXTENSION Ext, _In_ ULONG Index, _Out_ PULONG Status)
{
    struct { ULONG Sig; ULONG Name; ULONG Index; } input = { AT_SIG_AEII, AT_M_GWS, Index };
    AT_REPLY reply;
    NTSTATUS status;

    RtlZeroMemory(&reply, sizeof(reply));
    status = AtBusEvaluate(Ext, &input, sizeof(input), &reply, sizeof(reply));
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (reply.Signature != AT_SIG_AEOB || reply.Status != 1 || reply.Reserved != 0) {
        return STATUS_UNSUCCESSFUL;
    }
    *Status = reply.Value;
    return STATUS_SUCCESS;
}

/* _CWS: clear wake status (observed 0x8208; result dword must be 0). */
static NTSTATUS
AtClearWakeStatus(_In_ PAT_EXTENSION Ext, _In_ ULONG Index)
{
    struct { ULONG Sig; ULONG Name; ULONG Index; } input = { AT_SIG_AEII, AT_M_CWS, Index };
    AT_REPLY reply;
    NTSTATUS status;

    RtlZeroMemory(&reply, sizeof(reply));
    status = AtBusEvaluate(Ext, &input, sizeof(input), &reply, sizeof(reply));
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (reply.Signature != AT_SIG_AEOB || reply.Status != 1 || reply.Reserved != 0) {
        return STATUS_UNSUCCESSFUL;
    }
    return (reply.Value == 0) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

/* Armed check via _TIV then _TIP (observed 0x9370: -1 = disarmed). */
static NTSTATUS
AtQueryTimerArmed(_In_ PAT_EXTENSION Ext, _In_ ULONG Index, _Out_ PULONG Armed)
{
    ULONG result = 0;
    NTSTATUS status;

    status = AtInvokeTimerMethod(Ext, AT_M_TIV, Index, 0, FALSE, &result);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (result != 0xffffffffu) {
        *Armed = 1;
        return STATUS_SUCCESS;
    }
    status = AtInvokeTimerMethod(Ext, AT_M_TIP, Index, 0, FALSE, &result);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    *Armed = (result == 0xffffffffu) ? 0 : 1;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Wake-source bookkeeping (observed WaAcpiNotifyCallback 0x8040)      */
/* ------------------------------------------------------------------ */

/* Query both timers, clear fired ones, otherwise credit armed-and-supported
 * ones, then set the fixed wake source mask (bit3 = timer0, bit4 = timer1). */
static VOID
AtArmWakeSources(_In_ PAT_EXTENSION Ext)
{
    ULONG mask = 0;
    ULONG status = 0;
    ULONG armed = 0;
    BOOLEAN anyFired = FALSE;

    if (NT_SUCCESS(AtGetWakeStatus(Ext, 0, &status)) && (status & 2)) {
        mask |= 0x8;
        anyFired = TRUE;
    }
    if (NT_SUCCESS(AtGetWakeStatus(Ext, 1, &status)) && (status & 2)) {
        mask |= 0x10;
        anyFired = TRUE;
    }

    if (anyFired) {
        AtClearWakeStatus(Ext, 0);
        AtClearWakeStatus(Ext, 1);
    } else {
        if ((Ext->ArmedMask & 0x8) &&
            (!NT_SUCCESS(AtQueryTimerArmed(Ext, 0, &armed)) || armed != 0)) {
            mask |= 0x8;
        }
        if ((Ext->ArmedMask & 0x10) &&
            (!NT_SUCCESS(AtQueryTimerArmed(Ext, 1, &armed)) || armed != 0)) {
            mask |= 0x10;
        }
    }

    PoSetFixedWakeSource(mask);
}

/* Observed WaAcpiNotifyCallback (0x8040): acts on notify code 2 only.
 * GAP: the ACPI-bus notify registration transport is not reproducible in
 * WDM; the callback is kept for the bus-facing wiring. */
static VOID __attribute__((unused))
AtNotifyCallback(_In_ PAT_EXTENSION Ext, _In_ ULONG NotifyCode)
{
    if (NotifyCode == 2) {
        AtArmWakeSources(Ext);
    }
}

/* ------------------------------------------------------------------ */
/* IOCTL dispatch (observed EvtIoDeviceControl 0x90e0)                 */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AtDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAT_EXTENSION ext = (PAT_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    PVOID buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG inLen = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG_PTR information = 0;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG result = 0;

    switch (code) {
    case AT_IOCTL_GRT:
        if (outLen < 0x10) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = AtGetRealTime(ext, buffer);
        if (NT_SUCCESS(status)) {
            information = 0x10;
        }
        break;

    case AT_IOCTL_SRT:
        if (inLen < 0x10) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = AtSetRealTime(ext, buffer);
        break;

    case AT_IOCTL_CAPS_DWORD:
        if (outLen < 4) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        *(PULONG)buffer = g_WakeCaps;
        information = 4;
        break;

    case AT_IOCTL_CAPS_STRUCT: {
        /* Observed bit expansion (0x8a40): bytes = caps bits 0/1/5/7/6/8/4,
         * +0x08 = g_WakeCaps, +0x0c/+0x10 per bits 2/3. */
        PUCHAR out = (PUCHAR)buffer;
        ULONG caps;

        if (outLen != 0x14) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        caps = ext->AcpiCapabilities;
        out[0] = (UCHAR)(caps & 1);
        out[1] = (UCHAR)((caps >> 1) & 1);
        out[2] = (UCHAR)((caps >> 5) & 1);
        out[3] = (UCHAR)((caps >> 7) & 1);
        out[4] = (UCHAR)((caps >> 6) & 1);
        out[5] = (UCHAR)((caps >> 8) & 1);
        out[6] = (UCHAR)((caps >> 4) & 1);
        *(PULONG)(out + 0x8) = g_WakeCaps;
        if (caps & 0x4) {
            out[0xc] = 1;
            *(PULONG)(out + 0x10) = (~(caps >> 3)) & 1;
        } else {
            out[0xc] = 0;
            *(PULONG)(out + 0x10) = 2;
        }
        information = 0x14;
        break;
    }

    case AT_IOCTL_STV:
    case AT_IOCTL_STP:
        if (inLen != 8) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = AtInvokeTimerMethod(ext,
                                     (code == AT_IOCTL_STV) ? AT_M_STV : AT_M_STP,
                                     ((PULONG)buffer)[0], ((PULONG)buffer)[1],
                                     TRUE, &result);
        break;

    case AT_IOCTL_TIV:
    case AT_IOCTL_TIP:
        if (inLen != 8 || outLen != 8) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        status = AtInvokeTimerMethod(ext,
                                     (code == AT_IOCTL_TIV) ? AT_M_TIV : AT_M_TIP,
                                     ((PULONG)buffer)[0], 0, FALSE, &result);
        if (NT_SUCCESS(status)) {
            ((PULONG)buffer)[1] = result;
            information = 8;
        }
        break;

    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    return AtComplete(Irp, status, information);
}

/* ------------------------------------------------------------------ */
/* PNP (QUERY_CAPABILITIES snoop) / power / create-close               */
/* ------------------------------------------------------------------ */

/* Completion for the forwarded QUERY_CAPABILITIES (observed 0x8010):
 * snoop a capabilities dword (+0x2c) into g_WakeCaps. */
static NTSTATUS NTAPI
AtCapabilitiesCompletion(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    PDEVICE_CAPABILITIES caps = sp->Parameters.DeviceCapabilities.Capabilities;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);

    if (Irp->PendingReturned) {
        IoMarkIrpPending(Irp);
    }
    if (caps != NULL) {
        g_WakeCaps = *(PULONG)((PUCHAR)caps + 0x2c);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
AtPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAT_EXTENSION ext = (PAT_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (sp->MinorFunction == IRP_MN_QUERY_CAPABILITIES) {
        /* Observed preprocess (0x8190): forward with a snooping completion. */
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoSetCompletionRoutine(Irp, AtCapabilitiesCompletion, NULL, FALSE, TRUE, FALSE);
        return IofCallDriver(ext->LowerDevice, Irp);
    }

    if (sp->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
        RtlFreeUnicodeString(&ext->InterfaceName);
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(ext->Self);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS NTAPI
AtPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAT_EXTENSION ext = (PAT_EXTENSION)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS NTAPI
AtCreateClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return AtComplete(Irp, STATUS_SUCCESS, 0);
}

/* ------------------------------------------------------------------ */
/* AddDevice / DriverEntry                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AtAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT dev = NULL;
    PAT_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(AT_EXTENSION), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ext = (PAT_EXTENSION)dev->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Self = dev;

    ext->LowerDevice = IoAttachDeviceToDeviceStack(dev, PhysicalDeviceObject);
    if (ext->LowerDevice == NULL) {
        status = STATUS_NO_SUCH_DEVICE;
        goto FailDelete;
    }

    status = IoRegisterDeviceInterface(PhysicalDeviceObject, &AtInterfaceGuid,
                                       NULL, &ext->InterfaceName);
    if (!NT_SUCCESS(status)) {
        goto FailDetach;
    }
    IoSetDeviceInterfaceState(&ext->InterfaceName, TRUE);

    /* Observed PrepareHardware: query _GCP, then arm wake sources when
     * (caps & 0x10) && g_WakeCaps == 6. The ACPI notify registration
     * ({b091a08a-ba97-11d0-bd14-00aa00b7b32a}) is a bus-private transport —
     * GAP: not reproduced; AtNotifyCallback carries the logic. */
    status = AtGetAcpiCapabilities(ext, &ext->AcpiCapabilities);
    if (!NT_SUCCESS(status)) {
        goto FailInterface;
    }
    ext->NotifyRegistered = FALSE;

    if ((ext->AcpiCapabilities & 0x10) && g_WakeCaps == 6) {
        AtArmWakeSources(ext);
    }

    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;

FailInterface:
    IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
    RtlFreeUnicodeString(&ext->InterfaceName);
FailDetach:
    IoDetachDevice(ext->LowerDevice);
FailDelete:
    IoDeleteDevice(dev);
    return status;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    g_WakeCaps = 0;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AtCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AtCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = AtDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = AtPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = AtPowerDispatch;
    DriverObject->DriverExtension->AddDevice = AtAddDevice;

    return STATUS_SUCCESS;
}
