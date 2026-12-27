/*
 * OS-authored WDM read-only registry fixture (NOT a third-party Microsoft
 * driver). Self-contained x64 ABI declarations (no MinGW headers, compiled
 * with -mno-sse -mno-sse2 so DBT guest uses general-purpose registers only).
 * Imports exactly ZwOpenKey, ZwQueryValueKey, ZwClose.
 */

typedef unsigned char UCHAR;
typedef unsigned short USHORT;
typedef unsigned int ULONG;
typedef int NTSTATUS;
typedef unsigned long long U64;
typedef void *HANDLE;
typedef unsigned short WCHAR;

#define ST_SUCCESS 0
#define ST_INVALID_PARAMETER ((NTSTATUS)0xC000000DUL)
#define ST_INVALID_HANDLE ((NTSTATUS)0xC0000008UL)
#define ST_ACCESS_DENIED ((NTSTATUS)0xC0000022UL)
#define ST_OBJECT_NAME_INVALID ((NTSTATUS)0xC0000033UL)
#define ST_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034UL)
#define ST_BUFFER_TOO_SMALL ((NTSTATUS)0xC0000023UL)
#define ST_NOT_SUPPORTED ((NTSTATUS)0xC00000BBUL)
#define ST_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AUL)

#define REG_SZ_TYPE 1U
#define REG_DWORD_TYPE 4U
#define REG_QWORD_TYPE 11U
#define KEY_READ_ACCESS 0x00020019U
#define READ_CONTROL_ACCESS 0x00020000U
#define OBJ_CASE_INSENSITIVE_ATTR 0x00000040U

typedef struct _UNICODE_STRING_LOCAL {
    USHORT Length;
    USHORT MaximumLength;
    WCHAR *Buffer;
} UNICODE_STRING_LOCAL;

typedef struct _OBJECT_ATTRIBUTES_LOCAL {
    ULONG Length;
    HANDLE RootDirectory;
    UNICODE_STRING_LOCAL *ObjectName;
    ULONG Attributes;
    void *SecurityDescriptor;
    void *SecurityQualityOfService;
} OBJECT_ATTRIBUTES_LOCAL;

typedef struct _DRIVER_OBJECT_HEAD {
    USHORT Type;
    USHORT Size;
    UCHAR pad[0x68U - 4U];
    void (*DriverUnload)(void *DriverObject);
} DRIVER_OBJECT_HEAD;

_Static_assert(sizeof(UNICODE_STRING_LOCAL) == 16U, "UNICODE_STRING size");
_Static_assert(__builtin_offsetof(UNICODE_STRING_LOCAL, Buffer) == 8U, "US Buffer");
_Static_assert(sizeof(OBJECT_ATTRIBUTES_LOCAL) == 48U, "OA size");
_Static_assert(__builtin_offsetof(OBJECT_ATTRIBUTES_LOCAL, RootDirectory) == 8U, "OA RootDir");
_Static_assert(__builtin_offsetof(OBJECT_ATTRIBUTES_LOCAL, ObjectName) == 16U, "OA Name");
_Static_assert(__builtin_offsetof(OBJECT_ATTRIBUTES_LOCAL, Attributes) == 24U, "OA Attrs");
_Static_assert(__builtin_offsetof(DRIVER_OBJECT_HEAD, DriverUnload) == 0x68U, "DriverUnload offset");

__declspec(dllimport) NTSTATUS ZwOpenKey(HANDLE *KeyHandle,
    ULONG DesiredAccess, const OBJECT_ATTRIBUTES_LOCAL *ObjectAttributes);
__declspec(dllimport) NTSTATUS ZwQueryValueKey(HANDLE KeyHandle,
    const UNICODE_STRING_LOCAL *ValueName, ULONG KeyValueInformationClass,
    void *KeyValueInformation, ULONG Length, ULONG *ResultLength);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);

