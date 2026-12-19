/*
 * Opt-in, Ring 3 Intel Raptor Lake-P GT forcewake/status service.
 *
 * The service is restricted by its manifest to PCI 8086:A7A8 and two
 * read-only one-page BAR0 mappings: forcewake ACK and RCS0 INSTDONE. The
 * kernel mediates the two allowlisted masked FORCEWAKE writes.
 * It acquires only the render forcewake kernel bit, reads one status register,
 * releases that bit, unmaps the pages, and restores the original PCI memory
 * decode bit. It does not reset the GPU, enable bus mastering, DMA, submit
 * commands, or register a display provider.
 */

#include "../include/abi/syscall.h"
#include "../include/abi/driver_control.h"
#include "../include/abi/intel_i915_gt.h"
#include "driver_mmio.h"
#include "driver_pci.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;

enum {
    I915_DEVICE_CAP = 0,
    I915_ACK_MMIO_CAP = 1,
    I915_STATUS_MMIO_CAP = 2,
    I915_CONTROL_ENDPOINT_CAP = 3,
    I915_MANIFEST_ID = 23,
};

#define I915_ACK_MAP_VIRT 0x40000000ULL
#define I915_STATUS_MAP_VIRT 0x40001000ULL
#define I915_PAGE_SIZE 4096ULL

#define I915_PCI_VENDOR 0x8086U
#define I915_PCI_DEVICE 0xA7A8U
#define I915_PCI_CLASS 0x030000U
#define I915_PCI_COMMAND_OFFSET 0x04U
#define I915_PCI_COMMAND_MEMORY_SPACE 0x0002U

#define I915_FORCEWAKE_ACK_RENDER_OFFSET 0xD84U
#define I915_FORCEWAKE_KERNEL_BIT (1U << 0)
#define I915_FORCEWAKE_KERNEL_FALLBACK_BIT (1U << 15)
#define I915_RCS0_RING_BASE 0x2000U
#define I915_RCS0_RING_INSTDONE_OFFSET (I915_RCS0_RING_BASE + 0x6CU)

/* Match upstream i915's 50 ms ACK timeout with the OS's 100 Hz clock, and
 * retain a second hard iteration limit in case the clock stops advancing. */
#define I915_ACK_TIMEOUT_TICKS 6U
#define I915_ACK_POLL_ITERATIONS 8192U
#define I915_ACK_POLL_STALL_US 10U
#define I915_FORCEWAKE_FALLBACK_PASSES 10U

#define I915_ACK_PAGE 0ULL
#define I915_STATUS_PAGE 2ULL
#define I915_BAR0_REQUIRED_BYTES ((I915_STATUS_PAGE + 1ULL) * I915_PAGE_SIZE)

typedef struct {
    u32 action_status;
    u32 cleanup_status;
    u32 flags;
    u32 instdone;
    u16 pci_command_before;
    u16 pci_command_after;
    u32 pci_command_valid;
} i915_gt_service_state_t;

static driver_mmio_mapping_t ack_mapping = DRIVER_MMIO_MAPPING_INITIALIZER;
static driver_mmio_mapping_t status_mapping = DRIVER_MMIO_MAPPING_INITIALIZER;
static i915_gt_service_state_t service_state;

enum {
    I915_POLL_ACK_OK = 0,
    I915_POLL_ACK_TIMEOUT = -1,
    I915_POLL_MMIO_UNAVAILABLE = -2,
};

static void log_value(const char *label, u64 value) {
    (void)syscall2(SYS_DEBUG_U64, (u64)label, value);
}

static u64 clock_ticks(void) {
    return syscall1(SYS_CLOCK_TICKS, 0U);
}

static volatile u32 *ack_register(void) {
    return (volatile u32 *)(uintptr_t)(I915_ACK_MAP_VIRT +
                                       I915_FORCEWAKE_ACK_RENDER_OFFSET);
}

static volatile u32 *status_register(void) {
    return (volatile u32 *)(uintptr_t)(I915_STATUS_MAP_VIRT +
        (I915_RCS0_RING_INSTDONE_OFFSET - I915_STATUS_PAGE * 4096U));
}

/* Forcewake registers use the documented upper-half mask convention. This
 * goes through the kernel allowlist; this service never maps a writable BAR. */
