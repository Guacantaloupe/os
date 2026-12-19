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

int netdev_endpoint_lwip_service_start(void);

static volatile int lwip_service_ready;
static volatile int lwip_service_start_failed;
static volatile int lwip_service_starting;
static volatile int lwip_native_nic_policy_ready_flag;
static volatile int lwip_native_nic_start_queued;

static void lwip_native_nic_start_callback(void *arg) {
    (void)arg;
    if (e1000_service_start() != 0)
        kprintf("e1000: no unreserved supported adapter; loopback only\n");
    __atomic_store_n(&lwip_native_nic_start_queued, 0, __ATOMIC_RELEASE);
}

static void lwip_schedule_native_nic_start(void) {
    if (!__atomic_load_n(&lwip_native_nic_policy_ready_flag,
                         __ATOMIC_ACQUIRE) ||
        !__atomic_load_n(&lwip_service_ready, __ATOMIC_ACQUIRE))
        return;
    if (__atomic_exchange_n(&lwip_native_nic_start_queued, 1,
                            __ATOMIC_ACQ_REL))
        return;
    if (tcpip_callback(lwip_native_nic_start_callback, NULL) != ERR_OK) {
        __atomic_store_n(&lwip_native_nic_start_queued, 0, __ATOMIC_RELEASE);
        kprintf("e1000: native start request queue full; adapter left unclaimed\n");
    }
}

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
    if (netdev_endpoint_lwip_service_start() != 0)
        kprintf("netdev: endpoint netif lifecycle worker unavailable\n");
    if (syscall_lwip_socket_service_start() != 0) {
        lwip_service_start_failed = 1;
        lwip_service_starting = 0;
        return;
    }
    if (!netif_default) netif_set_default(netif_list);
    __atomic_store_n(&lwip_service_ready, 1, __ATOMIC_RELEASE);
    lwip_service_starting = 0;
    lwip_schedule_native_nic_start();
}

/* Called only after driver_manager_install has accepted all boot manifests.
 * Native NIC initialization stays on lwIP's tcpip thread and is skipped for
 * any exact BDF reserved by an accepted manifest. */
void lwip_native_nic_policy_ready(void) {
    __atomic_store_n(&lwip_native_nic_policy_ready_flag, 1,
                     __ATOMIC_RELEASE);
    lwip_schedule_native_nic_start();
}

int lwip_service_start(void) {
    if (__atomic_load_n(&lwip_service_ready, __ATOMIC_ACQUIRE) ||
        lwip_service_start_failed)
        return -1;
    if (lwip_service_starting) return 0;
    lwip_service_starting = 1;
    tcpip_init(lwip_service_started, NULL);
    return 0;
}
