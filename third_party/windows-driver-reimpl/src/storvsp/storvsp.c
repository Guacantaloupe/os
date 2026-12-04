/*
 * storvsp.c — Clean-room C reimplementation of Microsoft's StorVSP.sys
 *              ("Storage vsp Driver", 315 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Storage vsp Driver"; five DLLs including vmbkmclr, the VMBus kernel communication library, and 222 strings - a lot for a driver this size, because
 *    it has a plug-in registry to describe.
 * 2. This is the host half of Hyper-V storage, paired with storvsc in the guest. Two VSP/VSC pairs now appear here, storage and PCI, and the storage one is the only pair with
 *    both halves in this project.
 * 3. StorVSP\Parsers\{GUID} with an OverrideParser is a plug-in registry of format parsers, which exists because the back end may be a VHDX file, a passthrough physical disk, a
 *    virtual Fibre Channel LUN or an ISO - each with its own metadata. GUID keys rather than names because parsers may come from third parties, and a GUID is guaranteed unique.
 * 4. ServiceName and the \Services\%wZ path show it reading OTHER services' configuration, because what is exported may be a service's own volume rather than a plain file.
 * 5. The parser's position in the path is the point: it turns a byte stream into sectors, because the guest sees a block device while the host holds a file. Converting files to
 *    blocks, as vhdmp does for local mounting and ramdisk for memory - except this one crosses a virtualisation boundary.
 * 6. Virtual Fibre Channel is the hidden complexity. A real FC HBA's LUNs are given to a guest, and FC requires a unique World Wide Name, so the WWN must be virtualised - which
 *    means NPIV. And unlike a virtual MAC or a virtual PCI id, a WWN is trusted by the storage array itself, so faking one requires the array's cooperation through zoning.
 *    The hardest case of identity virtualisation in this project, because an external system validates it.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The parser interface.
 *  - The VHDX format.
 *  - Virtual FC WWN assignment.
 *  - The vmbkmclr protocol.
 *  - Reading service configuration.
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
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define SV_POOL_TAG 0x76726f74u   /* 'torv' */
#define SV_MAX_PARSERS 4
#define SV_MAX_BACKENDS 4
#define SV_SECTOR 512

