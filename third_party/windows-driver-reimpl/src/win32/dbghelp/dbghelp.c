/*
 * dbghelp.c - Dbghelp, part 1: the Image* PE helpers.
 *
 * WHY THESE FOUR. Dbghelp is a large library whose interesting half needs a symbol store and a debugger. But its
 * Image* family is pure PE arithmetic: given a loaded image, find the NT headers, find a data directory, translate an
 * RVA to a file offset. No state, no symbols, no files - and every answer is a pointer or an offset that the harness
 * can compare against the real function on a real image.
 *
 * THE THREE STRUCTURAL FACTS THE MODEL DEPENDS ON:
 *
 *   ImageNtHeader walks e_lfanew from the DOS header and nothing else; it does not validate the signature.
 *   ImageDirectoryEntryToData uses the OPTIONAL HEADER'S data directory, whose offset depends on the optional
 *   header magic - 0x10B (PE32) puts the directories at optional+96, 0x20B (PE32+) at optional+112. Getting that
 *   wrong silently reads the wrong directory, which is why the model reads the magic instead of assuming 64-bit.
 *   ImageRvaToVa maps an RVA through the section table's VirtualAddress/SizeOfRawData pair, and returns the
 *   SECTION it landed in through the last parameter so a caller can avoid re-walking.
 *
 * WHAT IS NOT MODELLED: everything that needs symbols. That is the bulk of dbghelp and is recorded as a GAP.
 */

typedef unsigned char  DBG_BYTE;
typedef unsigned short DBG_WORD;
typedef unsigned long  DBG_DWORD;
typedef int            DBG_BOOL;

#define DBG_TRUE  1
#define DBG_FALSE 0

typedef struct _DBG_DOS_HEADER {
    DBG_WORD e_magic;
    DBG_WORD e_cblp;
    DBG_WORD e_cp;
    DBG_WORD e_crlc;
    DBG_WORD e_cparhdr;
    DBG_WORD e_minalloc;
    DBG_WORD e_maxalloc;
    DBG_WORD e_ss;
    DBG_WORD e_sp;
    DBG_WORD e_csum;
    DBG_WORD e_ip;
    DBG_WORD e_cs;
    DBG_WORD e_lfarlc;
    DBG_WORD e_ovno;
    DBG_WORD e_res[4];
    DBG_WORD e_oemid;
    DBG_WORD e_oeminfo;
    DBG_WORD e_res2[10];
    DBG_DWORD e_lfanew;
} DBG_DOS_HEADER;

typedef struct _DBG_FILE_HEADER {
    DBG_WORD  Machine;
    DBG_WORD  NumberOfSections;
    DBG_DWORD TimeDateStamp;
    DBG_DWORD PointerToSymbolTable;
    DBG_DWORD NumberOfSymbols;
    DBG_WORD  SizeOfOptionalHeader;
    DBG_WORD  Characteristics;
} DBG_FILE_HEADER;

typedef struct _DBG_DATA_DIRECTORY {
    DBG_DWORD VirtualAddress;
    DBG_DWORD Size;
} DBG_DATA_DIRECTORY;

typedef struct _DBG_OPTIONAL_HEADER32 {
    DBG_WORD  Magic;
    DBG_BYTE  MajorLinkerVersion;
    DBG_BYTE  MinorLinkerVersion;
    DBG_DWORD SizeOfCode;
    DBG_DWORD SizeOfInitializedData;
    DBG_DWORD SizeOfUninitializedData;
    DBG_DWORD AddressOfEntryPoint;
    DBG_DWORD BaseOfCode;
    DBG_DWORD BaseOfData;
    DBG_DWORD ImageBase;
    DBG_DWORD SectionAlignment;
    DBG_DWORD FileAlignment;
    DBG_WORD  MajorOperatingSystemVersion;
    DBG_WORD  MinorOperatingSystemVersion;
    DBG_WORD  MajorImageVersion;
    DBG_WORD  MinorImageVersion;
    DBG_WORD  MajorSubsystemVersion;
    DBG_WORD  MinorSubsystemVersion;
    DBG_DWORD Win32VersionValue;
    DBG_DWORD SizeOfImage;
    DBG_DWORD SizeOfHeaders;
    DBG_DWORD CheckSum;
    DBG_WORD  Subsystem;
    DBG_WORD  DllCharacteristics;
    DBG_DWORD SizeOfStackReserve;
    DBG_DWORD SizeOfStackCommit;
    DBG_DWORD SizeOfHeapReserve;
    DBG_DWORD SizeOfHeapCommit;
    DBG_DWORD LoaderFlags;
    DBG_DWORD NumberOfRvaAndSizes;
    DBG_DATA_DIRECTORY DataDirectory[16];
} DBG_OPTIONAL_HEADER32;

/* PE32+ keeps the same fields up to ImageBase but uses 64-bit values from there, which is why only the MAGIC and the
 * directory offset are read from this structure - the rest is here for documentation. */
typedef struct _DBG_NT_HEADERS32 {
    DBG_DWORD Signature;
    DBG_FILE_HEADER FileHeader;
    DBG_OPTIONAL_HEADER32 OptionalHeader;
} DBG_NT_HEADERS32;

typedef struct _DBG_SECTION_HEADER {
    DBG_BYTE  Name[8];
    DBG_DWORD VirtualSize;
    DBG_DWORD VirtualAddress;
    DBG_DWORD SizeOfRawData;
    DBG_DWORD PointerToRawData;
    DBG_DWORD PointerToRelocations;
    DBG_DWORD PointerToLinenumbers;
    DBG_WORD  NumberOfRelocations;
    DBG_WORD  NumberOfLinenumbers;
    DBG_DWORD Characteristics;
} DBG_SECTION_HEADER;

