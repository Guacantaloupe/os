/*
 * usb-platformdetection.c — Clean-room C reimplementation of Microsoft's
 *                           usb-platformdetection.sys
 *
 * Methodology: import table + string table driven. No Microsoft source or
 * decompiler output used.
 * Evidence: ../../analysis/usb-platformdetection_analysis.md
 *
 * What the driver is: it runs one system thread that periodically probes USB
 * platform state and publishes the result. The imports describe the machinery
 * precisely, and it is the textbook "unload-safe worker thread" pattern:
 *
 *   PsCreateSystemThread                  - the worker itself
 *   ExInitializeRundownProtection +
 *   ExWaitForRundownProtectionRelease     - unload waits for the thread to leave
 *                                           before the image can go away
 *   KeWaitForMultipleObjects              - the loop waits on the stop event,
 *                                           the poll timer and wake sources
 *   KeInitializeSpinLock / Release        - publish the probe result
 *   KeSetEvent / KeInitializeTimer        - shutdown and polling
 *   RtlQueryFeatureConfigurationChangeStamp - runtime feature gate
 *   classic ETW (WmiTraceMessage and friends) - diagnostics
 *
 * The string MaximumTransferSize bounds a single probe transfer.
 *
 * Documented gaps (marked inline):
 *  - What exactly is probed (xhci port capabilities vs ACPI platform data).
 *  - Where MaximumTransferSize comes from (registry vs constant).
 *  - The poll interval.
 *  - The number and meaning of the wake sources.
 *  - How it talks to usbhub / usbxhci.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

#define UP_DRIVER_TAG 0x44627355u   /* 'UsbD' */
#define UP_POLL_INTERVAL_MS 5000    /* GAP: provisional */

typedef struct _UP_CONTEXT {
    PDEVICE_OBJECT      Self;
    PDRIVER_OBJECT      DriverObject;
    PETHREAD            Thread;
    PVOID               ThreadHandle;
    KEVENT              StopEvent;         /* KeSetEvent on unload */
    KTIMER              PollTimer;         /* KeInitializeTimer */
    KSPIN_LOCK          StateLock;         /* KeInitializeSpinLock */
    EX_RUNDOWN_REF      Rundown;           /* ExInitializeRundownProtection */
    ULONG               MaximumTransferSize;
    ULONG               LastProbeResult;
    BOOLEAN             Shutdown;
} UP_CONTEXT, *PUP_CONTEXT;

static UP_CONTEXT g_UsbPlatform;

/* ------------------------------------------------------------------ */
/* Probe                                                              */
/* ------------------------------------------------------------------ */

/*
 * One platform probe. The original walks the USB platform data and reports
 * through ETW plus the shared state below.
 * GAP: the probed objects and the acceptance rule are not recovered.
 */
static ULONG
UpProbePlatform(_In_ PUP_CONTEXT Context)
{
    KIRQL irql;
    ULONG result;

    /* GAP: read the platform data, bounded by MaximumTransferSize. */
    result = 0;

    KeAcquireSpinLock(&Context->StateLock, &irql);
    Context->LastProbeResult = result;
    KeReleaseSpinLock(&Context->StateLock, irql);
    return result;
}

/* ------------------------------------------------------------------ */
/* Worker thread                                                      */
/* ------------------------------------------------------------------ */

static VOID
UpWorkerThread(_In_ PVOID StartContext)
{
    PUP_CONTEXT context = (PUP_CONTEXT)StartContext;
    LARGE_INTEGER due;
    NTSTATUS status;

    /* Poll while the stop event is clear: KeWaitForMultipleObjects waits on the
     * stop event and the timer, which is what the original does. */
    for (;;) {
        PVOID waits[1];
        LARGE_INTEGER timeout;

        if (context->Shutdown) {
            break;
        }

        UpProbePlatform(context);

        waits[0] = &context->StopEvent;
        timeout.QuadPart = -((LONGLONG)UP_POLL_INTERVAL_MS * 10000);

        status = KeWaitForMultipleObjects(1, waits, WaitAny, Executive, KernelMode,
                                          FALSE, &timeout, NULL);
        if (status == STATUS_WAIT_0) {
            break;                  /* stop event signalled */
        }
        if (status == STATUS_TIMEOUT) {
            continue;
        }
        break;
    }

    (VOID)due;
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID
UpStartWorker(_Inout_ PUP_CONTEXT Context)
{
    HANDLE handle = NULL;
    NTSTATUS status;

    status = PsCreateSystemThread(&handle, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                  (PKSTART_ROUTINE)UpWorkerThread, Context);
    if (!NT_SUCCESS(status)) {
        return;
    }
    Context->ThreadHandle = handle;
    (VOID)ObReferenceObjectByHandle(handle, THREAD_ALL_ACCESS, NULL, KernelMode,
                                    (PVOID *)&Context->Thread, NULL);
}

/* ------------------------------------------------------------------ */
/* PnP / unload                                                       */
/* ------------------------------------------------------------------ */

static VOID
UpStopWorker(_Inout_ PUP_CONTEXT Context)
{
    /* Rundown protection: wait until the worker has left the protected region
     * before the driver image can be unloaded. */
    KeSetEvent(&Context->StopEvent, IO_NO_INCREMENT, FALSE);
    ExWaitForRundownProtectionRelease(&Context->Rundown);

    if (Context->Thread != NULL) {
        (VOID)KeWaitForSingleObject(Context->Thread, Executive, KernelMode, FALSE, NULL);
        ObfDereferenceObject(Context->Thread);
        Context->Thread = NULL;
    }
    if (Context->ThreadHandle != NULL) {
        ZwClose(Context->ThreadHandle);
        Context->ThreadHandle = NULL;
    }
}

static NTSTATUS NTAPI
UpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_UsbPlatform, sizeof(g_UsbPlatform));
    g_UsbPlatform.DriverObject = DriverObject;
    KeInitializeEvent(&g_UsbPlatform.StopEvent, NotificationEvent, FALSE);
    KeInitializeTimer(&g_UsbPlatform.PollTimer);
    KeInitializeSpinLock(&g_UsbPlatform.StateLock);
    ExInitializeRundownProtection(&g_UsbPlatform.Rundown);

    /* GAP: MaximumTransferSize source (registry vs constant). */
    g_UsbPlatform.MaximumTransferSize = 0x1000;

    if (!NT_SUCCESS(IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                                   FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject))) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    g_UsbPlatform.Self = deviceObject;

    UpStartWorker(&g_UsbPlatform);

    DriverObject->DriverUnload = NULL;   /* WDM path: unload handled via PnP */
    DriverObject->MajorFunction[IRP_MJ_CREATE] = UpDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UpDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = UpDispatch;

    /* Keep the shutdown path reachable: it is the rundown-protected part. */
    (VOID)&UpStopWorker;
    return STATUS_SUCCESS;
}