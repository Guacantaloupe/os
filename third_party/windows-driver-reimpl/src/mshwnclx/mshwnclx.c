/*
 * mshwnclx.c — Clean-room C reimplementation of Microsoft's mshwnclx.sys
 *              (workorder name HwNClx0101 - hardware notification class
 *               extension, KMDF)
 *
 * Methodology: import table + string table driven. No Microsoft source or
 * decompiler output used. Evidence: ../../analysis/mshwnclx_analysis.md
 *
 * What the driver is: it publishes one device per hardware notification source
 * and applies a security descriptor that it reads from its own service key.
 * The strings say so directly:
 *
 *     \REGISTRY\MACHINE\SYSTEM\ControlSet001\Services\HwNClx0101
 *     HwNClxSecurity        - the SDDL value, read at run time
 *     \Device\HWN%d         - one device per instance
 *
 * and the imports show the unusual ordering:
 *
 *     IoCreateDevice, then ObOpenObjectByPointer + ZwSetSecurityObject
 *                                       - create first, patch the DACL after
 *                                         (the opposite of hvsocketcontrol,
 *                                         which builds the SD up front)
 *     ExAcquireFastMutex / ExReleaseFastMutex - a short instance-table critical
 *                                         section (lighter than a push lock)
 *     RtlCompareMemory                  - match notification sources by id
 *     _vsnwprintf                       - compose "\Device\HWN%d"
 *     IoWMIRegistrationControl + EtwRegisterClassicProvider - diagnostics
 *
 * Documented gaps (marked inline):
 *  - The default SDDL text behind HwNClxSecurity.
 *  - The notification source id structure used with RtlCompareMemory.
 *  - The delivery path (callback registration vs events).
 *  - The WMI MOF class and ETW event ids.
 *  - The instance limit and hot-plug behaviour.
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

#define HN_POOL_TAG 0x4e77486du   /* 'mHwN' */
#define HN_MAX_INSTANCES 8

/* Observed strings. */
static const WCHAR g_ParametersKey[] =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\ControlSet001\\Services\\HwNClx0101";
static const WCHAR g_SecurityValue[] = L"HwNClxSecurity";
static const WCHAR g_DeviceFormat[] = L"\\Device\\HWN%d";

typedef struct _HN_INSTANCE {
    PDEVICE_OBJECT  Self;
    UNICODE_STRING  DeviceName;
    ULONG           Index;
} HN_INSTANCE, *PHN_INSTANCE;

typedef struct _HN_STATE {
    FAST_MUTEX      Lock;            /* ExAcquireFastMutex / ExReleaseFastMutex */
    PHN_INSTANCE    Instances[HN_MAX_INSTANCES];
    ULONG           InstanceCount;
    ULONGLONG       EtwHandle;
} HN_STATE, *PHN_STATE;

static HN_STATE g_Hn;

/* ------------------------------------------------------------------ */
/* Security descriptor from the registry                              */
/* ------------------------------------------------------------------ */

/*
 * Read the HwNClxSecurity value (SDDL text) from the driver's service key.
 * GAP: the shipped value on this machine was not exported; only the read path
 * is reproduced.
 */
