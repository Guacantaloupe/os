#include "common.h"
#include <ole2.h>
#include <shlobj.h>

static int g_failures = 0;
#define CHECK(c, tag) do { g_failures += check_cond((c), (tag)); } while (0)

void corpus_entry(void) {
    PIDLIST_ABSOLUTE pidl = NULL;
    HRESULT hr = SHGetSpecialFolderLocation(NULL, CSIDL_PROGRAM_FILES, &pidl);
    WCHAR folder[MAX_PATH];
    c_zero(folder, sizeof(folder));
    int path_ok = 0;
    if (SUCCEEDED(hr) && pidl) path_ok = (SHGetPathFromIDListW(pidl, folder) != 0 && folder[0] != 0);
    CHECK(SUCCEEDED(hr) && pidl != NULL && path_ok, "shell.shgetspecialfolderlocation_program_files_path");
    if (pidl) CoTaskMemFree(pidl);

    WCHAR tmp[MAX_PATH];
    c_zero(tmp, sizeof(tmp));
    GetTempPathW(MAX_PATH, tmp);
    WCHAR file_path[MAX_PATH];
    c_zero(file_path, sizeof(file_path));
    for (int i = 0; tmp[i]; ++i) file_path[i] = tmp[i];
    w_append(file_path, L"os_corpus_shell_info_");
    WCHAR digits[16];
    u32_dec_w(digits, GetCurrentProcessId());
    w_append(file_path, digits);
    w_append(file_path, L".txt");

    HANDLE hf = CreateFileW(file_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf != INVALID_HANDLE_VALUE) {
        DWORD nw = 0;
        (void)WriteFile(hf, "x", 1, &nw, NULL);
        (void)CloseHandle(hf);
    }
    SHFILEINFOW sfi;
    c_zero(&sfi, sizeof(sfi));
    DWORD_PTR sh = SHGetFileInfoW(file_path, 0, &sfi, sizeof(sfi), SHGFI_DISPLAYNAME);
    CHECK(sh != 0 && sfi.szDisplayName[0] != 0, "shell.shgetfileinfo_existing_displayname");

    WCHAR missing_path[MAX_PATH];
    c_zero(missing_path, sizeof(missing_path));
    for (int i = 0; tmp[i]; ++i) missing_path[i] = tmp[i];
    w_append(missing_path, L"os_corpus_missing_nope_773311.exe");
    SHFILEINFOW sfi_bad;
    c_zero(&sfi_bad, sizeof(sfi_bad));
    DWORD_PTR sh_bad = SHGetFileInfoW(missing_path, FILE_ATTRIBUTE_NORMAL, &sfi_bad,
                                     sizeof(sfi_bad), SHGFI_ATTRIBUTES);
    CHECK(sh_bad == 0, "shell.shgetfileinfo_missing_attributes_false");

    HINSTANCE hs = ShellExecuteW(NULL, L"open", missing_path, NULL, NULL, SW_SHOWNORMAL);
    CHECK((INT_PTR)hs <= 32, "shell.shellexecutew_missing_file_returns_error_le_32");

    if (hf != INVALID_HANDLE_VALUE) CHECK(DeleteFileW(file_path) != 0, "shell.cleanup_temp_file");
    finish_suite("win32_shell", g_failures);
}
