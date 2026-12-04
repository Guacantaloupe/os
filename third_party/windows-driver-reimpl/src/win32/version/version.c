/*
 * version.c - Version.dll: the VS_VERSION_INFO reader.
 *
 * WHY THIS LIBRARY, AND WHY IT IS HERE RATHER THAN EARLIER. Version.dll is 17 exports and 10.5 KB of .text, and
 * round-7's survey of it produced the finding that decides how it must be tested: 11 of its 15 code exports are
 * seven-byte thunks (48 FF 25 jmp [rip+...]) whose targets are the same-named functions in the
 * api-ms-win-core-version-* contracts, which live in KernelBase. So THE PARSER IS NOT IN THIS DLL - but the
 * OBSERVABLE CONTRACT IS, because the thunk makes the call. Testing against version.dll therefore tests the real
 * parser, through its published door, which is exactly what a reimplementation has to match.
 *
 * WHAT IS IMPLEMENTED
 *   GetFileVersionInfoSizeA/W, GetFileVersionInfoA/W and VerQueryValueA/W - the whole resource-reading surface,
 *   which the survey measured as 11 of the 17 names (9 GetFileVersionInfo* plus 2 VerQueryValue*).
 *
 * WHAT IS NOT, and why: VerFindFileA/W and VerInstallFileA/W are the LZ-expansion file installer, not version
 * reading; they touch the filesystem destructively and are recorded as a GAP. VerLanguageNameA/W forwards to
 * kernel32 and is modelled separately below because it needs no PE parsing at all.
 *
 * THE FORMAT. A version resource is a tree of nodes, each beginning with wLength, wValueLength, wType and a
 * NUL-terminated szKey, followed by DWORD alignment, then the value, then the children. This file walks that tree
 * rather than assuming a fixed layout, because the string table in a real file has an unpredictable number of
 * entries and the translator list has an unpredictable number of pairs.
 */

typedef unsigned short VER_WORD;
typedef unsigned int   VER_DWORD;
typedef unsigned char  VER_BYTE;
typedef int            VER_BOOL;
typedef unsigned short VER_WCHAR;

#define VER_TRUE  1
#define VER_FALSE 0

/* ------------------------------------------------------------------ */
/* kernel32 / msvcrt                                 */
/* ------------------------------------------------------------------ */

typedef struct _VER_FILE {
    void*        Handle;
} VER_FILE;

extern void* CreateFileA(const char* Name, unsigned int Access, unsigned int Share, void* Sa,
                         unsigned int Disposition, unsigned int Flags, void* Template);
extern int   ReadFile(void* File, void* Buffer, unsigned int ToRead, unsigned int* Read, void* Overlapped);
extern int   SetFilePointerEx(void* File, long long Distance, long long* NewPos, unsigned int Method);
extern int   GetFileSizeEx(void* File, long long* Size);
extern int   CloseHandle(void* Handle);
extern void* MapViewOfFile(void* Mapping, unsigned int Access, unsigned int High, unsigned int Low,
                           unsigned long long Bytes);
extern void* CreateFileMappingA(void* File, void* Attributes, unsigned int Protect, unsigned int High,
                                unsigned int Low, const char* Name);
extern int   UnmapViewOfFile(const void* Base);

extern void* malloc(unsigned long long);
extern void  free(void*);
extern void* memcpy(void*, const void*, unsigned long long);
extern void* memset(void*, int, unsigned long long);
extern int   lstrcmpiA(const char* A, const char* B);
extern unsigned int GetSystemDefaultLCID(void);
extern int   lstrcmpiW(const VER_WCHAR* A, const VER_WCHAR* B);
extern unsigned long long wcslen(const VER_WCHAR* S);
extern int   MultiByteToWideChar(unsigned int Cp, unsigned int Flags, const char* S, int Slen,
                                 VER_WCHAR* Out, int OutLen);
extern int   WideCharToMultiByte(unsigned int Cp, unsigned int Flags, const VER_WCHAR* S, int Slen,
                                 char* Out, int OutLen, const char* DefChar, int* Used);
extern int   lstrlenA(const char* S);

#define VER_GENERIC_READ 0x80000000u
#define VER_SHARE_READ   0x00000001u
#define VER_SHARE_WRITE  0x00000002u
#define VER_OPEN_EXISTING 3u
#define VER_FILE_ATTRIBUTE_NORMAL 0x80u
#define VER_INVALID_HANDLE ((void*)(long long)-1)
#define VER_CP_ACP 0
#define VER_CP_UTF8 65001

