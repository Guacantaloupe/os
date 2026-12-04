/*
 * windowstrustedrt.c — Clean-room C reimplementation of Microsoft's WindowsTrustedRT.sys
 *                       ("Windows Trusted Runtime Interface Driver", 106 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows Trusted Runtime Interface Driver"; three DLLs - ntoskrnl, WDFLDR and
 *    WppRecorder.
 * 2. This is the far side of windowstrustedrtproxy, already done here. The proxy runs in the normal kernel;
 *    THIS driver runs in the secure world, VTL1, and is what the proxy calls. In VBS terms: user mode and the
 *    Windows kernel live in VTL0, a VTL call crosses into the secure kernel where this driver and the secure
 *    services live.
 * 3. The {4E815EE1-20F8-41EF-8CFF-3C283F02D722}\SecureService string names an interface class and an instance.
 *    A Secure Service in VBS provides key management, credential protection and code integrity checks; its
 *    consumers are Credential Guard (LSA isolation), Device Guard and HVCI, and the virtual TPM.
 * 4. The {%08lx-%04x-...} template shows guids being FORMATTED at run time rather than only a fixed set
 *    existing, because each service instance - several services, sessions and clients - needs its own identity.
 * 5. One clarification worth writing down: a VTL is not a virtual machine. It is the same physical cores with
 *    two memory views, where VTL1's memory is invisible to VTL0 because second-level address translation
 *    enforces it, and switching levels is a hardware operation. So this driver is not more secure because it
 *    is written better - it is more secure because it runs where the normal kernel cannot look. Every ACL,
 *    signature and policy in this project ultimately rests on having an execution environment the normal
 *    kernel cannot reach.
 * 6. Relative to ksecdd and cng, which do cryptography IN the normal kernel, this driver does it in the secure
 *    world: with VBS enabled the keys move out of the kernel's reach, so compromising the kernel still does not
 *    yield the keys. That is the whole promise of Credential Guard.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The Secure Service interface methods.
 *  - Communication with the secure kernel.
 *  - Guid allocation rules.
 *  - Where keys are actually stored.
 *  - The cost of a VTL switch.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define TR_POOL_TAG 0x72737777u   /* 'wwsr' */
#define TR_MAX_SERVICES 8

/* Observed strings. */
static const WCHAR g_InterfaceClass[] =
    L"{4E815EE1-20F8-41EF-8CFF-3C283F02D722}\\SecureService";
static const WCHAR g_GuidFormat[] = L"{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}";

/* The trust level the code runs at. VTL0 is the normal world; VTL1 is the secure one. */
typedef enum _TR_TRUST_LEVEL {
    TrVtlNormal = 0,
    TrVtlSecure
} TR_TRUST_LEVEL;

/* What a secure service can do. */
typedef enum _TR_SERVICE_KIND {
    TrServiceKeyManagement = 0,
    TrServiceCredentialProtection,
    TrServiceCodeIntegrity,
    TrServiceVirtualTpm
} TR_SERVICE_KIND;

/* A secret held in the secure world. It is never copied into VTL0 - only handles cross the boundary. */
typedef struct _TR_SECRET {
    ULONG       SecretId;
    ULONG       Kind;
    ULONG       Length;
    BOOLEAN     Exportable;
    BOOLEAN     InUse;
} TR_SECRET, *PTR_SECRET;

/* One registered secure service instance. */
typedef struct _TR_SERVICE {
    ULONG           ServiceId;
    TR_SERVICE_KIND Kind;
    ULONG           GuidData1;
    USHORT          GuidData2;
    USHORT          GuidData3;
    ULONG           CallsServed;
    BOOLEAN         Registered;
} TR_SERVICE, *PTR_SERVICE;

typedef struct _TR_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    TR_TRUST_LEVEL  CurrentLevel;
    TR_SERVICE      Services[TR_MAX_SERVICES];
    ULONG           ServiceCount;
    TR_SECRET       Secrets[TR_MAX_SERVICES];
    ULONG           SecretCount;
    ULONG           VtlSwitches;
    ULONG           CrossWorldCalls;
    ULONG           RefusedExports;     /* attempts to hand a secret to VTL0 */
    EX_RUNDOWN_REF  Rundown;
} TR_STATE, *PTR_STATE;

static TR_STATE g_Tr;

/* ------------------------------------------------------------------ */
/* Services                                                          */
/* ------------------------------------------------------------------ */

/*
 * Registering a service allocates its identity at run time from the guid template, because more than one
 * instance of the same service kind can exist at once and each needs to be addressed separately.
 * GAP: the secure kernel's service registry.
 */
