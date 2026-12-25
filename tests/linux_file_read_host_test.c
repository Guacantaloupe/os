#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../kernel/src/syscall/linux_file_read.h"

typedef struct {
    const uint8_t *source;
    size_t source_size;
    uint8_t *destination;
    size_t destination_size;
    int read_error_at;
    int copy_error_at;
    int oversize_at;
    int short_at;
    size_t short_bytes;
    int read_calls;
    int copy_calls;
} mock_t;

static uint64_t mock_base(const mock_t *mock) {
    return (uint64_t)(uintptr_t)mock->destination;
}

static void mock_reset(mock_t *mock) {
    mock->read_error_at = 0;
    mock->copy_error_at = 0;
    mock->oversize_at = 0;
    mock->short_at = 0;
    mock->short_bytes = 0;
    mock->read_calls = 0;
    mock->copy_calls = 0;
}

static void fill_pattern(uint8_t *buffer, size_t size) {
    for (size_t i = 0; i < size; ++i)
        buffer[i] = (uint8_t)((i * 131u + 17u) & 0xffu);
}

static int mock_read(void *opaque, uint64_t consumed, void *staging,
                     size_t length, size_t *received) {
    mock_t *mock = opaque;
    *received = 0;
    mock->read_calls++;
    if (mock->read_error_at == mock->read_calls)
        return LINUX_FILE_READ_EIO;
    if (mock->oversize_at == mock->read_calls) {
        *received = length + 1;
        return 0;
    }
    if (mock->short_at == mock->read_calls) {
        *received = mock->short_bytes < length ? mock->short_bytes : length;
        if (*received && consumed < mock->source_size) {
            size_t available = mock->source_size - consumed;
            if (*received > available) *received = available;
            memcpy(staging, mock->source + consumed, *received);
        }
        return 0;
    }
    if (consumed >= mock->source_size) return 0;
    size_t amount = mock->source_size - (size_t)consumed;
    if (amount > length) amount = length;
    memcpy(staging, mock->source + consumed, amount);
    *received = amount;
    return 0;
}

static int mock_copy(void *opaque, uint64_t destination, const void *staging,
                     size_t length) {
    mock_t *mock = opaque;
    mock->copy_calls++;
    if (mock->copy_error_at == mock->copy_calls)
        return LINUX_FILE_READ_EFAULT;
    uint64_t base = mock_base(mock);
    if (destination < base || destination - base > mock->destination_size ||
        length > mock->destination_size - (size_t)(destination - base))
        return LINUX_FILE_READ_EFAULT;
    memcpy(mock->destination + (size_t)(destination - base), staging, length);
    return 0;
}

static const linux_file_read_ops_t mock_ops = {
    .read = mock_read,
    .copy = mock_copy,
};

static int run_read(mock_t *mock, uint64_t length, uint64_t destination,
                    uint8_t *staging, size_t staging_size,
                    uint64_t *total_out) {
    int error = 0;
    *total_out = linux_file_read_chunks(
        &mock_ops, mock, destination, length, staging, staging_size, &error);
    return error;
}

static void test_large_read(void) {
    const size_t size = 1024u * 1024u;
    uint8_t *source = malloc(size);
    uint8_t *destination = malloc(size);
    uint8_t *staging = malloc(64u * 1024u);
    assert(source && destination && staging);
    fill_pattern(source, size);
    memset(destination, 0, size);
    mock_t mock = { .source = source, .source_size = size,
                    .destination = destination, .destination_size = size };
    mock_reset(&mock);
    uint64_t total = 0;
    int error = run_read(&mock, size, mock_base(&mock), staging,
                         64u * 1024u, &total);
    assert(error == 0 && total == size);
    assert(mock.read_calls == 16 && mock.copy_calls == 16);
    assert(memcmp(destination, source, size) == 0);

    const size_t boundary = 64u * 1024u + 1u;
    fill_pattern(source, boundary);
    memset(destination, 0, boundary);
    mock = (mock_t){ .source = source, .source_size = boundary,
                     .destination = destination,
                     .destination_size = boundary };
    mock_reset(&mock);
    error = run_read(&mock, boundary, mock_base(&mock), staging,
                     64u * 1024u, &total);
    assert(error == 0 && total == boundary);
    assert(mock.read_calls == 2 && mock.copy_calls == 2);
    assert(memcmp(destination, source, boundary) == 0);

    const size_t exact = 64u * 1024u;
    fill_pattern(source, exact);
    memset(destination, 0, exact);
    mock = (mock_t){ .source = source, .source_size = exact,
                     .destination = destination, .destination_size = exact };
    mock_reset(&mock);
    error = run_read(&mock, exact, mock_base(&mock), staging, exact, &total);
    assert(error == 0 && total == exact);
    assert(mock.read_calls == 1 && mock.copy_calls == 1);
    assert(memcmp(destination, source, exact) == 0);

    /* Simulate the 4 KiB fallback used when the large heap staging buffer
     * cannot be allocated. */
    fill_pattern(source, size);
    memset(destination, 0, size);
    mock = (mock_t){ .source = source, .source_size = size,
                     .destination = destination, .destination_size = size };
    mock_reset(&mock);
    error = run_read(&mock, size, mock_base(&mock), staging, 4096u, &total);
    assert(error == 0 && total == size);
    assert(mock.read_calls == 256 && mock.copy_calls == 256);
    assert(memcmp(destination, source, size) == 0);

    free(source);
    free(destination);
    free(staging);
}

