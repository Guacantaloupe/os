#ifndef OS_LINUX_RECORD_LOCKS_H
#define OS_LINUX_RECORD_LOCKS_H

#include <stdint.h>

/* POSIX process-owned advisory locks. The caller serializes all operations. */
#define LINUX_RECORD_LOCK_CAPACITY 2048U
enum { LINUX_RECORD_READ = 0, LINUX_RECORD_WRITE = 1, LINUX_RECORD_UNLOCK = 2 };

typedef struct {
    const void *device;
    const void *owner;
    uint64_t inode;
    int64_t first, last; /* inclusive, INT64_MAX denotes end of file */
    int32_t pid;
    int16_t type;
} linux_record_lock_t;

static int linux_record_same_file(const linux_record_lock_t *a,
                                  const linux_record_lock_t *b) {
    return a->device == b->device && a->inode == b->inode;
}

static int linux_record_overlap(const linux_record_lock_t *a,
                                const linux_record_lock_t *b) {
    return a->first <= b->last && b->first <= a->last;
}

static int linux_record_conflict(const linux_record_lock_t *table,
                                 const linux_record_lock_t *request,
                                 linux_record_lock_t *found) {
    for (unsigned int i = 0; i < LINUX_RECORD_LOCK_CAPACITY; ++i) {
        const linux_record_lock_t *entry = &table[i];
        if (!entry->owner || entry->owner == request->owner ||
            !linux_record_same_file(entry, request) ||
            !linux_record_overlap(entry, request) ||
            (entry->type == LINUX_RECORD_READ && request->type == LINUX_RECORD_READ))
            continue;
        if (found) *found = *entry;
        return 1;
    }
    return 0;
}

/* Return -1 on conflict, -2 on capacity exhaustion. Changes are atomic on error. */
static int linux_record_set(linux_record_lock_t *table,
                            const linux_record_lock_t *request) {
    if (request->type != LINUX_RECORD_UNLOCK &&
        linux_record_conflict(table, request, 0)) return -1;
    unsigned int needed = request->type != LINUX_RECORD_UNLOCK;
    unsigned int available = 0;
    for (unsigned int i = 0; i < LINUX_RECORD_LOCK_CAPACITY; ++i) {
        const linux_record_lock_t *entry = &table[i];
        if (!entry->owner) { ++available; continue; }
        if (entry->owner != request->owner ||
            !linux_record_same_file(entry, request) ||
            !linux_record_overlap(entry, request)) continue;
        if (entry->first < request->first && entry->last > request->last) ++needed;
        if (entry->first >= request->first && entry->last <= request->last) ++available;
    }
    if (available < needed) return -2;

    /* Trim or split this owner's existing ranges before inserting the new one. */
    for (unsigned int i = 0; i < LINUX_RECORD_LOCK_CAPACITY; ++i) {
        linux_record_lock_t *entry = &table[i];
        if (entry->owner != request->owner ||
            !linux_record_same_file(entry, request) ||
            !linux_record_overlap(entry, request)) continue;
        int left = entry->first < request->first;
        int right = entry->last > request->last;
        if (left && right) {
            unsigned int slot = 0;
            while (slot < LINUX_RECORD_LOCK_CAPACITY && table[slot].owner) ++slot;
            if (slot == LINUX_RECORD_LOCK_CAPACITY) return -2;
            table[slot] = *entry;
            table[slot].first = request->last + 1;
            entry->last = request->first - 1;
        } else if (left) entry->last = request->first - 1;
        else if (right) entry->first = request->last + 1;
        else entry->owner = 0;
    }
    if (request->type == LINUX_RECORD_UNLOCK) return 0;
    for (unsigned int i = 0; i < LINUX_RECORD_LOCK_CAPACITY; ++i) {
        if (!table[i].owner) { table[i] = *request; return 0; }
    }
    return -2;
}

static void linux_record_drop(linux_record_lock_t *table, const void *owner,
                              const void *device, uint64_t inode) {
    for (unsigned int i = 0; i < LINUX_RECORD_LOCK_CAPACITY; ++i) {
        linux_record_lock_t *entry = &table[i];
        if (entry->owner == owner && (!device ||
            (entry->device == device && entry->inode == inode))) entry->owner = 0;
    }
}

#endif
