#include "session_lock.h"
#include "driver_compat_sha256.h"

#include <string.h>

static void clear_secret(void *buffer, size_t length) {
    volatile uint8_t *bytes = buffer;
    while (length--) *bytes++ = 0;
}

static int equal_secret(const uint8_t *a, const uint8_t *b, size_t length) {
    uint8_t difference = 0;
    for (size_t i = 0; i < length; ++i) difference |= a[i] ^ b[i];
    return difference == 0;
}

/* Passwords are bounded to the SHA-256 block size by the caller. */
static int hmac_sha256(const uint8_t *key, size_t key_length,
                       const uint8_t *message, size_t message_length,
                       uint8_t output[32]) {
    uint8_t inner[96], outer[96], digest[32];
    if (key_length > 64 || message_length > 32) return -1;
    memset(inner, 0x36, 64);
    memset(outer, 0x5c, 64);
    for (size_t i = 0; i < key_length; ++i) {
        inner[i] ^= key[i];
        outer[i] ^= key[i];
    }
    memcpy(inner + 64, message, message_length);
    int result = driver_compat_sha256_digest(inner, 64 + message_length, digest);
    if (!result) {
        memcpy(outer + 64, digest, sizeof(digest));
        result = driver_compat_sha256_digest(outer, sizeof(outer), output);
    }
    clear_secret(inner, sizeof(inner));
    clear_secret(outer, sizeof(outer));
    clear_secret(digest, sizeof(digest));
    return result;
}

int session_lock_derive(const uint8_t *password, size_t password_length,
                        const uint8_t *salt, size_t salt_length,
                        uint32_t iterations, uint8_t output[32]) {
    uint8_t block[SESSION_LOCK_SALT_SIZE + 4], u[32], result[32];
    if (!password || !salt || !output || password_length > 64 ||
        salt_length > SESSION_LOCK_SALT_SIZE || !iterations) return -1;
    memcpy(block, salt, salt_length);
    block[salt_length] = 0;
    block[salt_length + 1] = 0;
    block[salt_length + 2] = 0;
    block[salt_length + 3] = 1;
    int rc = hmac_sha256(password, password_length, block, salt_length + 4, u);
    if (!rc) {
        memcpy(result, u, sizeof(result));
        for (uint32_t i = 1; i < iterations; ++i) {
            rc = hmac_sha256(password, password_length, u, sizeof(u), u);
            if (rc) break;
            for (size_t j = 0; j < sizeof(result); ++j) result[j] ^= u[j];
        }
    }
    if (!rc) memcpy(output, result, sizeof(result));
    clear_secret(block, sizeof(block));
    clear_secret(u, sizeof(u));
    clear_secret(result, sizeof(result));
    return rc;
}

static void clear_entry(session_lock_t *lock) {
    clear_secret(lock->entry, sizeof(lock->entry));
    lock->length = 0;
}

static void clear_pending(session_lock_t *lock) {
    clear_secret(lock->pending, sizeof(lock->pending));
    lock->pending_length = 0;
}

static void clear_new_credential(session_lock_t *lock) {
    clear_secret(lock->new_salt, sizeof(lock->new_salt));
    clear_secret(lock->new_digest, sizeof(lock->new_digest));
}

void session_lock_begin(session_lock_t *lock) {
    if (!lock || lock->mode != SESSION_LOCK_OPEN) return;
    clear_entry(lock);
    clear_pending(lock);
    lock->message = SESSION_LOCK_MESSAGE_NONE;
    lock->mode = lock->configured ? SESSION_LOCK_LOCKED : SESSION_LOCK_SET_PASSWORD;
}

int session_lock_begin_change(session_lock_t *lock) {
    if (!lock || !lock->configured || lock->mode != SESSION_LOCK_OPEN) return 0;
    clear_entry(lock);
    clear_pending(lock);
    clear_new_credential(lock);
    lock->changing = 1;
    lock->mode = SESSION_LOCK_VERIFY_PASSWORD;
    lock->message = SESSION_LOCK_MESSAGE_NONE;
    return 1;
}

void session_lock_change_stored(session_lock_t *lock, int success) {
    if (!lock || !lock->changing || lock->mode != SESSION_LOCK_SAVE_PASSWORD) return;
    if (success) {
        memcpy(lock->salt, lock->new_salt, sizeof(lock->salt));
        memcpy(lock->digest, lock->new_digest, sizeof(lock->digest));
        lock->changing = 0;
        lock->mode = SESSION_LOCK_OPEN;
        lock->message = SESSION_LOCK_MESSAGE_NONE;
    } else {
        lock->mode = SESSION_LOCK_SET_PASSWORD;
        lock->message = SESSION_LOCK_MESSAGE_STORE_FAILED;
    }
    clear_new_credential(lock);
}

void session_lock_type(session_lock_t *lock, char character) {
    if (!lock || lock->mode == SESSION_LOCK_OPEN || character < 32 ||
        character > 126 || lock->length >= sizeof(lock->entry)) return;
    lock->entry[lock->length++] = (uint8_t)character;
}

void session_lock_backspace(session_lock_t *lock) {
    if (!lock || lock->mode == SESSION_LOCK_OPEN || !lock->length) return;
    lock->entry[--lock->length] = 0;
}

