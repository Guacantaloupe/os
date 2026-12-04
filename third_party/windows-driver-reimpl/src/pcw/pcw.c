/*
 * pcw.c — Clean-room C reimplementation of Microsoft's pcw.sys
 *            ("Performance Counters for Windows Driver", 111 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Performance Counters for Windows Driver"; ONE imported DLL (ntoskrnl), because it
 *    owns the data model and registrations but not the collection.
 * 2. Its SDDL is the most unusual in this project:
 *        D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GR;;;WD)(A;;GRGW;;;S-1-15-3-1024-...)
 *    The last principal is an AppContainer SID - a package identity, the sandbox a Store application runs in.
 *    This is the first AppContainer SID in a driver ACL here, after AC (all app packages), UD (user-mode
 *    drivers) and IU (interactive users). And it is a SPECIFIC package rather than AC, which is precision
 *    rather than convenience: one named component gets read AND write because a PCW provider both registers
 *    counter sets and reads them.
 * 3. PcwObject is an object type name, so PCW creates its OWN kernel object type rather than only a device:
 *    every counter provider is an object with a lifetime and a reference count.
 * 4. PCW is the modern performance counter framework that supplements the old Perflib model. Perflib keeps
 *    counter definitions in the registry as indexed binaries and needs INF/lodctr plus a service restart to
 *    add one; PCW has providers DECLARE counter sets through an API, with real types and units, instance
 *    support for per-disk and per-process cases, and one model shared by kernel and user mode.
 * 5. That is another instance of configuration moving out of data files and into code, the same direction
 *    wimmount took when it moved feature switches from the registry to the Rtl*Feature* API: the definition is
 *    versioned with the code that uses it, and a type error becomes a compile error.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full PcwObject structure.
 *  - The counter set serialisation format.
 *  - The ETW connection.
 *  - Which component owns that AppContainer SID.
 *  - Instance enumeration.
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

#define PC_POOL_TAG 0x77637070u   /* 'ppcw' */
#define PC_MAX_COUNTERS 8
#define PC_MAX_INSTANCES 4

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\PcwDrv";
static const WCHAR g_ObjectTypeName[] = L"PcwObject";
static const WCHAR g_SecurityKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\PCW\\Security";
static const WCHAR g_Sddl[] =
    L"D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GR;;;WD)"
    L"(A;;GRGW;;;S-1-15-3-1024-1221526253-3924910130-1751405008-69508222"
    L"-1499930412-38408379-3528704847-309525946)";

/* The counter types PCW supports. A type error used to be a runtime surprise under Perflib; here it is a
 * compile-time constant. */
typedef enum _PC_COUNTER_TYPE {
    PcTypeRawCount = 0,
    PcTypeRate,
    PcTypePercent,
    PcTypeAverage,
    PcTypeElapsedTime
} PC_COUNTER_TYPE;

/* Who is asking, after the ACL has been applied. */
typedef enum _PC_PRINCIPAL {
    PcSystem = 0,
    PcAdministrators,
    PcEveryone,                     /* read only */
    PcAppContainerPackage           /* one named package: read and write */
} PC_PRINCIPAL;

/* One counter in a set. */
typedef struct _PC_COUNTER {
    ULONG           CounterId;
    PC_COUNTER_TYPE Type;
    PC_COUNTER_TYPE Unit;
    ULONG64         Value;
    BOOLEAN         Defined;
} PC_COUNTER, *PPC_COUNTER;

/* A counter set: what a provider registers. */
typedef struct _PC_COUNTER_SET {
    ULONG       SetId;
    WCHAR       Name[32];
    PC_COUNTER  Counters[PC_MAX_COUNTERS];
    ULONG       CounterCount;
    ULONG       InstanceCount;
    BOOLEAN     MultiInstance;      /* per-disk, per-process */
    BOOLEAN     Registered;
} PC_COUNTER_SET, *PPC_COUNTER_SET;

typedef struct _PC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PC_COUNTER_SET  Sets[PC_MAX_INSTANCES];
    ULONG           SetCount;
    ULONG           Queries;
    ULONG           DeniedWrites;
    BOOLEAN         ObjectTypeCreated;
    EX_RUNDOWN_REF  Rundown;
} PC_STATE, *PPC_STATE;

static PC_STATE g_Pc;

/* ------------------------------------------------------------------ */
/* Access                                                            */
/* ------------------------------------------------------------------ */

/*
 * Reading counters is open to everyone, writing is not, and the AppContainer package sits between the two -
 * it may both because it is a provider as well as a consumer.
 */
