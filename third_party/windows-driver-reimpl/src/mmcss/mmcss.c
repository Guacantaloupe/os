/*
 * mmcss.c — Clean-room C reimplementation of Microsoft's MMCSS.sys
 *            ("MMCSS Driver", 88 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MMCSS Driver"; ONE imported DLL (ntoskrnl), because it deals only in
 *    scheduling policy and touches no hardware.
 * 2. MMCSS is the Multimedia Class Scheduler Service. Ordinary scheduling is FAIR - every thread gets
 *    slices in turn - and audio playback cannot survive fairness, because a starved buffer is an audible
 *    pop. MMCSS gives multimedia threads special treatment: a raised priority, a guaranteed share of CPU
 *    per period rather than slice-stealing, and a lowered priority for other threads while a multimedia
 *    thread is active.
 * 3. Scheduling Category is the central abstraction: an application does not ask for a priority, it says
 *    "I am an audio stream", and the system decides what that means. The categories are Audio, Capture,
 *    DisplayPostProcessing, Pro Audio and Games, and Pro Audio is the most aggressive - it can take the
 *    machine into an exclusive scheduling mode, trading everything else for determinism. TaskIndex,
 *    \MmThread and \Notification are the plumbing: one index per registered task, one registration per
 *    multimedia thread, one channel for state changes such as the audio endpoint disappearing.
 * 4. The balance in this design is worth naming. MMCSS raises priority but caps it, keeps foreground
 *    threads able to preempt, and takes nothing when idle. That is the principle that an application may
 *    choose a CATEGORY but never a NUMBER - otherwise any program could promote itself to real time and
 *    become a denial of service.
 * 5. This makes a fourth resource allocator in this project, alongside pacer (network packet rate), qWave
 *    (network bandwidth reservations) and bam (background application activity). Same idea, different
 *    resource each time.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The category-to-priority mapping.
 *  - How the CPU quota is computed.
 *  - Task lifetime.
 *  - The interface into the kernel scheduler.
 *  - How exclusive mode is implemented.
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

#define MM_POOL_TAG 0x73736d6du   /* 'mmss' */
#define MM_MAX_TASKS 8

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\MMCSS";
static const WCHAR g_TaskIndexPath[] = L"\\Device\\MMCSS\\TaskIndex";
static const WCHAR g_MmThread[] = L"\\MmThread";
static const WCHAR g_Notification[] = L"\\Notification";
static const WCHAR g_ValueCategory[] = L"Scheduling Category";
static const WCHAR g_ValuePriority[] = L"Priority";

/* The five standard categories. An application picks one of these, never a number. */
typedef enum _MM_CATEGORY {
    MmAudio = 0,
    MmCapture,
    MmDisplayPostProcessing,
    MmProAudio,
    MmGames
} MM_CATEGORY;

/* A registered multimedia task. */
typedef struct _MM_TASK {
    ULONG       TaskIndex;
    ULONG       ProcessId;
    MM_CATEGORY Category;
    LONG        Priority;           /* granted by the system, not requested */
    ULONG       QuotaPercent;       /* share of CPU per period */
    ULONG       PeriodMs;
    ULONG       ThreadCount;
    BOOLEAN     Exclusive;
    BOOLEAN     Active;
} MM_TASK, *PMM_TASK;

typedef struct _MM_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MM_TASK         Tasks[MM_MAX_TASKS];
    ULONG           TaskCount;
    ULONG           Registered;
    ULONG           Notifications;
    ULONG           Rejected;
    LONG            PriorityCap;    /* the ceiling no category may exceed */
    EX_RUNDOWN_REF  Rundown;
} MM_STATE, *PMM_STATE;

static MM_STATE g_Mm;

/* ------------------------------------------------------------------ */
/* Category mapping                                                  */
/* ------------------------------------------------------------------ */

/*
 * The mapping from category to priority and quota is the system's, and it is deliberately capped. Pro
 * Audio asks for the most and gets an exclusive mode; Games sits below it; Audio is modest. What matters
 * is that the numbers came from here, not from the caller.
 * GAP: the real table, which varies with the platform.
 */
