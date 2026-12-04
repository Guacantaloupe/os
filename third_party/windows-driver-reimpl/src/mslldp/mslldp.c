/*
 * mslldp.c — Clean-room C reimplementation of Microsoft's mslldp.sys
 *             ("Microsoft Link-Layer Discovery Protocol Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Link-Layer Discovery Protocol Driver";
 *    service group NDIS; four DLLs - ntoskrnl, NDIS, NETIO and WDFLDR (so it is a
 *    KMDF driver).
 * 2. LLDP (IEEE 802.1AB) is link-layer neighbour discovery: every station
 *    periodically broadcasts who it is - chassis id, port id, TTL, system name,
 *    management address - and stores what its neighbours say. Switches use it to
 *    draw the physical topology. Note this is NOT the LLTD pair already done in
 *    this project (lltdio/rspndr): LLDP is the IEEE standard aimed at switches,
 *    LLTD is Microsoft's user-facing network map.
 * 3. Strings: \Device\LLDPCTRL with the SDDL
 *    D:P(A;;GA;;;SY)(A;;GA;;;BA) - SYSTEM and Administrators only, because LLDP
 *    leaks topology. Mslldp\Parameters\Agents\%s-%u means there is ONE AGENT PER
 *    ADAPTER, named after the adapter. ComputerName is what the announcement
 *    carries. MsgTxHold and MsgTxInterval are the two standard 802.1AB MIB
 *    variables - the driver names its registry values after the protocol.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The LLDPDU TLV construction and parsing in full.
 *  - Neighbour table storage and ageing.
 *  - The per-adapter agent lifetime.
 *  - The correspondence with the switch-side MIB.
 *  - The KMDF queue interface.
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

#define LL_POOL_TAG 0x6c6c736du   /* 'msll' */
#define LL_MAX_AGENTS 8
#define LL_MAX_NEIGHBOURS 16
#define LL_MAX_TLV_BYTES 512

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\LLDPCTRL";
static const WCHAR g_DosName[] = L"\\DosDevices\\LLDPCTRL";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";
static const WCHAR g_AgentKeyFormat[] = L"Mslldp\\Parameters\\Agents\\%s-%u";
static const WCHAR g_ValueComputerName[] = L"ComputerName";
static const WCHAR g_ValueMsgTxHold[] = L"MsgTxHold";
static const WCHAR g_ValueMsgTxInterval[] = L"MsgTxInterval";

/* The mandatory LLDP TLVs, in the order 802.1AB requires. */
typedef enum _LL_TLV_TYPE {
    LlTlvEnd = 0,
    LlTlvChassisId = 1,
    LlTlvPortId = 2,
    LlTlvTimeToLive = 3,
    LlTlvPortDescription = 4,
    LlTlvSystemName = 5,
    LlTlvManagementAddress = 8
} LL_TLV_TYPE;

/* One agent, one per adapter ("Agents\<adapter>-<index>"). */
typedef struct _LL_AGENT {
    ULONG       AdapterIndex;
    WCHAR       AdapterName[32];
    ULONG       MsgTxInterval;          /* seconds; standard default 30 */
    ULONG       MsgTxHold;              /* TTL multiplier; standard default 4 */
    ULONG       NeighbourCount;
    BOOLEAN     Active;
} LL_AGENT, *PLL_AGENT;

typedef struct _LL_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    LL_AGENT        Agents[LL_MAX_AGENTS];
    ULONG           AgentCount;
    UNICODE_STRING  ComputerName;
    UNICODE_STRING  Sddl;
    EX_RUNDOWN_REF  Rundown;
} LL_STATE, *PLL_STATE;

static LL_STATE g_Ll;

/* ------------------------------------------------------------------ */
/* TLV construction                                                  */
/* ------------------------------------------------------------------ */

/*
 * An LLDPDU is a sequence of TLVs: a 16-bit header of (type << 9) | length, then
 * the value. End-of-LLDPDU is type 0 with length 0. The TTL is mandatory and is
 * MsgTxInterval * MsgTxHold, which is exactly how the two registry values connect.
 * GAP: the chassis-id and port-id sub-types and the management-address encoding.
 */
