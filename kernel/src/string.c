#include "string.h"

#include <stdint.h>

/* The compiler may emit calls to these even in freestanding builds. */

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    for (size_t i = 0; i < n; i++) {
        d[i] = s[i];
    }
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    if (d < s) {
        for (size_t i = 0; i < n; i++) {
            d[i] = s[i];
        }
    } else {
        for (size_t i = n; i > 0; i--) {
            d[i - 1] = s[i - 1];
        }
    }
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = dst;
    for (size_t i = 0; i < n; i++) {
        d[i] = (uint8_t)c;
    }
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *x = a, *y = b;
    for (size_t i = 0; i < n; i++) {
        if (x[i] != y[i]) {
            return (int)x[i] - (int)y[i];
        }
    }
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) {
        n++;
    }
    return n;
}

char *strchr(const char *s, int c) {
    unsigned char target = (unsigned char)c;
    if (!s) return 0;
    for (;;) {
        if ((unsigned char)*s == target) return (char *)s;
        if (!*s) return 0;
        ++s;
    }
}

char *strcpy(char *dst, const char *src) {
    char *result = dst;
    while ((*dst++ = *src++) != '\0') { }
    return result;
}

char *strcat(char *dst, const char *src) {
    char *result = dst;
    while (*dst) ++dst;
    while ((*dst++ = *src++) != '\0') { }
    return result;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    while (n && *a && *a == *b) { ++a; ++b; --n; }
    if (!n) return 0;
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

char *strncpy(char *dst, const char *src, size_t n) {
    char *result = dst;
    while (n && *src) { *dst++ = *src++; --n; }
    while (n--) *dst++ = '\0';
    return result;
}

char *strncat(char *dst, const char *src, size_t n) {
    char *result = dst;
    while (*dst) ++dst;
    while (n && *src) { *dst++ = *src++; --n; }
    *dst = '\0';
    return result;
}

int isprint(int c) { return c >= 0x20 && c <= 0x7e; }
int isalpha(int c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isxdigit(int c) { return isdigit(c) || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'); }
int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int tolower(int c) { return isupper(c) ? c + ('a' - 'A') : c; }
int toupper(int c) { return islower(c) ? c - ('a' - 'A') : c; }
