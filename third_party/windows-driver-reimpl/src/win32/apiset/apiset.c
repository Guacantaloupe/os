/*
 * apiset.c - the API set schema, recovered from the 111 forwarder stubs in C:\Windows\System32\Downlevel.
 *
 * WHAT WAS MEASURED (round 2 survey, tools/survey_win32.ps1):
 *
 *   - the 98 api-ms-win-*.dll names in the workorder DO NOT EXIST in C:\Windows\System32 (0 files);
 *   - they exist only under System32\Downlevel, 111 files, ~21 KB each;
 *   - those 111 files export 4051 functions and 4051 of them are FORWARDERS: 100.0 percent, zero code exports;
 *   - the forwarders land on 10 host DLLs;
 *   - and NOT ONE of the 4051 forwarders renames the function: the contract name is the host name.
 *
 * That last measurement is what makes this file small. Because forwarding never renames, the mapping
 * (contract, function) -> (host, function) is completely described by (contract) -> (host). So 4051 rows collapse
 * to 116 rows, and 111 contracts collapse to one artifact. Reverse-engineering 98 "libraries" was never the work;
 * recovering one routing table was.
 *
 * Two things this file therefore does NOT do, stated so that nobody mistakes it for more:
 *   - it does not implement any of the 4051 functions. A contract file has no code to reimplement. The behaviour
 *     lives in the hosts, and those are separate workorder entries with real code;
 *   - it does not carry the api-ms-win schema that KernelBase.dll embeds (430 "api-ms-win-" and 935 "ext-ms-win-"
 *     ASCII strings). That table is bigger and is what the loader actually uses on a modern system. What this file
 *     carries is the DOWNLEVEL table: the physical stub files, which is the only part that can be read as a file.
 *
 * A chain worth knowing, visible in the table: api-ms-win-core-com-l1-1-0.dll forwards to ole32, and ole32 itself
 * has 297 forwarders of its own pointing at combase. So one contract lookup can cross two forwarding layers before
 * reaching code.
 *
 * GAP: whether the loader collapses these chains at bind time (so a program that imports from
 *      api-ms-win-core-com-l1-1-0.dll ends up bound directly to combase) is not established here. That is loader
 *      behaviour, not file content.
 * GAP: the reason the Downlevel directory exists at all is inferred, not measured. It is where a program that
 *      imports api-ms-win-*.dll BY FILE NAME can still find a file on a system whose real resolution is schema
 *      based. Not verified.
 * GAP: the 13 contract names visible in Downlevel that are not in the workorder (111 files vs 98 requested) are
 *      extra versioned variants, but which versions pair with which is not established.
 */

typedef unsigned char      APISET_U8;
typedef unsigned int       APISET_ULONG;
typedef int                APISET_STATUS;

#define APISET_OK             0
#define APISET_NOT_FOUND      1
#define APISET_BAD_TABLE      2

/* The totals the survey measured. They are constants here so that a transcription error breaks the build's
 * self-check rather than producing a table that looks plausible. */
#define APISET_EXPECTED_ROUTES     116
#define APISET_EXPECTED_CONTRACTS  111
#define APISET_EXPECTED_HOSTS       10
#define APISET_EXPECTED_FUNCTIONS 4051

int
ApisetStreq(const char* a, const char* b)
{
    if (a == 0 || b == 0) {
        return 0;
    }
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

/* Case-insensitive compare, because the real file names are inconsistent: Downlevel holds both
 * "api-ms-win-core-file-l2-1-0.dll" and "API-MS-Win-core-file-l2-1-0.dll", and a caller cannot be expected to know
 * which spelling it has. */
char
ApisetLower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + 32);
    }
    return c;
}