static ULONG
LlAppendTlv(_Out_writes_(Capacity) PUCHAR Buffer, _In_ ULONG Capacity,
            _In_ ULONG Offset, _In_ LL_TLV_TYPE Type, _In_ const UCHAR *Value,
            _In_ ULONG ValueLength)
{
    ULONG i;
    USHORT header;

    if (Buffer == NULL || ValueLength > 511) {
        return Offset;
    }
    if (Offset + 2 + ValueLength > Capacity) {
        return Offset;                  /* does not fit */
    }

    header = (USHORT)(((USHORT)Type << 9) | (USHORT)ValueLength);
    Buffer[Offset++] = (UCHAR)(header >> 8);
    Buffer[Offset++] = (UCHAR)(header & 0xFF);
    for (i = 0; i < ValueLength; i++) {
        Buffer[Offset++] = Value[i];
    }
    return Offset;
}

static ULONG
LlBuildLldpdu(_Inout_ PLL_AGENT Agent, _Out_writes_(Capacity) PUCHAR Buffer,
              _In_ ULONG Capacity)
{
    ULONG offset = 0;
    UCHAR ttl[2];

    /* Chassis ID: sub-type 7 (locally assigned) + the computer name is a gap;
     * the sub-type byte is what can be stated. */
    {
        UCHAR chassis[1];

        chassis[0] = 7;
        offset = LlAppendTlv(Buffer, Capacity, offset, LlTlvChassisId, chassis, 1);
    }

    /* Port ID: sub-type 5 (interface name) - the adapter index stands in. */
    {
        UCHAR port[2];

        port[0] = 5;
        port[1] = (UCHAR)Agent->AdapterIndex;
        offset = LlAppendTlv(Buffer, Capacity, offset, LlTlvPortId, port, 2);
    }

    /* TTL = interval * hold. This is the one place the two parameters meet. */
    {
        ULONG ttlSeconds = Agent->MsgTxInterval * Agent->MsgTxHold;

        if (ttlSeconds == 0) {
            ttlSeconds = 120;           /* 30 * 4, the standard default */
        }
        ttl[0] = (UCHAR)(ttlSeconds >> 8);
        ttl[1] = (UCHAR)(ttlSeconds & 0xFF);
        offset = LlAppendTlv(Buffer, Capacity, offset, LlTlvTimeToLive, ttl, 2);
    }

    /* End of LLDPDU. */
    offset = LlAppendTlv(Buffer, Capacity, offset, LlTlvEnd, (const UCHAR *)"", 0);

    (VOID)g_ValueMsgTxHold;
    (VOID)g_ValueMsgTxInterval;
    return offset;
}

/* ------------------------------------------------------------------ */
/* Agents                                                            */
/* ------------------------------------------------------------------ */

/*
 * One agent per adapter, named "Agents\<adapter>-<index>". The interval and hold
 * come from that per-agent key, which is why the format string carries both a
 * name and an index.
 * GAP: the agent's lifetime and the queue binding.
 */
static NTSTATUS
LlAddAgent(_Inout_ PLL_STATE State, _In_ PCWSTR AdapterName, _In_ ULONG AdapterIndex)
{
    KIRQL irql;
    PLL_AGENT agent;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->AgentCount >= LL_MAX_AGENTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    agent = &State->Agents[State->AgentCount++];
    RtlZeroMemory(agent, sizeof(*agent));
    agent->AdapterIndex = AdapterIndex;
    for (i = 0; i < 31 && AdapterName[i] != L'\0'; i++) {
        agent->AdapterName[i] = AdapterName[i];
    }
    agent->MsgTxInterval = 30;          /* 802.1AB default */
    agent->MsgTxHold = 4;               /* 802.1AB default */
    agent->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_AgentKeyFormat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
LlDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the configuration IOCTLs behind \Device\LLDPCTRL. */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
LlPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING dos;
    UCHAR pdu[LL_MAX_TLV_BYTES];
    PLL_AGENT agent;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ll, sizeof(g_Ll));
    KeInitializeSpinLock(&g_Ll.Lock);
    ExInitializeRundownProtection(&g_Ll.Rundown);
    RtlInitUnicodeString(&g_Ll.Sddl, (PWSTR)g_Sddl);
    RtlInitUnicodeString(&g_Ll.ComputerName, L"");
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, sizeof(LL_STATE), &name,
                            FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ll.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Ll;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    (VOID)LlAddAgent(&g_Ll, L"Ethernet", 0);
    agent = &g_Ll.Agents[0];
    RtlZeroMemory(pdu, sizeof(pdu));
    (VOID)LlBuildLldpdu(agent, pdu, LL_MAX_TLV_BYTES);

    (VOID)g_ValueComputerName;
    /* KMDF registration is a GAP: wdf.h is not in this header set, so
     * WdfDriverCreate / WdfDeviceCreate are recorded, not approximated. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = LlPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = LlPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = LlDeviceControl;
    return STATUS_SUCCESS;
}