static int write_masked_field(u32 bit, int enable) {
    return syscall3(SYS_I915_FORCEWAKE_UPDATE, I915_DEVICE_CAP, bit,
                    enable ? bit : 0U) == 0 ? 0 : -1;
}

static void bounded_delay_us(u32 microseconds) {
    if (microseconds > 100U) microseconds = 100U;
    (void)syscall1(SYS_CLOCK_STALL_US, microseconds);
}

static int poll_ack(u32 bit, int expected_set) {
    u64 start = clock_ticks();
    for (u32 attempt = 0; attempt < I915_ACK_POLL_ITERATIONS; ++attempt) {
        u32 value = *ack_register();
        if (value == UINT32_MAX) return I915_POLL_MMIO_UNAVAILABLE;
        if (((value & bit) != 0U) == (expected_set != 0))
            return I915_POLL_ACK_OK;
        if (clock_ticks() - start >= I915_ACK_TIMEOUT_TICKS)
            return I915_POLL_ACK_TIMEOUT;
        bounded_delay_us(I915_ACK_POLL_STALL_US);
    }
    return I915_POLL_ACK_TIMEOUT;
}

static int ack_matches(u32 bit, int expected_set) {
    u32 value = *ack_register();
    if (value == UINT32_MAX) return I915_POLL_MMIO_UNAVAILABLE;
    return (((value & bit) != 0U) == (expected_set != 0))
        ? I915_POLL_ACK_OK : I915_POLL_ACK_TIMEOUT;
}

/* This is the upstream i915 fallback ACK kick: pulse FORCEWAKE_KERNEL_FALLBACK,
 * wait for its ACK, then verify the original kernel request ACK. */
static int forcewake_ack_fallback(int expected_kernel_ack_set) {
    for (u32 pass = 1; pass <= I915_FORCEWAKE_FALLBACK_PASSES; ++pass) {
        service_state.flags |= OS_INTEL_I915_GT_FLAG_FALLBACK_USED;
        int initial_clear_rc =
            poll_ack(I915_FORCEWAKE_KERNEL_FALLBACK_BIT, 0);
        if (initial_clear_rc != I915_POLL_ACK_OK) {
            /* On a failed precondition, still deassert our fallback request
             * and verify its ACK before abandoning the forcewake operation. */
            if (write_masked_field(
                    I915_FORCEWAKE_KERNEL_FALLBACK_BIT, 0) != 0)
                return -1;
            int cleanup_rc = poll_ack(
                I915_FORCEWAKE_KERNEL_FALLBACK_BIT, 0);
            if (cleanup_rc == I915_POLL_ACK_OK)
                service_state.flags |=
                    OS_INTEL_I915_GT_FLAG_FALLBACK_ACK_CLEARED;
            return -1;
        }

        if (write_masked_field(
                I915_FORCEWAKE_KERNEL_FALLBACK_BIT, 1) != 0)
            return -1;
        bounded_delay_us(10U * pass);
        (void)poll_ack(I915_FORCEWAKE_KERNEL_FALLBACK_BIT, 1);
        int kernel_ack_rc = ack_matches(I915_FORCEWAKE_KERNEL_BIT,
                                        expected_kernel_ack_set);
        int fallback_write_rc = write_masked_field(
            I915_FORCEWAKE_KERNEL_FALLBACK_BIT, 0);
        int fallback_clear_rc =
            poll_ack(I915_FORCEWAKE_KERNEL_FALLBACK_BIT, 0);
        if (fallback_clear_rc == I915_POLL_ACK_OK)
            service_state.flags |=
                OS_INTEL_I915_GT_FLAG_FALLBACK_ACK_CLEARED;
        if (fallback_write_rc == 0 &&
            kernel_ack_rc == I915_POLL_ACK_OK &&
            fallback_clear_rc == I915_POLL_ACK_OK)
            return 0;
        if (kernel_ack_rc == I915_POLL_MMIO_UNAVAILABLE ||
            fallback_clear_rc == I915_POLL_MMIO_UNAVAILABLE)
            return -1;
    }
    return -1;
}

static int wait_kernel_ack(int expected_set) {
    int rc = poll_ack(I915_FORCEWAKE_KERNEL_BIT, expected_set);
    if (rc == I915_POLL_ACK_OK) return 0;
    if (rc == I915_POLL_MMIO_UNAVAILABLE) return -1;
    return forcewake_ack_fallback(expected_set);
}

