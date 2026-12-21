/* Isolated NVMe block service. It uses only the assigned controller, its BAR0
 * capability, bounded RPC MemoryObjects, and a device-scoped DMA staging area. */

#include "../include/abi/syscall.h"
#include "../include/abi/block.h"
#include "driver_dma.h"
#include "driver_mmio.h"
#include "driver_pci.h"

typedef unsigned long u64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define DEVICE_CAP 0
#define NVME_MMIO_CAP 1
#define MEMORY_BROKER_CAP 2
#define BLOCK_ENDPOINT_CAP 3
#define IRQ_ENDPOINT_CAP 4
#define BLOCK_SNAPSHOT_CAP 5
#define NVME_MMIO_BASE 0x500000ULL
#define NVME_MMIO_PAGES 2U
#define PAGE_BYTES 4096ULL
#define QUEUE_DEPTH 16U
#define DMA_OBJECT_PAGES 512U
#define NVME_TEST_BLOCK_DEVICE_ID 2U
#define NVME_TEST_DATA_PAGE 7U
#define DMA_ACTIVE_PAGES 263U
#define BLOCK_IO_VIRT 0x40000000ULL
#define BLOCK_MAX_SECTORS 2048U
#define NVME_PRP_LIST_PAGE 6U
#ifndef NVME_TEST_MSIX_ROUTES
#define NVME_TEST_MSIX_ROUTES 0
#endif

#define NVME_REG_CAP 0x0000U
#define NVME_REG_VS 0x0008U
#define NVME_REG_CC 0x0014U
#define NVME_REG_CSTS 0x001CU
#define NVME_REG_AQA 0x0024U
#define NVME_REG_ASQ 0x0028U
#define NVME_REG_ACQ 0x0030U
#define NVME_REG_DBS 0x1000U

#define NVME_CC_EN 1U
#define NVME_CSTS_RDY 1U
#define NVME_OP_CREATE_IO_SQ 0x01U
#define NVME_OP_READ 0x02U
#define NVME_OP_IDENTIFY 0x06U
#define NVME_OP_CREATE_IO_CQ 0x05U
#define NVME_OP_FLUSH 0x00U
#define NVME_OP_WRITE 0x01U

typedef struct {
    u32 dword[16];
} nvme_command_t;

typedef struct {
    u32 result[2];
    u16 sq_head;
    u16 sq_id;
    u16 command_id;
    volatile u16 status;
} nvme_completion_t;

static u32 device_valid;
static driver_mmio_mapping_t nvme_mmio = DRIVER_MMIO_MAPPING_INITIALIZER;
static u32 controller_enabled;
static u32 irq_cap = UINT32_MAX;
static u32 io_irq_cap = UINT32_MAX;
static u32 io_irq_endpoint = IRQ_ENDPOINT_CAP;
static volatile u32 *registers;
static driver_dma_buffer_t dma_buffer = DRIVER_DMA_BUFFER_INITIALIZER;

static u64 dma_iova_for_offset(u64 offset, u64 length) {
    if (offset > UINT64_MAX - dma_buffer.virtual_base) return UINT64_MAX;
    u64 iova = UINT64_MAX;
    if (driver_dma_iova_for_range(
            &dma_buffer,
            (const void *)(uintptr_t)(dma_buffer.virtual_base + offset),
            length, &iova) != 0)
        return UINT64_MAX;
    return iova;
}

static u64 ticks(void) {
    return syscall1(SYS_CLOCK_TICKS, 0);
}

static int drain_nvme_irq(void) {
    if (irq_cap == UINT32_MAX) return 0;
    for (u32 route = 0; route < (io_irq_cap == UINT32_MAX ? 1U : 2U); ++route) {
        u32 endpoint = route ? io_irq_endpoint : IRQ_ENDPOINT_CAP;
        u32 cap = route ? io_irq_cap : irq_cap;
        for (u32 drained = 0; drained < 8U; ++drained) {
            ipc_msg_t event = {0};
            long rc = (long)syscall2(SYS_EP_TRY_RECV, endpoint, (u64)&event);
            if (rc == -2) break;
            if (rc != 0 || event.data[2] != OS_ABI_IRQ_EVENT_TAG) {
                syscall2(SYS_DEBUG_U64, (u64)"NVMe IRQ try-receive failed", (u64)rc);
                return -1;
            }
            long ack = (long)syscall1(SYS_IRQ_ACK, cap);
            if (ack != 0) {
                syscall2(SYS_DEBUG_U64, (u64)"NVMe IRQ acknowledgement failed",
                         ((u64)(u32)ack << 32) | (event.label & 0xFFFFFFFFU));
                return -1;
            }
        }
    }
    return 0;
}

