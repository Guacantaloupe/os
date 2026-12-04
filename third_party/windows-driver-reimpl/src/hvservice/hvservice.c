/*
 * hvservice.c — Clean-room C reimplementation of Microsoft's hvservice.sys
 *                ("Hypervisor Boot Driver", 107 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Hypervisor Boot Driver"; three DLLs - ntoskrnl, winhvr and
 *    ext-ms-win-ntos-ksr-l1-1-2.
 * 2. The string table names the hypervisor's own binaries, which no driver in this project has done before:
 *    hvloader.dll the loader, hvax64.exe the AMD hypervisor (hva = HyperVisor AMD) and hvix64.exe the Intel
 *    one. So hvservice drives the boot of a component that sits BELOW the Windows kernel.
 * 3. That is why those binaries are .exe and not .sys: the hypervisor runs in root mode (VMX root / SVM
 *    host), follows none of the Windows driver model - no DriverEntry, no IRPs - carries its own memory
 *    management and scheduling, and depends on no kernel service. The extension is only a file format; the
 *    way it is loaded is entirely custom. This is the key architectural fact about Hyper-V: the Windows
 *    kernel is the hypervisor's GUEST, the root partition.
 * 4. SecFW under Hardware\Description\System is Secure Firmware, tied to Secure Launch and DRTM: the
 *    hypervisor measures firmware as it starts. And ext-ms-win-ntos-ksr-l1-1-2 is the Kernel Soft Restart API
 *    set, the same family basicdisplay imports (-l1-1-5 there), which means the hypervisor can rebuild kernel
 *    state without rebooting the machine - the basis of a VM warm restart.
 * 5. The family this driver begins, all already covered in this project: hvservice boots the hypervisor,
 *    winhvr (round 200) is the root partition interface, and vmswitch, vmsproxy, the vmbkmcl clients, hvcrash
 *    and vkrnlintvsc all sit above it.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The hvloader loading mechanism.
 *  - VMCS/VMCB initialisation.
 *  - What SecFW measures.
 *  - The KSR implementation.
 *  - The full meaning of the configuration values.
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
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define HV_POOL_TAG 0x76737668u   /* 'hvsv' */

/* Observed strings: the hypervisor's real binaries. */
static const WCHAR g_LoaderPath[] = L"\\SystemRoot\\System32\\hvloader.dll";
static const WCHAR g_AmdBinaryPath[] = L"\\SystemRoot\\System32\\hvax64.exe";
static const WCHAR g_IntelBinaryPath[] = L"\\SystemRoot\\System32\\hvix64.exe";
static const WCHAR g_ConfigKey[] =
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Virtualization\\Hypervisor";
static const WCHAR g_SecFwKey[] =
    L"\\Registry\\Machine\\Hardware\\Description\\System\\SecFW";
static const WCHAR g_ValueRetailEvents[] = L"RetailEvents";
static const WCHAR g_ValueInternalEvents[] = L"InternalEvents";
static const WCHAR g_ValueUpdateStatus[] = L"Update Status";

/* Which vendor's hypervisor binary applies. A machine has one or the other, never both. */
typedef enum _HV_VENDOR {
    HvVendorIntel = 0,
    HvVendorAmd,
    HvVendorUnknown
} HV_VENDOR;

typedef enum _HV_STATE_CODE {
    HvNotStarted = 0,
    HvLoaderLoaded,
    HvImageLoaded,
    HvRunning
} HV_STATE_CODE;

typedef struct _HV_STATE {
    PDRIVER_OBJECT  DriverObject;
    KSPIN_LOCK      Lock;
    HV_VENDOR       Vendor;
    PCWSTR          BinaryPath;
    HV_STATE_CODE   State;
    ULONG           SecFwMeasurements;
    ULONG           KsrCapable;
    ULONG           RetailEvents;
    ULONG           InternalEvents;
    BOOLEAN         Configured;
    EX_RUNDOWN_REF  Rundown;
} HV_STATE, *PHV_STATE;

static HV_STATE g_Hv;

/* ------------------------------------------------------------------ */
/* Boot                                                              */
/* ------------------------------------------------------------------ */

/*
 * Selecting the binary is the first decision and it is architectural, not cosmetic: the Intel hypervisor and
 * the AMD one are separate executables because root mode entry differs between VMX and SVM. Getting this wrong
 * does not fail gracefully - it fails to start at all.
 * GAP: the hvloader invocation and the memory the hypervisor image needs.
 */
static NTSTATUS
HvSelectBinary(_Inout_ PHV_STATE State, _In_ HV_VENDOR Vendor)
{
    State->Vendor = Vendor;

    switch (Vendor) {
    case HvVendorIntel:
        State->BinaryPath = g_IntelBinaryPath;
        State->State = HvImageLoaded;
        break;
    case HvVendorAmd:
        State->BinaryPath = g_AmdBinaryPath;
        State->State = HvImageLoaded;
        break;
    case HvVendorUnknown:
    default:
        return STATUS_NOT_SUPPORTED;    /* no hypervisor for this CPU */
    }

    (VOID)g_LoaderPath;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Secure firmware                                                   */
/* ------------------------------------------------------------------ */

/*
 * Secure Firmware measurement is what makes the boot trustworthy: the hypervisor hashes firmware before
 * trusting it, and this driver records the outcome where the platform can see it.
 * GAP: what exactly is measured and how the result is stored.
 */
static NTSTATUS
HvMeasureFirmware(_Inout_ PHV_STATE State)
{
    State->SecFwMeasurements++;
    (VOID)g_SecFwKey;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Soft restart                                                      */
/* ------------------------------------------------------------------ */

/*
 * Kernel Soft Restart lets the kernel's state be rebuilt without rebooting the machine - it is the mechanism
 * behind a VM warm restart. The API set import (ext-ms-win-ntos-ksr-l1-1-2) is what says the hypervisor can
 * participate.
 */
static VOID
HvEnableKsr(_Inout_ PHV_STATE State)
{
    State->KsrCapable = 1;
    (VOID)g_ConfigKey;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

static VOID
HvLoadConfiguration(_Inout_ PHV_STATE State)
{
    State->RetailEvents = 0;
    State->InternalEvents = 0;
    State->Configured = TRUE;

    (VOID)g_ValueRetailEvents;
    (VOID)g_ValueInternalEvents;
    (VOID)g_ValueUpdateStatus;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Hv, sizeof(g_Hv));
    KeInitializeSpinLock(&g_Hv.Lock);
    ExInitializeRundownProtection(&g_Hv.Rundown);
    g_Hv.DriverObject = DriverObject;

    HvLoadConfiguration(&g_Hv);

    /* An Intel machine: the Intel binary, then firmware measurement and KSR. */
    (VOID)HvSelectBinary(&g_Hv, HvVendorIntel);
    (VOID)HvMeasureFirmware(&g_Hv);
    HvEnableKsr(&g_Hv);
    g_Hv.State = HvRunning;

    /* The winhvr attachment and the hvloader invocation are GAPs: winhv.h is not in this header set, so they
     * are recorded rather than stubbed. */
    return STATUS_SUCCESS;
}