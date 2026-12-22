#ifndef OS_ABI_SESSION_CREDENTIAL_H
#define OS_ABI_SESSION_CREDENTIAL_H

#include <stdint.h>

#define OS_SESSION_CREDENTIAL_MAGIC 0x31434c53U /* SLC1 */
#define OS_SESSION_CREDENTIAL_VERSION 1U
#define OS_SESSION_CREDENTIAL_ITERATIONS 600000U
#define OS_SESSION_CREDENTIAL_PATH "/data/.os-session-credential-v1"

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t iterations;
    uint32_t reserved;
    uint8_t salt[16];
    uint8_t digest[32];
} os_session_credential_v1_t;

_Static_assert(sizeof(os_session_credential_v1_t) == 64,
               "session credential layout changed");

enum {
    OS_SESSION_CREDENTIAL_LOAD = 0,
    OS_SESSION_CREDENTIAL_CREATE = 1,
    OS_SESSION_CREDENTIAL_REPLACE = 2,
};

enum {
    OS_SESSION_CREDENTIAL_OK = 0,
    OS_SESSION_CREDENTIAL_NO_VOLUME = 1,
    OS_SESSION_CREDENTIAL_NOT_FOUND = 2,
    OS_SESSION_CREDENTIAL_ERROR = 3,
    OS_SESSION_CREDENTIAL_EXISTS = 4,
};

#endif