static WCHAR g_root_path[] = L"\\Registry\\Machine\\Software\\KimiWdmSandbox";
static WCHAR g_root_path_mixed[] = L"\\rEgIsTrY\\mAcHiNe\\sOfTwArE\\kImIwDmSaNdBoX";
static WCHAR g_empty_key_path[] = L"\\Registry\\Machine\\Software\\KimiWdmSandbox\\EmptyKey";
static WCHAR g_missing_key_path[] = L"\\Registry\\Machine\\Software\\MissingKimiKey999";
static WCHAR g_trailing_slash_path[] = L"\\Registry\\Machine\\Software\\";
static WCHAR g_bad_root_path[] = L"\\Hardware\\KimiNoSuch";
static WCHAR g_name_dword[] = L"DwordValue";
static WCHAR g_name_str[] = L"StringValue";
static WCHAR g_name_qword[] = L"QwordValue";
static WCHAR g_name_missing[] = L"NoSuchValue";
static WCHAR g_expected_str[] = L"RegistrySlice";
static WCHAR * volatile g_reloc_anchor = g_root_path;

#define US_BYTES(arr) ((USHORT)(((sizeof(arr) / sizeof(WCHAR)) - 1U) * 2U))

static void make_us(UNICODE_STRING_LOCAL *us, WCHAR *buf, USHORT byte_len) {
    us->Length = byte_len;
    us->MaximumLength = (USHORT)(byte_len + 2U);
    us->Buffer = buf;
}

static void make_oa(OBJECT_ATTRIBUTES_LOCAL *oa, HANDLE root,
                    UNICODE_STRING_LOCAL *name, ULONG attrs) {
    oa->Length = 48U;
    oa->RootDirectory = root;
    oa->ObjectName = name;
    oa->Attributes = attrs;
    oa->SecurityDescriptor = 0;
    oa->SecurityQualityOfService = 0;
}

static USHORT rd16(const UCHAR *p) {
    return (USHORT)((USHORT)p[0] | ((USHORT)p[1] << 8));
}
static ULONG rd32(const UCHAR *p) {
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}
static U64 rd64(const UCHAR *p) {
    return (U64)rd32(p) | ((U64)rd32(p + 4) << 32);
}

static void reg_unload(void *driver_object) {
    (void)driver_object;
}