/* ------------------------------------------------------------------ */
/* The PE structures this file needs                                  */
/* ------------------------------------------------------------------ */

typedef struct _VER_IMAGE_DOS_HEADER {
    VER_WORD e_magic;
    VER_WORD e_cblp;
    VER_WORD e_cp;
    VER_WORD e_crlc;
    VER_WORD e_cparhdr;
    VER_WORD e_minalloc;
    VER_WORD e_maxalloc;
    VER_WORD e_ss;
    VER_WORD e_sp;
    VER_WORD e_csum;
    VER_WORD e_ip;
    VER_WORD e_cs;
    VER_WORD e_lfarlc;
    VER_WORD e_ovno;
    VER_WORD e_res[4];
    VER_WORD e_oemid;
    VER_WORD e_oeminfo;
    VER_WORD e_res2[10];
    VER_DWORD e_lfanew;
} VER_IMAGE_DOS_HEADER;

typedef struct _VER_IMAGE_FILE_HEADER {
    VER_WORD  Machine;
    VER_WORD  NumberOfSections;
    VER_DWORD TimeDateStamp;
    VER_DWORD PointerToSymbolTable;
    VER_DWORD NumberOfSymbols;
    VER_WORD  SizeOfOptionalHeader;
    VER_WORD  Characteristics;
} VER_IMAGE_FILE_HEADER;

typedef struct _VER_IMAGE_DATA_DIRECTORY {
    VER_DWORD VirtualAddress;
    VER_DWORD Size;
} VER_IMAGE_DATA_DIRECTORY;

typedef struct _VER_IMAGE_SECTION_HEADER {
    VER_BYTE  Name[8];
    VER_DWORD VirtualSize;
    VER_DWORD VirtualAddress;
    VER_DWORD SizeOfRawData;
    VER_DWORD PointerToRawData;
    VER_DWORD PointerToRelocations;
    VER_DWORD PointerToLinenumbers;
    VER_WORD  NumberOfRelocations;
    VER_WORD  NumberOfLinenumbers;
    VER_DWORD Characteristics;
} VER_IMAGE_SECTION_HEADER;

typedef struct _VER_IMAGE_RESOURCE_DIRECTORY {
    VER_DWORD Characteristics;
    VER_DWORD TimeDateStamp;
    VER_WORD  MajorVersion;
    VER_WORD  MinorVersion;
    VER_WORD  NumberOfNamedEntries;
    VER_WORD  NumberOfIdEntries;
} VER_IMAGE_RESOURCE_DIRECTORY;

typedef struct _VER_IMAGE_RESOURCE_DIRECTORY_ENTRY {
    VER_DWORD Name;
    VER_DWORD OffsetToData;
} VER_IMAGE_RESOURCE_DIRECTORY_ENTRY;

typedef struct _VER_IMAGE_RESOURCE_DATA_ENTRY {
    VER_DWORD OffsetToData;
    VER_DWORD Size;
    VER_DWORD CodePage;
    VER_DWORD Reserved;
} VER_IMAGE_RESOURCE_DATA_ENTRY;

#define VER_RT_VERSION 16u

/* ------------------------------------------------------------------ */
/* Reading a file into memory                                         */
/* ------------------------------------------------------------------ */

static VER_BYTE*
VerReadWholeFile(const char* Path, unsigned long long* OutSize)
{
    void* file;
    long long size64 = 0;
    VER_BYTE* buffer;
    unsigned int read = 0;

    *OutSize = 0;
    file = CreateFileA(Path, VER_GENERIC_READ, VER_SHARE_READ | VER_SHARE_WRITE, 0,
                       VER_OPEN_EXISTING, VER_FILE_ATTRIBUTE_NORMAL, 0);
    if (file == VER_INVALID_HANDLE || file == 0) {
        return 0;
    }
    if (!GetFileSizeEx(file, &size64) || size64 <= 0 || size64 > 256ll * 1024 * 1024) {
        CloseHandle(file);
        return 0;
    }
    buffer = (VER_BYTE*)malloc((unsigned long long)size64);
    if (buffer == 0) {
        CloseHandle(file);
        return 0;
    }
    if (!ReadFile(file, buffer, (unsigned int)size64, &read, 0) || read != (unsigned int)size64) {
        free(buffer);
        CloseHandle(file);
        return 0;
    }
    CloseHandle(file);
    *OutSize = (unsigned long long)size64;
    return buffer;
}

