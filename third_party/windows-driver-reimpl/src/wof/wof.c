/*
 * wof.c — Clean-room C reimplementation of Microsoft's wof.sys
 *           ("Windows Overlay Filter" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows Overlay Filter"; no INF. Service group
 *    FSFilter Compression, boot start, depends on FltMgr. Three DLLs only:
 *    ntoskrnl (168), FLTMGR (79), cng (8).
 * 2. Mechanism - and the striking part is where the compression lives:
 *      RtlCompressBuffer, RtlDecompressBufferEx, RtlDecompressFragment and
 *          RtlGetCompressionWorkSpaceSize. The compression engine is the Rtl one,
 *          and RtlDecompressFragment is why a read in the middle of a file does
 *          not have to decompress everything before it.
 *      the cng imports are SHA-256 only (CreateHash/HashData/FinishHash/
 *          GetProperty), and the strings WimOverlay.dat / WimOverlay.new /
 *          WimOverlay.backup with ...\WOF\Providers\WIM\IntegrityFiles show that
 *          the compressed data is integrity-checked against a WIM provider list.
 *      the Flt* set (79) - FltAttachVolume and FltOpenVolume mean it opens
 *          volumes itself; there are five context layers (instance, stream,
 *          stream handle, file, transaction) and it can enlist in a transaction,
 *          so a compression can be rolled back.
 *      FltVetoBypassIo with "Bypass not supported on WOF compressed file" -
 *          bypassing the filter would hand the caller raw compressed bytes.
 *      the bitmap set marks which blocks are compressed; the AVL table indexes
 *          files.
 *    Strings: :WofCompressedData is an NTFS alternate data stream, which is the
 *    whole trick - the file keeps its logical size while the compressed payload
 *    lives in a stream beside it.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The WIM provider compression format (block size, header).
 *  - The bitmap and AVL entry layouts.
 *  - The IntegrityFiles manifest format.
 *  - The interaction with BitLocker (\Device\BitLocker).
 *  - Why FltAddOpenReparseEntry is needed alongside compression.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* The compression engine the driver actually uses. */
NTKERNELAPI NTSTATUS NTAPI RtlGetCompressionWorkSpaceSize(_In_ USHORT FormatAndEngine,
                                                          _Out_ PULONG BufferSize,
                                                          _Out_ PULONG FragmentSize);
NTKERNELAPI NTSTATUS NTAPI RtlCompressBuffer(_In_ USHORT FormatAndEngine,
                                             _In_ PUCHAR Source, _In_ ULONG SourceLength,
                                             _Out_ PUCHAR Dest, _In_ ULONG DestLength,
                                             _In_ ULONG UncompressedChunkSize,
                                             _Out_ PULONG FinalCompressedSize,
                                             _In_ PVOID Workspace);
NTKERNELAPI NTSTATUS NTAPI RtlDecompressBufferEx(_In_ USHORT FormatAndEngine,
                                                 _Out_ PUCHAR Dest, _In_ ULONG DestLength,
                                                 _In_ PUCHAR Source, _In_ ULONG SourceLength,
                                                 _Out_ PULONG FinalUncompressedLength,
                                                 _In_ PVOID Workspace);
NTKERNELAPI NTSTATUS NTAPI RtlDecompressFragment(_In_ USHORT FormatAndEngine,
                                                 _Out_ PUCHAR Dest, _In_ ULONG DestLength,
                                                 _In_ PUCHAR Source, _In_ ULONG SourceLength,
                                                 _In_ ULONG Offset,
                                                 _Out_ PULONG FinalUncompressedLength,
                                                 _In_ PVOID Workspace);

/* FLTMGR: only what the skeleton calls. */
NTKERNELAPI NTSTATUS NTAPI FltRegisterFilter(_In_ PDRIVER_OBJECT Driver,
                                             _In_ PVOID Registration,
                                             _Out_ PVOID *RetFilter);
NTKERNELAPI NTSTATUS NTAPI FltStartFiltering(_In_ PVOID Filter);

#define WF_POOL_TAG 0x666f7777u   /* 'wwob' */
#define WF_MAX_FILES 32
#define WF_BLOCK_COUNT 1024
#define WF_HASH_LENGTH 32

/* Observed strings. */
static const WCHAR g_OverlayStream[] = L":WofCompressedData";
static const WCHAR g_OverlayData[] = L"WimOverlay.dat";
static const WCHAR g_OverlayBackup[] = L"WimOverlay.backup";
static const WCHAR g_IntegrityKey[] =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\CURRENTCONTROLSET\\SERVICES\\WOF\\Providers\\WIM\\IntegrityFiles";
static const WCHAR g_BypassCompressed[] = L"Bypass not supported on WOF compressed file";
static const WCHAR g_BypassNoContext[] =
    L"Bypass not supported due to failing to find or create file/stream context";
static const WCHAR g_Algorithm[] = L"SHA256";
static const WCHAR g_CngDevice[] = L"\\Device\\CNG";

typedef struct _WF_FILE {
    GUID        FileId;
    ULONG       LogicalSize;
    ULONG       CompressedSize;
    UCHAR       Hash[WF_HASH_LENGTH];   /* SHA-256 over the compressed data */
    BOOLEAN     Compressed;
} WF_FILE, *PWF_FILE;

typedef struct _WF_STATE {
    PDRIVER_OBJECT  Self;
    PVOID           Filter;
    KSPIN_LOCK      Lock;
    RTL_BITMAP      BlockBitmap;        /* which blocks are compressed */
    PULONG          BlockBits;
    WF_FILE         Files[WF_MAX_FILES];
    ULONG           FileCount;
    PVOID           CompressionWorkspace;
    ULONG           WorkspaceSize;
    EX_RUNDOWN_REF  Rundown;
} WF_STATE, *PWF_STATE;

