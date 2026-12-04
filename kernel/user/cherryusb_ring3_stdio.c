/* Small freestanding stdio surface required by CherryUSB. */
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../include/abi/syscall.h"

typedef struct {
    char *buffer;
    size_t capacity;
    size_t length;
} ring3_format_output_t;

static void ring3_format_char(ring3_format_output_t *output, char value) {
    if (output->capacity && output->length + 1 < output->capacity)
        output->buffer[output->length] = value;
    ++output->length;
}

static void ring3_format_unsigned(ring3_format_output_t *output,
                                  uint64_t value, uint32_t base,
                                  uint32_t uppercase, uint32_t width,
                                  char padding) {
    char digits[32];
    uint32_t count = 0;
    do {
        uint32_t digit = (uint32_t)(value % base);
        digits[count++] = digit < 10U
            ? (char)('0' + digit)
            : (char)((uppercase ? 'A' : 'a') + digit - 10U);
        value /= base;
    } while (value && count < sizeof(digits));
    while (count < width) digits[count++] = padding;
    while (count) ring3_format_char(output, digits[--count]);
}

static size_t ring3_vsnprintf(char *buffer, size_t size, const char *format,
                              va_list arguments) {
    ring3_format_output_t output = {
        .buffer = buffer,
        .capacity = size,
        .length = 0,
    };
    if (!format) return 0;
    while (*format) {
        if (*format++ != '%') {
            ring3_format_char(&output, format[-1]);
            continue;
        }
        if (*format == '%') {
            ring3_format_char(&output, *format++);
            continue;
        }
        char padding = ' ';
        if (*format == '0') {
            padding = '0';
            ++format;
        }
        uint32_t width = 0;
        while (*format >= '0' && *format <= '9') {
            width = width * 10U + (uint32_t)(*format++ - '0');
            if (width > 64U) width = 64U;
        }
        uint32_t is_long = 0;
        while (*format == 'l' || *format == 'z') {
            if (*format++ == 'l') ++is_long;
        }
        char conversion = *format ? *format++ : '\0';
        switch (conversion) {
        case 's': {
            const char *string = va_arg(arguments, const char *);
            if (!string) string = "(null)";
            while (*string) ring3_format_char(&output, *string++);
            break;
        }
        case 'c':
            ring3_format_char(&output, (char)va_arg(arguments, int));
            break;
        case 'd':
        case 'i': {
            int64_t value = is_long
                ? (is_long > 1 ? va_arg(arguments, long long)
                               : va_arg(arguments, long))
                : va_arg(arguments, int);
            uint64_t magnitude;
            if (value < 0) {
                ring3_format_char(&output, '-');
                magnitude = (uint64_t)(-(value + 1)) + 1U;
            } else {
                magnitude = (uint64_t)value;
            }
            ring3_format_unsigned(&output, magnitude, 10U, 0, width, padding);
            break;
        }
        case 'u':
        case 'x':
        case 'X':
        case 'p': {
            uint64_t value;
            if (conversion == 'p')
                value = (uintptr_t)va_arg(arguments, void *);
            else if (is_long > 1)
                value = va_arg(arguments, unsigned long long);
            else if (is_long)
                value = va_arg(arguments, unsigned long);
            else
                value = va_arg(arguments, unsigned int);
            uint32_t base = conversion == 'u' ? 10U : 16U;
            if (conversion == 'p' && width < 2U * sizeof(uintptr_t))
                width = 2U * sizeof(uintptr_t);
            ring3_format_unsigned(&output, value, base, conversion == 'X',
                                  width, padding);
            break;
        }
        default:
            ring3_format_char(&output, '%');
            if (conversion) ring3_format_char(&output, conversion);
            break;
        }
    }
    if (size && buffer) {
        size_t terminator = output.length < size
            ? output.length : size - 1U;
        buffer[terminator] = '\0';
    }
    return output.length;
}

int snprintf(char *buffer, size_t size, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    size_t length = ring3_vsnprintf(buffer, size, format, arguments);
    va_end(arguments);
    return length > INT32_MAX ? INT32_MAX : (int)length;
}

int printf(const char *format, ...) {
    if (!format) return -1;
    char buffer[512];
    va_list arguments;
    va_start(arguments, format);
    size_t length = ring3_vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    (void)syscall1(SYS_DEBUG_LOG, (uint64_t)(uintptr_t)buffer);
    return length > INT32_MAX ? INT32_MAX : (int)length;
}
