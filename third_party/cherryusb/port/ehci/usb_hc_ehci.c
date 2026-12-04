/*
 * Copyright (c) 2022, sakumisu
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "usb_hc_ehci.h"
#include <stddef.h>
#ifdef CONFIG_USB_EHCI_WITH_OHCI
#include "usb_hc_ohci.h"
#endif

#if defined(CONFIG_USBHOST_MULT_HC)
#define usb_hc_init           usbh_ehci_hc_init
#define usb_hc_deinit         usbh_ehci_hc_deinit
#define usbh_get_frame_number usbh_ehci_get_frame_number
#define usbh_roothub_control  usbh_ehci_roothub_control
#define usbh_submit_urb       usbh_ehci_submit_urb
#define usbh_kill_urb         usbh_ehci_kill_urb
#define USBH_IRQHandler       usbh_ehci_irq_handler

int usbh_ehci_kill_urb(struct usbh_urb *urb);
#endif

typedef struct {
    const struct usbh_ehci_dma_ops *ops;
    void *context;
} ehci_dma_binding_t;

static ehci_dma_binding_t ehci_dma_binding[CONFIG_USBHOST_MAX_BUS];
static volatile bool ehci_initialized[CONFIG_USBHOST_MAX_BUS];
static bool ehci_dma_allocated[CONFIG_USBHOST_MAX_BUS];

int usbh_ehci_register_dma_ops(
    uint8_t busid, const struct usbh_ehci_dma_ops *ops, void *context)
{
    if (busid >= CONFIG_USBHOST_MAX_BUS) return -USB_ERR_INVAL;
    if (ehci_initialized[busid] || ehci_dma_allocated[busid])
        return -USB_ERR_BUSY;
    if (ops &&
        (ops->abi_version != USBH_EHCI_DMA_ABI_VERSION ||
         !ops->set_bus_master || !ops->allocate || !ops->release ||
         !ops->sync_for_device ||
         !ops->sync_for_cpu))
        return -USB_ERR_INVAL;
    ehci_dma_binding[busid].ops = ops;
    ehci_dma_binding[busid].context = ops ? context : NULL;
    return 0;
}

#if defined(CONFIG_ZINNIA_KERNEL_OSAL) || defined(CONFIG_ZINNIA_POSIX_OSAL)

/* The kernel has no EHCI descriptor/transfer-buffer DMA adapter yet. Exclude
 * the upstream implementation entirely so its CPU-pointer DMA assumptions
 * cannot accidentally enter a kernel driver archive. */
struct ehci_hcd g_ehci_hcd[CONFIG_USBHOST_MAX_BUS];
uint32_t *g_framelist[CONFIG_USBHOST_MAX_BUS];

int usb_hc_init(struct usbh_bus *bus)
{
    (void)bus;
    USB_LOG_ERR("EHCI unavailable: controller IOVA mappings are not configured\r\n");
    return -USB_ERR_NOTSUPP;
}

int usb_hc_deinit(struct usbh_bus *bus)
{
    (void)bus;
    return -USB_ERR_NOTSUPP;
}

uint16_t usbh_get_frame_number(struct usbh_bus *bus)
{
    (void)bus;
    return 0;
}

int usbh_roothub_control(struct usbh_bus *bus,
                         struct usb_setup_packet *setup, uint8_t *buf)
{
    (void)bus;
    (void)setup;
    (void)buf;
    return -USB_ERR_NOTSUPP;
}

int usbh_submit_urb(struct usbh_urb *urb)
{
    (void)urb;
    return -USB_ERR_NOTSUPP;
}

int usbh_kill_urb(struct usbh_urb *urb)
{
    (void)urb;
    return -USB_ERR_NOTSUPP;
}

void USBH_IRQHandler(uint8_t busid)
{
    (void)busid;
}

#if defined(CONFIG_USBHOST_MULT_HC)
struct usbh_hc_driver ehci_hc_driver = {
    .driver_name = "ehci_hcd",
    .driver_desc = "EHCI Host Controller (unavailable)",
    .init = usb_hc_init,
    .deinit = usb_hc_deinit,
    .get_frame_number = usbh_get_frame_number,
    .roothub_control = usbh_roothub_control,
    .submit_urb = usbh_submit_urb,
    .kill_urb = usbh_kill_urb,
    .irq_handler = USBH_IRQHandler,
};
#endif

#else

static bool ehci_faulted[CONFIG_USBHOST_MAX_BUS];
static bool ehci_controller_touched[CONFIG_USBHOST_MAX_BUS];
static void ehci_fault_stop(struct usbh_bus *bus);

_Static_assert(sizeof(struct ehci_qtd_hw) % 32U == 0,
               "EHCI qTD DMA stride must preserve 32-byte alignment");
_Static_assert(sizeof(struct ehci_qh_hw) % 32U == 0,
               "EHCI QH DMA stride must preserve 32-byte alignment");
_Static_assert(sizeof(struct ehci_itd_hw) % 32U == 0,
               "EHCI iTD DMA stride must preserve 32-byte alignment");
_Static_assert(sizeof(struct usb_setup_packet) == 8U,
               "USB setup packets must match the EHCI setup qTD size");

#define EHCI_TUNE_CERR    3 /* 0-3 qtd retries; 0 == don't stop */
#define EHCI_TUNE_RL_HS   4 /* nak throttle; see 4.9 */
#define EHCI_TUNE_RL_TT   0
#define EHCI_TUNE_MULT_HS 1 /* 1-3 transactions/uframe; 4.10.3 */
#define EHCI_TUNE_MULT_TT 1

struct ehci_hcd g_ehci_hcd[CONFIG_USBHOST_MAX_BUS];

static struct ehci_qh_hw *ehci_qh_pool[CONFIG_USBHOST_MAX_BUS];
static struct ehci_qtd_hw *ehci_qtd_pool[CONFIG_USBHOST_MAX_BUS];
static struct ehci_qh_sw ehci_qh_sw_pool[CONFIG_USBHOST_MAX_BUS][CONFIG_USB_EHCI_QH_NUM];
static struct ehci_qtd_sw ehci_qtd_sw_pool[CONFIG_USBHOST_MAX_BUS][CONFIG_USB_EHCI_QTD_NUM];

/* The head of the asynchronous queue */
static struct ehci_qh_hw *g_async_qh_head[CONFIG_USBHOST_MAX_BUS];
static struct ehci_qh_sw g_async_qh_head_sw[CONFIG_USBHOST_MAX_BUS];
/* The head of the periodic queue */
static struct ehci_qh_hw *g_periodic_qh_head[CONFIG_USBHOST_MAX_BUS];
static struct ehci_qh_sw g_periodic_qh_head_sw[CONFIG_USBHOST_MAX_BUS];

/* The frame list */
uint32_t *g_framelist[CONFIG_USBHOST_MAX_BUS];

typedef struct {
    uint64_t qh_offset;
    uint64_t qtd_offset;
    uint64_t async_head_offset;
    uint64_t periodic_head_offset;
    uint64_t framelist_offset;
    uint64_t framelist_bytes;
    uint64_t total_bytes;
} ehci_descriptor_layout_t;

static int ehci_align_up_u64(uint64_t value, uint64_t alignment,
                             uint64_t *aligned_out)
{
    if (!aligned_out || !alignment || (alignment & (alignment - 1U)) ||
        value > UINT64_MAX - (alignment - 1U))
        return -1;
    *aligned_out = (value + alignment - 1U) & ~(alignment - 1U);
    return 0;
}

static int ehci_descriptor_layout(ehci_descriptor_layout_t *layout)
{
    if (!layout) return -1;
    uint64_t cursor = 0;
    uint64_t bytes = (uint64_t)sizeof(struct ehci_qh_hw) *
                     CONFIG_USB_EHCI_QH_NUM;
    layout->qh_offset = 0;
    if (ehci_align_up_u64(bytes, 32, &layout->qtd_offset) != 0)
        return -1;
    bytes = (uint64_t)sizeof(struct ehci_qtd_hw) * CONFIG_USB_EHCI_QTD_NUM;
    if (layout->qtd_offset > UINT64_MAX - bytes) return -1;
    cursor = layout->qtd_offset + bytes;
    if (ehci_align_up_u64(cursor, 32, &layout->async_head_offset) != 0 ||
        layout->async_head_offset > UINT64_MAX - sizeof(struct ehci_qh_hw))
        return -1;
    cursor = layout->async_head_offset + sizeof(struct ehci_qh_hw);
    if (ehci_align_up_u64(cursor, 32, &layout->periodic_head_offset) != 0 ||
        layout->periodic_head_offset > UINT64_MAX - sizeof(struct ehci_qh_hw))
        return -1;
    cursor = layout->periodic_head_offset + sizeof(struct ehci_qh_hw);
    if (ehci_align_up_u64(cursor, 4096, &layout->framelist_offset) != 0)
        return -1;
    uint64_t frame_words =
        USB_ALIGN_UP(CONFIG_USB_EHCI_FRAME_LIST_SIZE, 1024U);
    if (frame_words > UINT64_MAX / sizeof(uint32_t)) return -1;
    layout->framelist_bytes = frame_words * sizeof(uint32_t);
    if (layout->framelist_offset > UINT64_MAX - layout->framelist_bytes)
        return -1;
    layout->total_bytes = layout->framelist_offset + layout->framelist_bytes;
    return 0;
}

static int ehci_descriptor_region_allocate(uint8_t busid)
{
    if (busid >= CONFIG_USBHOST_MAX_BUS || ehci_dma_allocated[busid])
        return -USB_ERR_BUSY;
    const struct usbh_ehci_dma_ops *ops = ehci_dma_binding[busid].ops;
    if (!ops) return -USB_ERR_NOTSUPP;

    ehci_descriptor_layout_t layout;
    if (ehci_descriptor_layout(&layout) != 0)
        return -USB_ERR_INVAL;
    struct usbh_ehci_dma_region region = {0};
    int rc = ops->allocate(ehci_dma_binding[busid].context,
                           layout.total_bytes, 4096,
                           USBH_EHCI_DMA_DEVICE_READ |
                               USBH_EHCI_DMA_DEVICE_WRITE,
                           &region);
    if (rc != 0) return -USB_ERR_NOMEM;

    /* Record the lease before validating it so a malformed provider result
     * can never be silently forgotten if its release callback fails. */
    g_ehci_hcd[busid].descriptor_region = region;
    ehci_dma_allocated[busid] = true;
    uintptr_t cpu_base = (uintptr_t)region.cpu_address;
    if (!region.cpu_address || region.length < layout.total_bytes ||
        (cpu_base & 4095U) || (region.iova & 4095U) ||
        region.iova == 0 || region.iova > UINT32_MAX ||
        layout.total_bytes - 1U > UINT32_MAX - region.iova ||
        layout.total_bytes > UINTPTR_MAX - cpu_base) {
        if (ops->release(ehci_dma_binding[busid].context,
                         &g_ehci_hcd[busid].descriptor_region) == 0) {
            g_ehci_hcd[busid].descriptor_region =
                (struct usbh_ehci_dma_region){0};
            ehci_dma_allocated[busid] = false;
        }
        return -USB_ERR_INVAL;
    }

    uint8_t *cpu = (uint8_t *)region.cpu_address;
    memset(cpu, 0, (size_t)layout.total_bytes);
    ehci_qh_pool[busid] =
        (struct ehci_qh_hw *)(cpu + layout.qh_offset);
    ehci_qtd_pool[busid] =
        (struct ehci_qtd_hw *)(cpu + layout.qtd_offset);
    g_async_qh_head[busid] =
        (struct ehci_qh_hw *)(cpu + layout.async_head_offset);
    g_periodic_qh_head[busid] =
        (struct ehci_qh_hw *)(cpu + layout.periodic_head_offset);
    g_framelist[busid] = (uint32_t *)(cpu + layout.framelist_offset);
    return 0;
}

static int ehci_descriptor_region_release(uint8_t busid)
{
    if (busid >= CONFIG_USBHOST_MAX_BUS) return -USB_ERR_INVAL;
    if (!ehci_dma_allocated[busid]) return 0;
    const struct usbh_ehci_dma_ops *ops = ehci_dma_binding[busid].ops;
    if (!ops || ops->release(ehci_dma_binding[busid].context,
                             &g_ehci_hcd[busid].descriptor_region) != 0)
        return -USB_ERR_IO;
    g_ehci_hcd[busid].descriptor_region =
        (struct usbh_ehci_dma_region){0};
    ehci_dma_allocated[busid] = false;
    ehci_qh_pool[busid] = NULL;
    ehci_qtd_pool[busid] = NULL;
    g_async_qh_head[busid] = NULL;
    g_periodic_qh_head[busid] = NULL;
    g_framelist[busid] = NULL;
    return 0;
}

static struct ehci_qtd_sw *ehci_qtd_software(struct ehci_qtd_hw *qtd)
{
    uintptr_t address = (uintptr_t)qtd;
    for (uint32_t busid = 0; busid < CONFIG_USBHOST_MAX_BUS; ++busid) {
        if (!ehci_qtd_pool[busid]) continue;
        uintptr_t base = (uintptr_t)ehci_qtd_pool[busid];
        uintptr_t bytes = sizeof(struct ehci_qtd_hw) *
                          CONFIG_USB_EHCI_QTD_NUM;
        if (address >= base && address - base < bytes &&
            (address - base) % sizeof(ehci_qtd_pool[busid][0]) == 0) {
            size_t index = (address - base) / sizeof(ehci_qtd_pool[busid][0]);
            return &ehci_qtd_sw_pool[busid][index];
        }
    }
    return NULL;
}

static struct ehci_qh_sw *ehci_qh_software(struct ehci_qh_hw *qh)
{
    uintptr_t address = (uintptr_t)qh;
    for (uint32_t busid = 0; busid < CONFIG_USBHOST_MAX_BUS; ++busid) {
        if (!ehci_qh_pool[busid]) continue;
        uintptr_t base = (uintptr_t)ehci_qh_pool[busid];
        uintptr_t bytes = sizeof(struct ehci_qh_hw) *
                          CONFIG_USB_EHCI_QH_NUM;
        if (address >= base && address - base < bytes &&
            (address - base) % sizeof(ehci_qh_pool[busid][0]) == 0) {
            size_t index = (address - base) / sizeof(ehci_qh_pool[busid][0]);
            return &ehci_qh_sw_pool[busid][index];
        }
        if (qh == g_async_qh_head[busid])
            return &g_async_qh_head_sw[busid];
        if (qh == g_periodic_qh_head[busid])
            return &g_periodic_qh_head_sw[busid];
    }
    return NULL;
}

#define EHCI_QTD_SW(qtd) ehci_qtd_software((qtd))
#define EHCI_QH_SW(qh)   ehci_qh_software((qh))

/* Convert only addresses inside a live, provider-owned descriptor slab.
 * URB payloads use separately checked staging leases and explicit IOVAs. */
static uint32_t ehci_dma_ptr_to_addr(const void *ptr)
{
    uintptr_t address = (uintptr_t)ptr;
    if (address & 0x1fU) return 0;
    for (uint32_t busid = 0; busid < CONFIG_USBHOST_MAX_BUS; ++busid) {
        ehci_descriptor_layout_t layout;
        const struct usbh_ehci_dma_region *region =
            &g_ehci_hcd[busid].descriptor_region;
        uintptr_t base = (uintptr_t)region->cpu_address;
        if (!ehci_dma_allocated[busid] || !base ||
            ehci_descriptor_layout(&layout) != 0 || address < base)
            continue;
        uintptr_t offset = address - base;
        if ((uint64_t)offset >= layout.total_bytes) continue;
        uint64_t iova = region->iova + (uint64_t)offset;
        if (iova > UINT32_MAX || (iova & 0x1fU)) return 0;
        return (uint32_t)iova;
    }
    return 0;
}

static struct ehci_qtd_hw *ehci_dma_addr_to_qtd(uint32_t addr)
{
    if (addr & 0x1fU) return NULL;
    uint32_t target = addr & ~0x1fU;
    for (uint32_t busid = 0; busid < CONFIG_USBHOST_MAX_BUS; ++busid) {
        ehci_descriptor_layout_t layout;
        const struct usbh_ehci_dma_region *region =
            &g_ehci_hcd[busid].descriptor_region;
        if (!ehci_dma_allocated[busid] || !ehci_qtd_pool[busid] ||
            ehci_descriptor_layout(&layout) != 0 || target < region->iova)
            continue;
        uint64_t offset = (uint64_t)target - region->iova;
        uint64_t pool_bytes = (uint64_t)sizeof(struct ehci_qtd_hw) *
                              CONFIG_USB_EHCI_QTD_NUM;
        uint64_t qtd_offset = offset - layout.qtd_offset;
        if (offset < layout.qtd_offset || qtd_offset >= pool_bytes ||
            qtd_offset % sizeof(struct ehci_qtd_hw))
            continue;
        return (struct ehci_qtd_hw *)((uint8_t *)region->cpu_address + offset);
    }
    return NULL;
}

