/*
 * devmap.c — Clean-room C reimplementation of Microsoft's devmap.sys
 *            ("Device Mapper Driver" 10.0.26100.9818, KMDF)
 *
 * Methodology: import table + string table driven. No Microsoft source or
 * decompiler output used. Evidence: ../../analysis/devmap_analysis.md
 *
 * What the driver is: the Hyper-V device mapper. The string table gives the
 * whole control surface:
 *
 *     \DosDevices\devmap
 *     D:P(A;;GA;;;HO)          - HO is Hyper-V Administrators (S-1-5-83-1),
 *                                a narrower group than hvsocketcontrol's
 *                                S-1-5-83-0 (Virtual Machines)
 *     %s_%04x%02x%02x          - instance name: class name + bus/dev/func
 *
 * and the imports describe the mechanism:
 *
 *     MmBuildMdlForNonPagedPool  - lock a non-paged buffer so it can be mapped
 *     __C_specific_handler       - SEH around the mapping critical section
 *     IoGetDeviceProperty        - read the pieces the name is built from
 *     the seven Wil Rtl*Feature* - staged rollout plus usage accounting
 *                                  (third hit of methodology item 20, after
 *                                  acpidev and msisadrv)
 *
 * Documented gaps (marked inline):
 *  - The mapping direction (host to VM or back) and the shared memory layout.
 *  - Where each %s_%04x%02x%02x field comes from.
 *  - What the SEH block protects.
 *  - The Wil feature ids (filled at run time in the original's descriptor table).
 *  - The protocol shared with vmbus / hvsocket.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* Wil feature management: absent from the shipped DDK headers. */
NTKERNELAPI NTSTATUS NTAPI RtlRegisterFeatureUsageProvider(PVOID Provider, PVOID Context);
NTKERNELAPI NTSTATUS NTAPI RtlUnregisterFeatureUsageProvider(PVOID Provider);
NTKERNELAPI NTSTATUS NTAPI RtlArmFeatureUsageProviderFlushNotification(PVOID Provider);
NTKERNELAPI NTSTATUS NTAPI RtlRecordFeatureUsage(PVOID Provider, ULONG FeatureId);
NTKERNELAPI NTSTATUS NTAPI RtlQueryFeatureConfiguration(ULONG FeatureId, PVOID Configuration,
                                                        PVOID State);
NTKERNELAPI ULONGLONG NTAPI RtlQueryFeatureConfigurationChangeStamp(VOID);
NTKERNELAPI NTSTATUS NTAPI RtlRegisterFeatureConfigurationChangeNotification(PVOID Callback,
                                                                             PVOID Context,
                                                                             PVOID Registration);
NTKERNELAPI NTSTATUS NTAPI RtlUnregisterFeatureConfigurationChangeNotification(PVOID Registration);

#define DM_POOL_TAG 0x6d766564u   /* 'devm' */

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\devmap";
static const WCHAR g_LinkName[]   = L"\\DosDevices\\devmap";
static const WCHAR g_Sddl[]       = L"D:P(A;;GA;;;HO)";
static const WCHAR g_NameFormat[] = L"%s_%04x%02x%02x";

typedef NTSTATUS (NTAPI *PIO_CREATE_DEVICE_SECURE)(_In_ PDRIVER_OBJECT DriverObject,
                                                   _In_ ULONG DeviceExtensionSize,
                                                   _In_opt_ PUNICODE_STRING DeviceName,
                                                   _In_ ULONG DeviceType,
                                                   _In_ ULONG DeviceCharacteristics,
                                                   _In_ BOOLEAN Exclusive,
                                                   _In_ PCUNICODE_STRING DefaultSDDLString,
                                                   _In_opt_ const LPGUID DeviceClassGuid,
                                                   _Out_ PDEVICE_OBJECT *DeviceObject);

static PIO_CREATE_DEVICE_SECURE g_IoCreateDeviceSecure;

typedef struct _DM_STATE {
    PDEVICE_OBJECT  Self;
    UNICODE_STRING  DeviceName;
    UNICODE_STRING  LinkName;
    PMDL            SharedMdl;       /* MmBuildMdlForNonPagedPool */
    PVOID           SharedBuffer;
    ULONG           SharedLength;
    PVOID           FeatureUsageProvider;
    PVOID           FeatureChangeRegistration;
} DM_STATE, *PDM_STATE;

/* ------------------------------------------------------------------ */
/* Instance name: "%s_%04x%02x%02x"                                    */
/* ------------------------------------------------------------------ */

/*
 * Compose the instance name exactly as the format string says: the class name
 * followed by three hex fields (bus, device, function in the observed widths).
 * GAP: which device properties feed the three fields.
 */
