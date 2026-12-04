/*
 * ufx01000.c — Clean-room C reimplementation of Microsoft's ufx01000.sys
 *               ("USB Function Driver Class Extension", 353 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Function Driver Class Extension"; three DLLs - ntoskrnl, WDFLDR
 *    and WppRecorder.
 * 2. This is the DEVICE side, which this project has not covered before: every other USB driver here
 *    (usbhub, usbxhci, usbccgp) is the HOST side enumerating peripherals. UfxClx is the framework a
 *    vendor's USB device controller driver fills in so the machine can present ITSELF - as a flash
 *    drive, a serial port, MTP or a network share.
 * 3. DualRoleDeviceConfiguration and DualRoleDeviceInterface connect it to ucmcx (round 194): that
 *    driver decides WHICH role the port takes, and this one implements what happens when the answer
 *    is "device". They are two halves of one mechanism.
 * 4. The ManufacturingMode registry path is a practical product-line detail: OEMs use a special mode
 *    on the production line where the device exposes extra USB functions such as direct flash access
 *    or factory test commands. That must never be reachable on a customer device, which is why it is
 *    a separate path rather than a normal setting.
 * 5. PromptForDataConnection is the kernel half of a familiar dialog. Plugging in a cable may mean a
 *    charger or a computer, and establishing a data connection blindly wastes power and exposes the
 *    device to an unknown host - hence asking the user, which is the "charge only / transfer files"
 *    prompt on a phone.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The controller driver callback set.
 *  - How functions are combined and switched.
 *  - The dual-role negotiation sequence.
 *  - What manufacturing mode adds.
 *  - The interface to UcmCx.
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

#define UF_POOL_TAG 0x30307875u   /* 'ux00' */
#define UF_MAX_ENDPOINTS 8
#define UF_MAX_FUNCTIONS 4

