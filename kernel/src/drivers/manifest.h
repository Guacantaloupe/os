#ifndef KERNEL_DRIVER_MANIFEST_H
#define KERNEL_DRIVER_MANIFEST_H

#include <stdint.h>

/* Versioned boot-module format for x86-64 and AArch64 user-mode driver policy.
 * The boot module tag must begin with DRIVER_MANIFEST_MODULE_PREFIX. */
#define DRIVER_MANIFEST_MODULE_PREFIX "manifest:driver:"
#define DRIVER_MANIFEST_WIRE_MAGIC 0x31464E414D56444BULL
#define DRIVER_MANIFEST_WIRE_VERSION 2U
#define DRIVER_MANIFEST_NAME_MAX 32
#define DRIVER_MANIFEST_IMAGE_TAG_MAX 64
#define DRIVER_MANIFEST_RESOURCE_MAX 32
/* Reserved private endpoint slot used by managed driver request services. */
#define DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID 1ULL
/* endpoint_private.arg1 opt-ins for managed lifecycle actions and services. */
#define DRIVER_ENDPOINT_PRIVATE_ORDERLY_STOP 1ULL
#define DRIVER_ENDPOINT_PRIVATE_GROUP_EXIT_NOTIFY 2ULL
#define DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT 4ULL
#define DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT 8ULL
#define DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL 16ULL
#define DRIVER_ENDPOINT_PRIVATE_GPU_RENDER 32ULL
/* The in-tree render test client is the only boot manifest allowed to receive
 * the GPU render endpoint through an endpoint_manifest resource. */
#define DRIVER_MANIFEST_GPU_RENDER_CLIENT_ID 65070ULL
#define DRIVER_PCI_MATCH_ANY_ID 0xFFFFULL
#define DRIVER_PCI_MATCH_ANY_CLASS 0xFFFFFFFFULL

enum {
    DRIVER_RESOURCE_ENDPOINT_PRIVATE = 1,
    DRIVER_RESOURCE_ENDPOINT_SERVICE,
    DRIVER_RESOURCE_IRQ,
    DRIVER_RESOURCE_PCI_DEVICE,
    DRIVER_RESOURCE_MMIO_REGION,
    DRIVER_RESOURCE_MEM_BROKER,
    DRIVER_RESOURCE_MMIO_BAR,
    DRIVER_RESOURCE_PCI_MATCH,
    /* AArch64 DTB root-bus platform device identified by phandle. */
    DRIVER_RESOURCE_PLATFORM_DEVICE,
    /* Explicit authority to publish one immutable block snapshot ID. */
    DRIVER_RESOURCE_BLOCK_SNAPSHOT,
    /* Grant a manifest a private endpoint owned by another manifest. */
    DRIVER_RESOURCE_ENDPOINT_MANIFEST,
    /* Resolve an exact PCI vendor/device/subsystem-vendor/subsystem-device
     * tuple to one reachable endpoint. arg2 packs the two subsystem IDs. */
    DRIVER_RESOURCE_PCI_MATCH_SUBSYSTEM,
    /* Read-only, size-bounded firmware image selected by an opaque ID. */
    DRIVER_RESOURCE_FIRMWARE_BLOB,
    /* Read-only driver binary image selected by driver ID and boot digest. */
    DRIVER_RESOURCE_DRIVER_MODULE_IMAGE,
    /* Fixed manifest slot with no capability. Drivers that only use
     * device-scoped MSI/MSI-X keep this placeholder so later resource
     * indices (firmware and additional MMIO grants) remain stable. */
    DRIVER_RESOURCE_IRQ_OPTIONAL,
};

enum {
    DRIVER_SERVICE_ECHO = 2,
    DRIVER_SERVICE_PRINTER = 3,
    DRIVER_SERVICE_USB_HOST = 4,
};

/* AArch64 platform_device selector IDs used only when arg0 is zero.
 * arg1 selects one audited compatible string; arg2 remains zero. */
enum {
    DRIVER_PLATFORM_MATCH_PL011 = 1,
    DRIVER_PLATFORM_MATCH_PL031 = 2,
};

typedef struct {
    uint8_t type;
    uint8_t rights;
    uint16_t reserved;
    /* IRQ uses a one-based parent index; zero is legacy COM authorization.
     * Other resource types keep their existing zero-based parent index. */
    uint32_t parent_resource;
    uint64_t arg0;
    uint64_t arg1;
    uint64_t arg2;
} driver_manifest_resource_t;

typedef struct {
    uint64_t magic;
    uint32_t version;
    uint32_t header_size;
    uint32_t total_size;
    uint32_t reserved0;
    uint64_t id;
    uint64_t entry;
    uint64_t user_stack;
    uint64_t restart_window_ticks;
    uint32_t restart_irq;
    uint32_t restart_limit;
    uint32_t resource_count;
    uint32_t reserved1;
    uint16_t io_port_base;
    uint16_t io_port_count;
    uint32_t reserved2;
    char name[DRIVER_MANIFEST_NAME_MAX];
    char image_module[DRIVER_MANIFEST_IMAGE_TAG_MAX];
} driver_manifest_wire_t;

_Static_assert(sizeof(driver_manifest_resource_t) == 32,
               "driver manifest resource ABI changed");
_Static_assert(sizeof(driver_manifest_wire_t) == 176,
               "driver manifest header ABI changed");

#endif
