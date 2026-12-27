#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../kernel/src/syscall/linux_file_write.h"

typedef struct {
    const uint8_t *source;
    size_t source_size;
    uint8_t *destination;
    size_t destination_size;
    int copy_error_at;
    int write_error_at;
    int oversize_at;
    int short_at;
    size_t short_bytes;
    int copy_calls;
    int write_calls;
    size_t max_chunk;
} mock_t;

static void mock_reset(mock_t *mock) {
    mock->copy_error_at = 0;
    mock->write_error_at = 0;
    mock->oversize_at = 0;
    mock->short_at = 0;
    mock->short_bytes = 0;
    mock->copy_calls = 0;
    mock->write_calls = 0;
    mock->max_chunk = 0;
}

static void fill_pattern(uint8_t *buffer, size_t size) {
    for (size_t i = 0; i < size; ++i)
        buffer[i] = (uint8_t)((i * 131u + 17u) & 0xffu);
}

static int mock_copy(void *opaque, uint64_t source, void *staging,
                     size_t length) {
    mock_t *mock = opaque;
    mock->copy_calls++;
    if (mock->copy_error_at == mock->copy_calls)
        return LINUX_FILE_WRITE_EFAULT;
    if (length > mock->max_chunk) mock->max_chunk = length;
    uint64_t base = (uint64_t)(uintptr_t)mock->source;
    if (source < base || source - base > mock->source_size ||
        length > mock->source_size - (size_t)(source - base))
        return LINUX_FILE_WRITE_EFAULT;
    memcpy(staging, mock->source + (size_t)(source - base), length);
    return 0;
}

static int mock_write(void *opaque, uint64_t consumed, const void *staging,
                      size_t length, size_t *written) {
    mock_t *mock = opaque;
    mock->write_calls++;
    *written = 0;
    if (mock->write_error_at == mock->write_calls)
        return LINUX_FILE_WRITE_EIO;
    if (mock->oversize_at == mock->write_calls) {
        *written = length + 1;
        return 0;
    }
    size_t amount = length;
    if (mock->short_at == mock->write_calls) {
        amount = mock->short_bytes < length ? mock->short_bytes : length;
    }
    if (consumed > mock->destination_size ||
        amount > mock->destination_size - (size_t)consumed)
        return LINUX_FILE_WRITE_EIO;
    memcpy(mock->destination + (size_t)consumed, staging, amount);
    *written = amount;
    return 0;
}

static void expect_pattern(const mock_t *mock, size_t size,
                           const char *where) {
    if (memcmp(mock->destination, mock->source, size) != 0) {
        fprintf(stderr, "write host test: FAIL contents at %s\n", where);
        exit(1);
    }
}

static void run_case(const char *label, size_t length, size_t staging_size,
                     uint64_t expected_total, int expected_error,
                     unsigned expected_copies, unsigned expected_writes,
                     size_t expected_max_chunk) {
    mock_t mock;
    memset(&mock, 0, sizeof(mock));
    uint8_t *source = malloc(length ? length : 1);
    uint8_t *destination = malloc(length ? length : 1);
    uint8_t *staging = malloc(staging_size);
    assert(source && destination && staging);
    fill_pattern(source, length);
    memset(destination, 0, length ? length : 1);
    memset(staging, 0, staging_size);
    mock.source = source;
    mock.source_size = length;
    mock.destination = destination;
    mock.destination_size = length;
    mock_reset(&mock);
    linux_file_write_ops_t ops = { .copy = mock_copy, .write = mock_write };
    int error = -1;
    uint64_t total = linux_file_write_chunks(
        &ops, &mock, (uint64_t)(uintptr_t)source, length,
        staging, staging_size, &error);
    if (total != expected_total || error != expected_error ||
        mock.copy_calls != (int)expected_copies ||
        mock.write_calls != (int)expected_writes ||
        mock.max_chunk != expected_max_chunk) {
        fprintf(stderr,
                "write host test: FAIL %s total=%llu error=%d copies=%d "
                "writes=%d max_chunk=%zu\n",
                label, (unsigned long long)total, error, mock.copy_calls,
                mock.write_calls, mock.max_chunk);
        exit(1);
    }
    expect_pattern(&mock, (size_t)total, label);
    free(source);
    free(destination);
    free(staging);
}

