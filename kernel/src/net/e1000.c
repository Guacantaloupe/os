#include <stdint.h>
#include <stddef.h>

#include "../arch/x86_64/pci.h"
#include "../iommu/dma.h"
#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../sched/sched.h"
#include "../sync.h"
#include "../kprintf.h"
#include "netdev_endpoint.h"
#include "../drivers/manager.h"
#include <lwip/err.h>
#include <lwip/dhcp.h>
#include <lwip/etharp.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <lwip/tcpip.h>

#define E1000_VENDOR_ID 0x8086U
#define E1000_82540EM_DEVICE_ID 0x100EU
#define E1000_82574L_DEVICE_ID 0x10D3U
#define E1000_BAR_PAGES 6U
#define E1000_DMA_RING_PAGES 2U
#define E1000_DMA_RX_PAGES 64U
#define E1000_DMA_TX_PAGES 16U
#define E1000_RX_COUNT 128U
#define E1000_TX_COUNT 32U
#define E1000_RX_BUFFER_SIZE 2048U
#define E1000_TX_BUFFER_SIZE 2048U

#define REG_CTRL   0x0000U
#define REG_STATUS 0x0008U
#define REG_EECD   0x0010U
#define REG_ICR    0x00C0U
#define REG_RCTL   0x0100U
#define REG_TCTL   0x0400U
#define REG_TIPG   0x0410U
#define REG_RDBAL  0x2800U
#define REG_RDBAH  0x2804U
#define REG_RDLEN  0x2808U
#define REG_RDH    0x2810U
#define REG_RDT    0x2818U
#define REG_TDBAL  0x3800U
#define REG_TDBAH  0x3804U
#define REG_TDLEN  0x3808U
#define REG_TDH    0x3810U
#define REG_TDT    0x3818U
#define REG_RAL0   0x5400U
#define REG_RAH0   0x5404U

#define CTRL_RST       (1U << 26)
#define CTRL_SLU       (1U << 6)
#define CTRL_FD        (1U << 0)
#define RCTL_EN        (1U << 1)
#define RCTL_BAM       (1U << 15)
#define RCTL_SECRC     (1U << 26)
#define TCTL_EN        (1U << 1)
#define TCTL_PSP       (1U << 3)
#define TXD_STAT_DD    (1U << 0)
#define TXD_CMD_EOP    (1U << 0)
#define TXD_CMD_IFCS   (1U << 1)
#define TXD_CMD_RS     (1U << 3)
#define RXD_STAT_DD    (1U << 0)
#define RXD_STAT_EOP   (1U << 1)

typedef struct __attribute__((packed)) {
    uint64_t address;
    uint16_t length;
    uint16_t checksum;
    uint8_t status;
    uint8_t errors;
    uint16_t special;
} e1000_rx_desc_t;

typedef struct __attribute__((packed)) {
    uint64_t address;
    uint16_t length;
    uint8_t checksum_offset;
    uint8_t command;
    uint8_t status;
    uint8_t checksum_start;
    uint16_t special;
} e1000_tx_desc_t;

_Static_assert(sizeof(e1000_rx_desc_t) == 16, "bad e1000 RX descriptor size");
_Static_assert(sizeof(e1000_tx_desc_t) == 16, "bad e1000 TX descriptor size");

static volatile uint32_t *e1000_regs;
static e1000_rx_desc_t *e1000_rx_ring;
static e1000_tx_desc_t *e1000_tx_ring;
static iommu_domain_t *e1000_domain;
static iommu_dma_buffer_t e1000_dma_ring;
static iommu_dma_buffer_t e1000_dma_rx;
static iommu_dma_buffer_t e1000_dma_tx;
static struct netif e1000_netif;
static spinlock_t e1000_tx_lock = SPINLOCK_INIT;
static uint32_t e1000_rx_head;
static uint32_t e1000_tx_head;
static uint8_t e1000_bus, e1000_dev, e1000_fn;
static int e1000_live;
static int e1000_logged_tx;
static int e1000_logged_rx;

static uint8_t *e1000_rx_buffer(uint32_t index) {
    return (uint8_t *)e1000_dma_rx.virtual_address +
           (uint64_t)index * E1000_RX_BUFFER_SIZE;
}

