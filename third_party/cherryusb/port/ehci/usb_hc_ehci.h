/*
 * Copyright (c) 2022, sakumisu
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef _USB_EHCI_PRIV_H
#define _USB_EHCI_PRIV_H

#include "usbh_core.h"
#include "usbh_hub.h"
#include "usb_ehci_reg.h"

#define EHCI_HCCR ((struct ehci_hccr *)(uintptr_t)(bus->hcd.reg_base + CONFIG_USB_EHCI_HCCR_OFFSET))
#define EHCI_HCOR ((struct ehci_hcor *)(uintptr_t)(bus->hcd.reg_base + CONFIG_USB_EHCI_HCCR_OFFSET + g_ehci_hcd[bus->hcd.hcd_id].hcor_offset))

#define USBH_EHCI_DMA_ABI_VERSION 2U
#define USBH_EHCI_DMA_DEVICE_READ  0x01U
#define USBH_EHCI_DMA_DEVICE_WRITE 0x02U

/* Provider-owned DMA lease. The EHCI layer treats private_data as opaque and
 * releases a lease only after it has stopped the controller and drained the
 * relevant schedule. */
struct usbh_ehci_dma_region {
    void *cpu_address;
    uint64_t iova;
    uint64_t length;
    uint64_t private_data[2];
};

struct usbh_ehci_dma_ops {
    uint32_t abi_version;
    /* Bus Master must stay disabled until at least one scoped DMA mapping is
     * installed, and must be disabled again before any lease is released. */
    int (*set_bus_master)(void *context, bool enabled);
    /* allocate/release and sync_for_device run in task context. sync_for_cpu
     * may run in task or IRQ context; it must be bounded and IRQ-safe. */
    int (*allocate)(void *context, uint64_t length, uint64_t alignment,
                    uint32_t access,
                    struct usbh_ehci_dma_region *region);
    int (*release)(void *context, struct usbh_ehci_dma_region *region);
    int (*sync_for_device)(void *context,
                           const struct usbh_ehci_dma_region *region,
                           uint64_t offset, uint64_t length);
    int (*sync_for_cpu)(void *context,
                        const struct usbh_ehci_dma_region *region,
                        uint64_t offset, uint64_t length);
};

/* Register before usbh_initialize(). The opt-in active HCD requires this
 * checked DMA provider; the normal OSAL archives still use fail-closed stubs. */
int usbh_ehci_register_dma_ops(
    uint8_t busid, const struct usbh_ehci_dma_ops *ops, void *context);

/* Upstream assumes CPU pointers are also EHCI bus addresses. The Zinnia
 * kernel and POSIX ports use provider-owned IOVAs instead, so the upstream
 * conversions are excluded from those fail-closed builds. */
#if !defined(CONFIG_ZINNIA_KERNEL_OSAL) && !defined(CONFIG_ZINNIA_POSIX_OSAL)
#define EHCI_PTR2ADDR(x) ((uint32_t)(uintptr_t)(x) & ~0x1F)
#define EHCI_ADDR2QH(x)  ((struct ehci_qh_hw *)(uintptr_t)((uint32_t)(x) & ~0x1F))
#define EHCI_ADDR2QTD(x) ((struct ehci_qtd_hw *)(uintptr_t)((uint32_t)(x) & ~0x1F))
#define EHCI_ADDR2ITD(x) ((struct ehci_itd_hw *)(uintptr_t)((uint32_t)(x) & ~0x1F))
#endif

#ifndef CONFIG_USB_EHCI_QH_NUM
#define CONFIG_USB_EHCI_QH_NUM 10
#endif
#ifndef CONFIG_USB_EHCI_QTD_NUM
#define CONFIG_USB_EHCI_QTD_NUM (CONFIG_USB_EHCI_QH_NUM * 3)
#endif
#ifndef CONFIG_USB_EHCI_ITD_NUM
#define CONFIG_USB_EHCI_ITD_NUM 5
#endif
#ifndef CONFIG_USB_EHCI_ISO_NUM
#define CONFIG_USB_EHCI_ISO_NUM 4
#endif