static int wait_register(volatile u32 *reg, u32 mask, u32 expected,
                         u64 timeout_ticks) {
    u64 deadline = ticks() + timeout_ticks;
    while ((*reg & mask) != expected) {
        if (ticks() >= deadline) return -1;
        syscall1(SYS_YIELD, 0);
    }
    return 0;
}

static int controller_disable(void) {
    if (!registers) return 0;
    u32 cc = registers[NVME_REG_CC / 4];
    if (cc & NVME_CC_EN) {
        registers[NVME_REG_CC / 4] = cc & ~NVME_CC_EN;
        if (wait_register(&registers[NVME_REG_CSTS / 4], NVME_CSTS_RDY,
                          0, 500) != 0)
            return -1;
    }
    controller_enabled = 0;
    return 0;
}

static void cleanup(void) {
    if (controller_enabled) (void)controller_disable();
    if (device_valid) {
        (void)syscall2(SYS_DEVICE_BUS_MASTER, DEVICE_CAP, 0);
        device_valid = 0;
    }
    if (dma_buffer.object_cap != UINT64_MAX)
        (void)driver_dma_buffer_destroy(DEVICE_CAP, &dma_buffer);
    if (nvme_mmio.mapped) (void)driver_mmio_mapping_destroy(&nvme_mmio);
    registers = 0;
}

static _Noreturn void fail(const char *message, u64 value) {
    syscall2(SYS_DEBUG_U64, (u64)message, value);
    cleanup();
    syscall1(SYS_THREAD_EXIT, 0);
    for (;;) __asm__ volatile("pause");
}

static int nvme_submit(volatile u32 *sq_doorbell,
                       volatile u32 *cq_doorbell,
                       nvme_command_t *sq, nvme_completion_t *cq, u16 *sq_tail,
                       u16 *cq_head, u16 *command_id, u8 *phase,
                       const nvme_command_t *command, int interrupt_wait) {
    if (!sq_doorbell || !cq_doorbell || !sq || !cq || !sq_tail || !cq_head ||
        !command_id || !phase || !command)
        return -10;
    if (!interrupt_wait && drain_nvme_irq() != 0) return -11;
    nvme_command_t local = *command;
    local.dword[0] = (local.dword[0] & 0xFFFFU) |
                     ((u32)*command_id << 16);
    sq[*sq_tail] = local;
    __asm__ volatile("mfence" ::: "memory");
    *sq_tail = (u16)((*sq_tail + 1U) % QUEUE_DEPTH);
    *sq_doorbell = *sq_tail;

    nvme_completion_t *completion = &cq[*cq_head];
    if (interrupt_wait) {
        ipc_msg_t event = {0};
        if (syscall2(SYS_EP_RECV, io_irq_endpoint, (u64)&event) != 0 ||
            event.data[2] != OS_ABI_IRQ_EVENT_TAG)
            return -12;
    } else {
        u64 deadline = ticks() + 500U;
        while ((completion->status & 1U) != *phase) {
            if (ticks() >= deadline) return -13;
            syscall1(SYS_YIELD, 0);
        }
    }
    __asm__ volatile("mfence" ::: "memory");
    u16 status = completion->status >> 1;
    u16 completed_id = completion->command_id;
    if (completed_id != *command_id || status != 0U) return -14;
    ++*command_id;
    *cq_head = (u16)((*cq_head + 1U) % QUEUE_DEPTH);
    if (!*cq_head) *phase ^= 1U;
    *cq_doorbell = *cq_head;
    if (interrupt_wait) {
        if (syscall1(SYS_IRQ_ACK, io_irq_cap == UINT32_MAX ? irq_cap : io_irq_cap) != 0)
            return -15;
    } else if (drain_nvme_irq() != 0) {
        return -16;
    }
    return 0;
}