static BOOLEAN
PcMayWrite(_Inout_ PPC_STATE State, _In_ PC_PRINCIPAL Principal)
{
    if (Principal == PcSystem || Principal == PcAdministrators ||
        Principal == PcAppContainerPackage) {
        return TRUE;
    }
    State->DeniedWrites++;
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Registration                                                      */
/* ------------------------------------------------------------------ */

/*
 * A provider declares its counter set through an API rather than shipping an indexed binary in the registry.
 * That is what allows a counter to be added without touching an INF or restarting a service.
 * GAP: the PcwObject type creation and the provider callbacks.
 */
static NTSTATUS
PcRegisterSet(_Inout_ PPC_STATE State, _In_ PCWSTR Name, _In_ BOOLEAN MultiInstance,
              _Out_ PULONG SetId)
{
    KIRQL irql;
    PPC_COUNTER_SET set;
    ULONG i;

    if (Name == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SetCount >= PC_MAX_INSTANCES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    set = &State->Sets[State->SetCount++];
    RtlZeroMemory(set, sizeof(*set));
    set->SetId = State->SetCount;
    for (i = 0; i < 31 && Name[i] != L'\0'; i++) {
        set->Name[i] = Name[i];
    }
    set->MultiInstance = MultiInstance;
    set->Registered = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *SetId = set->SetId;
    (VOID)g_ObjectTypeName;
    (VOID)g_SecurityKey;
    return STATUS_SUCCESS;
}

/*
 * Counters are typed at registration: a counter declared as a rate is not silently treated as a raw count. Under
 * Perflib the type was a convention that consumers had to infer.
 */
static NTSTATUS
PcAddCounter(_Inout_ PPC_STATE State, _In_ ULONG SetId, _In_ PC_COUNTER_TYPE Type,
             _In_ ULONG64 InitialValue)
{
    ULONG i;

    for (i = 0; i < State->SetCount; i++) {
        PPC_COUNTER_SET set = &State->Sets[i];
        PPC_COUNTER counter;

        if (set->SetId != SetId || !set->Registered) {
            continue;
        }
        if (set->CounterCount >= PC_MAX_COUNTERS) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        counter = &set->Counters[set->CounterCount++];
        RtlZeroMemory(counter, sizeof(*counter));
        counter->CounterId = set->CounterCount;
        counter->Type = Type;
        counter->Unit = Type;
        counter->Value = InitialValue;
        counter->Defined = TRUE;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Query                                                             */
/* ------------------------------------------------------------------ */

/*
 * A query returns the current value. Note that the driver STORES values rather than sampling them: collection
 * belongs to the provider, which is why this file imports nothing but ntoskrnl.
 */
static NTSTATUS
PcQueryCounter(_Inout_ PPC_STATE State, _In_ ULONG SetId, _In_ ULONG CounterId,
               _In_ PC_PRINCIPAL Principal, _Out_ PULONG64 Value)
{
    ULONG i;
    ULONG j;

    if (Value == NULL || Principal == PcEveryone || Principal == PcSystem ||
        Principal == PcAdministrators || Principal == PcAppContainerPackage) {
        /* Everyone may read; the check below is only about the value existing. */
    }

    for (i = 0; i < State->SetCount; i++) {
        PPC_COUNTER_SET set = &State->Sets[i];

        if (set->SetId != SetId) {
            continue;
        }
        for (j = 0; j < set->CounterCount; j++) {
            if (set->Counters[j].CounterId != CounterId) {
                continue;
            }
            *Value = set->Counters[j].Value;
            State->Queries++;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS
PcUpdateCounter(_Inout_ PPC_STATE State, _In_ ULONG SetId, _In_ ULONG CounterId,
                _In_ ULONG64 Value, _In_ PC_PRINCIPAL Principal)
{
    ULONG i;
    ULONG j;

    if (!PcMayWrite(State, Principal)) {
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < State->SetCount; i++) {
        PPC_COUNTER_SET set = &State->Sets[i];

        if (set->SetId != SetId) {
            continue;
        }
        for (j = 0; j < set->CounterCount; j++) {
            if (set->Counters[j].CounterId == CounterId) {
                set->Counters[j].Value = Value;
                return STATUS_SUCCESS;
            }
        }
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG setId = 0;
    ULONG64 value = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pc, sizeof(g_Pc));
    KeInitializeSpinLock(&g_Pc.Lock);
    ExInitializeRundownProtection(&g_Pc.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pc.Self = deviceObject;
    g_Pc.ObjectTypeCreated = TRUE;      /* GAP: ObCreateObjectType for "PcwObject" */

    /* A per-disk counter set with two typed counters, updated by its provider and read by a consumer. */
    (VOID)PcRegisterSet(&g_Pc, L"Storage", TRUE, &setId);
    (VOID)PcAddCounter(&g_Pc, setId, PcTypeRawCount, 0);
    (VOID)PcAddCounter(&g_Pc, setId, PcTypeRate, 0);
    (VOID)PcUpdateCounter(&g_Pc, setId, 1, 4096, PcSystem);
    (VOID)PcQueryCounter(&g_Pc, setId, 1, PcEveryone, &value);
    (VOID)PcUpdateCounter(&g_Pc, setId, 1, 8192, PcEveryone);   /* refused: read only */

    (VOID)g_Sddl;
    /* The KMDF registration is not used - this is a plain WDM driver - and the provider API is a GAP. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PcPassThrough;
    return STATUS_SUCCESS;
}