#if CONFIG_USB_ALIGN_SIZE <= 32
#define CONFIG_USB_EHCI_ALIGN_SIZE 32
#elif CONFIG_USB_ALIGN_SIZE <= 64
#define CONFIG_USB_EHCI_ALIGN_SIZE 64
#else
#error "CONFIG_USB_ALIGN_SIZE must be 32 or 64"
#endif

#if CONFIG_USB_EHCI_QTD_NUM < 9
#error CONFIG_USB_EHCI_QTD_NUM is too small, recommand CONFIG_USB_EHCI_QH_NUM * 3
#endif

struct ehci_qtd_hw {
    struct ehci_qtd hw;
#if defined(CONFIG_USB_EHCI_DESC_DCACHE_ENABLE) && (CONFIG_USB_ALIGN_SIZE == 64)
    uint8_t pad[32];
#endif
} __attribute__((aligned(CONFIG_USB_EHCI_ALIGN_SIZE)));

/* CPU-only state must never share storage with a controller-visible object. */
struct ehci_qtd_sw {
    bool inuse;
    struct usbh_urb *urb;
    uintptr_t bufaddr;
    uint32_t length;
};

struct ehci_qh_hw {
    struct ehci_qh hw;
#if defined(CONFIG_USB_EHCI_DESC_DCACHE_ENABLE)
    uint16_t pad[16];
#endif
} __attribute__((aligned(CONFIG_USB_EHCI_ALIGN_SIZE)));

struct ehci_qh_sw {
    bool inuse;
    uint32_t first_qtd;
    struct usbh_urb *urb;
    usb_osal_sem_t waitsem;
    struct usbh_ehci_dma_region setup_region;
    struct usbh_ehci_dma_region payload_region;
    bool setup_lease_active;
    bool payload_lease_active;
    uint64_t payload_dma_length;
    bool payload_in;
    bool payload_has_setup;
};

struct ehci_itd_hw {
    struct ehci_itd hw;
} __attribute__((aligned(CONFIG_USB_EHCI_ALIGN_SIZE)));

struct ehci_itd_sw {
    struct usbh_urb *urb;
    uint16_t start_frame;
    uint8_t mf_unmask;
    uint8_t mf_valid;
    uint32_t pkt_idx[8];
    bool dir_in;
};

struct ehci_iso_hw {
    struct ehci_itd_hw itd_pool[CONFIG_USB_EHCI_ITD_NUM];
};

struct ehci_iso_sw {
    struct ehci_itd_sw itd_sw_pool[CONFIG_USB_EHCI_ITD_NUM];
    uint32_t itd_num;
};

struct ehci_hcd {
    struct usbh_ehci_dma_region descriptor_region;
    usb_osal_sem_t iaad_sem;
    usb_osal_mutex_t iaad_mutex;
    bool ehci_iso_used[CONFIG_USB_EHCI_ISO_NUM];
    bool ppc;      /* Port Power Control */
    bool has_tt;   /* if use tt instead of Companion Controller */
    uint8_t n_cc;  /* Number of Companion Controller */
    uint8_t n_pcc; /* Number of ports supported per companion host controller */
    uint8_t n_ports;
    uint8_t hcor_offset;
};

extern struct ehci_hcd g_ehci_hcd[CONFIG_USBHOST_MAX_BUS];
extern uint32_t *g_framelist[CONFIG_USBHOST_MAX_BUS];
extern uint8_t usbh_get_port_speed(struct usbh_bus *bus, const uint8_t port);

int ehci_iso_urb_init(struct usbh_bus *bus, struct usbh_urb *urb);
void ehci_kill_iso_urb(struct usbh_bus *bus, struct usbh_urb *urb);
void ehci_scan_isochronous_list(struct usbh_bus *bus);

#endif
