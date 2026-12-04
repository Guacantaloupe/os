/*
 * mlx4_bus.c — Clean-room C reimplementation of Microsoft's mlx4_bus.sys
 *                ("MLX4 Bus Driver", 1106 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MLX4 Bus Driver"; four DLLs - ntoskrnl, HAL, NETIO and WDFLDR. Strings include four port-type pairs, an RoCE parameter key and a file path that reads
 *    like an instruction.
 * 2. A correction to earlier analysis: when ibbus was recorded, RoCE was noted as the branch with no driver here. \Parameters\Roce settles it - this driver is the RoCE
 *    implementation. So RDMA has two paths in this project, InfiniBand through ibbus and RoCE through here, both serving smbdirect, and this is Mellanox's fourth-generation
 *    driver for ConnectX-3.
 * 3. auto,auto and ib,auto and auto,eth and none,auto are the per-port configuration, and they are the whole point of this hardware: a two-port card where each port can
 *    independently be InfiniBand, Ethernet or disabled, so one port can face storage over IB while the other faces a management network over Ethernet. Four short strings hiding a
 *    great deal of silicon flexibility.
 * 4. \SystemRoot\temp\Mlx4_Dump_Me_Now is the most unusual string in this project. If the file exists, the driver dumps its internal state - a diagnostic a user can trigger by
 *    creating a file, with no tools, no configuration and no debugger. Crude, and the most practical mechanism available. The name itself is unguarded in a way almost nothing
 *    else in Windows is: not "EnableDiagnostics" but "dump me now".
 * 5. UseExtendedHwidIPoIB exists because hardware ids are a long-term contract - INFs depend on them - so when the format gained port information the old form had to remain
 *    selectable. The same generational ladder ibbus shows with Unknown_ConnectX, ConnectX and ConnectX-2, continued here by ConnectX-3.
 * 6. The technical point is that InfiniBand and Ethernet are entirely different networks - different addressing, different transports, different topologies, one with a central
 *    subnet manager and one without - and ConnectX runs both from the same silicon by firmware mode. RoCE is the compromise, carrying RDMA in Ethernet frames and therefore
 *    requiring a lossless Ethernet. This driver supports all three at once, the only place in this project where three protocols meet in hardware rather than in a software
 *    abstraction.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The mlx4 command interface.
 *  - RoCE's lossless Ethernet configuration.
 *  - SR-IOV virtual function management.
 *  - Dual-port initialisation order.
 *  - IPoIB encapsulation.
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

#define MX_POOL_TAG 0x34786c6du   /* 'mlx4' */
#define MX_MAX_PORTS 2