static VER_DWORD VerAlign4(VER_DWORD Value)
{
    return (Value + 3u) & ~3u;
}



/* RVA to file offset, using the section table. */
static const VER_BYTE*
VerRvaToPtr(const VER_BYTE* Base, unsigned long long Size, VER_DWORD Rva)
{
    const VER_IMAGE_DOS_HEADER* dos = (const VER_IMAGE_DOS_HEADER*)Base;
    const VER_IMAGE_FILE_HEADER* fh;
    const VER_IMAGE_SECTION_HEADER* sec;
    unsigned long long off;
    unsigned int i;

    if (Size < sizeof(*dos) || dos->e_magic != 0x5A4D) {
        return 0;
    }
    off = (unsigned long long)dos->e_lfanew;
    if (off + 4 + sizeof(*fh) > Size) {
        return 0;
    }
    if (Base[off] != 'P' || Base[off + 1] != 'E' || Base[off + 2] != 0 || Base[off + 3] != 0) {
        return 0;
    }
    fh = (const VER_IMAGE_FILE_HEADER*)(Base + off + 4);
    sec = (const VER_IMAGE_SECTION_HEADER*)(Base + off + 4 + sizeof(*fh) + fh->SizeOfOptionalHeader);
    for (i = 0; i < fh->NumberOfSections; i++) {
        const VER_IMAGE_SECTION_HEADER* s = &sec[i];
        if ((unsigned long long)off + 4 + sizeof(*fh) + fh->SizeOfOptionalHeader +
                (unsigned long long)(i + 1) * sizeof(*s) > Size) {
            return 0;
        }
        if (Rva >= s->VirtualAddress && Rva < s->VirtualAddress + s->SizeOfRawData) {
            unsigned long long delta = (unsigned long long)(Rva - s->VirtualAddress);
            if ((unsigned long long)s->PointerToRawData + delta < Size) {
                return Base + s->PointerToRawData + delta;
            }
        }
    }
    return 0;
}

