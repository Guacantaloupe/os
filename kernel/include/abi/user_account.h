#ifndef OS_ABI_USER_ACCOUNT_H
#define OS_ABI_USER_ACCOUNT_H

/*
 * Persistent single-user account for the OS desktop session.
 *
 * Design constraint (product decision): this operating system has exactly one
 * local user account.  There is no user list, no account switching and no way
 * to create a second account.  The trusted Desktop Session compositor loads
 * this record before showing the login/lock screen.  App isolation is done
 * with capabilities and permissions, never with multiple home directories.
 *
 * Exactly one record may exist.  The kernel storage backend refuses to create
 * or load a second one and the compositor treats a malformed record as a
 * storage error rather than guessing which account is real.
 *
 * The password is never stored: only a PBKDF2-HMAC-SHA256 salt/digest pair is
 * kept.  The iterations value is part of the record so verification can be
 * changed later without invalidating existing accounts.
 *
 * The record is exposed only through the kernel-gated OS_LINUX_SYS_USER_ACCOUNT
 * syscall for the kernel-designated Desktop Session compositor.  Normal
 * applications cannot read or replace it through the VFS.
 */

#include <stdint.h>

#define OS_USER_ACCOUNT_MAGIC 0x31544155U /* "UAT1" */
#define OS_USER_ACCOUNT_VERSION 1U
#define OS_USER_ACCOUNT_USER_ID 1000U
#define OS_USER_ACCOUNT_PATH "/data/system/.os-account-v1"
/* Non-secret projection written by the compositor so the Settings app can
 * show the current name and flags.  It contains no salt or digest. */
#define OS_USER_ACCOUNT_INFO_PATH "/data/system/account.info"
#define OS_USER_ACCOUNT_ITERATIONS 600000U
#define OS_USER_ACCOUNT_USERNAME_MAX 32U
#define OS_USER_ACCOUNT_DISPLAY_NAME_MAX 64U
#define OS_USER_ACCOUNT_SALT_SIZE 16U
#define OS_USER_ACCOUNT_DIGEST_SIZE 32U

/* Session policy: seconds of inactivity before the desktop locks itself.
 * Zero means "lock only when the user asks" (Super+L or Sign out). */
#define OS_USER_ACCOUNT_LOCK_DISABLED 0U
#define OS_USER_ACCOUNT_LOCK_ONE_MINUTE 60U
#define OS_USER_ACCOUNT_LOCK_FIVE_MINUTES 300U
#define OS_USER_ACCOUNT_LOCK_FIFTEEN_MINUTES 900U

enum {
    OS_USER_ACCOUNT_FLAG_AUTOLOGIN = 1U << 0,
    OS_USER_ACCOUNT_FLAG_DISABLED = 1U << 1,
    OS_USER_ACCOUNT_FLAG_LOCKED = 1U << 2,
    OS_USER_ACCOUNT_FLAG_PASSWORD_SET = 1U << 3,
    OS_USER_ACCOUNT_FLAG_MUST_CHANGE_PASSWORD = 1U << 4,
    OS_USER_ACCOUNT_FLAG_KNOWN = OS_USER_ACCOUNT_FLAG_AUTOLOGIN |
        OS_USER_ACCOUNT_FLAG_DISABLED | OS_USER_ACCOUNT_FLAG_LOCKED |
        OS_USER_ACCOUNT_FLAG_PASSWORD_SET |
        OS_USER_ACCOUNT_FLAG_MUST_CHANGE_PASSWORD,
};

/* Syscall operations.  LOAD fills the buffer, CREATE fails with EXISTS when a
 * record already exists, REPLACE requires the record to exist. */
enum {
    OS_USER_ACCOUNT_OP_LOAD = 0,
    OS_USER_ACCOUNT_OP_CREATE = 1,
    OS_USER_ACCOUNT_OP_REPLACE = 2,
};

enum {
    OS_USER_ACCOUNT_OK = 0,
    OS_USER_ACCOUNT_NO_VOLUME = 1,
    OS_USER_ACCOUNT_NOT_FOUND = 2,
    OS_USER_ACCOUNT_ERROR = 3,
    OS_USER_ACCOUNT_EXISTS = 4,
    OS_USER_ACCOUNT_INVALID = 5,
};

enum {
    OS_USER_ACCOUNT_LOGIN_OK = 0,
    OS_USER_ACCOUNT_LOGIN_NEED_PASSWORD = 1,
    OS_USER_ACCOUNT_LOGIN_DISABLED = 2,
    OS_USER_ACCOUNT_LOGIN_LOCKED = 3,
};

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t record_size;
    uint32_t user_id;
    uint32_t iterations;
    uint32_t flags;
    uint32_t session_lock_seconds;
    uint32_t created_epoch;
    char username[OS_USER_ACCOUNT_USERNAME_MAX];
    char display_name[OS_USER_ACCOUNT_DISPLAY_NAME_MAX];
    uint8_t salt[OS_USER_ACCOUNT_SALT_SIZE];
    uint8_t digest[OS_USER_ACCOUNT_DIGEST_SIZE];
    uint8_t reserved[16];
} os_user_account_v1_t;

