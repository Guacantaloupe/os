#include <libmount/libmount.h>

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct libmnt_fs {
    char *source;
    char *target;
    char *fstype;
    char *options;
    char *root;
};

struct libmnt_table {
    struct libmnt_fs *entries;
    size_t count;
    size_t capacity;
};

struct libmnt_iter {
    int direction;
    size_t index;
    int started;
};

enum parse_format {
    PARSE_MOUNTINFO = 0,
    PARSE_FSTAB
};

static char *dup_string(const char *value)
{
    if (!value)
        value = "";
    const size_t length = strlen(value);
    char *copy = malloc(length + 1);
    if (!copy)
        return NULL;
    memcpy(copy, value, length + 1);
    return copy;
}

static void unescape_octal(char *value)
{
    char *read = value;
    char *write = value;
    while (*read) {
        if (*read == '\\' &&
            read[1] >= '0' && read[1] <= '7' &&
            read[2] >= '0' && read[2] <= '7' &&
            read[3] >= '0' && read[3] <= '7') {
            const int decoded = (read[1] - '0') * 64 +
                (read[2] - '0') * 8 + (read[3] - '0');
            *write++ = (char)decoded;
            read += 4;
        } else {
            *write++ = *read++;
        }
    }
    *write = '\0';
}

static size_t split_fields(char *line, char **fields, size_t max_fields)
{
    size_t count = 0;
    char *cursor = line;
    while (*cursor) {
        while (*cursor == ' ' || *cursor == '\t' ||
               *cursor == '\n' || *cursor == '\r')
            ++cursor;
        if (!*cursor)
            break;
        if (count == max_fields)
            break;
        fields[count++] = cursor;
        while (*cursor && *cursor != ' ' && *cursor != '\t' &&
               *cursor != '\n' && *cursor != '\r')
            ++cursor;
        if (*cursor)
            *cursor++ = '\0';
    }
    return count;
}

static char *take_field(const char *value)
{
    char *copy = dup_string(value);
    if (copy)
        unescape_octal(copy);
    return copy;
}

static void free_fs(struct libmnt_fs *fs)
{
    free(fs->source);
    free(fs->target);
    free(fs->fstype);
    free(fs->options);
    free(fs->root);
    memset(fs, 0, sizeof(*fs));
}

static int take_entry(struct libmnt_fs *entry,
                      const char *source, const char *target,
                      const char *fstype, const char *options,
                      const char *root)
{
    entry->source = take_field(source);
    entry->target = take_field(target);
    entry->fstype = take_field(fstype);
    entry->options = take_field(options);
    entry->root = take_field(root);
    if (!entry->source || !entry->target || !entry->fstype ||
        !entry->options || !entry->root) {
        free_fs(entry);
        return -1;
    }
    return 0;
}

static int parse_mountinfo_line(char *line, struct libmnt_fs *entry)
{
    char *fields[64];
    const size_t count = split_fields(line, fields, 64);
    if (count < 7)
        return -1;
    size_t separator = count;
    for (size_t i = 6; i < count; ++i) {
        if (strcmp(fields[i], "-") == 0) {
            separator = i;
            break;
        }
    }
    if (separator == count || separator + 2 >= count)
        return -1;
    return take_entry(entry, fields[separator + 2], fields[4],
                      fields[separator + 1], fields[5], fields[3]);
}

static int parse_fstab_line(char *line, struct libmnt_fs *entry)
{
    char *fields[8];
    const size_t count = split_fields(line, fields, 8);
    if (count < 3)
        return -1;
    return take_entry(entry, fields[0], fields[1], fields[2],
                      count > 3 ? fields[3] : "", "/");
}

static void clear_table(struct libmnt_table *table)
{
    for (size_t i = 0; i < table->count; ++i)
        free_fs(&table->entries[i]);
    table->count = 0;
}

static int append_entry(struct libmnt_table *table, struct libmnt_fs entry)
{
    if (table->count == table->capacity) {
        const size_t new_capacity =
            table->capacity ? table->capacity * 2 : 16;
        struct libmnt_fs *entries =
            realloc(table->entries, new_capacity * sizeof(*entries));
        if (!entries)
            return -1;
        table->entries = entries;
        table->capacity = new_capacity;
    }
    table->entries[table->count++] = entry;
    return 0;
}

static int parse_file(struct libmnt_table *table, const char *path,
                      enum parse_format format)
{
    FILE *file = fopen(path, "r");
    if (!file)
        return -1;
    char line[16384];
    int result = 0;
    while (fgets(line, sizeof(line), file)) {
        const char *cursor = line;
        while (*cursor == ' ' || *cursor == '\t')
            ++cursor;
        if (*cursor == '\0' || *cursor == '\n' || *cursor == '\r' ||
            *cursor == '#')
            continue;
        struct libmnt_fs entry = {0};
        const int parsed = format == PARSE_MOUNTINFO
            ? parse_mountinfo_line(line, &entry)
            : parse_fstab_line(line, &entry);
        if (parsed != 0)
            continue;
        if (append_entry(table, entry) != 0) {
            free_fs(&entry);
            result = -1;
            break;
        }
    }
    fclose(file);
    return result;
}

struct libmnt_table *mnt_new_table(void)
{
    return calloc(1, sizeof(struct libmnt_table));
}

void mnt_free_table(struct libmnt_table *table)
{
    if (!table)
        return;
    clear_table(table);
    free(table->entries);
    free(table);
}

