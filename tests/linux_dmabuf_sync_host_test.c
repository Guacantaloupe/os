#include <errno.h>
#include <stdint.h>
#include <stdio.h>

static int calls, errors[4];
static uint64_t expected_flags;
static int mock_ioctl(int fd, unsigned long request, void *argument);
#define OS_DMABUF_IOCTL mock_ioctl
#include "../kernel/user/linux_dmabuf_sync.h"

static int mock_ioctl(int fd, unsigned long request, void *argument) {
    if (fd != 7 || request != OS_DMA_BUF_IOCTL_SYNC ||
        *(uint64_t *)argument != expected_flags || calls >= 4) {
        errno = EINVAL;
        return -1;
    }
    int error = errors[calls++];
    if (error) { errno = error; return -1; }
    return 0;
}

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #test); return 1; \
} } while (0)

int main(void) {
    expected_flags = OS_DMA_SYNC_READ;
    errors[0] = EINTR; errors[1] = EAGAIN;
    CHECK(os_dmabuf_sync(7, expected_flags) == 0 && calls == 3);
    calls = 0; expected_flags |= OS_DMA_SYNC_END;
    errors[0] = EAGAIN; errors[1] = 0;
    CHECK(os_dmabuf_sync(7, expected_flags) == 0 && calls == 2);
    calls = 0; errors[0] = EIO;
    CHECK(os_dmabuf_sync(7, expected_flags) == -1 && errno == EIO && calls == 1);
    puts("PASS DMA-BUF sync retries and permanent errors");
    return 0;
}