/* Observed strings. */
static const WCHAR g_ValueDualRoleConfig[] = L"DualRoleDeviceConfiguration";
static const WCHAR g_ValueDualRoleInterface[] = L"DualRoleDeviceInterface";
static const WCHAR g_ValuePromptDataConnection[] = L"PromptForDataConnection";
static const WCHAR g_SettingsKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Usbfn\\Settings";
static const WCHAR g_UsbfnKey[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\USBFN\\";
static const WCHAR g_ManufacturingKey[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\ManufacturingMode\\Current\\USBFN\\";

/*
 * What the device presents itself as. Several can be advertised at once; the host picks a
 * configuration.
 */
typedef enum _UF_FUNCTION {
    UfFuncMtp = 0,
    UfFuncSerial,
    UfFuncNetwork,
    UfFuncMassStorage
} UF_FUNCTION;

/* Endpoint direction and type, device side. */
typedef struct _UF_ENDPOINT {
    UCHAR   Address;
    UCHAR   Type;                   /* control, bulk, interrupt, isochronous */
    USHORT  MaxPacket;
    ULONG   Transfers;
    BOOLEAN Enabled;
} UF_ENDPOINT, *PUF_ENDPOINT;

typedef struct _UF_DEVICE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UF_ENDPOINT     Endpoints[UF_MAX_ENDPOINTS];
    ULONG           EndpointCount;
    UF_FUNCTION     Functions[UF_MAX_FUNCTIONS];
    ULONG           FunctionCount;
    ULONG           ActiveFunction;
    ULONG           Address;            /* assigned by SET_ADDRESS */
    ULONG           Configurations;
    ULONG           SetupRequests;
    ULONG           PromptCount;
    BOOLEAN         Configured;
    BOOLEAN         ManufacturingMode;
    BOOLEAN         DataConnectionAllowed;
    EX_RUNDOWN_REF  Rundown;
} UF_DEVICE, *PUF_DEVICE;

static UF_DEVICE g_Uf;

/* ------------------------------------------------------------------ */
/* Endpoints                                                         */
/* ------------------------------------------------------------------ */

static NTSTATUS
UfAddEndpoint(_Inout_ PUF_DEVICE State, _In_ UCHAR Address, _In_ UCHAR Type,
              _In_ USHORT MaxPacket)
{
    KIRQL irql;
    PUF_ENDPOINT endpoint;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EndpointCount >= UF_MAX_ENDPOINTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    endpoint = &State->Endpoints[State->EndpointCount++];
    RtlZeroMemory(endpoint, sizeof(*endpoint));
    endpoint->Address = Address;
    endpoint->Type = Type;
    endpoint->MaxPacket = MaxPacket;
    endpoint->Enabled = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Standard requests                                                 */
/* ------------------------------------------------------------------ */

/*
 * These five requests are the ones a device must answer before any host will talk to it, and the
 * ORDER matters: a host sends SET_ADDRESS before GET_DESCRIPTOR beyond the first 8 bytes, and
 * SET_CONFIGURATION only after it has read the configuration descriptor. Answering out of order makes
 * the device invisible.
 * GAP: the actual setup packet decode and the descriptor data.
 */
static NTSTATUS
UfSetupRequest(_Inout_ PUF_DEVICE State, _In_ UCHAR RequestCode, _In_ USHORT Value)
{
    State->SetupRequests++;

    switch (RequestCode) {
    case 0x00:                          /* GET_STATUS */
        break;
    case 0x01:                          /* CLEAR_FEATURE */
        break;
    case 0x05:                          /* SET_ADDRESS */
        State->Address = Value & 0x7F;
        break;
    case 0x06:                          /* GET_DESCRIPTOR */
        break;
    case 0x09:                          /* SET_CONFIGURATION */
        State->Configured = TRUE;
        State->Configurations++;
        break;
    default:
        return STATUS_INVALID_PARAMETER;    /* a device should STALL unknown requests */
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Data connection prompt                                            */
/* ------------------------------------------------------------------ */

/*
 * Plugging a cable may mean a charger or a host. Establishing a data connection blindly costs power
 * and exposes the device to whatever is on the other end, so the device asks - this is the kernel
 * side of the "charge only / transfer files" dialog.
 */
static NTSTATUS
UfRequestDataConnection(_Inout_ PUF_DEVICE State, _In_ BOOLEAN UserApproved)
{
    State->PromptCount++;

    if (!UserApproved) {
        State->DataConnectionAllowed = FALSE;
        return STATUS_UNSUCCESSFUL;     /* charging only, no data */
    }

    State->DataConnectionAllowed = TRUE;
    (VOID)g_ValuePromptDataConnection;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dual role                                                         */
/* ------------------------------------------------------------------ */

/*
 * The decision to be a device at all belongs to UcmCx; this side only implements the behaviour once
 * that decision is made.
 */
static NTSTATUS
UfSetDeviceMode(_Inout_ PUF_DEVICE State, _In_ BOOLEAN BeDevice)
{
    if (!BeDevice) {
        State->Configured = FALSE;      /* we are a host now: tear down device state */
        return STATUS_SUCCESS;
    }

    (VOID)g_ValueDualRoleConfig;
    (VOID)g_ValueDualRoleInterface;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Manufacturing mode                                                */
/* ------------------------------------------------------------------ */

/*
 * Manufacturing mode exposes extra functions on the production line and must never be reachable on a
 * customer device, which is why it lives behind its own registry path rather than a normal setting.
 */
static NTSTATUS
UfEnableManufacturingMode(_Inout_ PUF_DEVICE State, _In_ BOOLEAN Enable)
{
    State->ManufacturingMode = Enable;
    (VOID)g_ManufacturingKey;
    (VOID)g_UsbfnKey;
    (VOID)g_SettingsKey;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Uf, sizeof(g_Uf));
    KeInitializeSpinLock(&g_Uf.Lock);
    ExInitializeRundownProtection(&g_Uf.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Uf.Self = deviceObject;

    /* A device presenting MTP, with a control and a bulk endpoint pair. */
    g_Uf.Functions[0] = UfFuncMtp;
    g_Uf.FunctionCount = 1;
    (VOID)UfAddEndpoint(&g_Uf, 0x00, 0, 64);    /* control */
    (VOID)UfAddEndpoint(&g_Uf, 0x81, 2, 512);   /* bulk IN */
    (VOID)UfAddEndpoint(&g_Uf, 0x02, 2, 512);   /* bulk OUT */

    (VOID)UfSetDeviceMode(&g_Uf, TRUE);
    (VOID)UfSetupRequest(&g_Uf, 0x05, 7);       /* SET_ADDRESS 7 */
    (VOID)UfSetupRequest(&g_Uf, 0x06, 0x0100);  /* GET_DESCRIPTOR device */
    (VOID)UfSetupRequest(&g_Uf, 0x09, 1);       /* SET_CONFIGURATION 1 */
    (VOID)UfRequestDataConnection(&g_Uf, FALSE); /* user chose charge only */
    (VOID)UfEnableManufacturingMode(&g_Uf, FALSE);

    /* The KMDF registration and the controller-driver callback table are GAPs: ufxclx.h is not in
     * this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UfPassThrough;
    return STATUS_SUCCESS;
}