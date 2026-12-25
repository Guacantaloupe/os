#include "common.h"
#include <winsvc.h>

static int g_failures = 0;
#define CHECK(c, tag) do { g_failures += check_cond((c), (tag)); } while (0)

void corpus_entry(void) {
    /* Minimal SC_MANAGER_CONNECT access: does not require elevation on Windows. */
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    DWORD open_err = GetLastError();
    print_u32("service.diag.open_scmanager_lasterror", open_err);
    CHECK(scm != NULL, "service.openscmanager_connect_minimal_right");
    if (scm) {
        SC_HANDLE sv = OpenServiceW(scm, L"OS_Corpus_Missing_Service_998877", SERVICE_QUERY_STATUS);
        DWORD se = GetLastError();
        CHECK(sv == NULL && se == ERROR_SERVICE_DOES_NOT_EXIST,
              "service.openservice_missing_error_service_does_not_exist_1060");
        if (sv) CloseServiceHandle(sv);

        DWORD bytes_needed = 0, services_returned = 0, resume = 0;
        SetLastError(ERROR_SUCCESS);
        BOOL er = EnumServicesStatusW(scm, SERVICE_WIN32, SERVICE_STATE_ALL,
                                     NULL, 0, &bytes_needed, &services_returned, &resume);
        DWORD ee = GetLastError();
        print_u32("service.diag.enum_services_zero_buffer_bytes_needed", bytes_needed);
        CHECK(er == 0 && ee == ERROR_MORE_DATA,
              "service.enumservicesstatus_zero_buffer_error_more_data_234");
        CHECK(CloseServiceHandle(scm) != 0, "service.closeservicehandle_success");
    }

    finish_suite("win32_service_scm", g_failures);
}
