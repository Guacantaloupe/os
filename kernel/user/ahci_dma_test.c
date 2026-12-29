/* Isolated AHCI DMA/MSI probe and block service. The driver gets one
 * controller, one MMIO page, a private interrupt endpoint, and a 64-page DMA
 * pool whose 64 KiB data window serves the block-service bounce. It never
 * receives unrestricted physical memory or raw PCI configuration writes. */

#include "../include/abi/syscall.h"
#include "../include/abi/block.h"
#include "driver_dma_pool.h"
#include "driver_mmio.h"
#include "driver_pci.h"

typedef unsigned long u64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define DEVICE_CAP 0
#define HBA_MMIO_CAP 1
#define MEMORY_BROKER_CAP 2
#define SYS_MMIO_MAP_VIRT 0x500000ULL
#define PAGE_BYTES 4096ULL

#define HBA_CAP 0x00
#define HBA_GHC 0x04
#define HBA_IS  0x08
#define HBA_PI  0x0C
#define HBA_VS  0x10
#define HBA_PORT_BASE 0x100
#define PORT_STRIDE 0x80
#define PXCLB 0x00
#define PXFB 0x08
#define PXIS 0x10
#define PXIE 0x14
#define PXCMD 0x18
#define PXTFD 0x20
#define PXSSTS 0x28
#define PXSERR 0x30
#define PXCI 0x38

#define PXCMD_ST (1U << 0)
#define PXCMD_FRE (1U << 4)
#define PXCMD_FR (1U << 14)
#define PXCMD_CR (1U << 15)
#define PXIS_TFES (1U << 30)
#define IRQ_ENDPOINT_CAP 3
#define BLOCK_SNAPSHOT_CAP 4
#define AHCI_BLOCK_DEVICE_ID 3U
#define BLOCK_IO_VIRT 0x40000000ULL
#define BLOCK_MAX_SECTORS 2048U
#define BLOCK_BOUNCE_BYTES (64U * 1024U)
#define ATA_CMD_IDENTIFY 0xECU
#define ATA_CMD_READ_DMA_EXT 0x25U
#define ATA_CMD_WRITE_DMA_EXT 0x35U
#define ATA_CMD_FLUSH_CACHE_EXT 0xEAU

#ifndef AHCI_IO_DIAG
#define AHCI_IO_DIAG 0
#endif
enum {
    AHCI_DIAG_WAIT_CR = 0,
    AHCI_DIAG_WAIT_FR = 1,
    AHCI_DIAG_WAIT_PXCI = 2,
    AHCI_DIAG_WAIT_OTHER = 3
};
#if AHCI_IO_DIAG
#define AHCI_DIAG_SLOW_TICKS 50ULL
#define AHCI_DIAG_MAX_LOGS 8U
static u64 diag_req_tick;
static u64 diag_map_tick;
static u64 diag_ata_tick;
static u64 diag_unmap_tick;
static u64 diag_serve_end_tick;
static u64 diag_reply_end_tick;
static u64 diag_phase_ticks[4];
static u32 diag_phase_loops[4];
static u32 diag_phase_timeouts[4];
static u32 diag_sequence;
static u32 diag_logs;
static u32 diag_ata_commands;
static u64 diag_operation;
static u64 diag_first;
static u64 diag_count;
#endif

static u32 device_valid;
static driver_mmio_mapping_t hba_mmio = DRIVER_MMIO_MAPPING_INITIALIZER;
static u32 irq_cap = UINT32_MAX;
static driver_dma_pool_t dma_pool = DRIVER_DMA_POOL_INITIALIZER;
static driver_dma_region_t dma_arena = DRIVER_DMA_REGION_INITIALIZER;
static u64 command_dma_iova;
static u64 data_dma_iova;
static volatile u32 *active_port;
static volatile u32 *active_hba;
static int wait_clear(volatile u32 *reg, u32 mask, u64 timeout_ticks,
                      u32 phase);
static int stop_engine(volatile u32 *port);

/* Tear down device authority before releasing any memory the controller could
 * still reference. This is used on both success and every post-probe failure. */
static void cleanup(void) {
    if (active_hba) active_hba[HBA_GHC / 4] &= ~(1U << 1);
    if (active_port) {
        active_port[PXIE / 4] = 0;
        if (hba_mmio.mapped) (void)stop_engine(active_port);
        active_port = 0;
    }
    active_hba = 0;
    if (device_valid) {
        (void)syscall2(SYS_DEVICE_BUS_MASTER, DEVICE_CAP, 0);
        device_valid = 0;
    }
    if (dma_pool.backing.object_cap != UINT64_MAX)
        (void)driver_dma_pool_destroy(DEVICE_CAP, &dma_pool);
    if (hba_mmio.mapped) (void)driver_mmio_mapping_destroy(&hba_mmio);
}