static struct ehci_qh_hw *ehci_dma_addr_to_qh(uint32_t addr)
{
    if ((addr & 0x1fU) != 0x2U) return NULL;
    uint32_t target = addr & ~0x1fU;
    for (uint32_t busid = 0; busid < CONFIG_USBHOST_MAX_BUS; ++busid) {
        ehci_descriptor_layout_t layout;
        const struct usbh_ehci_dma_region *region =
            &g_ehci_hcd[busid].descriptor_region;
        if (!ehci_dma_allocated[busid] || !ehci_qh_pool[busid] ||
            ehci_descriptor_layout(&layout) != 0 || target < region->iova)
            continue;
        uint64_t offset = (uint64_t)target - region->iova;
        uint64_t pool_bytes = (uint64_t)sizeof(struct ehci_qh_hw) *
                              CONFIG_USB_EHCI_QH_NUM;
        uint64_t qh_offset = offset - layout.qh_offset;
        if (offset >= layout.qh_offset && qh_offset < pool_bytes &&
            qh_offset % sizeof(struct ehci_qh_hw) == 0)
            return (struct ehci_qh_hw *)((uint8_t *)region->cpu_address + offset);
        if (offset == layout.async_head_offset ||
            offset == layout.periodic_head_offset)
            return (struct ehci_qh_hw *)((uint8_t *)region->cpu_address + offset);
    }
    return NULL;
}

static int ehci_descriptor_sync_for_device(uint8_t busid)
{
    const struct usbh_ehci_dma_ops *ops = ehci_dma_binding[busid].ops;
    const struct usbh_ehci_dma_region *region =
        &g_ehci_hcd[busid].descriptor_region;
    ehci_descriptor_layout_t layout;
    if (!ehci_dma_allocated[busid] || !ops ||
        ehci_descriptor_layout(&layout) != 0)
        return -USB_ERR_NOTSUPP;
    return ops->sync_for_device(ehci_dma_binding[busid].context, region,
                                0, layout.total_bytes) == 0 ? 0 : -USB_ERR_IO;
}

static int ehci_descriptor_sync_for_cpu(uint8_t busid)
{
    const struct usbh_ehci_dma_ops *ops = ehci_dma_binding[busid].ops;
    const struct usbh_ehci_dma_region *region =
        &g_ehci_hcd[busid].descriptor_region;
    ehci_descriptor_layout_t layout;
    if (!ehci_dma_allocated[busid] || !ops ||
        ehci_descriptor_layout(&layout) != 0)
        return -USB_ERR_NOTSUPP;
    return ops->sync_for_cpu(ehci_dma_binding[busid].context, region,
                             0, layout.total_bytes) == 0 ? 0 : -USB_ERR_IO;
}

static int ehci_pause_schedules(struct usbh_bus *bus,
                                uint32_t *saved_command,
                                uint32_t *saved_interrupts)
{
    size_t flags = usb_osal_enter_critical_section();
    *saved_command = EHCI_HCOR->usbcmd;
    *saved_interrupts = EHCI_HCOR->usbintr;
    EHCI_HCOR->usbintr = 0;
    EHCI_HCOR->usbcmd = *saved_command &
        ~(EHCI_USBCMD_ASEN | EHCI_USBCMD_PSEN);
    usb_osal_leave_critical_section(flags);

    for (uint32_t elapsed = 0; elapsed < 100; ++elapsed) {
        if ((EHCI_HCOR->usbsts & (EHCI_USBSTS_PSS | EHCI_USBSTS_ASS)) == 0) {
            if (ehci_descriptor_sync_for_cpu(bus->hcd.hcd_id) != 0) {
                ehci_fault_stop(bus);
                return -USB_ERR_IO;
            }
            return 0;
        }
        usb_osal_msleep(1);
    }

    flags = usb_osal_enter_critical_section();
    EHCI_HCOR->usbcmd = (EHCI_HCOR->usbcmd &
        ~(EHCI_USBCMD_ASEN | EHCI_USBCMD_PSEN)) |
        (*saved_command & (EHCI_USBCMD_ASEN | EHCI_USBCMD_PSEN |
                           EHCI_USBCMD_RUN));
    EHCI_HCOR->usbintr = *saved_interrupts;
    usb_osal_leave_critical_section(flags);
    return -USB_ERR_TIMEOUT;
}

static void ehci_resume_schedules(struct usbh_bus *bus,
                                 uint32_t saved_command,
                                 uint32_t saved_interrupts,
                                 uint32_t required_schedule)
{
    static uint32_t resume_diag_count;
    bool trace_resume = resume_diag_count < 8U;
    uint32_t restore_interrupts = saved_interrupts;
    ++resume_diag_count;
    if (restore_interrupts == 0 && ehci_initialized[bus->hcd.hcd_id] &&
        !ehci_faulted[bus->hcd.hcd_id]) {
        restore_interrupts = EHCI_USBIE_INT | EHCI_USBIE_ERR |
                             EHCI_USBIE_PCD | EHCI_USBIE_FATAL |
                             EHCI_USBIE_IAA;
    }
    size_t flags = usb_osal_enter_critical_section();
    if (trace_resume) {
        USB_LOG_INFO("EHCI resume in=%x saved=%x req=%x\r\n",
                     (unsigned int)EHCI_HCOR->usbcmd,
                     (unsigned int)saved_command,
                     (unsigned int)required_schedule);
    }
    /* Arm interrupt delivery before making queued work runnable. A short
     * control transfer can complete immediately after RUN/ASEN is written. */
    EHCI_HCOR->usbintr = restore_interrupts;
    EHCI_HCOR->usbcmd = (EHCI_HCOR->usbcmd &
        ~(EHCI_USBCMD_ASEN | EHCI_USBCMD_PSEN)) |
        (saved_command & (EHCI_USBCMD_ASEN | EHCI_USBCMD_PSEN)) |
        /* An initialized HCD must keep running between transactions. A
         * concurrent port-state update can leave the controller halted; the
         * next queued URB is also the recovery point for USBCMD.RUN. */
        EHCI_USBCMD_RUN |
        required_schedule;
    if (trace_resume) {
        USB_LOG_INFO("EHCI resume out=%x intr=%x sts=%x\r\n",
                     (unsigned int)EHCI_HCOR->usbcmd,
                     (unsigned int)EHCI_HCOR->usbintr,
                     (unsigned int)EHCI_HCOR->usbsts);
    }
    usb_osal_leave_critical_section(flags);
}

static int ehci_dma_region_validate(const struct usbh_ehci_dma_region *region,
                                    uint64_t required_length)
{
    if (!region || !region->cpu_address || !required_length ||
        region->length < required_length ||
        ((uintptr_t)region->cpu_address & 31U) || !region->iova ||
        (region->iova & 31U) || region->iova > UINT32_MAX ||
        required_length - 1U > UINT32_MAX - region->iova ||
        required_length > UINTPTR_MAX - (uintptr_t)region->cpu_address)
        return -1;
    return 0;
}

static int ehci_payload_release(uint8_t busid, struct ehci_qh_sw *qh_sw)
{
    if (!qh_sw) return -USB_ERR_INVAL;
    const struct usbh_ehci_dma_ops *ops = ehci_dma_binding[busid].ops;
    if (!ops) return -USB_ERR_NOTSUPP;
    int result = 0;
    if (qh_sw->payload_lease_active) {
        if (ops->release(ehci_dma_binding[busid].context,
                         &qh_sw->payload_region) != 0) {
            result = -USB_ERR_IO;
        } else {
            qh_sw->payload_region = (struct usbh_ehci_dma_region){0};
            qh_sw->payload_lease_active = false;
        }
    }
    if (qh_sw->setup_lease_active) {
        if (ops->release(ehci_dma_binding[busid].context,
                         &qh_sw->setup_region) != 0) {
            result = -USB_ERR_IO;
        } else {
            qh_sw->setup_region = (struct usbh_ehci_dma_region){0};
            qh_sw->setup_lease_active = false;
        }
    }
    if (!qh_sw->payload_lease_active && !qh_sw->setup_lease_active) {
        qh_sw->payload_dma_length = 0;
        qh_sw->payload_in = false;
        qh_sw->payload_has_setup = false;
    }
    return result;
}

static int ehci_urb_dma_prepare(uint8_t busid, struct usbh_urb *urb,
                                struct ehci_qh_hw *qh,
                                uint32_t *setup_iova_out,
                                uint32_t *payload_iova_out)
{
    if (!urb || !qh || !setup_iova_out || !payload_iova_out ||
        busid >= CONFIG_USBHOST_MAX_BUS)
        return -USB_ERR_INVAL;
    struct ehci_qh_sw *qh_sw = EHCI_QH_SW(qh);
    const struct usbh_ehci_dma_ops *ops = ehci_dma_binding[busid].ops;
    if (!qh_sw || !ops || qh_sw->payload_lease_active ||
        qh_sw->setup_lease_active)
        return -USB_ERR_BUSY;

    uint32_t ep_type = USB_GET_ENDPOINT_TYPE(urb->ep->bmAttributes);
    bool has_setup = ep_type == USB_ENDPOINT_TYPE_CONTROL;
    bool payload_in = has_setup
        ? ((urb->setup && (urb->setup->bmRequestType & 0x80U)) != 0)
        : ((urb->ep->bEndpointAddress & 0x80U) != 0);
    if ((has_setup && !urb->setup) || (!has_setup && urb->setup) ||
        (urb->transfer_buffer_length && !urb->transfer_buffer))
        return -USB_ERR_INVAL;

    uint64_t qtd_count = urb->transfer_buffer_length
        ? ((uint64_t)urb->transfer_buffer_length + 0x3fffU) / 0x4000U
        : 1U;
    if (has_setup) {
        if (urb->transfer_buffer_length > 0x4000U ||
            urb->setup->wLength != urb->transfer_buffer_length)
            return -USB_ERR_INVAL;
        qtd_count = 2U + (urb->setup->wLength ? 1U : 0U);
    }
    if (qtd_count > CONFIG_USB_EHCI_QTD_NUM)
        return -USB_ERR_NOMEM;

    qh_sw->payload_in = payload_in;
    qh_sw->payload_has_setup = has_setup;
    *setup_iova_out = 0;
    *payload_iova_out = 0;

    if (has_setup) {
        struct usbh_ehci_dma_region region = {0};
        int rc = ops->allocate(ehci_dma_binding[busid].context,
                               sizeof(struct usb_setup_packet), 32,
                               USBH_EHCI_DMA_DEVICE_READ, &region);
        qh_sw->setup_region = region;
        qh_sw->setup_lease_active = rc == 0 || region.cpu_address ||
            region.iova || region.private_data[0] || region.private_data[1];
        if (rc != 0 || ehci_dma_region_validate(
                           &qh_sw->setup_region,
                           sizeof(struct usb_setup_packet)) != 0) {
            int release_rc = ehci_payload_release(busid, qh_sw);
            return release_rc ? release_rc : -USB_ERR_NOMEM;
        }
        memcpy(qh_sw->setup_region.cpu_address, urb->setup,
               sizeof(struct usb_setup_packet));
        if (ops->sync_for_device(ehci_dma_binding[busid].context,
                                 &qh_sw->setup_region, 0,
                                 sizeof(struct usb_setup_packet)) != 0) {
            int release_rc = ehci_payload_release(busid, qh_sw);
            return release_rc ? release_rc : -USB_ERR_IO;
        }
        *setup_iova_out = (uint32_t)qh_sw->setup_region.iova;
    }

    if (urb->transfer_buffer_length) {
        uint32_t access = payload_in ? USBH_EHCI_DMA_DEVICE_WRITE :
                                       USBH_EHCI_DMA_DEVICE_READ;
        struct usbh_ehci_dma_region region = {0};
        int rc = ops->allocate(ehci_dma_binding[busid].context,
                               urb->transfer_buffer_length, 32,
                               access, &region);
        qh_sw->payload_region = region;
        qh_sw->payload_lease_active = rc == 0 || region.cpu_address ||
            region.iova || region.private_data[0] || region.private_data[1];
        qh_sw->payload_dma_length = urb->transfer_buffer_length;
        if (rc != 0 || ehci_dma_region_validate(
                           &qh_sw->payload_region,
                           urb->transfer_buffer_length) != 0) {
            int release_rc = ehci_payload_release(busid, qh_sw);
            return release_rc ? release_rc : -USB_ERR_NOMEM;
        }
        memset(qh_sw->payload_region.cpu_address, 0,
               urb->transfer_buffer_length);
        if (!payload_in)
            memcpy(qh_sw->payload_region.cpu_address,
                   urb->transfer_buffer, urb->transfer_buffer_length);
        if (ops->sync_for_device(ehci_dma_binding[busid].context,
                                 &qh_sw->payload_region, 0,
                                 urb->transfer_buffer_length) != 0) {
            int release_rc = ehci_payload_release(busid, qh_sw);
            return release_rc ? release_rc : -USB_ERR_IO;
        }
        *payload_iova_out = (uint32_t)qh_sw->payload_region.iova;
    }
    return 0;
}

/* Called from the submitting thread only; provider sync/release callbacks may
 * enter the VM or IOMMU manager and therefore must not run from the EHCI ISR. */
static int ehci_urb_dma_finish(struct usbh_bus *bus, struct usbh_urb *urb,
                               struct ehci_qh_hw *qh, bool copy_in)
{
    if (!bus || bus->hcd.hcd_id >= CONFIG_USBHOST_MAX_BUS)
        return -USB_ERR_INVAL;
    uint8_t busid = bus->hcd.hcd_id;
    struct ehci_qh_sw *qh_sw = EHCI_QH_SW(qh);
    if (!qh_sw) return -USB_ERR_INVAL;
    const struct usbh_ehci_dma_ops *ops = ehci_dma_binding[busid].ops;
    int result = 0;
    bool has_dma_leases = qh_sw->payload_lease_active ||
                          qh_sw->setup_lease_active;
    uint32_t saved_command = 0;
    uint32_t saved_interrupts = 0;

    /* DMA_UNMAP revokes Bus Master before changing the IOMMU mappings. Stop
     * EHCI schedule fetches first, then keep them stopped until all per-URB
     * leases have been released and the descriptor slab is synchronized. */
    if (has_dma_leases &&
        ehci_pause_schedules(bus, &saved_command, &saved_interrupts) != 0) {
        urb->errorcode = -USB_ERR_IO;
        return -USB_ERR_IO;
    }

    if (copy_in && qh_sw->payload_in && qh_sw->payload_lease_active &&
        urb->transfer_buffer_length) {
        if (!ops || ops->sync_for_cpu(ehci_dma_binding[busid].context,
                                      &qh_sw->payload_region, 0,
                                      qh_sw->payload_dma_length) != 0) {
            result = -USB_ERR_IO;
        } else {
            uint32_t actual = urb->actual_length;
            if (qh_sw->payload_has_setup) {
                if (actual < sizeof(struct usb_setup_packet)) {
                    result = -USB_ERR_IO;
                    actual = 0;
                } else {
                    actual -= sizeof(struct usb_setup_packet);
                }
            }
            if (actual > urb->transfer_buffer_length ||
                (actual && !urb->transfer_buffer)) {
                result = -USB_ERR_IO;
            } else if (actual) {
                memcpy(urb->transfer_buffer,
                       qh_sw->payload_region.cpu_address, actual);
            }
        }
    }

    if (ehci_payload_release(busid, qh_sw) != 0) {
        result = -USB_ERR_IO;
    } else if (has_dma_leases && !ehci_faulted[busid]) {
        /* The descriptor slab is persistent, unlike the per-URB buffers. */
        if (!ops || ops->set_bus_master(
                ehci_dma_binding[busid].context, true) != 0 ||
            ehci_descriptor_sync_for_device(busid) != 0) {
            ehci_fault_stop(bus);
            result = -USB_ERR_IO;
        } else {
            ehci_resume_schedules(bus, saved_command, saved_interrupts, 0);
        }
    }
    if (result != 0) urb->errorcode = result;
    return result;
}