/* Observed strings: four port-type pairs and a diagnostic trigger. */
static const WCHAR g_IdConnectX3ProEthV[] = L"MLX4\\ConnectX-3Pro_Eth_V";
static const WCHAR g_IdConnectX3VethNw[] = L"MLX4\\ConnectX-3_vEth_NW";
static const WCHAR g_TypeAutoAuto[] = L"auto,auto";
static const WCHAR g_TypeIbAuto[] = L"ib,auto";
static const WCHAR g_TypeAutoEth[] = L"auto,eth";
static const WCHAR g_TypeNoneAuto[] = L"none,auto";
static const WCHAR g_ValueExtendedHwid[] = L"UseExtendedHwidIPoIB";
static const WCHAR g_DumpTrigger[] = L"\\SystemRoot\\temp\\Mlx4_Dump_Me_Now";
static const WCHAR g_RoceParameters[] = L"\\Parameters\\Roce";
static const WCHAR g_ValueNetCfgInstanceId[] = L"NetCfgInstanceId";
static const WCHAR g_NetClassKey[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\Class\\{4D36E972-E325-11CE-BFC1-08002BE10318}";
static const WCHAR g_NetKey[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\Network\\{4D36E972-E325-11CE-BFC1-08002BE10318}";
static const WCHAR g_Unconfigured[] = L"auto,auto";

/* Each physical port independently runs one of three protocols or nothing. */
typedef enum _MX_PORT_MODE {
    MxModeAuto = 0,                 /* detect from the link */
    MxModeInfiniBand,
    MxModeEthernet,                 /* plain or RoCE, depending on the firmware */
    MxModeNone                      /* disabled */
} MX_PORT_MODE;

typedef struct _MX_PORT {
    ULONG       PortId;
    MX_PORT_MODE Mode;
    MX_PORT_MODE Configured;
    ULONG       LinkUp;
    ULONG       IpoibAdapters;
    ULONG64     BytesTransferred;
    BOOLEAN     RoceEnabled;
    BOOLEAN     VirtualFunction;
} MX_PORT, *PMX_PORT;

typedef struct _MX_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MX_PORT         Ports[MX_MAX_PORTS];
    ULONG           PortCount;
    ULONG           ModeChanges;
    ULONG           DumpTriggers;       /* how many times someone asked for a dump */
    ULONG           ExtendedHwidUses;
    ULONG           RoceSessions;
    BOOLEAN         ExtendedHwid;
    EX_RUNDOWN_REF  Rundown;
} MX_STATE, *PMX_STATE;

static MX_STATE g_Mx;

/* ------------------------------------------------------------------ */
/* Port modes                                                        */
/* ------------------------------------------------------------------ */

/*
 * A two-port card where each port is independently InfiniBand, Ethernet or off - which is how one card can face storage over IB and a management network over Ethernet at the same
 * time. The configuration is four characters per port, and that brevity hides a firmware mode switch.
 * GAP: the mlx4 command interface and firmware mode switching.
 */
static NTSTATUS
MxSetPortMode(_Inout_ PMX_STATE State, _In_ ULONG PortId, _In_ MX_PORT_MODE Mode)
{
    ULONG i;

    if (Mode > MxModeNone) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->PortCount; i++) {
        PMX_PORT port = &State->Ports[i];

        if (port->PortId != PortId) {
            continue;
        }
        if (port->Mode != Mode) {
            State->ModeChanges++;
        }
        port->Mode = Mode;
        port->Configured = Mode;
        if (Mode == MxModeNone) {
            /* Disabled: no link, no traffic. */
            port->LinkUp = 0;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
MxParsePortConfiguration(_Inout_ PMX_STATE State, _In_ ULONG WhichPair)
{
    /* The four observed pairs, kept as strings because that is how the registry holds them. */
    switch (WhichPair) {
    case 0:
        (VOID)g_TypeAutoAuto;
        break;
    case 1:
        (VOID)g_TypeIbAuto;
        break;
    case 2:
        (VOID)g_TypeAutoEth;
        break;
    case 3:
        (VOID)g_TypeNoneAuto;
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }
    (VOID)g_Unconfigured;
    (VOID)State;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* RoCE and IPoIB                                                    */
/* ------------------------------------------------------------------ */

/*
 * RoCE carries RDMA in Ethernet frames, which is why it needs a lossless Ethernet - the same hardware, a different firmware mode and no subnet manager. This is the path that
 * earlier analysis thought was missing from the project.
 */
static NTSTATUS
MxEnableRoce(_Inout_ PMX_STATE State, _In_ ULONG PortId, _In_ BOOLEAN LosslessConfigured)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PMX_PORT port = &State->Ports[i];

        if (port->PortId != PortId) {
            continue;
        }
        if (port->Mode == MxModeInfiniBand) {
            /* An IB port needs no RoCE: RDMA is native there. */
            return STATUS_UNSUCCESSFUL;
        }
        if (!LosslessConfigured) {
            /* RoCE without lossless Ethernet will drop under congestion and retransmit for ever. */
            return STATUS_NOT_SUPPORTED;
        }
        port->RoceEnabled = TRUE;
        State->RoceSessions++;
        (VOID)g_RoceParameters;
        (VOID)g_ValueNetCfgInstanceId;
        (VOID)g_NetClassKey;
        (VOID)g_NetKey;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * IPoIB hardware ids gained port information at some point, and because INFs depend on hardware ids the old form had to stay selectable.
 */
static NTSTATUS
MxCreateIpoibAdapter(_Inout_ PMX_STATE State, _In_ ULONG PortId, _In_ BOOLEAN UseExtendedId)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PMX_PORT port = &State->Ports[i];

        if (port->PortId != PortId) {
            continue;
        }
        if (port->Mode != MxModeInfiniBand && port->Mode != MxModeAuto) {
            return STATUS_UNSUCCESSFUL;     /* IPoIB needs an IB-capable port */
        }
        if (UseExtendedId) {
            if (!State->ExtendedHwid) {
                return STATUS_NOT_SUPPORTED;
            }
            State->ExtendedHwidUses++;
            (VOID)g_ValueExtendedHwid;
            (VOID)g_IdConnectX3ProEthV;
        }
        port->IpoibAdapters++;
        (VOID)g_IdConnectX3VethNw;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Diagnostics                                                       */
/* ------------------------------------------------------------------ */

/*
 * A user can ask for a dump by creating a file. No tools, no configuration, no debugger - the least technical diagnostic mechanism in this project, and the name makes no attempt
 * to be discreet about it.
 */
static NTSTATUS
MxCheckDumpTrigger(_Inout_ PMX_STATE State, _In_ BOOLEAN FileExists)
{
    if (!FileExists) {
        return STATUS_UNSUCCESSFUL;
    }
    State->DumpTriggers++;
    (VOID)g_DumpTrigger;
    return STATUS_SUCCESS;
}

static NTSTATUS
MxAddPort(_Inout_ PMX_STATE State, _In_ BOOLEAN VirtualFunction, _Out_ PULONG PortId)
{
    KIRQL irql;
    PMX_PORT port;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= MX_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortId = State->PortCount;
    port->Mode = MxModeAuto;
    port->Configured = MxModeAuto;
    port->LinkUp = 1;
    port->VirtualFunction = VirtualFunction;
    *PortId = port->PortId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
MxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG portA = 0;
    ULONG portB = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Mx, sizeof(g_Mx));
    KeInitializeSpinLock(&g_Mx.Lock);
    ExInitializeRundownProtection(&g_Mx.Rundown);
    g_Mx.ExtendedHwid = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mx.Self = deviceObject;

    /* Port 1 forced to InfiniBand, port 2 to Ethernet - the ib,auto and auto,eth configurations - then RoCE on port 2 and an IPoIB adapter on port 1. */
    (VOID)MxAddPort(&g_Mx, FALSE, &portA);
    (VOID)MxAddPort(&g_Mx, FALSE, &portB);
    (VOID)MxParsePortConfiguration(&g_Mx, 1);
    (VOID)MxParsePortConfiguration(&g_Mx, 2);
    (VOID)MxSetPortMode(&g_Mx, portA, MxModeInfiniBand);
    (VOID)MxSetPortMode(&g_Mx, portB, MxModeEthernet);
    (VOID)MxEnableRoce(&g_Mx, portB, TRUE);
    (VOID)MxCreateIpoibAdapter(&g_Mx, portA, TRUE);
    (VOID)MxCheckDumpTrigger(&g_Mx, FALSE);

    /* The mlx4 command interface, firmware mode switching and VF management are GAPs: the ConnectX-3 interface is not published here, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MxPassThrough;
    return STATUS_SUCCESS;
}