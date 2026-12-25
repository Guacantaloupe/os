#include "common.h"

static int g_failures = 0;
#define CHECK(c, tag) do { g_failures += check_cond((c), (tag)); } while (0)

static DWORD g_tls_index = TLS_OUT_OF_INDEXES;

static DWORD WINAPI worker_proc(LPVOID param) {
    (void)param;
    TlsSetValue(g_tls_index, (void *)(ULONG_PTR)0x2222U);
    if (TlsGetValue(g_tls_index) == (void *)(ULONG_PTR)0x2222U)
        return 42U;
    return 7U;
}

void corpus_entry(void) {
    WCHAR mname[64] = L"OSWinCorpusMutex";
    WCHAR digits[16];
    u32_dec_w(digits, GetCurrentProcessId());
    w_append(mname, digits);

    SetLastError(ERROR_SUCCESS);
    HANDLE m1 = CreateMutexW(NULL, TRUE, mname);
    DWORD le1 = GetLastError();
    SetLastError(ERROR_SUCCESS);
    HANDLE m2 = CreateMutexW(NULL, FALSE, mname);
    DWORD le2 = GetLastError();
    CHECK(m1 != NULL && le1 != ERROR_ALREADY_EXISTS, "sync.first_named_mutex_not_already_exists");
    CHECK(m2 != NULL && le2 == ERROR_ALREADY_EXISTS, "sync.second_named_mutex_error_already_exists");
    if (m1) {
        CHECK(ReleaseMutex(m1) != 0, "sync.release_first_mutex_owner");
        CHECK(WaitForSingleObject(m2, 1000) == WAIT_OBJECT_0, "sync.wait_second_mutex_handle_signaled");
        CHECK(ReleaseMutex(m2) != 0, "sync.release_second_mutex_handle");
    }
    if (m1) (void)CloseHandle(m1);
    if (m2) (void)CloseHandle(m2);

    HANDLE ev_manual = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE ev_auto = CreateEventW(NULL, FALSE, TRUE, NULL);
    CHECK(ev_manual != NULL && ev_auto != NULL, "sync.create_manual_and_auto_events");
    if (ev_manual) {
        CHECK(WaitForSingleObject(ev_manual, 0) == WAIT_TIMEOUT, "sync.manual_event_initial_wait_timeout");
        CHECK(SetEvent(ev_manual) != 0 && WaitForSingleObject(ev_manual, 1000) == WAIT_OBJECT_0 &&
              WaitForSingleObject(ev_manual, 0) == WAIT_OBJECT_0, "sync.manual_event_stays_signaled");
        CHECK(ResetEvent(ev_manual) != 0 && WaitForSingleObject(ev_manual, 0) == WAIT_TIMEOUT,
              "sync.manual_event_reset_timeout");
    }
    if (ev_auto) {
        CHECK(WaitForSingleObject(ev_auto, 1000) == WAIT_OBJECT_0, "sync.auto_event_initially_signaled");
        CHECK(WaitForSingleObject(ev_auto, 0) == WAIT_TIMEOUT, "sync.auto_event_consumed_to_unsignaled");
    }
    if (ev_manual) (void)CloseHandle(ev_manual);
    if (ev_auto) (void)CloseHandle(ev_auto);

    g_tls_index = TlsAlloc();
    CHECK(g_tls_index != TLS_OUT_OF_INDEXES, "sync.tlsalloc_index");
    int main_set = (g_tls_index != TLS_OUT_OF_INDEXES &&
                    TlsSetValue(g_tls_index, (void *)(ULONG_PTR)0x1111U) != 0);
    CHECK(main_set, "sync.main_tlssetvalue_1111");
    HANDLE th = CreateThread(NULL, 0, worker_proc, NULL, 0, NULL);
    CHECK(th != NULL, "sync.createthread_worker");
    DWORD exit_code = 0;
    int thread_done = 0;
    if (th) {
        thread_done = (WaitForSingleObject(th, 10000) == WAIT_OBJECT_0);
        int got_code = GetExitCodeThread(th, &exit_code);
        CHECK(thread_done && got_code != 0 && exit_code == 42U, "sync.thread_exit_code_42_and_complete");
        CHECK(TlsGetValue(g_tls_index) == (void *)(ULONG_PTR)0x1111U, "sync.tls_isolated_between_threads");
        (void)CloseHandle(th);
    }
    CHECK(TlsFree(g_tls_index) != 0, "sync.tlsfree_success");

    CRITICAL_SECTION cs;
    InitializeCriticalSection(&cs);
    EnterCriticalSection(&cs);
    int try_ok = TryEnterCriticalSection(&cs) != 0;
    LeaveCriticalSection(&cs);
    LeaveCriticalSection(&cs);
    DeleteCriticalSection(&cs);
    CHECK(try_ok, "sync.critical_section_recursive_tryenter");

    LARGE_INTEGER q1, q2, freq;
    q1.QuadPart = 0;
    q2.QuadPart = 0;
    freq.QuadPart = 0;
    BOOL f_ok = QueryPerformanceFrequency(&freq);
    BOOL c1 = QueryPerformanceCounter(&q1);
    Sleep(20);
    BOOL c2 = QueryPerformanceCounter(&q2);
    CHECK(f_ok != 0 && freq.QuadPart > 0 && c1 != 0 && c2 != 0 && q2.QuadPart >= q1.QuadPart,
          "sync.qpc_frequency_positive_and_monotonic");

    finish_suite("win32_sync_thread_tls", g_failures);
}