#undef EHCI_PTR2ADDR
#undef EHCI_ADDR2QH
#undef EHCI_ADDR2QTD
#define EHCI_PTR2ADDR(x) ehci_dma_ptr_to_addr((x))
#define EHCI_ADDR2QH(x)  ehci_dma_addr_to_qh((uint32_t)(x))
#define EHCI_ADDR2QTD(x) ehci_dma_addr_to_qtd((uint32_t)(x))
#undef QH_HLP_QH
#define QH_HLP_QH(x) (EHCI_PTR2ADDR((x)) | 0x2U)

static void ehci_fault_stop(struct usbh_bus *bus)
{
    uint8_t busid = bus->hcd.hcd_id;
    USB_LOG_ERR("EHCI fault stop cmd=%x sts=%x\r\n",
                (unsigned int)EHCI_HCOR->usbcmd,
                (unsigned int)EHCI_HCOR->usbsts);
    ehci_faulted[busid] = true;
    EHCI_HCOR->usbintr = 0;
    EHCI_HCOR->usbcmd &= ~(EHCI_USBCMD_ASEN | EHCI_USBCMD_PSEN |
                           EHCI_USBCMD_RUN);
}

static struct ehci_qtd_hw *ehci_qtd_alloc(struct usbh_bus *bus)
{
    struct ehci_qtd_hw *qtd;
    size_t flags;

    flags = usb_osal_enter_critical_section();
    for (uint32_t i = 0; i < CONFIG_USB_EHCI_QTD_NUM; i++) {
        qtd = &ehci_qtd_pool[bus->hcd.hcd_id][i];
        struct ehci_qtd_sw *qtd_sw = &ehci_qtd_sw_pool[bus->hcd.hcd_id][i];
        if (!qtd_sw->inuse) {
            qtd_sw->inuse = true;
            usb_osal_leave_critical_section(flags);

            memset(&qtd->hw, 0, sizeof(struct ehci_qtd));
            qtd->hw.next_qtd = QTD_LIST_END;
            qtd->hw.alt_next_qtd = QTD_LIST_END;
            qtd->hw.token = QTD_TOKEN_STATUS_HALTED;
            qtd_sw->urb = NULL;
            qtd_sw->bufaddr = 0;
            qtd_sw->length = 0;

            return qtd;
        }
    }
    usb_osal_leave_critical_section(flags);
    return NULL;
}

static void ehci_qtd_free(struct usbh_bus *bus, struct ehci_qtd_hw *qtd)
{
    size_t flags;

    (void)bus;

    flags = usb_osal_enter_critical_section();
    struct ehci_qtd_sw *qtd_sw = EHCI_QTD_SW(qtd);
    if (qtd_sw) {
        qtd_sw->inuse = false;
        qtd_sw->urb = NULL;
    }
    usb_osal_leave_critical_section(flags);
}

static void ehci_qtd_chain_free(struct usbh_bus *bus,
                                struct ehci_qtd_hw *first)
{
    struct ehci_qtd_hw *qtd = first;
    for (uint32_t visited = 0; qtd && visited < CONFIG_USB_EHCI_QTD_NUM;
         ++visited) {
        if (!EHCI_QTD_SW(qtd)) {
            ehci_fault_stop(bus);
            return;
        }
        uint32_t next = qtd->hw.next_qtd;
        ehci_qtd_free(bus, qtd);
        if (next == QTD_LIST_END) return;
        qtd = EHCI_ADDR2QTD(next);
        if (!qtd) {
            ehci_fault_stop(bus);
            return;
        }
    }
    if (qtd) ehci_fault_stop(bus);
}

static struct ehci_qh_hw *ehci_qh_alloc(struct usbh_bus *bus)
{
    struct ehci_qh_hw *qh;
    size_t flags;

    flags = usb_osal_enter_critical_section();
    for (uint32_t i = 0; i < CONFIG_USB_EHCI_QH_NUM; i++) {
        qh = &ehci_qh_pool[bus->hcd.hcd_id][i];
        struct ehci_qh_sw *qh_sw = &ehci_qh_sw_pool[bus->hcd.hcd_id][i];
        if (!qh_sw->inuse && !qh_sw->payload_lease_active &&
            !qh_sw->setup_lease_active) {
            qh_sw->inuse = true;
            usb_osal_leave_critical_section(flags);

            memset(&qh->hw, 0, sizeof(struct ehci_qh));
            qh->hw.hlp = QTD_LIST_END;
            qh->hw.overlay.next_qtd = QTD_LIST_END;
            qh->hw.overlay.alt_next_qtd = QTD_LIST_END;
            qh_sw->urb = NULL;
            qh_sw->first_qtd = QTD_LIST_END;
            qh_sw->payload_region = (struct usbh_ehci_dma_region){0};
            qh_sw->setup_region = (struct usbh_ehci_dma_region){0};
            qh_sw->payload_dma_length = 0;
            qh_sw->payload_in = false;
            qh_sw->payload_has_setup = false;

            return qh;
        }
    }
    usb_osal_leave_critical_section(flags);
    return NULL;
}

static void ehci_qh_free_qtds(struct usbh_bus *bus, struct ehci_qh_hw *qh)
{
    struct ehci_qtd_hw *qtd;

    qh->hw.curr_qtd = 0;
    qh->hw.overlay.next_qtd = QTD_LIST_END;
    qh->hw.overlay.alt_next_qtd = QTD_LIST_END;
    qh->hw.overlay.token = QTD_TOKEN_STATUS_HALTED;
#if defined(CONFIG_USB_EHCI_DESC_DCACHE_ENABLE)
    usb_dcache_clean((uintptr_t)&qh->hw, CONFIG_USB_EHCI_ALIGN_SIZE);
#endif
    struct ehci_qh_sw *qh_sw = EHCI_QH_SW(qh);
    if (!qh_sw) return;
    qtd = EHCI_ADDR2QTD(qh_sw->first_qtd);

    for (uint32_t visited = 0; qtd &&
         visited < CONFIG_USB_EHCI_QTD_NUM; ++visited) {
        if (!EHCI_QTD_SW(qtd)) break;
        uint32_t next = qtd->hw.next_qtd;
        ehci_qtd_free(bus, qtd);
        if (next == QTD_LIST_END) {
            qtd = NULL;
            break;
        }
        qtd = EHCI_ADDR2QTD(next);
        if (!qtd) {
            ehci_fault_stop(bus);
            break;
        }
    }

    if (qtd) ehci_fault_stop(bus);

    qh_sw->first_qtd = QTD_LIST_END;
}

static void ehci_qh_free(struct usbh_bus *bus, struct ehci_qh_hw *qh)
{
    size_t flags;
    struct ehci_qh_sw *qh_sw = EHCI_QH_SW(qh);
    if (!qh_sw) return;

    flags = usb_osal_enter_critical_section();
    ehci_qh_free_qtds(bus, qh);
    if (qh_sw->payload_lease_active || qh_sw->setup_lease_active) {
        usb_osal_leave_critical_section(flags);
        return;
    }
    if (qh_sw->urb) {
        qh_sw->urb->hcpriv = NULL;
        qh_sw->urb = NULL;
    }
    qh_sw->inuse = false;
    usb_osal_leave_critical_section(flags);
}

#if defined(CONFIG_USB_EHCI_DESC_DCACHE_ENABLE)
static inline void usb_ehci_qh_qtd_flush(struct ehci_qh_hw *qh)
{
    struct ehci_qtd_hw *qtd;
    struct ehci_qh_sw *qh_sw = EHCI_QH_SW(qh);

    if (!qh_sw) return;

    qtd = EHCI_ADDR2QTD(qh_sw->first_qtd);

    for (uint32_t visited = 0; qtd &&
         visited < CONFIG_USB_EHCI_QTD_NUM; ++visited) {
        if (!EHCI_QTD_SW(qtd)) return;
        usb_dcache_clean((uintptr_t)&qtd->hw, CONFIG_USB_EHCI_ALIGN_SIZE);
        struct ehci_qtd_hw *next = EHCI_ADDR2QTD(qtd->hw.next_qtd);
        if (next && !EHCI_QTD_SW(next)) return;
        qtd = next;
    }
    usb_dcache_clean((uintptr_t)&qh->hw, CONFIG_USB_EHCI_ALIGN_SIZE);
}
#else
#define usb_ehci_qh_qtd_flush(qh)
#endif

static inline void ehci_qh_add_head(struct ehci_qh_hw *head, struct ehci_qh_hw *n)
{
    n->hw.hlp = head->hw.hlp;
    usb_ehci_qh_qtd_flush(n);

    head->hw.hlp = QH_HLP_QH(n);
#if defined(CONFIG_USB_EHCI_DESC_DCACHE_ENABLE)
    usb_dcache_clean((uintptr_t)&head->hw, CONFIG_USB_EHCI_ALIGN_SIZE);
#endif
}

static inline int ehci_qh_remove(struct ehci_qh_hw *head,
                                 struct ehci_qh_hw *n)
{
    if (!EHCI_QH_SW(head) || !EHCI_QH_SW(n)) return -1;

    struct ehci_qh_hw *tmp = head;
    for (uint32_t visited = 0; visited <= CONFIG_USB_EHCI_QH_NUM; ++visited) {
        if (!EHCI_QH_SW(tmp)) return -1;
        struct ehci_qh_hw *next = EHCI_ADDR2QH(tmp->hw.hlp);
        if (!next || !EHCI_QH_SW(next)) return -1;
        if (next == n) {
#if defined(CONFIG_USB_EHCI_DESC_DCACHE_ENABLE)
            usb_dcache_invalidate((uintptr_t)&n->hw, CONFIG_USB_EHCI_ALIGN_SIZE);
#endif
            tmp->hw.hlp = n->hw.hlp;
#if defined(CONFIG_USB_EHCI_DESC_DCACHE_ENABLE)
            usb_dcache_clean((uintptr_t)&tmp->hw, CONFIG_USB_EHCI_ALIGN_SIZE);
#endif
            return 0;
        }
        tmp = next;
    }
    return -1;
}

static int ehci_caculate_smask(int binterval)
{
    int order, interval;

    interval = 1;
    while (binterval > 1) {
        interval *= 2;
        binterval--;
    }

    if (interval < 2) /* interval 1 */
        return 0xFF;
    if (interval < 4) /* interval 2 */
        return 0x55;
    if (interval < 8) /* interval 4 */
        return 0x22;
    for (order = 0; (interval > 1); order++) {
        interval >>= 1;
    }
    return (0x1 << (order % 8));
}

static void ehci_qh_fill(struct ehci_qh_hw *qh,
                         uint8_t dev_addr,
                         uint8_t ep_addr,
                         uint8_t ep_type,
                         uint16_t ep_mps,
                         uint8_t ep_mult,
                         uint8_t ep_interval,
                         uint8_t speed,
                         uint8_t hubaddr,
                         uint8_t hubport)
{
    uint32_t epchar = 0;
    uint32_t epcap = 0;

    /* QH endpoint characteristics:
     *
     * FIELD    DESCRIPTION
     * -------- -------------------------------
     * DEVADDR  Device address
     * I        Inactivate on Next Transaction
     * ENDPT    Endpoint number
     * EPS      Endpoint speed
     * DTC      Data toggle control
     * MAXPKT   Max packet size
     * C        Control endpoint
     * RL       NAK count reloaded
    */

    /* QH endpoint capabilities
     *
     * FIELD    DESCRIPTION
     * -------- -------------------------------
     * SSMASK   Interrupt Schedule Mask
     * SCMASK   Split Completion Mask
     * HUBADDR  Hub Address
     * PORT     Port number
     * MULT     High band width multiplier
     */

    epchar |= ((ep_addr & 0xf) << QH_EPCHAR_ENDPT_SHIFT);
    epchar |= (dev_addr << QH_EPCHAR_DEVADDR_SHIFT);
    epchar |= (ep_mps << QH_EPCHAR_MAXPKT_SHIFT);

    if (ep_type == USB_ENDPOINT_TYPE_CONTROL) {
        epchar |= QH_EPCHAR_DTC; /* toggle from qtd */
    }

    switch (speed) {
        case USB_SPEED_LOW:
            epchar |= QH_EPCHAR_EPS_LOW;
            __attribute__((fallthrough));
        case USB_SPEED_FULL:
            if (ep_type == USB_ENDPOINT_TYPE_CONTROL) {
                epchar |= QH_EPCHAR_C; /* for TT */
            }

            if (ep_type != USB_ENDPOINT_TYPE_INTERRUPT) {
                epchar |= (EHCI_TUNE_RL_TT << QH_EPCHAR_RL_SHIFT);
            }

            epcap |= QH_EPCAPS_MULT(EHCI_TUNE_MULT_TT);

            epcap |= QH_EPCAPS_HUBADDR(hubaddr);
            epcap |= QH_EPCAPS_PORT(hubport);

            if (ep_type == USB_ENDPOINT_TYPE_INTERRUPT) {
                epcap |= QH_EPCAPS_SSMASK(2);
                epcap |= QH_EPCAPS_SCMASK(0x78);
            }

            break;
        case USB_SPEED_HIGH:
            epchar |= QH_EPCHAR_EPS_HIGH;
            if (ep_type == USB_ENDPOINT_TYPE_CONTROL) {
                epchar |= (EHCI_TUNE_RL_HS << QH_EPCHAR_RL_SHIFT);

                epcap |= QH_EPCAPS_MULT(EHCI_TUNE_MULT_HS);
            } else if (ep_type == USB_ENDPOINT_TYPE_BULK) {
                epcap |= QH_EPCAPS_MULT(EHCI_TUNE_MULT_HS);
            } else {
                /* only for interrupt ep */
                epcap |= QH_EPCAPS_MULT(ep_mult);
                epcap |= ehci_caculate_smask(ep_interval);
            }
            break;

        default:
            break;
    }

    qh->hw.epchar = epchar;
    qh->hw.epcap = epcap;
}

static void ehci_qtd_bpl_fill(struct ehci_qtd_hw *qtd, uint32_t bufaddr, size_t buflen)
{
    uint32_t rest;

    qtd->hw.bpl[0] = bufaddr;
    rest = 0x1000 - (bufaddr & 0xfff);

    if (buflen < rest) {
        rest = buflen;
    } else {
        bufaddr += 0x1000;
        bufaddr &= ~0x0fff;

        for (int i = 1; rest < buflen && i < 5; i++) {
            qtd->hw.bpl[i] = bufaddr;
            bufaddr += 0x1000;

            if ((rest + 0x1000) < buflen) {
                rest += 0x1000;
            } else {
                rest = buflen;
            }
        }
    }
}

static void ehci_qtd_fill(struct ehci_qtd_hw *qtd, uint32_t bufaddr, size_t buflen, uint32_t token)
{
    /* qTD token
     *
     * FIELD    DESCRIPTION
     * -------- -------------------------------
     * STATUS   Status
     * PID      PID Code
     * CERR     Error Counter
     * CPAGE    Current Page
     * IOC      Interrupt on complete
     * NBYTES   Total Bytes to Transfer
     * TOGGLE   Data Toggle
     */

    qtd->hw.token = token;

    ehci_qtd_bpl_fill(qtd, bufaddr, buflen);
    EHCI_QTD_SW(qtd)->bufaddr = bufaddr;
    EHCI_QTD_SW(qtd)->length = buflen;
}