static NTSTATUS
TrRegisterService(_Inout_ PTR_STATE State, _In_ TR_SERVICE_KIND Kind,
                  _In_ ULONG GuidData1, _In_ USHORT GuidData2, _In_ USHORT GuidData3,
                  _Out_ PULONG ServiceId)
{
    KIRQL irql;
    PTR_SERVICE service;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ServiceCount >= TR_MAX_SERVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    service = &State->Services[State->ServiceCount++];
    RtlZeroMemory(service, sizeof(*service));
    service->ServiceId = State->ServiceCount;
    service->Kind = Kind;
    service->GuidData1 = GuidData1;
    service->GuidData2 = GuidData2;
    service->GuidData3 = GuidData3;
    service->Registered = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *ServiceId = service->ServiceId;
    (VOID)g_InterfaceClass;
    (VOID)g_GuidFormat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Secrets                                                           */
/* ------------------------------------------------------------------ */

/*
 * The rule that makes the secure world worth having: a secret can be USED here but not exported to VTL0.
 * Only a handle crosses the boundary. If exporting were allowed the isolation would achieve nothing, because
 * compromising the normal kernel would simply ask for the key.
 * GAP: the actual storage and the crypto operations performed on the secret.
 */
static NTSTATUS
TrCreateSecret(_Inout_ PTR_STATE State, _In_ ULONG Kind, _In_ ULONG Length,
               _In_ BOOLEAN Exportable, _Out_ PULONG SecretId)
{
    KIRQL irql;
    PTR_SECRET secret;

    if (Length == 0) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SecretCount >= TR_MAX_SERVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    secret = &State->Secrets[State->SecretCount++];
    RtlZeroMemory(secret, sizeof(*secret));
    secret->SecretId = State->SecretCount;
    secret->Kind = Kind;
    secret->Length = Length;
    secret->Exportable = Exportable;
    secret->InUse = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *SecretId = secret->SecretId;
    return STATUS_SUCCESS;
}

/*
 * A request from VTL0 for the secret's bytes is refused by design. Non-exportable secrets announce themselves
 * as unusable elsewhere, which is the point.
 */
static NTSTATUS
TrExportSecret(_Inout_ PTR_STATE State, _In_ ULONG SecretId, _In_ TR_TRUST_LEVEL CallerLevel,
               _Out_writes_(Capacity) UCHAR *Buffer, _In_ ULONG Capacity)
{
    ULONG i;

    if (Buffer == NULL || Capacity == 0) {
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < State->SecretCount; i++) {
        PTR_SECRET secret = &State->Secrets[i];

        if (secret->SecretId != SecretId || !secret->InUse) {
            continue;
        }
        if (CallerLevel != TrVtlSecure && !secret->Exportable) {
            State->RefusedExports++;
            return STATUS_ACCESS_DENIED;    /* the entire reason this driver exists */
        }
        /* GAP: copy out only what the caller may see. */
        RtlZeroMemory(Buffer, Capacity);
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* VTL                                                               */
/* ------------------------------------------------------------------ */

/*
 * A VTL switch is a hardware operation, not a function call, and it is expensive: the whole point of keeping
 * the boundary narrow is that crossing it costs.
 */
static NTSTATUS
TrEnterSecureWorld(_Inout_ PTR_STATE State)
{
    State->CurrentLevel = TrVtlSecure;
    State->VtlSwitches++;
    return STATUS_SUCCESS;
}

static NTSTATUS
TrServeCrossWorldCall(_Inout_ PTR_STATE State)
{
    if (State->CurrentLevel != TrVtlSecure) {
        return STATUS_ACCESS_DENIED;    /* secure services only run in the secure world */
    }
    State->CrossWorldCalls++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
TrPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG serviceId = 0;
    ULONG secretId = 0;
    UCHAR buffer[16];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Tr, sizeof(g_Tr));
    KeInitializeSpinLock(&g_Tr.Lock);
    ExInitializeRundownProtection(&g_Tr.Rundown);
    g_Tr.CurrentLevel = TrVtlSecure;    /* this driver lives in the secure world */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Tr.Self = deviceObject;

    /* Credential Guard's key store, a cross-world call, and a refused export. */
    (VOID)TrRegisterService(&g_Tr, TrServiceCredentialProtection, 0x4E815EE1, 0x20F8, 0x41EF, &serviceId);
    (VOID)TrCreateSecret(&g_Tr, 1, 32, FALSE, &secretId);
    (VOID)TrEnterSecureWorld(&g_Tr);
    (VOID)TrServeCrossWorldCall(&g_Tr);
    RtlZeroMemory(buffer, sizeof(buffer));
    (VOID)TrExportSecret(&g_Tr, secretId, TrVtlNormal, buffer, sizeof(buffer));

    /* The KMDF registration and the secure kernel interface are GAPs: wdf.h and the VBS headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TrPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TrPassThrough;
    return STATUS_SUCCESS;
}