/* Returns 0 or the ABI status for the ACK phase that failed. */
static int acquire_render_forcewake(void) {
    int rc = wait_kernel_ack(0);
    if (rc != 0) return OS_INTEL_I915_GT_STATUS_ACK_CLEAR_TIMEOUT;

    service_state.flags |= OS_INTEL_I915_GT_FLAG_FORCEWAKE_REQUESTED;
    if (write_masked_field(I915_FORCEWAKE_KERNEL_BIT, 1) != 0)
        return OS_INTEL_I915_GT_STATUS_ACK_SET_TIMEOUT;
    rc = wait_kernel_ack(1);
    if (rc != 0) return OS_INTEL_I915_GT_STATUS_ACK_SET_TIMEOUT;
    service_state.flags |= OS_INTEL_I915_GT_FLAG_FORCEWAKE_ACK_SET;
    return 0;
}

/* Always clear both kernel-owned request bits and verify both ACKs. */
static int release_render_forcewake(void) {
    service_state.flags |= OS_INTEL_I915_GT_FLAG_FORCEWAKE_REQUESTED;
    int kernel_write_rc =
        write_masked_field(I915_FORCEWAKE_KERNEL_BIT, 0);
    int kernel_clear_rc = poll_ack(I915_FORCEWAKE_KERNEL_BIT, 0);
    if (kernel_clear_rc == I915_POLL_ACK_TIMEOUT) {
        (void)forcewake_ack_fallback(0);
        if (write_masked_field(I915_FORCEWAKE_KERNEL_BIT, 0) != 0)
            kernel_write_rc = -1;
        else
            kernel_write_rc = 0;
        kernel_clear_rc = poll_ack(I915_FORCEWAKE_KERNEL_BIT, 0);
    }

    int fallback_write_rc = write_masked_field(
        I915_FORCEWAKE_KERNEL_FALLBACK_BIT, 0);
    int fallback_clear_rc = poll_ack(I915_FORCEWAKE_KERNEL_FALLBACK_BIT, 0);
    if (fallback_clear_rc == I915_POLL_ACK_OK)
        service_state.flags |=
            OS_INTEL_I915_GT_FLAG_FALLBACK_ACK_CLEARED;

    if (kernel_write_rc != 0 || fallback_write_rc != 0 ||
        kernel_clear_rc != I915_POLL_ACK_OK ||
        fallback_clear_rc != I915_POLL_ACK_OK)
        return -1;
    service_state.flags &= ~OS_INTEL_I915_GT_FLAG_FORCEWAKE_REQUESTED;
    service_state.flags |= OS_INTEL_I915_GT_FLAG_FORCEWAKE_RELEASED;
    return 0;
}

static int map_register_pages(void) {
    if (driver_mmio_mapping_create(
            I915_ACK_MMIO_CAP, I915_ACK_MAP_VIRT, I915_ACK_PAGE, 1U,
            0U, &ack_mapping) != 0)
        return -1;
    if (driver_mmio_mapping_create(
            I915_STATUS_MMIO_CAP, I915_STATUS_MAP_VIRT, I915_STATUS_PAGE,
            1U, 0U, &status_mapping) != 0)
        return -1;
    return 0;
}

static int unmap_register_page(driver_mmio_mapping_t *mapping, u32 flag) {
    if (!mapping->mapped) return 0;
    if (driver_mmio_mapping_destroy(mapping) != 0)
        return -1;
    service_state.flags |= flag;
    return 0;
}

static int restore_pci_memory_decode(void) {
    if (!service_state.pci_command_valid) return 0;
    u16 set_mask =
        (service_state.pci_command_before & I915_PCI_COMMAND_MEMORY_SPACE)
            ? I915_PCI_COMMAND_MEMORY_SPACE : 0U;
    u16 clear_mask = set_mask ? 0U : I915_PCI_COMMAND_MEMORY_SPACE;
    uint32_t command = 0;
    int update_rc = driver_pci_command_update(
        I915_DEVICE_CAP, set_mask, clear_mask);
    int read_rc = driver_pci_config_read(
        I915_DEVICE_CAP, I915_PCI_COMMAND_OFFSET, 16U, &command);
    if (read_rc != 0) return -1;

    service_state.pci_command_after = (u16)command;
    if ((service_state.pci_command_after & I915_PCI_COMMAND_MEMORY_SPACE) !=
        (service_state.pci_command_before & I915_PCI_COMMAND_MEMORY_SPACE) ||
        update_rc != 0)
        return -1;
    service_state.flags |= OS_INTEL_I915_GT_FLAG_PCI_MSE_RESTORED;
    return 0;
}

