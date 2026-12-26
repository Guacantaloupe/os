#ifndef KERNEL_SYSCALL_LINUX_FILE_WRITE_H
#define KERNEL_SYSCALL_LINUX_FILE_WRITE_H

#include <stddef.h>
#include <stdint.h>

/* Linux MAX_RW_COUNT. Regular-file write/pwrite requests may be this large;
 * the bounded staging loop below still allocates by the 64 KiB chunk, not by
 * request size. Sockets, console writes, readv/writev and getdents keep the
 * older 64 KiB policy. */
#define LINUX_FILE_WRITE_MAX 0x7ffff000ULL

/* Values used by the pure chunk loop; callers map them to Linux errno. */
#define LINUX_FILE_WRITE_EIO 5
#define LINUX_FILE_WRITE_EFAULT 14

/* A regular-file write is performed through a bounded staging buffer. The
 * callbacks keep the pure copy/write/partial-transfer policy testable on a
 * host while the syscall layer supplies guest copies, VFS locking, pwrite
 * positioning and console writes. All callbacks return 0 or a positive errno.
 *
 * The copy callback runs before the write callback so the syscall never holds
 * the VFS lock while copying guest memory. A short write stops the operation
 * and is returned as the number of bytes written; earlier chunks remain
 * committed. */
typedef struct {
    /* Copy the next source window into staging. */
    int (*copy)(void *context, uint64_t source, void *staging, size_t length);
    /* Write the staged window at the logical byte offset consumed. */
    int (*write)(void *context, uint64_t consumed, const void *staging,
                 size_t length, size_t *written);
} linux_file_write_ops_t;

/* Returns bytes successfully written. A copy error is reported as EFAULT and a
 * backing-store or oversize-write error as EIO. A short write without an error
 * stops without setting *error_out; callers retain their existing mapping for
 * a zero-byte write. If earlier chunks were written they remain counted, so
 * callers return the partial count and otherwise the negative errno. */
static inline uint64_t linux_file_write_chunks(
        const linux_file_write_ops_t *ops, void *context,
        uint64_t source, uint64_t length,
        uint8_t *staging, size_t staging_size, int *error_out) {
    uint64_t total = 0;
    int error = 0;
    if (!error_out) return 0;
    if (!ops || !ops->copy || !ops->write || !staging || !staging_size) {
        *error_out = LINUX_FILE_WRITE_EIO;
        return 0;
    }
    if (length && source > UINT64_MAX - length) {
        *error_out = LINUX_FILE_WRITE_EFAULT;
        return 0;
    }
    while (total < length) {
        uint64_t remaining = length - total;
        size_t amount = remaining < (uint64_t)staging_size
            ? (size_t)remaining : staging_size;
        error = ops->copy(context, source + total, staging, amount);
        if (error) break;
        size_t written = 0;
        error = ops->write(context, total, staging, amount, &written);
        if (error) break;
        if (written > amount) {
            error = LINUX_FILE_WRITE_EIO;
            break;
        }
        total += written;
        if (!written || written < amount) break;
    }
    *error_out = error;
    return total;
}

#endif