static uint64_t e1000_rx_iova(uint32_t index) {
    return e1000_dma_rx.iova +
           (uint64_t)index * E1000_RX_BUFFER_SIZE;
}

static uint8_t *e1000_tx_buffer(uint32_t index) {
    return (uint8_t *)e1000_dma_tx.virtual_address +
           (uint64_t)index * E1000_TX_BUFFER_SIZE;
}

static uint64_t e1000_tx_iova(uint32_t index) {
    return e1000_dma_tx.iova +
           (uint64_t)index * E1000_TX_BUFFER_SIZE;
}

static inline uint32_t e1000_read(uint32_t reg) {
    return e1000_regs[reg / sizeof(uint32_t)];
}

static inline void e1000_write(uint32_t reg, uint32_t value) {
    e1000_regs[reg / sizeof(uint32_t)] = value;
    (void)e1000_regs[REG_STATUS / sizeof(uint32_t)];
}

static err_t e1000_linkoutput(struct netif *netif, struct pbuf *packet) {
    (void)netif;
    int netdev_result = netdev_endpoint_tx_enqueue_pbuf(
        e1000_bus, e1000_dev, e1000_fn, packet);
    if (netdev_result == 0) return ERR_OK;
    if (netdev_result < 0) return netdev_result == -1 ? ERR_MEM : ERR_BUF;
    if (!e1000_live || !packet || packet->tot_len > E1000_TX_BUFFER_SIZE)
        return ERR_BUF;
    uint64_t flags = spin_lock_irqsave(&e1000_tx_lock);
    uint32_t index = e1000_tx_head;
    e1000_tx_desc_t *desc = &e1000_tx_ring[index];
    if (!(desc->status & TXD_STAT_DD)) {
        spin_unlock_irqrestore(&e1000_tx_lock, flags);
        return ERR_MEM;
    }
    uint16_t copied = pbuf_copy_partial(packet, e1000_tx_buffer(index),
                                        packet->tot_len, 0);
    if (copied != packet->tot_len) {
        spin_unlock_irqrestore(&e1000_tx_lock, flags);
        return ERR_BUF;
    }
    if (!e1000_logged_tx) {
        e1000_logged_tx = 1;
        kprintf("e1000: first TX frame queued (%u bytes)\n",
                (uint64_t)packet->tot_len);
    }
    desc->address = e1000_tx_iova(index);
    desc->length = copied;
    desc->checksum_offset = 0;
    desc->command = TXD_CMD_EOP | TXD_CMD_IFCS | TXD_CMD_RS;
    desc->status = 0;
    desc->checksum_start = 0;
    desc->special = 0;
    __sync_synchronize();
    e1000_tx_head = (index + 1U) % E1000_TX_COUNT;
    e1000_write(REG_TDT, e1000_tx_head);
    spin_unlock_irqrestore(&e1000_tx_lock, flags);
    return ERR_OK;
}

static err_t e1000_netif_init(struct netif *netif) {
    netif->name[0] = 'e';
    netif->name[1] = '0';
    netif->mtu = 1500;
    netif->hwaddr_len = 6;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP;
    netif->output = etharp_output;
    netif->linkoutput = e1000_linkoutput;
    return ERR_OK;
}

static void e1000_netif_status_changed(struct netif *netif) {
    if (!dhcp_supplied_address(netif)) return;
    const ip4_addr_t *address = netif_ip4_addr(netif);
    kprintf("e1000: DHCP lease %u.%u.%u.%u\n",
            (uint64_t)ip4_addr1(address), (uint64_t)ip4_addr2(address),
            (uint64_t)ip4_addr3(address), (uint64_t)ip4_addr4(address));
}