static u32 run_gt_status_action(void) {
    kernel_device_info_t info = {0};
    uint32_t command_word = 0;
    if (driver_pci_get_info(I915_DEVICE_CAP, &info) != 0 ||
        driver_pci_config_read(I915_DEVICE_CAP, I915_PCI_COMMAND_OFFSET,
                               16U, &command_word) != 0) {
        service_state.action_status = OS_INTEL_I915_GT_STATUS_PCI_READ_FAILED;
        return service_state.action_status;
    }
    service_state.pci_command_before = (u16)command_word;
    service_state.pci_command_valid = 1U;
    service_state.pci_command_after = service_state.pci_command_before;
    if (service_state.pci_command_before & I915_PCI_COMMAND_MEMORY_SPACE)
        service_state.flags |=
            OS_INTEL_I915_GT_FLAG_PCI_MSE_SET_AT_ENTRY;

    if (info.vendor_id != I915_PCI_VENDOR || info.device_id != I915_PCI_DEVICE ||
        info.class_code != I915_PCI_CLASS || info.size < sizeof(info)) {
        service_state.action_status =
            OS_INTEL_I915_GT_STATUS_DEVICE_MISMATCH;
        return service_state.action_status;
    }
    const kernel_device_bar_info_t *bar0 = &info.bars[0];
    if (!(bar0->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar0->flags & KERNEL_DEVICE_BAR_IO) ||
        bar0->size < I915_BAR0_REQUIRED_BYTES) {
        service_state.action_status = OS_INTEL_I915_GT_STATUS_BAR_UNAVAILABLE;
        return service_state.action_status;
    }
    if (map_register_pages() != 0) {
        service_state.action_status = OS_INTEL_I915_GT_STATUS_MMIO_MAP_FAILED;
        return service_state.action_status;
    }

    service_state.flags |= OS_INTEL_I915_GT_FLAG_ACTION_STARTED;
    int acquire_status = acquire_render_forcewake();
    if (acquire_status != 0) {
        service_state.action_status = (u32)acquire_status;
    } else {
        u32 value = *status_register();
        if (value == UINT32_MAX) {
            service_state.action_status =
                OS_INTEL_I915_GT_STATUS_REGISTER_READ_FAILED;
        } else {
            service_state.instdone = value;
            service_state.flags |= OS_INTEL_I915_GT_FLAG_INSTDONE_VALID;
            service_state.action_status = OS_INTEL_I915_GT_STATUS_OK;
        }
    }

    if (release_render_forcewake() != 0) {
        service_state.cleanup_status =
            OS_INTEL_I915_GT_STATUS_FORCEWAKE_RELEASE_FAILED;
        log_value("intel-i915-gt: forcewake release/ACK clear failed",
                  *ack_register());
    }
    return service_state.action_status;
}

static int finish_resource_cleanup(void) {
    if (service_state.flags & OS_INTEL_I915_GT_FLAG_FORCEWAKE_REQUESTED) {
        if (release_render_forcewake() != 0) {
            service_state.cleanup_status =
                OS_INTEL_I915_GT_STATUS_FORCEWAKE_RELEASE_FAILED;
            return -1;
        }
    }

    int unmap_failed = 0;
    if (unmap_register_page(&status_mapping,
            OS_INTEL_I915_GT_FLAG_MMIO_STATUS_UNMAPPED) != 0)
        unmap_failed = 1;
    if (unmap_register_page(&ack_mapping,
            OS_INTEL_I915_GT_FLAG_MMIO_ACK_UNMAPPED) != 0)
        unmap_failed = 1;
    if (unmap_failed) {
        if (!service_state.cleanup_status)
            service_state.cleanup_status =
                OS_INTEL_I915_GT_STATUS_MMIO_UNMAP_FAILED;
        return -1;
    }

    if (restore_pci_memory_decode() != 0) {
        if (!service_state.cleanup_status)
            service_state.cleanup_status =
                OS_INTEL_I915_GT_STATUS_PCI_RESTORE_FAILED;
        return -1;
    }
    service_state.cleanup_status = 0U;
    return 0;
}

