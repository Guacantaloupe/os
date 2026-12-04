/*
 * hidbth.c — Clean-room C reimplementation of Microsoft's hidbth.sys
 *            ("Bluetooth Miniport Driver for HID Devices")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Bluetooth Miniport Driver for HID Devices"; INF
 *    hidbth.inf, class HIDClass.
 * 2. Mechanism, four groups:
 *      HIDCLASS.SYS: HidRegisterMinidriver + HidNotifyPresence
 *          - a HID minidriver, and the presence notification is how a dropped
 *            Bluetooth link is reported to the class driver.
 *      Bluetooth side: IoRegisterPlugPlayNotification (watch for BT devices),
 *          IoGetDeviceInterfaces, IoGetDeviceObjectPointer,
 *          IoBuildDeviceIoControlRequest (subscribe to the HID channel),
 *          KseQueryDeviceFlags.
 *      ksecdd.sys: the whole BCrypt provider hashing set
 *          - BCryptOpenAlgorithmProvider / CreateHash / HashData / FinishHash /
 *            GetProperty / DestroyHash / CloseAlgorithmProvider. The reports are
 *            hashed, which for a wireless HID transport is integrity/dedup work.
 *      QoS timers: KeInitializeTimer / KeSetTimer / KeCancelTimer + DPC, matched
 *          by the string table (HostMaxLatency, HostMinTimeout,
 *          HostPageScanWindow, SSRSupportLevel, QosSetting) - the sniffer
 *          interval follows the Bluetooth QoS parameters.
 *    The BTHENUM strings are the enumerator ids, "%04x%08x" the address plus
 *    attribute-id composition.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - What exactly the hash is for (integrity, dedup or pairing).
 *  - The Bluetooth HID channel protocol messages.
 *  - How the QoS values map to sniff intervals.
 *  - The SSR (sniff subrating) implementation.
 *  - The PnP notification filter.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* ksecdd.sys BCrypt: no bcrypt.h in this DDK header set, so declare the shape
 * used here. Handles are opaque. */
typedef PVOID HB_BCRYPT_ALG_HANDLE;
typedef PVOID HB_BCRYPT_HASH_HANDLE;