int
ApisetStrieq(const char* a, const char* b)
{
    if (a == 0 || b == 0) {
        return 0;
    }
    while (*a != '\0' && ApisetLower(*a) == ApisetLower(*b)) {
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}
typedef struct _APISET_ROUTE {
    const char* Contract;
    const char* Host;
    APISET_ULONG Functions;
} APISET_ROUTE;

static const APISET_ROUTE ApisetRoutes[] = {
    { "api-ms-win-base-util-l1-1-0.dll", "advapi32", 1 },
    { "api-ms-win-core-com-l1-1-0.dll", "ole32", 80 },
    { "api-ms-win-core-comm-l1-1-0.dll", "kernel32", 18 },
    { "api-ms-win-core-console-l1-1-0.dll", "kernel32", 14 },
    { "api-ms-win-core-datetime-l1-1-0.dll", "kernel32", 4 },
    { "api-ms-win-core-datetime-l1-1-1.dll", "kernel32", 2 },
    { "api-ms-win-core-debug-l1-1-0.dll", "kernel32", 4 },
    { "api-ms-win-core-debug-l1-1-1.dll", "kernel32", 5 },
    { "api-ms-win-core-delayload-l1-1-0.dll", "kernel32", 1 },
    { "api-ms-win-core-errorhandling-l1-1-0.dll", "kernel32", 7 },
    { "api-ms-win-core-errorhandling-l1-1-1.dll", "kernel32", 5 },
    { "api-ms-win-core-fibers-l1-1-0.dll", "kernel32", 4 },
    { "api-ms-win-core-fibers-l1-1-1.dll", "kernel32", 1 },
    { "api-ms-win-core-file-l1-1-0.dll", "kernel32", 77 },
    { "api-ms-win-core-file-l1-2-0.dll", "kernel32", 4 },
    { "api-ms-win-core-file-l1-2-1.dll", "kernel32", 3 },
    { "API-MS-Win-core-file-l2-1-0.dll", "kernel32", 11 },
    { "API-MS-Win-core-file-l2-1-1.dll", "kernel32", 1 },
    { "api-ms-win-core-handle-l1-1-0.dll", "kernel32", 5 },
    { "api-ms-win-core-heap-l1-1-0.dll", "kernel32", 16 },
    { "API-MS-Win-Core-Heap-Obsolete-L1-1-0.dll", "kernel32", 15 },
    { "api-ms-win-core-interlocked-l1-1-0.dll", "kernel32", 6 },
    { "api-ms-win-core-io-l1-1-0.dll", "kernel32", 7 },
    { "api-ms-win-core-io-l1-1-1.dll", "kernel32", 3 },
    { "api-ms-win-core-kernel32-legacy-l1-1-0.dll", "kernel32", 58 },
    { "api-ms-win-core-kernel32-legacy-l1-1-1.dll", "kernel32", 15 },
    { "API-MS-Win-Core-Kernel32-Private-L1-1-0.dll", "kernel32", 17 },
    { "API-MS-Win-Core-Kernel32-Private-L1-1-1.dll", "kernel32", 1 },
    { "api-ms-win-core-libraryloader-l1-1-0.dll", "kernel32", 21 },
    { "api-ms-win-core-libraryloader-l1-1-0.dll", "user32", 2 },
    { "api-ms-win-core-libraryloader-l1-1-1.dll", "kernel32", 6 },
    { "api-ms-win-core-localization-l1-2-0.dll", "kernel32", 57 },
    { "api-ms-win-core-localization-l1-2-0.dll", "normaliz", 2 },
    { "api-ms-win-core-localization-l1-2-1.dll", "kernel32", 1 },
    { "API-MS-Win-core-localization-obsolete-l1-2-0.dll", "kernel32", 10 },
    { "api-ms-win-core-memory-l1-1-0.dll", "kernel32", 16 },
    { "api-ms-win-core-memory-l1-1-1.dll", "kernel32", 18 },
    { "api-ms-win-core-memory-l1-1-2.dll", "kernel32", 11 },
    { "api-ms-win-core-namedpipe-l1-1-0.dll", "advapi32", 1 },
    { "api-ms-win-core-namedpipe-l1-1-0.dll", "kernel32", 9 },
    { "api-ms-win-core-privateprofile-l1-1-0.dll", "kernel32", 14 },
    { "api-ms-win-core-privateprofile-l1-1-1.dll", "kernel32", 2 },
    { "api-ms-win-core-processenvironment-l1-1-0.dll", "kernel32", 21 },
    { "api-ms-win-core-processenvironment-l1-2-0.dll", "kernel32", 3 },
    { "api-ms-win-core-processthreads-l1-1-0.dll", "advapi32", 4 },
    { "api-ms-win-core-processthreads-l1-1-0.dll", "kernel32", 45 },
    { "api-ms-win-core-processthreads-l1-1-1.dll", "kernel32", 14 },
    { "api-ms-win-core-processthreads-l1-1-2.dll", "kernel32", 9 },
    { "api-ms-win-core-processtopology-obsolete-l1-1-0.dll", "kernel32", 5 },
    { "api-ms-win-core-profile-l1-1-0.dll", "kernel32", 2 },
    { "api-ms-win-core-realtime-l1-1-0.dll", "kernel32", 5 },
    { "api-ms-win-core-registry-l1-1-0.dll", "advapi32", 43 },
    { "api-ms-win-core-registry-l2-1-0.dll", "advapi32", 33 },
    { "api-ms-win-core-rtlsupport-l1-1-0.dll", "ntdll", 14 },
    { "api-ms-win-core-shlwapi-legacy-l1-1-0.dll", "shlwapi", 88 },
    { "api-ms-win-core-shlwapi-obsolete-l1-1-0.dll", "shlwapi", 61 },
    { "api-ms-win-core-shutdown-l1-1-0.dll", "advapi32", 3 },
    { "api-ms-win-core-stringansi-l1-1-0.dll", "user32", 12 },
    { "api-ms-win-core-string-l1-1-0.dll", "kernel32", 8 },
    { "API-MS-Win-core-string-l2-1-0.dll", "user32", 10 },
    { "api-ms-win-core-stringloader-l1-1-1.dll", "user32", 2 },
    { "API-MS-Win-core-string-obsolete-l1-1-0.dll", "kernel32", 10 },
    { "api-ms-win-core-synch-l1-1-0.dll", "kernel32", 41 },
    { "api-ms-win-core-synch-l1-2-0.dll", "kernel32", 17 },
    { "api-ms-win-core-sysinfo-l1-1-0.dll", "kernel32", 22 },
    { "api-ms-win-core-sysinfo-l1-2-0.dll", "kernel32", 9 },
    { "api-ms-win-core-sysinfo-l1-2-1.dll", "kernel32", 5 },
    { "api-ms-win-core-threadpool-l1-2-0.dll", "kernel32", 37 },
    { "api-ms-win-core-threadpool-legacy-l1-1-0.dll", "kernel32", 8 },
    { "api-ms-win-core-threadpool-private-l1-1-0.dll", "kernel32", 1 },
    { "api-ms-win-core-timezone-l1-1-0.dll", "advapi32", 2 },
    { "api-ms-win-core-timezone-l1-1-0.dll", "kernel32", 11 },
    { "api-ms-win-core-url-l1-1-0.dll", "shlwapi", 38 },
    { "api-ms-win-core-util-l1-1-0.dll", "kernel32", 5 },
    { "api-ms-win-core-version-l1-1-0.dll", "version", 4 },
    { "api-ms-win-core-wow64-l1-1-0.dll", "kernel32", 4 },
    { "api-ms-win-core-xstate-l1-1-0.dll", "ntdll", 8 },
    { "API-MS-Win-core-xstate-l2-1-0.dll", "kernel32", 6 },
    { "api-ms-win-crt-conio-l1-1-0.dll", "ucrtbase", 30 },
    { "api-ms-win-crt-convert-l1-1-0.dll", "ucrtbase", 122 },
    { "api-ms-win-crt-environment-l1-1-0.dll", "ucrtbase", 18 },
    { "api-ms-win-crt-filesystem-l1-1-0.dll", "ucrtbase", 65 },
    { "api-ms-win-crt-heap-l1-1-0.dll", "ucrtbase", 27 },
    { "api-ms-win-crt-locale-l1-1-0.dll", "ucrtbase", 20 },
    { "api-ms-win-crt-math-l1-1-0.dll", "ucrtbase", 290 },
    { "api-ms-win-crt-multibyte-l1-1-0.dll", "ucrtbase", 200 },
    { "api-ms-win-crt-private-l1-1-0.dll", "ucrtbase", 1134 },
    { "api-ms-win-crt-process-l1-1-0.dll", "ucrtbase", 36 },
    { "api-ms-win-crt-runtime-l1-1-0.dll", "ucrtbase", 104 },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "ucrtbase", 159 },
    { "api-ms-win-crt-string-l1-1-0.dll", "ucrtbase", 178 },
    { "api-ms-win-crt-time-l1-1-0.dll", "ucrtbase", 72 },
    { "api-ms-win-crt-utility-l1-1-0.dll", "ucrtbase", 30 },
    { "API-MS-Win-devices-config-L1-1-0.dll", "cfgmgr32", 38 },
    { "API-MS-Win-devices-config-L1-1-1.dll", "cfgmgr32", 39 },
    { "API-MS-Win-Eventing-ClassicProvider-L1-1-0.dll", "advapi32", 8 },
    { "api-ms-win-eventing-consumer-l1-1-0.dll", "advapi32", 3 },
    { "API-MS-Win-Eventing-Controller-L1-1-0.dll", "advapi32", 11 },
    { "API-MS-Win-Eventing-Legacy-L1-1-0.dll", "advapi32", 14 },
    { "API-MS-Win-Eventing-Provider-L1-1-0.dll", "advapi32", 10 },
    { "API-MS-Win-EventLog-Legacy-L1-1-0.dll", "advapi32", 6 },
    { "api-ms-win-security-base-l1-1-0.dll", "advapi32", 97 },
    { "api-ms-win-security-cryptoapi-l1-1-0.dll", "advapi32", 39 },
    { "API-MS-Win-Security-Lsalookup-L2-1-0.dll", "advapi32", 6 },
    { "API-MS-Win-Security-Lsalookup-L2-1-1.dll", "advapi32", 1 },
    { "API-MS-Win-security-lsapolicy-l1-1-0.dll", "advapi32", 22 },
    { "API-MS-Win-security-provider-L1-1-0.dll", "advapi32", 6 },
    { "api-ms-win-security-sddl-l1-1-0.dll", "advapi32", 4 },
    { "api-ms-win-service-core-l1-1-0.dll", "advapi32", 3 },
    { "api-ms-win-service-core-l1-1-1.dll", "advapi32", 3 },
    { "api-ms-win-service-management-l1-1-0.dll", "advapi32", 7 },
    { "api-ms-win-service-management-l2-1-0.dll", "advapi32", 8 },
    { "api-ms-win-service-private-l1-1-0.dll", "advapi32", 17 },
    { "api-ms-win-service-private-l1-1-1.dll", "advapi32", 18 },
    { "api-ms-win-service-winsvc-l1-1-0.dll", "advapi32", 26 },
    { "api-ms-win-shcore-stream-l1-1-0.dll", "shlwapi", 15 },
};

