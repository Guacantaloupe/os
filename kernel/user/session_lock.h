#ifndef OS_SESSION_LOCK_H
#define OS_SESSION_LOCK_H

#include <stddef.h>
#include <stdint.h>

#define SESSION_LOCK_PASSWORD_MAX 64U
#define SESSION_LOCK_PASSWORD_MIN 8U
#define SESSION_LOCK_SALT_SIZE 16U
#define SESSION_LOCK_DIGEST_SIZE 32U
#define SESSION_LOCK_ITERATIONS 600000U

typedef enum {
    SESSION_LOCK_OPEN,
    SESSION_LOCK_SET_PASSWORD,
    SESSION_LOCK_CONFIRM_PASSWORD,
    SESSION_LOCK_LOCKED,
    SESSION_LOCK_ERROR,
    SESSION_LOCK_VERIFY_PASSWORD,
    SESSION_LOCK_SAVE_PASSWORD,
} session_lock_mode_t;

typedef enum {
    SESSION_LOCK_MESSAGE_NONE,
    SESSION_LOCK_MESSAGE_TOO_SHORT,
    SESSION_LOCK_MESSAGE_MISMATCH,
    SESSION_LOCK_MESSAGE_RANDOM_FAILED,
    SESSION_LOCK_MESSAGE_INCORRECT,
    SESSION_LOCK_MESSAGE_WAIT,
    SESSION_LOCK_MESSAGE_STORE_FAILED,
} session_lock_message_t;

typedef struct {
    session_lock_mode_t mode;
    session_lock_message_t message;
    uint8_t configured;
    uint8_t changing;
    uint8_t salt[SESSION_LOCK_SALT_SIZE];
    uint8_t digest[SESSION_LOCK_DIGEST_SIZE];
    uint8_t new_salt[SESSION_LOCK_SALT_SIZE];
    uint8_t new_digest[SESSION_LOCK_DIGEST_SIZE];
    uint8_t entry[SESSION_LOCK_PASSWORD_MAX];
    uint8_t pending[SESSION_LOCK_PASSWORD_MAX];
    size_t length;
    size_t pending_length;
    uint32_t failures;
    uint32_t retry_at_ms;
} session_lock_t;

typedef int (*session_lock_random_fn)(uint8_t *bytes, size_t length);

/* PBKDF2-HMAC-SHA256, one 32-byte output block. */
int session_lock_derive(const uint8_t *password, size_t password_length,
                        const uint8_t *salt, size_t salt_length,
                        uint32_t iterations, uint8_t output[32]);
void session_lock_begin(session_lock_t *lock);
int session_lock_begin_change(session_lock_t *lock);
void session_lock_change_stored(session_lock_t *lock, int success);
void session_lock_type(session_lock_t *lock, char character);
void session_lock_backspace(session_lock_t *lock);
void session_lock_cancel_setup(session_lock_t *lock);
void session_lock_setup_failed(session_lock_t *lock);
/* Returns 1 when the desktop becomes available, 0 otherwise. */
int session_lock_submit(session_lock_t *lock, uint32_t now_ms,
                        session_lock_random_fn random_bytes);

#endif