static _Noreturn void fail(const char *message, u64 value) {
    syscall2(SYS_DEBUG_U64, (u64)message, value);
    cleanup();
    syscall1(SYS_THREAD_EXIT, 0);
    for (;;) __asm__ volatile("pause");
}

static u64 ticks(void) {
    return syscall1(SYS_CLOCK_TICKS, 0);
}

#if AHCI_IO_DIAG
static void diag_reset_request(u64 operation, u64 first, u64 count) {
    diag_sequence++;
    diag_operation = operation;
    diag_first = first;
    diag_count = count;
    for (u32 i = 0; i < 4; ++i) {
        diag_phase_ticks[i] = 0;
        diag_phase_loops[i] = 0;
        diag_phase_timeouts[i] = 0;
    }
    diag_req_tick = ticks();
    diag_map_tick = diag_req_tick;
    diag_ata_tick = diag_req_tick;
    diag_unmap_tick = diag_req_tick;
    diag_ata_commands = 0;
}

static void diag_record_wait(u32 phase, u64 elapsed, u32 loops,
                             u32 timeouts) {
    if (phase >= 4) return;
    diag_phase_ticks[phase] += elapsed;
    diag_phase_loops[phase] += loops;
    diag_phase_timeouts[phase] += timeouts;
}

static char *diag_append_text(char *p, const char *s) {
    while (*s) *p++ = *s++;
    return p;
}

static char *diag_append_u64(char *p, u64 value) {
    char reversed[24];
    u32 count = 0;
    if (!value) {
        *p++ = '0';
        return p;
    }
    while (value) {
        reversed[count++] = (char)('0' + (u32)(value % 10U));
        value /= 10U;
    }
    while (count) *p++ = reversed[--count];
    return p;
}

static void diag_emit(char *message) {
    *message = '\0';
    syscall1(SYS_DEBUG_LOG, (u64)message);
}

static void diag_finish_request(void) {
    if (!diag_sequence || diag_logs >= AHCI_DIAG_MAX_LOGS) return;
    diag_reply_end_tick = ticks();
    u64 total = diag_reply_end_tick - diag_req_tick;
    if (total < AHCI_DIAG_SLOW_TICKS) return;
    diag_logs++;
    u64 serve = diag_serve_end_tick - diag_req_tick;
    u64 reply = diag_reply_end_tick - diag_serve_end_tick;
    char message[80];
    char *p = message;
    p = diag_append_text(p, "DIAG r=");
    p = diag_append_u64(p, diag_sequence);
    p = diag_append_text(p, " o=");
    p = diag_append_u64(p, diag_operation);
    p = diag_append_text(p, " f=");
    p = diag_append_u64(p, diag_first);
    p = diag_append_text(p, " c=");
    p = diag_append_u64(p, diag_count);
    p = diag_append_text(p, " t=");
    p = diag_append_u64(p, diag_req_tick);
    p = diag_append_text(p, " sv=");
    p = diag_append_u64(p, serve);
    p = diag_append_text(p, " rp=");
    p = diag_append_u64(p, reply);
    p = diag_append_text(p, " tot=");
    p = diag_append_u64(p, total);
    diag_emit(p);
    p = message;
    p = diag_append_text(p, "DIAG map=");
    p = diag_append_u64(p, diag_map_tick - diag_req_tick);
    p = diag_append_text(p, " ata=");
    p = diag_append_u64(p, diag_ata_tick - diag_map_tick);
    p = diag_append_text(p, " unm=");
    p = diag_append_u64(p, diag_unmap_tick - diag_ata_tick);
    p = diag_append_text(p, " cmd=");
    p = diag_append_u64(p, diag_ata_commands);
    diag_emit(p);
    p = message;
    p = diag_append_text(p, "DIAG wait cr=");
    p = diag_append_u64(p, diag_phase_ticks[AHCI_DIAG_WAIT_CR]);
    p = diag_append_text(p, "/");
    p = diag_append_u64(p, diag_phase_loops[AHCI_DIAG_WAIT_CR]);
    p = diag_append_text(p, "/");
    p = diag_append_u64(p, diag_phase_timeouts[AHCI_DIAG_WAIT_CR]);
    p = diag_append_text(p, " fr=");
    p = diag_append_u64(p, diag_phase_ticks[AHCI_DIAG_WAIT_FR]);
    p = diag_append_text(p, "/");
    p = diag_append_u64(p, diag_phase_loops[AHCI_DIAG_WAIT_FR]);
    p = diag_append_text(p, "/");
    p = diag_append_u64(p, diag_phase_timeouts[AHCI_DIAG_WAIT_FR]);
    p = diag_append_text(p, " px=");
    p = diag_append_u64(p, diag_phase_ticks[AHCI_DIAG_WAIT_PXCI]);
    p = diag_append_text(p, "/");
    p = diag_append_u64(p, diag_phase_loops[AHCI_DIAG_WAIT_PXCI]);
    p = diag_append_text(p, "/");
    p = diag_append_u64(p, diag_phase_timeouts[AHCI_DIAG_WAIT_PXCI]);
    diag_emit(p);
}
#endif

