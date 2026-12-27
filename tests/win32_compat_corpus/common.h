/* Shared helpers for Wine+WoW64 .exe behavior corpus (freestanding, no CRT). */
#ifndef OS_WIN_CORPUS_COMMON_H
#define OS_WIN_CORPUS_COMMON_H

#include <windows.h>

static unsigned long c_len(const char *s) {
    const char *p = s;
    while (*p) ++p;
    return (unsigned long)(p - s);
}

static void c_zero(void *ptr, unsigned long n) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    for (unsigned long i = 0; i < n; ++i) p[i] = 0;
}

static void c_copy(void *dst, const void *src, unsigned long n) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    for (unsigned long i = 0; i < n; ++i) d[i] = s[i];
}

static int w_len(const WCHAR *s) {
    int n = 0;
    while (s[n]) ++n;
    return n;
}

static int w_eq(const WCHAR *a, const WCHAR *b) {
    int i = 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i]) return 0;
        ++i;
    }
    return a[i] == b[i];
}

static void w_append(WCHAR *dst, const WCHAR *src) {
    int i = w_len(dst);
    int j = 0;
    while (src[j]) {
        dst[i++] = src[j++];
    }
    dst[i] = 0;
}

static void u32_dec_w(WCHAR *out, unsigned long v) {
    WCHAR tmp[16];
    int n = 0, i = 0;
    if (!v) {
        out[0] = L'0';
        out[1] = 0;
        return;
    }
    while (v) {
        tmp[n++] = (WCHAR)(L'0' + (v % 10U));
        v /= 10U;
    }
    while (n) out[i++] = tmp[--n];
    out[i] = 0;
}

static int w_contains(const WCHAR *hay, const WCHAR *needle) {
    int hl = w_len(hay), nl = w_len(needle), i, j;
    if (nl == 0) return 1;
    for (i = 0; i <= hl - nl; ++i) {
        for (j = 0; j < nl && hay[i + j] == needle[j]; ++j) {
        }
        if (j == nl) return 1;
    }
    return 0;
}

static void print_str(const char *s) {
    DWORD wrote = 0;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE)
        (void)WriteFile(h, s, c_len(s), &wrote, NULL);
}

static void print_u32(const char *label, unsigned long value) {
    char buf[160];
    unsigned long i = 0, digits = 0;
    unsigned long v = value;
    while (label[i] && i < 110) {
        buf[i] = label[i];
        ++i;
    }
    buf[i++] = '=';
    if (!v) {
        buf[i++] = '0';
    } else {
        char tmp[16];
        while (v && digits < 10) {
            tmp[digits++] = (char)('0' + (v % 10U));
            v /= 10U;
        }
        while (digits) buf[i++] = tmp[--digits];
    }
    buf[i++] = '\n';
    (void)WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), buf, i, &v, NULL);
    (void)digits;
}

static int check_cond(int cond, const char *tag) {
    print_str(cond ? "CORPUS PASS " : "CORPUS FAIL ");
    print_str(tag);
    print_str("\n");
    return cond ? 0 : 1;
}

static __attribute__((noreturn)) void finish_suite(const char *suite, int failures) {
    print_str(failures ? "CORPUS SUITE FAIL " : "CORPUS SUITE PASS ");
    print_str(suite);
    print_str("\n");
    ExitProcess(failures ? 1U : 0U);
}

#endif