int mnt_table_parse_mtab(struct libmnt_table *table, const char *filename)
{
    if (!table)
        return -1;
    clear_table(table);
    if (!filename) {
        if (parse_file(table, "/proc/self/mountinfo", PARSE_MOUNTINFO) == 0 &&
            table->count > 0)
            return 0;
        clear_table(table);
        return parse_file(table, "/proc/mounts", PARSE_FSTAB);
    }
    const enum parse_format format =
        strstr(filename, "mountinfo") ? PARSE_MOUNTINFO : PARSE_FSTAB;
    return parse_file(table, filename, format);
}

int mnt_table_parse_fstab(struct libmnt_table *table, const char *filename)
{
    if (!table)
        return -1;
    clear_table(table);
    return parse_file(table, filename ? filename : "/etc/fstab", PARSE_FSTAB);
}

struct libmnt_iter *mnt_new_iter(int direction)
{
    struct libmnt_iter *iter = calloc(1, sizeof(struct libmnt_iter));
    if (!iter)
        return NULL;
    iter->direction = direction;
    return iter;
}

void mnt_free_iter(struct libmnt_iter *iter)
{
    free(iter);
}

int mnt_table_next_fs(struct libmnt_table *table, struct libmnt_iter *iter,
                      struct libmnt_fs **fs)
{
    if (!table || !iter || !fs)
        return -1;
    if (iter->direction == MNT_ITER_BACKWARD) {
        if (!iter->started) {
            if (table->count == 0)
                return 1;
            iter->index = table->count - 1;
            iter->started = 1;
        } else if (iter->index == 0) {
            return 1;
        } else {
            --iter->index;
        }
        *fs = &table->entries[iter->index];
        return 0;
    }
    if (!iter->started) {
        iter->index = 0;
        iter->started = 1;
    }
    if (iter->index >= table->count)
        return 1;
    *fs = &table->entries[iter->index++];
    return 0;
}

struct libmnt_fs *mnt_table_find_mountpoint(struct libmnt_table *table,
                                            const char *path, int direction)
{
    if (!table || !path)
        return NULL;
    struct libmnt_fs *best = NULL;
    size_t best_length = 0;
    for (size_t i = 0; i < table->count; ++i) {
        const size_t index = direction == MNT_ITER_BACKWARD
            ? table->count - 1 - i : i;
        struct libmnt_fs *entry = &table->entries[index];
        if (!entry->target)
            continue;
        const size_t length = strlen(entry->target);
        if (length == 0 || length > strlen(path))
            continue;
        if (strncmp(path, entry->target, length) != 0)
            continue;
        const char next = path[length];
        if (next != '\0' && next != '/' &&
            entry->target[length - 1] != '/')
            continue;
        if (length > best_length) {
            best = entry;
            best_length = length;
        }
    }
    return best;
}

const char *mnt_fs_get_target(struct libmnt_fs *fs)
{
    return fs && fs->target ? fs->target : "";
}

const char *mnt_fs_get_source(struct libmnt_fs *fs)
{
    return fs && fs->source ? fs->source : "";
}

const char *mnt_fs_get_srcpath(struct libmnt_fs *fs)
{
    return mnt_fs_get_source(fs);
}

const char *mnt_fs_get_root(struct libmnt_fs *fs)
{
    return fs && fs->root ? fs->root : "";
}

const char *mnt_fs_get_fstype(struct libmnt_fs *fs)
{
    if (!fs)
        return NULL;
    return fs->fstype ? fs->fstype : "";
}

const char *mnt_fs_get_options(struct libmnt_fs *fs)
{
    return fs && fs->options ? fs->options : "";
}

static int fs_type_in_list(const char *fstype, const char *const *list,
                           size_t count)
{
    if (!fstype)
        return 0;
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(fstype, list[i]) == 0)
            return 1;
    }
    return 0;
}

int mnt_fs_is_netfs(struct libmnt_fs *fs)
{
    static const char *const netfs_list[] = {
        "cifs", "smb3", "smbfs", "nfs", "nfs3", "nfs4", "afs", "ncpfs",
        "fuse.curlftpfs", "fuse.sshfs", "9p"
    };
    if (!fs)
        return 0;
    return fs_type_in_list(mnt_fs_get_fstype(fs), netfs_list,
                           sizeof(netfs_list) / sizeof(netfs_list[0]));
}

int mnt_fs_is_pseudofs(struct libmnt_fs *fs)
{
    static const char *const pseudofs_list[] = {
        "anon_inodefs", "apparmorfs", "autofs", "bdev", "binder",
        "binfmt_misc", "bpf", "cgroup", "cgroup2", "configfs", "cpuset",
        "debugfs", "devfs", "devpts", "devtmpfs", "dlmfs", "dmabuf", "drm",
        "efivarfs", "fuse", "fuse.archivemount", "fuse.avfsd", "fuse.dumpfs",
        "fuse.encfs", "fuse.gvfs-fuse-daemon", "fuse.gvfsd-fuse",
        "fuse.kio-fuse", "fuse.lxcfs", "fuse.portal", "fuse.rofiles-fuse",
        "fuse.vmware-vmblock", "fuse.xwmfs", "fusectl", "hugetlbfs",
        "ipathfs", "mqueue", "nfsd", "none", "nsfs", "overlay", "pidfs",
        "pipefs", "proc", "pstore", "ramfs", "resctrl", "rootfs",
        "rpc_pipefs", "securityfs", "selinuxfs", "smackfs", "sockfs", "spufs",
        "sysfs", "tmpfs", "tracefs", "vboxsf", "virtiofs"
    };
    if (!fs)
        return 0;
    return fs_type_in_list(mnt_fs_get_fstype(fs), pseudofs_list,
                           sizeof(pseudofs_list) / sizeof(pseudofs_list[0]));
}