static void test_eof_and_short_transfer(void) {
    uint8_t staging[64u * 1024u];
    const size_t destination_size = 1024u * 1024u;
    uint8_t *destination = malloc(destination_size);
    assert(destination);

    uint8_t source_short[1000];
    fill_pattern(source_short, sizeof(source_short));
    mock_t mock = { .source = source_short, .source_size = sizeof(source_short),
                    .destination = destination,
                    .destination_size = destination_size };
    mock_reset(&mock);
    uint64_t total = 0;
    int error = run_read(&mock, destination_size, mock_base(&mock), staging,
                         sizeof(staging), &total);
    assert(error == 0 && total == sizeof(source_short));
    assert(mock.read_calls == 1 && mock.copy_calls == 1);
    assert(memcmp(destination, source_short, sizeof(source_short)) == 0);

    /* An EOF short read needs only the bytes it returns, not the full request
     * window, to be present in the guest buffer. */
    uint8_t tiny_source[100];
    uint8_t tiny_destination[100];
    fill_pattern(tiny_source, sizeof(tiny_source));
    memset(tiny_destination, 0, sizeof(tiny_destination));
    mock = (mock_t){ .source = tiny_source, .source_size = sizeof(tiny_source),
                     .destination = tiny_destination,
                     .destination_size = sizeof(tiny_destination) };
    mock_reset(&mock);
    error = run_read(&mock, destination_size, mock_base(&mock), staging,
                     sizeof(staging), &total);
    assert(error == 0 && total == sizeof(tiny_source));
    assert(mock.read_calls == 1 && mock.copy_calls == 1);
    assert(memcmp(tiny_destination, tiny_source, sizeof(tiny_source)) == 0);

    uint8_t *source_exact = malloc(64u * 1024u);
    assert(source_exact);
    fill_pattern(source_exact, 64u * 1024u);
    mock = (mock_t){ .source = source_exact,
                     .source_size = 64u * 1024u,
                     .destination = destination,
                     .destination_size = destination_size };
    mock_reset(&mock);
    error = run_read(&mock, destination_size, mock_base(&mock), staging,
                     sizeof(staging), &total);
    assert(error == 0 && total == 64u * 1024u);
    assert(mock.read_calls == 2 && mock.copy_calls == 1);

    uint8_t source_full[4096];
    fill_pattern(source_full, sizeof(source_full));
    mock = (mock_t){ .source = source_full, .source_size = sizeof(source_full),
                     .destination = destination,
                     .destination_size = destination_size };
    mock_reset(&mock);
    mock.short_at = 1;
    mock.short_bytes = 100;
    error = run_read(&mock, destination_size, mock_base(&mock), staging,
                     sizeof(staging), &total);
    assert(error == 0 && total == 100);
    assert(mock.read_calls == 1 && mock.copy_calls == 1);

    free(source_exact);
    free(destination);
}

static void test_errors_and_partial(void) {
    const size_t size = 1024u * 1024u;
    uint8_t *source = malloc(size);
    uint8_t *destination = malloc(size);
    uint8_t staging[64u * 1024u];
    assert(source && destination);
    fill_pattern(source, size);
    memset(destination, 0, size);

    mock_t mock = { .source = source, .source_size = size,
                    .destination = destination, .destination_size = size };
    mock_reset(&mock);
    mock.read_error_at = 3;
    uint64_t total = 0;
    int error = run_read(&mock, size, mock_base(&mock), staging,
                         sizeof(staging), &total);
    assert(error == LINUX_FILE_READ_EIO && total == 2u * 64u * 1024u);
    assert(mock.read_calls == 3 && mock.copy_calls == 2);

    mock_reset(&mock);
    mock.copy_error_at = 2;
    error = run_read(&mock, size, mock_base(&mock), staging,
                     sizeof(staging), &total);
    assert(error == LINUX_FILE_READ_EFAULT && total == 64u * 1024u);
    assert(mock.read_calls == 2 && mock.copy_calls == 2);

    mock_reset(&mock);
    mock.oversize_at = 2;
    error = run_read(&mock, size, mock_base(&mock), staging,
                     sizeof(staging), &total);
    assert(error == LINUX_FILE_READ_EIO && total == 64u * 1024u);
    assert(mock.read_calls == 2 && mock.copy_calls == 1);

    mock_reset(&mock);
    error = run_read(&mock, 0, mock_base(&mock), staging, sizeof(staging),
                     &total);
    assert(error == 0 && total == 0);
    assert(mock.read_calls == 0 && mock.copy_calls == 0);

    mock_reset(&mock);
    error = run_read(&mock, 32, UINT64_MAX - 15, staging, sizeof(staging),
                     &total);
    assert(error == LINUX_FILE_READ_EFAULT && total == 0);
    assert(mock.read_calls == 0 && mock.copy_calls == 0);

    free(source);
    free(destination);
}

int main(void) {
    assert(LINUX_FILE_READ_MAX == 0x7ffff000ULL);
    test_large_read();
    test_eof_and_short_transfer();
    test_errors_and_partial();
    puts("Linux file read chunk tests PASS");
    return 0;
}