void session_lock_cancel_setup(session_lock_t *lock) {
    if (!lock) return;
    if (lock->changing) {
        clear_entry(lock);
        clear_pending(lock);
        clear_new_credential(lock);
        lock->changing = 0;
        lock->mode = SESSION_LOCK_OPEN;
        lock->message = SESSION_LOCK_MESSAGE_NONE;
        return;
    }
    if (lock->configured ||
        (lock->mode != SESSION_LOCK_SET_PASSWORD &&
         lock->mode != SESSION_LOCK_CONFIRM_PASSWORD)) return;
    clear_entry(lock);
    clear_pending(lock);
    lock->mode = SESSION_LOCK_OPEN;
    lock->message = SESSION_LOCK_MESSAGE_NONE;
}

void session_lock_setup_failed(session_lock_t *lock) {
    if (!lock) return;
    clear_secret(lock, sizeof(*lock));
    lock->mode = SESSION_LOCK_SET_PASSWORD;
    lock->message = SESSION_LOCK_MESSAGE_STORE_FAILED;
}

int session_lock_submit(session_lock_t *lock, uint32_t now_ms,
                        session_lock_random_fn random_bytes) {
    uint8_t salt[SESSION_LOCK_SALT_SIZE], digest[SESSION_LOCK_DIGEST_SIZE];
    if (!lock || lock->mode == SESSION_LOCK_OPEN) return 0;
    if (lock->mode == SESSION_LOCK_SET_PASSWORD) {
        if (lock->length < SESSION_LOCK_PASSWORD_MIN) {
            clear_entry(lock);
            lock->message = SESSION_LOCK_MESSAGE_TOO_SHORT;
            return 0;
        }
        memcpy(lock->pending, lock->entry, lock->length);
        lock->pending_length = lock->length;
        clear_entry(lock);
        lock->mode = SESSION_LOCK_CONFIRM_PASSWORD;
        lock->message = SESSION_LOCK_MESSAGE_NONE;
        return 0;
    }
    if (lock->mode == SESSION_LOCK_CONFIRM_PASSWORD) {
        int matches = lock->length == lock->pending_length &&
            equal_secret(lock->entry, lock->pending, lock->length);
        clear_entry(lock);
        if (!matches) {
            clear_pending(lock);
            lock->mode = SESSION_LOCK_SET_PASSWORD;
            lock->message = SESSION_LOCK_MESSAGE_MISMATCH;
            return 0;
        }
        if (!random_bytes || random_bytes(salt, sizeof(salt)) != 0 ||
            session_lock_derive(lock->pending, lock->pending_length, salt,
                                sizeof(salt), SESSION_LOCK_ITERATIONS, digest)) {
            clear_secret(salt, sizeof(salt));
            clear_secret(digest, sizeof(digest));
            clear_pending(lock);
            lock->mode = SESSION_LOCK_SET_PASSWORD;
            lock->message = SESSION_LOCK_MESSAGE_RANDOM_FAILED;
            return 0;
        }
        if (lock->changing) {
            memcpy(lock->new_salt, salt, sizeof(salt));
            memcpy(lock->new_digest, digest, sizeof(digest));
        } else {
            memcpy(lock->salt, salt, sizeof(salt));
            memcpy(lock->digest, digest, sizeof(digest));
        }
        clear_secret(salt, sizeof(salt));
        clear_secret(digest, sizeof(digest));
        clear_pending(lock);
        lock->configured = 1;
        lock->mode = lock->changing ? SESSION_LOCK_SAVE_PASSWORD : SESSION_LOCK_LOCKED;
        lock->message = SESSION_LOCK_MESSAGE_NONE;
        return 0;
    }
    if ((lock->mode != SESSION_LOCK_LOCKED &&
         lock->mode != SESSION_LOCK_VERIFY_PASSWORD) || !lock->configured) return 0;
    if (lock->failures && (int32_t)(now_ms - lock->retry_at_ms) < 0) {
        clear_entry(lock);
        lock->message = SESSION_LOCK_MESSAGE_WAIT;
        return 0;
    }
    int matches = lock->length >= SESSION_LOCK_PASSWORD_MIN &&
        session_lock_derive(lock->entry, lock->length, lock->salt,
                            sizeof(lock->salt), SESSION_LOCK_ITERATIONS, digest) == 0 &&
        equal_secret(digest, lock->digest, sizeof(digest));
    clear_secret(digest, sizeof(digest));
    clear_entry(lock);
    if (matches) {
        if (lock->mode == SESSION_LOCK_VERIFY_PASSWORD) {
            lock->mode = SESSION_LOCK_SET_PASSWORD;
            lock->message = SESSION_LOCK_MESSAGE_NONE;
            lock->failures = 0;
            lock->retry_at_ms = 0;
            return 0;
        }
        lock->mode = SESSION_LOCK_OPEN;
        lock->message = SESSION_LOCK_MESSAGE_NONE;
        lock->failures = 0;
        lock->retry_at_ms = 0;
        return 1;
    }
    if (lock->failures < 6U) ++lock->failures;
    uint32_t delay = 1000U << (lock->failures - 1U);
    if (delay > 30000U) delay = 30000U;
    lock->retry_at_ms = now_ms + delay;
    lock->message = SESSION_LOCK_MESSAGE_INCORRECT;
    return 0;
}
