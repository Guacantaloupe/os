#ifndef KERNEL_SYSCALL_LINUX_FILE_READ_H
#define KERNEL_SYSCALL_LINUX_FILE_READ_H

#include <stddef.h>
#include <stdint.h>

/* Linux MAX_RW_COUNT. Regular-file read/pread requests may be this large;
 * their bounded staging loop below does not allocate by request size.
 * Sockets, readv/writev and getdents keep the older 64KiB policy. */
#define LINUX_FILE_READ_MAX 0x7ffff000ULL

/* Values used by the pure chunk loop; callers map them to Linux errno. */
#define LINUX_FILE_READ_EIO 5
#define LINUX_FILE_READ_EFAULT 14

/* A regular-file read is performed through a bounded staging buffer. The
 * callbacks keep the pure chunk/partial-transfer policy testable on a host
 * while the syscall layer supplies VFS locking, pread positioning and guest
 * copy operations. All callbacks return 0 or a positive errno. */
typedef struct {
    /* Read up to length bytes at logical offset consumed into staging. */
    int (*read)(void *context, uint64_t consumed, void *staging,
                size_t length, size_t *received);
    /* Copy received bytes into the guest destination. */
    int (*copy)(void *context, uint64_t destination, const void *staging,
                size_t length);
} linux_file_read_ops_t;

/* Returns bytes successfully committed to the guest. A short/EOF read stops
 * without an error. Backing-store and copy errors are reported through
 * *error_out; if earlier chunks were committed they remain counted, so callers
 * return the partial count and otherwise the negative errno. */
static inline uint64_t linux_file_read_chunks(
        const linux_file_read_ops_t *ops, void *context,
        uint64_t destination, uint64_t length,
        uint8_t *staging, size_t staging_size, int *error_out) {
    uint64_t total = 0;
    int error = 0;
    if (!error_out) return 0;
    if (!ops || !ops->read || !staging || !staging_size) {
        *error_out = LINUX_FILE_READ_EIO;
        return 0;
    }
    if (length && destination > UINT64_MAX - length) {
        *error_out = LINUX_FILE_READ_EFAULT;
        return 0;
    }
    while (total < length) {
        uint64_t remaining = length - total;
        size_t amount = remaining < (uint64_t)staging_size
            ? (size_t)remaining : staging_size;
        size_t received = 0;
        error = ops->read(context, total, staging, amount, &received);
        if (error) break;
        if (received > amount) {
            error = LINUX_FILE_READ_EIO;
            break;
        }
        if (!received) break;
        if (ops->copy) {
            error = ops->copy(context, destination + total, staging, received);
            if (error) break;
        }
        total += received;
        if (received < amount) break;
    }
    *error_out = error;
    return total;
}

#endif