NTKERNELAPI NTSTATUS NTAPI BCryptOpenAlgorithmProvider(_Out_ HB_BCRYPT_ALG_HANDLE *Algorithm,
                                                       _In_ PCWSTR AlgorithmId,
                                                       _In_opt_ PCWSTR Implementation,
                                                       _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptGetProperty(_In_ HB_BCRYPT_ALG_HANDLE Algorithm,
                                             _In_ PCWSTR Property,
                                             _Out_ PUCHAR Output,
                                             _In_ ULONG OutputLength,
                                             _Out_ PULONG Result,
                                             _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptCreateHash(_In_ HB_BCRYPT_ALG_HANDLE Algorithm,
                                            _Out_ HB_BCRYPT_HASH_HANDLE *Hash,
                                            _In_opt_ PUCHAR HashObject,
                                            _In_ ULONG HashObjectLength,
                                            _In_opt_ PUCHAR Secret,
                                            _In_ ULONG SecretLength,
                                            _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptHashData(_In_ HB_BCRYPT_HASH_HANDLE Hash,
                                          _In_ PUCHAR Input,
                                          _In_ ULONG InputLength,
                                          _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptFinishHash(_In_ HB_BCRYPT_HASH_HANDLE Hash,
                                            _Out_ PUCHAR Output,
                                            _In_ ULONG OutputLength,
                                            _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptDestroyHash(_In_ HB_BCRYPT_HASH_HANDLE Hash);
NTKERNELAPI NTSTATUS NTAPI BCryptCloseAlgorithmProvider(_In_ HB_BCRYPT_ALG_HANDLE Algorithm,
                                                        _In_ ULONG Flags);

/* HIDCLASS registry block: RECONSTRUCTION (hidclass.h is absent here). */
typedef struct _HB_MINIDRIVER_REGISTRATION {
    PDRIVER_OBJECT  DriverObject;
    PUNICODE_STRING RegistryPath;
    ULONG           RevisionsCompatible;
    PVOID           DriverExtension;
} HB_MINIDRIVER_REGISTRATION, *PHB_MINIDRIVER_REGISTRATION;

typedef NTSTATUS (NTAPI *PHID_REGISTER_MINIDRIVER)(_In_ PHB_MINIDRIVER_REGISTRATION Registration);
typedef NTSTATUS (NTAPI *PHID_NOTIFY_PRESENCE)(_In_ PVOID DeviceExtension, _In_ BOOLEAN Present);

#define HB_POOL_TAG 0x42746848u   /* 'HhtB' */
#define HB_HASH_LENGTH 32         /* SHA-256 output size */

/* Observed strings. */
static const WCHAR g_EnumeratorPrefix[] = L"BTHENUM";
static const WCHAR g_ParametersKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\HIDBTH\\Parameters";
static const WCHAR g_ValueBluetoothAddress[] = L"BluetoothAddress";
static const WCHAR g_ValueHostMaxLatency[] = L"HostMaxLatency";
static const WCHAR g_ValueHostMinTimeout[] = L"HostMinTimeout";
static const WCHAR g_ValueQosSetting[] = L"QosSetting";

typedef struct _HB_DEVICE {
    PDEVICE_OBJECT          Self;
    IO_REMOVE_LOCK          RemoveLock;
    KSPIN_LOCK              StateLock;
    KTIMER                  QosTimer;          /* KeSetTimer / KeCancelTimer */
    KDPC                    QosDpc;
    PVOID                   NotificationHandle;/* IoRegisterPlugPlayNotification */
    HB_BCRYPT_ALG_HANDLE    HashAlgorithm;
    PMDL                    ReportMdl;
    ULONG                   HostMaxLatency;
    ULONG                   HostMinTimeout;
    BOOLEAN                 Present;
} HB_DEVICE, *PHB_DEVICE;

static HB_DEVICE g_Hb;
static HB_MINIDRIVER_REGISTRATION g_HbRegistration;

/* ------------------------------------------------------------------ */
/* Report hashing                                                     */
/* ------------------------------------------------------------------ */

/*
 * Hash one HID report. A wireless transport needs to know that a report is the
 * one it thinks it is; the BCrypt provider set is imported for exactly this.
 * GAP: the algorithm selection and what the digest is compared against.
 */
static NTSTATUS
HbHashReport(_Inout_ PHB_DEVICE Device, _In_ PVOID Report, _In_ ULONG Length,
             _Out_ PUCHAR Digest)
{
    HB_BCRYPT_HASH_HANDLE hash = NULL;
    NTSTATUS status;

    if (Device->HashAlgorithm == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    status = BCryptCreateHash(Device->HashAlgorithm, &hash, NULL, 0, NULL, 0, 0);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = BCryptHashData(hash, (PUCHAR)Report, Length, 0);
    if (NT_SUCCESS(status)) {
        status = BCryptFinishHash(hash, Digest, HB_HASH_LENGTH, 0);
    }
    BCryptDestroyHash(hash);
    return status;
}

static NTSTATUS
HbOpenHashAlgorithm(_Inout_ PHB_DEVICE Device)
{
    NTSTATUS status;

    /* GAP: the algorithm id string used by the original. */
    status = BCryptOpenAlgorithmProvider(&Device->HashAlgorithm, L"SHA256", NULL, 0);
    if (!NT_SUCCESS(status)) {
        Device->HashAlgorithm = NULL;
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Presence notification                                              */
/* ------------------------------------------------------------------ */

/*
 * When the Bluetooth link drops the class driver has to be told, otherwise the
 * HID device looks alive but never reports again.
 * GAP: the signature the original uses for HidNotifyPresence.
 */
static VOID
HbNotifyPresence(_Inout_ PHB_DEVICE Device, _In_ BOOLEAN Present)
{
    PHID_NOTIFY_PRESENCE notify;
    UNICODE_STRING routine;

    Device->Present = Present;

    RtlInitUnicodeString(&routine, L"HidNotifyPresence");
    notify = (PHID_NOTIFY_PRESENCE)MmGetSystemRoutineAddress(&routine);
    if (notify != NULL) {
        (VOID)notify(Device, Present);
    }
}

/* ------------------------------------------------------------------ */
/* QoS timer                                                          */
/* ------------------------------------------------------------------ */

static VOID
HbQosDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    PHB_DEVICE device = (PHB_DEVICE)Context;
    KIRQL irql;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (device == NULL) {
        return;
    }
    KeAcquireSpinLock(&device->StateLock, &irql);
    /* GAP: apply the sniff interval derived from HostMaxLatency/HostMinTimeout. */
    device->Present = device->Present;
    KeReleaseSpinLock(&device->StateLock, irql);
}

static VOID
HbArmQosTimer(_Inout_ PHB_DEVICE Device)
{
    LARGE_INTEGER due;

    /* HostMinTimeout is in 100 ns units for the timer; GAP: the real conversion. */
    due.QuadPart = -((LONGLONG)(Device->HostMinTimeout ? Device->HostMinTimeout : 1000) * 10);
    KeSetTimer(&Device->QosTimer, due, &Device->QosDpc);
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                   */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
HbAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PHB_DEVICE device;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Pdo);

    status = IoCreateDevice(DriverObject, sizeof(HB_DEVICE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PHB_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;
    KeInitializeSpinLock(&device->StateLock);
    IoInitializeRemoveLockEx(&device->RemoveLock, HB_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));
    KeInitializeTimer(&device->QosTimer);
    KeInitializeDpc(&device->QosDpc, HbQosDpc, device);

    (VOID)HbOpenHashAlgorithm(device);

    /* GAP: the Bluetooth QoS values come from the HIDBTH Parameters key. */
    device->HostMaxLatency = 0;
    device->HostMinTimeout = 0;
    HbArmQosTimer(device);

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING routine;
    PHID_REGISTER_MINIDRIVER hidRegisterMinidriver;
    NTSTATUS status;

    RtlZeroMemory(&g_Hb, sizeof(g_Hb));
    RtlZeroMemory(&g_HbRegistration, sizeof(g_HbRegistration));

    DriverObject->DriverExtension->AddDevice = HbAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = HbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = HbPassThrough;

    g_HbRegistration.DriverObject = DriverObject;
    g_HbRegistration.RegistryPath = RegistryPath;
    g_HbRegistration.RevisionsCompatible = 1;

    RtlInitUnicodeString(&routine, L"HidRegisterMinidriver");
    hidRegisterMinidriver = (PHID_REGISTER_MINIDRIVER)MmGetSystemRoutineAddress(&routine);
    if (hidRegisterMinidriver == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    status = hidRegisterMinidriver(&g_HbRegistration);

    /* GAP: the PnP notification that watches for Bluetooth HID devices. */
    (VOID)g_EnumeratorPrefix;
    (VOID)g_ParametersKey;
    (VOID)g_ValueBluetoothAddress;
    (VOID)g_ValueHostMaxLatency;
    (VOID)g_ValueHostMinTimeout;
    (VOID)g_ValueQosSetting;

    (VOID)&HbHashReport;
    (VOID)&HbNotifyPresence;
    (VOID)IoRegisterPlugPlayNotification;
    (VOID)IoAllocateErrorLogEntry;
    return status;
}