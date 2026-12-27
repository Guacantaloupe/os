/*
 * OS-authored ETW minimal model fixture (NOT a third-party Microsoft driver).
 * Self-contained x64 ABI declarations, compiled with -mno-sse -mno-sse2.
 * Imports exactly EtwRegister, EtwUnregister, EtwWriteTransfer, EtwSetInformation.
 *
 * DriverEntry verifies positive local registration/unregistration and the
 * negative rules (no fake EnableCallback call, no fake event delivery success,
 * no fake EtwSetInformation success, 4-slot limit, invalid handle/pointer
 * statuses). Leaves ONE registration active at return to verify per-generation
 * context cleanup across module unload and restart.
 */

typedef unsigned char UCHAR;
typedef unsigned short USHORT;
typedef unsigned int ULONG;
typedef int NTSTATUS;
typedef unsigned long long U64;
typedef unsigned long long REGHANDLE;
typedef void *HANDLE;

#define ST_SUCCESS 0
#define ST_INVALID_HANDLE ((NTSTATUS)0xC0000008L)
#define ST_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#define ST_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#define ST_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)

typedef struct _DRIVER_OBJECT_HEAD {
    USHORT Type;
    USHORT Size;
    UCHAR pad[0x68U - 4U];
    void (*DriverUnload)(void *DriverObject);
} DRIVER_OBJECT_HEAD;

__declspec(dllimport) NTSTATUS EtwRegister(const UCHAR *ProviderId,
    void *EnableCallback, void *CallbackContext, REGHANDLE *RegHandle);
__declspec(dllimport) NTSTATUS EtwUnregister(REGHANDLE RegHandle);
__declspec(dllimport) NTSTATUS EtwWriteTransfer(REGHANDLE RegHandle,
    const UCHAR *EventDescriptor, const UCHAR *ActivityId,
    const UCHAR *RelatedActivityId, ULONG UserDataCount, void *UserData);
__declspec(dllimport) NTSTATUS EtwSetInformation(REGHANDLE RegHandle,
    ULONG InformationClass, void *EventInformation, ULONG InformationLength);

_Static_assert(sizeof(UCHAR) == 1U, "byte");
_Static_assert(__builtin_offsetof(DRIVER_OBJECT_HEAD, DriverUnload) == 0x68U,
               "DriverUnload offset");

static UCHAR g_guid[16] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
    0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xF0, 0x0F,
};
static UCHAR g_zero_guid[16];
static UCHAR g_desc[16] = {1, 0, 0, 0, 4, 0, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0};
static UCHAR * volatile g_reloc_anchor = g_guid;
static volatile ULONG g_callback_called;

void sample_enable_callback(const UCHAR *SourceId, ULONG ControlCode,
                            UCHAR Level, U64 MatchAnyKeyword,
                            U64 MatchAllKeyword, void *FilterData,
                            void *CallbackContext) {
    (void)SourceId; (void)ControlCode; (void)Level; (void)MatchAnyKeyword;
    (void)MatchAllKeyword; (void)FilterData; (void)CallbackContext;
    g_callback_called = 0xBEEFU;
}

static void reg_unload(void *driver_object) {
    (void)driver_object;
}

#define FAIL(stage) return (NTSTATUS)(0xC0E70000UL | (ULONG)(stage))