_Static_assert(sizeof(os_user_account_v1_t) == 192,
               "user account record layout changed");

/* Pure validation shared by the kernel backend and the compositor.  Keeping
 * it in the ABI header means both sides reject exactly the same records. */
static inline int os_user_account_valid(const os_user_account_v1_t *account) {
    if (!account || account->magic != OS_USER_ACCOUNT_MAGIC ||
        account->version != OS_USER_ACCOUNT_VERSION ||
        account->record_size != sizeof(*account) ||
        account->user_id != OS_USER_ACCOUNT_USER_ID ||
        account->iterations != OS_USER_ACCOUNT_ITERATIONS ||
        account->flags & ~OS_USER_ACCOUNT_FLAG_KNOWN)
        return 0;
    uint32_t lock_seconds = account->session_lock_seconds;
    if (lock_seconds != OS_USER_ACCOUNT_LOCK_DISABLED &&
        lock_seconds != OS_USER_ACCOUNT_LOCK_ONE_MINUTE &&
        lock_seconds != OS_USER_ACCOUNT_LOCK_FIVE_MINUTES &&
        lock_seconds != OS_USER_ACCOUNT_LOCK_FIFTEEN_MINUTES)
        return 0;
    for (unsigned i = 0; i < sizeof(account->reserved); ++i)
        if (account->reserved[i]) return 0;
    /* The username must be a single printable token; the display name must be
     * non-empty printable text.  Embedded NULs inside the fixed arrays are
     * fine, trailing bytes must be zero for a canonical record. */
    unsigned username_length = 0;
    while (username_length < sizeof(account->username) &&
           account->username[username_length])
        ++username_length;
    if (!username_length || username_length >= sizeof(account->username))
        return 0;
    for (unsigned i = username_length; i < sizeof(account->username); ++i)
        if (account->username[i]) return 0;
    for (unsigned i = 0; i < username_length; ++i) {
        unsigned char ch = (unsigned char)account->username[i];
        if (ch < 0x21 || ch > 0x7e || ch == '/' || ch == '\\' ||
            ch == ':' || ch == ' ')
            return 0;
    }
    unsigned display_length = 0;
    while (display_length < sizeof(account->display_name) &&
           account->display_name[display_length])
        ++display_length;
    if (!display_length || display_length >= sizeof(account->display_name))
        return 0;
    for (unsigned i = display_length; i < sizeof(account->display_name); ++i)
        if (account->display_name[i]) return 0;
    for (unsigned i = 0; i < display_length; ++i) {
        unsigned char ch = (unsigned char)account->display_name[i];
        if (ch < 0x20 || ch == 0x7f) return 0;
    }
    if ((account->flags & OS_USER_ACCOUNT_FLAG_PASSWORD_SET) != 0) {
        uint8_t digest_or = 0, salt_or = 0;
        for (unsigned i = 0; i < sizeof(account->salt); ++i)
            salt_or |= account->salt[i];
        for (unsigned i = 0; i < sizeof(account->digest); ++i)
            digest_or |= account->digest[i];
        if (!salt_or || !digest_or) return 0;
    }
    return 1;
}

/* Login gate policy shared with host tests and the compositor. */
static inline int os_user_account_login_policy(
    const os_user_account_v1_t *account, int autologin_allowed,
    int *needs_password) {
    if (needs_password) *needs_password = 0;
    if (!account || !os_user_account_valid(account))
        return OS_USER_ACCOUNT_LOGIN_LOCKED;
    if (account->flags & OS_USER_ACCOUNT_FLAG_DISABLED)
        return OS_USER_ACCOUNT_LOGIN_DISABLED;
    if (account->flags & OS_USER_ACCOUNT_FLAG_LOCKED)
        return OS_USER_ACCOUNT_LOGIN_LOCKED;
    int has_password = (account->flags & OS_USER_ACCOUNT_FLAG_PASSWORD_SET) != 0;
    if (!has_password)
        return OS_USER_ACCOUNT_LOGIN_OK;
    if (autologin_allowed &&
        (account->flags & OS_USER_ACCOUNT_FLAG_AUTOLOGIN))
        return OS_USER_ACCOUNT_LOGIN_OK;
    if (needs_password) *needs_password = 1;
    return OS_USER_ACCOUNT_LOGIN_NEED_PASSWORD;
}

#endif