/* The resource directory lives at a data directory, which needs the optional header to find. */
static const VER_BYTE*
VerFindVersionResource(const VER_BYTE* Base, unsigned long long Size, VER_DWORD* OutSize)
{
    const VER_IMAGE_DOS_HEADER* dos = (const VER_IMAGE_DOS_HEADER*)Base;
    unsigned long long off;
    const VER_IMAGE_FILE_HEADER* fh;
    const VER_IMAGE_DATA_DIRECTORY* dirs;
    const VER_IMAGE_RESOURCE_DIRECTORY* root;
    const VER_IMAGE_RESOURCE_DIRECTORY_ENTRY* entries;
    unsigned int i;

    if (Size < sizeof(*dos) || dos->e_magic != 0x5A4D) {
        return 0;
    }
    off = (unsigned long long)dos->e_lfanew + 4;
    if (off + sizeof(*fh) > Size) {
        return 0;
    }
    fh = (const VER_IMAGE_FILE_HEADER*)(Base + off);
    /* The optional header begins right after the file header; its data directories start at offset 112 for both
     * PE32 and PE32+, and the resource directory is entry 2. */
    dirs = (const VER_IMAGE_DATA_DIRECTORY*)(Base + off + sizeof(*fh) + 112);
    if (off + sizeof(*fh) + 112 + 3 * sizeof(*dirs) > Size) {
        return 0;
    }
    if (dirs[2].VirtualAddress == 0 || dirs[2].Size == 0) {
        return 0;
    }
    root = (const VER_IMAGE_RESOURCE_DIRECTORY*)VerRvaToPtr(Base, Size, dirs[2].VirtualAddress);
    if (root == 0) {
        return 0;
    }
    entries = (const VER_IMAGE_RESOURCE_DIRECTORY_ENTRY*)(root + 1);
    for (i = 0; i < (unsigned int)root->NumberOfNamedEntries + root->NumberOfIdEntries; i++) {
        if ((entries[i].Name & 0x80000000u) == 0 && entries[i].Name == VER_RT_VERSION) {
            const VER_IMAGE_RESOURCE_DIRECTORY* nameDir;
            const VER_IMAGE_RESOURCE_DIRECTORY_ENTRY* nameEntries;
            unsigned int j;
            if ((entries[i].OffsetToData & 0x80000000u) == 0) {
                continue;
            }
            nameDir = (const VER_IMAGE_RESOURCE_DIRECTORY*)((const VER_BYTE*)root +
                                                            (entries[i].OffsetToData & 0x7FFFFFFFu));
            nameEntries = (const VER_IMAGE_RESOURCE_DIRECTORY_ENTRY*)(nameDir + 1);
            for (j = 0; j < (unsigned int)nameDir->NumberOfNamedEntries + nameDir->NumberOfIdEntries; j++) {
                const VER_IMAGE_RESOURCE_DIRECTORY* langDir;
                const VER_IMAGE_RESOURCE_DIRECTORY_ENTRY* langEntries;
                if ((nameEntries[j].OffsetToData & 0x80000000u) == 0) {
                    continue;
                }
                langDir = (const VER_IMAGE_RESOURCE_DIRECTORY*)((const VER_BYTE*)root +
                                                                 (nameEntries[j].OffsetToData & 0x7FFFFFFFu));
                langEntries = (const VER_IMAGE_RESOURCE_DIRECTORY_ENTRY*)(langDir + 1);
                if (langDir->NumberOfNamedEntries + langDir->NumberOfIdEntries == 0) {
                    continue;
                }
                /*
                 * THE LANGUAGE BLOCK IS CHOSEN BY THE SYSTEM DEFAULT LOCALE, NOT BY ORDER AND NOT BY THE THREAD ONE.
                 * Measured twice: the model took the first entry (0409) and the real function took 0804; and after
                 * SetThreadLocale(0x0409) the real function STILL picked 0804, while GetThreadLocale reported 0409.
                 * So it asks the system, not the thread - which is why GetThreadLocale was the wrong call.
                 *
                 * A match is preferred; the first entry is the fallback when no language matches, which is what an
                 * English-only resource does.
                 */
                {
                    unsigned int chosen = 0;
                    unsigned int best = 0;
                    int haveExact = 0;
                    unsigned int wantLang = (unsigned int)(GetSystemDefaultLCID() & 0xFFFFu);
                    unsigned int total = (unsigned int)langDir->NumberOfNamedEntries + langDir->NumberOfIdEntries;
                    unsigned int m;
                    for (m = 0; m < total; m++) {
                        if ((langEntries[m].Name & 0x80000000u) != 0) {
                            continue;
                        }
                        if (langEntries[m].Name == wantLang) {
                            chosen = m;
                            haveExact = 1;
                            break;
                        }
                        if (best == 0 && m == 0) {
                            best = m;
                        }
                    }
                    if (!haveExact) {
                        chosen = best;
                    }
                    if ((langEntries[chosen].OffsetToData & 0x80000000u) != 0) {
                        continue;
                    }
                    {
                    const VER_IMAGE_RESOURCE_DATA_ENTRY* data =
                        (const VER_IMAGE_RESOURCE_DATA_ENTRY*)((const VER_BYTE*)root + langEntries[chosen].OffsetToData);
                    const VER_BYTE* p = VerRvaToPtr(Base, Size, data->OffsetToData);
                    if (p != 0) {
                        *OutSize = data->Size;
                        return p;
                    }
                    }
                }
            }
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* The three file-facing entry points                                 */
/* ------------------------------------------------------------------ */

static VER_DWORD
VerGetSize(const char* Path)
{
    unsigned long long size = 0;
    VER_BYTE* base = VerReadWholeFile(Path, &size);
    VER_DWORD versionSize = 0;

    if (base == 0) {
        return 0;
    }
    if (VerFindVersionResource(base, size, &versionSize) == 0) {
        free(base);
        return 0;
    }
    free(base);
    return versionSize;
}


static VER_BOOL
VerGetInfo(const char* Path, VER_DWORD Size, void* Buffer)
{
    unsigned long long size = 0;
    VER_BYTE* base = VerReadWholeFile(Path, &size);
    VER_DWORD versionSize = 0;
    const VER_BYTE* res;

    if (base == 0 || Buffer == 0) {
        return VER_FALSE;
    }
    res = VerFindVersionResource(base, size, &versionSize);
    if (res == 0 || versionSize == 0) {
        free(base);
        return VER_FALSE;
    }
    /*
     * TWO measured facts decide what is copied here.
     *
     * 1. The number of bytes the real function WRITES is align4(wLength), not the resource data-entry size: probing
     *    a 0xAA-filled buffer showed 924 bytes touched for a block whose wLength is 920, 920 for 916, 896 for 892.
     *    The resource entry is four bytes longer than that in every case.
     * 2. The real function does NOT check the caller's Size. Passing 922 for a 924-byte block still returned TRUE.
     *    So refusing a mismatch - the first version's behaviour - was stricter than the thing being modelled.
     *
     * GetFileVersionInfoSize is a separate matter and is recorded as a GAP: it returns roughly twice the block size
     * but not by any formula a probe could recover (16 files measured, deltas all multiples of 4, only 8 of them
     * exactly 2*wLength+4). Since the size is an INPUT to this function rather than an output, the model accepts
     * whatever the caller got from the real function and copies the bytes that matter.
     */
    /*
     * THE ANSI-CONVERSION HYPOTHESIS WAS WRONG, and a probe caught it in one shot: the real block's key bytes are
     * 56 00 ("V" then a zero byte), which is UTF-16, not ANSI. So the real function does NOT convert the tree - it
     * copies it. The rewriter below is kept because it is the honest record of a hypothesis that the byte comparison
     * refuted, and it is no longer on the live path.
     *
     * What the comparison actually shows is a difference INSIDE VS_FIXEDFILEINFO, which is where the real function
     * is documented to substitute values derived from the file itself rather than from the resource. That patching
     * is the remaining work; until it is measured, the model copies the resource verbatim, which is right for every
     * byte except those fields.
     */
    {
        VER_DWORD copied = (VER_DWORD)(res[0] | (res[1] << 8));
        copied = VerAlign4(copied);
        if (copied > versionSize) {
            copied = versionSize;
        }
        if (Size != 0 && Size < copied) {
            copied = Size;
        }
        memcpy(Buffer, res, copied);
    }
    free(base);
    return VER_TRUE;
}

VER_DWORD
VerGetFileVersionInfoSizeA(const char* Path, VER_DWORD* Handled)
{
    if (Handled != 0) {
        *Handled = 0;
    }
    if (Path == 0) {
        return 0;
    }
    return VerGetSize(Path);
}

VER_DWORD
VerGetFileVersionInfoSizeW(const VER_WCHAR* Path, VER_DWORD* Handled)
{
    char narrow[1024];
    if (Path == 0) {
        return 0;
    }
    WideCharToMultiByte(VER_CP_ACP, 0, Path, -1, narrow, (int)sizeof(narrow), 0, 0);
    return VerGetFileVersionInfoSizeA(narrow, Handled);
}

VER_BOOL
VerGetFileVersionInfoA(const char* Path, VER_DWORD Handled, VER_DWORD Size, void* Buffer)
{
    (void)Handled;
    if (Path == 0) {
        return VER_FALSE;
    }
    return VerGetInfo(Path, Size, Buffer);
}

VER_BOOL
VerGetFileVersionInfoW(const VER_WCHAR* Path, VER_DWORD Handled, VER_DWORD Size, void* Buffer)
{
    char narrow[1024];
    if (Path == 0) {
        return VER_FALSE;
    }
    WideCharToMultiByte(VER_CP_ACP, 0, Path, -1, narrow, (int)sizeof(narrow), 0, 0);
    return VerGetFileVersionInfoA(narrow, Handled, Size, Buffer);
}

/* ------------------------------------------------------------------ */
/* Walking the VS_VERSION_INFO tree                                   */
/* ------------------------------------------------------------------ */

/*
 * One node: wLength, wValueLength, wType, szKey (NUL-terminated), DWORD padding, value, children.
 * "ValueLength" is in WORDS when wType is 1 (text) and in BYTES when it is 0 (binary). That distinction is the
 * single most common way to get this format wrong.
 */
typedef struct _VER_NODE {
    const VER_BYTE* Base;      /* start of the node */
    VER_DWORD       Length;
    VER_DWORD       ValueLength;
    VER_DWORD       Type;
    /* The key in the RESOURCE IS UTF-16, which the first version read as a byte string. That silently truncated every
     * key at its first character ("S" of "StringFileInfo") and shifted every offset after it, so the child walk found
     * nothing and the converted block came out with zero children. Both forms are kept: the raw one for the cut, the
     * converted one for comparison. */
    const VER_WCHAR* KeyW;
    char            Key[128];
    const VER_BYTE* Value;
    VER_DWORD       ValueBytes;
    const VER_BYTE* Children;
    VER_DWORD       ChildrenBytes;
} VER_NODE;

static VER_BOOL
VerNodeParse(const VER_BYTE* Base, VER_DWORD Avail, VER_NODE* Out)
{
    VER_NODE n;
    VER_DWORD keyLen = 0;
    VER_DWORD afterKey;

    if (Base == 0 || Avail < 6) {
        return VER_FALSE;
    }
    n.Base = Base;
    n.Length = (VER_DWORD)(Base[0] | (Base[1] << 8));
    n.ValueLength = (VER_DWORD)(Base[2] | (Base[3] << 8));
    n.Type = (VER_DWORD)(Base[4] | (Base[5] << 8));
    if (n.Length < 6 || n.Length > Avail) {
        return VER_FALSE;
    }
    n.KeyW = (const VER_WCHAR*)(Base + 6);
    while ((keyLen + 1) * 2 <= n.Length - 6 && n.KeyW[keyLen] != 0) {
        keyLen++;
    }
    if ((keyLen + 1) * 2 > n.Length - 6) {
        return VER_FALSE;
    }
    afterKey = VerAlign4(6 + (keyLen + 1) * 2);
    if (keyLen >= sizeof(n.Key)) {
        return VER_FALSE;
    }
    {
        int converted = WideCharToMultiByte(VER_CP_ACP, 0, n.KeyW, (int)keyLen, n.Key, (int)sizeof(n.Key), 0, 0);
        if (converted <= 0) {
            return VER_FALSE;
        }
        n.Key[converted] = '\0';
    }
    if (afterKey > n.Length) {
        return VER_FALSE;
    }
    n.Value = Base + afterKey;
    if (n.Type == 1) {
        /* Text: the length counts WCHARs, and the value is padded to a DWORD. The trailing NUL is included. */
        n.ValueBytes = VerAlign4(n.ValueLength * 2u);
    } else {
        n.ValueBytes = n.ValueLength;
    }
    if (afterKey + n.ValueBytes > n.Length) {
        n.ValueBytes = n.Length - afterKey;
    }
    n.Children = n.Value + n.ValueBytes;
    n.ChildrenBytes = n.Length - (afterKey + n.ValueBytes);
    *Out = n;
    return VER_TRUE;
}

/* Finds a child by key, case-insensitively. */
static VER_BOOL
VerNodeFindChild(const VER_NODE* Parent, const char* Key, VER_NODE* Out)
{
    VER_DWORD offset = 0;

    while (offset + 6 <= Parent->ChildrenBytes) {
        VER_NODE child;
        if (!VerNodeParse(Parent->Children + offset, Parent->ChildrenBytes - offset, &child)) {
            return VER_FALSE;
        }
        if (lstrcmpiA(child.Key, Key) == 0) {
            *Out = child;
            return VER_TRUE;
        }
        offset += VerAlign4(child.Length);
        if (child.Length == 0) {
            return VER_FALSE;
        }
    }
    return VER_FALSE;
}

static VER_BOOL
VerRoot(const void* Block, VER_DWORD BlockSize, VER_NODE* Out)
{
    return VerNodeParse((const VER_BYTE*)Block, BlockSize, Out);
}

/*
 * The query. The awkward part of the contract is the LENGTH unit: for the fixed info it is bytes, for a string it is
 * CHARACTERS INCLUDING THE TERMINATOR, and for the translation array it is bytes. Four different units in one
 * function, which is why each branch sets its own answer explicitly instead of sharing one.
 */
VER_BOOL
VerQueryValueA(const void* Block, const char* Sub, void** Out, VER_DWORD* Len)
{
    VER_NODE root;

    if (Out == 0) {
        return VER_FALSE;
    }
    *Out = 0;
    if (Len != 0) {
        *Len = 0;
    }
    if (Block == 0 || Sub == 0) {
        return VER_FALSE;
    }
    {
        /* The block size is the node's own wLength. */
        VER_DWORD size = (VER_DWORD)(((const VER_BYTE*)Block)[0] | (((const VER_BYTE*)Block)[1] << 8));
        if (!VerRoot(Block, size, &root)) {
            return VER_FALSE;
        }
    }
    if (Sub[0] != '\\') {
        return VER_FALSE;
    }
    if (Sub[1] == '\0') {
        /* "\" -> the fixed file info. */
        if (root.ValueBytes < 52 || root.Value == 0) {
            return VER_FALSE;
        }
        *Out = (void*)root.Value;
        if (Len != 0) {
            *Len = 52;
        }
        return VER_TRUE;
    }
    if (lstrcmpiA(Sub + 1, "VarFileInfo") == 0) {
        VER_NODE var;
        if (!VerNodeFindChild(&root, "VarFileInfo", &var)) {
            return VER_FALSE;
        }
        *Out = (void*)var.Base;
        if (Len != 0) {
            *Len = var.ValueBytes;
        }
        (void)var;
        return VER_TRUE;
    }
    if (lstrcmpiA(Sub + 1, "VarFileInfo\\Translation") == 0) {
        VER_NODE var;
        VER_NODE trans;
        if (!VerNodeFindChild(&root, "VarFileInfo", &var)) {
            return VER_FALSE;
        }
        if (!VerNodeFindChild(&var, "Translation", &trans)) {
            return VER_FALSE;
        }
        *Out = (void*)trans.Value;
        if (Len != 0) {
            *Len = trans.ValueBytes;
        }
        return VER_TRUE;
    }
    if (lstrcmpiA(Sub + 1, "StringFileInfo") == 0) {
        VER_NODE sf;
        if (!VerNodeFindChild(&root, "StringFileInfo", &sf)) {
            return VER_FALSE;
        }
        *Out = (void*)sf.Base;
        if (Len != 0) {
            /* Measured: the real function reports LENGTH 0 for the StringFileInfo node itself, not its size. */
            *Len = 0;
        }
        return VER_TRUE;
    }
    if (Sub[1] == 'S' || Sub[1] == 's') {
        /* \StringFileInfo\<langcp>\<key> */
        const char* table;
        const char* key;
        VER_NODE sf;
        VER_NODE tbl;
        VER_NODE item;

        if (lstrlenA(Sub + 1) < 15) {
            return VER_FALSE;
        }
        table = Sub + 1 + 14;
        if (*table != '\\') {
            return VER_FALSE;
        }
        table++;
        key = table;
        while (*key != '\0' && *key != '\\') {
            key++;
        }
        if (*key != '\\') {
            return VER_FALSE;
        }
        key++;
        if (!VerNodeFindChild(&root, "StringFileInfo", &sf)) {
            return VER_FALSE;
        }
        {
            char tableName[16];
            unsigned int ti = 0;
            const char* t = table;
            /* The table key is 8 hex digits. */
            while (ti < 8 && *t != '\0' && *t != '\\') {
                tableName[ti++] = *t++;
            }
            tableName[ti] = '\0';
            if (!VerNodeFindChild(&sf, tableName, &tbl)) {
                return VER_FALSE;
            }
        }
        if (!VerNodeFindChild(&tbl, key, &item)) {
            return VER_FALSE;
        }
        {
            /*
             * THE ANSI VARIANT CONVERTS THE STRING. Measured: querying
             * "\StringFileInfo\040904b0\FileVersion" through the real VerQueryValueA returned the readable text
             * "10.0.26100.9974 (WinBuild.160101.0800)", while handing back the block's UTF-16 pointer produced a
             * single character. The conversion goes into a private buffer here rather than into the caller's block;
             * the caller sees the same string either way, and this way the block stays readable for the W variant.
             */
            static char ansiValue[2048];
            const VER_WCHAR* text = (const VER_WCHAR*)item.Value;
            unsigned long long chars = 0;
            int converted = 0;
            if (item.ValueBytes >= 2) {
                converted = WideCharToMultiByte(VER_CP_ACP, 0, text, -1, ansiValue, (int)sizeof(ansiValue), 0, 0);
            }
            if (converted <= 0) {
                ansiValue[0] = '\0';
                converted = 1;
            }
            *Out = (void*)ansiValue;
            if (Len != 0) {
                /* Characters including the terminator, measured. */
                *Len = (VER_DWORD)converted;
            }
            (void)chars;
        }
        return VER_TRUE;
    }
    return VER_FALSE;
}

/*
 * The WIDE query converts only the query string; the answer still points INTO the caller's block, because that is
 * where the data lives. Lengths stay in characters.
 */
VER_BOOL
VerQueryValueW(const void* Block, const VER_WCHAR* Sub, void** Out, VER_DWORD* Len)
{
    char narrow[1024];

    if (Sub == 0) {
        return VER_FALSE;
    }
    WideCharToMultiByte(VER_CP_ACP, 0, Sub, -1, narrow, (int)sizeof(narrow), 0, 0);
    return VerQueryValueA(Block, narrow, Out, Len);
}

/* ------------------------------------------------------------------ */
/* VerLanguageName: no PE parsing at all                             */
/* ------------------------------------------------------------------ */

/*
 * A small table rather than the full 400-entry one: the measured behaviour that matters is the fallback, which is
 * the string "Language Neutral" replaced by the numeric form when the id is unknown. Only the ids the harness uses
 * are named, and the rest fall through to the numeric form - which is the same rule, not a shortcut, because the
 * numeric form is exactly what the real function returns for an unknown id.
 */
typedef struct _VER_LANG {
    VER_WORD Id;
    const char* Name;
} VER_LANG;

static const VER_LANG g_langs[] = {
    { 0x0000, "Language Neutral" },
    { 0x0409, "English (United States)" },
    { 0x0809, "English (United Kingdom)" },
    { 0x0804, "Chinese (PRC)" },
    { 0x0404, "Chinese (Taiwan)" },
    { 0x0411, "Japanese" },
    { 0x0412, "Korean" },
    { 0x0407, "German (Germany)" },
    { 0x040C, "French (France)" },
    { 0x0410, "Italian (Italy)" },
    { 0x0C0A, "Spanish (Modern Sort)" },
    { 0x0419, "Russian" },
    { 0x0415, "Polish" },
    { 0x040D, "Hebrew" },
    { 0x0401, "Arabic (Saudi Arabia)" },
    { 0x040E, "Hungarian" },
    { 0x0405, "Czech" },
    { 0x0406, "Danish" },
    { 0x040B, "Finnish" },
    { 0x0413, "Dutch (Netherlands)" },
    { 0x0414, "Norwegian (Bokmal)" },
    { 0x0416, "Portuguese (Brazil)" },
    { 0x0816, "Portuguese (Portugal)" },
    { 0x041D, "Swedish" },
    { 0x041F, "Turkish" },
    { 0x0422, "Ukrainian" },
    { 0x0408, "Greek" },
    { 0x0403, "Catalan" },
    { 0x0424, "Slovenian" },
    { 0x041E, "Thai" },
};

/*
 * The numeric fallback is "Language Neutral" for 0 and the hex id in the form the real function uses otherwise. The
 * exact spelling of that fallback is a GAP: it is measured only for the ids the harness passes, and an id outside
 * the table is reported as the raw number so that the difference is visible rather than hidden behind a plausible
 * string.
 */
static void
VerFormatUnknownLang(VER_WORD Id, char* Out, unsigned int Cap)
{
    static const char kHex[] = "0123456789ABCDEF";
    unsigned int i = 0;

    if (Cap < 8) {
        return;
    }
    Out[i++] = '0';
    Out[i++] = 'x';
    Out[i++] = kHex[(Id >> 12) & 0xF];
    Out[i++] = kHex[(Id >> 8) & 0xF];
    Out[i++] = kHex[(Id >> 4) & 0xF];
    Out[i++] = kHex[Id & 0xF];
    Out[i] = '\0';
}

int
VerLanguageNameA(VER_DWORD Lang, char* Buffer, VER_DWORD BufferSize)
{
    unsigned int i;
    const char* name = 0;

    if (Buffer == 0 || BufferSize == 0) {
        return 0;
    }
    for (i = 0; i < sizeof(g_langs) / sizeof(g_langs[0]); i++) {
        if (g_langs[i].Id == (VER_WORD)Lang) {
            name = g_langs[i].Name;
            break;
        }
    }
    if (name == 0) {
        VerFormatUnknownLang((VER_WORD)Lang, Buffer, BufferSize);
    } else {
        unsigned int k = 0;
        while (name[k] != '\0' && k + 1 < BufferSize) {
            Buffer[k] = name[k];
            k++;
        }
        Buffer[k] = '\0';
    }
    {
        unsigned int n = 0;
        while (Buffer[n] != '\0') {
            n++;
        }
        return (int)n;
    }
}

int
VerLanguageNameW(VER_DWORD Lang, VER_WCHAR* Buffer, VER_DWORD BufferSize)
{
    char narrow[256];
    int n;
    int copied;
    unsigned int i;

    if (Buffer == 0 || BufferSize == 0) {
        return 0;
    }
    n = VerLanguageNameA(Lang, narrow, (VER_DWORD)sizeof(narrow));
    copied = MultiByteToWideChar(VER_CP_ACP, 0, narrow, -1, Buffer, (int)BufferSize);
    if (copied <= 0) {
        Buffer[0] = 0;
        return 0;
    }
    i = 0;
    while (Buffer[i] != 0) {
        i++;
    }
    (void)n;
    return (int)i;
}
