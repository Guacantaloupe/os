#include "common.h"
#include <ole2.h>
#include <shobjidl.h>

static const GUID CLSID_SH = { 0x00021401, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID IID_SH = { 0x000214F9, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

static int g_failures = 0;
#define CHECK(c, tag) do { g_failures += check_cond((c), (tag)); } while (0)

void corpus_entry(void) {
    HRESULT hr_init = OleInitialize(NULL);
    CHECK(hr_init == S_OK || hr_init == S_FALSE, "com.oleinitialize_s_ok_or_s_false");

    IShellLinkW *psl = NULL;
    HRESULT hr_co = CoCreateInstance(&CLSID_SH, NULL, CLSCTX_INPROC_SERVER, &IID_SH, (void **)&psl);
    CHECK(SUCCEEDED(hr_co) && psl != NULL, "com.cocreateinstance_shelllink_insproc");
    if (SUCCEEDED(hr_co) && psl) {
        HRESULT hr_set = psl->lpVtbl->SetPath(psl, L"C:\\Temp\\OSCorpusTarget.exe");
        CHECK(hr_set == S_OK, "com.ishelllink_setpath_s_ok");
        WCHAR path_out[MAX_PATH];
        c_zero(path_out, sizeof(path_out));
        HRESULT hr_get = psl->lpVtbl->GetPath(psl, path_out, MAX_PATH, NULL, SLGP_RAWPATH);
        CHECK(SUCCEEDED(hr_get) && path_out[0] != 0, "com.ishelllink_getpath_nonempty");
        print_u32("com.diag.getpath_first_char", (unsigned long)(path_out[0] ? path_out[0] : 0));

        void *p2 = NULL;
        HRESULT hr_qi = psl->lpVtbl->QueryInterface(psl, &IID_SH, &p2);
        CHECK(hr_qi == S_OK && p2 != NULL, "com.ishelllink_queryinterface_same_iid");
        if (p2) {
            ULONG r1 = ((IShellLinkW *)p2)->lpVtbl->Release((IShellLinkW *)p2);
            CHECK(r1 <= 1000U, "com.release_second_interface_returns_sane");
        }
        ULONG r0 = psl->lpVtbl->Release(psl);
        CHECK(r0 <= 1000U, "com.release_primary_interface_returns_sane");
    }

    unsigned char *mem = (unsigned char *)CoTaskMemAlloc(64);
    int mem_ok = 0;
    if (mem) {
        for (int i = 0; i < 64; ++i) mem[i] = (unsigned char)(i ^ 0x5A);
        mem_ok = (mem[63] == (unsigned char)(63 ^ 0x5A));
        CoTaskMemFree(mem);
    }
    CHECK(mem_ok, "com.cotaskmem_alloc_write_free");

    OleUninitialize();
    finish_suite("win32_com_ole", g_failures);
}