static void e1000_rx_poll(void) {
    for (uint32_t budget = 0; budget < E1000_RX_COUNT; ++budget) {
        uint32_t index = e1000_rx_head;
        e1000_rx_desc_t *desc = &e1000_rx_ring[index];
        __sync_synchronize();
        if (!(desc->status & RXD_STAT_DD)) break;
        uint16_t length = desc->length;
        uint8_t status = desc->status;
        uint8_t errors = desc->errors;
        if ((status & RXD_STAT_EOP) && !errors && length >= 14 &&
            length <= E1000_RX_BUFFER_SIZE) {
            if (!e1000_logged_rx) {
                e1000_logged_rx = 1;
                kprintf("e1000: first RX frame received (%u bytes)\n",
                        (uint64_t)length);
            }
            struct pbuf *packet = pbuf_alloc(PBUF_RAW, length, PBUF_RAM);
            if (packet) {
                if (pbuf_take(packet, e1000_rx_buffer(index), length) != ERR_OK ||
                    e1000_netif.input(packet, &e1000_netif) != ERR_OK)
                    pbuf_free(packet);
            }
        }
        desc->length = 0;
        desc->checksum = 0;
        desc->errors = 0;
        desc->status = 0;
        desc->special = 0;
        __sync_synchronize();
        e1000_rx_head = (index + 1U) % E1000_RX_COUNT;
        e1000_write(REG_RDT, index);
    }
}

static void e1000_poll_worker(void *unused) {
    (void)unused;
    for (;;) {
        e1000_rx_poll();
        sched_sleep_ticks(1);
    }
}

static void e1000_quiesce_and_free(void) {
    e1000_live = 0;
    if (e1000_domain) {
        if (pci_disable_bus_master(e1000_bus, e1000_dev, e1000_fn) != 0)
            kpanic("e1000: cannot stop bus mastering before DMA teardown");
        if ((e1000_dma_ring.pages &&
             iommu_dma_buffer_free(e1000_domain, &e1000_dma_ring) != 0) ||
            (e1000_dma_rx.pages &&
             iommu_dma_buffer_free(e1000_domain, &e1000_dma_rx) != 0) ||
            (e1000_dma_tx.pages &&
             iommu_dma_buffer_free(e1000_domain, &e1000_dma_tx) != 0))
            kpanic("e1000: cannot revoke DMA buffer before teardown");
        if (iommu_domain_destroy(e1000_domain) != 0)
            kpanic("e1000: IOMMU domain destroy failed; retaining domain");
        e1000_domain = NULL;
    }
    (void)pci_disable_memory_space(e1000_bus, e1000_dev, e1000_fn);
    e1000_rx_ring = NULL;
    e1000_tx_ring = NULL;
}

static void e1000_dma_buffer_selftest(iommu_domain_t *domain) {
    iommu_dma_buffer_t buffer = {0};
    if (iommu_dma_buffer_alloc_auto(domain, 1,
                                  IOMMU_DMA_READ | IOMMU_DMA_WRITE,
                                  &buffer) != 0)
        kpanic("e1000: IOMMU DMA buffer allocation self-check failed");
    uint64_t iova = buffer.iova;
    volatile uint8_t *bytes = buffer.virtual_address;
    uint64_t translated = 0;
    void *resolved = NULL;
    if (iommu_dma_buffer_iova(&buffer, (const void *)(bytes + 128), 16,
                            &translated) != 0 ||
        translated != iova + 128 ||
        iommu_dma_buffer_resolve(&buffer, translated, 16, &resolved) != 0 ||
        resolved != (void *)(bytes + 128) ||
        iommu_dma_buffer_iova(&buffer,
                            (const void *)(bytes + PAGE_SIZE - 1), 2,
                            &translated) == 0 ||
        iommu_dma_buffer_resolve(&buffer, iova + PAGE_SIZE - 1, 2,
                               &resolved) == 0)
        kpanic("e1000: IOMMU DMA address translation self-check failed");
    bytes[0] = 0xA5;
    if (bytes[0] != 0xA5 || iommu_dma_buffer_free(domain, &buffer) != 0)
        kpanic("e1000: IOMMU DMA buffer revoke self-check failed");

    /* Reusing the exact IOVA proves unmap completed before the buffer lost
     * its domain reference and backing frames returned to the allocator. */
    if (iommu_dma_buffer_alloc(domain, iova, 1,
                             IOMMU_DMA_READ | IOMMU_DMA_WRITE,
                             &buffer) != 0 ||
        iommu_dma_buffer_free(domain, &buffer) != 0)
        kpanic("e1000: IOMMU DMA IOVA reuse self-check failed");
    kprintf("e1000: IOMMU DMA buffer allocation/revocation PASS\n");
}

