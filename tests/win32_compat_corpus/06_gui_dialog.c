#include "common.h"

static int g_failures = 0;
static int g_lparam_ok = 0;
static int g_item_found = 0;
static int g_text_initial_ok = 0;
static int g_text_update_ok = 0;

#define CHECK(c, tag) do { g_failures += check_cond((c), (tag)); } while (0)

#define ID_DIALOG_MAIN 101
#define ID_BODY_STATIC 1001

static INT_PTR CALLBACK dlg_proc(HWND hDlg, UINT msg, WPARAM wp, LPARAM lp) {
    (void)wp;
    if (msg == WM_INITDIALOG) {
        g_lparam_ok = (lp == (LPARAM)0x1234);
        HWND item = GetDlgItem(hDlg, ID_BODY_STATIC);
        g_item_found = (item != NULL);
        WCHAR buf[128];
        c_zero(buf, sizeof(buf));
        GetDlgItemTextW(hDlg, ID_BODY_STATIC, buf, 64);
        g_text_initial_ok = w_eq(buf, L"OS_WIN_CORPUS_DIALOG_BODY");
        BOOL s_ok = SetDlgItemTextW(hDlg, ID_BODY_STATIC, L"OS_WIN_CORPUS_DIALOG_UPDATED");
        c_zero(buf, sizeof(buf));
        GetDlgItemTextW(hDlg, ID_BODY_STATIC, buf, 64);
        g_text_update_ok = (s_ok != 0 && w_eq(buf, L"OS_WIN_CORPUS_DIALOG_UPDATED"));
        EndDialog(hDlg, 0x77);
        return FALSE;
    }
    return FALSE;
}

static LRESULT CALLBACK custom_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == (WM_USER + 1)) return (LRESULT)0xCAFE;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        c_zero(&ps, sizeof(ps));
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc = {10, 10, 300, 40};
        DrawTextW(hdc, L"OS_WIN_CORPUS_CUSTOM_CLIENT", -1, &rc, DT_LEFT | DT_TOP | DT_SINGLELINE);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_CLOSE) {
        (void)DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void corpus_entry(void) {
    HMODULE hinst = GetModuleHandleW(NULL);
    INT_PTR drc = DialogBoxParamW(hinst, MAKEINTRESOURCEW(ID_DIALOG_MAIN), NULL, dlg_proc, (LPARAM)0x1234);
    CHECK(drc == (INT_PTR)0x77, "gui.dialogboxparam_return_value_0x77");
    CHECK(g_lparam_ok, "gui.dialog_wm_initdialog_lparam_0x1234");
    CHECK(g_item_found, "gui.dialog_getdlgitem_control_1001");
    CHECK(g_text_initial_ok, "gui.dialog_resource_text_exact_match");
    CHECK(g_text_update_ok, "gui.dialog_setdlgitemtext_readback_updated");

    WCHAR cls_name[64] = L"OSWinCorpusWndCls_";
    WCHAR digits[16];
    u32_dec_w(digits, GetCurrentProcessId());
    w_append(cls_name, digits);
    WNDCLASSW wc;
    c_zero(&wc, sizeof(wc));
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = custom_wnd_proc;
    wc.hInstance = (HINSTANCE)hinst;
    wc.lpszClassName = cls_name;
    ATOM atom = RegisterClassW(&wc);
    CHECK(atom != 0, "gui.registerclass_custom_class");

    HWND hwnd = CreateWindowExW(0, cls_name, L"OS Corpus Custom Window",
                                WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                320, 240, NULL, NULL, (HINSTANCE)hinst, NULL);
    CHECK(hwnd != NULL && IsWindow(hwnd) != 0, "gui.createwindowex_top_level_and_iswindow");
    if (hwnd) {
        WCHAR title[128];
        c_zero(title, sizeof(title));
        int tn = GetWindowTextW(hwnd, title, 64);
        CHECK(tn > 0 && w_eq(title, L"OS Corpus Custom Window"), "gui.getwindowtext_initial_title");
        CHECK(SetWindowTextW(hwnd, L"OS Corpus Renamed") != 0, "gui.setwindowtext_ok");
        c_zero(title, sizeof(title));
        GetWindowTextW(hwnd, title, 64);
        CHECK(w_eq(title, L"OS Corpus Renamed"), "gui.getwindowtext_after_set_matches");
        LRESULT sm = SendMessageW(hwnd, WM_USER + 1, 0, 0);
        CHECK(sm == (LRESULT)0xCAFE, "gui.sendmessage_custom_sync_return_0xCAFE");
        CHECK(PostMessageW(hwnd, WM_USER + 3, 0, 0) != 0, "gui.postmessage_custom_queued");
        MSG m;
        c_zero(&m, sizeof(m));
        BOOL got = GetMessageW(&m, hwnd, WM_USER + 3, WM_USER + 3);
        CHECK(got > 0 && m.message == (WM_USER + 3), "gui.getmessage_receives_posted_message");
        const WCHAR *cmdline = GetCommandLineW();
        if (w_contains(cmdline, L"-HoldWindow")) {
            (void)ShowWindow(hwnd, SW_SHOWNA);
            (void)UpdateWindow(hwnd);
            (void)InvalidateRect(hwnd, NULL, TRUE);
            print_str("CORPUS INFO visual hold window active for QMP screenshot\n");
            Sleep(3000);
        }
        CHECK(DestroyWindow(hwnd) != 0 && IsWindow(hwnd) == 0, "gui.destroywindow_iswindow_false");
    }
    CHECK(UnregisterClassW(cls_name, (HINSTANCE)hinst) != 0, "gui.unregisterclass_success");
    finish_suite("win32_gui_dialog", g_failures);
}
