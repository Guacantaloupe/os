/*
 * drmkaud.c — Clean-room C reimplementation of Microsoft's drmkaud.sys
 *             ("Microsoft Trusted Audio Drivers" 10.0.26100.9818)
 *
 * Methodology: this image has **no public PDB symbols**, but it is tiny enough
 * to be read instruction by instruction: .text is 198 bytes and the whole
 * import table is two functions. Evidence: ../../analysis/drmkaud_analysis.md
 *
 * What the driver is: a pure glue driver for DRMK (the DirectMusic kernel
 * component). Its entire job is
 *
 *     NTSTATUS DriverEntry(...)
 *     {
 *         __security_init_cookie();
 *         DrmGetFilterDescriptor(&descriptor);        // drmk.sys
 *         g_DrmFilterDescriptor = descriptor;         // .data 0x3020
 *         return KsInitializeDriver(DriverObject, RegistryPath,
 *                                   &g_FilterTemplate); // .rdata 0x2000
 *     }
 *
 * There is no device, no IOCTL, no registry access, no tracing: every audio
 * semantic lives in drmk.sys, and every KS semantic in ks.sys.
 *
 * Recovered facts:
 *  - imports: exactly ks.sys!KsInitializeDriver and drmk.sys!DrmGetFilterDescriptor
 *  - .text holds only: __fastfail(2) at 0x1010, a `ret 0` stub at 0x1030,
 *    __security_check_cookie at 0x1050, an indirect-call thunk at 0x1090 and an
 *    IAT thunk at 0x10c0
 *  - DriverEntry (INIT 0x6010) calls __security_init_cookie (0x6044) and then
 *    the init body (0x6078)
 *  - the init body stores the DRMK descriptor at .data 0x3020 and passes the
 *    .rdata 0x2000 KSFILTER_DESCRIPTOR template to KsInitializeDriver
 *
 * Documented gaps (marked inline):
 *  - The field-by-field contents of the .rdata 0x2000 filter template.
 *  - Whether the global at .data 0x3020 is later consumed by a drmk.sys callback.
 *  - All function names are project-assigned (no PDB publics).
 */

#include <ddk/ntddk.h>

/* The shipped DDK headers carry ks.h under a different name; the only KS types
 * this driver needs are declared locally (project convention). */
typedef struct _KSFILTER_DESCRIPTOR {
    const void *Dispatch;
    ULONG       Flags;
    ULONG       ReferenceGuid;
    ULONG       Version;
    ULONG       Size;
    ULONG       Reserved[4];
} KSFILTER_DESCRIPTOR, *PKSFILTER_DESCRIPTOR;

NTKERNELAPI NTSTATUS NTAPI KsInitializeDriver(_In_ PDRIVER_OBJECT DriverObject,
                                              _In_ PUNICODE_STRING RegistryPath,
                                              _In_opt_ PKSFILTER_DESCRIPTOR Descriptor);

/* drmk.sys export, not declared by the shipped DDK headers. */
NTKERNELAPI NTSTATUS NTAPI DrmGetFilterDescriptor(_Out_ PVOID *FilterDescriptor);

/* Observed globals: the DRMK-owned descriptor pointer (.data 0x3020) and the
 * filter template handed to KsInitializeDriver (.rdata 0x2000). */
static PVOID g_DrmFilterDescriptor;
static KSFILTER_DESCRIPTOR g_FilterTemplate;

/* Init body (INIT 0x6078). */
static NTSTATUS
DrmkAudInit(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PVOID descriptor = NULL;

    /* 0x6093: DrmGetFilterDescriptor(&descriptor) */
    (VOID)DrmGetFilterDescriptor(&descriptor);
    g_DrmFilterDescriptor = descriptor;             /* 0x60ae -> .data 0x3020 */

    /* 0x60b8: the template lives in .rdata and is passed as the third argument.
     * GAP: the template's pins/nodes/categories are not reproduced; only the
     * descriptor size is set so that ks.sys accepts the block shape. */
    g_FilterTemplate.Size = sizeof(KSFILTER_DESCRIPTOR);
    return KsInitializeDriver(DriverObject, RegistryPath, &g_FilterTemplate);
}

/* DriverEntry = INIT 0x6010. */
NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    /* The image's only other INIT function is __security_init_cookie (0x6044),
     * which the compiler inserts; it has no observable behaviour of its own. */
    return DrmkAudInit(DriverObject, RegistryPath);
}