static int nvme_admin(volatile u32 *sq_doorbell, volatile u32 *cq_doorbell,
                      nvme_command_t *sq, nvme_completion_t *cq,
                      u16 *sq_tail, u16 *cq_head, u16 *command_id,
                      u8 *phase, const nvme_command_t *command) {
    if (nvme_submit(sq_doorbell, cq_doorbell, sq, cq, sq_tail, cq_head,
                    command_id, phase, command, 0) != 0)
        return -1;
    return 0;
}

static int nvme_set_data_prps(nvme_command_t *command, u64 data_iova,
                              u64 byte_count, u64 *prp_list,
                              u64 prp_list_iova) {
    if (!command || !data_iova || !byte_count || !prp_list ||
        (data_iova & (PAGE_BYTES - 1U)) ||
        (prp_list_iova & (PAGE_BYTES - 1U)))
        return -1;
    u64 page_count = (byte_count + PAGE_BYTES - 1U) / PAGE_BYTES;
    if (!page_count || page_count > PAGE_BYTES / sizeof(*prp_list))
        return -1;
    command->dword[6] = (u32)data_iova;
    command->dword[7] = (u32)(data_iova >> 32);
    if (page_count == 1U) return 0;
    u64 prp2 = data_iova + PAGE_BYTES;
    if (page_count > 2U) {
        for (u64 i = 0; i < page_count - 1U; ++i)
            prp_list[i] = data_iova + (i + 1U) * PAGE_BYTES;
        __asm__ volatile("mfence" ::: "memory");
        prp2 = prp_list_iova;
    }
    command->dword[8] = (u32)prp2;
    command->dword[9] = (u32)(prp2 >> 32);
    return 0;
}

static int serve_block_request(ipc_msg_t *message, u64 namespace_blocks,
                               volatile u32 *sq_doorbell,
                               volatile u32 *cq_doorbell,
                               nvme_command_t *sq, nvme_completion_t *cq,
                               u16 *sq_tail, u16 *cq_head,
                               u16 *command_id, u8 *phase,
                               u32 max_transfer_sectors,
                               u8 *dma_data, u64 dma_data_iova,
                               u64 *prp_list, u64 prp_list_iova) {
    if (!message || message->label != BLOCK_DRIVER_REQUEST_LABEL) return -1;
    u64 operation = message->data[0];
    u64 first = message->data[1];
    u64 count64 = message->data[2];
    int status = -1;
    int fatal = 0;

    if (operation == BLOCK_DRIVER_FLUSH && !first && !count64 &&
        message->cap_flags == 0 && message->cap_handle < 0) {
        nvme_command_t command = {0};
        command.dword[0] = NVME_OP_FLUSH;
        command.dword[1] = 1U;
        status = nvme_submit(sq_doorbell, cq_doorbell, sq, cq,
                             sq_tail, cq_head, command_id, phase,
                             &command, 0);
        if (status != 0) fatal = 1;
    } else if ((operation == BLOCK_DRIVER_READ ||
                operation == BLOCK_DRIVER_WRITE) &&
               count64 && count64 <= BLOCK_MAX_SECTORS &&
               first < namespace_blocks &&
               count64 <= namespace_blocks - first &&
               message->cap_flags == IPC_CAP_PRESENT &&
               (message->cap_rights & (CAP_READ | CAP_WRITE)) ==
                   (CAP_READ | CAP_WRITE) && message->cap_handle >= 0) {
        u32 map_flags = operation == BLOCK_DRIVER_READ
                            ? MEMOBJ_MAP_WRITE : 0;
        if (syscall3(SYS_MEMOBJ_MAP, (u64)message->cap_handle,
                     BLOCK_IO_VIRT, map_flags) == 0) {
            u8 *request_data = (u8 *)BLOCK_IO_VIRT;
            u64 completed_sectors = 0;
            status = 0;
            if (!max_transfer_sectors) status = -1;
            while (status == 0 && completed_sectors < count64) {
                u64 chunk_sectors = count64 - completed_sectors;
                if (chunk_sectors > max_transfer_sectors)
                    chunk_sectors = max_transfer_sectors;
                u64 bytes = chunk_sectors * 512U;
                u64 byte_offset = completed_sectors * 512U;
                if (operation == BLOCK_DRIVER_WRITE) {
                    for (u64 i = 0; i < bytes; ++i)
                        dma_data[i] = request_data[byte_offset + i];
                }
                nvme_command_t command = {0};
                command.dword[0] = operation == BLOCK_DRIVER_READ
                                       ? NVME_OP_READ : NVME_OP_WRITE;
                command.dword[1] = 1U;
                u64 chunk_lba = first + completed_sectors;
                command.dword[10] = (u32)chunk_lba;
                command.dword[11] = (u32)(chunk_lba >> 32);
                command.dword[12] = (u32)chunk_sectors - 1U;
                status = nvme_set_data_prps(&command, dma_data_iova, bytes,
                                            prp_list, prp_list_iova) == 0
                             ? nvme_submit(sq_doorbell, cq_doorbell, sq, cq,
                                           sq_tail, cq_head, command_id, phase,
                                           &command, 0)
                             : -1;
                if (status != 0) {
                    fatal = 1;
                    u64 completion = ((u64)cq[*cq_head].status << 48) |
                                     ((u64)cq[*cq_head].command_id << 32) |
                                     ((u64)*command_id << 16) |
                                     ((u64)*cq_head << 8) |
                                     ((u64)*phase << 4) |
                                     ((u32)(-status) & 0xFU);
                    syscall2(SYS_DEBUG_U64,
                             (u64)"NVMe block CQE/CID/failure stage",
                             completion);
                    break;
                }
                if (operation == BLOCK_DRIVER_READ) {
                    for (u64 i = 0; i < bytes; ++i)
                        request_data[byte_offset + i] = dma_data[i];
                }
                completed_sectors += chunk_sectors;
            }
            long cpu_unmap = (long)syscall2(
                SYS_MEMOBJ_UNMAP, (u64)message->cap_handle, BLOCK_IO_VIRT);
            if (cpu_unmap != 0) {
                syscall2(SYS_DEBUG_U64, (u64)"NVMe block CPU unmap failed",
                         (u64)cpu_unmap);
                status = -1;
                fatal = 1;
            }
        } else {
            syscall2(SYS_DEBUG_U64, (u64)"NVMe block MemoryObject map failed",
                     (u64)message->cap_handle);
        }
    }

    message->label = BLOCK_DRIVER_REPLY_LABEL;
    message->data[0] = status == 0 ? 0U : 1U;
    message->data[1] = 0;
    message->data[2] = 0;
    message->cap_handle = -1;
    message->cap_rights = 0;
    message->cap_flags = 0;
    message->reserved = 0;
    return fatal;
}