static NTSTATUS
DmBuildInstanceName(_In_ PCWSTR ClassName, _In_ USHORT Bus, _In_ UCHAR Device,
                    _In_ UCHAR Function, _Out_ PUNICODE_STRING Name)
{
    WCHAR buffer[128];
    ULONG length = 0;
    ULONG i = 0;
    static const WCHAR hex[] = L"0123456789abcdef";
    ULONG value;
    ULONG digits;

    while (ClassName[length] != L'\0' && length < 48) {
        buffer[length] = ClassName[length];
        length++;
    }
    buffer[length++] = L'_';

    value = Bus;
    digits = 4;
    while (digits > 0) {
        buffer[length + digits - 1] = hex[value & 0xF];
        value >>= 4;
        digits--;
    }
    length += 4;

    value = Device;
    for (i = 0; i < 2; i++) {
        buffer[length + 1 - i] = hex[value & 0xF];
        value >>= 4;
    }
    length += 2;

    value = Function;
    for (i = 0; i < 2; i++) {
        buffer[length + 1 - i] = hex[value & 0xF];
        value >>= 4;
    }
    length += 2;

    Name->Length = (USHORT)(length * sizeof(WCHAR));
    Name->MaximumLength = (USHORT)((length + 1) * sizeof(WCHAR));
    Name->Buffer = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                          Name->MaximumLength, DM_POOL_TAG);
    if (Name->Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(Name->Buffer, buffer, Name->Length);
    Name->Buffer[length] = L'\0';
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Shared non-paged buffer (MDL)                                       */
/* ------------------------------------------------------------------ */

/*
 * Allocate a non-paged buffer and describe it with an MDL so user mode or
 * another partition can map it. This is the only reason the driver imports
 * MmBuildMdlForNonPagedPool.
 */
static NTSTATUS
DmCreateSharedBuffer(_Inout_ PDM_STATE State, _In_ ULONG Length)
{
    PVOID buffer;
    PMDL mdl;

    buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, Length, DM_POOL_TAG);
    if (buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    mdl = IoAllocateMdl(buffer, Length, FALSE, FALSE, NULL);
    if (mdl == NULL) {
        ExFreePoolWithTag(buffer, DM_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    MmBuildMdlForNonPagedPool(mdl);

    State->SharedBuffer = buffer;
    State->SharedMdl = mdl;
    State->SharedLength = Length;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Wil feature provider                                                */
/* ------------------------------------------------------------------ */

static NTSTATUS
DmRegisterFeatures(_Inout_ PDM_STATE State)
{
    NTSTATUS status;

    status = RtlRegisterFeatureUsageProvider(&State->FeatureUsageProvider, State);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    (VOID)RtlArmFeatureUsageProviderFlushNotification(&State->FeatureUsageProvider);
    (VOID)RtlRegisterFeatureConfigurationChangeNotification(NULL, State,
                                                            &State->FeatureChangeRegistration);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Device / entry                                                      */
/* ------------------------------------------------------------------ */

static NTSTATUS
DmCreateControlDevice(_In_ PDRIVER_OBJECT DriverObject, _Out_ PDM_STATE *Out)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PDM_STATE state;
    UNICODE_STRING sddl;
    NTSTATUS status;

    RtlInitUnicodeString(&sddl, (PWSTR)g_Sddl);
    if (g_IoCreateDeviceSecure != NULL) {
        status = g_IoCreateDeviceSecure(DriverObject, sizeof(DM_STATE), NULL,
                                        FILE_DEVICE_UNKNOWN, 0, FALSE,
                                        &sddl, NULL, &deviceObject);
    } else {
        status = IoCreateDevice(DriverObject, sizeof(DM_STATE), NULL,
                                FILE_DEVICE_UNKNOWN, 0, FALSE, &deviceObject);
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }
    state = (PDM_STATE)deviceObject->DeviceExtension;
    RtlZeroMemory(state, sizeof(*state));
    state->Self = deviceObject;

    RtlInitUnicodeString(&state->DeviceName, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&state->LinkName, (PWSTR)g_LinkName);
    status = IoCreateSymbolicLink(&state->LinkName, &state->DeviceName);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(deviceObject);
        return status;
    }
    *Out = state;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
DmDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the mapping IOCTLs (they are serviced through KMDF queues in the
     * original, so nothing is visible in the import table). */
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static PDM_STATE g_DmState;

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING routine;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlInitUnicodeString(&routine, L"IoCreateDeviceSecure");
    g_IoCreateDeviceSecure =
        (PIO_CREATE_DEVICE_SECURE)MmGetSystemRoutineAddress(&routine);

    status = DmCreateControlDevice(DriverObject, &g_DmState);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    (VOID)DmCreateSharedBuffer(g_DmState, PAGE_SIZE);
    (VOID)DmRegisterFeatures(g_DmState);

    /* Keep the name composer reachable: it is the driver's most distinctive
     * constant ("%s_%04x%02x%02x"). */
    (VOID)&DmBuildInstanceName;
    (VOID)g_NameFormat;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = DmDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = DmDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = DmDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DmDispatch;
    return STATUS_SUCCESS;
}