static VOID
MmMapCategory(_In_ MM_CATEGORY Category, _Out_ PLONG Priority, _Out_ PULONG QuotaPercent,
              _Out_ PULONG PeriodMs, _Out_ PBOOLEAN Exclusive)
{
    *Exclusive = FALSE;
    *PeriodMs = 10;

    switch (Category) {
    case MmAudio:
        *Priority = 8;
        *QuotaPercent = 20;
        break;
    case MmCapture:
        *Priority = 8;
        *QuotaPercent = 20;
        break;
    case MmDisplayPostProcessing:
        *Priority = 10;
        *QuotaPercent = 30;
        break;
    case MmProAudio:
        *Priority = 16;
        *QuotaPercent = 90;
        *Exclusive = TRUE;          /* trades everything else for determinism */
        *PeriodMs = 3;
        break;
    case MmGames:
        *Priority = 12;
        *QuotaPercent = 40;
        break;
    default:
        *Priority = 8;
        *QuotaPercent = 20;
        break;
    }

    (VOID)g_ValueCategory;
    (VOID)g_ValuePriority;
}

/* ------------------------------------------------------------------ */
/* Registration                                                      */
/* ------------------------------------------------------------------ */

/*
 * Registering yields a TaskIndex. Note the cap: whatever the category asks for is clamped, because an
 * application that could name its own priority would make itself real time and starve the machine.
 */
static NTSTATUS
MmRegisterTask(_Inout_ PMM_STATE State, _In_ ULONG ProcessId, _In_ MM_CATEGORY Category,
               _Out_ PULONG TaskIndex)
{
    KIRQL irql;
    PMM_TASK task;
    LONG priority = 0;
    ULONG quota = 0;
    ULONG period = 0;
    BOOLEAN exclusive = FALSE;

    if (Category > MmGames) {
        State->Rejected++;
        return STATUS_INVALID_PARAMETER;
    }

    MmMapCategory(Category, &priority, &quota, &period, &exclusive);
    if (priority > State->PriorityCap) {
        priority = State->PriorityCap;      /* the ceiling always wins */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->TaskCount >= MM_MAX_TASKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        State->Rejected++;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    task = &State->Tasks[State->TaskCount++];
    RtlZeroMemory(task, sizeof(*task));
    task->TaskIndex = State->TaskCount;
    task->ProcessId = ProcessId;
    task->Category = Category;
    task->Priority = priority;
    task->QuotaPercent = quota;
    task->PeriodMs = period;
    task->Exclusive = exclusive;
    task->Active = TRUE;
    State->Registered++;
    KeReleaseSpinLock(&State->Lock, irql);

    *TaskIndex = task->TaskIndex;
    (VOID)g_DeviceName;
    (VOID)g_TaskIndexPath;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Multimedia threads                                                */
/* ------------------------------------------------------------------ */

/*
 * A thread joins a task and inherits its treatment. Registration is per thread, which is what lets one
 * process run an audio thread at MMCSS priority and a UI thread normally.
 */
static NTSTATUS
MmRegisterThread(_Inout_ PMM_STATE State, _In_ ULONG TaskIndex)
{
    ULONG i;

    for (i = 0; i < State->TaskCount; i++) {
        if (State->Tasks[i].TaskIndex != TaskIndex || !State->Tasks[i].Active) {
            continue;
        }
        State->Tasks[i].ThreadCount++;
        (VOID)g_MmThread;
        return STATUS_SUCCESS;
    }
    State->Rejected++;
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Notification                                                      */
/* ------------------------------------------------------------------ */

/*
 * The notification channel is how a task learns that something it depends on went away - an audio
 * endpoint being removed, for instance. Without it a multimedia thread would simply keep running against
 * a device that no longer exists.
 */
static ULONG
MmNotifyTask(_Inout_ PMM_STATE State, _In_ ULONG TaskIndex)
{
    ULONG i;

    for (i = 0; i < State->TaskCount; i++) {
        if (State->Tasks[i].TaskIndex != TaskIndex) {
            continue;
        }
        State->Tasks[i].Active = FALSE;
        State->Notifications++;
        (VOID)g_Notification;
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG taskIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Mm, sizeof(g_Mm));
    KeInitializeSpinLock(&g_Mm.Lock);
    ExInitializeRundownProtection(&g_Mm.Rundown);
    g_Mm.PriorityCap = 16;              /* no category may exceed this */

    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mm.Self = deviceObject;

    /* An audio stream registers, a thread joins, and an audio endpoint disappears. */
    (VOID)MmRegisterTask(&g_Mm, 4242, MmAudio, &taskIndex);
    (VOID)MmRegisterThread(&g_Mm, taskIndex);
    (VOID)MmNotifyTask(&g_Mm, taskIndex);

    /* The KMDF registration is not used here - this is a plain WDM-style driver - and the kernel
     * scheduler interface is a GAP: its functions are not declared in this header set. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MmPassThrough;
    return STATUS_SUCCESS;
}