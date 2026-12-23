#ifndef OS_DESKTOP_SPLIT_TRANSACTION_H
#define OS_DESKTOP_SPLIT_TRANSACTION_H

#include <stdint.h>

/* Bound the time a slow client can delay desktop presentation. */
#define DESKTOP_SPLIT_HOLD_MS 100U
#define DESKTOP_SPLIT_REQUEST_MS 500U

typedef struct {
    uint64_t left, right, revision, first_revision;
    uint64_t deadline_ms;
    uint32_t split, ready;
    int active, holding;
} desktop_split_transaction_t;

static inline uint64_t desktop_split_deadline(uint64_t now, uint64_t delay) {
    return now > UINT64_MAX - delay ? UINT64_MAX : now + delay;
}

/* Keep the revision counter across cancellation to reject late configures. */
static inline void desktop_split_cancel(desktop_split_transaction_t *tx) {
    if (!tx) return;
    tx->active = tx->holding = 0;
    tx->ready = 0;
}

static inline int desktop_split_contains(const desktop_split_transaction_t *tx,
                                          uint64_t window) {
    return tx && tx->active && window && (window == tx->left || window == tx->right);
}

static inline uint64_t desktop_split_request(desktop_split_transaction_t *tx,
    uint64_t left, uint64_t right, uint32_t split, uint64_t now) {
    if (!tx || !left || !right || left == right || !split) return 0;
    if (!now) { desktop_split_cancel(tx); return 0; }
    int same_pair = tx->active && tx->left == left && tx->right == right;
    if (same_pair && tx->split == split) return tx->revision;
    if (!same_pair) desktop_split_cancel(tx);
    if (tx->revision == UINT64_MAX) { /* Never reuse a live configure revision. */
        desktop_split_cancel(tx);
        return 0;
    }
    ++tx->revision;
    if (!same_pair) tx->first_revision = tx->revision;
    tx->left = left; tx->right = right; tx->split = split;
    tx->ready = 0; tx->active = 1;
    if (!tx->holding) tx->deadline_ms = desktop_split_deadline(now, DESKTOP_SPLIT_REQUEST_MS);
    return tx->revision;
}

/* Called only after the acknowledged configure and its buffer are applied.
 * Return 1 when both latest commits can be presented together. */
static inline int desktop_split_commit(desktop_split_transaction_t *tx,
    uint64_t window, uint64_t revision, int size_matches, uint64_t now) {
    if (!desktop_split_contains(tx, window) || revision < tx->first_revision ||
        revision > tx->revision || !revision) return 0;
    if (!now || now >= tx->deadline_ms) { desktop_split_cancel(tx); return 0; }
    if (!tx->holding) {
        tx->holding = 1;
        tx->deadline_ms = desktop_split_deadline(now, DESKTOP_SPLIT_HOLD_MS);
    }
    if (size_matches && revision == tx->revision)
        tx->ready |= window == tx->left ? 1U : 2U;
    if (tx->ready != 3U) return 0;
    desktop_split_cancel(tx);
    return 1;
}

/* Return 1 if an expired hold needs a fresh frame. */
static inline int desktop_split_expire(desktop_split_transaction_t *tx, uint64_t now) {
    if (!tx || !tx->active || (now && now < tx->deadline_ms)) return 0;
    int held = tx->holding;
    desktop_split_cancel(tx);
    return held;
}

#endif
