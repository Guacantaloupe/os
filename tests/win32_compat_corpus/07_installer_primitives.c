#include "common.h"

static int g_failures = 0;
#define CHECK(c, tag) do { g_failures += check_cond((c), (tag)); } while (0)

static int has_switch(const WCHAR *cmd, const WCHAR *sw) {
    int nl = w_len(sw);
    for (int i = 0; cmd[i]; ++i) {
        int j = 0;
        while (j < nl && cmd[i + j] == sw[j]) ++j;
        if (j == nl && (i == 0 || cmd[i - 1] == L' ' || cmd[i - 1] == L'\t') &&
            (cmd[i + nl] == 0 || cmd[i + nl] == L' ' || cmd[i + nl] == L'\t'))
            return 1;
    }
    return 0;
}

void corpus_entry(void) {
    const WCHAR *live_cmd = GetCommandLineW();
    WCHAR lit[] = L"\"setup.exe\" /S /D=C:\\Foo";
    CHECK(has_switch(lit, L"/S") == 1 && has_switch(lit, L"/D=") == 1, "installer.slash_s_and_d_literal_parse");
    CHECK(live_cmd != NULL && live_cmd[0] != 0, "installer.getcommandlinew_valid");
    print_u32("installer.diag.live_cmdline_has_slash_s", has_switch(live_cmd, L"/S"));

    WCHAR tmp[MAX_PATH], ini[MAX_PATH], a[MAX_PATH], b[MAX_PATH];
    c_zero(tmp, sizeof(tmp));
    GetTempPathW(MAX_PATH, tmp);
    WCHAR pidnum[16];
    u32_dec_w(pidnum, GetCurrentProcessId());
    for (int i = 0; tmp[i]; ++i) ini[i] = tmp[i];
    w_append(ini, L"os_corpus_ini_");
    w_append(ini, pidnum);
    w_append(ini, L".ini");

    CHECK(WritePrivateProfileStringW(L"Setup", L"InstallPath", L"C:\\Test\\Steam", ini) != 0,
          "installer.writeprivateprofilestring_ok");
    WCHAR val[128];
    c_zero(val, sizeof(val));
    DWORD got = GetPrivateProfileStringW(L"Setup", L"InstallPath", L"DEFAULT_OK", val, 128, ini);
    CHECK(got == 13U && w_eq(val, L"C:\\Test\\Steam"), "installer.getprivateprofilestring_roundtrip_13");
    WCHAR defval[64];
    c_zero(defval, sizeof(defval));
    DWORD dgot = GetPrivateProfileStringW(L"Setup", L"MissingKey999", L"DEFAULT_OK", defval, 64, ini);
    CHECK(dgot == 10U && w_eq(defval, L"DEFAULT_OK"), "installer.getprivateprofilestring_default_value");
    CHECK(DeleteFileW(ini) != 0, "installer.ini_cleanup");

    for (int i = 0; tmp[i]; ++i) a[i] = tmp[i];
    w_append(a, L"os_corpus_move_a_");
    w_append(a, pidnum);
    for (int i = 0; tmp[i]; ++i) b[i] = tmp[i];
    w_append(b, L"os_corpus_move_b_");
    w_append(b, pidnum);
    WCHAR dotbin[8] = L".bin";
    w_append(a, dotbin);
    w_append(b, dotbin);

    HANDLE ha = CreateFileW(a, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (ha != INVALID_HANDLE_VALUE) {
        DWORD nw = 0;
        (void)WriteFile(ha, "installer", 9, &nw, NULL);
        (void)CloseHandle(ha);
    }
    CHECK(ha != INVALID_HANDLE_VALUE, "installer.source_temp_file_created");
    CHECK(CopyFileW(a, b, TRUE) != 0, "installer.copyfile_b_new_ok");
    SetLastError(ERROR_SUCCESS);
    BOOL c2 = CopyFileW(a, b, TRUE);
    DWORD cle = GetLastError();
    CHECK(c2 == 0 && (cle == ERROR_FILE_EXISTS || cle == ERROR_ALREADY_EXISTS),
          "installer.copyfile_fail_if_exists_rejected");
    CHECK(MoveFileExW(b, a, MOVEFILE_REPLACE_EXISTING) != 0, "installer.movefileex_replace_existing");
    CHECK(SetFileAttributesW(a, FILE_ATTRIBUTE_READONLY) != 0, "installer.setfileattributes_readonly");
    DWORD ra = GetFileAttributesW(a);
    CHECK(ra != INVALID_FILE_ATTRIBUTES && (ra & FILE_ATTRIBUTE_READONLY) != 0,
          "installer.readonly_attribute_observed");
    CHECK(SetFileAttributesW(a, FILE_ATTRIBUTE_NORMAL) != 0, "installer.setfileattributes_normal_restore");
    CHECK(DeleteFileW(a) != 0, "installer.cleanup_file_a");

    WCHAR sysdir[MAX_PATH], expbuf[MAX_PATH];
    c_zero(sysdir, sizeof(sysdir));
    c_zero(expbuf, sizeof(expbuf));
    DWORD ed = ExpandEnvironmentStringsW(L"%TEMP%", expbuf, MAX_PATH);
    CHECK(ed > 0 && ed < MAX_PATH && expbuf[0] != 0, "installer.expandenvironmentstrings_temp");
    (void)sysdir;

    DWORD sec_per_cl = 0, bytes_per_sec = 0, free_cl = 0, total_cl = 0;
    CHECK(GetDiskFreeSpaceW(tmp, &sec_per_cl, &bytes_per_sec, &free_cl, &total_cl) != 0 &&
          sec_per_cl > 0 && bytes_per_sec > 0 && total_cl > 0 && free_cl <= total_cl,
          "installer.getdiskfreespacew_counts_consistent");

    finish_suite("win32_installer_primitives", g_failures);
}
