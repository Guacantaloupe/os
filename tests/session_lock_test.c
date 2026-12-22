#include "../kernel/user/session_lock.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static int test_random(uint8_t *bytes, size_t length) {
    for (size_t i = 0; i < length; ++i) bytes[i] = (uint8_t)(i + 1U);
    return 0;
}

static int failed_random(uint8_t *bytes, size_t length) {
    (void)bytes;
    (void)length;
    return -1;
}

static void type_text(session_lock_t *lock, const char *text) {
    while (*text) session_lock_type(lock, *text++);
}

int main(void) {
    static const uint8_t expected[32] = {
        0xae,0x4d,0x0c,0x95,0xaf,0x6b,0x46,0xd3,0x2d,0x0a,0xdf,0xf9,0x28,0xf0,0x6d,0xd0,
        0x2a,0x30,0x3f,0x8e,0xf3,0xc2,0x51,0xdf,0xd6,0xe2,0xd8,0x5a,0x95,0x47,0x4c,0x43
    };
    uint8_t digest[32];
    assert(session_lock_derive((const uint8_t *)"password", 8,
        (const uint8_t *)"salt", 4, 2, digest) == 0);
    assert(memcmp(digest, expected, sizeof(digest)) == 0);
    assert(session_lock_derive((const uint8_t *)"password", 8,
        (const uint8_t *)"salt", 4, 0, digest) != 0);

    session_lock_t lock = {0};
    session_lock_begin(&lock);
    assert(lock.mode == SESSION_LOCK_SET_PASSWORD);
    type_text(&lock, "short");
    assert(!session_lock_submit(&lock, 0, test_random));
    assert(lock.message == SESSION_LOCK_MESSAGE_TOO_SHORT && lock.length == 0);
    type_text(&lock, "password123");
    assert(!session_lock_submit(&lock, 0, test_random));
    type_text(&lock, "different");
    assert(!session_lock_submit(&lock, 0, test_random));
    assert(lock.mode == SESSION_LOCK_SET_PASSWORD && lock.pending_length == 0);
    type_text(&lock, "password123");
    session_lock_submit(&lock, 0, test_random);
    type_text(&lock, "password123");
    session_lock_submit(&lock, 0, failed_random);
    assert(!lock.configured && lock.message == SESSION_LOCK_MESSAGE_RANDOM_FAILED);
    type_text(&lock, "password123");
    session_lock_submit(&lock, 0, test_random);
    type_text(&lock, "password123");
    session_lock_submit(&lock, 0, test_random);
    assert(lock.configured && lock.mode == SESSION_LOCK_LOCKED && !lock.pending_length);
    session_lock_cancel_setup(&lock);
    assert(lock.mode == SESSION_LOCK_LOCKED);
    type_text(&lock, "wrong");
    session_lock_submit(&lock, UINT32_MAX - 500U, test_random);
    assert(lock.message == SESSION_LOCK_MESSAGE_INCORRECT && lock.failures == 1);
    type_text(&lock, "password123");
    session_lock_submit(&lock, 100U, test_random);
    assert(lock.mode == SESSION_LOCK_LOCKED && lock.message == SESSION_LOCK_MESSAGE_WAIT);
    type_text(&lock, "password123");
    assert(session_lock_submit(&lock, 500U, test_random));
    assert(lock.mode == SESSION_LOCK_OPEN && lock.failures == 0);
    uint8_t old_digest[SESSION_LOCK_DIGEST_SIZE];
    memcpy(old_digest, lock.digest, sizeof(old_digest));
    assert(session_lock_begin_change(&lock));
    assert(lock.mode == SESSION_LOCK_VERIFY_PASSWORD && lock.changing);
    type_text(&lock, "wrong");
    assert(!session_lock_submit(&lock, 1000U, test_random));
    session_lock_cancel_setup(&lock);
    assert(lock.mode == SESSION_LOCK_OPEN && !lock.changing && lock.failures == 1);
    assert(session_lock_begin_change(&lock));
    type_text(&lock, "password123");
    assert(!session_lock_submit(&lock, 1001U, test_random));
    assert(lock.message == SESSION_LOCK_MESSAGE_WAIT);
    type_text(&lock, "password123");
    assert(!session_lock_submit(&lock, 2000U, test_random));
    assert(lock.mode == SESSION_LOCK_SET_PASSWORD);
    type_text(&lock, "newpassword");
    session_lock_submit(&lock, 2000U, test_random);
    type_text(&lock, "newpassword");
    session_lock_submit(&lock, 2000U, test_random);
    assert(lock.mode == SESSION_LOCK_SAVE_PASSWORD && lock.changing);
    assert(memcmp(old_digest, lock.digest, sizeof(old_digest)) == 0);
    session_lock_change_stored(&lock, 0);
    assert(lock.mode == SESSION_LOCK_SET_PASSWORD &&
           lock.message == SESSION_LOCK_MESSAGE_STORE_FAILED &&
           memcmp(old_digest, lock.digest, sizeof(old_digest)) == 0);
    type_text(&lock, "newpassword");
    session_lock_submit(&lock, 2000U, test_random);
    type_text(&lock, "newpassword");
    session_lock_submit(&lock, 2000U, test_random);
    assert(lock.mode == SESSION_LOCK_SAVE_PASSWORD);
    session_lock_change_stored(&lock, 1);
    assert(lock.mode == SESSION_LOCK_OPEN && !lock.changing &&
           memcmp(old_digest, lock.digest, sizeof(old_digest)) != 0);
    session_lock_begin(&lock);
    type_text(&lock, "newpassword");
    assert(session_lock_submit(&lock, 2001U, test_random));
    session_lock_begin(&lock);
    assert(lock.mode == SESSION_LOCK_LOCKED);
    session_lock_t error_lock = {.mode = SESSION_LOCK_ERROR};
    session_lock_cancel_setup(&error_lock);
    assert(error_lock.mode == SESSION_LOCK_ERROR);
    session_lock_setup_failed(&lock);
    assert(lock.mode == SESSION_LOCK_SET_PASSWORD && !lock.configured &&
           lock.message == SESSION_LOCK_MESSAGE_STORE_FAILED);
    for (size_t i = 0; i < sizeof(lock.digest); ++i) assert(lock.digest[i] == 0);
    puts("Session lock PBKDF2 and state transitions PASS");
    return 0;
}
