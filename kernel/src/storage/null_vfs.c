#include "null_vfs.h"

#include "vfs.h"

#include "../kprintf.h"
#include "../rng.h"
#include "../string.h"

static int null_open(void *mount_context, const char *path, uint32_t flags,
                     void **private_file) {
    (void)mount_context;
    (void)flags;
    if (!path || !private_file) return -1;
    if (strcmp(path, "/null") == 0)
        *private_file = (void *)1;
    else if (strcmp(path, "/udmabuf") == 0)
        *private_file = (void *)2;
    else if (strcmp(path, "/console") == 0)
        *private_file = (void *)3;
    else if (strcmp(path, "/urandom") == 0)
        *private_file = (void *)5;
    else if (strcmp(path, "/random") == 0)
        *private_file = (void *)6;
    else
        return -1;
    return 0;
}

static int null_read(void *private_file, void *buffer, size_t length,
                     size_t *bytes_read) {
    if (private_file == (void *)2) return -1;
    if ((!buffer && length) || !bytes_read) return -1;
    if (private_file == (void *)5 || private_file == (void *)6) {
        if (length && kernel_rng_bytes(buffer, length) != 0) return -1;
        *bytes_read = length;
        return 0;
    }
    *bytes_read = 0;
    return 0; /* EOF */
}

static int null_write(void *private_file, const void *buffer, size_t length,
                      size_t *bytes_written) {
    if (private_file == (void *)2) return -1;
    if ((!buffer && length) || !bytes_written) return -1;
    if (private_file == (void *)3) kconsole_write(buffer, length);
    *bytes_written = length; /* discard data while reporting full completion */
    return 0;
}

static int null_seek(void *private_file, uint64_t offset) {
    (void)private_file;
    (void)offset;
    return -1; /* character device: not seekable */
}

static int null_close(void *private_file) {
    return private_file == (void *)1 || private_file == (void *)2 ||
           private_file == (void *)3 || private_file == (void *)5 ||
           private_file == (void *)6 ? 0 : -1;
}

static int null_stat(void *mount_context, const char *path,
                     vfs_node_info_t *info) {
    (void)mount_context;
    if (!path || !info) return -1;
    memset(info, 0, sizeof(*info));
    if (strcmp(path, "/") == 0) {
        info->inode = 1;
        info->mode = 0040000U | 0555U;
        info->flags = VFS_NODE_DIRECTORY;
        return 0;
    }
    if (strcmp(path, "/null") == 0) {
        info->inode = 2;
        info->mode = 0020000U | 0666U;
        info->flags = VFS_NODE_CHARACTER;
        return 0;
    }
    if (strcmp(path, "/udmabuf") == 0) {
        /* The Linux ABI gives this node UDMABUF_CREATE semantics; the native
         * null filesystem only needs to expose a stable character-device
         * identity and open/close lifetime. */
        info->inode = 3;
        info->mode = 0020000U | 0666U;
        info->flags = VFS_NODE_CHARACTER;
        return 0;
    }
    if (strcmp(path, "/console") == 0) {
        /* Transferable console endpoint for Linux stdio SCM_RIGHTS. Reads
         * currently return EOF; writes reach the kernel console. */
        info->inode = 4;
        info->mode = 0020000U | 0620U;
        info->flags = VFS_NODE_CHARACTER;
        return 0;
    }
    if (strcmp(path, "/urandom") == 0 || strcmp(path, "/random") == 0) {
        /* Linux runtimes and OpenSSL/BoringSSL open /dev/urandom (or
         * /dev/random) even when the getrandom syscall is available. */
        info->inode = strcmp(path, "/urandom") == 0 ? 5 : 6;
        info->mode = 0020000U | 0666U;
        info->flags = VFS_NODE_CHARACTER;
        return 0;
    }
    return -1;
}

static int null_fstat(void *private_file, vfs_node_info_t *info) {
    if (!info || (private_file != (void *)1 && private_file != (void *)2 &&
                  private_file != (void *)3 && private_file != (void *)5 &&
                  private_file != (void *)6))
        return -1;
    memset(info, 0, sizeof(*info));
    info->inode = private_file == (void *)6 ? 6 :
                  private_file == (void *)5 ? 5 :
                  private_file == (void *)3 ? 4 :
                  private_file == (void *)2 ? 3 : 2;
    info->mode = 0020000U | (private_file == (void *)3 ? 0620U : 0666U);
    info->flags = VFS_NODE_CHARACTER;
    return 0;
}

static const vfs_backend_t null_backend = {
    .open = null_open,
    .read = null_read,
    .write = null_write,
    .seek = null_seek,
    .close = null_close,
    .stat = null_stat,
    .fstat = null_fstat,
};

int null_vfs_mount(void) {
    return vfs_mount("/dev", &null_backend, 0);
}