static int wait_clear(volatile u32 *reg, u32 mask, u64 timeout_ticks,
                      u32 phase) {
#if AHCI_IO_DIAG
    u64 start = ticks();
    u64 deadline = start + timeout_ticks;
    u32 loops = 0;
#else
    (void)phase;
    u64 deadline = ticks() + timeout_ticks;
#endif
    while (*reg & mask) {
#if AHCI_IO_DIAG
        loops++;
        u64 now = ticks();
        if (now >= deadline) {
            diag_record_wait(phase, now - start, loops, 1);
            return -1;
        }
#else
        if (ticks() >= deadline) return -1;
#endif
        syscall1(SYS_YIELD, 0);
    }
#if AHCI_IO_DIAG
    diag_record_wait(phase, ticks() - start, loops, 0);
#endif
    return 0;
}

/* AHCI requires stopping the command engine before the FIS receive engine. */
static int stop_engine(volatile u32 *port) {
    port[PXCMD / 4] &= ~PXCMD_ST;
    if (wait_clear(&port[PXCMD / 4], PXCMD_CR, 200,
                   AHCI_DIAG_WAIT_CR) != 0) return -1;
    port[PXCMD / 4] &= ~PXCMD_FRE;
    return wait_clear(&port[PXCMD / 4], PXCMD_FR, 200,
                      AHCI_DIAG_WAIT_FR);
}

static int issue_read(volatile u32 *hba, volatile u32 *port,
                      u32 port_number, u32 interrupt_cap,
                      u8 *command_page, u64 command_iova,
                      u64 data_iova, u32 lba) {
    if (stop_engine(port) != 0)
        return -1;
    for (u32 i = 0; i < PAGE_BYTES; ++i) command_page[i] = 0;
    u64 table_iova = command_iova + 0x600;

    /* One command header, one H2D register FIS, and one 512-byte PRDT. */
    u32 *header = (u32 *)command_page;
    header[0] = 5U | (1U << 16);
    header[2] = (u32)table_iova;
    header[3] = (u32)(table_iova >> 32);

    u8 *fis = command_page + 0x600;
    fis[0] = 0x27;
    fis[1] = 0x80;
    fis[2] = 0xC8; /* READ DMA, LBA28 */
    fis[4] = (u8)lba;
    fis[5] = (u8)(lba >> 8);
    fis[6] = (u8)(lba >> 16);
    fis[7] = 0x40;
    fis[12] = 1;

    u32 *prdt = (u32 *)(command_page + 0x680);
    prdt[0] = (u32)data_iova;
    prdt[1] = (u32)(data_iova >> 32);
    prdt[2] = 0;
    prdt[3] = 511; /* DBC is zero based; this transfers 512 bytes. */

    port[PXCLB / 4] = (u32)command_iova;
    port[(PXCLB + 4) / 4] = (u32)(command_iova >> 32);
    port[PXFB / 4] = (u32)(command_iova + 0x400);
    port[(PXFB + 4) / 4] = (u32)((command_iova + 0x400) >> 32);
    port[PXIS / 4] = 0xFFFFFFFFU;
    port[PXSERR / 4] = 0xFFFFFFFFU;
    port[PXCMD / 4] |= PXCMD_FRE | PXCMD_ST;
    __asm__ volatile("mfence" ::: "memory");
    port[PXCI / 4] = 1;
    ipc_msg_t event = {0};
    if (syscall2(SYS_EP_RECV, IRQ_ENDPOINT_CAP, (u64)&event) != 0)
        return -1;
    u32 port_status = port[PXIS / 4];
    u32 global_status = hba[HBA_IS / 4];
    if (!(port_status & 1U) || (port_status & PXIS_TFES) ||
        !(global_status & (1U << port_number)) ||
        (port[PXCI / 4] & 1U))
        return -1;
    port[PXIS / 4] = port_status;
    hba[HBA_IS / 4] = 1U << port_number;
    __asm__ volatile("mfence" ::: "memory");
    return syscall1(SYS_IRQ_ACK, interrupt_cap) == 0 ? 0 : -1;
}