#define APISET_ROUTE_COUNT (sizeof(ApisetRoutes) / sizeof(ApisetRoutes[0]))

/*
 * The lookup a caller actually wants: given a contract DLL name, which host DLL implements it. A contract may have
 * more than one host - api-ms-win-core-libraryloader-l1-1-0.dll forwards 21 functions to kernel32 and 2 to user32 -
 * so the answer is the first host in table order and the caller is told how many hosts there are.
 */
APISET_STATUS
ApisetResolveHost(const char* Contract, const char** Host, APISET_ULONG* HostCount,
                  APISET_ULONG* Functions)
{
    const char* first = 0;
    APISET_ULONG hosts = 0;
    APISET_ULONG functions = 0;
    APISET_ULONG i;

    if (Host != 0) { *Host = 0; }
    if (HostCount != 0) { *HostCount = 0; }
    if (Functions != 0) { *Functions = 0; }
    if (Contract == 0) {
        return APISET_NOT_FOUND;
    }

    for (i = 0; i < APISET_ROUTE_COUNT; i++) {
        if (!ApisetStrieq(ApisetRoutes[i].Contract, Contract)) {
            continue;
        }
        if (first == 0) {
            first = ApisetRoutes[i].Host;
        }
        hosts++;
        functions += ApisetRoutes[i].Functions;
    }
    if (first == 0) {
        /* Not in the downlevel table. Either it is a contract whose stub is not installed, or it is one of the
         * schema-only contracts that KernelBase knows and Downlevel does not carry. */
        return APISET_NOT_FOUND;
    }
    if (Host != 0) { *Host = first; }
    if (HostCount != 0) { *HostCount = hosts; }
    if (Functions != 0) { *Functions = functions; }
    return APISET_OK;
}