static int ehci_control_urb_init(struct usbh_bus *bus, struct usbh_urb *urb,
                                 uint32_t setup_iova,
                                 uint32_t payload_iova, uint32_t buflen)
{
    struct ehci_qh_hw *qh = (struct ehci_qh_hw *)urb->hcpriv;
    struct ehci_qtd_hw *qtd_setup = NULL;
    struct ehci_qtd_hw *qtd_data = NULL;
    struct ehci_qtd_hw *qtd_status = NULL;
    uint32_t token;
    size_t flags;

    qtd_setup = ehci_qtd_alloc(bus);
    qtd_status = ehci_qtd_alloc(bus);
    if (!qtd_setup || !qtd_status) {
        if (qtd_setup) ehci_qtd_free(bus, qtd_setup);
        if (qtd_status) ehci_qtd_free(bus, qtd_status);
        return -USB_ERR_NOMEM;
    }

    ehci_qh_fill(qh,
                 urb->hport->dev_addr,
                 urb->ep->bEndpointAddress,
                 USB_GET_ENDPOINT_TYPE(urb->ep->bmAttributes),
                 USB_GET_MAXPACKETSIZE(urb->ep->wMaxPacketSize),
                 0,
                 0,
                 urb->hport->speed,
                 urb->hport->parent->hub_addr,
                 urb->hport->port);

    /* fill setup qtd */
    token = QTD_TOKEN_STATUS_ACTIVE |
            QTD_TOKEN_PID_SETUP |
            ((uint32_t)EHCI_TUNE_CERR << QTD_TOKEN_CERR_SHIFT) |
            ((uint32_t)8 << QTD_TOKEN_NBYTES_SHIFT);

    ehci_qtd_fill(qtd_setup, setup_iova, 8, token);
    EHCI_QTD_SW(qtd_setup)->urb = urb;

    /* fill data qtd */
    if (urb->setup->wLength > 0) {
        qtd_data = ehci_qtd_alloc(bus);
        if (!qtd_data) {
            ehci_qtd_free(bus, qtd_setup);
            ehci_qtd_free(bus, qtd_status);
            return -USB_ERR_NOMEM;
        }

        if ((urb->setup->bmRequestType & 0x80) == 0x80) {
            token = QTD_TOKEN_PID_IN;
        } else {
            token = QTD_TOKEN_PID_OUT;
        }
        token |= QTD_TOKEN_STATUS_ACTIVE |
                 QTD_TOKEN_PID_OUT |
                 QTD_TOKEN_TOGGLE |
                 ((uint32_t)EHCI_TUNE_CERR << QTD_TOKEN_CERR_SHIFT) |
                 ((uint32_t)buflen << QTD_TOKEN_NBYTES_SHIFT);

        ehci_qtd_fill(qtd_data, payload_iova, buflen, token);
        EHCI_QTD_SW(qtd_data)->urb = urb;
        qtd_setup->hw.next_qtd = EHCI_PTR2ADDR(qtd_data);
        qtd_data->hw.next_qtd = EHCI_PTR2ADDR(qtd_status);
    } else {
        qtd_setup->hw.next_qtd = EHCI_PTR2ADDR(qtd_status);
    }

    /* fill status qtd */
    if ((urb->setup->bmRequestType & 0x80) == 0x80) {
        token = QTD_TOKEN_PID_OUT;
    } else {
        token = QTD_TOKEN_PID_IN;
    }
    token |= QTD_TOKEN_STATUS_ACTIVE |
             QTD_TOKEN_TOGGLE |
             QTD_TOKEN_IOC |
             ((uint32_t)EHCI_TUNE_CERR << QTD_TOKEN_CERR_SHIFT) |
             ((uint32_t)0 << QTD_TOKEN_NBYTES_SHIFT);

    ehci_qtd_fill(qtd_status, 0, 0, token);
    EHCI_QTD_SW(qtd_status)->urb = urb;
    qtd_status->hw.next_qtd = QTD_LIST_END;

    flags = usb_osal_enter_critical_section();

    /* record qh first qtd */
    EHCI_QH_SW(qh)->first_qtd = EHCI_PTR2ADDR(qtd_setup);

    /* update qh first qtd */
    qh->hw.curr_qtd = EHCI_PTR2ADDR(qtd_setup);
    qh->hw.overlay.next_qtd = EHCI_PTR2ADDR(qtd_setup);
    qh->hw.overlay.token = 0;

    if (urb->hport->dev_addr == 0) {
        USB_LOG_ERR("EHCI init req=%u qh=%x qtd=%x next=%x\r\n",
                    (unsigned int)urb->setup->bRequest,
                    (unsigned int)ehci_dma_ptr_to_addr(qh),
                    (unsigned int)EHCI_QH_SW(qh)->first_qtd,
                    (unsigned int)qh->hw.overlay.next_qtd);
    }

    if (!EHCI_QH_SW(qh)->urb) {
        EHCI_QH_SW(qh)->urb = urb;
        ehci_qh_add_head(g_async_qh_head[bus->hcd.hcd_id], qh);
    } else {
        usb_ehci_qh_qtd_flush(qh);
    }

    usb_osal_leave_critical_section(flags);
    return 0;
}

static int ehci_bulk_urb_init(struct usbh_bus *bus, struct usbh_urb *urb,
                             uint32_t buffer_iova, uint32_t buflen)
{
    struct ehci_qh_hw *qh = (struct ehci_qh_hw *)urb->hcpriv;
    struct ehci_qtd_hw *qtd = NULL;
    struct ehci_qtd_hw *first_qtd = NULL;
    struct ehci_qtd_hw *prev_qtd = NULL;
    uint32_t xfer_len = 0;
    uint32_t token;
    size_t flags;

    while (1) {
        qtd = ehci_qtd_alloc(bus);
        if (!qtd) {
            ehci_qtd_chain_free(bus, first_qtd);
            return -USB_ERR_NOMEM;
        }

        if (buflen > 0x4000) {
            xfer_len = 0x4000;
            buflen -= 0x4000;
        } else {
            xfer_len = buflen;
            buflen = 0;
        }

        if (urb->ep->bEndpointAddress & 0x80) {
            token = QTD_TOKEN_PID_IN;
        } else {
            token = QTD_TOKEN_PID_OUT;
        }

        token |= QTD_TOKEN_STATUS_ACTIVE |
                 ((uint32_t)EHCI_TUNE_CERR << QTD_TOKEN_CERR_SHIFT) |
                 ((uint32_t)xfer_len << QTD_TOKEN_NBYTES_SHIFT);

        if (buflen == 0) {
            token |= QTD_TOKEN_IOC;
        }

        ehci_qtd_fill(qtd, buffer_iova, xfer_len, token);
        EHCI_QTD_SW(qtd)->urb = urb;
        qtd->hw.next_qtd = QTD_LIST_END;
        buffer_iova += xfer_len;

        if (prev_qtd) {
            prev_qtd->hw.next_qtd = EHCI_PTR2ADDR(qtd);
        } else {
            first_qtd = qtd;
        }
        prev_qtd = qtd;

        if (buflen == 0) {
            break;
        }
    }

    ehci_qh_fill(qh,
                 urb->hport->dev_addr,
                 urb->ep->bEndpointAddress,
                 USB_GET_ENDPOINT_TYPE(urb->ep->bmAttributes),
                 USB_GET_MAXPACKETSIZE(urb->ep->wMaxPacketSize),
                 0,
                 0,
                 urb->hport->speed,
                 urb->hport->parent->hub_addr,
                 urb->hport->port);

    flags = usb_osal_enter_critical_section();

    /* record qh first qtd */
    EHCI_QH_SW(qh)->first_qtd = EHCI_PTR2ADDR(first_qtd);

    /* update qh first qtd */
    qh->hw.curr_qtd = EHCI_PTR2ADDR(first_qtd);
    qh->hw.overlay.next_qtd = EHCI_PTR2ADDR(first_qtd);
    qh->hw.overlay.token = urb->data_toggle ? QTD_TOKEN_TOGGLE : 0;

    if (!EHCI_QH_SW(qh)->urb) {
        EHCI_QH_SW(qh)->urb = urb;
        ehci_qh_add_head(g_async_qh_head[bus->hcd.hcd_id], qh);
    } else {
        usb_ehci_qh_qtd_flush(qh);
    }

    usb_osal_leave_critical_section(flags);
    return 0;
}

static int ehci_intr_urb_init(struct usbh_bus *bus, struct usbh_urb *urb,
                              uint32_t buffer_iova, uint32_t buflen)
{
    struct ehci_qh_hw *qh = (struct ehci_qh_hw *)urb->hcpriv;
    struct ehci_qtd_hw *qtd = NULL;
    struct ehci_qtd_hw *first_qtd = NULL;
    struct ehci_qtd_hw *prev_qtd = NULL;
    uint32_t xfer_len = 0;
    uint32_t token;
    size_t flags;

    while (1) {
        qtd = ehci_qtd_alloc(bus);
        if (!qtd) {
            ehci_qtd_chain_free(bus, first_qtd);
            return -USB_ERR_NOMEM;
        }

        if (buflen > 0x4000) {
            xfer_len = 0x4000;
            buflen -= 0x4000;
        } else {
            xfer_len = buflen;
            buflen = 0;
        }

        if (urb->ep->bEndpointAddress & 0x80) {
            token = QTD_TOKEN_PID_IN;
        } else {
            token = QTD_TOKEN_PID_OUT;
        }

        token |= QTD_TOKEN_STATUS_ACTIVE |
                 ((uint32_t)EHCI_TUNE_CERR << QTD_TOKEN_CERR_SHIFT) |
                 ((uint32_t)xfer_len << QTD_TOKEN_NBYTES_SHIFT);

        if (buflen == 0) {
            token |= QTD_TOKEN_IOC;
        }

        ehci_qtd_fill(qtd, buffer_iova, xfer_len, token);
        EHCI_QTD_SW(qtd)->urb = urb;
        qtd->hw.next_qtd = QTD_LIST_END;
        buffer_iova += xfer_len;

        if (prev_qtd) {
            prev_qtd->hw.next_qtd = EHCI_PTR2ADDR(qtd);
        } else {
            first_qtd = qtd;
        }
        prev_qtd = qtd;

        if (buflen == 0) {
            break;
        }
    }

    ehci_qh_fill(qh,
                 urb->hport->dev_addr,
                 urb->ep->bEndpointAddress,
                 USB_GET_ENDPOINT_TYPE(urb->ep->bmAttributes),
                 USB_GET_MAXPACKETSIZE(urb->ep->wMaxPacketSize),
                 USB_GET_MULT(urb->ep->wMaxPacketSize) + 1,
                 urb->ep->bInterval,
                 urb->hport->speed,
                 urb->hport->parent->hub_addr,
                 urb->hport->port);

    flags = usb_osal_enter_critical_section();

    /* record qh first qtd */
    EHCI_QH_SW(qh)->first_qtd = EHCI_PTR2ADDR(first_qtd);

    /* update qh first qtd */
    qh->hw.curr_qtd = EHCI_PTR2ADDR(first_qtd);
    qh->hw.overlay.next_qtd = EHCI_PTR2ADDR(first_qtd);
    qh->hw.overlay.token = urb->data_toggle ? QTD_TOKEN_TOGGLE : 0;

    if (!EHCI_QH_SW(qh)->urb) {
        EHCI_QH_SW(qh)->urb = urb;
        ehci_qh_add_head(g_periodic_qh_head[bus->hcd.hcd_id], qh);
    } else {
        usb_ehci_qh_qtd_flush(qh);
    }

    usb_osal_leave_critical_section(flags);
    return 0;
}

static void ehci_urb_waitup(struct usbh_bus *bus, struct usbh_urb *urb)
{
    static uint32_t wake_diag_count;
    struct ehci_qh_hw *qh = (struct ehci_qh_hw *)urb->hcpriv;

    (void)bus;

    if (urb->errorcode == -USB_ERR_TIMEOUT) {
        urb->timeout = 0;
        usb_osal_sem_reset(EHCI_QH_SW(qh)->waitsem);
        return;
    }

    if (urb->timeout) {
        urb->timeout = 0;
        int give_status = usb_osal_sem_give(EHCI_QH_SW(qh)->waitsem);
        if (wake_diag_count < 8U) {
            USB_LOG_INFO("EHCI URB wake sem result=%d urb=%d actual=%u\r\n",
                         give_status, urb->errorcode,
                         (unsigned int)urb->actual_length);
            ++wake_diag_count;
        }
        return;
    }

    if (urb->complete) {
        if (urb->errorcode < 0) {
            urb->complete(urb->arg, urb->errorcode);
        } else {
            urb->complete(urb->arg, urb->actual_length);
        }
    }
}

/* The Ring 3 IRQ service serializes schedule scans with URB submission, but
 * completion callbacks may submit another URB and therefore must run after
 * that lock is released. Synchronous waiters can still be signaled in place. */
static void ehci_urb_waitup_deferred(
    struct usbh_bus *bus, struct usbh_urb *urb,
    struct usbh_urb **deferred, size_t *deferred_count)
{
    if (urb->timeout != 0) {
        ehci_urb_waitup(bus, urb);
        return;
    }
    if (!deferred || !deferred_count ||
        *deferred_count >= CONFIG_USB_EHCI_QH_NUM) {
        urb->errorcode = -USB_ERR_NOMEM;
        ehci_fault_stop(bus);
        return;
    }
    deferred[(*deferred_count)++] = urb;
}

static int ehci_qh_scan_qtds(struct usbh_bus *bus, struct ehci_qh_hw *qhead, struct ehci_qh_hw *qh)
{
    struct ehci_qtd_hw *qtd;
    struct ehci_qh_sw *qh_sw = EHCI_QH_SW(qh);
    struct usbh_urb *urb;

    (void)bus;
    (void)qhead;

    if (!qh_sw || !qh_sw->urb) return -1;
    urb = qh_sw->urb;
    qtd = EHCI_ADDR2QTD(qh_sw->first_qtd);

    if (!qtd) return -1;
    for (uint32_t visited = 0; visited < CONFIG_USB_EHCI_QTD_NUM; ++visited) {
        struct ehci_qtd_sw *qtd_sw = EHCI_QTD_SW(qtd);
        if (!qtd_sw || !qtd_sw->inuse || qtd_sw->urb != urb) return -1;
        uint32_t remaining =
            (qtd->hw.token & QTD_TOKEN_NBYTES_MASK) >>
            QTD_TOKEN_NBYTES_SHIFT;
        if (remaining > qtd_sw->length) return -1;
        uint32_t transferred = qtd_sw->length - remaining;
        if (transferred > UINT32_MAX - urb->actual_length) return -1;
        urb->actual_length += transferred;

        uint32_t next = qtd->hw.next_qtd;
        if (next == QTD_LIST_END) return 0;
        qtd = EHCI_ADDR2QTD(next);
        if (!qtd) return -1;
    }
    return -1;
}

static void ehci_check_qh(struct usbh_bus *bus, struct ehci_qh_hw *qhead,
                          struct ehci_qh_hw *qh,
                          struct usbh_urb **deferred,
                          size_t *deferred_count)
{
    static uint32_t completion_diag_count;
    static uint32_t skipped_diag_count;
    struct usbh_urb *urb;
    struct ehci_qtd_hw *qtd;
    uint32_t token;
    uint32_t visited = 0;

    struct ehci_qh_sw *qh_sw = EHCI_QH_SW(qh);
    if (!qh_sw) return;
    urb = qh_sw->urb;
    if (!urb || urb->errorcode != -USB_ERR_BUSY) {
        if (urb && skipped_diag_count < 8U) {
            USB_LOG_INFO("EHCI QH skip result=%d first=0x%08x token=0x%08x\r\n",
                         urb->errorcode,
                         (unsigned int)qh_sw->first_qtd,
                         (unsigned int)qh->hw.overlay.token);
            ++skipped_diag_count;
        }
        return;
    }

    qtd = EHCI_ADDR2QTD(qh_sw->first_qtd);

    if (qtd == NULL) {
        return;
    }

    while (qtd && visited < CONFIG_USB_EHCI_QTD_NUM) {
        struct ehci_qtd_sw *qtd_sw = EHCI_QTD_SW(qtd);
        if (!qtd_sw || !qtd_sw->inuse || qtd_sw->urb != urb) return;
#if defined(CONFIG_USB_EHCI_DESC_DCACHE_ENABLE)
        usb_dcache_invalidate((uintptr_t)&qtd->hw, CONFIG_USB_EHCI_ALIGN_SIZE);
#endif
        token = qtd->hw.token;

        if (token & QTD_TOKEN_STATUS_ACTIVE) {
            return;
        }

        uint32_t next = qtd->hw.next_qtd;
        ++visited;
        if (next == QTD_LIST_END) {
            qtd = NULL;
            break;
        }
        qtd = EHCI_ADDR2QTD(next);
        if (!qtd) {
            urb->errorcode = -USB_ERR_IO;
            ehci_fault_stop(bus);
            ehci_urb_waitup_deferred(bus, urb, deferred, deferred_count);
            return;
        }
    }
    if (qtd) {
        urb->errorcode = -USB_ERR_IO;
        ehci_fault_stop(bus);
        ehci_urb_waitup_deferred(bus, urb, deferred, deferred_count);
        return;
    }

    urb->data_toggle = (qh->hw.overlay.token & QTD_TOKEN_TOGGLE) != 0;

    if ((token & QTD_TOKEN_STATUS_ERRORS) == 0) {
        urb->errorcode = 0;
    } else {
        if (token & QTD_TOKEN_STATUS_BABBLE) {
            urb->errorcode = -USB_ERR_BABBLE;
            urb->data_toggle = 0;
        } else if (token & (QTD_TOKEN_STATUS_DBERR | QTD_TOKEN_STATUS_XACTERR)) {
            urb->errorcode = -USB_ERR_IO;
        } else if (token & QTD_TOKEN_STATUS_HALTED) {
            urb->errorcode = -USB_ERR_STALL;
            urb->data_toggle = 0;
        }
    }

    if (ehci_qh_scan_qtds(bus, qhead, qh) != 0) {
        urb->errorcode = -USB_ERR_IO;
        ehci_fault_stop(bus);
        ehci_urb_waitup_deferred(bus, urb, deferred, deferred_count);
        return;
    }

    if (completion_diag_count < 8U) {
        USB_LOG_INFO("EHCI URB complete result=%d actual=%u token=0x%08x\r\n",
                     urb->errorcode, (unsigned int)urb->actual_length,
                     (unsigned int)token);
        ++completion_diag_count;
    }

    ehci_qh_free_qtds(bus, qh);
    if (ehci_descriptor_sync_for_device(bus->hcd.hcd_id) != 0) {
        ehci_fault_stop(bus);
        urb->errorcode = -USB_ERR_IO;
    }
    if (urb->timeout == 0 && !ehci_faulted[bus->hcd.hcd_id] &&
        ehci_urb_dma_finish(bus, urb, qh, urb->errorcode == 0) != 0)
        urb->errorcode = -USB_ERR_IO;
    ehci_urb_waitup_deferred(bus, urb, deferred, deferred_count);
}