static u32 final_status(void) {
    return service_state.cleanup_status
        ? service_state.cleanup_status : service_state.action_status;
}

static void fill_status_reply(ipc_msg_t *message, u32 status) {
    u16 before = service_state.pci_command_valid
        ? service_state.pci_command_before : UINT16_MAX;
    u16 after = service_state.pci_command_valid
        ? service_state.pci_command_after : UINT16_MAX;
    message->label = OS_INTEL_I915_GT_STATUS_REPLY_LABEL;
    message->data[0] = os_intel_i915_gt_pack_status((int32_t)status);
    message->data[1] = ((u64)before << 48) | ((u64)after << 32) |
                       service_state.instdone;
    message->data[2] = (u64)(service_state.flags & 0xFFFFU) |
        ((u64)(service_state.action_status & 0xFFU) << 16) |
        ((u64)(service_state.cleanup_status & 0xFFU) << 24);
    message->cap_handle = -1;
    message->cap_rights = 0;
    message->cap_flags = 0;
    message->reserved = 0;
}

static int valid_orderly_stop(const ipc_msg_t *message) {
    return message->sender_group_id == 0U &&
        message->data[0] == OS_DRIVER_CONTROL_ORDERLY_STOP &&
        message->data[1] == I915_MANIFEST_ID && !message->data[2] &&
        message->cap_handle == -1 && !message->cap_rights &&
        !message->cap_flags && !message->reserved;
}

static int valid_status_request(const ipc_msg_t *message) {
    return message->sender_group_id != 0U &&
        message->label == OS_INTEL_I915_GT_STATUS_REQUEST_LABEL &&
        message->data[0] == os_intel_i915_gt_status_request_data() &&
        !message->data[1] && !message->data[2] &&
        message->cap_handle == -1 && !message->cap_rights &&
        !message->cap_flags && !message->reserved;
}

static void serve_status(void) {
    for (;;) {
        ipc_msg_t message = {0};
        message.cap_handle = -1;
        if (syscall2(SYS_EP_RECV, I915_CONTROL_ENDPOINT_CAP,
                     (u64)(uintptr_t)&message) != 0) {
            (void)syscall1(SYS_YIELD, 0U);
            continue;
        }
        /* A malformed request may still have delivered a capability. Drop it
         * before validating the payload so rejection cannot leak a handle. */
        if (message.cap_handle >= 0) {
            (void)syscall2(SYS_CAP_REVOKE, (u32)message.cap_handle,
                CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA | CAP_INPUT);
        }

        if (message.label == OS_DRIVER_CONTROL_LABEL) {
            if (!valid_orderly_stop(&message)) {
                log_value("intel-i915-gt: malformed lifecycle request", 0U);
                continue;
            }
            if (finish_resource_cleanup() == 0) {
                (void)syscall1(SYS_THREAD_EXIT, 0U);
                for (;;) __asm__ volatile ("pause");
            }
            log_value("intel-i915-gt: stop deferred; cleanup still active",
                      service_state.cleanup_status);
            continue;
        }

        u32 status;
        if (valid_status_request(&message)) {
            (void)finish_resource_cleanup();
            status = final_status();
        } else {
            status = OS_INTEL_I915_GT_STATUS_INVALID_REQUEST;
        }
        fill_status_reply(&message, status);
        if (syscall2(SYS_EP_REPLY, I915_CONTROL_ENDPOINT_CAP,
                     (u64)(uintptr_t)&message) != 0)
            (void)syscall1(SYS_YIELD, 0U);
    }
}

void _start(void) {
    service_state.action_status = run_gt_status_action();
    finish_resource_cleanup();
    log_value("intel-i915-gt: startup action status",
              service_state.action_status);
    log_value("intel-i915-gt: cleanup status", service_state.cleanup_status);
    if (service_state.flags & OS_INTEL_I915_GT_FLAG_INSTDONE_VALID)
        log_value("intel-i915-gt: RCS0 RING_INSTDONE",
                  service_state.instdone);
    serve_status();
}