/* Reuse the already-running AHCI command engine after the first read. This
 * verifies that a device sees CPU updates to a live command-list DMA mapping,
 * the lifecycle used by miniports that keep PxCMD.ST set between requests. */
static int issue_ata_running(volatile u32 *hba, volatile u32 *port,
                             u32 port_number, u32 interrupt_cap,
                             u8 *command_page, u64 command_iova,
                             u64 data_iova, u8 command) {
    if (!hba || !port || !command_page || !command_iova || !data_iova ||
        (port[PXCMD / 4] & (PXCMD_ST | PXCMD_FRE)) !=
            (PXCMD_ST | PXCMD_FRE) || (port[PXCI / 4] & 1U))
        return -1;

    for (u32 i = 0; i < PAGE_BYTES; ++i) command_page[i] = 0;
    u32 *header = (u32 *)command_page;
    header[0] = 5U | (1U << 16);
    /* Match StorAHCI's command-table offset within its shared extension. */
    u64 table_iova = command_iova + 0x500U;
    header[2] = (u32)table_iova;
    header[3] = (u32)(table_iova >> 32);
    u8 *fis = command_page + 0x500U;
    fis[0] = 0x27U;
    fis[1] = 0x80U;
    fis[2] = command;
    if (command == ATA_CMD_IDENTIFY) fis[12] = 1U;
    u32 *prdt = (u32 *)(command_page + 0x580U);
    prdt[0] = (u32)data_iova;
    prdt[1] = (u32)(data_iova >> 32);
    prdt[3] = 511U;

    port[PXIS / 4] = 0xFFFFFFFFU;
    port[PXSERR / 4] = 0xFFFFFFFFU;
    hba[HBA_IS / 4] = 1U << port_number;
    __asm__ volatile("mfence" ::: "memory");
    port[PXCI / 4] = 1U;
    ipc_msg_t event = {0};
    if (syscall2(SYS_EP_RECV, IRQ_ENDPOINT_CAP, (u64)&event) != 0)
        return -1;
    u32 port_status = port[PXIS / 4];
    u32 global_status = hba[HBA_IS / 4];
    if (!(port_status & 1U) || (port_status & PXIS_TFES) ||
        !(global_status & (1U << port_number)) ||
        (port[PXCI / 4] & 1U))
        return -1;
    port[PXIS / 4] = port_status;
    hba[HBA_IS / 4] = 1U << port_number;
    __asm__ volatile("mfence" ::: "memory");
    return syscall1(SYS_IRQ_ACK, interrupt_cap) == 0 ? 0 : -1;
}

/* Execute one LBA48 command using polling. RPC requests and IRQ messages share
 * an endpoint, so the long device wait must not consume an unrelated call. */