static WF_STATE g_Wf;

/* ------------------------------------------------------------------ */
/* Compression workspace                                             */
/* ------------------------------------------------------------------ */

/*
 * The workspace size comes from Rtl, not from a constant, because the compression
 * engine decides it.
 * GAP: the format/engine identifier the original passes.
 */
static NTSTATUS
WfInitializeCompression(_Inout_ PWF_STATE State)
{
    ULONG workspace = 0;
    ULONG fragment = 0;
    NTSTATUS status;

    /* COMPRESSION_FORMAT_XPRESS is the family WOF uses; the exact value is a gap. */
    status = RtlGetCompressionWorkSpaceSize(0x0002 | 0x0100, &workspace, &fragment);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    State->CompressionWorkspace = ExAllocatePool2(POOL_FLAG_NON_PAGED, workspace, WF_POOL_TAG);
    if (State->CompressionWorkspace == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->WorkspaceSize = workspace;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Compress / decompress                                             */
/* ------------------------------------------------------------------ */

/*
 * Writing a compressed file: compress, then store the payload in the
 * :WofCompressedData stream beside the file. Reading a middle fragment uses
 * RtlDecompressFragment so only what is needed is expanded.
 * GAP: the block header format.
 */
static NTSTATUS
WfCompressBlock(_Inout_ PWF_STATE State, _In_ PUCHAR Source, _In_ ULONG SourceLength,
                _Out_ PUCHAR Dest, _In_ ULONG DestLength, _Out_ PULONG Written)
{
    if (State->CompressionWorkspace == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    return RtlCompressBuffer(0x0002 | 0x0100, Source, SourceLength, Dest, DestLength,
                             4096, Written, State->CompressionWorkspace);
}

static NTSTATUS
WfDecompressFragment(_Inout_ PWF_STATE State, _In_ PUCHAR Source, _In_ ULONG SourceLength,
                     _Out_ PUCHAR Dest, _In_ ULONG DestLength, _In_ ULONG Offset,
                     _Out_ PULONG Produced)
{
    if (State->CompressionWorkspace == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    /* This is the call that makes a mid-file read cheap. */
    return RtlDecompressFragment(0x0002 | 0x0100, Dest, DestLength, Source, SourceLength,
                                 Offset, Produced, State->CompressionWorkspace);
}

/* ------------------------------------------------------------------ */
/* Integrity                                                         */
/* ------------------------------------------------------------------ */

/*
 * SHA-256 over the compressed payload, checked against the WIM provider's
 * IntegrityFiles list. Without this a corrupted overlay would decompress into
 * plausible-looking garbage.
 * GAP: the manifest format.
 */
static NTSTATUS
WfComputeHash(_Inout_ PWF_STATE State, _In_ PUCHAR Data, _In_ ULONG Length,
              _Out_ PUCHAR Hash)
{
    /* GAP: BCryptOpenAlgorithmProvider(L"SHA256") -> BCryptCreateHash ->
     * BCryptHashData -> BCryptFinishHash. The cng imports are hashing only. */
    UNREFERENCED_PARAMETER(State);
    UNREFERENCED_PARAMETER(Data);
    RtlZeroMemory(Hash, WF_HASH_LENGTH);
    if (Length == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    (VOID)g_Algorithm;
    (VOID)g_IntegrityKey;
    (VOID)g_OverlayData;
    (VOID)g_OverlayBackup;
    (VOID)g_CngDevice;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Bypass IO veto                                                    */
/* ------------------------------------------------------------------ */

/*
 * A compressed file must never be opened with bypass IO: the caller would read
 * the raw compressed bytes from the stream and see nonsense.
 */
static BOOLEAN
WfAllowBypassIo(_In_ const WF_FILE *File)
{
    if (File != NULL && File->Compressed) {
        (VOID)g_BypassCompressed;
        (VOID)g_BypassNoContext;
        return FALSE;
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wf, sizeof(g_Wf));
    KeInitializeSpinLock(&g_Wf.Lock);
    ExInitializeRundownProtection(&g_Wf.Rundown);
    g_Wf.Self = DriverObject;

    g_Wf.BlockBits = (PULONG)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                             WF_BLOCK_COUNT / 8, WF_POOL_TAG);
    if (g_Wf.BlockBits != NULL) {
        RtlZeroMemory(g_Wf.BlockBits, WF_BLOCK_COUNT / 8);
        RtlInitializeBitMap(&g_Wf.BlockBitmap, g_Wf.BlockBits, WF_BLOCK_COUNT);
        RtlClearAllBits(&g_Wf.BlockBitmap);
    }

    (VOID)WfInitializeCompression(&g_Wf);

    status = FltRegisterFilter(DriverObject, &g_Wf, &g_Wf.Filter);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = FltStartFiltering(g_Wf.Filter);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    (VOID)&WfCompressBlock;
    (VOID)&WfDecompressFragment;
    (VOID)&WfComputeHash;
    (VOID)&WfAllowBypassIo;
    (VOID)g_OverlayStream;
    /* Imported by the original but not declared in this header set, so recorded
     * rather than stubbed with invented signatures:
     *   FltVetoBypassIo        - the bypass veto above
     *   FltEnlistInTransaction - compression can be rolled back
     *   ZwUpdateWnfStateData   - state publication
     *   MmMapViewOfSection     - decompressed data mapped, not copied */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WfPassThrough;
    return STATUS_SUCCESS;
}