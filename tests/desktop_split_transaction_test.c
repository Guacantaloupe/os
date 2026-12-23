#include <assert.h>
#include <stdio.h>
#include "../kernel/user/desktop_split_transaction.h"

int main(void) {
    desktop_split_transaction_t tx = {0};
    assert(!desktop_split_request(&tx, 1, 1, 50, 100));
    uint64_t a = desktop_split_request(&tx, 1, 2, 50, 100);
    assert(a && !tx.holding);
    assert(!desktop_split_commit(&tx, 1, a, 1, 120) && tx.holding);
    uint64_t b = desktop_split_request(&tx, 1, 2, 60, 130);
    assert(b != a && tx.holding && tx.deadline_ms == 220);
    assert(!desktop_split_commit(&tx, 2, a, 1, 140) && !tx.ready);
    assert(!desktop_split_commit(&tx, 2, b, 0, 145) && !tx.ready);
    assert(!desktop_split_commit(&tx, 2, b, 1, 150) && tx.ready == 2);
    assert(!desktop_split_commit(&tx, 2, b, 1, 155) && tx.ready == 2);
    assert(desktop_split_commit(&tx, 1, b, 1, 160) && !tx.active && !tx.holding);
    uint64_t c = desktop_split_request(&tx, 3, 4, 70, 200);
    assert(c > b && !desktop_split_commit(&tx, 1, a, 1, 210) && !tx.holding);
    assert(!desktop_split_commit(&tx, 3, c, 1, 220) && tx.holding);
    assert(!desktop_split_expire(&tx, 319));
    assert(desktop_split_expire(&tx, 320) && !tx.active);
    assert(!desktop_split_commit(&tx, 4, c, 1, 321));
    uint64_t d = desktop_split_request(&tx, 5, 6, 80, 400);
    assert(d > c && !desktop_split_expire(&tx, 900) && !tx.active);
    assert(desktop_split_deadline(UINT64_MAX - 1, 100) == UINT64_MAX);
    assert(!desktop_split_request(&tx, 1, 2, 50, 0));
    uint64_t e = desktop_split_request(&tx, 1, 2, 50, 1000);
    assert(!desktop_split_commit(&tx, 1, e, 1, 1010) && tx.holding);
    assert(desktop_split_expire(&tx, 0) && !tx.active);
    tx.revision = UINT64_MAX;
    assert(!desktop_split_request(&tx, 1, 2, 50, 900) && !tx.active);
    puts("Desktop split transaction tests PASS");
    return 0;
}
