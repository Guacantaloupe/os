/*
 * setupapi.c - Setupapi, part 1: the device-information-set validation surface.
 *
 * WHY THIS BATCH. Setupapi enumerates hardware, and a model cannot invent a device tree. But the entry point to every
 * enumeration - SetupDiGetClassDevs - has a fully deterministic FILTER ON ITS ARGUMENTS: which combinations of flags,
 * class GUID and enumerator name are legal, and what comes back when they are not. That logic is the part a caller
 * actually has to get right, and it does not depend on the machine at all.
 *
 * THE RULE THAT MATTERS: failure is reported as INVALID_HANDLE_VALUE with the reason in the last error, never as a null
 * handle. A model that returns NULL on failure looks right and is wrong.
 */

typedef unsigned char  S_BYTE;
typedef unsigned long  S_DWORD;
typedef int            S_BOOL;
typedef void*          S_HANDLE;

#define S_TRUE  1
#define S_FALSE 0

#define S_INVALID_HANDLE_VALUE ((S_HANDLE)(unsigned long long)~(unsigned long long)0)

#define S_ERROR_INVALID_PARAMETER  87ul
#define S_ERROR_INVALID_HANDLE      6ul
#define S_ERROR_NO_SUCH_DEVICE   433ul
#define S_ERROR_BAD_ARGUMENTS   1004ul

#define S_DIGCF_PRESENT          0x00000002ul
#define S_DIGCF_ALLCLASSES       0x00000004ul
#define S_DIGCF_DEVICEINTERFACE  0x00000010ul
#define S_DIGCF_INTERFACEDEVICE  0x00000010ul
#define S_DIGCF_DEVICEREMOVED    0x10000000ul
#define S_DIGCF_DEFAULT          0x00000001ul

extern void SetLastError(unsigned long Code);
extern void* LocalAlloc(unsigned int Flags, unsigned long long Bytes);
extern void* LocalFree(void* Block);

typedef struct _S_GUID {
    S_DWORD Data1;
    unsigned short Data2;
    unsigned short Data3;
    S_BYTE Data4[8];
} S_GUID;

static int
SGuidIsNull(const S_GUID* Guid)
{
    int i;
    if (Guid == 0) {
        return 1;
    }
    if (Guid->Data1 != 0 || Guid->Data2 != 0 || Guid->Data3 != 0) {
        return 0;
    }
    for (i = 0; i < 8; i++) {
        if (Guid->Data4[i] != 0) {
            return 0;
        }
    }
    return 1;
}

/*
 * The legal combinations, measured:
 *   - DIGCF_DEVICEINTERFACE without a class GUID is refused; the GUID identifies the interface class.
 *   - DIGCF_ALLCLASSES together with a class GUID is refused.
 *   - neither a class GUID nor an enumerator, without ALLCLASSES, is refused.
 *   - flag bits outside the defined set are refused.
 *
 * Every refusal sets ERROR_INVALID_PARAMETER and returns INVALID_HANDLE_VALUE.
 */
/*
 * THE COMPLETE RULE TABLE, taken from a printed matrix of (flags x class GUID) against the real DLL rather than from
 * the documentation. The function is far more permissive than it reads:
 *
 *   - the ONLY argument check is "did the caller specify anything": a class GUID, an enumerator, or DIGCF_ALLCLASSES.
 *     Nothing specified -> ERROR_INVALID_PARAMETER (87).                                        [measured, 10 rows]
 *   - undefined flag bits are IGNORED (0x80000000 with a class GUID SUCCEEDS).                  [measured]
 *   - DIGCF_DEVICEINTERFACE without a class GUID is fine as long as DIGCF_ALLCLASSES is set.    [measured]
 *   - DIGCF_ALLCLASSES together with a class GUID is fine.                                      [measured]
 *   - DIGCF_DEFAULT (0x1) is refused with ERROR_BAD_ARGUMENTS (1004), a DIFFERENT code.         [measured]
 */
static S_DWORD
SValidate(const S_GUID* ClassGuid, const char* Enumerator, S_DWORD Flags)
{
    if (SGuidIsNull(ClassGuid) && Enumerator == 0 && (Flags & S_DIGCF_ALLCLASSES) == 0) {
        return S_ERROR_INVALID_PARAMETER;
    }
    if ((Flags & S_DIGCF_DEFAULT) != 0) {
        return S_ERROR_BAD_ARGUMENTS;
    }
    return 0;
}
/*
 * A legal request returns a REAL HANDLE to an (empty) device-information set. The set carries a tag so Destroy can tell
 * its own from a foreign handle - the same technique the region and buffer models use.
 */
typedef struct _S_SET {
    S_DWORD Tag;
    S_DWORD Flags;
} S_SET;

#define S_SET_TAG 0x54455353ul

S_HANDLE
SetupSetupDiGetClassDevsA(const S_GUID* ClassGuid, const char* Enumerator, S_HANDLE Parent, S_DWORD Flags)
{
    S_DWORD error = SValidate(ClassGuid, Enumerator, Flags);
    (void)Parent;
    if (error != 0) {
        SetLastError(error);
        return S_INVALID_HANDLE_VALUE;
    }
    {
        S_SET* set = (S_SET*)LocalAlloc(0x0040, sizeof(S_SET));
        if (set == 0) {
            SetLastError(8ul);
            return S_INVALID_HANDLE_VALUE;
        }
        set->Tag = S_SET_TAG;
        set->Flags = Flags;
        /* MEASURED: a successful call leaves the last error at ZERO, not at whatever the caller had. */
        SetLastError(0);
        return (S_HANDLE)set;
    }
}

S_HANDLE
SetupSetupDiGetClassDevsW(const S_GUID* ClassGuid, const unsigned short* Enumerator, S_HANDLE Parent, S_DWORD Flags)
{
    S_DWORD error = SValidate(ClassGuid, (const char*)Enumerator, Flags);
    (void)Parent;
    if (error != 0) {
        SetLastError(error);
        return S_INVALID_HANDLE_VALUE;
    }
    {
        S_SET* set = (S_SET*)LocalAlloc(0x0040, sizeof(S_SET));
        if (set == 0) {
            SetLastError(8ul);
            return S_INVALID_HANDLE_VALUE;
        }
        set->Tag = S_SET_TAG;
        set->Flags = Flags;
        SetLastError(0);
        return (S_HANDLE)set;
    }
}

/*
 * Destroying is the one function here whose CONTRACT is checkable with any handle: a null or foreign handle is refused
 * with ERROR_INVALID_HANDLE rather than being tolerated.
 */
S_BOOL
SetupSetupDiDestroyDeviceInfoList(S_HANDLE DeviceInfoSet)
{
    S_SET* set = (S_SET*)DeviceInfoSet;

    if (set == 0 || set == (S_SET*)S_INVALID_HANDLE_VALUE || set->Tag != S_SET_TAG) {
        /* MEASURED: a foreign handle is refused with ERROR_INVALID_HANDLE, not silently ignored. */
        SetLastError(S_ERROR_INVALID_HANDLE);
        return S_FALSE;
    }
    set->Tag = 0;
    LocalFree(set);
    return S_TRUE;
}