/*
 * The self-check. Every one of the four totals is compared against the survey, and the per-contract sums are
 * re-added so that a single mistyped count breaks the check rather than quietly changing an answer.
 *
 * The third check is the one that matters most: it re-derives the count of DISTINCT hosts from the table. If the
 * table said 10 hosts but only listed 9, the function count could still add to 4051 and the error would be
 * invisible - which is exactly the class of mistake a self-check exists to catch.
 */
typedef struct _APISET_VERDICT {
    APISET_ULONG Routes;
    APISET_ULONG Contracts;
    APISET_ULONG Hosts;
    APISET_ULONG Functions;
    APISET_ULONG RouteCountMismatch;
    APISET_ULONG FunctionCountMismatch;
    APISET_ULONG HostCountMismatch;
    APISET_ULONG EmptyNames;
    int          Passed;
} APISET_VERDICT;

APISET_STATUS
ApisetVerify(APISET_VERDICT* Verdict)
{
    APISET_ULONG i;
    APISET_ULONG j;
    APISET_ULONG functions = 0;
    APISET_ULONG contracts = 0;
    APISET_ULONG hosts = 0;
    APISET_ULONG empty = 0;

    if (Verdict == 0) {
        return APISET_BAD_TABLE;
    }
    Verdict->Routes = (APISET_ULONG)APISET_ROUTE_COUNT;
    Verdict->RouteCountMismatch = (APISET_ROUTE_COUNT == APISET_EXPECTED_ROUTES) ? 0u : 1u;

    for (i = 0; i < APISET_ROUTE_COUNT; i++) {
        if (ApisetRoutes[i].Contract == 0 || ApisetRoutes[i].Contract[0] == '\0' ||
            ApisetRoutes[i].Host == 0 || ApisetRoutes[i].Host[0] == '\0') {
            empty++;
            continue;
        }
        functions += ApisetRoutes[i].Functions;
        /* First appearance of this contract? */
        for (j = 0; j < i; j++) {
            if (ApisetStrieq(ApisetRoutes[j].Contract, ApisetRoutes[i].Contract)) {
                break;
            }
        }
        if (j == i) {
            contracts++;
        }
        /* First appearance of this host? */
        for (j = 0; j < i; j++) {
            if (ApisetStrieq(ApisetRoutes[j].Host, ApisetRoutes[i].Host)) {
                break;
            }
        }
        if (j == i) {
            hosts++;
        }
    }

    Verdict->Functions = functions;
    Verdict->Contracts = contracts;
    Verdict->Hosts = hosts;
    Verdict->EmptyNames = empty;
    Verdict->FunctionCountMismatch = (functions == APISET_EXPECTED_FUNCTIONS) ? 0u : 1u;
    Verdict->HostCountMismatch = (hosts == APISET_EXPECTED_HOSTS) ? 0u : 1u;

    Verdict->Passed = (Verdict->RouteCountMismatch == 0 && Verdict->FunctionCountMismatch == 0 &&
                       Verdict->HostCountMismatch == 0 && Verdict->EmptyNames == 0 &&
                       contracts == APISET_EXPECTED_CONTRACTS) ? 1 : 0;
    return (Verdict->Passed != 0) ? APISET_OK : APISET_BAD_TABLE;
}