NTSTATUS DriverEntry(void *DriverObject, void *RegistryPath) {
    REGHANDLE h1 = 0, h2 = 0, h3 = 0, h4 = 0, htmp = 0;
    UCHAR info_buf[64];
    U64 userdata[2] = {0, 0};
    ULONG i;

    (void)RegistryPath;
    for (i = 0; i < 64U; ++i) info_buf[i] = 0x5AU;
    g_callback_called = 0U;
    if (!g_reloc_anchor || !*g_reloc_anchor) FAIL(255);
    ((DRIVER_OBJECT_HEAD *)DriverObject)->DriverUnload = reg_unload;

    /* 1-3: positive local registration (NULL and non-NULL callback, neither invoked). */
    if (EtwRegister(g_guid, 0, (void *)0x1234ULL, &h1) != ST_SUCCESS || !h1)
        FAIL(1);
    if (EtwRegister(g_guid, (void *)&sample_enable_callback, (void *)0x5678ULL, &h2) != ST_SUCCESS || !h2 || h2 == h1)
        FAIL(2);
    if (g_callback_called != 0U)
        FAIL(3); /* model must not fake callback delivery on registration */

    /* 4: EtwSetInformation classes 0..3 must never fake success. */
    for (i = 0; i < 4U; ++i) {
        if (EtwSetInformation(h1, i, info_buf, 16U) != ST_NOT_SUPPORTED)
            FAIL(4);
    }
    /* 5-7: info class out of range, buffer negatives, unknown handle. */
    if (EtwSetInformation(h1, 4U, info_buf, 16U) != ST_INVALID_PARAMETER)
        FAIL(5);
    if (EtwSetInformation(h1, 2U, 0, 16U) != ST_INVALID_PARAMETER ||
        EtwSetInformation(h1, 2U, info_buf, 0U) != ST_INVALID_PARAMETER ||
        EtwSetInformation(h1, 2U, info_buf, 70000U) != ST_INVALID_PARAMETER)
        FAIL(6);
    if (EtwSetInformation((REGHANDLE)0x9999ULL, 2U, info_buf, 16U) != ST_INVALID_HANDLE)
        FAIL(7);

    /* 8-9: EtwWriteTransfer valid args must never claim event delivery success. */
    if (EtwWriteTransfer(h1, g_desc, 0, 0, 0U, 0) != ST_NOT_SUPPORTED)
        FAIL(8);
    if (EtwWriteTransfer(h1, g_desc, g_guid, 0, 1U, userdata) != ST_NOT_SUPPORTED)
        FAIL(9);

    /* 10-14: EtwWriteTransfer bad handle/descriptor/activity/userdata negatives. */
    if (EtwWriteTransfer((REGHANDLE)0x9999ULL, g_desc, 0, 0, 0U, 0) != ST_INVALID_HANDLE)
        FAIL(10);
    if (EtwWriteTransfer(h1, 0, 0, 0, 0U, 0) != ST_INVALID_PARAMETER)
        FAIL(11);
    if (EtwWriteTransfer(h1, g_desc, (const UCHAR *)0xFFFFFFF0ULL, 0, 0U, 0) != ST_INVALID_PARAMETER)
        FAIL(12);
    if (EtwWriteTransfer(h1, g_desc, 0, 0, 65U, userdata) != ST_INVALID_PARAMETER)
        FAIL(13);
    if (EtwWriteTransfer(h1, g_desc, 0, 0, 1U, 0) != ST_INVALID_PARAMETER)
        FAIL(14);

    /* 15-18: EtwRegister argument negatives leave out handle NULL. */
    htmp = (REGHANDLE)0xFFFFFFFFFFFFFFFFULL;
    if (EtwRegister(0, 0, 0, &htmp) != ST_INVALID_PARAMETER || htmp != 0)
        FAIL(15);
    htmp = (REGHANDLE)0xFFFFFFFFFFFFFFFFULL;
    if (EtwRegister(g_zero_guid, 0, 0, &htmp) != ST_INVALID_PARAMETER || htmp != 0)
        FAIL(16);
    htmp = (REGHANDLE)0xFFFFFFFFFFFFFFFFULL;
    if (EtwRegister(g_guid, (void *)0x100ULL, 0, &htmp) != ST_INVALID_PARAMETER || htmp != 0)
        FAIL(17);
    if (EtwRegister(g_guid, 0, 0, (REGHANDLE *)0) != ST_INVALID_PARAMETER)
        FAIL(18);

    /* 19: 4-slot capacity exhaustion -> 5th open fails with INSUFFICIENT_RESOURCES. */
    if (EtwRegister(g_guid, 0, 0, &h3) != ST_SUCCESS || !h3)
        FAIL(191);
    if (EtwRegister(g_guid, 0, 0, &h4) != ST_SUCCESS || !h4)
        FAIL(192);
    htmp = (REGHANDLE)0xFFFFFFFFFFFFFFFFULL;
    if (EtwRegister(g_guid, 0, 0, &htmp) != ST_INSUFFICIENT_RESOURCES || htmp != 0)
        FAIL(19);

    /* 20-23: EtwUnregister unknown handle, double-unregister, post-unregister write. */
    if (EtwUnregister((REGHANDLE)0x7777ULL) != ST_INVALID_HANDLE)
        FAIL(20);
    if (EtwUnregister(h2) != ST_SUCCESS ||
        EtwUnregister(h2) != ST_INVALID_HANDLE)
        FAIL(21);
    if (EtwWriteTransfer(h2, g_desc, 0, 0, 0U, 0) != ST_INVALID_HANDLE)
        FAIL(22);
    if (EtwUnregister(h1) != ST_SUCCESS ||
        EtwUnregister(h3) != ST_SUCCESS ||
        EtwUnregister(h4) != ST_SUCCESS)
        FAIL(23);

    /* Leave one fresh registration active (slot 0) to verify module_destroy /
     * context clear across generation restart. */
    if (EtwRegister(g_guid, 0, 0, &h1) != ST_SUCCESS || !h1)
        FAIL(24);

    return ST_SUCCESS;
}