int e1000_service_start(void) {
    if (e1000_live) return 0;
    int selected = 0;
    for (uint16_t bus_number = 0; bus_number < 256 && !selected;
         ++bus_number) {
        uint8_t bus = (uint8_t)bus_number;
        for (uint8_t device = 0; device < 32 && !selected; ++device) {
            for (uint8_t function = 0; function < 8; ++function) {
                uint32_t identity = pci_read32(bus, device, function, 0x00);
                uint16_t vendor = (uint16_t)identity;
                uint16_t device_id = (uint16_t)(identity >> 16);
                if (identity == UINT32_MAX || vendor != E1000_VENDOR_ID ||
                    (device_id != E1000_82540EM_DEVICE_ID &&
                     device_id != E1000_82574L_DEVICE_ID) ||
                    !pci_function_reachable(bus, device, function))
                    continue;

                /* Registered manifest ownership is authoritative even before
                 * its runner starts. Unknown manager state fails closed. */
                int reserved = driver_manager_pci_slot_reserved(bus, device);
                if (reserved != 0) continue;
                if (!pci_requester_dma_isolation_ready(bus, device, function))
                    continue;

                /* Claim before touching BARs or allocating/programming DMA.
                 * A failed later setup keeps this requester reserved for the
                 * rest of boot, preventing unsafe native/guest handoff. */
                if (netdev_endpoint_native_pci_claim(bus, device,
                                                     function) != 0)
                    continue;
                e1000_bus = bus;
                e1000_dev = device;
                e1000_fn = function;
                selected = 1;
                break;
            }
        }
    }
    if (!selected) {
        kprintf("e1000: no supported, isolated, unreserved adapter\n");
        return -1;
    }
    /* Never inherit firmware bus mastering. DMA remains stopped until the
     * requester has an isolated IOMMU domain and its buffers are mapped. */
    if (pci_disable_bus_master(e1000_bus, e1000_dev, e1000_fn) != 0)
        return -1;
    uint32_t identity = pci_read32(e1000_bus, e1000_dev, e1000_fn, 0x00);
    uint32_t class_register = pci_read32(e1000_bus, e1000_dev, e1000_fn, 0x08);
    uint64_t bar_phys = 0;
    if (pci_mmio_bar_range(e1000_bus, e1000_dev, e1000_fn, 0, 0,
                           E1000_BAR_PAGES, &bar_phys) != 1 ||
        pci_enable_memory_space_checked(e1000_bus, e1000_dev, e1000_fn,
                                        identity, class_register) != 0)
        return -1;
    e1000_regs = (volatile uint32_t *)vmm_map_mmio_try(
        bar_phys, (uint64_t)E1000_BAR_PAGES * PAGE_SIZE);
    if (!e1000_regs) goto fail;

    e1000_domain = iommu_domain_create(e1000_bus, e1000_dev, e1000_fn);
    if (!e1000_domain) goto fail;
    e1000_dma_buffer_selftest(e1000_domain);
    if (iommu_dma_buffer_alloc_auto(e1000_domain, E1000_DMA_RING_PAGES,
                                  IOMMU_DMA_READ | IOMMU_DMA_WRITE,
                                  &e1000_dma_ring) != 0 ||
        iommu_dma_buffer_alloc_auto(e1000_domain, E1000_DMA_RX_PAGES,
                                  IOMMU_DMA_WRITE, &e1000_dma_rx) != 0 ||
        iommu_dma_buffer_alloc_auto(e1000_domain, E1000_DMA_TX_PAGES,
                                  IOMMU_DMA_READ, &e1000_dma_tx) != 0)
        goto fail;

    e1000_rx_ring = (e1000_rx_desc_t *)e1000_dma_ring.virtual_address;
    e1000_tx_ring = (e1000_tx_desc_t *)((uint8_t *)e1000_dma_ring.virtual_address +
                                        PAGE_SIZE);
    e1000_rx_head = 0;
    e1000_tx_head = 0;
    for (uint32_t i = 0; i < E1000_RX_COUNT; ++i) {
        e1000_rx_ring[i].address = e1000_rx_iova(i);
        e1000_rx_ring[i].status = 0;
    }
    for (uint32_t i = 0; i < E1000_TX_COUNT; ++i) {
        e1000_tx_ring[i].status = TXD_STAT_DD;
    }

    e1000_write(REG_CTRL, e1000_read(REG_CTRL) | CTRL_RST);
    for (uint32_t spin = 0; spin < 1000000U; ++spin) {
        if (!(e1000_read(REG_CTRL) & CTRL_RST)) break;
        __asm__ volatile("pause");
        if (spin == 999999U) goto fail;
    }
    (void)e1000_read(REG_ICR); /* interrupt cause is read-to-clear */
    e1000_write(REG_CTRL, e1000_read(REG_CTRL) | CTRL_SLU | CTRL_FD);

    uint32_t ral = e1000_read(REG_RAL0);
    uint32_t rah = e1000_read(REG_RAH0);
    e1000_netif.hwaddr[0] = (uint8_t)ral;
    e1000_netif.hwaddr[1] = (uint8_t)(ral >> 8);
    e1000_netif.hwaddr[2] = (uint8_t)(ral >> 16);
    e1000_netif.hwaddr[3] = (uint8_t)(ral >> 24);
    e1000_netif.hwaddr[4] = (uint8_t)rah;
    e1000_netif.hwaddr[5] = (uint8_t)(rah >> 8);
    uint8_t mac_or = 0;
    for (uint32_t i = 0; i < 6; ++i) mac_or |= e1000_netif.hwaddr[i];
    if (!mac_or || (rah & (1U << 31)) == 0) goto fail;

    e1000_write(REG_RDBAL, (uint32_t)e1000_dma_ring.iova);
    e1000_write(REG_RDBAH, (uint32_t)(e1000_dma_ring.iova >> 32));
    e1000_write(REG_RDLEN, E1000_RX_COUNT * sizeof(e1000_rx_desc_t));
    e1000_write(REG_RDH, 0);
    e1000_write(REG_RDT, E1000_RX_COUNT - 1U);
    e1000_write(REG_TDBAL, (uint32_t)(e1000_dma_ring.iova + PAGE_SIZE));
    e1000_write(REG_TDBAH,
                (uint32_t)((e1000_dma_ring.iova + PAGE_SIZE) >> 32));
    e1000_write(REG_TDLEN, E1000_TX_COUNT * sizeof(e1000_tx_desc_t));
    e1000_write(REG_TDH, 0);
    e1000_write(REG_TDT, 0);
    e1000_write(REG_TIPG, 10U | (8U << 10) | (6U << 20));
    e1000_write(REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_SECRC);
    e1000_write(REG_TCTL, TCTL_EN | TCTL_PSP | (0x10U << 4) |
                          (0x40U << 12));
    __sync_synchronize();
    if (pci_enable_bus_master(e1000_bus, e1000_dev, e1000_fn) != 0)
        goto fail;

    ip4_addr_t address, netmask, gateway;
    IP4_ADDR(&address, 0, 0, 0, 0);
    IP4_ADDR(&netmask, 0, 0, 0, 0);
    IP4_ADDR(&gateway, 0, 0, 0, 0);
    if (!netif_add(&e1000_netif, &address, &netmask, &gateway, NULL,
                   e1000_netif_init, tcpip_input))
        goto fail;
    netif_set_status_callback(&e1000_netif, e1000_netif_status_changed);
    netif_set_up(&e1000_netif);
    netif_set_link_up(&e1000_netif);
    netif_set_default(&e1000_netif);
    e1000_live = 1;
    if (dhcp_start(&e1000_netif) != ERR_OK) {
        e1000_live = 0;
        netif_remove(&e1000_netif);
        goto fail;
    }
    thread_t *worker = thread_create("e1000-rx-poll", e1000_poll_worker, NULL);
    if (!worker || thread_start(worker) != 0) {
        e1000_live = 0;
        netif_remove(&e1000_netif);
        goto fail;
    }
    kprintf("e1000: %02x:%02x:%02x:%02x:%02x:%02x at %02x:%02x.%x, polling RX\n",
            (uint64_t)e1000_netif.hwaddr[0], (uint64_t)e1000_netif.hwaddr[1],
            (uint64_t)e1000_netif.hwaddr[2], (uint64_t)e1000_netif.hwaddr[3],
            (uint64_t)e1000_netif.hwaddr[4], (uint64_t)e1000_netif.hwaddr[5],
            (uint64_t)e1000_bus, (uint64_t)e1000_dev, (uint64_t)e1000_fn);
    return 0;

fail:
    e1000_quiesce_and_free();
    return -1;
}