void _start(void) {
    kernel_device_info_t info = {0};
    if (driver_pci_get_info(DEVICE_CAP, &info) != 0 ||
        info.class_code != 0x010802U) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"NVMe test: assigned PCI function is not NVMe",
                 info.class_code);
        syscall1(SYS_THREAD_EXIT, 0);
        for (;;) __asm__ volatile("pause");
    }
    device_valid = 1;
    if (!(info.bars[0].flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (info.bars[0].flags & KERNEL_DEVICE_BAR_IO) ||
        info.bars[0].size < 0x2000U ||
        (info.bars[0].base & (PAGE_BYTES - 1U)))
        fail("NVMe test: BAR0 does not cover controller registers",
             info.bars[0].size);
    u64 rc = (u64)driver_mmio_mapping_create(
        NVME_MMIO_CAP, NVME_MMIO_BASE, 0, NVME_MMIO_PAGES,
        MMIO_MAP_WRITE, &nvme_mmio);
    if ((long)rc != 0) fail("NVMe test: BAR0 MMIO map failed", rc);
    registers = (volatile u32 *)NVME_MMIO_BASE;

    rc = (u64)driver_dma_buffer_create_direction_ex(
        MEMORY_BROKER_CAP, DEVICE_CAP, 0x200000ULL,
        DMA_OBJECT_PAGES, DMA_OBJECT_PAGES, 0, DMA_ACTIVE_PAGES,
        MEMOBJ_MAP_WRITE | MEMOBJ_MAP_HUGE,
        DRIVER_DMA_BIDIRECTIONAL, 48, &dma_buffer);
    if ((long)rc != 0) fail("NVMe test: queue DMA mapping failed", rc);
    u8 *memory = (u8 *)dma_buffer.virtual_base;
    for (u32 i = 0; i < DMA_ACTIVE_PAGES * PAGE_BYTES; ++i) memory[i] = 0;

    u64 cap = *(volatile u64 *)(NVME_MMIO_BASE + NVME_REG_CAP);
    u32 version = registers[NVME_REG_VS / 4];
    u32 queue_entries = (u32)(cap & 0xFFFFU) + 1U;
    u32 timeout = (u32)((cap >> 24) & 0xFFU);
    if (queue_entries < QUEUE_DEPTH || (cap & (1ULL << 16)) == 0 ||
        (cap & (0xFULL << 48)) != 0 || timeout == 0 ||
        version < 0x00010100U)
        fail("NVMe test: controller capabilities unsupported",
             ((u64)version << 32) | queue_entries);

    if (controller_disable() != 0)
        fail("NVMe test: controller would not disable", registers[NVME_REG_CSTS / 4]);
    nvme_command_t *admin_sq = (nvme_command_t *)(memory + 0U * PAGE_BYTES);
    nvme_completion_t *admin_cq =
        (nvme_completion_t *)(memory + 1U * PAGE_BYTES);
    nvme_command_t *io_sq = (nvme_command_t *)(memory + 2U * PAGE_BYTES);
    nvme_completion_t *io_cq =
        (nvme_completion_t *)(memory + 3U * PAGE_BYTES);
    u64 admin_sq_iova = dma_iova_for_offset(
        0U * PAGE_BYTES, QUEUE_DEPTH * sizeof(*admin_sq));
    u64 admin_cq_iova = dma_iova_for_offset(
        1U * PAGE_BYTES, QUEUE_DEPTH * sizeof(*admin_cq));
    u64 io_sq_iova = dma_iova_for_offset(
        2U * PAGE_BYTES, QUEUE_DEPTH * sizeof(*io_sq));
    u64 io_cq_iova = dma_iova_for_offset(
        3U * PAGE_BYTES, QUEUE_DEPTH * sizeof(*io_cq));
    u64 controller_data_iova = dma_iova_for_offset(4U * PAGE_BYTES,
                                                   PAGE_BYTES);
    u64 namespace_data_iova = dma_iova_for_offset(5U * PAGE_BYTES,
                                                  PAGE_BYTES);
    u64 prp_list_iova = dma_iova_for_offset(
        NVME_PRP_LIST_PAGE * PAGE_BYTES, PAGE_BYTES);
    if (admin_sq_iova == UINT64_MAX || admin_cq_iova == UINT64_MAX ||
        io_sq_iova == UINT64_MAX || io_cq_iova == UINT64_MAX ||
        controller_data_iova == UINT64_MAX ||
        namespace_data_iova == UINT64_MAX || prp_list_iova == UINT64_MAX)
        fail("NVMe test: DMA structure escaped mapped IOVA range", 0);
    u64 *prp_list = (u64 *)(memory + NVME_PRP_LIST_PAGE * PAGE_BYTES);
    u16 admin_sq_tail = 0, admin_cq_head = 0;
    u16 io_sq_tail = 0, io_cq_head = 0;
    u16 admin_id = 0, io_id = 0;
    u8 admin_phase = 1, io_phase = 1;
    u32 dstrd = (u32)((cap >> 32) & 0xFU);
    volatile u32 *admin_sq_doorbell =
        (volatile u32 *)(NVME_MMIO_BASE + NVME_REG_DBS);
    volatile u32 *admin_cq_doorbell = admin_sq_doorbell + (1U << dstrd);
    volatile u32 *io_sq_doorbell = admin_sq_doorbell + (2U << dstrd);
    volatile u32 *io_cq_doorbell = admin_sq_doorbell + (3U << dstrd);

    /* The controller was disabled before assigning it bus mastering. Every
     * queue and data page is now covered by the device-scoped IOMMU map. */
    if ((long)syscall2(SYS_DEVICE_BUS_MASTER, DEVICE_CAP, 1) != 0)
        fail("NVMe test: Bus Master denied", 0);
    long irq = (long)syscall2(SYS_IRQ_MSI, DEVICE_CAP, OS_IRQ_MSI_MODE_AUTO);
    if (irq < 0 || (u64)irq > INT32_MAX)
        fail("NVMe test: MSI-X allocation failed", (u64)irq);
    irq_cap = (u32)irq;
    if (syscall2(SYS_IRQ_BIND, irq_cap, IRQ_ENDPOINT_CAP) != 0)
        fail("NVMe test: MSI-X endpoint bind failed", irq_cap);
    if (NVME_TEST_MSIX_ROUTES) {
        long endpoint = (long)syscall0(SYS_EP_CREATE);
        long second = (long)syscall2(SYS_IRQ_MSI, DEVICE_CAP, OS_IRQ_MSI_MODE_MSIX);
        if (endpoint < 0 || second < 0 || endpoint >= CAP_HANDLE_LIMIT ||
            second >= CAP_HANDLE_LIMIT ||
            syscall2(SYS_IRQ_BIND, (u32)second, (u32)endpoint) != 0)
            fail("NVMe test: second MSI-X route failed", (u64)second);
        io_irq_endpoint = (u32)endpoint;
        io_irq_cap = (u32)second;
        os_irq_msi_info_t first_info = {0}, second_info = {0};
        if (syscall3(SYS_IRQ_MSI_INFO, irq_cap, (u64)&first_info, sizeof(first_info)) ||
            syscall3(SYS_IRQ_MSI_INFO, io_irq_cap, (u64)&second_info, sizeof(second_info)) ||
            first_info.mode != OS_IRQ_MSI_MODE_MSIX || second_info.mode != OS_IRQ_MSI_MODE_MSIX ||
            first_info.message_id != 0U || second_info.message_id != 1U ||
            first_info.interrupt_vector == second_info.interrupt_vector)
            fail("NVMe test: invalid MSI-X route metadata", second_info.message_id);
    }

    /* Keep vector 0 masked while admin completions are polled. The I/O CQ
     * enables this vector and the test unmasks it only after queue setup. */
    registers[0x000C / 4] = 1U;

    registers[NVME_REG_AQA / 4] = ((QUEUE_DEPTH - 1U) << 16) |
                                   (QUEUE_DEPTH - 1U);
    *(volatile u64 *)(NVME_MMIO_BASE + NVME_REG_ASQ) = admin_sq_iova;
    *(volatile u64 *)(NVME_MMIO_BASE + NVME_REG_ACQ) = admin_cq_iova;
    registers[NVME_REG_CC / 4] = NVME_CC_EN | (6U << 16) | (4U << 20);
    controller_enabled = 1;
    if (wait_register(&registers[NVME_REG_CSTS / 4], NVME_CSTS_RDY,
                      NVME_CSTS_RDY, (u64)timeout * 50U + 100U) != 0)
        fail("NVMe test: controller ready timeout", registers[NVME_REG_CSTS / 4]);

    nvme_command_t command = {0};
    command.dword[0] = NVME_OP_IDENTIFY;
    command.dword[6] = (u32)controller_data_iova;
    command.dword[7] = (u32)(controller_data_iova >> 32);
    command.dword[10] = 1U; /* CNS=controller. */
    if (nvme_admin(admin_sq_doorbell, admin_cq_doorbell,
                   admin_sq, admin_cq, &admin_sq_tail,
                   &admin_cq_head, &admin_id, &admin_phase,
                   &command) != 0)
        fail("NVMe test: Identify Controller failed", admin_cq[0].status);
    u32 controller_vid = *(u32 *)(memory + 4U * PAGE_BYTES);
    u32 controller_nn = *(u32 *)(memory + 4U * PAGE_BYTES + 516U);
    u8 mdts = memory[4U * PAGE_BYTES + 77U];
    u32 max_transfer_sectors = BLOCK_MAX_SECTORS;
    u32 mpsmin = (u32)((cap >> 48) & 0xFU);
    if (mpsmin != 0)
        fail("NVMe test: controller minimum page size unsupported", mpsmin);
    if (mdts && mdts < 9U) {
        u64 maximum_bytes = 1ULL << (12U + mdts);
        max_transfer_sectors = (u32)(maximum_bytes / 512U);
    }
    if (!max_transfer_sectors || max_transfer_sectors > BLOCK_MAX_SECTORS)
        fail("NVMe test: invalid maximum transfer size", max_transfer_sectors);
    syscall2(SYS_DEBUG_U64, (u64)"NVMe maximum command sectors",
             max_transfer_sectors);
    if (!controller_nn)
        fail("NVMe test: controller reports no namespaces",
             ((u64)controller_nn << 32) | controller_vid);

    command = (nvme_command_t){0};
    command.dword[0] = NVME_OP_IDENTIFY;
    command.dword[1] = 1U; /* NSID=1. */
    command.dword[6] = (u32)namespace_data_iova;
    command.dword[7] = (u32)(namespace_data_iova >> 32);
    command.dword[10] = 0U; /* CNS=namespace. */
    if (nvme_admin(admin_sq_doorbell, admin_cq_doorbell,
                   admin_sq, admin_cq, &admin_sq_tail,
                   &admin_cq_head, &admin_id, &admin_phase,
                   &command) != 0)
        fail("NVMe test: Identify Namespace failed", admin_cq[1].status);
    u8 *ns_data = memory + 5U * PAGE_BYTES;
    u64 namespace_blocks = *(u64 *)(ns_data + 0U);
    u8 format_index = ns_data[26] & 0x0FU;
    u8 format_count = ns_data[25];
    u8 lba_shift = ns_data[128U + (u32)format_index * 4U + 2U];
    if (!namespace_blocks || format_index > format_count || lba_shift != 9U)
        fail("NVMe test: namespace format is not 512-byte LBA",
             ((u64)namespace_blocks << 16) | lba_shift);

    command = (nvme_command_t){0};
    command.dword[0] = NVME_OP_CREATE_IO_CQ;
    command.dword[6] = (u32)io_cq_iova;
    command.dword[7] = (u32)(io_cq_iova >> 32);
    command.dword[10] = 1U | ((QUEUE_DEPTH - 1U) << 16);
    command.dword[11] = 1U | (1U << 1) | (NVME_TEST_MSIX_ROUTES ? (1U << 16) : 0U);
    if (nvme_admin(admin_sq_doorbell, admin_cq_doorbell,
                   admin_sq, admin_cq, &admin_sq_tail,
                   &admin_cq_head, &admin_id, &admin_phase,
                   &command) != 0)
        fail("NVMe test: Create I/O CQ failed", admin_cq[2].status);

    command = (nvme_command_t){0};
    command.dword[0] = NVME_OP_CREATE_IO_SQ;
    command.dword[6] = (u32)io_sq_iova;
    command.dword[7] = (u32)(io_sq_iova >> 32);
    command.dword[10] = 1U | ((QUEUE_DEPTH - 1U) << 16);
    command.dword[11] = 1U | (1U << 16); /* PC=1, CQID=1. */
    if (nvme_admin(admin_sq_doorbell, admin_cq_doorbell,
                   admin_sq, admin_cq, &admin_sq_tail,
                   &admin_cq_head, &admin_id, &admin_phase,
                   &command) != 0)
        fail("NVMe test: Create I/O SQ failed", admin_cq[3].status);
    registers[0x0010 / 4] = 1U; /* INTMC: unmask MSI-X vector 0. */
    __asm__ volatile("mfence" ::: "memory");

    /* Probe LBA 2, which contains the ext superblock in the QEMU image. */
    u64 probe_iova = dma_iova_for_offset(
        NVME_TEST_DATA_PAGE * PAGE_BYTES,
        (DMA_ACTIVE_PAGES - NVME_TEST_DATA_PAGE) * PAGE_BYTES);
    if (probe_iova == UINT64_MAX)
        fail("NVMe test: probe data escaped mapped IOVA range", 0);
    command = (nvme_command_t){0};
    command.dword[0] = NVME_OP_READ;
    command.dword[1] = 1U;
    command.dword[6] = (u32)probe_iova;
    command.dword[7] = (u32)(probe_iova >> 32);
    command.dword[10] = 2U;
    command.dword[12] = 0U;
    if (nvme_submit(io_sq_doorbell, io_cq_doorbell, io_sq, io_cq,
                    &io_sq_tail, &io_cq_head, &io_id, &io_phase,
                    &command, 1) != 0)
        fail("NVMe test: namespace probe read failed", 2U);
    u8 *disk_image = memory + NVME_TEST_DATA_PAGE * PAGE_BYTES;
    u32 ext2_magic = (u32)disk_image[56U] |
                     ((u32)disk_image[57U] << 8);
    if (ext2_magic != 0xEF53U)
        fail("NVMe test: NVMe probe payload mismatch", ext2_magic);
    syscall2(SYS_DEBUG_U64,
             (u64)"NVMe DMA read verified ext2 superblock", ext2_magic);
    if (NVME_TEST_MSIX_ROUTES) {
        /* This probe completes only after an interrupt arrives on message 1.
         * Keep the test disk read-only and stop before block registration. */
        if (controller_disable() != 0 || drain_nvme_irq() != 0 ||
            syscall1(SYS_IRQ_UNBIND, io_irq_cap) != 0 ||
            syscall1(SYS_IRQ_UNBIND, irq_cap) != 0)
            fail("NVMe test: MSI-X route cleanup failed", 0);
        syscall2(SYS_DEBUG_U64, (u64)"NVMe MSI-X message 1 interrupt and DMA read PASS", 1U);
        cleanup();
        syscall1(SYS_THREAD_EXIT, 0);
        for (;;) __asm__ volatile("pause");
    }

    /* Exercise a two-sector write on unused tail sectors before exposing the
     * namespace as a filesystem. This isolates command/DMA support from ext4. */
    for (u32 i = 0; i < 1024U; ++i)
        disk_image[i] = (u8)(i * 37U + 11U);
    command = (nvme_command_t){0};
    command.dword[0] = NVME_OP_WRITE;
    command.dword[1] = 1U;
    command.dword[10] = 2046U;
    command.dword[12] = 1U;
    if (nvme_set_data_prps(&command, probe_iova, 1024U, prp_list,
                           prp_list_iova) != 0 ||
        nvme_submit(io_sq_doorbell, io_cq_doorbell, io_sq, io_cq,
                    &io_sq_tail, &io_cq_head, &io_id, &io_phase,
                    &command, 1) != 0)
        fail("NVMe test: two-sector write command failed", 2046U);
    for (u32 i = 0; i < 1024U; ++i) disk_image[i] = 0;
    command = (nvme_command_t){0};
    command.dword[0] = NVME_OP_READ;
    command.dword[1] = 1U;
    command.dword[10] = 2046U;
    command.dword[12] = 1U;
    if (nvme_set_data_prps(&command, probe_iova, 1024U, prp_list,
                           prp_list_iova) != 0 ||
        nvme_submit(io_sq_doorbell, io_cq_doorbell, io_sq, io_cq,
                    &io_sq_tail, &io_cq_head, &io_id, &io_phase,
                    &command, 1) != 0)
        fail("NVMe test: write readback command failed", 2046U);
    for (u32 i = 0; i < 1024U; ++i) {
        if (disk_image[i] != (u8)(i * 37U + 11U))
            fail("NVMe test: write readback data mismatch", i);
    }
    syscall2(SYS_DEBUG_U64, (u64)"NVMe DMA write/readback verified", 2046U);

    if (syscall4(SYS_BLOCK_REGISTER_ENDPOINT, BLOCK_SNAPSHOT_CAP,
                 BLOCK_ENDPOINT_CAP, 512U, namespace_blocks) != 0)
        fail("NVMe test: live block service registration failed",
             namespace_blocks);
    syscall2(SYS_DEBUG_U64, (u64)"NVMe endpoint block service registered",
             namespace_blocks);

    for (;;) {
        ipc_msg_t request = {0};
        if (syscall2(SYS_EP_RECV, BLOCK_ENDPOINT_CAP, (u64)&request) != 0)
            fail("NVMe test: endpoint receive failed", 0);
        if (request.label == BLOCK_DRIVER_REQUEST_LABEL) {
            int fatal = serve_block_request(
                &request, namespace_blocks, io_sq_doorbell, io_cq_doorbell,
                io_sq, io_cq, &io_sq_tail, &io_cq_head, &io_id, &io_phase,
                max_transfer_sectors,
                memory + NVME_TEST_DATA_PAGE * PAGE_BYTES,
                probe_iova,
                prp_list, prp_list_iova);
            if (syscall2(SYS_EP_REPLY, BLOCK_ENDPOINT_CAP,
                         (u64)&request) != 0)
                fail("NVMe test: block request reply failed",
                     request.data[0]);
            if (fatal) {
                syscall2(SYS_DEBUG_U64,
                         (u64)"NVMe block service stopped after I/O failure",
                         request.data[0]);
                cleanup();
                syscall1(SYS_THREAD_EXIT, 0);
                for (;;) __asm__ volatile("pause");
            }
        } else if (irq_cap != UINT32_MAX &&
                   syscall1(SYS_IRQ_ACK, irq_cap) != 0) {
            fail("NVMe test: interrupt acknowledgement failed", request.label);
        }
    }
}