static int issue_ata_poll(volatile u32 *hba, volatile u32 *port,
                          u8 *command_page, u64 command_iova, u8 command,
                          u64 lba, u32 sectors, u64 data_iova,
                          u32 data_bytes) {
    if (!hba || !port || !command_page ||
        ((command == ATA_CMD_READ_DMA_EXT ||
          command == ATA_CMD_WRITE_DMA_EXT || command == ATA_CMD_IDENTIFY) &&
         (!data_iova || !data_bytes || data_bytes > (1U << 22))) ||
        (command != ATA_CMD_FLUSH_CACHE_EXT &&
         command != ATA_CMD_IDENTIFY &&
         (command != ATA_CMD_READ_DMA_EXT &&
          command != ATA_CMD_WRITE_DMA_EXT)) ||
        (command != ATA_CMD_FLUSH_CACHE_EXT && !sectors) ||
        sectors > BLOCK_MAX_SECTORS || lba > 0x0000FFFFFFFFFFFFULL ||
        (uint64_t)sectors > 0x0001000000000000ULL - lba)
        return -1;
#if AHCI_IO_DIAG
    diag_ata_commands++;
#endif
    if (stop_engine(port) != 0) return -1;
    for (u32 i = 0; i < PAGE_BYTES; ++i) command_page[i] = 0;

    u64 table_iova = command_iova + 0x600U;
    u32 *header = (u32 *)command_page;
    header[0] = 5U |
                (command == ATA_CMD_WRITE_DMA_EXT ? (1U << 6) : 0U);
    header[2] = (u32)table_iova;
    header[3] = (u32)(table_iova >> 32);
    u8 *fis = command_page + 0x600U;
    fis[0] = 0x27U;
    fis[1] = 0x80U;
    fis[2] = command;
    if (command == ATA_CMD_READ_DMA_EXT ||
        command == ATA_CMD_WRITE_DMA_EXT) {
        fis[4] = (u8)lba;
        fis[5] = (u8)(lba >> 8);
        fis[6] = (u8)(lba >> 16);
        /* LBA48 HOB registers: LBA[31:24] in the previous sector-number
         * register (fis[8]), LBA[39:32] and LBA[47:40] in fis[9]/fis[10].
         * The device register only carries LBA[27:24] plus the LBA bit.
         * The old shift-by-32/40 mapping left LBA[31:24] in the wrong
         * register, so any read at LBA >= 2^24 sectors (8 GiB) could not
         * fetch the backup GPT and an 8 GiB data volume failed GPT parsing. */
        fis[7] = 0x40U | (u8)((lba >> 24) & 0x0FU);
        fis[8] = (u8)(lba >> 24);
        fis[9] = (u8)(lba >> 32);
        fis[10] = (u8)(lba >> 40);
        fis[12] = (u8)sectors;
        fis[13] = (u8)(sectors >> 8);
    }
    if (data_bytes) {
        u32 *prdt = (u32 *)(command_page + 0x680U);
        prdt[0] = (u32)data_iova;
        prdt[1] = (u32)(data_iova >> 32);
        prdt[2] = 0;
        prdt[3] = (data_bytes - 1U) & 0x003FFFFFU;
        header[0] |= 1U << 16; /* One PRDT entry. */
    }

    port[PXCLB / 4] = (u32)command_iova;
    port[(PXCLB + 4) / 4] = (u32)(command_iova >> 32);
    port[PXFB / 4] = (u32)(command_iova + 0x400U);
    port[(PXFB + 4) / 4] = (u32)((command_iova + 0x400U) >> 32);
    port[PXIS / 4] = 0xFFFFFFFFU;
    port[PXSERR / 4] = 0xFFFFFFFFU;
    port[PXIE / 4] = 0;
    hba[HBA_GHC / 4] &= ~(1U << 1);
    port[PXCMD / 4] |= PXCMD_FRE | PXCMD_ST;
    __asm__ volatile("mfence" ::: "memory");
    port[PXCI / 4] = 1U;
    int completed = wait_clear(&port[PXCI / 4], 1U, 500U,
                               AHCI_DIAG_WAIT_PXCI) == 0;
    u32 status = port[PXIS / 4];
    u32 task_file = port[PXTFD / 4];
    if (completed) {
        port[PXIS / 4] = status;
        hba[HBA_IS / 4] = 0xFFFFFFFFU;
        __asm__ volatile("mfence" ::: "memory");
    }
    return completed && !(status & PXIS_TFES) && !(task_file & 1U)
               ? 0 : -1;
}

