#include "common.h"

static int g_failures = 0;
#define CHECK(c, tag) do { g_failures += check_cond((c), (tag)); } while (0)

void corpus_entry(void) {
    DWORD ver = GetVersion();
    unsigned int maj = (unsigned int)(ver & 0xFFU);
    CHECK(maj == 5U || maj == 6U || maj == 10U, "console.getversion_major_range");

    HMODULE hm = GetModuleHandleW(NULL);
    const WCHAR *cmd = GetCommandLineW();
    CHECK(hm != NULL, "console.getmodulehandle_self");
    CHECK(cmd != NULL && cmd[0] != 0, "console.getcommandlinew_nonempty");

    HANDLE hp = GetProcessHeap();
    CHECK(hp != NULL, "console.getprocessheap");
    unsigned char *hp_mem = (unsigned char *)HeapAlloc(hp, HEAP_ZERO_MEMORY, 256);
    int zero_ok = 1;
    if (hp_mem) {
        for (int i = 0; i < 256; ++i) if (hp_mem[i] != 0) zero_ok = 0;
        (void)HeapFree(hp, 0, hp_mem);
    }
    CHECK(hp_mem != NULL && zero_ok, "console.heapalloc_zero_memory_and_free");

    SYSTEM_INFO si;
    c_zero(&si, sizeof(si));
    GetSystemInfo(&si);
    CHECK(si.dwPageSize == 4096U && si.dwAllocationGranularity >= 4096U,
          "console.systeminfo_page_and_granularity");
    ULONG_PTR gran = (ULONG_PTR)si.dwAllocationGranularity;
    unsigned char *va = (unsigned char *)VirtualAlloc(NULL, 0x10000U,
        MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    int va_aligned = va && (((ULONG_PTR)va % gran) == 0);
    CHECK(va_aligned, "console.virtualalloc_alignment");
    MEMORY_BASIC_INFORMATION mbi;
    c_zero(&mbi, sizeof(mbi));
    int qrc = va ? VirtualQuery(va, &mbi, sizeof(mbi)) : 0;
    CHECK(qrc != 0 && mbi.State == MEM_COMMIT, "console.virtualquery_committed");
    int freed = 0, free_state_ok = 0;
    if (va) {
        freed = VirtualFree(va, 0, MEM_RELEASE);
        MEMORY_BASIC_INFORMATION mbi2;
        c_zero(&mbi2, sizeof(mbi2));
        if (VirtualQuery(va, &mbi2, sizeof(mbi2))) free_state_ok = (mbi2.State == MEM_FREE);
    }
    CHECK(freed != 0 && free_state_ok, "console.virtualfree_release_mem_free");

    WCHAR wbuf[16];
    c_zero(wbuf, sizeof(wbuf));
    int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, "A\xE4\xB8\xAD", -1, wbuf, 16);
    CHECK(wn == 3 && wbuf[0] == L'A' && wbuf[1] == (WCHAR)0x4E2D && wbuf[2] == 0,
          "console.utf8_to_wide_valid");
    char back[16];
    c_zero(back, sizeof(back));
    int bn = WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, back, 16, NULL, NULL);
    CHECK(bn == 4 && back[0] == 'A' && (unsigned char)back[1] == 0xE4U, "console.wide_to_utf8_roundtrip");
    const char bad_utf8[2] = {(char)0xFF, 0};
    WCHAR wbad[8];
    int bad_n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bad_utf8, -1, wbad, 8);
    CHECK(bad_n == 0, "console.utf8_invalid_mb_err_invalid_chars_rejected");

    WCHAR tmp[MAX_PATH], path[MAX_PATH], dir[MAX_PATH];
    c_zero(tmp, sizeof(tmp));
    c_zero(path, sizeof(path));
    c_zero(dir, sizeof(dir));
    DWORD tl = GetTempPathW(MAX_PATH, tmp);
    CHECK(tl > 0 && tl < MAX_PATH && tmp[tl - 1] == L'\\', "file.gettemppath_trailing_backslash");

    WCHAR suffix1[64] = L"os_corpus_file_test_";
    WCHAR num[16];
    u32_dec_w(num, GetCurrentProcessId());
    w_append(suffix1, num);
    w_append(suffix1, L".bin");
    WCHAR path_copy[MAX_PATH];
    c_zero(path_copy, sizeof(path_copy));
    for (int i = 0; tmp[i]; ++i) path_copy[i] = tmp[i];
    w_append(path_copy, suffix1);

    for (int i = 0; tmp[i]; ++i) dir[i] = tmp[i];
    WCHAR dsuffix[64] = L"os_corpus_dir_";
    u32_dec_w(num, GetCurrentProcessId());
    w_append(dsuffix, num);
    w_append(dir, dsuffix);

    HANDLE hf = CreateFileW(path_copy, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(hf != INVALID_HANDLE_VALUE, "file.create_new_file_handle");
    unsigned char wdata[32], rdata[32];
    for (int i = 0; i < 32; ++i) wdata[i] = (unsigned char)(0x20 + i);
    c_zero(rdata, sizeof(rdata));
    DWORD nw = 0, nr = 0;
    if (hf != INVALID_HANDLE_VALUE) {
        CHECK(WriteFile(hf, wdata, 32, &nw, NULL) != 0 && nw == 32, "file.write_full_32_bytes");
        LARGE_INTEGER sz;
        sz.QuadPart = 0;
        CHECK(GetFileSizeEx(hf, &sz) != 0 && sz.QuadPart == 32, "file.getfilesizeex_32");
        LARGE_INTEGER zero_off;
        zero_off.QuadPart = 0;
        CHECK(SetFilePointerEx(hf, zero_off, NULL, FILE_BEGIN) != 0, "file.setfilepointerex_begin");
        CHECK(ReadFile(hf, rdata, 32, &nr, NULL) != 0 && nr == 32, "file.read_32_bytes");
        int same = 1;
        for (int i = 0; i < 32; ++i) if (rdata[i] != wdata[i]) same = 0;
        CHECK(same, "file.read_matches_write_payload");
        CHECK(FlushFileBuffers(hf) != 0, "file.flushfilebuffers");
        CHECK(CloseHandle(hf) != 0, "file.close_handle");
        CHECK(DeleteFileW(path_copy) != 0, "file.delete_file");

        SetLastError(ERROR_SUCCESS);
        HANDLE hmissing = CreateFileW(path_copy, GENERIC_READ, 0, NULL,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD le = GetLastError();
        CHECK(hmissing == INVALID_HANDLE_VALUE && le == ERROR_FILE_NOT_FOUND,
              "file.missing_open_error_file_not_found_2");
    } else {
        for (int k = 0; k < 8; ++k) g_failures += check_cond(0, "file.dependent_skipped_open_failed");
    }

    CHECK(CreateDirectoryW(dir, NULL) != 0, "file.createdirectory");
    DWORD attr = GetFileAttributesW(dir);
    CHECK(attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0,
          "file.getfileattributes_directory_flag");
    CHECK(RemoveDirectoryW(dir) != 0, "file.removedirectory");
    SetLastError(ERROR_SUCCESS);
    DWORD attr_gone = GetFileAttributesW(dir);
    DWORD le2 = GetLastError();
    CHECK(attr_gone == INVALID_FILE_ATTRIBUTES && (le2 == ERROR_FILE_NOT_FOUND || le2 == ERROR_PATH_NOT_FOUND),
          "file.removed_dir_attributes_invalid");

    (void)path;
    finish_suite("win32_console_file", g_failures);
}
