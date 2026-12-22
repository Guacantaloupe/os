#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/src/syscall/linux_record_locks.h"

static linux_record_lock_t table[LINUX_RECORD_LOCK_CAPACITY];
static int device_a, device_b, owner_a, owner_b;

static linux_record_lock_t request(const void *owner, const void *device,
                                   int type, int64_t first, int64_t last) {
    return (linux_record_lock_t){ device, owner, 42, first, last, 123, type };
}

static void check_random_ranges(void) {
    unsigned char state[2][64] = {{0}};
    const void *owners[2] = { &owner_a, &owner_b };
    unsigned int random = 7;
    memset(table, 0, sizeof(table));
    for (unsigned int step = 0; step < 200; ++step) {
        random = random * 1664525U + 1013904223U;
        unsigned int owner = (random >> 8) & 1U;
        unsigned int first = (random >> 12) & 63U;
        unsigned int last = first + ((random >> 18) % (64U - first));
        int type = (int)((random >> 24) % 3U);
        linux_record_lock_t lock = request(owners[owner], &device_a, type, first, last);
        int conflict = 0;
        if (type != LINUX_RECORD_UNLOCK) {
            for (unsigned int p = first; p <= last; ++p) {
                unsigned int other = state[1U - owner][p];
                if (other && (other == 2 || type == LINUX_RECORD_WRITE)) conflict = 1;
            }
        }
        assert(linux_record_set(table, &lock) == (conflict ? -1 : 0));
        if (!conflict) for (unsigned int p = first; p <= last; ++p)
            state[owner][p] = type == LINUX_RECORD_UNLOCK ? 0 : (unsigned char)(type + 1);
        for (unsigned int p = 0; p < 64; ++p) {
            for (unsigned int o = 0; o < 2; ++o) {
                lock = request(owners[o], &device_a, LINUX_RECORD_WRITE, p, p);
                assert(linux_record_conflict(table, &lock, 0) == !!state[1U - o][p]);
            }
        }
    }
}

int main(void) {
    linux_record_lock_t a = request(&owner_a, &device_a, LINUX_RECORD_WRITE, 10, 99);
    linux_record_lock_t b = request(&owner_b, &device_a, LINUX_RECORD_READ, 20, 30);
    linux_record_lock_t found;
    assert(linux_record_set(table, &a) == 0);
    assert(linux_record_conflict(table, &b, &found) && found.first == 10);
    assert(linux_record_set(table, &b) == -1);
    b.device = &device_b;
    assert(linux_record_set(table, &b) == 0);
    b.device = &device_a;
    a = request(&owner_a, &device_a, LINUX_RECORD_UNLOCK, 20, 30);
    assert(linux_record_set(table, &a) == 0);
    assert(linux_record_set(table, &b) == 0);
    b.first = 19; b.last = 20;
    assert(linux_record_conflict(table, &b, 0));
    b.first = 31; b.last = 31;
    assert(linux_record_conflict(table, &b, 0));
    a = request(&owner_a, &device_a, LINUX_RECORD_READ, 10, 99);
    assert(linux_record_set(table, &a) == 0);
    assert(!linux_record_conflict(table, &b, 0));
    linux_record_drop(table, &owner_a, &device_a, 42);
    b.type = LINUX_RECORD_WRITE;
    assert(linux_record_set(table, &b) == 0);
    linux_record_drop(table, &owner_b, 0, 0);
    for (unsigned int i = 0; i < LINUX_RECORD_LOCK_CAPACITY; ++i) {
        table[i] = request(&owner_a, &device_a, LINUX_RECORD_READ, i * 2, i * 2);
    }
    a = request(&owner_a, &device_a, LINUX_RECORD_WRITE, 9000, 9001);
    assert(linux_record_set(table, &a) == -2);
    linux_record_drop(table, &owner_a, 0, 0);
    memset(table, 0, sizeof(table));
    check_random_ranges();
    puts("Linux POSIX record lock tests PASS");
    return 0;
}