#define DBG_MAGIC_PE32   0x010B
#define DBG_MAGIC_PE32P  0x020B

/*
 * The optional header's DataDirectory offset, measured rather than assumed: 96 for PE32 and 112 for PE32+. Both are
 * relative to the start of the optional header.
 */
DBG_DWORD
DbgDirectoryOffset(DBG_DWORD Magic)
{
    if (Magic == DBG_MAGIC_PE32) {
        return 96;
    }
    return 112;
}

void*
DbgImageNtHeader(void* Base)
{
    const DBG_DOS_HEADER* dos = (const DBG_DOS_HEADER*)Base;
    if (dos == 0) {
        return 0;
    }
    if (dos->e_magic != 0x5A4D) {
        return 0;
    }
    return (void*)((const DBG_BYTE*)Base + dos->e_lfanew);
}

static const DBG_SECTION_HEADER*
DbgSections(const DBG_BYTE* Nt)
{
    const DBG_FILE_HEADER* fh = (const DBG_FILE_HEADER*)(Nt + 4);
    return (const DBG_SECTION_HEADER*)(Nt + 4 + sizeof(DBG_FILE_HEADER) + fh->SizeOfOptionalHeader);
}

void*
DbgImageDirectoryEntryToData(void* Base, DBG_BOOL Mapped, DBG_WORD Directory, DBG_DWORD* Size)
{
    const DBG_BYTE* nt;
    const DBG_FILE_HEADER* fh;
    const DBG_BYTE* optional;
    DBG_WORD magic;
    const DBG_DATA_DIRECTORY* dirs;
    DBG_DWORD rva;
    const DBG_SECTION_HEADER* sections;
    DBG_WORD i;

    if (Size != 0) {
        *Size = 0;
    }
    nt = (const DBG_BYTE*)DbgImageNtHeader(Base);
    if (nt == 0) {
        return 0;
    }
    fh = (const DBG_FILE_HEADER*)(nt + 4);
    optional = nt + 4 + sizeof(DBG_FILE_HEADER);
    magic = (DBG_WORD)(optional[0] | (optional[1] << 8));
    dirs = (const DBG_DATA_DIRECTORY*)(optional + DbgDirectoryOffset(magic));
    rva = dirs[Directory].VirtualAddress;
    if (Size != 0) {
        *Size = dirs[Directory].Size;
    }
    if (rva == 0) {
        return 0;
    }
    if (!Mapped) {
        /* Unmapped: translate the RVA through the section table first. */
        sections = (const DBG_SECTION_HEADER*)(nt + 4 + sizeof(DBG_FILE_HEADER) + fh->SizeOfOptionalHeader);
        for (i = 0; i < fh->NumberOfSections; i++) {
            if (rva >= sections[i].VirtualAddress &&
                rva < sections[i].VirtualAddress + sections[i].SizeOfRawData) {
                return (void*)((DBG_BYTE*)Base + sections[i].PointerToRawData +
                               (rva - sections[i].VirtualAddress));
            }
        }
        return 0;
    }
    /* Mapped: the image base IS the load address, so the RVA is an offset from Base. */
    return (void*)((DBG_BYTE*)Base + rva);
}

void*
DbgImageRvaToSection(void* NtHeaders, void* Base, DBG_DWORD Rva)
{
    const DBG_BYTE* nt = (const DBG_BYTE*)NtHeaders;
    const DBG_FILE_HEADER* fh;
    const DBG_SECTION_HEADER* sections;
    DBG_WORD i;

    if (nt == 0 || Base == 0) {
        return 0;
    }
    fh = (const DBG_FILE_HEADER*)(nt + 4);
    sections = DbgSections(nt);
    for (i = 0; i < fh->NumberOfSections; i++) {
        if (Rva >= sections[i].VirtualAddress &&
            Rva < sections[i].VirtualAddress + sections[i].SizeOfRawData) {
            return (void*)&sections[i];
        }
    }
    return 0;
}

void*
DbgImageRvaToVa(void* NtHeaders, void* Base, DBG_DWORD Rva, void** LastRvaSection)
{
    const DBG_BYTE* nt = (const DBG_BYTE*)NtHeaders;
    const DBG_FILE_HEADER* fh;
    const DBG_SECTION_HEADER* sections;
    DBG_WORD i;
    const DBG_SECTION_HEADER* section = 0;

    if (nt == 0 || Base == 0) {
        return 0;
    }
    /* If the caller passes a section in, try that one first - that is the whole reason the parameter exists. */
    if (LastRvaSection != 0 && *LastRvaSection != 0) {
        const DBG_SECTION_HEADER* cached = (const DBG_SECTION_HEADER*)*LastRvaSection;
        if (Rva >= cached->VirtualAddress && Rva < cached->VirtualAddress + cached->SizeOfRawData) {
            section = cached;
        }
    }
    if (section == 0) {
        fh = (const DBG_FILE_HEADER*)(nt + 4);
        sections = DbgSections(nt);
        for (i = 0; i < fh->NumberOfSections; i++) {
            if (Rva >= sections[i].VirtualAddress &&
                Rva < sections[i].VirtualAddress + sections[i].SizeOfRawData) {
                section = &sections[i];
                break;
            }
        }
    }
    if (section == 0) {
        return 0;
    }
    if (LastRvaSection != 0) {
        *LastRvaSection = (void*)section;
    }
    return (void*)((DBG_BYTE*)Base + section->PointerToRawData + (Rva - section->VirtualAddress));
}