static int usbh_reset_port(struct usbh_bus *bus, const uint8_t port)
{
    volatile uint32_t timeout = 0;
    uint32_t regval;

#if defined(CONFIG_USB_EHCI_HPMICRO) && CONFIG_USB_EHCI_HPMICRO
    if ((*(volatile uint32_t *)(bus->hcd.reg_base + 0x224) & 0xc0) == (2 << 6)) { /* Hardcode for hpm */
        EHCI_HCOR->portsc[port - 1] |= (1 << 29);
    } else {
        EHCI_HCOR->portsc[port - 1] &= ~(1 << 29);
    }
#endif
    regval = EHCI_HCOR->portsc[port - 1];
    regval &= ~EHCI_PORTSC_PE;
    regval |= EHCI_PORTSC_RESET;
    EHCI_HCOR->portsc[port - 1] = regval;
    usb_osal_msleep(55);

    EHCI_HCOR->portsc[port - 1] &= ~EHCI_PORTSC_RESET;
    while ((EHCI_HCOR->portsc[port - 1] & EHCI_PORTSC_RESET) != 0) {
        usb_osal_msleep(1);
        timeout++;
        if (timeout > 100) {
            USB_LOG_ERR("EHCI port reset timeout port=%u PORTSC=0x%08x\r\n",
                        port, EHCI_HCOR->portsc[port - 1]);
            return -USB_ERR_TIMEOUT;
        }
    }

    return 0;
}

extern void usb_hc_low_level_init(struct usbh_bus *bus);
extern void usb_hc_low_level_deinit(struct usbh_bus *bus);

static int ehci_roothub_mark_port_changed(struct usbh_bus *bus,
                                          uint8_t port_index)
{
    if (!bus || bus->hcd.hcd_id >= CONFIG_USBHOST_MAX_BUS ||
        port_index >= g_ehci_hcd[bus->hcd.hcd_id].n_ports ||
        port_index >= 15U)
        return 0;

    struct usbh_hub *roothub = &bus->hcd.roothub;
    if (!roothub->int_buffer) return 0;

    size_t flags = usb_osal_enter_critical_section();
    uint16_t bitmap = (uint16_t)roothub->int_buffer[0] |
                      ((uint16_t)roothub->int_buffer[1] << 8);
    bitmap |= (uint16_t)(1U << (port_index + 1U));
    roothub->int_buffer[0] = (uint8_t)bitmap;
    roothub->int_buffer[1] = (uint8_t)(bitmap >> 8);
    usb_osal_leave_critical_section(flags);

    return 1;
}

__WEAK void usb_hc_low_level2_init(struct usbh_bus *bus)
{
    (void)bus;
}

int usb_hc_init(struct usbh_bus *bus)
{
    if (!bus || bus->hcd.hcd_id >= CONFIG_USBHOST_MAX_BUS) {
        return -USB_ERR_INVAL;
    }
    uint8_t busid = bus->hcd.hcd_id;
    if (ehci_initialized[busid] || ehci_dma_allocated[busid]) {
        return -USB_ERR_BUSY;
    }
    if (!ehci_dma_binding[busid].ops) return -USB_ERR_NOTSUPP;
    if (ehci_dma_binding[busid].ops->set_bus_master(
            ehci_dma_binding[busid].context, false) != 0)
        return -USB_ERR_IO;
    ehci_faulted[busid] = false;
    ehci_controller_touched[busid] = false;

    struct ehci_qh_hw *qh;
    struct ehci_qtd_hw *qtd;

    volatile uint32_t timeout = 0;
    uint32_t regval;

    bus->hcd.roothub.speed = USB_SPEED_HIGH;

    memset(&g_ehci_hcd[busid], 0, sizeof(struct ehci_hcd));
    int alloc_rc = ehci_descriptor_region_allocate(busid);
    if (alloc_rc != 0) return alloc_rc;
    memset(ehci_qh_sw_pool[busid], 0,
           sizeof(struct ehci_qh_sw) * CONFIG_USB_EHCI_QH_NUM);
    memset(ehci_qtd_sw_pool[busid], 0,
           sizeof(struct ehci_qtd_sw) * CONFIG_USB_EHCI_QTD_NUM);

    for (uint8_t index = 0; index < CONFIG_USB_EHCI_QH_NUM; index++) {
        qh = &ehci_qh_pool[busid][index];
        if ((uintptr_t)&qh->hw % 32) {
            USB_LOG_ERR("struct ehci_qh_hw is not align 32\r\n");
            return -USB_ERR_INVAL;
        }
    }

    for (uint8_t index = 0; index < CONFIG_USB_EHCI_QTD_NUM; index++) {
        qtd = &ehci_qtd_pool[busid][index];
        if ((uintptr_t)&qtd->hw % 32) {
            USB_LOG_ERR("struct ehci_qtd_hw is not align 32\r\n");
            return -USB_ERR_INVAL;
        }
    }

    g_ehci_hcd[busid].iaad_sem = usb_osal_sem_create(0);
    USB_ASSERT(g_ehci_hcd[busid].iaad_sem != NULL);
    g_ehci_hcd[busid].iaad_mutex = usb_osal_mutex_create();
    USB_ASSERT(g_ehci_hcd[busid].iaad_mutex != NULL);
    USB_LOG_INFO("EHCI iaad mutex=%llx\r\n",
                 (unsigned long long)(uintptr_t)
                     g_ehci_hcd[busid].iaad_mutex);

    for (uint8_t index = 0; index < CONFIG_USB_EHCI_QH_NUM; index++) {
        qh = &ehci_qh_pool[busid][index];
        ehci_qh_sw_pool[busid][index].waitsem =
            usb_osal_sem_create(0);
        USB_ASSERT(ehci_qh_sw_pool[busid][index].waitsem != NULL);
    }

    memset(g_async_qh_head[busid], 0, sizeof(struct ehci_qh_hw));
    g_async_qh_head[busid]->hw.hlp = QH_HLP_QH(g_async_qh_head[busid]);
    g_async_qh_head[busid]->hw.epchar = QH_EPCHAR_H;
    g_async_qh_head[busid]->hw.overlay.next_qtd = QTD_LIST_END;
    g_async_qh_head[busid]->hw.overlay.alt_next_qtd = QTD_LIST_END;
    g_async_qh_head[busid]->hw.overlay.token = QTD_TOKEN_STATUS_HALTED;
    memset(&g_async_qh_head_sw[busid], 0, sizeof(g_async_qh_head_sw[busid]));
    g_async_qh_head_sw[busid].first_qtd = QTD_LIST_END;

    memset(g_framelist[busid], 0, sizeof(uint32_t) * CONFIG_USB_EHCI_FRAME_LIST_SIZE);

    memset(g_periodic_qh_head[busid], 0, sizeof(struct ehci_qh_hw));
    g_periodic_qh_head[busid]->hw.hlp = QH_HLP_END;
    g_periodic_qh_head[busid]->hw.epchar = QH_EPCAPS_SSMASK(1);
    g_periodic_qh_head[busid]->hw.overlay.next_qtd = QTD_LIST_END;
    g_periodic_qh_head[busid]->hw.overlay.alt_next_qtd = QTD_LIST_END;
    g_periodic_qh_head[busid]->hw.overlay.token = QTD_TOKEN_STATUS_HALTED;
    memset(&g_periodic_qh_head_sw[busid], 0, sizeof(g_periodic_qh_head_sw[busid]));
    g_periodic_qh_head_sw[busid].first_qtd = QTD_LIST_END;

    for (uint32_t i = 0; i < CONFIG_USB_EHCI_FRAME_LIST_SIZE; i++) {
        g_framelist[busid][i] = QH_HLP_QH(g_periodic_qh_head[busid]);
    }

#if defined(CONFIG_USB_EHCI_DESC_DCACHE_ENABLE)
    usb_dcache_clean((uintptr_t)&g_async_qh_head[busid]->hw, CONFIG_USB_EHCI_ALIGN_SIZE);
    usb_dcache_clean((uintptr_t)&g_periodic_qh_head[busid]->hw, CONFIG_USB_EHCI_ALIGN_SIZE);
    usb_dcache_clean((uintptr_t)g_framelist[busid], sizeof(uint32_t) * CONFIG_USB_EHCI_FRAME_LIST_SIZE);
#endif

    if (!ehci_dma_ptr_to_addr(g_async_qh_head[busid]) ||
        !ehci_dma_ptr_to_addr(g_periodic_qh_head[busid]) ||
        !ehci_dma_ptr_to_addr(g_framelist[busid]) ||
        ehci_descriptor_sync_for_device(busid) != 0) {
        return -USB_ERR_IO;
    }

    usb_hc_low_level_init(bus);
    ehci_controller_touched[busid] = true;

    struct ehci_hccr *hccr = EHCI_HCCR;
    uint32_t hcsparams = hccr->hcsparams;
    uint32_t port_count =
        (hcsparams & EHCI_HCSPARAMS_NPORTS_MASK) >>
        EHCI_HCSPARAMS_NPORTS_SHIFT;
    uint8_t caplength = hccr->caplength;
    size_t port_route_bytes = (port_count * 4U + 7U) / 8U;
    size_t minimum_caplength =
        offsetof(struct ehci_hccr, hcspportroute) + port_route_bytes;

    USB_LOG_DBG("EHCI HCIVERSION:0x%04x\r\n",
                (unsigned int)hccr->hciversion);
    USB_LOG_DBG("EHCI HCSPARAMS:0x%06x\r\n", (unsigned int)hcsparams);
    USB_LOG_DBG("EHCI HCCPARAMS:0x%04x\r\n",
                (unsigned int)hccr->hccparams);
    if ((caplength & 3U) || caplength < minimum_caplength) {
        USB_LOG_ERR("EHCI invalid CAPLENGTH 0x%02x (minimum 0x%02x)\r\n",
                    (unsigned int)caplength,
                    (unsigned int)minimum_caplength);
        return -USB_ERR_INVAL;
    }

    g_ehci_hcd[bus->hcd.hcd_id].ppc =
        (hcsparams & EHCI_HCSPARAMS_PPC) != 0;
    g_ehci_hcd[bus->hcd.hcd_id].n_ports = (uint8_t)port_count;
    g_ehci_hcd[bus->hcd.hcd_id].n_cc =
        (hcsparams & EHCI_HCSPARAMS_NCC_MASK) >>
        EHCI_HCSPARAMS_NCC_SHIFT;
    g_ehci_hcd[bus->hcd.hcd_id].n_pcc =
        (hcsparams & EHCI_HCSPARAMS_NPCC_MASK) >>
        EHCI_HCSPARAMS_NPCC_SHIFT;
    g_ehci_hcd[bus->hcd.hcd_id].has_tt = g_ehci_hcd[bus->hcd.hcd_id].n_cc ? false : true;
    g_ehci_hcd[bus->hcd.hcd_id].hcor_offset = caplength;

    USB_LOG_DBG("EHCI ppc:%u, n_ports:%u, n_cc:%u, n_pcc:%u\r\n",
                (unsigned int)g_ehci_hcd[bus->hcd.hcd_id].ppc,
                (unsigned int)g_ehci_hcd[bus->hcd.hcd_id].n_ports,
                (unsigned int)g_ehci_hcd[bus->hcd.hcd_id].n_cc,
                (unsigned int)g_ehci_hcd[bus->hcd.hcd_id].n_pcc);

    USB_LOG_DBG("EHCI init stage: issuing controller reset\r\n");
    EHCI_HCOR->usbcmd &= ~EHCI_USBCMD_RUN;
    usb_osal_msleep(2);
    EHCI_HCOR->usbcmd |= EHCI_USBCMD_HCRESET;
    while (EHCI_HCOR->usbcmd & EHCI_USBCMD_HCRESET) {
        usb_osal_msleep(1);
        timeout++;
        if (timeout > 100) {
            return -USB_ERR_TIMEOUT;
        }
    }
    USB_LOG_DBG("EHCI init stage: controller reset complete\r\n");

    EHCI_HCOR->usbintr = 0;
    EHCI_HCOR->usbsts = EHCI_HCOR->usbsts;

    usb_hc_low_level2_init(bus);

    /* Set the Current Asynchronous List Address. */
    EHCI_HCOR->asynclistaddr = EHCI_PTR2ADDR(g_async_qh_head[busid]);
    /* Set the Periodic Frame List Base Address. */
    EHCI_HCOR->periodiclistbase = EHCI_PTR2ADDR(g_framelist[busid]);

    regval = EHCI_HCOR->usbcmd;
    regval &= ~(EHCI_USBCMD_ITHRE_MASK | EHCI_USBCMD_FLSIZE_MASK);
#if CONFIG_USB_EHCI_FRAME_LIST_SIZE == 1024
    regval |= EHCI_USBCMD_FLSIZE_1024;
#elif CONFIG_USB_EHCI_FRAME_LIST_SIZE == 512
    regval |= EHCI_USBCMD_FLSIZE_512;
#elif CONFIG_USB_EHCI_FRAME_LIST_SIZE == 256
    regval |= EHCI_USBCMD_FLSIZE_256;
#else
#error Unsupported frame size list size
#endif

#if !defined(CONFIG_USB_EHCI_HPMICRO) || !CONFIG_USB_EHCI_HPMICRO
    regval |= EHCI_USBCMD_ITHRE_1MF;
#endif
    regval |= EHCI_USBCMD_ASEN;
    regval |= EHCI_USBCMD_PSEN;
#ifdef CONFIG_USB_EHCI_WITH_OHCI
    if (g_ehci_hcd[bus->hcd.hcd_id].has_tt) {
        USB_LOG_INFO("EHCI uses tt for ls/fs device, so cannot enable this macro\r\n");
        return -USB_ERR_INVAL;
    }
#endif
    if (ehci_dma_binding[busid].ops->set_bus_master(
            ehci_dma_binding[busid].context, true) != 0)
        return -USB_ERR_IO;
    regval |= EHCI_USBCMD_RUN;
    EHCI_HCOR->usbcmd = regval;
    USB_LOG_DBG("EHCI init stage: waiting for controller run state\r\n");

#ifdef CONFIG_USB_EHCI_CONFIGFLAG
    EHCI_HCOR->configflag = EHCI_CONFIGFLAG;
#endif
    /* Wait for the EHCI to run (no longer report halted) */
    timeout = 0;
    while (EHCI_HCOR->usbsts & EHCI_USBSTS_HALTED) {
        usb_osal_msleep(1);
        timeout++;
        if (timeout > 100) {
            EHCI_HCOR->usbintr = 0;
            EHCI_HCOR->usbcmd &= ~(EHCI_USBCMD_ASEN | EHCI_USBCMD_PSEN |
                                   EHCI_USBCMD_RUN);
            timeout = 0;
            while ((EHCI_HCOR->usbsts &
                    (EHCI_USBSTS_PSS | EHCI_USBSTS_ASS)) ||
                   !(EHCI_HCOR->usbsts & EHCI_USBSTS_HALTED)) {
                usb_osal_msleep(1);
                if (++timeout > 100) return -USB_ERR_TIMEOUT;
            }
            EHCI_HCOR->usbcmd |= EHCI_USBCMD_HCRESET;
            timeout = 0;
            while (EHCI_HCOR->usbcmd & EHCI_USBCMD_HCRESET) {
                usb_osal_msleep(1);
                if (++timeout > 100) return -USB_ERR_TIMEOUT;
            }
            if (ehci_dma_binding[busid].ops->set_bus_master(
                    ehci_dma_binding[busid].context, false) != 0)
                return -USB_ERR_IO;
            return -USB_ERR_TIMEOUT;
        }
    }
    USB_LOG_DBG("EHCI init stage: controller running\r\n");

    if (g_ehci_hcd[bus->hcd.hcd_id].ppc) {
        for (uint8_t port = 0; port < g_ehci_hcd[bus->hcd.hcd_id].n_ports; port++) {
            regval = EHCI_HCOR->portsc[port];
            regval |= EHCI_PORTSC_PP;
            regval &= ~(EHCI_PORTSC_CSC | EHCI_PORTSC_PEC | EHCI_PORTSC_OCC);
            EHCI_HCOR->portsc[port] = regval;
        }
    }

    if (g_ehci_hcd[bus->hcd.hcd_id].has_tt) {
        USB_LOG_DBG("EHCI uses tt for ls/fs device\r\n");
    } else {
#ifdef CONFIG_USB_EHCI_WITH_OHCI
        USB_LOG_INFO("EHCI uses companion controller for ls/fs device\r\n");
        ohci_init(bus);
#else
        USB_LOG_WRN("Do not enable companion controller, you should use a hub to support ls/fs device\r\n");
#endif
    }

    /* Enable EHCI interrupts. */
    EHCI_HCOR->usbintr = EHCI_USBIE_INT | EHCI_USBIE_ERR | EHCI_USBIE_PCD | EHCI_USBIE_FATAL | EHCI_USBIE_IAA;
    ehci_initialized[bus->hcd.hcd_id] = true;

    /* Connections may have happened before the host worker enabled PCD.
     * Preserve those port-change bits for the hub worker instead of relying
     * on a second hardware edge that may never arrive. */
    int root_port_changed = 0;
    for (uint8_t port = 0; port < g_ehci_hcd[busid].n_ports; ++port) {
        uint32_t portsc = EHCI_HCOR->portsc[port];
        bool child_connected = bus->hcd.roothub.child[port].connected;
        bool live_connected = (portsc & EHCI_PORTSC_CCS) != 0;
        USB_LOG_INFO("EHCI initial root port=%u portsc=%x child=%u\r\n",
                     (unsigned int)(port + 1U), (unsigned int)portsc,
                     child_connected ? 1U : 0U);
        if ((portsc & EHCI_PORTSC_CSC) ||
            (live_connected != child_connected))
            root_port_changed |= ehci_roothub_mark_port_changed(bus, port);
    }
    if (root_port_changed)
        usbh_hub_thread_wakeup(&bus->hcd.roothub);

    USB_LOG_INFO("EHCI host controller initialized; root-port scan complete "
                 "(ports=%u)\r\n",
                 (unsigned int)g_ehci_hcd[bus->hcd.hcd_id].n_ports);
    USB_LOG_ERR("EHCI init end cmd=%x sts=%x intr=%x\r\n",
                (unsigned int)EHCI_HCOR->usbcmd,
                (unsigned int)EHCI_HCOR->usbsts,
                (unsigned int)EHCI_HCOR->usbintr);
    return 0;
}