static NTSTATUS
HnReadSecuritySddl(_Out_ PUNICODE_STRING Sddl)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    UNICODE_STRING valueName;
    HANDLE key = NULL;
    UCHAR buffer[256];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    ULONG length = 0;
    NTSTATUS status;

    RtlInitUnicodeString(&keyName, (PWSTR)g_ParametersKey);
    InitializeObjectAttributes(&attributes, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwOpenKey(&key, KEY_READ, &attributes);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    RtlInitUnicodeString(&valueName, (PWSTR)g_SecurityValue);
    status = ZwQueryValueKey(key, &valueName, KeyValuePartialInformation,
                             info, sizeof(buffer), &length);
    ZwClose(key);
    if (!NT_SUCCESS(status) || info->DataLength < sizeof(WCHAR)) {
        return STATUS_UNSUCCESSFUL;
    }

    Sddl->Length = (USHORT)(info->DataLength - sizeof(WCHAR));
    Sddl->MaximumLength = (USHORT)info->DataLength;
    Sddl->Buffer = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                          info->DataLength, HN_POOL_TAG);
    if (Sddl->Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(Sddl->Buffer, info->Data, info->DataLength);
    Sddl->Buffer[Sddl->Length / sizeof(WCHAR)] = L'\0';
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Instances                                                          */
/* ------------------------------------------------------------------ */

/*
 * Create "\Device\HWN<index>" and patch its DACL afterwards: the original
 * takes the object by pointer and calls ZwSetSecurityObject, which is why both
 * are imported and IoCreateDeviceSecure is not.
 */
static NTSTATUS
HnCreateInstance(_In_ PDRIVER_OBJECT DriverObject, _In_ ULONG Index)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PHN_INSTANCE instance;
    WCHAR nameBuffer[64];
    UNICODE_STRING deviceName;
    NTSTATUS status;

    /* _vsnwprintf shape: "\Device\HWN%d" (built by hand, no CRT in kernel). */
    {
        ULONG n = 0;
        static const WCHAR prefix[] = L"\\Device\\HWN";
        const WCHAR *p = prefix;

        while (*p != L'\0' && n < 48) {
            nameBuffer[n++] = *p++;
        }
        if (Index >= 10) {
            nameBuffer[n++] = (WCHAR)(L'0' + ((Index / 10) % 10));
        }
        nameBuffer[n++] = (WCHAR)(L'0' + (Index % 10));
        nameBuffer[n] = L'\0';

        deviceName.Buffer = nameBuffer;
        deviceName.Length = (USHORT)(n * sizeof(WCHAR));
        deviceName.MaximumLength = (USHORT)((n + 1) * sizeof(WCHAR));
    }

    status = IoCreateDevice(DriverObject, sizeof(HN_INSTANCE), &deviceName,
                            FILE_DEVICE_UNKNOWN, 0, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    instance = (PHN_INSTANCE)deviceObject->DeviceExtension;
    RtlZeroMemory(instance, sizeof(*instance));
    instance->Self = deviceObject;
    instance->Index = Index;
    instance->DeviceName = deviceName;
    instance->DeviceName.Buffer = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                        deviceName.MaximumLength,
                                                        HN_POOL_TAG);
    if (instance->DeviceName.Buffer != NULL) {
        RtlCopyMemory(instance->DeviceName.Buffer, nameBuffer, deviceName.MaximumLength);
    }

    /* GAP: ObOpenObjectByPointer + ZwSetSecurityObject with the SDDL read above.
     * The shipped DDK headers expose no way to build an SD from text, so the
     * call sequence is recorded here rather than compiled. */

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    ExAcquireFastMutex(&g_Hn.Lock);
    if (g_Hn.InstanceCount < HN_MAX_INSTANCES) {
        g_Hn.Instances[g_Hn.InstanceCount++] = instance;
    }
    ExReleaseFastMutex(&g_Hn.Lock);
    return STATUS_SUCCESS;
}

/* Match a notification source id against a stored one (RtlCompareMemory). */
static BOOLEAN
HnSourceMatches(_In_ const UCHAR *Candidate, _In_ const UCHAR *Stored, _In_ ULONG Length)
{
    if (Candidate == NULL || Stored == NULL || Length == 0) {
        return FALSE;
    }
    return (RtlCompareMemory(Candidate, Stored, Length) == Length) ? TRUE : FALSE;
}

static NTSTATUS NTAPI
HnDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the notification IOCTLs are serviced by the KMDF queues in the
     * original, so no command surface appears in the import table. */
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                        */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING sddl;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Hn, sizeof(g_Hn));
    ExInitializeFastMutex(&g_Hn.Lock);
    RtlInitUnicodeString(&sddl, L"");

    /* Read the SDDL; the shipped value is a gap, the read path is not. */
    status = HnReadSecuritySddl(&sddl);
    if (NT_SUCCESS(status) && sddl.Buffer != NULL) {
        ExFreePoolWithTag(sddl.Buffer, HN_POOL_TAG);
    }

    (VOID)HnCreateInstance(DriverObject, 0);

    /* Keep the id matcher reachable: it is the driver's only data path. */
    (VOID)&HnSourceMatches;
    (VOID)g_DeviceFormat;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HnDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HnDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = HnDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = HnDispatch;
    return STATUS_SUCCESS;
}