/* Observed strings. */
static const WCHAR g_ParsersKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\StorVSP\\Parsers\\{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}";
static const WCHAR g_OverrideParser[] = L"OverrideParser";
static const WCHAR g_ParsersRoot[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\StorVSP\\Parsers";
static const WCHAR g_ValueServiceName[] = L"ServiceName";
static const WCHAR g_ServiceKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\%wZ";
static const WCHAR g_DeviceDescription[] = L"Hyper-V Virtual Storage Device";
static const WCHAR g_ControlRoot[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\StorVSP\\";

/* What the host is exporting, each needing its own parser. */
typedef enum _SV_BACKEND {
    SvBackendVhdx = 0,              /* a file: header plus block allocation table */
    SvBackendPassthrough,           /* a physical disk: its own partition table */
    SvBackendVirtualFc,             /* an FC LUN: needs a virtual WWN */
    SvBackendIso                    /* an optical image */
} SV_BACKEND;

/* A registered parser: GUID-keyed because third parties supply them. */
typedef struct _SV_PARSER {
    ULONG       ParserId;
    ULONG       GuidData1;          /* abstracted: the GUID that identifies this parser */
    SV_BACKEND  Backend;
    ULONG       Parses;
    BOOLEAN     Registered;
    BOOLEAN     Forced;             /* OverrideParser named it */
} SV_PARSER, *PSV_PARSER;

typedef struct _SV_EXPORT {
    ULONG       ExportId;
    SV_BACKEND  Backend;
    ULONG       ParserId;
    ULONG64     SizeBytes;
    ULONG64     SectorsServed;
    ULONG       Wwn;                /* only meaningful for virtual FC */
    ULONG       ServiceLookups;
    BOOLEAN     Active;
} SV_EXPORT, *PSV_EXPORT;

typedef struct _SV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SV_PARSER       Parsers[SV_MAX_PARSERS];
    ULONG           ParserCount;
    SV_EXPORT       Exports[SV_MAX_BACKENDS];
    ULONG           ExportCount;
    ULONG           ParseFailures;
    ULONG           OverrideUses;
    ULONG           WwnAssignments;
    ULONG           VmbusMessages;
    ULONG           SectorConversions;   /* file bytes turned into blocks */
    EX_RUNDOWN_REF  Rundown;
} SV_STATE, *PSV_STATE;

static SV_STATE g_Sv;

/* ------------------------------------------------------------------ */
/* Parsers                                                           */
/* ------------------------------------------------------------------ */

/*
 * One parser per back-end format, keyed by GUID because they may come from third parties. Without a parser the host has bytes and the guest needs sectors, and nothing bridges
 * the two.
 * GAP: the parser interface and the VHDX format itself.
 */
static NTSTATUS
SvRegisterParser(_Inout_ PSV_STATE State, _In_ SV_BACKEND Backend, _In_ ULONG GuidData1,
                 _Out_ PULONG ParserId)
{
    KIRQL irql;
    PSV_PARSER parser;

    if (Backend > SvBackendIso || GuidData1 == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    /* One parser per back-end kind, unless an override replaces it. */
    for (ULONG i = 0; i < State->ParserCount; i++) {
        if (State->Parsers[i].Backend == Backend && !State->Parsers[i].Forced) {
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_UNSUCCESSFUL;
        }
    }
    if (State->ParserCount >= SV_MAX_PARSERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    parser = &State->Parsers[State->ParserCount++];
    RtlZeroMemory(parser, sizeof(*parser));
    parser->ParserId = State->ParserCount;
    parser->Backend = Backend;
    parser->GuidData1 = GuidData1;
    parser->Registered = TRUE;
    *ParserId = parser->ParserId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ParsersKey;
    (VOID)g_ParsersRoot;
    return STATUS_SUCCESS;
}

/*
 * OverrideParser forces a choice, skipping detection - useful when a file's header is ambiguous or a vendor knows better than the heuristic.
 */
static NTSTATUS
SvOverrideParser(_Inout_ PSV_STATE State, _In_ SV_BACKEND Backend, _In_ ULONG ParserId)
{
    ULONG i;

    for (i = 0; i < State->ParserCount; i++) {
        if (State->Parsers[i].ParserId != ParserId) {
            continue;
        }
        if (State->Parsers[i].Backend != Backend) {
            /* A parser for a different format cannot be forced onto this back end. */
            return STATUS_INVALID_PARAMETER;
        }
        State->Parsers[i].Forced = TRUE;
        State->OverrideUses++;
        (VOID)g_OverrideParser;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Exports                                                           */
/* ------------------------------------------------------------------ */

/*
 * An export is what a guest will see as a disk. The parser turns the backing store into sectors, and that conversion is the whole job: the host has a file or a raw device, the
 * guest has a block device.
 */
static NTSTATUS
SvCreateExport(_Inout_ PSV_STATE State, _In_ SV_BACKEND Backend, _In_ ULONG64 SizeBytes,
               _In_ BOOLEAN VirtualFc, _Out_ PULONG ExportId)
{
    KIRQL irql;
    PSV_EXPORT export;
    ULONG parserId = 0;
    BOOLEAN haveParser = FALSE;

    for (ULONG i = 0; i < State->ParserCount; i++) {
        if (State->Parsers[i].Backend == Backend && State->Parsers[i].Registered) {
            parserId = State->Parsers[i].ParserId;
            haveParser = TRUE;
            break;
        }
    }
    if (!haveParser) {
        /* No parser for this format: the bytes cannot become sectors. */
        State->ParseFailures++;
        return STATUS_NOT_SUPPORTED;
    }
    if (VirtualFc && Backend != SvBackendVirtualFc) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ExportCount >= SV_MAX_BACKENDS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    export = &State->Exports[State->ExportCount++];
    RtlZeroMemory(export, sizeof(*export));
    export->ExportId = State->ExportCount;
    export->Backend = Backend;
    export->ParserId = parserId;
    export->SizeBytes = SizeBytes;
    export->Active = TRUE;
    if (VirtualFc) {
        /* A World Wide Name the storage array must be told to trust, because an external system validates it. */
        export->Wwn = 0x2000000000000001UL + State->ExportCount;
        State->WwnAssignments++;
    }
    *ExportId = export->ExportId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_DeviceDescription;
    (VOID)g_ControlRoot;
    (VOID)g_ValueServiceName;
    (VOID)g_ServiceKey;
    return STATUS_SUCCESS;
}

/*
 * Serving a sector means reading bytes from the backing store and letting the parser interpret them - one conversion per request, which is why the count matters.
 */
static NTSTATUS
SvServeSectors(_Inout_ PSV_STATE State, _In_ ULONG ExportId, _In_ ULONG SectorCount)
{
    ULONG i;

    if (SectorCount == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->ExportCount; i++) {
        PSV_EXPORT export = &State->Exports[i];

        if (export->ExportId != ExportId || !export->Active) {
            continue;
        }
        export->SectorsServed += SectorCount;
        State->SectorConversions++;
        /* One message across VMBus per request. */
        State->VmbusMessages++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * The exported object may be a service's own volume rather than a plain file, which is why its configuration is consulted once at export time.
 */
static NTSTATUS
SvResolveServiceSource(_Inout_ PSV_STATE State, _In_ ULONG ExportId)
{
    ULONG i;

    for (i = 0; i < State->ExportCount; i++) {
        if (State->Exports[i].ExportId != ExportId) {
            continue;
        }
        State->Exports[i].ServiceLookups++;
        (VOID)g_ServiceKey;
        (VOID)g_ValueServiceName;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
SvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG parserA = 0;
    ULONG exportId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sv, sizeof(g_Sv));
    KeInitializeSpinLock(&g_Sv.Lock);
    ExInitializeRundownProtection(&g_Sv.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sv.Self = deviceObject;

    /* A VHDX parser registered, a 64 GB export created through it, sectors served to the guest, and the service source resolved. */
    (VOID)SvRegisterParser(&g_Sv, SvBackendVhdx, 0xA1B2C3D4, &parserA);
    (VOID)SvOverrideParser(&g_Sv, SvBackendVhdx, parserA);   /* forced: skip detection for this back end */
    (VOID)SvCreateExport(&g_Sv, SvBackendVhdx, 64ULL * 1024 * 1024 * 1024, FALSE, &exportId);
    (VOID)SvServeSectors(&g_Sv, exportId, 128);
    (VOID)SvResolveServiceSource(&g_Sv, exportId);
    /* An export with no parser is refused rather than half-created. */
    (VOID)SvCreateExport(&g_Sv, SvBackendIso, 700ULL * 1024 * 1024, FALSE, &exportId);

    /* The parser interface, the VHDX format and the virtual FC WWN plumbing are GAPs: the StorVSP headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SvPassThrough;
    return STATUS_SUCCESS;
}