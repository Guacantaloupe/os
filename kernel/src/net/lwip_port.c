#include <stdint.h>

#include <lwip/init.h>
#include <lwip/netif.h>
#include <lwip/tcpip.h>
#include "../syscall/syscall.h"
#include "../kprintf.h"

#if defined(__x86_64__)
int e1000_service_start(void);
#else
static int e1000_service_start(void) { return -1; }
#endif

static volatile int lwip_service_ready;
static volatile int lwip_service_start_failed;
static volatile int lwip_service_starting;

int atoi(const char *text) {
    int value = 0;
    if (!text) return 0;
    while (*text >= '0' && *text <= '9') {
        value = value * 10 + (*text++ - '0');
    }
    return value;
}

static void lwip_service_started(void *arg) {
    (void)arg;
    if (!netif_list) {
        lwip_service_start_failed = 1;
        lwip_service_starting = 0;
        return;
    }
    if (e1000_service_start() != 0)
        kprintf("e1000: no isolated supported adapter; loopback only\n");
    if (syscall_lwip_socket_service_start() != 0) {
        lwip_service_start_failed = 1;
        lwip_service_starting = 0;
        return;
    }
    if (!netif_default) netif_set_default(netif_list);
    lwip_service_ready = 1;
    lwip_service_starting = 0;
}

int lwip_service_start(void) {
    if (lwip_service_ready || lwip_service_start_failed) return -1;
    if (lwip_service_starting) return 0;
    lwip_service_starting = 1;
    tcpip_init(lwip_service_started, NULL);
    return 0;
}