NTSTATUS DriverEntry(void *DriverObject, void *RegistryPath) {
    OBJECT_ATTRIBUTES_LOCAL oa;
    UNICODE_STRING_LOCAL key_us, val_us;
    HANDLE h = 0, htmp = 0;
    ULONG result_len = 0;
    UCHAR buf[64];
    HANDLE extra[7];
    ULONG i;

    (void)RegistryPath;
    if (!g_reloc_anchor || !*g_reloc_anchor) return (NTSTATUS)0xC0FF00FFUL;
    ((DRIVER_OBJECT_HEAD *)DriverObject)->DriverUnload = reg_unload;

    /* Stage 1: positive open with mixed-case path and OBJ_CASE_INSENSITIVE. */
    make_us(&key_us, g_root_path_mixed,
            (USHORT)(((sizeof(g_root_path_mixed) / sizeof(WCHAR)) - 1U) * 2U));
    make_oa(&oa, 0, &key_us, OBJ_CASE_INSENSITIVE_ATTR);
    if (ZwOpenKey(&h, KEY_READ_ACCESS, &oa) != ST_SUCCESS || !h)
        return (NTSTATUS)0xC0FF0001UL;

    /* Stage 2: DwordValue. */
    make_us(&val_us, g_name_dword, US_BYTES(g_name_dword));
    for (i = 0; i < 64U; ++i) buf[i] = 0xEEU;
    if (ZwQueryValueKey(h, &val_us, 2U, buf, 64U, &result_len) != ST_SUCCESS ||
        result_len != 16U || rd32(buf) != 0U || rd32(buf + 4U) != REG_DWORD_TYPE ||
        rd32(buf + 8U) != 4U || rd32(buf + 12U) != 0x12345678U ||
        buf[16] != 0xEEU || buf[63] != 0xEEU)
        return (NTSTATUS)0xC0FF0002UL;

    /* Stage 3: StringValue. */
    make_us(&val_us, g_name_str, US_BYTES(g_name_str));
    if (ZwQueryValueKey(h, &val_us, 2U, buf, 64U, &result_len) != ST_SUCCESS ||
        result_len != 40U || rd32(buf + 4U) != REG_SZ_TYPE || rd32(buf + 8U) != 28U)
        return (NTSTATUS)0xC0FF0003UL;
    for (i = 0; i < 14U; ++i)
        if (rd16(buf + 12U + i * 2U) != (USHORT)g_expected_str[i])
            return (NTSTATUS)0xC0FF0003UL;

    /* Stage 4: QwordValue. */
    make_us(&val_us, g_name_qword, US_BYTES(g_name_qword));
    if (ZwQueryValueKey(h, &val_us, 2U, buf, 64U, &result_len) != ST_SUCCESS ||
        result_len != 20U || rd32(buf + 4U) != REG_QWORD_TYPE ||
        rd32(buf + 8U) != 8U || rd64(buf + 12U) != 0x1122334455667788ULL)
        return (NTSTATUS)0xC0FF0004UL;

    /* Stage 5: missing value. */
    make_us(&val_us, g_name_missing, US_BYTES(g_name_missing));
    if (ZwQueryValueKey(h, &val_us, 2U, buf, 64U, &result_len) != ST_OBJECT_NAME_NOT_FOUND)
        return (NTSTATUS)0xC0FF0005UL;

    /* Stage 6: small buffer atomic rejection. */
    for (i = 0; i < 64U; ++i) buf[i] = 0x5AU;
    result_len = 0;
    make_us(&val_us, g_name_dword, US_BYTES(g_name_dword));
    if (ZwQueryValueKey(h, &val_us, 2U, buf, 8U, &result_len) != ST_BUFFER_TOO_SMALL ||
        result_len != 16U)
        return (NTSTATUS)0xC0FF0006UL;
    for (i = 0; i < 64U; ++i)
        if (buf[i] != 0x5AU) return (NTSTATUS)0xC0FF0006UL;

    /* Stage 7/8: bad info class, foreign handle query. */
    if (ZwQueryValueKey(h, &val_us, 1U, buf, 64U, &result_len) != ST_INVALID_PARAMETER)
        return (NTSTATUS)0xC0FF0007UL;
    if (ZwQueryValueKey((HANDLE)0x7777ULL, &val_us, 2U, buf, 64U, &result_len) != ST_INVALID_HANDLE)
        return (NTSTATUS)0xC0FF0008UL;

    /* Stage 9: nonexistent key resets out handle to NULL. */
    htmp = (HANDLE)0xDEADBEEFULL;
    make_us(&key_us, g_missing_key_path,
            (USHORT)(((sizeof(g_missing_key_path) / sizeof(WCHAR)) - 1U) * 2U));
    make_oa(&oa, 0, &key_us, OBJ_CASE_INSENSITIVE_ATTR);
    if (ZwOpenKey(&htmp, KEY_READ_ACCESS, &oa) != ST_OBJECT_NAME_NOT_FOUND || htmp != 0)
        return (NTSTATUS)0xC0FF0009UL;

    /* Stage 10/11: trailing slash and bad root prefix. */
    make_us(&key_us, g_trailing_slash_path,
            (USHORT)(((sizeof(g_trailing_slash_path) / sizeof(WCHAR)) - 1U) * 2U));
    make_oa(&oa, 0, &key_us, OBJ_CASE_INSENSITIVE_ATTR);
    if (ZwOpenKey(&htmp, KEY_READ_ACCESS, &oa) != ST_OBJECT_NAME_INVALID)
        return (NTSTATUS)0xC0FF000AUL;
    make_us(&key_us, g_bad_root_path,
            (USHORT)(((sizeof(g_bad_root_path) / sizeof(WCHAR)) - 1U) * 2U));
    make_oa(&oa, 0, &key_us, OBJ_CASE_INSENSITIVE_ATTR);
    if (ZwOpenKey(&htmp, KEY_READ_ACCESS, &oa) != ST_OBJECT_NAME_INVALID)
        return (NTSTATUS)0xC0FF000BUL;

    /* Stage 12: odd Length. */
    make_us(&key_us, g_root_path,
            (USHORT)(((sizeof(g_root_path) / sizeof(WCHAR)) - 1U) * 2U - 1U));
    make_oa(&oa, 0, &key_us, OBJ_CASE_INSENSITIVE_ATTR);
    if (ZwOpenKey(&htmp, KEY_READ_ACCESS, &oa) != ST_INVALID_PARAMETER)
        return (NTSTATUS)0xC0FF000CUL;

    /* Stage 13: DesiredAccess without KEY_QUERY_VALUE. */
    make_us(&key_us, g_root_path,
            (USHORT)(((sizeof(g_root_path) / sizeof(WCHAR)) - 1U) * 2U));
    make_oa(&oa, 0, &key_us, OBJ_CASE_INSENSITIVE_ATTR);
    if (ZwOpenKey(&htmp, READ_CONTROL_ACCESS, &oa) != ST_ACCESS_DENIED)
        return (NTSTATUS)0xC0FF000DUL;

    /* Stage 14/15: RootDirectory foreign handle vs valid key handle. */
    make_oa(&oa, (HANDLE)0x123456ULL, &key_us, OBJ_CASE_INSENSITIVE_ATTR);
    if (ZwOpenKey(&htmp, KEY_READ_ACCESS, &oa) != ST_INVALID_HANDLE)
        return (NTSTATUS)0xC0FF000EUL;
    make_oa(&oa, h, &key_us, OBJ_CASE_INSENSITIVE_ATTR);
    if (ZwOpenKey(&htmp, KEY_READ_ACCESS, &oa) != ST_NOT_SUPPORTED)
        return (NTSTATUS)0xC0FF000FUL;

    /* Stage 16: EmptyKey has no values. */
    make_us(&key_us, g_empty_key_path,
            (USHORT)(((sizeof(g_empty_key_path) / sizeof(WCHAR)) - 1U) * 2U));
    make_oa(&oa, 0, &key_us, 0U);
    if (ZwOpenKey(&htmp, 0x1U, &oa) != ST_SUCCESS || !htmp)
        return (NTSTATUS)0xC0FF0010UL;
    make_us(&val_us, g_name_dword, US_BYTES(g_name_dword));
    if (ZwQueryValueKey(htmp, &val_us, 2U, buf, 64U, &result_len) != ST_OBJECT_NAME_NOT_FOUND ||
        ZwClose(htmp) != ST_SUCCESS)
        return (NTSTATUS)0xC0FF0011UL;

    /* Stage 17: ZwClose on foreign handle. */
    if (ZwClose((HANDLE)0xABCDEFULL) != ST_INVALID_HANDLE)
        return (NTSTATUS)0xC0FF0012UL;

    /* Stage 18..30: 8-handle table full -> 9th open fails. */
    make_us(&key_us, g_root_path,
            (USHORT)(((sizeof(g_root_path) / sizeof(WCHAR)) - 1U) * 2U));
    make_oa(&oa, 0, &key_us, OBJ_CASE_INSENSITIVE_ATTR);
    for (i = 0; i < 7U; ++i) {
        extra[i] = 0;
        if (ZwOpenKey(&extra[i], KEY_READ_ACCESS, &oa) != ST_SUCCESS || !extra[i])
            return (NTSTATUS)(0xC0FF0014UL + i);
    }
    htmp = (HANDLE)0x11111111ULL;
    if (ZwOpenKey(&htmp, KEY_READ_ACCESS, &oa) != ST_INSUFFICIENT_RESOURCES || htmp != 0)
        return (NTSTATUS)0xC0FF001EUL;

    /* Stage 31/32: close and double-close. */
    if (ZwClose(extra[2]) != ST_SUCCESS) return (NTSTATUS)0xC0FF001FUL;
    if (ZwClose(extra[2]) != ST_INVALID_HANDLE) return (NTSTATUS)0xC0FF0020UL;
    for (i = 0; i < 7U; ++i) {
        if (i == 2U) continue;
        if (ZwClose(extra[i]) != ST_SUCCESS) return (NTSTATUS)(0xC0FF0021UL + i);
    }

    /* Stage 40/41: close h then query on closed handle. */
    if (ZwClose(h) != ST_SUCCESS) return (NTSTATUS)0xC0FF0028UL;
    for (i = 0; i < 4U; ++i) {
        if (ZwQueryValueKey(h, &val_us, 2U, buf, 64U, &result_len) != ST_INVALID_HANDLE)
            return (NTSTATUS)0xC0FF0029UL;
    }

    return ST_SUCCESS;
}