int usb_hc_deinit(struct usbh_bus *bus)
{
    USB_LOG_ERR("EHCI deinit entry bus=%u\r\n",
                bus ? (unsigned int)bus->hcd.hcd_id : UINT32_MAX);
    if (!bus || bus->hcd.hcd_id >= CONFIG_USBHOST_MAX_BUS ||
        (!ehci_initialized[bus->hcd.hcd_id] &&
         !ehci_dma_allocated[bus->hcd.hcd_id])) {
        return -USB_ERR_NOTSUPP;
    }
    volatile uint32_t timeout = 0;
    uint32_t regval;

    if (ehci_controller_touched[bus->hcd.hcd_id]) {
        EHCI_HCOR->usbintr = 0;

        regval = EHCI_HCOR->usbcmd;
        regval &= ~EHCI_USBCMD_ASEN;
        regval &= ~EHCI_USBCMD_PSEN;
        regval &= ~EHCI_USBCMD_RUN;
        EHCI_HCOR->usbcmd = regval;

        while ((EHCI_HCOR->usbsts &
                (EHCI_USBSTS_PSS | EHCI_USBSTS_ASS)) ||
               ((EHCI_HCOR->usbsts & EHCI_USBSTS_HALTED) == 0)) {
            usb_osal_msleep(1);
            timeout++;
            if (timeout > 100) return -USB_ERR_TIMEOUT;
        }

        if (g_ehci_hcd[bus->hcd.hcd_id].ppc) {
            for (uint8_t port = 0;
                 port < g_ehci_hcd[bus->hcd.hcd_id].n_ports; port++) {
                regval = EHCI_HCOR->portsc[port];
                regval &= ~EHCI_PORTSC_PP;
                EHCI_HCOR->portsc[port] = regval;
            }
        }

#ifdef CONFIG_USB_EHCI_CONFIGFLAG
        EHCI_HCOR->configflag = 0;
#endif

        EHCI_HCOR->usbsts = EHCI_HCOR->usbsts;
        EHCI_HCOR->usbcmd |= EHCI_USBCMD_HCRESET;

        timeout = 0;
        while (EHCI_HCOR->usbcmd & EHCI_USBCMD_HCRESET) {
            usb_osal_msleep(1);
            if (++timeout > 100) return -USB_ERR_TIMEOUT;
        }
    }

    if (ehci_dma_binding[bus->hcd.hcd_id].ops &&
        ehci_dma_binding[bus->hcd.hcd_id].ops->set_bus_master(
            ehci_dma_binding[bus->hcd.hcd_id].context, false) != 0)
        return -USB_ERR_IO;

    for (uint32_t index = 0; ehci_initialized[bus->hcd.hcd_id] &&
                               index < CONFIG_USB_EHCI_QH_NUM; ++index) {
        struct ehci_qh_sw *qh_sw = &ehci_qh_sw_pool[bus->hcd.hcd_id][index];
        if (ehci_payload_release(bus->hcd.hcd_id, qh_sw) != 0)
            return -USB_ERR_IO;
        if (qh_sw->urb && qh_sw->urb->hcpriv ==
                              &ehci_qh_pool[bus->hcd.hcd_id][index])
            qh_sw->urb->hcpriv = NULL;
        qh_sw->urb = NULL;
        qh_sw->inuse = false;
        qh_sw->first_qtd = QTD_LIST_END;
    }

    if (ehci_descriptor_region_release(bus->hcd.hcd_id) != 0) {
        return -USB_ERR_IO;
    }

    for (uint8_t index = 0; index < CONFIG_USB_EHCI_QH_NUM; index++) {
        if (ehci_qh_sw_pool[bus->hcd.hcd_id][index].waitsem) {
            usb_osal_sem_delete(
                ehci_qh_sw_pool[bus->hcd.hcd_id][index].waitsem);
            ehci_qh_sw_pool[bus->hcd.hcd_id][index].waitsem = NULL;
        }
    }
    if (g_ehci_hcd[bus->hcd.hcd_id].iaad_sem) {
        usb_osal_sem_delete(g_ehci_hcd[bus->hcd.hcd_id].iaad_sem);
        g_ehci_hcd[bus->hcd.hcd_id].iaad_sem = NULL;
    }
    if (g_ehci_hcd[bus->hcd.hcd_id].iaad_mutex) {
        usb_osal_mutex_delete(g_ehci_hcd[bus->hcd.hcd_id].iaad_mutex);
        g_ehci_hcd[bus->hcd.hcd_id].iaad_mutex = NULL;
    }

#ifdef CONFIG_USB_EHCI_WITH_OHCI
    ohci_deinit(bus);
#endif

    if (ehci_controller_touched[bus->hcd.hcd_id])
        usb_hc_low_level_deinit(bus);
    ehci_controller_touched[bus->hcd.hcd_id] = false;
    ehci_initialized[bus->hcd.hcd_id] = false;
    ehci_faulted[bus->hcd.hcd_id] = false;
    return 0;
}

uint16_t usbh_get_frame_number(struct usbh_bus *bus)
{
    if (!bus || bus->hcd.hcd_id >= CONFIG_USBHOST_MAX_BUS ||
        !ehci_initialized[bus->hcd.hcd_id]) {
        return 0;
    }
#ifdef CONFIG_USB_EHCI_WITH_OHCI
    if (EHCI_HCOR->portsc[0] & EHCI_PORTSC_OWNER) {
        return ohci_get_frame_number(bus);
    }
#endif

    return (((EHCI_HCOR->frindex & EHCI_FRINDEX_MASK) >> 3) & 0x3ff);
}

int usbh_roothub_control(struct usbh_bus *bus, struct usb_setup_packet *setup, uint8_t *buf)
{
    if (!bus || bus->hcd.hcd_id >= CONFIG_USBHOST_MAX_BUS ||
        !ehci_initialized[bus->hcd.hcd_id] || !setup) {
        return -USB_ERR_NOTSUPP;
    }
    uint8_t nports;
    uint8_t port;
    uint16_t port_index;
    uint8_t recipient;
    uint32_t temp, status;
    int reset_result;

    nports = g_ehci_hcd[bus->hcd.hcd_id].n_ports;
    if (setup->bRequest == HUB_REQUEST_SET_FEATURE)
        USB_LOG_ERR("EHCI root SET_FEATURE value=%u index=%u\r\n",
                    (unsigned int)setup->wValue,
                    (unsigned int)setup->wIndex);
    port_index = setup->wIndex;
    recipient = setup->bmRequestType & USB_REQUEST_RECIPIENT_MASK;
    port = 0;
    temp = 0;

    /* Root-hub device requests use wIndex zero and have no port register.
     * Validate port requests before deriving portsc[port - 1], both to reject
     * malformed indices and to avoid an out-of-range MMIO read. */
    if (recipient == USB_REQUEST_RECIPIENT_OTHER) {
        if (!port_index || port_index > nports) {
            return -USB_ERR_INVAL;
        }
        port = (uint8_t)port_index;
        temp = EHCI_HCOR->portsc[port - 1];
    } else if (recipient != USB_REQUEST_RECIPIENT_DEVICE || port_index != 0) {
        return -USB_ERR_NOTSUPP;
    }

#ifdef CONFIG_USB_EHCI_WITH_OHCI
    if (temp & EHCI_PORTSC_OWNER) {
        return ohci_roothub_control(bus, setup, buf);
    }

    if ((temp & EHCI_PORTSC_LSTATUS_MASK) == EHCI_PORTSC_LSTATUS_KSTATE) {
        EHCI_HCOR->portsc[port - 1] |= EHCI_PORTSC_OWNER;

        while (!(EHCI_HCOR->portsc[port - 1] & EHCI_PORTSC_OWNER)) {
        }
        USB_LOG_INFO("Switch port %u to OHCI\r\n", port);
        return ohci_roothub_control(bus, setup, buf);
    }
#endif
    if (recipient == USB_REQUEST_RECIPIENT_DEVICE) {
        switch (setup->bRequest) {
            case HUB_REQUEST_CLEAR_FEATURE:
                switch (setup->wValue) {
                    case HUB_FEATURE_HUB_C_LOCALPOWER:
                        break;
                    case HUB_FEATURE_HUB_C_OVERCURRENT:
                        break;
                    default:
                        return -USB_ERR_NOTSUPP;
                }
                break;
            case HUB_REQUEST_SET_FEATURE:
                switch (setup->wValue) {
                    case HUB_FEATURE_HUB_C_LOCALPOWER:
                        break;
                    case HUB_FEATURE_HUB_C_OVERCURRENT:
                        break;
                    default:
                        return -USB_ERR_NOTSUPP;
                }
                break;
            case HUB_REQUEST_GET_DESCRIPTOR:
                break;
            case HUB_REQUEST_GET_STATUS:
                if (!buf) {
                    return -USB_ERR_INVAL;
                }
                memset(buf, 0, 4);
                break;
            default:
                break;
        }
    } else if (recipient == USB_REQUEST_RECIPIENT_OTHER) {
        switch (setup->bRequest) {
            case HUB_REQUEST_CLEAR_FEATURE:
                if (!port || port > nports) {
                    return -USB_ERR_INVAL;
                }

                switch (setup->wValue) {
                    case HUB_PORT_FEATURE_ENABLE:
                        EHCI_HCOR->portsc[port - 1] &= ~EHCI_PORTSC_PE;
                        break;
                    case HUB_PORT_FEATURE_SUSPEND:
                        EHCI_HCOR->portsc[port - 1] |= EHCI_PORTSC_RESUME;
                        usb_osal_msleep(20);
                        EHCI_HCOR->portsc[port - 1] &= ~EHCI_PORTSC_RESUME;
                        while (EHCI_HCOR->portsc[port - 1] & EHCI_PORTSC_RESUME) {
                        }

                    case HUB_PORT_FEATURE_C_SUSPEND:
                        break;
                    case HUB_PORT_FEATURE_POWER:
                        EHCI_HCOR->portsc[port - 1] &= ~EHCI_PORTSC_PP;
                        break;
                    case HUB_PORT_FEATURE_C_CONNECTION:
                        temp = EHCI_HCOR->portsc[port - 1];
                        temp &= ~(EHCI_PORTSC_CSC | EHCI_PORTSC_PEC | EHCI_PORTSC_OCC);
                        temp |= EHCI_PORTSC_CSC;
                        EHCI_HCOR->portsc[port - 1] = temp;
                        break;
                    case HUB_PORT_FEATURE_C_ENABLE:
                        temp = EHCI_HCOR->portsc[port - 1];
                        temp &= ~(EHCI_PORTSC_CSC | EHCI_PORTSC_PEC | EHCI_PORTSC_OCC);
                        temp |= EHCI_PORTSC_PEC;
                        EHCI_HCOR->portsc[port - 1] = temp;
                        break;
                    case HUB_PORT_FEATURE_C_OVER_CURREN:
                        temp = EHCI_HCOR->portsc[port - 1];
                        temp &= ~(EHCI_PORTSC_CSC | EHCI_PORTSC_PEC | EHCI_PORTSC_OCC);
                        temp |= EHCI_PORTSC_OCC;
                        EHCI_HCOR->portsc[port - 1] = temp;
                        break;
                    case HUB_PORT_FEATURE_C_RESET:
                        break;
                    default:
                        return -USB_ERR_NOTSUPP;
                }
                break;
            case HUB_REQUEST_SET_FEATURE:
                if (!port || port > nports) {
                    return -USB_ERR_INVAL;
                }

                switch (setup->wValue) {
                    case HUB_PORT_FEATURE_SUSPEND:
                        /* Suspend only this USB port. Stopping USBCMD.RUN
                         * would halt the entire host controller and strand
                         * control transfers already queued for other ports. */
                        USB_LOG_ERR("EHCI root port suspend port=%u cmd=%x\r\n",
                                    (unsigned int)port,
                                    (unsigned int)EHCI_HCOR->usbcmd);
                        EHCI_HCOR->portsc[port - 1] |= EHCI_PORTSC_SUSPEND;
                        while ((EHCI_HCOR->portsc[port - 1] & EHCI_PORTSC_SUSPEND) == 0) {
                        }
                        break;
                    case HUB_PORT_FEATURE_POWER:
                        EHCI_HCOR->portsc[port - 1] |= EHCI_PORTSC_PP;
                        break;
                    case HUB_PORT_FEATURE_RESET:
                        reset_result = usbh_reset_port(bus, port);
                        if (reset_result < 0) {
                            return reset_result;
                        }
#ifdef CONFIG_USB_EHCI_WITH_OHCI
                        if (!(EHCI_HCOR->portsc[port - 1] & EHCI_PORTSC_PE)) {
                            EHCI_HCOR->portsc[port - 1] |= EHCI_PORTSC_OWNER;

                            while (!(EHCI_HCOR->portsc[port - 1] & EHCI_PORTSC_OWNER)) {
                            }

                            USB_LOG_INFO("Switch port %u to OHCI\r\n", port);
                            return -USB_ERR_NOTSUPP;
                        }
#endif
                        break;

                    default:
                        return -USB_ERR_NOTSUPP;
                }
                break;
            case HUB_REQUEST_GET_STATUS:
                if (!buf) {
                    return -USB_ERR_INVAL;
                }
                temp = EHCI_HCOR->portsc[port - 1];

                status = 0;
                if (temp & EHCI_PORTSC_CSC) {
                    status |= (1 << HUB_PORT_FEATURE_C_CONNECTION);
                }
                if (temp & EHCI_PORTSC_PEC) {
                    status |= (1 << HUB_PORT_FEATURE_C_ENABLE);
                }
                if (temp & EHCI_PORTSC_OCC) {
                    status |= (1 << HUB_PORT_FEATURE_C_OVER_CURREN);
                }

                if (temp & EHCI_PORTSC_CCS) {
                    status |= (1 << HUB_PORT_FEATURE_CONNECTION);
                }
                if (temp & EHCI_PORTSC_PE) {
                    status |= (1 << HUB_PORT_FEATURE_ENABLE);

                    if (usbh_get_port_speed(bus, port) == USB_SPEED_LOW) {
                        status |= (1 << HUB_PORT_FEATURE_LOWSPEED);
                    } else if (usbh_get_port_speed(bus, port) == USB_SPEED_HIGH) {
                        status |= (1 << HUB_PORT_FEATURE_HIGHSPEED);
                    }
                }
                if (temp & EHCI_PORTSC_SUSPEND) {
                    status |= (1 << HUB_PORT_FEATURE_SUSPEND);
                }
                if (temp & EHCI_PORTSC_OCA) {
                    status |= (1 << HUB_PORT_FEATURE_OVERCURRENT);
                }
                if (temp & EHCI_PORTSC_RESET) {
                    status |= (1 << HUB_PORT_FEATURE_RESET);
                }
                if (temp & EHCI_PORTSC_PP || !(EHCI_HCCR->hcsparams & EHCI_HCSPARAMS_PPC)) {
                    status |= (1 << HUB_PORT_FEATURE_POWER);
                }
                memcpy(buf, &status, 4);
                break;
            default:
                break;
        }
    }
    return 0;
}

