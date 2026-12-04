/* Minimal freestanding strtol for CherryUSB command parsing. */
#include <limits.h>

static int ring3_strtol_space(unsigned char value) {
    return value == ' ' || (value >= '\t' && value <= '\r');
}

long strtol(const char *text, char **endptr, int base) {
    const char *cursor = text;
    while (ring3_strtol_space((unsigned char)*cursor)) ++cursor;

    int negative = 0;
    if (*cursor == '+' || *cursor == '-') {
        negative = *cursor == '-';
        ++cursor;
    }

    if (base && (base < 2 || base > 36)) {
        if (endptr) *endptr = (char *)text;
        return 0;
    }
    if ((base == 0 || base == 16) && cursor[0] == '0' &&
        (cursor[1] == 'x' || cursor[1] == 'X')) {
        base = 16;
        cursor += 2;
    } else if (!base) {
        base = cursor[0] == '0' ? 8 : 10;
    }

    const char *digits = cursor;
    unsigned long limit = negative
        ? (unsigned long)LONG_MAX + 1UL : (unsigned long)LONG_MAX;
    unsigned long value = 0;
    int overflow = 0;
    for (;;) {
        unsigned char ch = (unsigned char)*cursor;
        unsigned digit;
        if (ch >= '0' && ch <= '9') digit = ch - '0';
        else if (ch >= 'a' && ch <= 'z') digit = ch - 'a' + 10U;
        else if (ch >= 'A' && ch <= 'Z') digit = ch - 'A' + 10U;
        else break;
        if (digit >= (unsigned)base) break;
        if (value > (limit - digit) / (unsigned)base) {
            overflow = 1;
            value = limit;
        } else if (!overflow) {
            value = value * (unsigned)base + digit;
        }
        ++cursor;
    }

    if (cursor == digits) {
        if (endptr) *endptr = (char *)text;
        return 0;
    }
    if (endptr) *endptr = (char *)cursor;
    if (negative) {
        if (value == (unsigned long)LONG_MAX + 1UL) return LONG_MIN;
        return -(long)value;
    }
    return overflow ? LONG_MAX : (long)value;
}