static int serve_block_request(ipc_msg_t *message, volatile u32 *hba,
                               volatile u32 *port, u64 sector_count) {
    if (!message || message->label != BLOCK_DRIVER_REQUEST_LABEL) return -1;
    u64 operation = message->data[0];
    u64 first = message->data[1];
    u64 count64 = message->data[2];
    int status = -1;
    int fatal = 0;

    if (operation == BLOCK_DRIVER_FLUSH && !first && !count64 &&
        message->cap_flags == 0 && message->cap_handle < 0) {
        status = issue_ata_poll(hba, port, (u8 *)dma_arena.cpu_address,
                                command_dma_iova, ATA_CMD_FLUSH_CACHE_EXT,
                                0, 0, 0, 0);
#if AHCI_IO_DIAG
        diag_ata_tick = ticks();
        diag_unmap_tick = diag_ata_tick;
#endif
        if (status != 0) fatal = 1;
    } else if ((operation == BLOCK_DRIVER_READ ||
                operation == BLOCK_DRIVER_WRITE) &&
               count64 && count64 <= BLOCK_MAX_SECTORS &&
               first < sector_count && count64 <= sector_count - first &&
               message->cap_flags == IPC_CAP_PRESENT &&
               (message->cap_rights & (CAP_READ | CAP_WRITE)) ==
                   (CAP_READ | CAP_WRITE) && message->cap_handle >= 0) {
        u32 count = (u32)count64;
        u32 map_flags = operation == BLOCK_DRIVER_READ ? MEMOBJ_MAP_WRITE : 0;
        if (syscall3(SYS_MEMOBJ_MAP, (u64)message->cap_handle,
                     BLOCK_IO_VIRT, map_flags) == 0) {
#if AHCI_IO_DIAG
            diag_map_tick = ticks();
#endif
            u8 *request_data = (u8 *)BLOCK_IO_VIRT;
            volatile u8 *bounce =
                (volatile u8 *)((u8 *)dma_arena.cpu_address + PAGE_BYTES);
            const u32 bounce_sectors = (u32)(BLOCK_BOUNCE_BYTES / 512U);
            u32 completed = 0;
            status = 0;
            /* The request MemoryObject is a read+write grant, not a DMA
             * mapping grant. Bounce each request through the driver's own
             * permanently mapped DMA page, as the NVMe block service does. */
            while (status == 0 && completed < count) {
                u32 chunk = count - completed;
                if (chunk > bounce_sectors) chunk = bounce_sectors;
                u32 bytes = chunk * 512U;
                u32 offset = completed * 512U;
                if (operation == BLOCK_DRIVER_WRITE) {
                    for (u32 i = 0; i < bytes; ++i)
                        bounce[i] = request_data[offset + i];
                }
                status = issue_ata_poll(
                    hba, port, (u8 *)dma_arena.cpu_address,
                    command_dma_iova,
                    operation == BLOCK_DRIVER_READ ? ATA_CMD_READ_DMA_EXT
                                                   : ATA_CMD_WRITE_DMA_EXT,
                    first + completed, chunk, data_dma_iova, bytes);
                if (status == 0 && operation == BLOCK_DRIVER_READ) {
                    for (u32 i = 0; i < bytes; ++i)
                        request_data[offset + i] = bounce[i];
                }
                completed += chunk;
            }
#if AHCI_IO_DIAG
            diag_ata_tick = ticks();
#endif
            if (syscall2(SYS_MEMOBJ_UNMAP, (u64)message->cap_handle,
                         BLOCK_IO_VIRT) != 0) {
                status = -1;
                fatal = 1;
            }
#if AHCI_IO_DIAG
            diag_unmap_tick = ticks();
#endif
            if (status != 0) fatal = 1;
        } else {
            syscall2(SYS_DEBUG_U64,
                     (u64)"AHCI block MemoryObject map failed",
                     (u64)message->cap_handle);
        }
    }

    if (status != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"AHCI failed block operation",
                 operation);
        syscall2(SYS_DEBUG_U64, (u64)"AHCI failed block sector",
                 first);
        syscall2(SYS_DEBUG_U64, (u64)"AHCI failed block count", count64);
        syscall2(SYS_DEBUG_U64, (u64)"AHCI failed block port status",
                 port[PXIS / 4]);
        syscall2(SYS_DEBUG_U64, (u64)"AHCI failed block task file",
                 port[PXTFD / 4]);
        syscall2(SYS_DEBUG_U64, (u64)"AHCI failed block command issue",
                 port[PXCI / 4]);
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
    kernel_device_info_t device_info = {0};
    u64 rc = (u64)driver_pci_get_info(DEVICE_CAP, &device_info);
    if ((long)rc != 0 ||
        device_info.vendor_id != 0x8086U ||
        device_info.device_id != 0x2922U ||
        device_info.class_code != 0x010601U) {
        fail("AHCI DMA test: Device capability identity mismatch", rc);
    }
    device_valid = 1;
    const kernel_device_bar_info_t *abar = &device_info.bars[5];
    if (!(abar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (abar->flags & KERNEL_DEVICE_BAR_IO) ||
        (abar->base & (PAGE_BYTES - 1)) ||
        abar->size < PAGE_BYTES) {
        fail("AHCI DMA test: BAR5 does not cover mapped MMIO", abar->size);
    }
    syscall2(SYS_DEBUG_U64, (u64)"AHCI Device vendor/device",
             (u64)device_info.vendor_id |
                 ((u64)device_info.device_id << 16));

    rc = (u64)driver_mmio_mapping_create(
        HBA_MMIO_CAP, SYS_MMIO_MAP_VIRT, 0, 1, MMIO_MAP_WRITE, &hba_mmio);
    if ((long)rc != 0) fail("AHCI DMA test: MMIO map failed", rc);

    /* Match StorAHCI's 64-page common-buffer mapping exactly: 256 KiB
     * alignment and extent. This keeps the native AHCI control-path probe
     * comparable with the Windows miniport's low IOVA layout. */
    rc = (u64)driver_dma_pool_create(
        &dma_pool, MEMORY_BROKER_CAP, DEVICE_CAP, 0x200000ULL, 64, 64,
        DRIVER_DMA_BIDIRECTIONAL, 32);
    if ((long)rc != 0) fail("AHCI DMA test: pool allocation/map failed", rc);
    if (driver_dma_pool_alloc(&dma_pool, 64U * PAGE_BYTES,
                              64U * PAGE_BYTES, &dma_arena) != 0 ||
        driver_dma_pool_iova_for_range(
            &dma_pool, dma_arena.cpu_address, PAGE_BYTES,
            &command_dma_iova) != 0 ||
        driver_dma_pool_iova_for_range(
            &dma_pool, (const u8 *)dma_arena.cpu_address + PAGE_BYTES,
            BLOCK_BOUNCE_BYTES, &data_dma_iova) != 0)
        fail("AHCI DMA test: control buffer outside mapped IOVA range", 0);
    syscall2(SYS_DEBUG_U64, (u64)"AHCI aligned DMA IOVA",
             command_dma_iova);
    volatile u8 *data = (volatile u8 *)dma_arena.cpu_address + PAGE_BYTES;
    for (u32 i = 0; i < 512; ++i) data[i] = 0xA5;

    volatile u32 *hba = (volatile u32 *)SYS_MMIO_MAP_VIRT;
    active_hba = hba;
    u32 implemented_ports = hba[HBA_PI / 4];
    u32 port_number = 32;
    for (u32 i = 0; i < 32; ++i) {
        if ((implemented_ports & (1U << i)) &&
            (hba[(HBA_PORT_BASE + i * PORT_STRIDE + PXSSTS) / 4] & 0xF) == 3) {
            port_number = i;
            break;
        }
    }
    if (port_number == 32) fail("AHCI DMA test: no active disk port", 0);

    hba[HBA_GHC / 4] |= 1U << 31; /* AHCI enable before port access. */
    volatile u32 *port = hba + (HBA_PORT_BASE + port_number * PORT_STRIDE) / 4;
    active_port = port;
    /* Quiesce firmware-owned DMA state before the kernel lets this driver set
     * PCI Bus Master. The IOMMU domain is already default-deny and mapped. */
    if (stop_engine(port) != 0)
        fail("AHCI DMA test: firmware engine would not stop", port[PXCMD / 4]);

    rc = syscall2(SYS_DEVICE_BUS_MASTER, DEVICE_CAP, 1);
    if ((long)rc != 0) fail("AHCI DMA test: Bus Master denied", rc);
    rc = syscall1(SYS_IRQ_MSI, DEVICE_CAP);
    if ((long)rc < 0 || rc > INT32_MAX)
        fail("AHCI DMA test: MSI/MSI-X capability unavailable", rc);
    irq_cap = (u32)rc;
    if (syscall2(SYS_IRQ_BIND, irq_cap, IRQ_ENDPOINT_CAP) != 0)
        fail("AHCI DMA test: message interrupt bind failed", irq_cap);
    port[PXIS / 4] = 0xFFFFFFFFU;
    hba[HBA_IS / 4] = 0xFFFFFFFFU;
    port[PXIE / 4] = 0xFFFFFFFFU;
    hba[HBA_GHC / 4] |= 1U << 1; /* Enable controller interrupts. */
    if (issue_read(hba, port, port_number, irq_cap,
                   (u8 *)dma_arena.cpu_address, command_dma_iova,
                   data_dma_iova, 2) != 0) {
        fail("AHCI DMA test: authorized read failed", port[PXTFD / 4]);
    }
    u32 prdbc = ((volatile u32 *)dma_arena.cpu_address)[1];
    syscall2(SYS_DEBUG_U64, (u64)"AHCI DMA bytes transferred", prdbc);
    syscall2(SYS_DEBUG_U64, (u64)"AHCI task file status",
             port[PXTFD / 4]);
    u32 ext2_magic = (u32)data[56] | ((u32)data[57] << 8);
    if (ext2_magic == 0xEF53U) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"AHCI DMA read verified ext2 superblock", ext2_magic);
    } else {
        if (issue_read(hba, port, port_number, irq_cap,
                       (u8 *)dma_arena.cpu_address, command_dma_iova,
                       data_dma_iova, 1) != 0)
            fail("AHCI DMA test: GPT header read failed", port[PXTFD / 4]);
        static const u8 gpt_signature[8] = {
            'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T',
        };
        u32 signature_matches = 1;
        for (u32 i = 0; i < 8; ++i) {
            if (data[i] != gpt_signature[i]) {
                signature_matches = 0;
                break;
            }
        }
        if (!signature_matches)
            fail("AHCI DMA test: data payload mismatch", ext2_magic);
        syscall2(SYS_DEBUG_U64,
                 (u64)"AHCI DMA read verified GPT header", 0);
    }

    if (issue_ata_running(hba, port, port_number, irq_cap,
                          (u8 *)dma_arena.cpu_address, command_dma_iova,
                          data_dma_iova, ATA_CMD_IDENTIFY) != 0)
        fail("AHCI live command-list DMA update failed", port[PXTFD / 4]);
    volatile u16 *live_identify =
        (volatile u16 *)((u8 *)dma_arena.cpu_address + PAGE_BYTES);
    if (live_identify[0] != 0x0040U)
        fail("AHCI live command-list data mismatch", live_identify[0]);
    syscall2(SYS_DEBUG_U64,
             (u64)"AHCI running-engine command update verified",
             live_identify[0]);