static int ehci_resolve_root_port(struct usbh_hubport *device_port,
                                  struct usbh_hubport **root_port_out)
{
    if (!device_port || !root_port_out) return -USB_ERR_INVAL;
    struct usbh_hubport *root_port = device_port;
    struct usbh_hub *hub = device_port->parent;
    while (hub && !hub->is_roothub) {
        if (!hub->parent || !hub->parent->parent)
            return -USB_ERR_INVAL;
        root_port = hub->parent;
        hub = hub->parent->parent;
    }
    if (!hub || !root_port->port) return -USB_ERR_INVAL;
    *root_port_out = root_port;
    return 0;
}

int usbh_submit_urb(struct usbh_urb *urb)
{
    static uint32_t control_diag_count;
    struct ehci_qh_hw *qh = NULL;
    struct ehci_qh_sw *qh_sw;
    size_t flags;
    int ret;
    struct usbh_hubport *hport;
    struct usbh_bus *bus;
    uint32_t timeout;
    uint32_t setup_iova = 0;
    uint32_t payload_iova = 0;
    uint32_t saved_command = 0;
    uint32_t saved_interrupts = 0;
    uint32_t required_schedule;
    bool new_qh = false;
    bool trace_set_address = false;
    bool trace_control = false;
    uint8_t busid;

    if (!urb || !urb->hport || !urb->ep || !urb->hport->bus) {
        return -USB_ERR_INVAL;
    }
    trace_set_address = urb->hport->dev_addr == 0 && urb->setup &&
        urb->setup->bRequest == USB_REQUEST_SET_ADDRESS;
    bus = urb->hport->bus;
    busid = bus->hcd.hcd_id;
    if (busid >= CONFIG_USBHOST_MAX_BUS || !ehci_initialized[busid]) {
        return -USB_ERR_NOTSUPP;
    }
    if (ehci_faulted[busid]) return -USB_ERR_IO;
    uint8_t ep_type = USB_GET_ENDPOINT_TYPE(urb->ep->bmAttributes);
    if (ep_type == USB_ENDPOINT_TYPE_CONTROL && urb->setup &&
        control_diag_count < 12U) {
        trace_control = true;
        ++control_diag_count;
    }
    if ((urb->timeout == 0 && !urb->complete) ||
        ep_type == USB_ENDPOINT_TYPE_ISOCHRONOUS ||
        (ep_type != USB_ENDPOINT_TYPE_CONTROL &&
         ep_type != USB_ENDPOINT_TYPE_BULK &&
         ep_type != USB_ENDPOINT_TYPE_INTERRUPT))
        return -USB_ERR_NOTSUPP;
    if (urb->transfer_buffer_length && !urb->transfer_buffer)
        return -USB_ERR_INVAL;


    /* Resolve through external hubs before indexing the root-port registers. */
    if (ehci_resolve_root_port(urb->hport, &hport) != 0 ||
        hport->port > g_ehci_hcd[busid].n_ports)
        return -USB_ERR_INVAL;
#ifdef CONFIG_USB_EHCI_WITH_OHCI
    if (EHCI_HCOR->portsc[hport->port - 1] & EHCI_PORTSC_OWNER) {
        return -USB_ERR_NOTSUPP;
    }
#endif

    flags = usb_osal_enter_critical_section();
    if (!urb->hport->connected || !(EHCI_HCOR->portsc[hport->port - 1] & EHCI_PORTSC_CCS)) {
        usb_osal_leave_critical_section(flags);
        return -USB_ERR_NOTCONN;
    }

    if (urb->errorcode == -USB_ERR_BUSY) {
        usb_osal_leave_critical_section(flags);
        return -USB_ERR_BUSY;
    }

    if (urb->hport->dev_addr == 0 && urb->setup) {
        USB_LOG_ERR("EHCI submit entry req=%u cmd=%x sts=%x\r\n",
                    (unsigned int)urb->setup->bRequest,
                    (unsigned int)EHCI_HCOR->usbcmd,
                    (unsigned int)EHCI_HCOR->usbsts);
    }
    if (trace_control) {
        USB_LOG_INFO("EHCI control enter req=%u addr=%u ep=%u cmd=%x intr=%x\r\n",
                     (unsigned int)urb->setup->bRequest,
                     (unsigned int)urb->hport->dev_addr,
                     (unsigned int)urb->ep->bEndpointAddress,
                     (unsigned int)EHCI_HCOR->usbcmd,
                     (unsigned int)EHCI_HCOR->usbintr);
    }
    if (trace_set_address) {
        USB_LOG_ERR("EHCI addr pre cmd=%x sts=%x\r\n",
                    (unsigned int)EHCI_HCOR->usbcmd,
                    (unsigned int)EHCI_HCOR->usbsts);
    }

    qh = (struct ehci_qh_hw *)urb->hcpriv;
    if (qh) {
        qh_sw = EHCI_QH_SW(qh);
        if (!qh_sw || !qh_sw->inuse ||
            (qh_sw->urb && qh_sw->urb != urb) ||
            qh_sw->payload_lease_active || qh_sw->setup_lease_active) {
            usb_osal_leave_critical_section(flags);
            return -USB_ERR_BUSY;
        }
    } else {
        qh = ehci_qh_alloc(bus);
        if (!qh) {
            urb->errorcode = -USB_ERR_NOMEM;
            usb_osal_leave_critical_section(flags);
            return -USB_ERR_NOMEM;
        }
        urb->hcpriv = qh;
        new_qh = true;
    }

    timeout = urb->timeout;
    urb->errorcode = -USB_ERR_BUSY;
    urb->actual_length = 0;

    usb_osal_leave_critical_section(flags);

    ret = usb_osal_mutex_take(g_ehci_hcd[busid].iaad_mutex);
    if (ret < 0) {
        if (new_qh) ehci_qh_free(bus, qh);
        urb->errorcode = ret;
        return ret;
    }

    ret = ehci_pause_schedules(bus, &saved_command, &saved_interrupts);
    if (ret < 0) {
        if (new_qh) ehci_qh_free(bus, qh);
        usb_osal_mutex_give(g_ehci_hcd[busid].iaad_mutex);
        urb->errorcode = ret;
        if (ehci_faulted[busid]) return -USB_ERR_IO;
        return urb->errorcode;
    }

    /* Mapping a DMA buffer temporarily clears PCI Bus Master in the kernel.
     * Quiesce EHCI schedule fetches before creating or removing any per-URB
     * mapping so a live controller cannot lose its schedule state mid-flight. */
    ret = ehci_urb_dma_prepare(busid, urb, qh, &setup_iova, &payload_iova);
    if (ret < 0) {
        qh_sw = EHCI_QH_SW(qh);
        if (qh_sw && !qh_sw->payload_lease_active &&
            !qh_sw->setup_lease_active && !ehci_faulted[busid]) {
            if (!ehci_dma_binding[busid].ops ||
                ehci_dma_binding[busid].ops->set_bus_master(
                    ehci_dma_binding[busid].context, true) != 0 ||
                ehci_descriptor_sync_for_device(busid) != 0) {
                ehci_fault_stop(bus);
                ret = -USB_ERR_IO;
            } else {
                ehci_resume_schedules(bus, saved_command,
                                      saved_interrupts, 0);
            }
        } else {
            /* A failed release leaves a live lease. Keep the controller
             * stopped rather than resume with uncertain DMA ownership. */
            ehci_fault_stop(bus);
            ret = -USB_ERR_IO;
        }
        if (new_qh && qh_sw && !qh_sw->payload_lease_active &&
            !qh_sw->setup_lease_active)
            ehci_qh_free(bus, qh);
        usb_osal_mutex_give(g_ehci_hcd[busid].iaad_mutex);
        urb->errorcode = ret;
        return ret;
    }

    if (trace_control) {
        USB_LOG_INFO("EHCI control built req=%u addr=%u qh=%x link=%x curr=%x next=%x tok=%x\r\n",
                     (unsigned int)urb->setup->bRequest,
                     (unsigned int)urb->hport->dev_addr,
                     (unsigned int)ehci_dma_ptr_to_addr(qh),
                     (unsigned int)qh->hw.hlp,
                     (unsigned int)qh->hw.curr_qtd,
                     (unsigned int)qh->hw.overlay.next_qtd,
                     (unsigned int)qh->hw.overlay.token);
    }
    if (trace_set_address) {
        USB_LOG_ERR("EHCI addr saved=%x now=%x sts=%x\r\n",
                    (unsigned int)saved_command,
                    (unsigned int)EHCI_HCOR->usbcmd,
                    (unsigned int)EHCI_HCOR->usbsts);
    }

    switch (ep_type) {
        case USB_ENDPOINT_TYPE_CONTROL:
            ret = ehci_control_urb_init(bus, urb, setup_iova,
                                        payload_iova,
                                        urb->transfer_buffer_length);
            required_schedule = EHCI_USBCMD_ASEN;
            break;
        case USB_ENDPOINT_TYPE_BULK:
            ret = ehci_bulk_urb_init(bus, urb, payload_iova,
                                     urb->transfer_buffer_length);
            required_schedule = EHCI_USBCMD_ASEN;
            break;
        case USB_ENDPOINT_TYPE_INTERRUPT:
            ret = ehci_intr_urb_init(bus, urb, payload_iova,
                                     urb->transfer_buffer_length);
            required_schedule = EHCI_USBCMD_PSEN;
            break;
        default:
            ret = -USB_ERR_NOTSUPP;
            required_schedule = 0;
            break;
    }
    if (ret < 0) {
        if (ehci_faulted[busid]) {
            usb_osal_mutex_give(g_ehci_hcd[busid].iaad_mutex);
            urb->errorcode = -USB_ERR_IO;
            return -USB_ERR_IO;
        }
        ehci_resume_schedules(bus, saved_command, saved_interrupts, 0);
        int cleanup_rc = ehci_urb_dma_finish(bus, urb, qh, false);
        if (new_qh) ehci_qh_free(bus, qh);
        usb_osal_mutex_give(g_ehci_hcd[busid].iaad_mutex);
        urb->errorcode = cleanup_rc < 0 ? cleanup_rc : ret;
        return urb->errorcode;
    }

    /* DMA unmap is a fail-closed kernel boundary: it disables PCI Bus Master
     * before changing IOMMU mappings. Re-arm it only after this URB's buffers
     * and descriptors are mapped and the hardware queue has been rebuilt. */
    if (!ehci_dma_binding[busid].ops ||
        ehci_dma_binding[busid].ops->set_bus_master(
            ehci_dma_binding[busid].context, true) != 0 ||
        ehci_descriptor_sync_for_device(busid) != 0) {
        ehci_fault_stop(bus);
        usb_osal_mutex_give(g_ehci_hcd[busid].iaad_mutex);
        urb->errorcode = -USB_ERR_IO;
        return -USB_ERR_IO;
    }
    ehci_resume_schedules(bus, saved_command, saved_interrupts,
                          required_schedule);
    if (trace_control) {
        USB_LOG_INFO("EHCI control armed req=%u cmd=%x intr=%x sts=%x\r\n",
                     (unsigned int)urb->setup->bRequest,
                     (unsigned int)EHCI_HCOR->usbcmd,
                     (unsigned int)EHCI_HCOR->usbintr,
                     (unsigned int)EHCI_HCOR->usbsts);
    }
    if (trace_set_address) {
        USB_LOG_INFO("EHCI addr q=%x link=%x cur=%x next=%x\r\n",
                     (unsigned int)ehci_dma_ptr_to_addr(qh),
                     (unsigned int)qh->hw.hlp,
                     (unsigned int)qh->hw.curr_qtd,
                     (unsigned int)qh->hw.overlay.next_qtd);
        USB_LOG_INFO("EHCI addr alt=%x tok=%x sts=%x cmd=%x\r\n",
                     (unsigned int)qh->hw.overlay.alt_next_qtd,
                     (unsigned int)qh->hw.overlay.token,
                     (unsigned int)EHCI_HCOR->usbsts,
                     (unsigned int)EHCI_HCOR->usbcmd);
    }
    if (urb->hport->dev_addr == 0 && urb->setup) {
        USB_LOG_ERR("EHCI run req=%u qh=%x next=%x cmd=%x\r\n",
                     (unsigned int)urb->setup->bRequest,
                     (unsigned int)ehci_dma_ptr_to_addr(qh),
                     (unsigned int)qh->hw.overlay.next_qtd,
                    (unsigned int)EHCI_HCOR->usbcmd);
    }
    usb_osal_mutex_give(g_ehci_hcd[busid].iaad_mutex);
    if (timeout == 0) return 0;
    ret = usb_osal_sem_take(EHCI_QH_SW(qh)->waitsem, timeout);
    if (trace_control) {
        USB_LOG_INFO("EHCI control done req=%u wait=%d urb=%d actual=%u cmd=%x intr=%x sts=%x\r\n",
                     (unsigned int)urb->setup->bRequest, ret, urb->errorcode,
                     (unsigned int)urb->actual_length,
                     (unsigned int)EHCI_HCOR->usbcmd,
                     (unsigned int)EHCI_HCOR->usbintr,
                     (unsigned int)EHCI_HCOR->usbsts);
    }
    if (urb->hport->dev_addr == 0 && ep_type == USB_ENDPOINT_TYPE_CONTROL) {
        USB_LOG_INFO("EHCI EP0 req=%u wait=%d urb=%d fault=%u\r\n",
                     urb->setup ? (unsigned int)urb->setup->bRequest : 0U,
                     ret, urb->errorcode,
                     ehci_faulted[busid] ? 1U : 0U);
        USB_LOG_INFO("EHCI EP0 state req=%u cmd=%x sts=%x\r\n",
                     urb->setup ? (unsigned int)urb->setup->bRequest : 0U,
                     (unsigned int)EHCI_HCOR->usbcmd,
                     (unsigned int)EHCI_HCOR->usbsts);
    }
    if (trace_set_address) {
        if (ret < 0) {
            struct ehci_qtd_hw *first_qtd =
                EHCI_ADDR2QTD(EHCI_QH_SW(qh)->first_qtd);
            USB_LOG_ERR("EHCI SET_ADDRESS timeout wait=%d urb=%d bytes=%u "
                         "qh-token=0x%08x setup-qtd-token=0x%08x "
                         "usbsts=0x%08x usbintr=0x%08x portsc=0x%08x\r\n",
                         ret, urb->errorcode,
                         (unsigned int)urb->actual_length,
                         (unsigned int)qh->hw.overlay.token,
                         first_qtd ? (unsigned int)first_qtd->hw.token : 0U,
                         (unsigned int)EHCI_HCOR->usbsts,
                         (unsigned int)EHCI_HCOR->usbintr,
                         (unsigned int)EHCI_HCOR->portsc[hport->port - 1]);
        }
    }
    if (ret < 0) {
        flags = usb_osal_enter_critical_section();
        if (urb->errorcode == -USB_ERR_BUSY)
            urb->errorcode = -USB_ERR_TIMEOUT;
        usb_osal_leave_critical_section(flags);
        ret = usbh_kill_urb(urb);
        if (ret < 0) {
            ehci_fault_stop(bus);
            return ret;
        }
        if (ehci_faulted[busid]) return -USB_ERR_IO;
        ret = usb_osal_mutex_take(g_ehci_hcd[busid].iaad_mutex);
        if (ret < 0) return ret;
        ret = urb->errorcode;
        (void)ehci_urb_dma_finish(bus, urb, qh, false);
        if ((ret == -USB_ERR_TIMEOUT || ret == -USB_ERR_SHUTDOWN) &&
            !EHCI_QH_SW(qh)->payload_lease_active &&
            !EHCI_QH_SW(qh)->setup_lease_active)
            ehci_qh_free(bus, qh);
        usb_osal_mutex_give(g_ehci_hcd[busid].iaad_mutex);
        return urb->errorcode;
    }
    if (ehci_faulted[busid]) return -USB_ERR_IO;
    if (urb->hport->dev_addr == 0)
        USB_LOG_ERR("EHCI done taking lock req=%u\r\n",
                    urb->setup ? (unsigned int)urb->setup->bRequest : 0U);
    ret = usb_osal_mutex_take(g_ehci_hcd[busid].iaad_mutex);
    if (urb->hport->dev_addr == 0)
        USB_LOG_ERR("EHCI done lock ret=%d req=%u\r\n", ret,
                    urb->setup ? (unsigned int)urb->setup->bRequest : 0U);
    if (ret < 0) return ret;
    ret = urb->errorcode;
    int dma_finish_rc = ehci_urb_dma_finish(bus, urb, qh, ret == 0);
    if (urb->hport->dev_addr == 0)
        USB_LOG_ERR("EHCI done dma rc=%d req=%u cmd=%x sts=%x\r\n",
                    dma_finish_rc,
                    urb->setup ? (unsigned int)urb->setup->bRequest : 0U,
                    (unsigned int)EHCI_HCOR->usbcmd,
                    (unsigned int)EHCI_HCOR->usbsts);
    if (dma_finish_rc != 0)
        ret = -USB_ERR_IO;
    usb_osal_mutex_give(g_ehci_hcd[busid].iaad_mutex);
    if (ret != 0) urb->errorcode = ret;
    return urb->errorcode;
}

