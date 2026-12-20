#ifndef LIBMOUNT_LIBMOUNT_H
#define LIBMOUNT_LIBMOUNT_H

/*
 * Minimal libmount compatibility subset for the OS Linux ABI.
 *
 * This header intentionally exposes only the mount-table interface needed by
 * KDE Framework components. It is not a drop-in replacement for util-linux
 * libmount; unsupported functions are absent so their users fail at build
 * time rather than silently misbehaving.
 */

#ifdef __cplusplus
extern "C" {
#endif

#define LIBMOUNT_VERSION "2.39.0"
#define LIBMOUNT_MAJOR_VERSION 2
#define LIBMOUNT_MINOR_VERSION 39
#define LIBMOUNT_PATCH_VERSION 0

enum {
    MNT_ITER_FORWARD = 0,
    MNT_ITER_BACKWARD
};

struct libmnt_table;
struct libmnt_fs;
struct libmnt_iter;

struct libmnt_table *mnt_new_table(void);
void mnt_free_table(struct libmnt_table *tb);
int mnt_table_parse_mtab(struct libmnt_table *tb, const char *filename);
int mnt_table_parse_fstab(struct libmnt_table *tb, const char *filename);
struct libmnt_fs *mnt_table_find_mountpoint(struct libmnt_table *tb,
                                           const char *path,
                                           int direction);

struct libmnt_iter *mnt_new_iter(int direction);
void mnt_free_iter(struct libmnt_iter *itr);
int mnt_table_next_fs(struct libmnt_table *tb, struct libmnt_iter *itr,
                      struct libmnt_fs **fs);

const char *mnt_fs_get_target(struct libmnt_fs *fs);
const char *mnt_fs_get_source(struct libmnt_fs *fs);
const char *mnt_fs_get_srcpath(struct libmnt_fs *fs);
const char *mnt_fs_get_root(struct libmnt_fs *fs);
const char *mnt_fs_get_fstype(struct libmnt_fs *fs);
const char *mnt_fs_get_options(struct libmnt_fs *fs);
int mnt_fs_is_netfs(struct libmnt_fs *fs);
int mnt_fs_is_pseudofs(struct libmnt_fs *fs);

#ifdef __cplusplus
}
#endif

#endif /* LIBMOUNT_LIBMOUNT_H */
