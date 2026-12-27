#include "common.h"
#include <winreg.h>

static int g_failures = 0;
#define CHECK(c, tag) do { g_failures += check_cond((c), (tag)); } while (0)

void corpus_entry(void) {
    WCHAR sub[128] = L"Software\\OSWinCorpusTest";
    WCHAR digits[16];
    u32_dec_w(digits, GetCurrentProcessId());
    w_append(sub, digits);

    HKEY hk = NULL;
    DWORD disp = 0;
    LSTATUS rc = RegCreateKeyExW(HKEY_CURRENT_USER, sub, 0, NULL, REG_OPTION_NON_VOLATILE,
                                KEY_READ | KEY_WRITE, NULL, &hk, &disp);
    CHECK(rc == ERROR_SUCCESS && hk != NULL, "registry.createkey_hkcu_success");
    if (hk) {
        DWORD dw_in = 0x11223344UL;
        rc = RegSetValueExW(hk, L"TestDword", 0, REG_DWORD, (const BYTE *)&dw_in, sizeof(dw_in));
        CHECK(rc == ERROR_SUCCESS, "registry.set_dword_success");

        DWORD type = 0, cb = sizeof(DWORD), dw_out = 0;
        rc = RegQueryValueExW(hk, L"TestDword", NULL, &type, (LPBYTE)&dw_out, &cb);
        CHECK(rc == ERROR_SUCCESS && type == REG_DWORD && cb == 4 && dw_out == 0x11223344UL,
              "registry.query_dword_type_size_value_match");

        WCHAR str_in[64] = L"SteamUnicodePathValue";
        rc = RegSetValueExW(hk, L"TestStr", 0, REG_SZ, (const BYTE *)str_in,
                            (DWORD)((w_len(str_in) + 1) * 2));
        WCHAR str_out[64];
        c_zero(str_out, sizeof(str_out));
        type = 0;
        DWORD cbw = sizeof(str_out);
        rc = RegQueryValueExW(hk, L"TestStr", NULL, &type, (LPBYTE)str_out, &cbw);
        CHECK(rc == ERROR_SUCCESS && type == REG_SZ && w_eq(str_in, str_out),
              "registry.query_reg_sz_string_match");

        WCHAR vname[64], vdata[64];
        DWORD vname_len = 64, vdata_len = sizeof(vdata);
        c_zero(vname, sizeof(vname));
        c_zero(vdata, sizeof(vdata));
        LSTATUS erc = RegEnumValueW(hk, 0, vname, &vname_len, NULL, &type, (LPBYTE)vdata, &vdata_len);
        CHECK(erc == ERROR_SUCCESS || erc == ERROR_NO_MORE_ITEMS,
              "registry.enum_value_index0_callable");
        vname_len = 64;
        vdata_len = sizeof(vdata);
        erc = RegEnumValueW(hk, 1000, vname, &vname_len, NULL, &type, (LPBYTE)vdata, &vdata_len);
        CHECK(erc == ERROR_NO_MORE_ITEMS, "registry.enum_value_out_of_range_error_no_more_items_259");

        DWORD missing_type = 0;
        LSTATUS mrc = RegQueryValueExW(hk, L"NoSuchValueExists", NULL, &missing_type, NULL, NULL);
        CHECK(mrc == ERROR_FILE_NOT_FOUND, "registry.missing_value_error_file_not_found_2");
        CHECK(RegCloseKey(hk) == ERROR_SUCCESS, "registry.closekey_success");
    }

    CHECK(RegDeleteKeyW(HKEY_CURRENT_USER, sub) == ERROR_SUCCESS, "registry.deletekey_cleanup_success");

    HKEY hk32 = NULL;
    LSTATUS r32 = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                               0, KEY_QUERY_VALUE | KEY_WOW64_32KEY, &hk32);
    int ver_val_ok = 0;
    if (r32 == ERROR_SUCCESS && hk32) {
        WCHAR cbuf[128];
        c_zero(cbuf, sizeof(cbuf));
        DWORD ctype = 0, ccb = sizeof(cbuf);
        LSTATUS q = RegQueryValueExW(hk32, L"CurrentVersion", NULL, &ctype, (LPBYTE)cbuf, &ccb);
        ver_val_ok = (q == ERROR_SUCCESS && ctype == REG_SZ && cbuf[0] != 0);
        RegCloseKey(hk32);
    }
    CHECK(r32 == ERROR_SUCCESS && ver_val_ok, "registry.wow64_32key_currentversion_readable");
    print_u32("registry.diag.wow64_32_open_rc", (unsigned long)r32);

    finish_suite("win32_registry", g_failures);
}
