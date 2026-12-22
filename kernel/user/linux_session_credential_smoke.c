#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "../include/abi/linux_display.h"
#include "../include/abi/session_credential.h"

/* Run as an ordinary Linux process without the compositor's grant. */
int main(void) {
    os_session_credential_v1_t record;
    memset(&record, 0xa5, sizeof(record));
    errno = 0;
    long result = syscall(OS_LINUX_SYS_SESSION_CREDENTIAL,
                          OS_SESSION_CREDENTIAL_LOAD, &record, sizeof(record));
    if (result != -1 || errno != EPERM) goto failed;
    errno = 0;
    result = syscall(OS_LINUX_SYS_SESSION_CREDENTIAL,
                     OS_SESSION_CREDENTIAL_CREATE, &record, sizeof(record));
    if (result != -1 || errno != EPERM) goto failed;
    errno = 0;
    int fd = open(OS_SESSION_CREDENTIAL_PATH, O_RDONLY);
    if (fd >= 0) { close(fd); goto failed; }
    if (errno != EACCES) goto failed;
    errno = 0;
    fd = open(OS_SESSION_CREDENTIAL_PATH, O_WRONLY);
    if (fd >= 0) { close(fd); goto failed; }
    if (errno != EACCES) goto failed;
    puts("Session credential unprivileged access PASS");
    return 0;
failed:
    puts("Session credential unprivileged access FAIL");
    return 1;
}