int usbh_kill_urb(struct usbh_urb *urb)
{
    struct ehci_qh_hw *qh;
    struct usbh_bus *bus;
    struct usbh_hubport *root_port;
    size_t flags;
    uint8_t ep_type;
    uint32_t saved_command = 0;
    uint32_t saved_interrupts = 0;
    bool asynchronous;
    int ret = 0;

    if (!urb || !urb->hport || !urb->ep || !urb->hport->bus) {
        return -USB_ERR_INVAL;
    }

    bus = urb->hport->bus;
    if (bus->hcd.hcd_id >= CONFIG_USBHOST_MAX_BUS ||
        !ehci_initialized[bus->hcd.hcd_id]) {
        return -USB_ERR_NOTSUPP;
    }
    if (ehci_faulted[bus->hcd.hcd_id]) return -USB_ERR_IO;

    if (ehci_resolve_root_port(urb->hport, &root_port) != 0 ||
        root_port->port > g_ehci_hcd[bus->hcd.hcd_id].n_ports)
        return -USB_ERR_INVAL;

#ifdef CONFIG_USB_EHCI_WITH_OHCI
    if (EHCI_HCOR->portsc[root_port->port - 1] & EHCI_PORTSC_OWNER) {
        return -USB_ERR_NOTSUPP;
    }
#endif

    ep_type = USB_GET_ENDPOINT_TYPE(urb->ep->bmAttributes);
    if (ep_type != USB_ENDPOINT_TYPE_CONTROL &&
        ep_type != USB_ENDPOINT_TYPE_BULK &&
        ep_type != USB_ENDPOINT_TYPE_INTERRUPT)
        return -USB_ERR_NOTSUPP;
    asynchronous = ep_type != USB_ENDPOINT_TYPE_INTERRUPT;

    ret = usb_osal_mutex_take(g_ehci_hcd[bus->hcd.hcd_id].iaad_mutex);
    if (ret < 0) return ret;

    ret = ehci_pause_schedules(bus, &saved_command, &saved_interrupts);
    if (ret < 0) {
        usb_osal_mutex_give(g_ehci_hcd[bus->hcd.hcd_id].iaad_mutex);
        return ret;
    }

    flags = usb_osal_enter_critical_section();
    if (!urb->hcpriv) {
        usb_osal_leave_critical_section(flags);
        ehci_resume_schedules(bus, saved_command, saved_interrupts, 0);
        usb_osal_mutex_give(g_ehci_hcd[bus->hcd.hcd_id].iaad_mutex);
        return -USB_ERR_INVAL;
    }
    qh = (struct ehci_qh_hw *)urb->hcpriv;
    struct ehci_qh_sw *qh_sw = EHCI_QH_SW(qh);
    if (!qh_sw || !qh_sw->inuse || qh_sw->urb != urb) {
        usb_osal_leave_critical_section(flags);
        ehci_resume_schedules(bus, saved_command, saved_interrupts, 0);
        usb_osal_mutex_give(g_ehci_hcd[bus->hcd.hcd_id].iaad_mutex);
        return -USB_ERR_INVAL;
    }

    struct ehci_qh_hw *head = asynchronous
        ? g_async_qh_head[bus->hcd.hcd_id]
        : g_periodic_qh_head[bus->hcd.hcd_id];
    if (ehci_qh_remove(head, qh) != 0) {
        usb_osal_leave_critical_section(flags);
        ehci_fault_stop(bus);
        usb_osal_mutex_give(g_ehci_hcd[bus->hcd.hcd_id].iaad_mutex);
        return -USB_ERR_IO;
    }

    if (urb->errorcode == -USB_ERR_BUSY) {
        urb->errorcode = -USB_ERR_SHUTDOWN;
    }
    usb_osal_leave_critical_section(flags);

    if (ehci_descriptor_sync_for_device(bus->hcd.hcd_id) != 0) {
        ehci_fault_stop(bus);
        usb_osal_mutex_give(g_ehci_hcd[bus->hcd.hcd_id].iaad_mutex);
        return -USB_ERR_IO;
    }
    ehci_resume_schedules(bus, saved_command, saved_interrupts, 0);

    if (asynchronous) {
        flags = usb_osal_enter_critical_section();
        usb_osal_sem_reset(g_ehci_hcd[bus->hcd.hcd_id].iaad_sem);
        EHCI_HCOR->usbcmd |= EHCI_USBCMD_IAAD;
        usb_osal_leave_critical_section(flags);

        ret = usb_osal_sem_take(g_ehci_hcd[bus->hcd.hcd_id].iaad_sem, USB_OSAL_WAITING_FOREVER);
        if (ret < 0) {
            ehci_fault_stop(bus);
            usb_osal_mutex_give(g_ehci_hcd[bus->hcd.hcd_id].iaad_mutex);
            return ret;
        }
    }

    if (urb->errorcode == -USB_ERR_SHUTDOWN || urb->errorcode == -USB_ERR_TIMEOUT) {
        ehci_urb_waitup(bus, urb);
    }
    ehci_qh_free(bus, qh);
    usb_osal_mutex_give(g_ehci_hcd[bus->hcd.hcd_id].iaad_mutex);
    return ret;
}

static void ehci_scan_async_list(struct usbh_bus *bus,
                                 struct usbh_urb **deferred,
                                 size_t *deferred_count)
{
    static uint32_t scan_diag_count;
    struct ehci_qh_hw *qh;
    struct ehci_qh_hw *head = g_async_qh_head[bus->hcd.hcd_id];

#if defined(CONFIG_USB_EHCI_DESC_DCACHE_ENABLE)
    usb_dcache_invalidate((uintptr_t)&head->hw, CONFIG_USB_EHCI_ALIGN_SIZE);
#endif
    qh = EHCI_ADDR2QH(head->hw.hlp);
    if (scan_diag_count < 8U) {
        struct ehci_qh_sw *qh_sw = EHCI_QH_SW(qh);
        USB_LOG_INFO("EHCI async scan head=0x%08x link=0x%08x qh=%u urb=%u\r\n",
                     (unsigned int)ehci_dma_ptr_to_addr(head),
                     (unsigned int)head->hw.hlp, qh != NULL,
                     qh_sw && qh_sw->urb != NULL);
        ++scan_diag_count;
    }
    for (uint32_t visited = 0; qh && qh != head &&
         visited < CONFIG_USB_EHCI_QH_NUM; ++visited) {
        struct ehci_qh_sw *qh_sw = EHCI_QH_SW(qh);
        if (!qh_sw) break;
        struct ehci_qh_hw *next = EHCI_ADDR2QH(qh->hw.hlp);
        if (next && next != head && !EHCI_QH_SW(next)) break;
        if (qh_sw->urb) {
            ehci_check_qh(bus, head, qh, deferred, deferred_count);
        }
        qh = next;
    }
}

static void ehci_scan_periodic_list(struct usbh_bus *bus,
                                    struct usbh_urb **deferred,
                                    size_t *deferred_count)
{
    struct ehci_qh_hw *qh;
    struct ehci_qh_hw *head = g_periodic_qh_head[bus->hcd.hcd_id];

#if defined(CONFIG_USB_EHCI_DESC_DCACHE_ENABLE)
    usb_dcache_invalidate((uintptr_t)&head->hw, CONFIG_USB_EHCI_ALIGN_SIZE);
#endif
    qh = EHCI_ADDR2QH(head->hw.hlp);
    for (uint32_t visited = 0; qh && qh != head &&
         visited < CONFIG_USB_EHCI_QH_NUM; ++visited) {
        struct ehci_qh_sw *qh_sw = EHCI_QH_SW(qh);
        if (!qh_sw) break;
        struct ehci_qh_hw *next = EHCI_ADDR2QH(qh->hw.hlp);
        if (next && next != head && !EHCI_QH_SW(next)) break;
        if (qh_sw->urb) {
            ehci_check_qh(bus, head, qh, deferred, deferred_count);
        }
        qh = next;
    }
}

void USBH_IRQHandler(uint8_t busid)
{
    static uint32_t irq_diag_count;
    struct usbh_urb *deferred[CONFIG_USB_EHCI_QH_NUM];
    size_t deferred_count = 0;
#if defined(CONFIG_ZINNIA_RING3_OSAL)
    int lock_status;
#endif
    if (busid >= CONFIG_USBHOST_MAX_BUS || !ehci_initialized[busid] ||
        ehci_faulted[busid]) {
        return;
    }
    uint32_t usbsts;
    struct usbh_bus *bus;
    int root_port_changed = 0;

    bus = &g_usbhost_bus[busid];

    uint32_t raw_usbsts = EHCI_HCOR->usbsts;
    uint32_t usbintr = EHCI_HCOR->usbintr;
    usbsts = raw_usbsts & usbintr;
    if (irq_diag_count < 8U) {
        USB_LOG_INFO("EHCI IRQ raw=0x%08x mask=0x%08x active=0x%08x\r\n",
                     (unsigned int)raw_usbsts, (unsigned int)usbintr,
                     (unsigned int)usbsts);
        ++irq_diag_count;
    }
    EHCI_HCOR->usbsts = usbsts;

    /* An asynchronous unlink may be holding iaad_mutex while waiting for this
     * acknowledgement. Wake it before taking the mutex for schedule scans. */
    if (usbsts & EHCI_USBSTS_IAA)
        usb_osal_sem_give(g_ehci_hcd[busid].iaad_sem);

    if ((usbsts & (EHCI_USBSTS_INT | EHCI_USBSTS_ERR)) &&
        ehci_descriptor_sync_for_cpu(busid) != 0) {
        ehci_fault_stop(bus);
        USB_LOG_ERR("EHCI descriptor DMA sync failed; schedules stopped\r\n");
        return;
    }

#if defined(CONFIG_ZINNIA_RING3_OSAL)
    if (usbsts & (EHCI_USBSTS_INT | EHCI_USBSTS_ERR)) {
        lock_status = usb_osal_mutex_take(g_ehci_hcd[busid].iaad_mutex);
        if (lock_status < 0) {
            ehci_fault_stop(bus);
            return;
        }
    }
#endif

    if (usbsts & EHCI_USBSTS_INT) {
        ehci_scan_async_list(bus, deferred, &deferred_count);
        ehci_scan_periodic_list(bus, deferred, &deferred_count);
#ifdef CONFIG_USB_EHCI_ISO
        ehci_scan_isochronous_list(bus);
#endif
    }

    if (usbsts & EHCI_USBSTS_ERR) {
        ehci_scan_async_list(bus, deferred, &deferred_count);
        ehci_scan_periodic_list(bus, deferred, &deferred_count);
#ifdef CONFIG_USB_EHCI_ISO
        ehci_scan_isochronous_list(bus);
#endif
    }

#if defined(CONFIG_ZINNIA_RING3_OSAL)
    if (usbsts & (EHCI_USBSTS_INT | EHCI_USBSTS_ERR))
        usb_osal_mutex_give(g_ehci_hcd[busid].iaad_mutex);
#endif

    for (size_t i = 0; i < deferred_count; ++i)
        ehci_urb_waitup(bus, deferred[i]);

    if (usbsts & EHCI_USBSTS_PCD) {
        for (int port = 0; port < g_ehci_hcd[bus->hcd.hcd_id].n_ports; port++) {
            uint32_t portsc = EHCI_HCOR->portsc[port];
            bool child_connected = bus->hcd.roothub.child[port].connected;
            bool live_connected = (portsc & EHCI_PORTSC_CCS) != 0;

            if ((portsc & EHCI_PORTSC_CSC) ||
                (live_connected != child_connected)) {
                USB_LOG_INFO("EHCI changed root port=%u portsc=%x child=%u\r\n",
                             (unsigned int)(port + 1),
                             (unsigned int)portsc,
                             child_connected ? 1U : 0U);
                if (portsc & EHCI_PORTSC_CSC) {
                    if ((portsc & EHCI_PORTSC_CCS) == EHCI_PORTSC_CCS) {
                    } else {
#if defined(CONFIG_USB_EHCI_NXP)
                        /* kUSB_ControllerEhci0 and kUSB_ControllerEhci1*/
                        extern void USB_EhcihostPhyDisconnectDetectCmd(uint8_t controllerId, uint8_t enable);
                        USB_EhcihostPhyDisconnectDetectCmd(2 + busid, 0);
#endif
                    }
                }
                root_port_changed |= ehci_roothub_mark_port_changed(
                    bus, (uint8_t)port);
            }
        }
        if (root_port_changed)
            usbh_hub_thread_wakeup(&bus->hcd.roothub);
    }

    if (usbsts & EHCI_USBSTS_FATAL) {
    }
}

#if defined(CONFIG_USBHOST_MULT_HC)
struct usbh_hc_driver ehci_hc_driver = {
    .driver_name = "ehci_hcd",
    .driver_desc = "EHCI Host Controller",
    .init = usb_hc_init,
    .deinit = usb_hc_deinit,
    .get_frame_number = usbh_get_frame_number,
    .roothub_control = usbh_roothub_control,
    .submit_urb = usbh_submit_urb,
    .kill_urb = usbh_kill_urb,
    .irq_handler = USBH_IRQHandler,
};
#endif

#endif /* CONFIG_ZINNIA_KERNEL_OSAL || CONFIG_ZINNIA_POSIX_OSAL */