static void run_error_case(const char *label, size_t length, size_t staging_size,
                           int copy_error_at, int write_error_at,
                           int oversize_at, int short_at,
                           size_t short_bytes, uint64_t expected_total,
                           int expected_error, int expected_copies,
                           int expected_writes) {
    mock_t mock;
    memset(&mock, 0, sizeof(mock));
    uint8_t *source = malloc(length ? length : 1);
    uint8_t *destination = malloc(length ? length : 1);
    uint8_t *staging = malloc(staging_size);
    assert(source && destination && staging);
    fill_pattern(source, length);
    memset(destination, 0, length ? length : 1);
    mock.source = source;
    mock.source_size = length;
    mock.destination = destination;
    mock.destination_size = length;
    mock_reset(&mock);
    mock.copy_error_at = copy_error_at;
    mock.write_error_at = write_error_at;
    mock.oversize_at = oversize_at;
    mock.short_at = short_at;
    mock.short_bytes = short_bytes;
    linux_file_write_ops_t ops = { .copy = mock_copy, .write = mock_write };
    int error = -1;
    uint64_t total = linux_file_write_chunks(
        &ops, &mock, (uint64_t)(uintptr_t)source, length,
        staging, staging_size, &error);
    if (total != expected_total || error != expected_error ||
        mock.copy_calls != expected_copies ||
        mock.write_calls != expected_writes) {
        fprintf(stderr,
                "write host test: FAIL %s total=%llu error=%d copies=%d "
                "writes=%d\n",
                label, (unsigned long long)total, error, mock.copy_calls,
                mock.write_calls);
        exit(1);
    }
    expect_pattern(&mock, (size_t)total, label);
    free(source);
    free(destination);
    free(staging);
}

int main(void) {
    assert(LINUX_FILE_WRITE_MAX == 0x7ffff000ULL);
    run_case("64KiB one 64KiB chunk", 64u * 1024u, 64u * 1024u,
             64u * 1024u, 0, 1, 1, 64u * 1024u);
    run_case("64KiB with 4KiB fallback", 64u * 1024u, 4096u,
             64u * 1024u, 0, 16, 16, 4096u);
    run_case("4097 bytes two chunks", 4097u, 4096u,
             4097u, 0, 2, 2, 4096u);
    run_case("100 bytes one chunk", 100u, 64u * 1024u,
             100u, 0, 1, 1, 100u);
    run_case("128KiB single-request staging", 128u * 1024u, 64u * 1024u,
             128u * 1024u, 0, 2, 2, 64u * 1024u);
    run_case("256KiB single-request staging", 256u * 1024u, 64u * 1024u,
             256u * 1024u, 0, 4, 4, 64u * 1024u);
    run_case("557KiB single-request staging", 557u * 1024u, 64u * 1024u,
             557u * 1024u, 0, 9, 9, 64u * 1024u);
    run_case("1MiB loop policy", 1024u * 1024u, 64u * 1024u,
             1024u * 1024u, 0, 16, 16, 64u * 1024u);
    run_case("zero length", 0, 64u * 1024u, 0, 0, 0, 0, 0);

    run_error_case("short second write", 8192u, 4096u,
                   0, 0, 0, 2, 100u, 4196u, 0, 2, 2);
    run_error_case("short zero first write", 8192u, 4096u,
                   0, 0, 0, 1, 0u, 0u, 0, 1, 1);
    run_error_case("write error after first chunk", 8192u, 4096u,
                   0, 2, 0, 0, 0u, 4096u, LINUX_FILE_WRITE_EIO, 2, 2);
    run_error_case("write error first chunk", 8192u, 4096u,
                   0, 1, 0, 0, 0u, 0u, LINUX_FILE_WRITE_EIO, 1, 1);
    run_error_case("oversize second write", 8192u, 4096u,
                   0, 0, 2, 0, 0u, 4096u, LINUX_FILE_WRITE_EIO, 2, 2);
    run_error_case("copy error after first chunk", 8192u, 4096u,
                   2, 0, 0, 0, 0u, 4096u, LINUX_FILE_WRITE_EFAULT, 2, 1);
    run_error_case("copy error first chunk", 8192u, 4096u,
                   1, 0, 0, 0, 0u, 0u, LINUX_FILE_WRITE_EFAULT, 1, 0);

    {
        uint8_t source[8] = {0};
        uint8_t destination[8] = {0};
        uint8_t staging[8];
        mock_t mock;
        memset(&mock, 0, sizeof(mock));
        mock.source = source;
        mock.source_size = sizeof(source);
        mock.destination = destination;
        mock.destination_size = sizeof(destination);
        linux_file_write_ops_t ops = { .copy = mock_copy, .write = mock_write };
        int error = -1;
        uint64_t total = linux_file_write_chunks(
            &ops, &mock, UINT64_MAX - 3u, 8u, staging, sizeof(staging),
            &error);
        assert(total == 0 && error == LINUX_FILE_WRITE_EFAULT);
        assert(mock.copy_calls == 0 && mock.write_calls == 0);
    }
    {
        int error = -1;
        uint64_t total = linux_file_write_chunks(
            0, 0, 0, 1, 0, 0, &error);
        assert(total == 0 && error == LINUX_FILE_WRITE_EIO);
    }
    printf("Linux file write chunk tests PASS\n");
    return 0;
}