/*
 * The finding the whole file rests on, checkable at run time: forwarding does not rename. Because the survey found
 * zero renamed forwarders, a resolution is (contract, function) -> (host, function), and this function states that
 * by returning the function name UNCHANGED. It exists as a function rather than a comment so that a future
 * re-survey that DOES find renames has one place to change.
 */
const char*
ApisetResolveFunction(const char* Host, const char* ContractFunction)
{
    (void)Host;
    return ContractFunction;
}
/*
 * The self-test. This is the entry point the gate runs: it re-derives all four totals from the table, resolves the
 * contract that crosses two forwarding layers, resolves one that has two hosts, and confirms that a function name
 * survives resolution unchanged.
 *
 * api-ms-win-core-com-l1-1-0.dll is the interesting case because it forwards to ole32 and ole32 forwards onward to
 * combase: one lookup, two layers, and this file can only see the first.
 */
APISET_STATUS
ApisetSelfTest(APISET_VERDICT* Verdict)
{
    const char* host = 0;
    APISET_ULONG hosts = 0;
    APISET_ULONG functions = 0;
    const char* resolved = 0;
    APISET_STATUS status;

    status = ApisetVerify(Verdict);
    if (status != APISET_OK) {
        return status;
    }

    /* One host, 80 functions, first hop of a two-hop chain. */
    if (ApisetResolveHost("api-ms-win-core-com-l1-1-0.dll", &host, &hosts, &functions) != APISET_OK) {
        return APISET_NOT_FOUND;
    }
    if (!ApisetStreq(host, "ole32")) {
        return APISET_BAD_TABLE;
    }
    if (hosts != 1 || functions != 80) {
        return APISET_BAD_TABLE;
    }

    /* Two hosts: 21 functions to kernel32 and 2 to user32, so the answer is the first and the count is 2. */
    if (ApisetResolveHost("api-ms-win-core-libraryloader-l1-1-0.dll", &host, &hosts, &functions) != APISET_OK) {
        return APISET_NOT_FOUND;
    }
    if (hosts != 2) {
        return APISET_BAD_TABLE;
    }
    if (functions != 23) {
        return APISET_BAD_TABLE;
    }

    /* Case insensitive, because Downlevel really does hold both spellings of some names. */
    if (ApisetResolveHost("API-MS-WIN-CORE-COM-L1-1-0.DLL", &host, &hosts, &functions) != APISET_OK) {
        return APISET_NOT_FOUND;
    }

    /* A contract that is not in the downlevel table is reported as absent rather than guessed at. */
    if (ApisetResolveHost("api-ms-win-nothing-at-all-l1-1-0.dll", &host, &hosts, &functions) != APISET_NOT_FOUND) {
        return APISET_BAD_TABLE;
    }
    if (ApisetResolveHost(0, &host, &hosts, &functions) != APISET_NOT_FOUND) {
        return APISET_BAD_TABLE;
    }

    /* Forwarding does not rename. */
    resolved = ApisetResolveFunction("ole32", "CoCreateInstance");
    if (!ApisetStreq(resolved, "CoCreateInstance")) {
        return APISET_BAD_TABLE;
    }

    return APISET_OK;
}