#include "kprintf.h"

#include <stdint.h>

#include "serial.h"
#include "sync.h"

static spinlock_t kprintf_lock = SPINLOCK_INIT;

#if defined(__x86_64__)
size_t kconsole_try_write(const void *buffer, size_t length) {
    const char *bytes = buffer;
    size_t written = 0;
    if (!bytes) return 0;
    uint64_t flags = spin_lock_irqsave(&kprintf_lock);
    while (written < length && serial_try_putc(bytes[written])) ++written;
    spin_unlock_irqrestore(&kprintf_lock, flags);
    return written;
}
#endif

void kconsole_write(const void *buffer, size_t length) {
    const char *bytes = buffer;
    if (!bytes) return;
    uint64_t flags = spin_lock_irqsave(&kprintf_lock);
    for (size_t i = 0; i < length; ++i) serial_putc(bytes[i]);
    spin_unlock_irqrestore(&kprintf_lock, flags);
}

static int bounded_decimal(const char **format) {
    int value = 0;
    while (**format >= '0' && **format <= '9') {
        int digit = *(*format)++ - '0';
        if (value < 1024) value = value * 10 + digit;
        if (value > 1024) value = 1024;
    }
    return value;
}

static void print_number(uint64_t value, unsigned base, int uppercase,
                         int negative, int explicit_sign, const char *prefix,
                         int width, int precision, char pad, int left) {
    char digits[32];
    const char *alphabet = uppercase ? "0123456789ABCDEF" :
                                       "0123456789abcdef";
    int count = 0;
    if (value || precision != 0) {
        do {
            digits[count++] = alphabet[value % base];
            value /= base;
        } while (value && count < (int)sizeof(digits));
    }
    while (count < precision && count < (int)sizeof(digits))
        digits[count++] = '0';

    int prefix_length = (negative || explicit_sign ? 1 : 0) +
                        (prefix ? (int)__builtin_strlen(prefix) : 0);
    int padding = width - prefix_length - count;
    if (padding < 0) padding = 0;
    if (!left && pad != '0')
        while (padding--) serial_putc(' ');
    if (negative) serial_putc('-');
    else if (explicit_sign) serial_putc('+');
    if (prefix)
        while (*prefix) serial_putc(*prefix++);
    if (!left && pad == '0')
        while (padding--) serial_putc('0');
    while (count) serial_putc(digits[--count]);
    if (left)
        while (padding--) serial_putc(' ');
}

static void print_string(const char *value, int width, int precision,
                         int left) {
    if (!value) value = "(null)";
    int length = 0;
    while (value[length] && (precision < 0 || length < precision)) ++length;
    int padding = width > length ? width - length : 0;
    if (!left) while (padding--) serial_putc(' ');
    for (int i = 0; i < length; ++i) serial_putc(value[i]);
    if (left) while (padding--) serial_putc(' ');
}

void kvprintf(const char *fmt, va_list args) {
    if (!fmt) return;
    /* Protect whole records, not individual UART characters. This keeps
     * concurrent ACPI, kernel, and user diagnostics parseable. */
    uint64_t flags = spin_lock_irqsave(&kprintf_lock);
    while (*fmt) {
        if (*fmt != '%') {
            serial_putc(*fmt++);
            continue;
        }
        ++fmt;
        if (*fmt == '%') {
            serial_putc(*fmt++);
            continue;
        }

        int left = 0, explicit_sign = 0, alternate = 0;
        char pad = ' ';
        for (;;) {
            if (*fmt == '-') left = 1;
            else if (*fmt == '+') explicit_sign = 1;
            else if (*fmt == '#') alternate = 1;
            else if (*fmt == '0' && !left) pad = '0';
            else break;
            ++fmt;
        }
        int width;
        if (*fmt == '*') {
            width = va_arg(args, int);
            ++fmt;
            if (width < 0) {
                left = 1;
                width = width < -1024 ? 1024 : -width;
            }
            if (width > 1024) width = 1024;
        } else {
            width = bounded_decimal(&fmt);
        }
        int precision = -1;
        if (*fmt == '.') {
            ++fmt;
            if (*fmt == '*') {
                precision = va_arg(args, int);
                ++fmt;
                if (precision < 0) precision = -1;
                if (precision > 1024) precision = 1024;
            } else {
                precision = bounded_decimal(&fmt);
            }
            if (pad == '0') pad = ' ';
        }

        int length = 0; /* 0=int, 1=long/size_t, 2=long long */
        if (*fmt == 'h') {
            length = -1;
            ++fmt;
            if (*fmt == 'h') ++fmt;
        } else if (*fmt == 'l') {
            length = 1;
            ++fmt;
            if (*fmt == 'l') {
                length = 2;
                ++fmt;
            }
        } else if (*fmt == 'z' || *fmt == 't') {
            length = 1;
            ++fmt;
        }

        char conversion = *fmt;
        if (!conversion) break;
        ++fmt;
        switch (conversion) {
        case 'c': {
            char c = (char)va_arg(args, int);
            int spaces = width > 1 ? width - 1 : 0;
            if (!left) while (spaces--) serial_putc(' ');
            serial_putc(c);
            if (left) while (spaces--) serial_putc(' ');
            break;
        }
        case 's':
            print_string(va_arg(args, const char *), width, precision, left);
            break;
        case 'd':
        case 'i': {
            int64_t signed_value;
            if (length == 2) signed_value = va_arg(args, long long);
            else if (length == 1) signed_value = va_arg(args, long);
            else signed_value = va_arg(args, int);
            int negative = signed_value < 0;
            uint64_t magnitude = negative
                ? (uint64_t)(-(signed_value + 1)) + 1
                : (uint64_t)signed_value;
            print_number(magnitude, 10, 0, negative,
                         explicit_sign && !negative, 0, width,
                         precision < 0 ? 1 : precision, pad, left);
            break;
        }
        case 'u':
        case 'o':
        case 'x':
        case 'X': {
            uint64_t value;
            if (length == 2) value = va_arg(args, unsigned long long);
            else if (length == 1) value = va_arg(args, unsigned long);
            else value = va_arg(args, unsigned int);
            unsigned base = conversion == 'o' ? 8 :
                            (conversion == 'u' ? 10 : 16);
            const char *prefix = alternate && conversion == 'o' ? "0" :
                (alternate && value && base == 16
                    ? (conversion == 'X' ? "0X" : "0x") : 0);
            print_number(value, base, conversion == 'X', 0, 0, prefix,
                         width, precision, pad, left);
            break;
        }
        case 'p':
            print_number((uint64_t)(uintptr_t)va_arg(args, void *), 16, 0,
                         0, 0, "0x", width, precision < 0 ? 1 : precision,
                         pad, left);
            break;
        default:
            serial_putc('%');
            serial_putc(conversion);
            break;
        }
    }
    spin_unlock_irqrestore(&kprintf_lock, flags);
}

void kprintf(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    kvprintf(fmt, args);
    va_end(args);
}