#if defined(AHCI_DMA_FAULT_PROBE) && AHCI_DMA_FAULT_PROBE
    /* Diagnostic-only fault injection. The runner builds this image only for
     * QEMU and expects the kernel VT-d monitor to quarantine this controller
     * and terminate the driver group before it can clean up its own caps. */
    const u64 invalid_iova = 0x10000000ULL;
    syscall2(SYS_DEBUG_U64, (u64)"AHCI DMA fault probe armed", invalid_iova);
    (void)issue_read(hba, port, port_number, irq_cap,
                     (u8 *)dma_arena.cpu_address, command_dma_iova,
                     invalid_iova, 2);
    for (u64 deadline = ticks() + 1000; ticks() < deadline;)
        syscall1(SYS_YIELD, 0);
    fail("AHCI DMA fault probe failed: requester was not quarantined",
         invalid_iova);
#endif

    /* Identify the attached ATA disk after the isolated probe. Block RPC
     * traffic is polled so it cannot steal queued calls from this endpoint. */
    port[PXIE / 4] = 0;
    hba[HBA_GHC / 4] &= ~(1U << 1);
    if (issue_ata_poll(hba, port, (u8 *)dma_arena.cpu_address,
                       command_dma_iova, ATA_CMD_IDENTIFY, 0, 1,
                       data_dma_iova, 512U) != 0)
        fail("AHCI block service: ATA IDENTIFY failed", port[PXTFD / 4]);
    volatile u16 *identify =
        (volatile u16 *)((u8 *)dma_arena.cpu_address + PAGE_BYTES);
    if (!(identify[83] & (1U << 10)))
        fail("AHCI block service: disk lacks LBA48", identify[83]);
    u64 sectors = (u64)identify[100] | ((u64)identify[101] << 16) |
                  ((u64)identify[102] << 32) | ((u64)identify[103] << 48);
    if (!sectors || sectors > 0x0001000000000000ULL)
        fail("AHCI block service: invalid IDENTIFY capacity", sectors);
    if (syscall4(SYS_BLOCK_REGISTER_ENDPOINT, BLOCK_SNAPSHOT_CAP,
                 IRQ_ENDPOINT_CAP, 512U, sectors) != 0)
        fail("AHCI block service: registration failed", sectors);
    syscall2(SYS_DEBUG_U64, (u64)"AHCI endpoint block service registered",
             sectors);

    for (;;) {
        ipc_msg_t request = {0};
        if (syscall2(SYS_EP_RECV, IRQ_ENDPOINT_CAP, (u64)&request) != 0)
            fail("AHCI block service: endpoint receive failed", 0);
        if (request.label == BLOCK_DRIVER_REQUEST_LABEL) {
#if AHCI_IO_DIAG
            diag_reset_request(request.data[0], request.data[1],
                               request.data[2]);
#endif
            int fatal = serve_block_request(&request, hba, port, sectors);
#if AHCI_IO_DIAG
            diag_serve_end_tick = ticks();
#endif
            if (syscall2(SYS_EP_REPLY, IRQ_ENDPOINT_CAP,
                         (u64)&request) != 0)
                fail("AHCI block service: reply failed", request.data[0]);
#if AHCI_IO_DIAG
            diag_finish_request();
#endif
            if (fatal) {
                syscall2(SYS_DEBUG_U64,
                         (u64)"AHCI block service stopped after I/O failure",
                         request.data[0]);
                cleanup();
                syscall1(SYS_THREAD_EXIT, 0);
                for (;;) __asm__ volatile("pause");
            }
        }
    }
}
