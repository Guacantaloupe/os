/*
 * Capability-isolated VirtIO-GPU 2D service.
 *
 * The driver owns one uniquely matched VirtIO-GPU PCI function and its
 * four-page 64-bit BAR4, plus one Memory Broker and one private endpoint.
 * It uses the modern PCI capability table to locate control, notify, and
 * device-config subregions; only its control queue is exposed to users.
 * remains CPU-side: callers hand over a read-only MemoryObject containing one
 * packed XRGB frame. The driver copies that frame into a bounded DMA surface,
 * transfers it to the host resource, flushes it, then selects the scanout.
 *
 * This binary is an opt-in development artifact. The Wayland QEMU runner can
 * add its manifest and delegate the private endpoint to the compositor; the
 * normal boot catalog does not start it by default.
 */

#include "../include/abi/syscall.h"
#include "../include/abi/gpu_output.h"
#include "../include/abi/gpu_3d.h"
#include "../include/abi/gpu_info.h"
#include "driver_dma_pool.h"
#include "driver_mmio.h"
#include "driver_pci.h"
#include "virtio_split_queue.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;

/* This freestanding service has no libc. LLVM may lower large aggregate
 * zero-initializers (such as the bounded EDID response) to this ABI routine. */
void *memset(void *destination, int value, u64 length) {
    volatile u8 *cursor = (volatile u8 *)destination;
    for (u64 i = 0; i < length; ++i) cursor[i] = (u8)value;
    return destination;
}

#define GPU_DEVICE_CAP 0U
#define GPU_CONTROL_MMIO_CAP 1U
#define GPU_BROKER_CAP 2U
#define GPU_ENDPOINT_CAP 3U
#define GPU_RENDER_ENDPOINT_CAP 4U

#define GPU_MMIO_VIRT 0x40000000ULL
#define GPU_DMA_VIRT 0x20000000ULL
#define GPU_FRAME_SOURCE_VIRT 0x30000000ULL
#define GPU_CAPSET_BLOB_VIRT 0x31000000ULL
#define GPU_PAGE_SIZE 4096ULL
#define GPU_CAPSET_BLOB_MAX 2048U
#define GPU_MMIO_PAGES 4ULL
#define GPU_CONTROL_BAR 4U
#define GPU_DMA_PAGES 4096ULL
#if defined(__aarch64__)
/* The current Arm SMMUv3 stage-2 domain accepts 39-bit input addresses. */
#define GPU_DMA_ADDRESS_BITS 39U
#else
#define GPU_DMA_ADDRESS_BITS 48U
#endif
#define GPU_QUEUE_MAX 16U
#define GPU_RESOURCE_ID 1U
#define GPU_CONTEXT_ID 1U
#define GPU_3D_RESOURCE_ID 100U
#define GPU_3D_DEST_RESOURCE_ID 101U
#define GPU_3D_VERTEX_RESOURCE_ID 102U
#define GPU_3D_INDEX_RESOURCE_ID 103U
#define GPU_3D_TEXTURE_RESOURCE_ID 104U
#define GPU_3D_UNIFORM_RESOURCE_ID 105U
#define GPU_3D_TEXTURE2_RESOURCE_ID 106U
#define GPU_3D_DEPTH_RESOURCE_ID 107U
#define GPU_3D_RESOURCE_WIDTH 64U
#define GPU_3D_RESOURCE_HEIGHT 64U
#define GPU_3D_RESOURCE_BYTES (GPU_3D_RESOURCE_WIDTH * GPU_3D_RESOURCE_HEIGHT * 4U)
#define GPU_3D_TEXTURE_WIDTH 128U
#define GPU_3D_TEXTURE_HEIGHT 128U
#define GPU_3D_TEXTURE_LEVEL0_BYTES (GPU_3D_TEXTURE_WIDTH * GPU_3D_TEXTURE_HEIGHT * 4U)
#define GPU_3D_TEXTURE_LEVEL1_BYTES (GPU_3D_RESOURCE_WIDTH * GPU_3D_RESOURCE_HEIGHT * 4U)
#define GPU_3D_TEXTURE_TOTAL_BYTES \
    (GPU_3D_TEXTURE_LEVEL0_BYTES + GPU_3D_TEXTURE_LEVEL1_BYTES)
/* The 3D staging command region carries the 32-byte virtio header plus a
 * bounded client command stream. */
#define GPU_3D_COMMAND_REGION_BYTES \
    ((OS_GPU_3D_MAX_COMMAND_BYTES + 32ULL + GPU_PAGE_SIZE - 1ULL) & \
     ~(GPU_PAGE_SIZE - 1ULL))
#define GPU_3D_RESPONSE_REGION_BYTES (4U * 1024U)
#define GPU_VIRGL_FORMAT_B8G8R8A8_UNORM 1U
#define GPU_VIRGL_TARGET_2D 2U
#define GPU_VIRGL_BIND_RENDER_TARGET 2U
#define GPU_VIRGL_BIND_SCANOUT (1U << 18)
#define GPU_VIRGL_FORMAT_B8G8R8X8_UNORM 2U
#define GPU_VIRGL_CCMD_NOP 0U
#define GPU_VIRGL_CCMD_CREATE_OBJECT 1U
#define GPU_VIRGL_CCMD_BIND_OBJECT 2U
#define GPU_VIRGL_CCMD_DESTROY_OBJECT 3U
#define GPU_VIRGL_CCMD_SET_VIEWPORT_STATE 4U
#define GPU_VIRGL_CCMD_SET_VERTEX_BUFFERS 6U
#define GPU_VIRGL_CCMD_DRAW_VBO 8U
#define GPU_VIRGL_CCMD_SET_INDEX_BUFFER 11U
#define GPU_VIRGL_CCMD_SET_SAMPLER_VIEWS 10U
#define GPU_VIRGL_CCMD_SET_CONSTANT_BUFFER 12U
#define GPU_VIRGL_CCMD_SET_BLEND_COLOR 14U
#define GPU_VIRGL_SET_BLEND_COLOR_SIZE 4U
#define GPU_VIRGL_CCMD_BIND_SAMPLER_STATES 18U
#define GPU_VIRGL_CCMD_SET_UNIFORM_BUFFER 27U
#define GPU_VIRGL_SET_UNIFORM_BUFFER_SIZE 5U
#define GPU_VIRGL_CCMD_SET_SCISSOR_STATE 15U
#define GPU_VIRGL_CCMD_SET_FRAMEBUFFER_STATE 5U
#define GPU_VIRGL_CCMD_CLEAR 7U
#define GPU_VIRGL_CCMD_BLIT 16U
#define GPU_VIRGL_CCMD_BIND_SHADER 31U
#define GPU_VIRGL_OBJECT_SHADER 4U
#define GPU_VIRGL_OBJ_SHADER_HDR_SIZE 5U
#define GPU_VIRGL_BLIT_SIZE 21U
#define GPU_VIRGL_BLIT_MASK_RGBA 0xFU
#define GPU_VIRGL_SHADER_VERTEX 0U
#define GPU_VIRGL_SHADER_FRAGMENT 1U
#define GPU_VIRGL_VERTEX_SHADER_HANDLE 10U
#define GPU_VIRGL_FRAGMENT_SHADER_HANDLE 11U
#define GPU_VIRGL_SHADER_NUM_TOKENS 256U
#define GPU_VIRGL_OBJECT_SURFACE 8U
#define GPU_VIRGL_OBJECT_VERTEX_ELEMENTS 5U
#define GPU_VIRGL_OBJECT_BLEND 1U
#define GPU_VIRGL_OBJECT_RASTERIZER 2U
#define GPU_VIRGL_OBJECT_DSA 3U
#define GPU_VIRGL_OBJECT_SAMPLER_VIEW 6U
#define GPU_VIRGL_OBJECT_SAMPLER_STATE 7U
#define GPU_VIRGL_OBJ_SAMPLER_VIEW_SIZE 6U
#define GPU_VIRGL_OBJ_SAMPLER_STATE_SIZE 9U
#define GPU_VIRGL_SAMPLER_STATE_HANDLE 40U
#define GPU_VIRGL_SAMPLER_VIEW_HANDLE 41U
#define GPU_VIRGL_SURFACE_HANDLE2 2U
#define GPU_VIRGL_SURFACE_HANDLE3 3U
#define GPU_VIRGL_SAMPLER_STATE_HANDLE2 42U
#define GPU_VIRGL_SAMPLER_VIEW_HANDLE2 43U
#define GPU_VIRGL_SAMPLER_VIEW_SWIZZLE 0x688U
#define GPU_VIRGL_SET_SAMPLER_VIEWS_SIZE 3U
#define GPU_VIRGL_BIND_SAMPLER_STATES_SIZE 3U
#define GPU_VIRGL_OBJ_RASTERIZER_SIZE 9U
#define GPU_VIRGL_OBJ_BLEND_SIZE 11U
#define GPU_VIRGL_OBJ_DSA_SIZE 5U
#define GPU_VIRGL_RS_S0_DEFAULT 0x6000C000U
#define GPU_VIRGL_RASTERIZER_HANDLE 30U
#define GPU_VIRGL_RASTERIZER_CULL_HANDLE 34U
#define GPU_VIRGL_DSA_ALPHA_HANDLE 35U
#define GPU_VIRGL_DSA_HANDLE 31U
#define GPU_VIRGL_DSA_DEPTH_HANDLE 33U
#define GPU_VIRGL_FORMAT_Z24_UNORM_S8_UINT 19U
#define GPU_VIRGL_BIND_DEPTH_STENCIL 1U
#define GPU_VIRGL_BLEND_HANDLE 32U
#define GPU_VIRGL_BLEND_COLORMASK_RGBA 0x78000000U
#define GPU_VIRGL_OBJ_SURFACE_SIZE 5U
#define GPU_VIRGL_OBJ_VERTEX_ELEMENTS_SIZE(n) ((u32)(n) * 4U + 1U)
#define GPU_VIRGL_DRAW_VBO_SIZE 12U
#define GPU_VIRGL_SET_INDEX_BUFFER_SIZE 3U
#define GPU_VIRGL_SET_VERTEX_BUFFERS_SIZE(n) ((u32)(n) * 3U)
#define GPU_VIRGL_SET_VIEWPORT_SIZE 7U
#define GPU_VIRGL_SET_SCISSOR_SIZE 3U
#define GPU_VIRGL_VERTEX_RESOURCE_STRIDE 32U
#define GPU_VIRGL_VERTEX_ELEMENTS_HANDLE 20U
#define GPU_VIRGL_FORMAT_R8_UNORM 64U
#define GPU_VIRGL_FORMAT_R32G32_FLOAT 29U
#define GPU_VIRGL_FORMAT_R8G8B8A8_UNORM 67U
#define GPU_VIRGL_FORMAT_R32G32B32A32_FLOAT 31U
#define GPU_VIRGL_BIND_VERTEX_BUFFER (1U << 4)
#define GPU_VIRGL_BIND_INDEX_BUFFER (1U << 5)
#define GPU_VIRGL_BIND_SAMPLER_VIEW (1U << 3)
#define GPU_VIRGL_BIND_CONSTANT_BUFFER (1U << 6)
#define GPU_VIRGL_TRIANGLES 4U
#define GPU_VIRGL_SET_FRAMEBUFFER_SIZE 3U
#define GPU_VIRGL_CLEAR_SIZE 8U
#define GPU_VIRGL_SURFACE_HANDLE 1U
#define GPU_VIRGL_CLEAR_COLOR0 4U
#define GPU_VIRGL_CMD0(cmd, obj, len) \
    ((u32)(cmd) | ((u32)(obj) << 8) | ((u32)(len) << 16))
#define GPU_MAX_SCANOUTS 16U
#define GPU_MAX_MODES 64U
#define GPU_EDID_BLOCK_BYTES 128U
#define GPU_EDID_MAX_BYTES 1024U
#define GPU_MODE_MAX_WIDTH 8192U
#define GPU_MODE_MAX_HEIGHT 8192U
/* Host 2D/3D commands may sit behind display traffic under TCG. */
#define GPU_COMMAND_TIMEOUT_TICKS 1500U
#define GPU_SYNC_CHUNK_BYTES KERNEL_DMA_SYNC_MAX_BYTES
#define GPU_CAP_REVOKE_MASK \
    (CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA | CAP_INPUT)

#define PCI_CAP_VENDOR_SPECIFIC 0x09U
#define VIRTIO_PCI_CAP_COMMON 1U
#define VIRTIO_PCI_CAP_NOTIFY 2U
#define VIRTIO_PCI_CAP_DEVICE 4U

#define VIRTIO_STATUS_ACKNOWLEDGE 1U
#define VIRTIO_STATUS_DRIVER 2U
#define VIRTIO_STATUS_DRIVER_OK 4U
#define VIRTIO_STATUS_FEATURES_OK 8U
#define VIRTIO_STATUS_FAILED 128U
#define VIRTIO_GPU_FLAG_FENCE 1U

#define VIRTIO_F_VERSION_1 32U
#define VIRTIO_F_ACCESS_PLATFORM 33U
#define VIRTIO_GPU_F_EDID 1U
#define VIRTIO_GPU_F_VIRGL 0U
#define VIRTIO_GPU_F_RESOURCE_BLOB 3U
#define VIRTIO_GPU_F_CONTEXT_INIT 4U
#define VIRTIO_GPU_EVENT_DISPLAY (1U << 0)

#define GPU_CMD_GET_DISPLAY_INFO 0x0100U
#define GPU_CMD_RESOURCE_CREATE_2D 0x0101U
#define GPU_CMD_RESOURCE_UNREF 0x0102U
#define GPU_CMD_SET_SCANOUT 0x0103U
#define GPU_CMD_RESOURCE_FLUSH 0x0104U
#define GPU_CMD_TRANSFER_TO_HOST_2D 0x0105U
#define GPU_CMD_RESOURCE_ATTACH_BACKING 0x0106U
#define GPU_CMD_GET_CAPSET_INFO 0x0108U
#define GPU_CMD_GET_CAPSET 0x0109U
#define GPU_CMD_GET_EDID 0x010AU
#define GPU_CMD_CTX_CREATE 0x0200U
#define GPU_CMD_CTX_DESTROY 0x0201U
#define GPU_CMD_CTX_ATTACH_RESOURCE 0x0202U
#define GPU_CMD_CTX_DETACH_RESOURCE 0x0203U
#define GPU_CMD_RESOURCE_CREATE_3D 0x0204U
#define GPU_CMD_TRANSFER_TO_HOST_3D 0x0205U
#define GPU_CMD_TRANSFER_FROM_HOST_3D 0x0206U
#define GPU_CMD_SUBMIT_3D 0x0207U
#define GPU_RESP_OK_NODATA 0x1100U
#define GPU_RESP_OK_CAPSET_INFO 0x1102U
#define GPU_RESP_OK_CAPSET 0x1103U
#define GPU_RESP_OK_DISPLAY_INFO 0x1101U
#define GPU_RESP_OK_EDID 0x1104U

#define GPU_FORMAT_B8G8R8X8_UNORM 2U

enum {
    VQ_DESC_NEXT = 1U,
    VQ_DESC_WRITE = 2U,
};

typedef struct {
    u32 type;
    u32 flags;
    u64 fence_id;
    u32 context_id;
    u32 padding;
} gpu_ctrl_header_t;

typedef struct {
    u32 x;
    u32 y;
    u32 width;
    u32 height;
} gpu_rect_t;

typedef struct {
    u32 x;
    u32 y;
    u32 width;
    u32 height;
    u32 enabled;
    u32 flags;
} gpu_display_one_t;

typedef struct {
    gpu_ctrl_header_t header;
    gpu_display_one_t scanouts[GPU_MAX_SCANOUTS];
} gpu_display_info_response_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 resource_id;
    u32 format;
    u32 width;
    u32 height;
} gpu_resource_create_2d_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 scanout;
    u32 padding;
} gpu_get_edid_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 size;
    u32 padding;
    u8 edid[GPU_EDID_MAX_BYTES];
} gpu_edid_response_t;

typedef struct {
    u32 width;
    u32 height;
    u32 flags;
} gpu_mode_t;

typedef struct {
    gpu_ctrl_header_t header;
    gpu_rect_t rect;
    u32 scanout_id;
    u32 resource_id;
} gpu_set_scanout_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 resource_id;
    u32 entries;
    u64 address;
    u32 length;
    u32 padding;
} gpu_resource_attach_backing_t;

typedef struct {
    gpu_ctrl_header_t header;
    gpu_rect_t rect;
    u64 offset;
    u32 resource_id;
    u32 padding;
} gpu_transfer_2d_t;

typedef struct {
    u32 x, y, z;
    u32 w, h, d;
} gpu_box_t;

typedef struct {
    gpu_ctrl_header_t header;
    gpu_box_t box;
    u64 offset;
    u32 resource_id;
    u32 level;
    u32 stride;
    u32 layer_stride;
} gpu_transfer_host_3d_t;

typedef struct {
    gpu_ctrl_header_t header;
    gpu_rect_t rect;
    u32 resource_id;
    u32 padding;
} gpu_resource_flush_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 resource_id;
    u32 target;
    u32 format;
    u32 bind;
    u32 width;
    u32 height;
    u32 depth;
    u32 array_size;
    u32 last_level;
    u32 nr_samples;
    u32 flags;
    u32 padding;
} gpu_resource_create_3d_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 nlen;
    u32 context_init;
    char debug_name[64];
} gpu_ctx_create_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 size;
    u32 padding;
    u32 payload;
} gpu_submit_3d_nop_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 resource_id;
    u32 padding;
} gpu_ctx_resource_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 capset_index;
    u32 padding;
} gpu_get_capset_info_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 capset_id;
    u32 capset_max_version;
    u32 capset_max_size;
    u32 padding;
} gpu_resp_capset_info_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 capset_id;
    u32 capset_version;
} gpu_get_capset_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 size;
    u32 padding;
    u32 payload[19];
} gpu_submit_3d_clear_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 size;
    u32 padding;
    u32 payload[9];
} gpu_submit_3d_clear_short_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 size;
    u32 padding;
    u32 payload[22];
} gpu_submit_3d_blit_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 size;
    u32 padding;
    u32 payload[96];
} gpu_submit_3d_shader_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 size;
    u32 padding;
    u32 payload[256];
} gpu_submit_3d_draw_t;

typedef os_virtq_desc_t virtq_desc_t;

typedef struct {
    u16 flags;
    u16 index;
    u16 ring[GPU_QUEUE_MAX];
} virtq_avail_t;

typedef os_virtq_used_element_t virtq_used_element_t;

typedef struct {
    u16 flags;
    u16 index;
    virtq_used_element_t ring[GPU_QUEUE_MAX];
} virtq_used_t;

typedef struct {
    u8 common_bar;
    u32 common_offset;
    u32 common_length;
    u8 notify_bar;
    u32 notify_offset;
    u32 notify_length;
    u32 notify_multiplier;
    u8 device_bar;
    u32 device_offset;
    u32 device_length;
} virtio_caps_t;

typedef struct {
    u8 *common;
    u8 *notify;
    volatile u32 *device_config;
    u32 notify_length;
    u32 notify_multiplier;
    u16 queue_size;
    u16 queue_notify_offset;
    virtq_desc_t *descriptors;
    virtq_avail_t *available;
    virtq_used_t *used;
    os_virtq_t queue;
    driver_dma_pool_t dma;
    driver_dma_region_t queue_region;
    driver_dma_region_t command_region;
    driver_dma_region_t command3d_region;
    driver_dma_region_t response3d_region;
    driver_dma_region_t frame_region;
    driver_dma_region_t test3d_region;
    driver_dma_region_t test3d_region2;
    driver_dma_region_t test3d_vertex_region;
    driver_dma_region_t test3d_index_region;
    driver_dma_region_t test3d_texture_region;
    driver_dma_region_t test3d_uniform_region;
    driver_dma_region_t test3d_texture2_region;
    driver_mmio_mapping_t mmio;
    u32 device_started;
    u32 queue_faulted;
    u32 provider_failed;
    u32 edid_enabled;
    u32 virgl_enabled;
    u32 context_created;
    u32 context_id;
    u32 context_init_supported;
    u32 capset_id;
    u32 capset_version;
    u32 capset_max_size;
    u32 capset_blob_valid;
    u32 capset_blob_size;
    u32 capset_blob_checksum;
    u8 capset_blob[GPU_CAPSET_BLOB_MAX];
    u32 capset2_id;
    u32 capset2_version;
    u32 capset2_max_size;
    u32 capset2_blob_valid;
    u32 capset2_blob_size;
    u32 capset2_blob_checksum;
    u8 capset2_blob[GPU_CAPSET_BLOB_MAX];
    u32 pending_3d_cleanup;
    u32 pending_3d_context_cleanup;
    u32 pending_3d_init;
    u64 next_fence_id;
    u32 resource_created;
    u32 backing_attached;
    u32 scanout_selected;
    u32 current_resource_id;
    u32 next_resource_id;
    u32 scanout_id;
    u32 connected;
    u32 display_refresh_pending;
    u32 reported_width;
    u32 reported_height;
    u32 width;
    u32 height;
    u32 pitch;
    u64 frame_bytes;
    u64 max_frame_bytes;
    u32 output_generation;
    u64 topology_generation;
    u32 current_mode_index;
    u32 mode_count;
    u32 first_present_logged;
    /* Device identity captured at bind time for the GPU_INFO query surface. */
    u32 pci_vendor_id;
    u32 pci_device_id;
    u32 pci_subsystem_vendor_id;
    u32 pci_subsystem_device_id;
    u32 pci_revision;
    u32 pci_bus;
    u32 pci_device;
    u32 pci_function;
    u32 edid_bytes;
    u32 reset_epoch;
    gpu_mode_t modes[GPU_MAX_MODES];
} gpu_state_t;

#define GPU_3D_CLIENT_CONTEXT_MAX 8U
#define GPU_3D_CLIENT_CONTEXT_FIRST 2U
#define GPU_3D_CLIENT_RESOURCE_MAX OS_GPU_3D_MAX_RESOURCES
#define GPU_3D_CLIENT_RESOURCE_FIRST 200U
#define GPU_3D_CLIENT_RESOURCE_BYTES_MAX (64ULL * 1024ULL * 1024ULL)
#define GPU_3D_DESCRIPTOR_VIRT 0x32000000ULL
#define GPU_3D_INFO_VIRT 0x33000000ULL
#define GPU_3D_EXECBUFFER_VIRT 0x34000000ULL
#define GPU_3D_TRANSFER_VIRT 0x35000000ULL
#define GPU_3D_EXECBUFFER_BYTES_MAX (OS_GPU_3D_MAX_COMMAND_BYTES + 512U)

typedef struct {
    u32 used;
    u32 host_id;
    u32 generation;
    u64 owner_group;
    u32 target;
    u32 format;
    u32 bind;
    u32 width;
    u32 height;
    u32 depth;
    u32 array_size;
    u32 last_level;
    u32 nr_samples;
    u32 flags;
    u64 size_bytes;
    u32 stride;
    u32 backing_attached;
    u64 backing_iova;
    u32 backing_pages;
    u32 backing_cap_handle;
    /* QEMU's virgl RESOURCE_UNREF can hang with a live backing. Retire the
     * client-visible object while retaining the host id and DMA mapping until
     * the device/context lifetime ends. */
    u32 retired;
} gpu_3d_client_resource_t;

static gpu_3d_client_resource_t gpu_3d_resources[GPU_3D_CLIENT_RESOURCE_MAX];

typedef struct {
    u32 used;
    u32 host_id;
    u32 generation;
    u64 owner_group;
    u32 resource_count;
    u32 attached_handles[GPU_3D_CLIENT_RESOURCE_MAX];
    u64 last_fence;
} gpu_3d_client_context_t;

static gpu_3d_client_context_t gpu_3d_contexts[GPU_3D_CLIENT_CONTEXT_MAX];
static u64 gpu_3d_next_fence = 1U;

static gpu_state_t gpu = {
    .dma = DRIVER_DMA_POOL_INITIALIZER,
    .queue_region = DRIVER_DMA_REGION_INITIALIZER,
    .command_region = DRIVER_DMA_REGION_INITIALIZER,
    .command3d_region = DRIVER_DMA_REGION_INITIALIZER,
    .response3d_region = DRIVER_DMA_REGION_INITIALIZER,
    .frame_region = DRIVER_DMA_REGION_INITIALIZER,
    .test3d_region = DRIVER_DMA_REGION_INITIALIZER,
    .test3d_region2 = DRIVER_DMA_REGION_INITIALIZER,
    .test3d_vertex_region = DRIVER_DMA_REGION_INITIALIZER,
    .test3d_index_region = DRIVER_DMA_REGION_INITIALIZER,
    .test3d_texture_region = DRIVER_DMA_REGION_INITIALIZER,
    .test3d_uniform_region = DRIVER_DMA_REGION_INITIALIZER,
    .test3d_texture2_region = DRIVER_DMA_REGION_INITIALIZER,
    .mmio = DRIVER_MMIO_MAPPING_INITIALIZER,
};

static u8 gpu_capset_response[2048U];

static inline u64 gpu_ticks(void) {
    return syscall1(SYS_CLOCK_TICKS, 0);
}

#ifdef OS_VIRTIO_GPU_TEST_HOTPLUG
#include "../../tests/virtio_gpu_hotplug_simulation.h"
#endif

static inline void gpu_fence(void) {
#if defined(__aarch64__)
    /* Order shared DMA rings and device register writes on Arm. */
    __asm__ volatile("dmb osh" ::: "memory");
#elif defined(__x86_64__)
    __asm__ volatile("mfence" ::: "memory");
#else
#error Unsupported VirtIO-GPU architecture
#endif
}

static int gpu_dma_sync_range(const void *address, u64 length, u64 direction) {
    if (!address || !length || !gpu.dma.backing.cpu_mapped ||
        gpu.dma.backing.object_cap == UINT64_MAX)
        return -1;
    uintptr_t base = (uintptr_t)gpu.dma.backing.virtual_base;
    uintptr_t start = (uintptr_t)address;
    if (start < base) return -1;
    u64 offset = (u64)(start - base);
    if (offset > gpu.dma.capacity_bytes ||
        length > gpu.dma.capacity_bytes - offset)
        return -1;
    while (length) {
        u64 chunk = length > GPU_SYNC_CHUNK_BYTES
            ? GPU_SYNC_CHUNK_BYTES : length;
        if (syscall5(SYS_DMA_SYNC, GPU_DEVICE_CAP, gpu.dma.backing.iova,
                     offset, chunk, direction) != 0)
            return -1;
        offset += chunk;
        length -= chunk;
    }
    return 0;
}

static u8 mmio_read8(const volatile u8 *address) {
    return *address;
}

static u16 mmio_read16(const volatile u16 *address) {
    return *address;
}

static u32 mmio_read32(const volatile u32 *address) {
    return *address;
}

static void mmio_write8(volatile u8 *address, u8 value) {
    *address = value;
    gpu_fence();
}

static void mmio_write16(volatile u16 *address, u16 value) {
    *address = value;
    gpu_fence();
}

static void mmio_write32(volatile u32 *address, u32 value) {
    *address = value;
    gpu_fence();
}

static void mmio_write64(volatile u64 *address, u64 value) {
    address[0] = value;
    gpu_fence();
}

static int wait_status_bit(volatile u8 *status, u8 mask, int set) {
    u64 deadline = gpu_ticks() + GPU_COMMAND_TIMEOUT_TICKS;
    do {
        if (!!(*status & mask) == !!set) return 0;
        syscall1(SYS_YIELD, 0);
    } while (gpu_ticks() < deadline);
    return -1;
}

static int virtio_cap_read(u8 capability, u8 capability_length,
                           u8 *bar_out, u32 *offset_out,
                           u32 *length_out, u32 *extra_out) {
    u32 bar = 0, offset = 0, length = 0, extra = 0;
    int bar_rc = driver_pci_config_read(GPU_DEVICE_CAP, capability + 4U,
                                        8U, &bar);
    int offset_rc = driver_pci_config_read(GPU_DEVICE_CAP, capability + 8U,
                                           32U, &offset);
    int length_rc = driver_pci_config_read(GPU_DEVICE_CAP, capability + 12U,
                                           32U, &length);
    if (capability_length < 16U || bar_rc != 0 || offset_rc != 0 ||
        length_rc != 0 || !length || offset > UINT32_MAX - length) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: cap field status",
                 ((u64)(u32)bar_rc << 32) | ((u32)offset_rc << 16) |
                 ((u32)length_rc << 8) | capability_length);
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: cap bar/offset",
                 ((u64)bar << 32) | offset);
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: cap length", length);
        return -1;
    }
    if (capability_length >= 20U &&
        driver_pci_config_read(GPU_DEVICE_CAP, capability + 16U, 32U,
                               &extra) != 0)
        return -1;
    *bar_out = (u8)bar;
    *offset_out = offset;
    *length_out = length;
    if (extra_out) *extra_out = extra;
    return 0;
}

static int virtio_find_caps(virtio_caps_t *caps) {
    if (!caps) return -1;
    *caps = (virtio_caps_t){0};
    u8 pointer = 0;
    int found = driver_pci_find_capability(
        GPU_DEVICE_CAP, PCI_CAP_VENDOR_SPECIFIC, &pointer);
    if (found != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: vendor cap search failed",
                 (u64)(u32)found);
        return -1;
    }
    u8 visited[32] = {0};
    for (u32 count = 0; pointer && count < 48U; ++count) {
        if (pointer < 0x40U || pointer > 0xFCU || (pointer & 3U)) {
            syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: invalid PCI cap pointer",
                     pointer);
            return -1;
        }
        u32 slot = (pointer - 0x40U) / 4U;
        u8 mask = (u8)(1U << (slot & 7U));
        if (visited[slot >> 3] & mask) {
            syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: PCI cap loop", pointer);
            return -1;
        }
        visited[slot >> 3] |= mask;

        u32 id = 0, next = 0;
        if (driver_pci_config_read(GPU_DEVICE_CAP, pointer, 8U, &id) != 0 ||
            driver_pci_config_read(GPU_DEVICE_CAP, pointer + 1U, 8U,
                                   &next) != 0) {
            syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: invalid vendor cap header",
                     ((u64)pointer << 32) | ((u64)id << 16) | next);
            return -1;
        }
        if (id != PCI_CAP_VENDOR_SPECIFIC) {
            pointer = (u8)next;
            continue;
        }
        u32 capability_length = 0, type = 0;
        if (driver_pci_config_read(GPU_DEVICE_CAP, pointer + 2U, 8U,
                                   &capability_length) != 0 ||
            driver_pci_config_read(GPU_DEVICE_CAP, pointer + 3U, 8U,
                                   &type) != 0 ||
            capability_length < 3U ||
            pointer + capability_length > 0x100U) {
            syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: invalid vendor cap header",
                     ((u64)pointer << 32) | ((u64)type << 24) |
                     ((u64)capability_length << 16) | id);
            return -1;
        }
        if (type != VIRTIO_PCI_CAP_COMMON &&
            type != VIRTIO_PCI_CAP_NOTIFY &&
            type != VIRTIO_PCI_CAP_DEVICE) {
            pointer = (u8)next;
            continue;
        }
        if (capability_length < (type == VIRTIO_PCI_CAP_NOTIFY ? 20U : 16U))
            return -1;
        u8 bar = 0;
        u32 offset = 0, length = 0, extra = 0;
        if (virtio_cap_read(pointer, (u8)capability_length, &bar, &offset,
                            &length, &extra) != 0) {
            syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: PCI cap data read failed",
                     pointer);
            return -1;
        }
        switch (type) {
        case VIRTIO_PCI_CAP_COMMON:
            if (caps->common_length) return -1;
            caps->common_bar = bar;
            caps->common_offset = offset;
            caps->common_length = length;
            break;
        case VIRTIO_PCI_CAP_NOTIFY:
            if (caps->notify_length || capability_length < 20U || !extra)
                return -1;
            caps->notify_bar = bar;
            caps->notify_offset = offset;
            caps->notify_length = length;
            caps->notify_multiplier = extra;
            break;
        case VIRTIO_PCI_CAP_DEVICE:
            if (caps->device_length) return -1;
            caps->device_bar = bar;
            caps->device_offset = offset;
            caps->device_length = length;
            break;
        default:
            break;
        }
        pointer = (u8)next;
    }
    if (pointer || !caps->common_length || !caps->notify_length ||
        !caps->device_length) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: incomplete PCI cap set",
                 ((u64)caps->common_length << 32) |
                 ((u64)caps->notify_length << 16) | caps->device_length);
        return -1;
    }
    return 0;
}

static int virtio_cap_in_bar(u8 bar, u32 offset, u32 length,
                             const kernel_device_info_t *device) {
    if (!device || bar >= 6U || !length ||
        !(device->bars[bar].flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (device->bars[bar].flags & KERNEL_DEVICE_BAR_IO) ||
        offset > device->bars[bar].size ||
        length > device->bars[bar].size - offset)
        return 0;
    return 1;
}

static int virtio_cap_in_grant(u8 bar, u32 offset, u32 length,
                               const kernel_device_info_t *device,
                               u8 granted_bar, u64 granted_pages) {
    if (!virtio_cap_in_bar(bar, offset, length, device) ||
        bar != granted_bar ||
        granted_pages > UINT64_MAX / GPU_PAGE_SIZE ||
        offset > granted_pages * GPU_PAGE_SIZE ||
        length > granted_pages * GPU_PAGE_SIZE - offset)
        return 0;
    return 1;
}

static int virtio_map_caps(const virtio_caps_t *caps,
                           const kernel_device_info_t *device) {
    if (!caps || !device || caps->common_bar != GPU_CONTROL_BAR ||
        caps->notify_bar != GPU_CONTROL_BAR ||
        caps->device_bar != GPU_CONTROL_BAR || caps->device_length < 16U ||
        (caps->device_offset & 3U) ||
        !virtio_cap_in_grant(caps->common_bar, caps->common_offset,
                             caps->common_length, device,
                             GPU_CONTROL_BAR, GPU_MMIO_PAGES) ||
        !virtio_cap_in_grant(caps->notify_bar, caps->notify_offset,
                             caps->notify_length, device,
                             GPU_CONTROL_BAR, GPU_MMIO_PAGES) ||
        !virtio_cap_in_grant(caps->device_bar, caps->device_offset,
                             caps->device_length, device,
                             GPU_CONTROL_BAR, GPU_MMIO_PAGES))
        return -1;
    if (driver_mmio_mapping_create(GPU_CONTROL_MMIO_CAP, GPU_MMIO_VIRT, 0,
                                   GPU_MMIO_PAGES, MMIO_MAP_WRITE,
                                   &gpu.mmio) != 0)
        return -1;
    volatile u8 *control_base =
        (volatile u8 *)(uintptr_t)GPU_MMIO_VIRT;
    gpu.common = (u8 *)(uintptr_t)(control_base + caps->common_offset);
    gpu.notify = (u8 *)(uintptr_t)(control_base + caps->notify_offset);
    gpu.notify_length = caps->notify_length;
    gpu.notify_multiplier = caps->notify_multiplier;
    gpu.device_config = (volatile u32 *)(control_base + caps->device_offset);
    return 0;
}

static int virtqueue_init(void) {
    volatile u8 *common = (volatile u8 *)gpu.common;
    if (!common || gpu.queue_region.cpu_address) return -1;
    if (driver_dma_pool_alloc(&gpu.dma, GPU_PAGE_SIZE, GPU_PAGE_SIZE,
                              &gpu.queue_region) != 0)
        return -1;
    gpu.descriptors = (virtq_desc_t *)gpu.queue_region.cpu_address;
    gpu.available = (virtq_avail_t *)((u8 *)gpu.queue_region.cpu_address +
                                       256U);
    gpu.used = (virtq_used_t *)((u8 *)gpu.queue_region.cpu_address +
                                 512U);

    /* Select control queue 0; cursor queue 1 is optional and not used. */
    mmio_write16((volatile u16 *)(common + 22U), 0U);
    u16 device_queue_size = mmio_read16((volatile u16 *)(common + 24U));
    if (device_queue_size < 2U ||
        (device_queue_size & (u16)(device_queue_size - 1U)) != 0U)
        return -1;
    u16 requested_queue_size = device_queue_size < GPU_QUEUE_MAX
        ? device_queue_size : GPU_QUEUE_MAX;
    mmio_write16((volatile u16 *)(common + 24U), requested_queue_size);
    /* queue_size is read/write and the device may report a smaller usable
     * queue. Every descriptor/ring index and sync length must use the
     * negotiated value; a value larger than the driver requested (or a
     * non-power-of-two size) means the queue layout cannot be trusted. */
    u16 negotiated_queue_size = mmio_read16((volatile u16 *)(common + 24U));
    if (negotiated_queue_size < 2U ||
        negotiated_queue_size > requested_queue_size ||
        (negotiated_queue_size &
         (u16)(negotiated_queue_size - 1U)) != 0U)
        return -1;
    gpu.queue_size = negotiated_queue_size;
    if (os_virtq_init(&gpu.queue, gpu.descriptors, gpu.available, gpu.used,
                      gpu.queue_size) != 0) return -1;
    mmio_write16((volatile u16 *)(common + 26U), UINT16_MAX);
    gpu.queue_notify_offset = mmio_read16((volatile u16 *)(common + 30U));

    u64 descriptor_iova = 0, available_iova = 0, used_iova = 0;
    if (driver_dma_iova_for_range(&gpu.dma.backing, gpu.queue_region.cpu_address,
                                  sizeof(virtq_desc_t) * gpu.queue_size,
                                  &descriptor_iova) != 0 ||
        driver_dma_iova_for_range(&gpu.dma.backing, gpu.available,
                                  4U + sizeof(u16) * gpu.queue_size,
                                  &available_iova) != 0 ||
        driver_dma_iova_for_range(&gpu.dma.backing, gpu.used,
                                  4U + sizeof(virtq_used_element_t) *
                                           gpu.queue_size,
                                  &used_iova) != 0)
        return -1;
    if ((descriptor_iova & 15U) || (available_iova & 1U) ||
        (used_iova & 3U))
        return -1;
    if (gpu_dma_sync_range(gpu.queue_region.cpu_address, GPU_PAGE_SIZE,
                           DMA_SYNC_FOR_DEVICE) != 0)
        return -1;
    mmio_write64((volatile u64 *)(common + 32U), descriptor_iova);
    mmio_write64((volatile u64 *)(common + 40U), available_iova);
    mmio_write64((volatile u64 *)(common + 48U), used_iova);
    mmio_write16((volatile u16 *)(common + 28U), 1U);
    if (mmio_read16((volatile u16 *)(common + 28U)) != 1U) return -1;
    return 0;
}

static int virtio_wait_completion(u16 expected_used, u32 response_capacity,
                                 u32 *used_length) {
    u64 deadline = gpu_ticks() + GPU_COMMAND_TIMEOUT_TICKS;
    u64 used_bytes = 4U + sizeof(virtq_used_element_t) * gpu.queue_size;
    for (;;) {
        if (gpu_dma_sync_range(gpu.used, used_bytes, DMA_SYNC_FOR_CPU) != 0)
            return -1;
        if (mmio_read16((volatile u16 *)&gpu.used->index) != gpu.queue.used_index)
            break;
        if (gpu_ticks() >= deadline) return -1;
        syscall1(SYS_YIELD, 0);
    }
    u32 id = 0U, length = 0U;
    if (os_virtq_pop(&gpu.queue, &id, &length) != 1 || id != 0U || !length ||
        length > response_capacity || gpu.queue.used_index != expected_used ||
        gpu.queue.outstanding != 0U)
        return -1;
    if (used_length) *used_length = length;
    return 0;
}

static int virtio_notify_control_queue(void) {
    u64 byte_offset = (u64)gpu.queue_notify_offset * gpu.notify_multiplier;
    if (byte_offset > gpu.notify_length ||
        sizeof(u16) > gpu.notify_length - byte_offset)
        return -1;
    mmio_write16((volatile u16 *)(gpu.notify + byte_offset), 0U);
    return 0;
}

static int virtio_command_submit(const void *command, u32 command_length,
                                 void *response, u32 response_capacity,
                                 u32 *response_length,
                                 u8 *command_buffer,
                                 u32 command_buffer_capacity,
                                 u8 *response_buffer,
                                 u32 response_buffer_capacity) {
    u64 fence_id = gpu.next_fence_id;
    if (gpu.queue_faulted || !gpu.common || !command ||
        command_length < sizeof(gpu_ctrl_header_t) ||
        !command_buffer || command_length > command_buffer_capacity ||
        !response || !response_capacity ||
        response_capacity < sizeof(gpu_ctrl_header_t) ||
        !response_buffer || response_capacity > response_buffer_capacity ||
        gpu.queue_size < 2U || !fence_id || fence_id == UINT64_MAX)
        return -1;
    const gpu_ctrl_header_t *input_header =
        (const gpu_ctrl_header_t *)command;
    if (input_header->flags || input_header->fence_id ||
        input_header->padding)
        return -1;
    for (u32 i = 0; i < command_length; ++i)
        command_buffer[i] = ((const u8 *)command)[i];
    gpu_ctrl_header_t *submitted_header =
        (gpu_ctrl_header_t *)command_buffer;
    submitted_header->flags |= VIRTIO_GPU_FLAG_FENCE;
    submitted_header->fence_id = fence_id;
    gpu.next_fence_id = fence_id + 1U;
    for (u32 i = 0; i < response_capacity; ++i)
        response_buffer[i] = 0;

    u64 command_iova = 0, response_iova = 0;
    if (driver_dma_iova_for_range(&gpu.dma.backing, command_buffer,
                                  command_length, &command_iova) != 0 ||
        driver_dma_iova_for_range(&gpu.dma.backing, response_buffer,
                                  response_capacity, &response_iova) != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    if (gpu_dma_sync_range(command_buffer, command_length,
                           DMA_SYNC_FOR_DEVICE) != 0 ||
        gpu_dma_sync_range(response_buffer, response_capacity,
                           DMA_SYNC_FOR_DEVICE) != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }

    gpu.descriptors[0] = (virtq_desc_t){
        .address = command_iova,
        .length = command_length,
        .flags = VQ_DESC_NEXT,
        .next = 1U,
    };
    gpu.descriptors[1] = (virtq_desc_t){
        .address = response_iova,
        .length = response_capacity,
        .flags = VQ_DESC_WRITE,
        .next = 0U,
    };
    u32 response_bytes = 0;
    if (gpu_dma_sync_range(gpu.descriptors,
                           sizeof(virtq_desc_t) * 2U,
                           DMA_SYNC_FOR_DEVICE) != 0 ||
        os_virtq_prepare(&gpu.queue, 0U) != 0 ||
        gpu_dma_sync_range(gpu.available,
                           4U + sizeof(u16) * gpu.queue_size,
                           DMA_SYNC_FOR_DEVICE) != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    if (os_virtq_commit(&gpu.queue) != 0 ||
        gpu_dma_sync_range(gpu.available,
                           4U + sizeof(u16) * gpu.queue_size,
                           DMA_SYNC_FOR_DEVICE) != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    if (virtio_notify_control_queue() != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    u16 expected_used = (u16)(gpu.queue.used_index + 1U);
    if (virtio_wait_completion(expected_used, response_capacity,
                               &response_bytes) != 0 ||
        gpu_dma_sync_range(response_buffer, response_capacity,
                           DMA_SYNC_FOR_CPU) != 0) {
        /* The device may still own this chain. Never reuse its DMA slots. */
        gpu.queue_faulted = 1U;
        return -1;
    }
    for (u32 i = 0; i < response_capacity; ++i)
        ((u8 *)response)[i] = response_buffer[i];
    const gpu_ctrl_header_t *reply_header =
        (const gpu_ctrl_header_t *)response;
    if (response_bytes < sizeof(*reply_header) ||
        reply_header->flags != VIRTIO_GPU_FLAG_FENCE ||
        reply_header->fence_id != fence_id) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    if (response_length) *response_length = response_bytes;
    return 0;
}

static int virtio_command(const void *command, u32 command_length,
                          void *response, u32 response_capacity,
                          u32 *response_length) {
    u8 *command_page = (u8 *)gpu.command_region.cpu_address;
    if (!command_page || command_length > GPU_PAGE_SIZE / 2U ||
        response_capacity > GPU_PAGE_SIZE / 2U)
        return -1;
    return virtio_command_submit(
        command, command_length, response, response_capacity, response_length,
        command_page, (u32)(GPU_PAGE_SIZE / 2U),
        command_page + GPU_PAGE_SIZE / 2U, (u32)(GPU_PAGE_SIZE / 2U));
}

static int virtio_command_ext(const void *command, u32 command_length,
                              void *response, u32 response_capacity,
                              u32 *response_length) {
    if (!gpu.command3d_region.cpu_address ||
        !gpu.response3d_region.cpu_address)
        return -1;
    return virtio_command_submit(
        command, command_length, response, response_capacity, response_length,
        (u8 *)gpu.command3d_region.cpu_address,
        GPU_3D_COMMAND_REGION_BYTES,
        (u8 *)gpu.response3d_region.cpu_address,
        GPU_3D_RESPONSE_REGION_BYTES);
}

static int gpu_mode_add(u32 width, u32 height, u32 flags) {
    if (width < 320U || height < 200U ||
        width > GPU_MODE_MAX_WIDTH || height > GPU_MODE_MAX_HEIGHT ||
        width > UINT32_MAX / 4U)
        return -1;
    u64 bytes = (u64)width * height * 4U;
    if (!gpu.max_frame_bytes || bytes > gpu.max_frame_bytes)
        return -1;
    for (u32 i = 0; i < gpu.mode_count; ++i) {
        if (gpu.modes[i].width == width && gpu.modes[i].height == height) {
            gpu.modes[i].flags |= flags;
            return (int)i;
        }
    }
    if (gpu.mode_count >= GPU_MAX_MODES) return -1;
    u32 index = gpu.mode_count++;
    gpu.modes[index] = (gpu_mode_t){
        .width = width,
        .height = height,
        .flags = flags,
    };
    return (int)index;
}

static int gpu_edid_checksum_valid(const u8 *block) {
    if (!block) return 0;
    u32 sum = 0;
    for (u32 i = 0; i < GPU_EDID_BLOCK_BYTES; ++i)
        sum = (sum + block[i]) & 0xFFU;
    return sum == 0U;
}

static int gpu_edid_timing_add(const u8 *descriptor, u32 preferred) {
    if (!descriptor) return -1;
    u32 clock_10khz = (u32)descriptor[0] |
                      ((u32)descriptor[1] << 8);
    if (!clock_10khz || (descriptor[17] & 0x80U)) return 0;
    u32 h_active = (u32)descriptor[2] |
                   (((u32)descriptor[4] & 0xF0U) << 4);
    u32 h_blank = (u32)descriptor[3] |
                  (((u32)descriptor[4] & 0x0FU) << 8);
    u32 v_active = (u32)descriptor[5] |
                   (((u32)descriptor[7] & 0xF0U) << 4);
    u32 v_blank = (u32)descriptor[6] |
                  (((u32)descriptor[7] & 0x0FU) << 8);
    if (!h_active || !h_blank || !v_active || !v_blank ||
        h_active > UINT32_MAX - h_blank ||
        v_active > UINT32_MAX - v_blank)
        return 0;
    return gpu_mode_add(h_active, v_active,
        preferred ? OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED : 0U);
}

static int gpu_edid_cta_vic_add(u32 vic, u32 preferred) {
    u32 width = 0U, height = 0U;
    switch (vic) {
    case 1U: width = 640U; height = 480U; break;
    case 2U: case 3U: width = 720U; height = 480U; break;
    case 4U: case 19U: width = 1280U; height = 720U; break;
    case 16U: case 31U: case 32U: case 33U: case 34U:
        width = 1920U; height = 1080U; break;
    case 17U: case 18U: width = 720U; height = 576U; break;
    default:
        /* Interlaced formats, ultrawide/4K timings, and unknown VICs are
         * excluded from this bounded 2D framebuffer profile. */
        return 0;
    }
    return gpu_mode_add(width, height,
        preferred ? OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED : 0U);
}

static int gpu_edid_cta_parse_modes(const u8 *extension) {
    if (!extension || extension[0] != 0x02U) return -1;
    u32 dtd_offset = extension[2];
    if (dtd_offset && (dtd_offset < 4U || dtd_offset > 127U)) return -1;
    u32 data_end = dtd_offset ? dtd_offset : 127U;
    u32 cursor = 4U;
    while (cursor < data_end) {
        u32 block_header = extension[cursor++];
        u32 tag = block_header >> 5;
        u32 length = block_header & 0x1FU;
        if (length > data_end - cursor) return -1;
        if (tag == 2U) {
            for (u32 i = 0; i < length; ++i) {
                u32 svd = extension[cursor + i];
                u32 vic = svd & 0x7FU;
                (void)gpu_edid_cta_vic_add(vic, svd >> 7);
            }
        }
        cursor += length;
    }
    if (dtd_offset) {
        for (u32 offset = dtd_offset; offset + 18U <= 127U;
             offset += 18U)
            (void)gpu_edid_timing_add(extension + offset, 0U);
    }
    return 0;
}

static int gpu_edid_parse_modes(const u8 *edid, u32 edid_bytes) {
    static const u8 header[8] = {0x00U, 0xFFU, 0xFFU, 0xFFU,
                                 0xFFU, 0xFFU, 0xFFU, 0x00U};
    if (!edid || edid_bytes < GPU_EDID_BLOCK_BYTES ||
        edid_bytes > GPU_EDID_MAX_BYTES ||
        (edid_bytes % GPU_EDID_BLOCK_BYTES))
        return -1;
    for (u32 i = 0; i < sizeof(header); ++i)
        if (edid[i] != header[i]) return -1;
    if (edid[18] != 1U || edid[19] > 4U) return -1;

    u32 block_count = 1U + edid[126];
    if (block_count > GPU_EDID_MAX_BYTES / GPU_EDID_BLOCK_BYTES ||
        edid_bytes != block_count * GPU_EDID_BLOCK_BYTES)
        return -1;
    for (u32 block = 0; block < block_count; ++block)
        if (!gpu_edid_checksum_valid(
                edid + block * GPU_EDID_BLOCK_BYTES))
            return -1;

    u32 first_dtd_preferred = edid[19] >= 3U && (edid[24] & 0x02U);
    for (u32 offset = 54U; offset + 18U <= 126U; offset += 18U) {
        int rc = gpu_edid_timing_add(edid + offset,
                                     offset == 54U && first_dtd_preferred);
        if (rc < 0 && gpu.mode_count >= GPU_MAX_MODES) break;
    }

    static const struct {
        u8 byte_offset;
        u8 mask;
        u16 width;
        u16 height;
    } established[] = {
        {35U, 0x80U, 720U, 400U}, {35U, 0x20U, 640U, 480U},
        {35U, 0x10U, 640U, 480U}, {35U, 0x08U, 640U, 480U},
        {35U, 0x04U, 640U, 480U}, {35U, 0x02U, 800U, 600U},
        {35U, 0x01U, 800U, 600U}, {36U, 0x80U, 800U, 600U},
        {36U, 0x40U, 800U, 600U}, {36U, 0x20U, 832U, 624U},
        {36U, 0x08U, 1024U, 768U}, {36U, 0x04U, 1024U, 768U},
        {36U, 0x02U, 1024U, 768U}, {36U, 0x01U, 1280U, 1024U},
        {37U, 0x80U, 1152U, 870U},
    };
    for (u32 i = 0; i < sizeof(established) / sizeof(established[0]); ++i)
        if (edid[established[i].byte_offset] & established[i].mask)
            (void)gpu_mode_add(established[i].width,
                               established[i].height, 0U);

    for (u32 i = 38U; i + 1U < 54U; i += 2U) {
        u32 encoded_width = edid[i];
        u32 encoded_aspect = (u32)edid[i + 1U] >> 6;
        u32 width, height;
        if ((encoded_width == 0x01U && edid[i + 1U] == 0x01U) ||
            encoded_width < 7U)
            continue;
        width = (encoded_width + 31U) * 8U;
        switch (encoded_aspect) {
        case 0U:
            height = edid[19] >= 3U ? width * 10U / 16U : width;
            break;
        case 1U: height = width * 3U / 4U; break;
        case 2U: height = width * 4U / 5U; break;
        default: height = width * 9U / 16U; break;
        }
        (void)gpu_mode_add(width, height, 0U);
    }

    for (u32 block = 1U; block < block_count; ++block) {
        const u8 *extension = edid + block * GPU_EDID_BLOCK_BYTES;
        if (extension[0] != 0x02U) continue;
        if (gpu_edid_cta_parse_modes(extension) != 0) return -1;
    }
    return 0;
}

static int virtio_read_edid_modes(void) {
    gpu.mode_count = 0U;
    gpu.edid_bytes = 0U;
    if (gpu.edid_enabled) {
        gpu_get_edid_t request = {
            .header.type = GPU_CMD_GET_EDID,
            .scanout = gpu.scanout_id,
        };
        gpu_edid_response_t response = {0};
        u32 response_bytes = 0U;
        if (virtio_command(&request, sizeof(request), &response,
                           sizeof(response), &response_bytes) == 0 &&
            response.header.type == GPU_RESP_OK_EDID && !response.padding &&
            response.size >= GPU_EDID_BLOCK_BYTES &&
            response.size <= GPU_EDID_MAX_BYTES &&
            response_bytes >= sizeof(gpu_ctrl_header_t) + 2U * sizeof(u32) &&
            response.size <= response_bytes -
                (u32)sizeof(gpu_ctrl_header_t) - 2U * sizeof(u32)) {
            if (gpu_edid_parse_modes(response.edid, response.size) != 0)
                gpu.mode_count = 0U;
            else
                gpu.edid_bytes = response.size;
        } else if (gpu.queue_faulted) {
            return -1;
        }
    }

    int current = -1;
    for (u32 i = 0; i < gpu.mode_count; ++i) {
        if (gpu.modes[i].width == gpu.width &&
            gpu.modes[i].height == gpu.height) {
            current = (int)i;
            break;
        }
    }
    if (current < 0) {
        current = gpu_mode_add(gpu.width, gpu.height,
            OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED);
        if (current < 0) return -1;
    }
    gpu.current_mode_index = (u32)current;
    gpu.modes[current].flags |= OS_GPU_OUTPUT_V2_MODE_FLAG_CURRENT;
    u32 has_preferred = 0U;
    for (u32 i = 0; i < gpu.mode_count; ++i)
        has_preferred |= (gpu.modes[i].flags &
                          OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED) != 0U;
    if (!has_preferred)
        gpu.modes[current].flags |= OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED;
    return 0;
}

static int virtio_query_display(gpu_display_info_response_t *response) {
    gpu_ctrl_header_t request = {.type = GPU_CMD_GET_DISPLAY_INFO};
    volatile u8 *response_bytes_ptr = (volatile u8 *)response;
    for (u32 byte = 0; byte < sizeof(*response); ++byte)
        response_bytes_ptr[byte] = 0;
    u32 response_bytes = 0;
    if (virtio_command(&request, sizeof(request), response,
                       sizeof(*response), &response_bytes) != 0 ||
        response_bytes < sizeof(*response) ||
        response->header.type != GPU_RESP_OK_DISPLAY_INFO)
        return -1;
#ifdef OS_VIRTIO_GPU_TEST_HOTPLUG
    gpu_test_hotplug_display(response);
#endif
    return 0;
}

static int gpu_scanout_valid(const gpu_display_one_t *scanout) {
    if (!scanout->enabled || scanout->width < 320U ||
        scanout->height < 200U || scanout->width > GPU_MODE_MAX_WIDTH ||
        scanout->height > GPU_MODE_MAX_HEIGHT ||
        gpu.dma.capacity_bytes <= 2U * GPU_PAGE_SIZE)
        return 0;
    return (u64)scanout->width * scanout->height * 4U <=
        gpu.dma.capacity_bytes - 2U * GPU_PAGE_SIZE;
}

static int virtio_read_display(void) {
    gpu_display_info_response_t response;
    if (virtio_query_display(&response) != 0 ||
        gpu.dma.capacity_bytes <= 2U * GPU_PAGE_SIZE)
        return -1;
    gpu.max_frame_bytes = gpu.dma.capacity_bytes - 2U * GPU_PAGE_SIZE;
    gpu.output_generation = 1U;
    gpu.topology_generation = 1U;
    for (u32 i = 0; i < GPU_MAX_SCANOUTS; ++i) {
        const gpu_display_one_t *scanout = &response.scanouts[i];
        if (!gpu_scanout_valid(scanout)) continue;
        gpu.connected = 1U;
        gpu.scanout_id = i;
        gpu.width = gpu.reported_width = scanout->width;
        gpu.height = gpu.reported_height = scanout->height;
        gpu.pitch = scanout->width * 4U;
        gpu.frame_bytes = (u64)gpu.pitch * gpu.height;
        return 0;
    }
    /* Keep the service alive so a later display event can connect a head. */
    gpu.scanout_id = UINT32_MAX;
    return 0;
}

static int virtio_resource_create(u32 resource_id, u32 width, u32 height,
                                 u32 frame_bytes, int *created_out) {
    if (!resource_id || !width || !height || !frame_bytes || !created_out ||
        frame_bytes > gpu.frame_region.length)
        return -1;
    *created_out = 0;
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (gpu.virgl_enabled) {
        gpu_resource_create_3d_t create3d = {0};
        create3d.header.type = GPU_CMD_RESOURCE_CREATE_3D;
        create3d.resource_id = resource_id;
        create3d.target = GPU_VIRGL_TARGET_2D;
        create3d.format = GPU_VIRGL_FORMAT_B8G8R8X8_UNORM;
        create3d.bind = GPU_VIRGL_BIND_RENDER_TARGET | GPU_VIRGL_BIND_SCANOUT;
        create3d.width = width;
        create3d.height = height;
        create3d.depth = 1U;
        create3d.array_size = 1U;
        create3d.last_level = 0U;
        create3d.nr_samples = 0U;
        if (virtio_command(&create3d, sizeof(create3d), &response,
                           sizeof(response), &response_bytes) != 0 ||
            response_bytes < sizeof(response) ||
            response.type != GPU_RESP_OK_NODATA)
            return -1;
    } else {
        gpu_resource_create_2d_t create = {
            .header.type = GPU_CMD_RESOURCE_CREATE_2D,
            .resource_id = resource_id,
            .format = GPU_FORMAT_B8G8R8X8_UNORM,
            .width = width,
            .height = height,
        };
        if (virtio_command(&create, sizeof(create), &response,
                           sizeof(response), &response_bytes) != 0 ||
            response_bytes < sizeof(response) ||
            response.type != GPU_RESP_OK_NODATA)
            return -1;
    }
    *created_out = 1;
    if (frame_bytes > UINT32_MAX) return -1;
    gpu_resource_attach_backing_t attach = {
        .header.type = GPU_CMD_RESOURCE_ATTACH_BACKING,
        .resource_id = resource_id,
        .entries = 1,
        .address = gpu.frame_region.iova,
        .length = frame_bytes,
    };
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&attach, sizeof(attach), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    return 0;
}

static int virtio_resource_unref(u32 resource_id) {
    if (!resource_id) return -1;
    struct {
        gpu_ctrl_header_t header;
        u32 resource_id;
        u32 padding;
    } request = {
        .header.type = GPU_CMD_RESOURCE_UNREF,
        .resource_id = resource_id,
    };
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&request, sizeof(request), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: resource unref response",
                 response.type);
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: resource unref quote",
                 ((u64)response_bytes << 32) |
                 (u8)(gpu.queue_faulted ? 1U : 0U));
        return -1;
    }
    return 0;
}

static void virtio_discard_resource(u32 resource_id, int created) {
    if (!created) return;
    if (gpu.queue_faulted || virtio_resource_unref(resource_id) != 0)
        gpu.provider_failed = 1U;
}

static void virtio_query_capsets(void) {
    if (!gpu.virgl_enabled) return;
    u32 count = gpu.device_config
        ? mmio_read32(gpu.device_config + 3U) : 0U;
    if (count > 4U) count = 4U;
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D capset count", count);
    for (u32 i = 0; i < count; ++i) {
        gpu_get_capset_info_t request = {0};
        gpu_resp_capset_info_t response = {0};
        u32 response_bytes = 0;
        request.header.type = GPU_CMD_GET_CAPSET_INFO;
        request.capset_index = i;
        if (virtio_command(&request, sizeof(request), &response,
                           sizeof(response), &response_bytes) != 0 ||
            response_bytes < sizeof(response) ||
            response.header.type != GPU_RESP_OK_CAPSET_INFO) {
            syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: capset query failed", i);
            continue;
        }
        if (!gpu.capset_id) {
            gpu.capset_id = response.capset_id;
            gpu.capset_version = response.capset_max_version;
            gpu.capset_max_size = response.capset_max_size;
        }
        if (response.capset_id == 2U) {
            gpu.capset2_id = response.capset_id;
            gpu.capset2_version = response.capset_max_version;
            gpu.capset2_max_size = response.capset_max_size;
        }
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: capset index", i);
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: capset id",
                 response.capset_id);
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: capset max version",
                 response.capset_max_version);
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: capset max size",
                 response.capset_max_size);
    }
}

static u32 virtio_capset_checksum(const u8 *blob, u32 blob_size) {
    u32 checksum = 2166136261U;
    for (u32 i = 0; i < blob_size; ++i) {
        checksum ^= blob[i];
        checksum *= 16777619U;
    }
    return checksum;
}

static void virtio_query_capset_blob(void) {
    if (!gpu.virgl_enabled || !gpu.capset_id || !gpu.capset_max_size) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D capset blob unavailable", 0U);
        return;
    }
    if (gpu.capset_max_size >
        sizeof(gpu_capset_response) - sizeof(gpu_ctrl_header_t)) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D capset blob too large",
                 gpu.capset_max_size);
        return;
    }
    gpu_get_capset_t request = {0};
    request.header.type = GPU_CMD_GET_CAPSET;
    request.capset_id = gpu.capset_id;
    request.capset_version = gpu.capset_version;
    u32 response_bytes = 0;
    if (virtio_command(&request, sizeof(request), gpu_capset_response,
                       sizeof(gpu_capset_response), &response_bytes) != 0 ||
        response_bytes < sizeof(gpu_ctrl_header_t) ||
        ((const gpu_ctrl_header_t *)gpu_capset_response)->type !=
            GPU_RESP_OK_CAPSET) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D capset blob query failed",
                 response_bytes);
        return;
    }
    u32 blob_size = response_bytes - sizeof(gpu_ctrl_header_t);
    if (!blob_size || blob_size > gpu.capset_max_size) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D capset blob size invalid", blob_size);
        return;
    }
    const u8 *blob = gpu_capset_response + sizeof(gpu_ctrl_header_t);
    u32 checksum = virtio_capset_checksum(blob, blob_size);
    gpu.capset_blob_size = blob_size;
    gpu.capset_blob_checksum = checksum;
    for (u32 i = 0; i < blob_size; ++i)
        gpu.capset_blob[i] = blob[i];
    gpu.capset_blob_valid = 1U;
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D capset blob bytes",
             blob_size);
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D capset blob checksum",
             checksum);
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D capset blob retained",
             gpu.capset_blob_size);
}

static void virtio_query_capset2_blob(void) {
    if (!gpu.virgl_enabled || gpu.capset2_id != 2U ||
        !gpu.capset2_max_size) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D capset 2 blob unavailable", 0U);
        return;
    }
    if (gpu.capset2_max_size >
        sizeof(gpu_capset_response) - sizeof(gpu_ctrl_header_t)) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D capset 2 blob too large",
                 gpu.capset2_max_size);
        return;
    }
    gpu_get_capset_t request = {0};
    request.header.type = GPU_CMD_GET_CAPSET;
    request.capset_id = gpu.capset2_id;
    request.capset_version = gpu.capset2_version;
    u32 response_bytes = 0;
    if (virtio_command(&request, sizeof(request), gpu_capset_response,
                       sizeof(gpu_capset_response), &response_bytes) != 0 ||
        response_bytes < sizeof(gpu_ctrl_header_t) ||
        response_bytes > sizeof(gpu_capset_response) ||
        ((const gpu_ctrl_header_t *)gpu_capset_response)->type !=
            GPU_RESP_OK_CAPSET) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D capset 2 blob query failed",
                 response_bytes);
        return;
    }
    u32 blob_size = response_bytes - sizeof(gpu_ctrl_header_t);
    if (!blob_size || blob_size > gpu.capset2_max_size) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D capset 2 blob size invalid",
                 blob_size);
        return;
    }
    const u8 *blob = gpu_capset_response + sizeof(gpu_ctrl_header_t);
    u32 checksum = virtio_capset_checksum(blob, blob_size);
    gpu.capset2_blob_size = blob_size;
    gpu.capset2_blob_checksum = checksum;
    for (u32 i = 0; i < blob_size; ++i)
        gpu.capset2_blob[i] = blob[i];
    gpu.capset2_blob_valid = 1U;
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D capset 2 blob bytes",
             blob_size);
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D capset 2 blob checksum",
             checksum);
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D capset 2 blob retained",
             gpu.capset2_blob_size);
}

static int virtio_reserve_3d_test_buffers(void) {
    if (!gpu.virgl_enabled) return 0;
    if (driver_dma_pool_alloc(&gpu.dma, GPU_3D_RESOURCE_BYTES, GPU_PAGE_SIZE,
                              &gpu.test3d_region) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D backing allocation failed",
                 0U);
        return -1;
    }
    if (driver_dma_pool_alloc(&gpu.dma, GPU_3D_RESOURCE_BYTES, GPU_PAGE_SIZE,
                              &gpu.test3d_region2) != 0) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D second backing allocation failed", 0U);
        return -1;
    }
    if (driver_dma_pool_alloc(&gpu.dma, GPU_PAGE_SIZE, GPU_PAGE_SIZE,
                              &gpu.test3d_vertex_region) != 0) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D vertex backing allocation failed", 0U);
        return -1;
    }
    if (driver_dma_pool_alloc(&gpu.dma, GPU_PAGE_SIZE, GPU_PAGE_SIZE,
                              &gpu.test3d_index_region) != 0) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D index backing allocation failed", 0U);
        return -1;
    }
    if (driver_dma_pool_alloc(&gpu.dma, GPU_3D_TEXTURE_TOTAL_BYTES, GPU_PAGE_SIZE,
                              &gpu.test3d_texture_region) != 0) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D texture backing allocation failed", 0U);
        return -1;
    }
    if (driver_dma_pool_alloc(&gpu.dma, GPU_PAGE_SIZE, GPU_PAGE_SIZE,
                              &gpu.test3d_uniform_region) != 0) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D uniform backing allocation failed", 0U);
        return -1;
    }
    if (driver_dma_pool_alloc(&gpu.dma, GPU_3D_RESOURCE_BYTES, GPU_PAGE_SIZE,
                              &gpu.test3d_texture2_region) != 0) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D texture2 backing allocation failed", 0U);
        return -1;
    }
    if (driver_dma_pool_alloc(&gpu.dma, GPU_3D_COMMAND_REGION_BYTES,
                              GPU_PAGE_SIZE, &gpu.command3d_region) != 0) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D command staging allocation failed", 0U);
        return -1;
    }
    if (driver_dma_pool_alloc(&gpu.dma, GPU_3D_RESPONSE_REGION_BYTES,
                              GPU_PAGE_SIZE, &gpu.response3d_region) != 0) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D response staging allocation failed", 0U);
        return -1;
    }
    u64 reserved = 3U * ((GPU_3D_RESOURCE_BYTES + GPU_PAGE_SIZE - 1U) &
                         ~(GPU_PAGE_SIZE - 1U)) + 3U * GPU_PAGE_SIZE +
                    ((GPU_3D_TEXTURE_TOTAL_BYTES + GPU_PAGE_SIZE - 1U) &
                     ~(GPU_PAGE_SIZE - 1U)) +
                    GPU_3D_COMMAND_REGION_BYTES +
                    GPU_3D_RESPONSE_REGION_BYTES;
    if (gpu.max_frame_bytes <= reserved) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D frame budget failed",
                 gpu.max_frame_bytes);
        return -1;
    }
    gpu.max_frame_bytes -= reserved;
    return 0;
}

static int virtio_create_3d_context(void) {
    if (!gpu.virgl_enabled) return 0;
    virtio_query_capsets();
    virtio_query_capset_blob();
    virtio_query_capset2_blob();
    gpu_ctx_create_t request = {0};
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    request.header.type = GPU_CMD_CTX_CREATE;
    request.header.context_id = GPU_CONTEXT_ID;
    request.nlen = 0U;
    request.context_init = 0U;
    if (virtio_command(&request, sizeof(request), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D context create failed",
                 response.type);
        return -1;
    }
    gpu.context_id = GPU_CONTEXT_ID;
    gpu.context_created = 1U;
    gpu_resource_create_3d_t create3d = {0};
    create3d.header.type = GPU_CMD_RESOURCE_CREATE_3D;
    create3d.resource_id = GPU_3D_RESOURCE_ID;
    create3d.target = GPU_VIRGL_TARGET_2D;
    create3d.format = GPU_VIRGL_FORMAT_B8G8R8A8_UNORM;
    create3d.bind = GPU_VIRGL_BIND_RENDER_TARGET;
    create3d.width = GPU_3D_RESOURCE_WIDTH;
    create3d.height = GPU_3D_RESOURCE_HEIGHT;
    create3d.depth = 1U;
    create3d.array_size = 1U;
    create3d.last_level = 0U;
    create3d.nr_samples = 0U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&create3d, sizeof(create3d), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D resource create failed",
                 response.type);
        return -1;
    }
    gpu_resource_attach_backing_t attach = {0};
    attach.header.type = GPU_CMD_RESOURCE_ATTACH_BACKING;
    attach.resource_id = GPU_3D_RESOURCE_ID;
    attach.entries = 1U;
    attach.address = gpu.test3d_region.iova;
    attach.length = GPU_3D_RESOURCE_BYTES;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&attach, sizeof(attach), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D backing attach failed",
                 response.type);
        return -1;
    }
    gpu_submit_3d_nop_t submit = {0};
    submit.header.type = GPU_CMD_SUBMIT_3D;
    submit.header.context_id = GPU_CONTEXT_ID;
    submit.size = 4U;
    submit.payload = 0U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&submit, sizeof(submit), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D submit failed",
                 response.type);
        return -1;
    }
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D virgl submit ready",
             GPU_CONTEXT_ID);
    gpu_ctx_resource_t ctx_attach = {0};
    ctx_attach.header.type = GPU_CMD_CTX_ATTACH_RESOURCE;
    ctx_attach.header.context_id = GPU_CONTEXT_ID;
    ctx_attach.resource_id = GPU_3D_RESOURCE_ID;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&ctx_attach, sizeof(ctx_attach), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D context attach failed",
                 response.type);
        return -1;
    }
    return 0;
}

static int virtio_test_3d_extended_command(void) {
    u32 stream_bytes = 2048U;
    u32 command_length = (u32)sizeof(gpu_ctrl_header_t) + 8U + stream_bytes;
    u8 *buffer = (u8 *)gpu.command3d_region.cpu_address;
    if (!buffer || command_length <= 2048U) return -1;
    for (u32 i = 0; i < command_length; ++i) buffer[i] = 0U;
    gpu_submit_3d_nop_t *submit = (gpu_submit_3d_nop_t *)buffer;
    submit->header.type = GPU_CMD_SUBMIT_3D;
    submit->header.context_id = GPU_CONTEXT_ID;
    submit->size = stream_bytes;
    submit->padding = 0U;
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command_ext(buffer, command_length, &response,
                           sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D extended command failed",
                 response.type);
        return -1;
    }
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D extended command bytes",
             command_length);
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D extended command PASS", 0U);
    return 0;
}

static int virtio_test_3d_clear(void) {
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    gpu_submit_3d_clear_t clear_submit = {0};
    u32 *stream = clear_submit.payload;
    clear_submit.header.type = GPU_CMD_SUBMIT_3D;
    clear_submit.header.context_id = GPU_CONTEXT_ID;
    clear_submit.size = 19U * 4U;
    stream[0] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CREATE_OBJECT,
                               GPU_VIRGL_OBJECT_SURFACE,
                               GPU_VIRGL_OBJ_SURFACE_SIZE);
    stream[1] = GPU_VIRGL_SURFACE_HANDLE;
    stream[2] = GPU_3D_RESOURCE_ID;
    stream[3] = GPU_VIRGL_FORMAT_B8G8R8A8_UNORM;
    stream[4] = 0U;
    stream[5] = 0U;
    stream[6] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_FRAMEBUFFER_STATE,
                               0U, GPU_VIRGL_SET_FRAMEBUFFER_SIZE);
    stream[7] = 1U;
    stream[8] = 0U;
    stream[9] = GPU_VIRGL_SURFACE_HANDLE;
    stream[10] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CLEAR, 0U,
                                GPU_VIRGL_CLEAR_SIZE);
    stream[11] = GPU_VIRGL_CLEAR_COLOR0;
    stream[12] = 0x3f800000U;
    stream[13] = 0U;
    stream[14] = 0U;
    stream[15] = 0x3f800000U;
    stream[16] = 0U;
    stream[17] = 0U;
    stream[18] = 0U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&clear_submit, sizeof(clear_submit), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D clear submit failed",
                 response.type);
        return -1;
    }
    gpu_transfer_host_3d_t readback = {0};
    readback.header.type = GPU_CMD_TRANSFER_FROM_HOST_3D;
    readback.box = (gpu_box_t){.x = 0, .y = 0, .z = 0,
                               .w = GPU_3D_RESOURCE_WIDTH,
                               .h = GPU_3D_RESOURCE_HEIGHT, .d = 1U};
    readback.resource_id = GPU_3D_RESOURCE_ID;
    readback.stride = GPU_3D_RESOURCE_WIDTH * 4U;
    readback.layer_stride = GPU_3D_RESOURCE_BYTES;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&readback, sizeof(readback), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA ||
        gpu_dma_sync_range(gpu.test3d_region.cpu_address,
                           GPU_3D_RESOURCE_BYTES, DMA_SYNC_FOR_CPU) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D readback failed",
                 response.type);
        return -1;
    }
    u32 pixel = *(volatile u32 *)gpu.test3d_region.cpu_address;
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D clear pixel", pixel);
    if (pixel != 0xFFFF0000U) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D clear red verify failed",
                 pixel);
        return -1;
    }
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D clear red verify passed",
             0xFFFF0000U);
    gpu_submit_3d_clear_short_t clear_blue = {0};
    clear_blue.header.type = GPU_CMD_SUBMIT_3D;
    clear_blue.header.context_id = GPU_CONTEXT_ID;
    clear_blue.size = 9U * 4U;
    u32 *blue_stream = clear_blue.payload;
    blue_stream[0] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CLEAR, 0U,
                                    GPU_VIRGL_CLEAR_SIZE);
    blue_stream[1] = GPU_VIRGL_CLEAR_COLOR0;
    blue_stream[2] = 0U;
    blue_stream[3] = 0U;
    blue_stream[4] = 0x3f800000U;
    blue_stream[5] = 0x3f800000U;
    blue_stream[6] = 0U;
    blue_stream[7] = 0U;
    blue_stream[8] = 0U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&clear_blue, sizeof(clear_blue), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D blue clear failed",
                 response.type);
        return -1;
    }
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&readback, sizeof(readback), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA ||
        gpu_dma_sync_range(gpu.test3d_region.cpu_address,
                           GPU_3D_RESOURCE_BYTES, DMA_SYNC_FOR_CPU) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D blue readback failed",
                 response.type);
        return -1;
    }
    pixel = *(volatile u32 *)gpu.test3d_region.cpu_address;
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D blue pixel", pixel);
    if (pixel != 0xFF0000FFU) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D blue verify failed",
                 pixel);
        return -1;
    }
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D blue verify passed",
             0xFF0000FFU);
    return 0;
}

static int virtio_test_3d_upload(void) {
    volatile u32 *pixels = (volatile u32 *)gpu.test3d_region.cpu_address;
    u32 pattern_count = GPU_3D_RESOURCE_BYTES / 4U;
    for (u32 i = 0; i < pattern_count; ++i)
        pixels[i] = 0xA5A50000U + i;
    if (gpu_dma_sync_range(gpu.test3d_region.cpu_address,
                           GPU_3D_RESOURCE_BYTES, DMA_SYNC_FOR_DEVICE) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D upload sync failed", 0U);
        return -1;
    }
    gpu_transfer_host_3d_t upload = {0};
    upload.header.type = GPU_CMD_TRANSFER_TO_HOST_3D;
    upload.box = (gpu_box_t){.x = 0, .y = 0, .z = 0,
                             .w = GPU_3D_RESOURCE_WIDTH,
                             .h = GPU_3D_RESOURCE_HEIGHT, .d = 1U};
    upload.resource_id = GPU_3D_RESOURCE_ID;
    upload.stride = GPU_3D_RESOURCE_WIDTH * 4U;
    upload.layer_stride = GPU_3D_RESOURCE_BYTES;
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&upload, sizeof(upload), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D upload failed",
                 response.type);
        return -1;
    }
    gpu_transfer_host_3d_t readback = {0};
    readback.header.type = GPU_CMD_TRANSFER_FROM_HOST_3D;
    readback.box = (gpu_box_t){.x = 0, .y = 0, .z = 0,
                               .w = GPU_3D_RESOURCE_WIDTH,
                               .h = GPU_3D_RESOURCE_HEIGHT, .d = 1U};
    readback.resource_id = GPU_3D_RESOURCE_ID;
    readback.stride = GPU_3D_RESOURCE_WIDTH * 4U;
    readback.layer_stride = GPU_3D_RESOURCE_BYTES;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&readback, sizeof(readback), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA ||
        gpu_dma_sync_range(gpu.test3d_region.cpu_address,
                           GPU_3D_RESOURCE_BYTES, DMA_SYNC_FOR_CPU) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D upload readback failed",
                 response.type);
        return -1;
    }
    if (pixels[0] != 0xA5A50000U ||
        pixels[pattern_count - 1U] != 0xA5A50000U + pattern_count - 1U) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D upload verify failed",
                 pixels[0]);
        return -1;
    }
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D upload verify passed",
             pixels[pattern_count - 1U]);
    return 0;
}

static int virtio_create_test_3d_dest(void) {
    gpu_resource_create_3d_t create3d = {0};
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    create3d.header.type = GPU_CMD_RESOURCE_CREATE_3D;
    create3d.resource_id = GPU_3D_DEST_RESOURCE_ID;
    create3d.target = GPU_VIRGL_TARGET_2D;
    create3d.format = GPU_VIRGL_FORMAT_B8G8R8A8_UNORM;
    create3d.bind = GPU_VIRGL_BIND_RENDER_TARGET;
    create3d.width = GPU_3D_RESOURCE_WIDTH;
    create3d.height = GPU_3D_RESOURCE_HEIGHT;
    create3d.depth = 1U;
    create3d.array_size = 1U;
    if (virtio_command(&create3d, sizeof(create3d), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D dest create failed",
                 response.type);
        return -1;
    }
    gpu_resource_attach_backing_t attach = {0};
    attach.header.type = GPU_CMD_RESOURCE_ATTACH_BACKING;
    attach.resource_id = GPU_3D_DEST_RESOURCE_ID;
    attach.entries = 1U;
    attach.address = gpu.test3d_region2.iova;
    attach.length = GPU_3D_RESOURCE_BYTES;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&attach, sizeof(attach), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D dest attach failed",
                 response.type);
        return -1;
    }
    gpu_ctx_resource_t ctx_attach = {0};
    ctx_attach.header.type = GPU_CMD_CTX_ATTACH_RESOURCE;
    ctx_attach.header.context_id = GPU_CONTEXT_ID;
    ctx_attach.resource_id = GPU_3D_DEST_RESOURCE_ID;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&ctx_attach, sizeof(ctx_attach), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D dest ctx attach failed",
                 response.type);
        return -1;
    }
    return 0;
}

static int virtio_test_3d_blit(void) {
    if (virtio_create_test_3d_dest() != 0) return -1;
    gpu_submit_3d_blit_t blit = {0};
    u32 *stream = blit.payload;
    blit.header.type = GPU_CMD_SUBMIT_3D;
    blit.header.context_id = GPU_CONTEXT_ID;
    blit.size = 22U * 4U;
    stream[0] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_BLIT, 0U,
                               GPU_VIRGL_BLIT_SIZE);
    stream[1] = GPU_VIRGL_BLIT_MASK_RGBA;
    stream[2] = 0U;
    stream[3] = 0U;
    stream[4] = GPU_3D_DEST_RESOURCE_ID;
    stream[5] = 0U;
    stream[6] = GPU_VIRGL_FORMAT_B8G8R8A8_UNORM;
    stream[7] = 0U;
    stream[8] = 0U;
    stream[9] = 0U;
    stream[10] = GPU_3D_RESOURCE_WIDTH;
    stream[11] = GPU_3D_RESOURCE_HEIGHT;
    stream[12] = 1U;
    stream[13] = GPU_3D_RESOURCE_ID;
    stream[14] = 0U;
    stream[15] = GPU_VIRGL_FORMAT_B8G8R8A8_UNORM;
    stream[16] = 0U;
    stream[17] = 0U;
    stream[18] = 0U;
    stream[19] = GPU_3D_RESOURCE_WIDTH;
    stream[20] = GPU_3D_RESOURCE_HEIGHT;
    stream[21] = 1U;
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&blit, sizeof(blit), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D blit submit failed",
                 response.type);
        return -1;
    }
    gpu_transfer_host_3d_t readback = {0};
    readback.header.type = GPU_CMD_TRANSFER_FROM_HOST_3D;
    readback.box = (gpu_box_t){.x = 0, .y = 0, .z = 0,
                               .w = GPU_3D_RESOURCE_WIDTH,
                               .h = GPU_3D_RESOURCE_HEIGHT, .d = 1U};
    readback.resource_id = GPU_3D_DEST_RESOURCE_ID;
    readback.stride = GPU_3D_RESOURCE_WIDTH * 4U;
    readback.layer_stride = GPU_3D_RESOURCE_BYTES;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&readback, sizeof(readback), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA ||
        gpu_dma_sync_range(gpu.test3d_region2.cpu_address,
                           GPU_3D_RESOURCE_BYTES, DMA_SYNC_FOR_CPU) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D blit readback failed",
                 response.type);
        return -1;
    }
    volatile u32 *pixels = (volatile u32 *)gpu.test3d_region2.cpu_address;
    u32 pattern_count = GPU_3D_RESOURCE_BYTES / 4U;
    if (pixels[0] != 0xA5A50000U ||
        pixels[pattern_count - 1U] != 0xA5A50000U + pattern_count - 1U) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D blit verify failed",
                 pixels[0]);
        return -1;
    }
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D blit verify passed",
             pixels[pattern_count - 1U]);
    return 0;
}

static const char gpu_3d_vertex_shader[] =
    "VERT\n"
    "DCL IN[0]\n"
    "DCL IN[1]\n"
    "DCL OUT[0], POSITION\n"
    "DCL OUT[1], GENERIC[0]\n"
    "DCL CONST[1][0]\n"
    "  0: MUL OUT[0], IN[0], CONST[1][0]\n"
    "  1: MOV OUT[1], IN[1]\n"
    "  2: END\n";

static const char gpu_3d_fragment_shader[] =
    "FRAG\n"
    "DCL IN[0], GENERIC[0], PERSPECTIVE\n"
    "DCL OUT[0], COLOR\n"
    "DCL SAMP[0]\n"
    "DCL SAMP[1]\n"
    "DCL SVIEW[0], 2D, FLOAT\n"
    "DCL SVIEW[1], 2D, FLOAT\n"
    "DCL CONST[1][0]\n"
    "DCL TEMP[0..2]\n"
    "  0: TEX TEMP[0], IN[0], SAMP[0], 2D\n"
    "  1: TEX TEMP[1], IN[0], SAMP[1], 2D\n"
    "  2: ADD TEMP[2], TEMP[0], TEMP[1]\n"
    "  3: MUL OUT[0], TEMP[2], CONST[1][0]\n"
    "  4: END\n";

static int virtio_submit_test_3d_shader(u32 handle, u32 stage,
                                        const char *text, u32 text_len) {
    if (text_len > 320U) return -1;
    gpu_submit_3d_shader_t submit = {0};
    u32 string_dwords = (text_len + 3U) / 4U;
    u32 *stream = submit.payload;
    submit.header.type = GPU_CMD_SUBMIT_3D;
    submit.header.context_id = GPU_CONTEXT_ID;
    submit.size = (9U + string_dwords) * 4U;
    stream[0] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CREATE_OBJECT,
                               GPU_VIRGL_OBJECT_SHADER,
                               GPU_VIRGL_OBJ_SHADER_HDR_SIZE + string_dwords);
    stream[1] = handle;
    stream[2] = stage;
    stream[3] = text_len;
    stream[4] = GPU_VIRGL_SHADER_NUM_TOKENS;
    stream[5] = 0U;
    u8 *text_bytes = (u8 *)&stream[6];
    for (u32 i = 0; i < text_len; ++i)
        text_bytes[i] = (u8)text[i];
    u32 bind = 6U + string_dwords;
    stream[bind] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_BIND_SHADER, 0U, 2U);
    stream[bind + 1U] = handle;
    stream[bind + 2U] = stage;
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&submit, sizeof(submit), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D shader submit failed",
                 response.type);
        return -1;
    }
    return 0;
}

static int virtio_test_3d_shaders(void) {
    if (virtio_submit_test_3d_shader(
            GPU_VIRGL_VERTEX_SHADER_HANDLE, GPU_VIRGL_SHADER_VERTEX,
            gpu_3d_vertex_shader, (u32)sizeof(gpu_3d_vertex_shader)) != 0)
        return -1;
    if (virtio_submit_test_3d_shader(
            GPU_VIRGL_FRAGMENT_SHADER_HANDLE, GPU_VIRGL_SHADER_FRAGMENT,
            gpu_3d_fragment_shader, (u32)sizeof(gpu_3d_fragment_shader)) != 0)
        return -1;
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D shaders bound",
             ((u64)GPU_VIRGL_VERTEX_SHADER_HANDLE << 32) |
             GPU_VIRGL_FRAGMENT_SHADER_HANDLE);
    return 0;
}

static int virtio_test_3d_draw(void) {
    gpu_resource_create_3d_t vertex_create = {0};
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    vertex_create.header.type = GPU_CMD_RESOURCE_CREATE_3D;
    vertex_create.resource_id = GPU_3D_VERTEX_RESOURCE_ID;
    vertex_create.target = 0U; /* PIPE_BUFFER */
    vertex_create.format = GPU_VIRGL_FORMAT_R8_UNORM;
    vertex_create.bind = GPU_VIRGL_BIND_VERTEX_BUFFER;
    vertex_create.width = 96U;
    vertex_create.height = 1U;
    vertex_create.depth = 1U;
    vertex_create.array_size = 1U;
    if (virtio_command(&vertex_create, sizeof(vertex_create), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D vertex buffer create failed",
                 response.type);
        return -1;
    }
    gpu_resource_attach_backing_t attach = {0};
    attach.header.type = GPU_CMD_RESOURCE_ATTACH_BACKING;
    attach.resource_id = GPU_3D_VERTEX_RESOURCE_ID;
    attach.entries = 1U;
    attach.address = gpu.test3d_vertex_region.iova;
    attach.length = 96U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&attach, sizeof(attach), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D vertex attach failed",
                 response.type);
        return -1;
    }
    gpu_ctx_resource_t ctx_attach = {0};
    ctx_attach.header.type = GPU_CMD_CTX_ATTACH_RESOURCE;
    ctx_attach.header.context_id = GPU_CONTEXT_ID;
    ctx_attach.resource_id = GPU_3D_VERTEX_RESOURCE_ID;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&ctx_attach, sizeof(ctx_attach), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D vertex ctx attach failed",
                 response.type);
        return -1;
    }
    volatile u32 *vertices = (volatile u32 *)gpu.test3d_vertex_region.cpu_address;
    const u32 vertex_data[24] = {
        0xbf800000U, 0xbf800000U, 0x00000000U, 0x3f800000U,
        0x00000000U, 0x00000000U, 0x00000000U, 0x00000000U,
        0x40400000U, 0xbf800000U, 0x00000000U, 0x3f800000U,
        0x3ffc0fc1U, 0x00000000U, 0x00000000U, 0x00000000U,
        0xbf800000U, 0x40400000U, 0x00000000U, 0x3f800000U,
        0x00000000U, 0x40000000U, 0x00000000U, 0x00000000U,
    };
    for (u32 i = 0; i < 24U; ++i) vertices[i] = vertex_data[i];
    if (gpu_dma_sync_range(gpu.test3d_vertex_region.cpu_address, 96U,
                           DMA_SYNC_FOR_DEVICE) != 0) return -1;
    gpu_transfer_host_3d_t upload = {0};
    upload.header.type = GPU_CMD_TRANSFER_TO_HOST_3D;
    upload.box = (gpu_box_t){.x = 0, .y = 0, .z = 0, .w = 96U,
                             .h = 1U, .d = 1U};
    upload.resource_id = GPU_3D_VERTEX_RESOURCE_ID;
    upload.stride = 96U;
    upload.layer_stride = 96U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&upload, sizeof(upload), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D vertex upload failed",
                 response.type);
        return -1;
    }
    gpu_resource_create_3d_t index_create = {0};
    index_create.header.type = GPU_CMD_RESOURCE_CREATE_3D;
    index_create.resource_id = GPU_3D_INDEX_RESOURCE_ID;
    index_create.target = 0U;
    index_create.format = GPU_VIRGL_FORMAT_R8_UNORM;
    index_create.bind = GPU_VIRGL_BIND_INDEX_BUFFER;
    index_create.width = 12U;
    index_create.height = 1U;
    index_create.depth = 1U;
    index_create.array_size = 1U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&index_create, sizeof(index_create), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D index buffer create failed",
                 response.type);
        return -1;
    }
    gpu_resource_attach_backing_t index_attach = {0};
    index_attach.header.type = GPU_CMD_RESOURCE_ATTACH_BACKING;
    index_attach.resource_id = GPU_3D_INDEX_RESOURCE_ID;
    index_attach.entries = 1U;
    index_attach.address = gpu.test3d_index_region.iova;
    index_attach.length = 12U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&index_attach, sizeof(index_attach), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D index attach failed",
                 response.type);
        return -1;
    }
    gpu_ctx_resource_t index_ctx = {0};
    index_ctx.header.type = GPU_CMD_CTX_ATTACH_RESOURCE;
    index_ctx.header.context_id = GPU_CONTEXT_ID;
    index_ctx.resource_id = GPU_3D_INDEX_RESOURCE_ID;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&index_ctx, sizeof(index_ctx), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D index ctx attach failed",
                 response.type);
        return -1;
    }
    volatile u32 *indices = (volatile u32 *)gpu.test3d_index_region.cpu_address;
    indices[0] = 0U;
    indices[1] = 1U;
    indices[2] = 2U;
    if (gpu_dma_sync_range(gpu.test3d_index_region.cpu_address, 12U,
                           DMA_SYNC_FOR_DEVICE) != 0) return -1;
    gpu_transfer_host_3d_t index_upload = {0};
    index_upload.header.type = GPU_CMD_TRANSFER_TO_HOST_3D;
    index_upload.box = (gpu_box_t){.x = 0, .y = 0, .z = 0, .w = 12U,
                                   .h = 1U, .d = 1U};
    index_upload.resource_id = GPU_3D_INDEX_RESOURCE_ID;
    index_upload.stride = 12U;
    index_upload.layer_stride = 12U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&index_upload, sizeof(index_upload), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D index upload failed",
                 response.type);
        return -1;
    }
    gpu_resource_create_3d_t texture_create = {0};
    texture_create.header.type = GPU_CMD_RESOURCE_CREATE_3D;
    texture_create.resource_id = GPU_3D_TEXTURE_RESOURCE_ID;
    texture_create.target = GPU_VIRGL_TARGET_2D;
    texture_create.format = GPU_VIRGL_FORMAT_B8G8R8A8_UNORM;
    texture_create.bind = GPU_VIRGL_BIND_SAMPLER_VIEW;
    texture_create.width = GPU_3D_TEXTURE_WIDTH;
    texture_create.height = GPU_3D_TEXTURE_HEIGHT;
    texture_create.depth = 1U;
    texture_create.array_size = 1U;
    texture_create.last_level = 1U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&texture_create, sizeof(texture_create), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D texture create failed",
                 response.type);
        return -1;
    }
    gpu_resource_attach_backing_t texture_attach = {0};
    texture_attach.header.type = GPU_CMD_RESOURCE_ATTACH_BACKING;
    texture_attach.resource_id = GPU_3D_TEXTURE_RESOURCE_ID;
    texture_attach.entries = 1U;
    texture_attach.address = gpu.test3d_texture_region.iova;
    texture_attach.length = GPU_3D_TEXTURE_TOTAL_BYTES;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&texture_attach, sizeof(texture_attach), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D texture attach failed",
                 response.type);
        return -1;
    }
    gpu_ctx_resource_t texture_ctx = {0};
    texture_ctx.header.type = GPU_CMD_CTX_ATTACH_RESOURCE;
    texture_ctx.header.context_id = GPU_CONTEXT_ID;
    texture_ctx.resource_id = GPU_3D_TEXTURE_RESOURCE_ID;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&texture_ctx, sizeof(texture_ctx), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D texture ctx attach failed",
                 response.type);
        return -1;
    }
    volatile u32 *tex_pixels = (volatile u32 *)gpu.test3d_texture_region.cpu_address;
    for (u32 y = 0; y < GPU_3D_TEXTURE_HEIGHT; ++y) {
        for (u32 x = 0; x < GPU_3D_TEXTURE_WIDTH; ++x) {
            tex_pixels[y * GPU_3D_TEXTURE_WIDTH + x] =
                x < GPU_3D_TEXTURE_WIDTH / 2U ? 0xFFFF0000U : 0xFF0000FFU;
        }
    }
    volatile u32 *mip1_pixels =
        (volatile u32 *)(gpu.test3d_texture_region.cpu_address +
                         GPU_3D_TEXTURE_LEVEL0_BYTES);
    for (u32 i = 0; i < GPU_3D_RESOURCE_BYTES / 4U; ++i)
        mip1_pixels[i] = 0xFF00FF00U;
    if (gpu_dma_sync_range(gpu.test3d_texture_region.cpu_address,
                           GPU_3D_TEXTURE_TOTAL_BYTES,
                           DMA_SYNC_FOR_DEVICE) != 0)
        return -1;
    gpu_transfer_host_3d_t texture_upload = {0};
    texture_upload.header.type = GPU_CMD_TRANSFER_TO_HOST_3D;
    texture_upload.box = (gpu_box_t){.x = 0, .y = 0, .z = 0,
                                     .w = GPU_3D_TEXTURE_WIDTH,
                                     .h = GPU_3D_TEXTURE_HEIGHT, .d = 1U};
    texture_upload.resource_id = GPU_3D_TEXTURE_RESOURCE_ID;
    texture_upload.stride = GPU_3D_TEXTURE_WIDTH * 4U;
    texture_upload.layer_stride = GPU_3D_TEXTURE_LEVEL0_BYTES;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&texture_upload, sizeof(texture_upload), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D texture upload failed",
                 response.type);
        return -1;
    }
    gpu_transfer_host_3d_t texture_upload_mip1 = {0};
    texture_upload_mip1.header.type = GPU_CMD_TRANSFER_TO_HOST_3D;
    texture_upload_mip1.box = (gpu_box_t){.x = 0, .y = 0, .z = 0,
                                          .w = GPU_3D_RESOURCE_WIDTH,
                                          .h = GPU_3D_RESOURCE_HEIGHT, .d = 1U};
    texture_upload_mip1.offset = GPU_3D_TEXTURE_LEVEL0_BYTES;
    texture_upload_mip1.resource_id = GPU_3D_TEXTURE_RESOURCE_ID;
    texture_upload_mip1.level = 1U;
    texture_upload_mip1.stride = GPU_3D_RESOURCE_WIDTH * 4U;
    texture_upload_mip1.layer_stride = GPU_3D_TEXTURE_LEVEL1_BYTES;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&texture_upload_mip1, sizeof(texture_upload_mip1),
                       &response, sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D texture mip1 upload failed",
                 response.type);
        return -1;
    }
    gpu_resource_create_3d_t texture2_create = {0};
    texture2_create.header.type = GPU_CMD_RESOURCE_CREATE_3D;
    texture2_create.resource_id = GPU_3D_TEXTURE2_RESOURCE_ID;
    texture2_create.target = GPU_VIRGL_TARGET_2D;
    texture2_create.format = GPU_VIRGL_FORMAT_R8G8B8A8_UNORM;
    texture2_create.bind = GPU_VIRGL_BIND_SAMPLER_VIEW;
    texture2_create.width = GPU_3D_RESOURCE_WIDTH;
    texture2_create.height = GPU_3D_RESOURCE_HEIGHT;
    texture2_create.depth = 1U;
    texture2_create.array_size = 1U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&texture2_create, sizeof(texture2_create), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D texture2 create failed",
                 response.type);
        return -1;
    }
    gpu_resource_attach_backing_t texture2_attach = {0};
    texture2_attach.header.type = GPU_CMD_RESOURCE_ATTACH_BACKING;
    texture2_attach.resource_id = GPU_3D_TEXTURE2_RESOURCE_ID;
    texture2_attach.entries = 1U;
    texture2_attach.address = gpu.test3d_texture2_region.iova;
    texture2_attach.length = GPU_3D_RESOURCE_BYTES;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&texture2_attach, sizeof(texture2_attach), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D texture2 attach failed",
                 response.type);
        return -1;
    }
    gpu_ctx_resource_t texture2_ctx = {0};
    texture2_ctx.header.type = GPU_CMD_CTX_ATTACH_RESOURCE;
    texture2_ctx.header.context_id = GPU_CONTEXT_ID;
    texture2_ctx.resource_id = GPU_3D_TEXTURE2_RESOURCE_ID;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&texture2_ctx, sizeof(texture2_ctx), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D texture2 ctx attach failed",
                 response.type);
        return -1;
    }
    volatile u32 *tex2_pixels =
        (volatile u32 *)gpu.test3d_texture2_region.cpu_address;
    for (u32 i = 0; i < GPU_3D_RESOURCE_BYTES / 4U; ++i)
        tex2_pixels[i] = 0xFF0080FFU;
    if (gpu_dma_sync_range(gpu.test3d_texture2_region.cpu_address,
                           GPU_3D_RESOURCE_BYTES, DMA_SYNC_FOR_DEVICE) != 0)
        return -1;
    gpu_transfer_host_3d_t texture2_upload = {0};
    texture2_upload.header.type = GPU_CMD_TRANSFER_TO_HOST_3D;
    texture2_upload.box = (gpu_box_t){.x = 0, .y = 0, .z = 0,
                                      .w = GPU_3D_RESOURCE_WIDTH,
                                      .h = GPU_3D_RESOURCE_HEIGHT, .d = 1U};
    texture2_upload.resource_id = GPU_3D_TEXTURE2_RESOURCE_ID;
    texture2_upload.stride = GPU_3D_RESOURCE_WIDTH * 4U;
    texture2_upload.layer_stride = GPU_3D_RESOURCE_BYTES;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&texture2_upload, sizeof(texture2_upload), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D texture2 upload failed",
                 response.type);
        return -1;
    }
    gpu_resource_create_3d_t uniform_create = {0};
    uniform_create.header.type = GPU_CMD_RESOURCE_CREATE_3D;
    uniform_create.resource_id = GPU_3D_UNIFORM_RESOURCE_ID;
    uniform_create.target = 0U;
    uniform_create.format = GPU_VIRGL_FORMAT_R8_UNORM;
    uniform_create.bind = GPU_VIRGL_BIND_CONSTANT_BUFFER;
    uniform_create.width = 16U;
    uniform_create.height = 1U;
    uniform_create.depth = 1U;
    uniform_create.array_size = 1U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&uniform_create, sizeof(uniform_create), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D uniform create failed",
                 response.type);
        return -1;
    }
    gpu_resource_attach_backing_t uniform_attach = {0};
    uniform_attach.header.type = GPU_CMD_RESOURCE_ATTACH_BACKING;
    uniform_attach.resource_id = GPU_3D_UNIFORM_RESOURCE_ID;
    uniform_attach.entries = 1U;
    uniform_attach.address = gpu.test3d_uniform_region.iova;
    uniform_attach.length = 16U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&uniform_attach, sizeof(uniform_attach), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D uniform attach failed",
                 response.type);
        return -1;
    }
    gpu_ctx_resource_t uniform_ctx = {0};
    uniform_ctx.header.type = GPU_CMD_CTX_ATTACH_RESOURCE;
    uniform_ctx.header.context_id = GPU_CONTEXT_ID;
    uniform_ctx.resource_id = GPU_3D_UNIFORM_RESOURCE_ID;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&uniform_ctx, sizeof(uniform_ctx), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D uniform ctx attach failed",
                 response.type);
        return -1;
    }
    volatile u32 *uniform = (volatile u32 *)gpu.test3d_uniform_region.cpu_address;
    uniform[0] = 0x3f000000U;
    uniform[1] = 0x3f000000U;
    uniform[2] = 0x3f000000U;
    uniform[3] = 0x3f800000U;
    if (gpu_dma_sync_range(gpu.test3d_uniform_region.cpu_address, 16U,
                           DMA_SYNC_FOR_DEVICE) != 0) return -1;
    gpu_transfer_host_3d_t uniform_upload = {0};
    uniform_upload.header.type = GPU_CMD_TRANSFER_TO_HOST_3D;
    uniform_upload.box = (gpu_box_t){.x = 0, .y = 0, .z = 0, .w = 16U,
                                     .h = 1U, .d = 1U};
    uniform_upload.resource_id = GPU_3D_UNIFORM_RESOURCE_ID;
    uniform_upload.stride = 16U;
    uniform_upload.layer_stride = 16U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&uniform_upload, sizeof(uniform_upload), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D uniform upload failed",
                 response.type);
        return -1;
    }
    gpu_submit_3d_draw_t draw = {0};
    u32 *stream = draw.payload;
    u32 pos = 0U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CREATE_OBJECT,
                                   GPU_VIRGL_OBJECT_RASTERIZER,
                                   GPU_VIRGL_OBJ_RASTERIZER_SIZE);
    stream[pos++] = GPU_VIRGL_RASTERIZER_HANDLE;
    stream[pos++] = GPU_VIRGL_RS_S0_DEFAULT;
    stream[pos++] = 0x3f800000U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0x3f800000U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_BIND_OBJECT,
                                   GPU_VIRGL_OBJECT_RASTERIZER, 1U);
    stream[pos++] = GPU_VIRGL_RASTERIZER_HANDLE;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CREATE_OBJECT,
                                   GPU_VIRGL_OBJECT_DSA,
                                   GPU_VIRGL_OBJ_DSA_SIZE);
    stream[pos++] = GPU_VIRGL_DSA_HANDLE;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_BIND_OBJECT,
                                   GPU_VIRGL_OBJECT_DSA, 1U);
    stream[pos++] = GPU_VIRGL_DSA_HANDLE;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CREATE_OBJECT,
                                   GPU_VIRGL_OBJECT_BLEND,
                                   GPU_VIRGL_OBJ_BLEND_SIZE);
    stream[pos++] = GPU_VIRGL_BLEND_HANDLE;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0x7E102E71U;
    for (u32 i = 1U; i < 8U; ++i)
        stream[pos++] = GPU_VIRGL_BLEND_COLORMASK_RGBA;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_BIND_OBJECT,
                                   GPU_VIRGL_OBJECT_BLEND, 1U);
    stream[pos++] = GPU_VIRGL_BLEND_HANDLE;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_BLEND_COLOR, 0U,
                                   GPU_VIRGL_SET_BLEND_COLOR_SIZE);
    stream[pos++] = 0x3e800000U;
    stream[pos++] = 0x3f000000U;
    stream[pos++] = 0x3f400000U;
    stream[pos++] = 0x3f000000U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CREATE_OBJECT,
                                   GPU_VIRGL_OBJECT_SAMPLER_VIEW,
                                   GPU_VIRGL_OBJ_SAMPLER_VIEW_SIZE);
    stream[pos++] = GPU_VIRGL_SAMPLER_VIEW_HANDLE;
    stream[pos++] = GPU_3D_TEXTURE_RESOURCE_ID;
    stream[pos++] = GPU_VIRGL_FORMAT_B8G8R8A8_UNORM;
    stream[pos++] = 0U;
    stream[pos++] = 0U | (1U << 8U);
    stream[pos++] = GPU_VIRGL_SAMPLER_VIEW_SWIZZLE;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CREATE_OBJECT,
                                   GPU_VIRGL_OBJECT_SAMPLER_STATE,
                                   GPU_VIRGL_OBJ_SAMPLER_STATE_SIZE);
    stream[pos++] = GPU_VIRGL_SAMPLER_STATE_HANDLE;
    stream[pos++] = 0x2A00U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0x447A0000U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_SAMPLER_VIEWS, 0U,
                                   GPU_VIRGL_SET_SAMPLER_VIEWS_SIZE);
    stream[pos++] = 1U;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_SAMPLER_VIEW_HANDLE;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_BIND_SAMPLER_STATES, 0U,
                                   GPU_VIRGL_BIND_SAMPLER_STATES_SIZE);
    stream[pos++] = 1U;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_SAMPLER_STATE_HANDLE;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CREATE_OBJECT,
                                   GPU_VIRGL_OBJECT_SAMPLER_VIEW,
                                   GPU_VIRGL_OBJ_SAMPLER_VIEW_SIZE);
    stream[pos++] = GPU_VIRGL_SAMPLER_VIEW_HANDLE2;
    stream[pos++] = GPU_3D_TEXTURE2_RESOURCE_ID;
    stream[pos++] = GPU_VIRGL_FORMAT_B8G8R8A8_UNORM;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_SAMPLER_VIEW_SWIZZLE;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CREATE_OBJECT,
                                   GPU_VIRGL_OBJECT_SAMPLER_STATE,
                                   GPU_VIRGL_OBJ_SAMPLER_STATE_SIZE);
    stream[pos++] = GPU_VIRGL_SAMPLER_STATE_HANDLE2;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_SAMPLER_VIEWS, 0U,
                                   GPU_VIRGL_SET_SAMPLER_VIEWS_SIZE);
    stream[pos++] = 1U;
    stream[pos++] = 1U;
    stream[pos++] = GPU_VIRGL_SAMPLER_VIEW_HANDLE2;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_BIND_SAMPLER_STATES, 0U,
                                   GPU_VIRGL_BIND_SAMPLER_STATES_SIZE);
    stream[pos++] = 1U;
    stream[pos++] = 1U;
    stream[pos++] = GPU_VIRGL_SAMPLER_STATE_HANDLE2;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_UNIFORM_BUFFER, 0U,
                                   GPU_VIRGL_SET_UNIFORM_BUFFER_SIZE);
    stream[pos++] = 0U;
    stream[pos++] = 1U;
    stream[pos++] = 0U;
    stream[pos++] = 16U;
    stream[pos++] = GPU_3D_UNIFORM_RESOURCE_ID;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_UNIFORM_BUFFER, 0U,
                                   GPU_VIRGL_SET_UNIFORM_BUFFER_SIZE);
    stream[pos++] = 1U;
    stream[pos++] = 1U;
    stream[pos++] = 0U;
    stream[pos++] = 16U;
    stream[pos++] = GPU_3D_UNIFORM_RESOURCE_ID;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CREATE_OBJECT,
                                   GPU_VIRGL_OBJECT_VERTEX_ELEMENTS,
                                   GPU_VIRGL_OBJ_VERTEX_ELEMENTS_SIZE(2U));
    stream[pos++] = GPU_VIRGL_VERTEX_ELEMENTS_HANDLE;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_FORMAT_R32G32B32A32_FLOAT;
    stream[pos++] = 16U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_FORMAT_R32G32_FLOAT;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_BIND_OBJECT,
                                   GPU_VIRGL_OBJECT_VERTEX_ELEMENTS, 1U);
    stream[pos++] = GPU_VIRGL_VERTEX_ELEMENTS_HANDLE;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_VERTEX_BUFFERS, 0U,
                                   GPU_VIRGL_SET_VERTEX_BUFFERS_SIZE(1U));
    stream[pos++] = GPU_VIRGL_VERTEX_RESOURCE_STRIDE;
    stream[pos++] = 0U;
    stream[pos++] = GPU_3D_VERTEX_RESOURCE_ID;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_INDEX_BUFFER, 0U,
                                   GPU_VIRGL_SET_INDEX_BUFFER_SIZE);
    stream[pos++] = GPU_3D_INDEX_RESOURCE_ID;
    stream[pos++] = 4U;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_VIEWPORT_STATE, 0U,
                                   GPU_VIRGL_SET_VIEWPORT_SIZE);
    stream[pos++] = 0U;
    stream[pos++] = 0x41800000U;
    stream[pos++] = 0x42000000U;
    stream[pos++] = 0x3f000000U;
    stream[pos++] = 0x41800000U;
    stream[pos++] = 0x42000000U;
    stream[pos++] = 0x3f000000U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_SCISSOR_STATE, 0U,
                                   GPU_VIRGL_SET_SCISSOR_SIZE);
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 40U | (64U << 16U);
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_DRAW_VBO, 0U,
                                   GPU_VIRGL_DRAW_VBO_SIZE);
    stream[pos++] = 0U;
    stream[pos++] = 3U;
    stream[pos++] = GPU_VIRGL_TRIANGLES;
    stream[pos++] = 1U;
    stream[pos++] = 1U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0xffffffffU;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CREATE_OBJECT,
                                   GPU_VIRGL_OBJECT_RASTERIZER,
                                   GPU_VIRGL_OBJ_RASTERIZER_SIZE);
    stream[pos++] = GPU_VIRGL_RASTERIZER_CULL_HANDLE;
    stream[pos++] = GPU_VIRGL_RS_S0_DEFAULT | (2U << 8U);
    stream[pos++] = 0x3f800000U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0x3f800000U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_BIND_OBJECT,
                                   GPU_VIRGL_OBJECT_RASTERIZER, 1U);
    stream[pos++] = GPU_VIRGL_RASTERIZER_CULL_HANDLE;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_DRAW_VBO, 0U,
                                   GPU_VIRGL_DRAW_VBO_SIZE);
    stream[pos++] = 0U;
    stream[pos++] = 3U;
    stream[pos++] = GPU_VIRGL_TRIANGLES;
    stream[pos++] = 1U;
    stream[pos++] = 1U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0xffffffffU;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_CREATE_OBJECT,
                                   GPU_VIRGL_OBJECT_DSA,
                                   GPU_VIRGL_OBJ_DSA_SIZE);
    stream[pos++] = GPU_VIRGL_DSA_ALPHA_HANDLE;
    stream[pos++] = 0xF00U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0x3f800000U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_BIND_OBJECT,
                                   GPU_VIRGL_OBJECT_RASTERIZER, 1U);
    stream[pos++] = GPU_VIRGL_RASTERIZER_HANDLE;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_BIND_OBJECT,
                                   GPU_VIRGL_OBJECT_DSA, 1U);
    stream[pos++] = GPU_VIRGL_DSA_ALPHA_HANDLE;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_DRAW_VBO, 0U,
                                   GPU_VIRGL_DRAW_VBO_SIZE);
    stream[pos++] = 0U;
    stream[pos++] = 3U;
    stream[pos++] = GPU_VIRGL_TRIANGLES;
    stream[pos++] = 1U;
    stream[pos++] = 1U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0xffffffffU;
    stream[pos++] = 0U;
    draw.header.type = GPU_CMD_SUBMIT_3D;
    draw.header.context_id = GPU_CONTEXT_ID;
    draw.size = pos * 4U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&draw, sizeof(draw), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D draw submit failed",
                 response.type);
        return -1;
    }
    gpu_transfer_host_3d_t readback = {0};
    readback.header.type = GPU_CMD_TRANSFER_FROM_HOST_3D;
    readback.box = (gpu_box_t){.x = 0, .y = 0, .z = 0,
                               .w = GPU_3D_RESOURCE_WIDTH,
                               .h = GPU_3D_RESOURCE_HEIGHT, .d = 1U};
    readback.resource_id = GPU_3D_RESOURCE_ID;
    readback.stride = GPU_3D_RESOURCE_WIDTH * 4U;
    readback.layer_stride = GPU_3D_RESOURCE_BYTES;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&readback, sizeof(readback), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA ||
        gpu_dma_sync_range(gpu.test3d_region.cpu_address,
                           GPU_3D_RESOURCE_BYTES, DMA_SYNC_FOR_CPU) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D draw readback failed",
                 response.type);
        return -1;
    }
    volatile u32 *pixels = (volatile u32 *)gpu.test3d_region.cpu_address;
    u32 left = pixels[(32U * GPU_3D_RESOURCE_WIDTH) + 16U];
    u32 right = pixels[(32U * GPU_3D_RESOURCE_WIDTH) + 48U];
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D draw left pixel", left);
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D draw right pixel", right);
    u32 center = pixels[(32U * GPU_3D_RESOURCE_WIDTH) + 32U];
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D draw center pixel", center);
    u32 left_red = (left >> 16U) & 0xffU;
    u32 left_green = (left >> 8U) & 0xffU;
    u32 left_blue = left & 0xffU;
    u32 left_alpha = (left >> 24U) & 0xffU;
    if (left_alpha < 230U || left_alpha > 234U ||
        left_red < 145U || left_red > 151U ||
        left_green < 142U || left_green > 148U ||
        left_blue < 0U || left_blue > 3U ||
        center != 0xA5A50820U ||
        right != 0xA5A50830U) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D draw verify failed",
                 right);
        return -1;
    }
    u32 corner = pixels[(60U * GPU_3D_RESOURCE_WIDTH) + 60U];
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D draw corner pixel", corner);
    if (corner != 0xA5A50F3CU) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D vertex transform verify failed",
                 corner);
        return -1;
    }
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D alpha test pass passed", 0U);
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D draw verify passed", center);
    return 0;
}

static int virtio_test_3d_negative(void) {
    gpu_resource_create_3d_t invalid_create = {0};
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    invalid_create.header.type = GPU_CMD_RESOURCE_CREATE_3D;
    invalid_create.resource_id = 0U;
    invalid_create.target = GPU_VIRGL_TARGET_2D;
    invalid_create.format = GPU_VIRGL_FORMAT_B8G8R8A8_UNORM;
    invalid_create.bind = GPU_VIRGL_BIND_RENDER_TARGET;
    invalid_create.width = GPU_3D_RESOURCE_WIDTH;
    invalid_create.height = GPU_3D_RESOURCE_HEIGHT;
    invalid_create.depth = 1U;
    invalid_create.array_size = 1U;
    if (virtio_command(&invalid_create, sizeof(invalid_create), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response)) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D invalid command transport failed",
                 0U);
        return -1;
    }
    if (response.type == GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D invalid resource accepted",
                 0U);
        return -1;
    }
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D invalid resource rejected",
             response.type);
    return 0;
}

static int virtio_destroy_test_3d_objects(void) {
    gpu_submit_3d_draw_t submit = {0};
    u32 *stream = submit.payload;
    u32 pos = 0U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_VERTEX_BUFFERS, 0U, 0U);
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_INDEX_BUFFER, 0U, 1U);
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_UNIFORM_BUFFER, 0U,
                                   GPU_VIRGL_SET_UNIFORM_BUFFER_SIZE);
    stream[pos++] = 0U;
    stream[pos++] = 1U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_SET_UNIFORM_BUFFER, 0U,
                                   GPU_VIRGL_SET_UNIFORM_BUFFER_SIZE);
    stream[pos++] = 1U;
    stream[pos++] = 1U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    stream[pos++] = 0U;
    const u32 objects[12][2] = {
        {GPU_VIRGL_OBJECT_SAMPLER_VIEW, GPU_VIRGL_SAMPLER_VIEW_HANDLE2},
        {GPU_VIRGL_OBJECT_SAMPLER_STATE, GPU_VIRGL_SAMPLER_STATE_HANDLE2},
        {GPU_VIRGL_OBJECT_SAMPLER_VIEW, GPU_VIRGL_SAMPLER_VIEW_HANDLE},
        {GPU_VIRGL_OBJECT_SAMPLER_STATE, GPU_VIRGL_SAMPLER_STATE_HANDLE},
        {GPU_VIRGL_OBJECT_SHADER, GPU_VIRGL_FRAGMENT_SHADER_HANDLE},
        {GPU_VIRGL_OBJECT_SHADER, GPU_VIRGL_VERTEX_SHADER_HANDLE},
        {GPU_VIRGL_OBJECT_VERTEX_ELEMENTS, GPU_VIRGL_VERTEX_ELEMENTS_HANDLE},
        {GPU_VIRGL_OBJECT_RASTERIZER, GPU_VIRGL_RASTERIZER_HANDLE},
        {GPU_VIRGL_OBJECT_RASTERIZER, GPU_VIRGL_RASTERIZER_CULL_HANDLE},
        {GPU_VIRGL_OBJECT_DSA, GPU_VIRGL_DSA_HANDLE},
        {GPU_VIRGL_OBJECT_DSA, GPU_VIRGL_DSA_ALPHA_HANDLE},
        {GPU_VIRGL_OBJECT_BLEND, GPU_VIRGL_BLEND_HANDLE},
    };
    for (u32 i = 0; i < 12U; ++i) {
        stream[pos++] = GPU_VIRGL_CMD0(GPU_VIRGL_CCMD_DESTROY_OBJECT,
                                       objects[i][0], 1U);
        stream[pos++] = objects[i][1];
    }
    submit.header.type = GPU_CMD_SUBMIT_3D;
    submit.header.context_id = GPU_CONTEXT_ID;
    submit.size = pos * 4U;
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&submit, sizeof(submit), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D object destroy failed",
                 response.type);
        return -1;
    }
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D object cleanup passed", 12U);
    return 0;
}

static int virtio_cleanup_test_3d_resource(void) {
    if (virtio_destroy_test_3d_objects() != 0) return -1;
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D resource cleanup passed", 0U);
    return 0;
}

static int virtio_cleanup_test_3d_context(void) {
    gpu_ctrl_header_t destroy_context = {0};
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    destroy_context.type = GPU_CMD_CTX_DESTROY;
    destroy_context.context_id = GPU_CONTEXT_ID;
    if (virtio_command(&destroy_context, sizeof(destroy_context), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D context destroy failed",
                 response.type);
        return -1;
    }
    gpu.context_created = 0U;
    gpu_ctx_create_t recreate = {0};
    recreate.header.type = GPU_CMD_CTX_CREATE;
    recreate.header.context_id = GPU_CONTEXT_ID;
    recreate.nlen = 0U;
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&recreate, sizeof(recreate), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D context recreate failed",
                 response.type);
        return -1;
    }
    gpu.context_created = 1U;
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D context cleanup passed",
             GPU_CONTEXT_ID);
    return 0;
}

static int virtio_create_surface(void) {
    int created = 0;
    if (!gpu.max_frame_bytes || gpu.max_frame_bytes > UINT32_MAX ||
        driver_dma_pool_alloc(&gpu.dma, gpu.max_frame_bytes, GPU_PAGE_SIZE,
                              &gpu.frame_region) != 0)
        return -1;
    gpu.next_resource_id = GPU_RESOURCE_ID;
    if (!gpu.connected) return 0;
    if (virtio_resource_create(GPU_RESOURCE_ID, gpu.width, gpu.height,
                               (u32)gpu.frame_bytes,
                               &created) != 0) {
        virtio_discard_resource(GPU_RESOURCE_ID, created);
        return -1;
    }
    gpu.resource_created = 1U;
    gpu.backing_attached = 1U;
    gpu.current_resource_id = GPU_RESOURCE_ID;
    gpu.next_resource_id = GPU_RESOURCE_ID + 1U;
    return 0;
}

static int virtio_select_scanout(u32 resource_id, u32 width, u32 height) {
    gpu_set_scanout_t request = {
        .header.type = GPU_CMD_SET_SCANOUT,
        .rect = {.x = 0, .y = 0, .width = width, .height = height},
        .scanout_id = gpu.scanout_id,
        .resource_id = resource_id,
    };
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&request, sizeof(request), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    gpu.scanout_selected = 1;
    return 0;
}

static int virtio_disable_scanout(void) {
    if (!gpu.scanout_selected) return 0;
    gpu_set_scanout_t request = {
        .header.type = GPU_CMD_SET_SCANOUT,
        .rect = {.x = 0, .y = 0, .width = 0, .height = 0},
        .scanout_id = gpu.scanout_id,
        .resource_id = 0U,
    };
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&request, sizeof(request), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    gpu.scanout_selected = 0U;
    return 0;
}

static int virtio_transfer_and_flush(u32 resource_id, u32 width, u32 height,
                                    u32 pitch, u64 frame_bytes) {
    gpu_rect_t full = {.x = 0, .y = 0, .width = width,
                       .height = height};
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (frame_bytes > gpu.frame_region.length || pitch < width * 4U)
        return -1;
    if (gpu_dma_sync_range(gpu.frame_region.cpu_address, frame_bytes,
                           DMA_SYNC_FOR_DEVICE) != 0) {
        gpu.provider_failed = 1U;
        return -1;
    }
    if (gpu.virgl_enabled) {
        gpu_transfer_host_3d_t transfer = {
            .header.type = GPU_CMD_TRANSFER_TO_HOST_3D,
            .box = {.x = 0, .y = 0, .z = 0, .w = width, .h = height, .d = 1},
            .offset = 0,
            .resource_id = resource_id,
            .level = 0,
            .stride = pitch,
            .layer_stride = (u32)frame_bytes,
        };
        if (virtio_command(&transfer, sizeof(transfer), &response,
                           sizeof(response), &response_bytes) != 0 ||
            response_bytes < sizeof(response) ||
            response.type != GPU_RESP_OK_NODATA)
            return -1;
    } else {
        gpu_transfer_2d_t transfer = {
            .header.type = GPU_CMD_TRANSFER_TO_HOST_2D,
            .rect = full,
            .offset = 0,
            .resource_id = resource_id,
        };
        if (virtio_command(&transfer, sizeof(transfer), &response,
                           sizeof(response), &response_bytes) != 0 ||
            response_bytes < sizeof(response) ||
            response.type != GPU_RESP_OK_NODATA)
            return -1;
    }
    gpu_resource_flush_t flush = {
        .header.type = GPU_CMD_RESOURCE_FLUSH,
        .rect = full,
        .resource_id = resource_id,
    };
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&flush, sizeof(flush), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    return 0;
}

#define GPU_2D_RESOURCE_ID_MIN 2U
#define GPU_2D_RESOURCE_ID_MAX 99U

static u32 virtio_next_2d_resource_id(void) {
    u32 candidate = gpu.next_resource_id;
    if (candidate < GPU_2D_RESOURCE_ID_MIN ||
        candidate > GPU_2D_RESOURCE_ID_MAX)
        candidate = GPU_2D_RESOURCE_ID_MIN;
    if (candidate == gpu.current_resource_id) {
        ++candidate;
        if (candidate > GPU_2D_RESOURCE_ID_MAX)
            candidate = GPU_2D_RESOURCE_ID_MIN;
    }
    if (candidate == gpu.current_resource_id)
        return 0U;
    gpu.next_resource_id = candidate + 1U;
    if (gpu.next_resource_id > GPU_2D_RESOURCE_ID_MAX)
        gpu.next_resource_id = GPU_2D_RESOURCE_ID_MIN;
    return candidate;
}

static int virtio_set_mode(u32 mode_index) {
    if (mode_index >= gpu.mode_count)
        return -1;
    const gpu_mode_t *mode = &gpu.modes[mode_index];
    u32 width = mode->width;
    u32 height = mode->height;
    u64 frame_bytes = (u64)width * height * 4U;
    if (!width || !height || frame_bytes > gpu.max_frame_bytes ||
        frame_bytes > gpu.frame_region.length)
        return -1;
    if (gpu.current_resource_id && width == gpu.width && height == gpu.height) {
        gpu.current_mode_index = mode_index;
        for (u32 i = 0; i < gpu.mode_count; ++i)
            gpu.modes[i].flags &= ~OS_GPU_OUTPUT_V2_MODE_FLAG_CURRENT;
        gpu.modes[mode_index].flags |= OS_GPU_OUTPUT_V2_MODE_FLAG_CURRENT;
        return 0;
    }
    if (!gpu.next_resource_id || gpu.output_generation == UINT32_MAX)
        return -1;

    u32 new_resource_id = virtio_next_2d_resource_id();
    if (!new_resource_id) return -1;
    int created = 0;
    if (virtio_resource_create(new_resource_id, width, height,
                               (u32)frame_bytes, &created) != 0) {
        virtio_discard_resource(new_resource_id, created);
        return -1;
    }
    u8 *frame = (u8 *)gpu.frame_region.cpu_address;
    for (u64 i = 0; i < frame_bytes; ++i) frame[i] = 0U;
    if (virtio_transfer_and_flush(new_resource_id, width, height,
                                 width * 4U, frame_bytes) != 0 ||
        virtio_select_scanout(new_resource_id, width, height) != 0) {
        virtio_discard_resource(new_resource_id, created);
        return -1;
    }

    u32 old_resource_id = gpu.current_resource_id;
    gpu.current_resource_id = new_resource_id;
    gpu.current_mode_index = mode_index;
    gpu.width = width;
    gpu.height = height;
    gpu.pitch = width * 4U;
    gpu.frame_bytes = frame_bytes;
    gpu.output_generation++;
    gpu.scanout_selected = 1U;
    for (u32 i = 0; i < gpu.mode_count; ++i)
        gpu.modes[i].flags &= ~OS_GPU_OUTPUT_V2_MODE_FLAG_CURRENT;
    gpu.modes[mode_index].flags |= OS_GPU_OUTPUT_V2_MODE_FLAG_CURRENT;
    if (old_resource_id && virtio_resource_unref(old_resource_id) != 0)
        gpu.provider_failed = 1U;
    return gpu.provider_failed ? -1 : 0;
}

/* The device may change its display configuration at any time. Clear the
 * event before querying so a change during the query remains pending. This
 * provider exposes the selected scanout and switches to another connected
 * scanout when the selected one disappears. */
static int virtio_refresh_display(void) {
    gpu_display_info_response_t display;
    if (!gpu.device_config) return -1;
    if (mmio_read32(gpu.device_config) & VIRTIO_GPU_EVENT_DISPLAY) {
        mmio_write32(gpu.device_config + 1U, VIRTIO_GPU_EVENT_DISPLAY);
        gpu.display_refresh_pending = 1U;
    }
    if (!gpu.display_refresh_pending) return 0;
    if (virtio_query_display(&display) != 0) return -1;
    u32 selected = UINT32_MAX;
    if (gpu.connected && gpu.scanout_id < GPU_MAX_SCANOUTS &&
        gpu_scanout_valid(&display.scanouts[gpu.scanout_id]))
        selected = gpu.scanout_id;
    if (selected == UINT32_MAX)
        for (u32 i = 0; i < GPU_MAX_SCANOUTS; ++i)
            if (gpu_scanout_valid(&display.scanouts[i])) {
                selected = i;
                break;
            }
    if (selected == UINT32_MAX && !gpu.connected) {
        gpu.display_refresh_pending = 0U;
        return 0;
    }
    if (gpu.output_generation == UINT32_MAX ||
        gpu.topology_generation == UINT64_MAX) {
        gpu.provider_failed = 1U;
        return -1;
    }
    if (selected == UINT32_MAX) {
        int cleanup_failed = 0;
        u32 old_resource_id = gpu.current_resource_id;
        if (virtio_disable_scanout() != 0) cleanup_failed = 1;
        if (old_resource_id &&
            virtio_resource_unref(old_resource_id) != 0)
            cleanup_failed = 1;
        gpu.current_resource_id = 0U;
        gpu.resource_created = 0U;
        gpu.backing_attached = 0U;
        gpu.scanout_selected = 0U;
        gpu.connected = 0U;
        gpu.mode_count = 0U;
        gpu.current_mode_index = 0U;
        gpu.display_refresh_pending = 0U;
        if (cleanup_failed) gpu.provider_failed = 1U;
        ++gpu.output_generation;
        ++gpu.topology_generation;
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: display disconnected", 0U);
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: display resource released",
                 old_resource_id);
        return cleanup_failed ? -1 : 0;
    }

    u32 old_id = gpu.scanout_id, was_connected = gpu.connected;
    u32 old_width = gpu.width, old_height = gpu.height;
    u32 old_count = gpu.mode_count, old_index = gpu.current_mode_index;
    gpu_mode_t old_modes[GPU_MAX_MODES];
    for (u32 i = 0; i < old_count; ++i) old_modes[i] = gpu.modes[i];
    u32 reported_width = display.scanouts[selected].width;
    u32 reported_height = display.scanouts[selected].height;
    int adopt_reported = !was_connected || selected != old_id ||
        reported_width != gpu.reported_width ||
        reported_height != gpu.reported_height;
    gpu.scanout_id = selected;
    if (adopt_reported) {
        gpu.width = reported_width;
        gpu.height = reported_height;
    }
    int result = virtio_read_edid_modes();
    u32 target_index = gpu.current_mode_index;
    gpu.width = old_width;
    gpu.height = old_height;
    if (result != 0) goto rollback;
    int changed = !was_connected || selected != old_id ||
        reported_width != gpu.reported_width ||
        reported_height != gpu.reported_height || old_count != gpu.mode_count;
    if (!changed)
        for (u32 i = 0; i < old_count; ++i)
            if (old_modes[i].width != gpu.modes[i].width ||
                old_modes[i].height != gpu.modes[i].height ||
                old_modes[i].flags != gpu.modes[i].flags) {
                changed = 1;
                break;
            }
    if (!changed) {
        gpu.display_refresh_pending = 0U;
        return 0;
    }
    u32 old_generation = gpu.output_generation;
    if (virtio_set_mode(target_index) != 0) goto rollback;
    if ((!was_connected || selected != old_id) &&
        old_width == gpu.width && old_height == gpu.height &&
        virtio_select_scanout(gpu.current_resource_id, gpu.width,
                              gpu.height) != 0)
        goto rollback;
    if (gpu.output_generation == old_generation) ++gpu.output_generation;
    ++gpu.topology_generation;
    gpu.connected = 1U;
    gpu.reported_width = reported_width;
    gpu.reported_height = reported_height;
    gpu.display_refresh_pending = 0U;
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: display configuration changed",
             ((u64)gpu.width << 32) | gpu.height);
    return 0;

rollback:
    gpu.scanout_id = old_id;
    gpu.width = old_width;
    gpu.height = old_height;
    gpu.mode_count = old_count;
    gpu.current_mode_index = old_index;
    for (u32 i = 0; i < old_count; ++i) gpu.modes[i] = old_modes[i];
    return -1;
}

static int gpu_present_request(ipc_msg_t *request) {
    if (!request || !gpu.connected || !gpu.current_resource_id) return -1;
    if (!gpu.first_present_logged)
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: present request entered",
                 ((u64)gpu.width << 32) | gpu.height);
    uint64_t dimensions = request->data[0];
    uint64_t metadata = request->data[2];
    uint32_t width = os_gpu_output_width(dimensions);
    uint32_t height = os_gpu_output_height(dimensions);
    uint64_t stride = request->data[1];
    if (request->label != OS_GPU_OUTPUT_PRESENT_REQUEST_LABEL ||
        request->sender_group_id == 0 || request->cap_flags != IPC_CAP_PRESENT ||
        request->cap_handle < 0 ||
        request->cap_rights != CAP_READ || request->reserved ||
        width != gpu.width || height != gpu.height ||
        os_gpu_output_present_format(metadata) !=
            OS_GPU_OUTPUT_PIXEL_FORMAT_XRGB8888 ||
        os_gpu_output_present_flags(metadata) != 0U ||
        !os_gpu_output_present_sequence(metadata) ||
        width > UINT32_MAX / 4U || stride > UINT32_MAX ||
        gpu.pitch < width * 4U || stride < width * 4U ||
        height > UINT64_MAX / stride)
        return -1;
    if (!gpu.first_present_logged)
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: present validation passed",
                 ((u64)gpu.width << 32) | gpu.height);
    u64 source_bytes = (u64)height * stride;
    u64 pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                         (u64)(u32)request->cap_handle);
    if (pages == UINT64_MAX || pages > UINT64_MAX / GPU_PAGE_SIZE ||
        source_bytes > pages * GPU_PAGE_SIZE ||
        syscall3(SYS_MEMOBJ_MAP, (u64)(u32)request->cap_handle,
                 GPU_FRAME_SOURCE_VIRT, 0) != 0)
        return -1;
    if (!gpu.first_present_logged)
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: present map passed", pages);
    const u8 *source = (const u8 *)(uintptr_t)GPU_FRAME_SOURCE_VIRT;
    u8 *destination = (u8 *)gpu.frame_region.cpu_address;
    u32 row_bytes = width * 4U;
    for (u32 y = 0; y < gpu.height; ++y) {
        const u8 *source_row = source + (u64)y * stride;
        u8 *destination_row = destination + (u64)y * gpu.pitch;
        for (u32 x = 0; x < row_bytes; ++x)
            destination_row[x] = source_row[x];
        for (u32 x = row_bytes; x < gpu.pitch; ++x)
            destination_row[x] = 0U;
    }
    int unmap_rc = (int)syscall2(SYS_MEMOBJ_UNMAP,
                                 (u64)(u32)request->cap_handle,
                                 GPU_FRAME_SOURCE_VIRT);
    if (unmap_rc != 0) {
        gpu.provider_failed = 1U;
        return -1;
    }
    if (!gpu.first_present_logged)
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: present unmap passed", 0U);
    if (virtio_transfer_and_flush(gpu.current_resource_id, gpu.width,
                                  gpu.height, gpu.pitch,
                                  gpu.frame_bytes) != 0) {
        if (!gpu.first_present_logged)
            syscall2(SYS_DEBUG_U64,
                     (u64)"virtio-gpu: present transfer failed",
                     ((u64)gpu.width << 32) | gpu.height);
        return -1;
    }
    if (!gpu.scanout_selected &&
        virtio_select_scanout(gpu.current_resource_id, gpu.width,
                              gpu.height) != 0) {
        if (!gpu.first_present_logged)
            syscall2(SYS_DEBUG_U64,
                     (u64)"virtio-gpu: present scanout failed",
                     ((u64)gpu.width << 32) | gpu.height);
        return -1;
    }
    if (!gpu.first_present_logged) {
        gpu.first_present_logged = 1U;
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: first frame presented",
                 ((u64)gpu.width << 32) | gpu.height);
    }
    return 0;
}

static int gpu_v2_control_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle != -1 || request->cap_rights ||
        request->cap_flags || request->reserved)
        return OS_GPU_OUTPUT_V2_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_OUTPUT_V2_STATUS_ERROR;

    if (request->label == OS_GPU_OUTPUT_V2_INFO_REQUEST_LABEL) {
        if (request->data[0] != os_gpu_output_v2_info_request_data() ||
            request->data[1] || request->data[2])
            return OS_GPU_OUTPUT_V2_STATUS_INVALID;
        request->data[1] = gpu.topology_generation;
        request->data[2] = os_gpu_output_v2_pack_info_metadata(
            gpu.connected ? 1U : 0U, OS_GPU_OUTPUT_V2_PROVIDER_FLAG_HOTPLUG |
            (gpu.mode_count > 1U ? OS_GPU_OUTPUT_V2_PROVIDER_FLAG_MODESET : 0U));
        return OS_GPU_OUTPUT_V2_STATUS_OK;
    }

    if (request->label == OS_GPU_OUTPUT_V2_OUTPUT_AT_REQUEST_LABEL) {
        if (request->data[1] > UINT32_MAX || request->data[2])
            return OS_GPU_OUTPUT_V2_STATUS_INVALID;
        if (request->data[0] != gpu.topology_generation)
            return OS_GPU_OUTPUT_V2_STATUS_STALE;
        if (!gpu.connected || request->data[1] != 0U)
            return OS_GPU_OUTPUT_V2_STATUS_NOT_FOUND;
        request->data[1] = os_gpu_output_v2_pack_output_ref(
            gpu.scanout_id, gpu.output_generation);
        u32 output_flags = OS_GPU_OUTPUT_V2_OUTPUT_FLAG_CONNECTED |
                           OS_GPU_OUTPUT_V2_OUTPUT_FLAG_PRIMARY;
        request->data[2] = os_gpu_output_v2_pack_output_info(
            gpu.mode_count, output_flags);
        return OS_GPU_OUTPUT_V2_STATUS_OK;
    }

    if (request->label == OS_GPU_OUTPUT_V2_MODE_AT_REQUEST_LABEL ||
        request->label == OS_GPU_OUTPUT_V2_SET_MODE_REQUEST_LABEL) {
        uint64_t output_ref = request->data[0];
        uint32_t mode_index = (uint32_t)request->data[1];
        if ((request->data[1] >> 32) || request->data[2])
            return OS_GPU_OUTPUT_V2_STATUS_INVALID;
        if (!gpu.connected) return OS_GPU_OUTPUT_V2_STATUS_STALE;
        if (os_gpu_output_v2_output_id(output_ref) != gpu.scanout_id)
            return OS_GPU_OUTPUT_V2_STATUS_NOT_FOUND;
        if (os_gpu_output_v2_output_generation(output_ref) !=
            gpu.output_generation)
            return OS_GPU_OUTPUT_V2_STATUS_STALE;
        if (mode_index >= gpu.mode_count)
            return OS_GPU_OUTPUT_V2_STATUS_NOT_FOUND;
        if (request->label == OS_GPU_OUTPUT_V2_MODE_AT_REQUEST_LABEL) {
            request->data[1] = os_gpu_output_pack_dimensions(
                gpu.modes[mode_index].width, gpu.modes[mode_index].height);
            request->data[2] = os_gpu_output_v2_pack_mode_info(
                0U, gpu.modes[mode_index].flags);
        } else {
            if (virtio_set_mode(mode_index) != 0)
                return gpu.provider_failed || gpu.queue_faulted
                    ? OS_GPU_OUTPUT_V2_STATUS_ERROR
                    : OS_GPU_OUTPUT_V2_STATUS_UNSUPPORTED;
            request->data[1] = gpu.output_generation;
            request->data[2] = mode_index;
        }
        return OS_GPU_OUTPUT_V2_STATUS_OK;
    }

    return OS_GPU_OUTPUT_V2_STATUS_INVALID;
}

static int gpu_v2_present_validate(const ipc_msg_t *request) {
    if (!request || request->sender_group_id == 0 ||
        request->cap_flags != IPC_CAP_PRESENT || request->cap_handle < 0 ||
        request->cap_rights != CAP_READ || request->reserved)
        return 0;
    uint64_t metadata = request->data[2];
    uint64_t stride = request->data[1];
    if (os_gpu_output_present_format(metadata) !=
            OS_GPU_OUTPUT_PIXEL_FORMAT_XRGB8888 ||
        os_gpu_output_present_flags(metadata) != 0U ||
        !os_gpu_output_present_sequence(metadata) ||
        gpu.width > UINT32_MAX / 4U || !stride || stride > UINT32_MAX ||
        gpu.pitch < gpu.width * 4U || stride < gpu.width * 4U ||
        gpu.height > UINT64_MAX / stride)
        return 0;
    return 1;
}

static int gpu_v2_present_request(ipc_msg_t *request) {
    if (!request || request->label !=
                        OS_GPU_OUTPUT_V2_PRESENT_REQUEST_LABEL ||
        os_gpu_output_v2_output_id(request->data[0]) != gpu.scanout_id)
        return OS_GPU_OUTPUT_V2_STATUS_NOT_FOUND;
    if (!gpu.connected || os_gpu_output_v2_output_generation(request->data[0]) !=
        gpu.output_generation)
        return OS_GPU_OUTPUT_V2_STATUS_STALE;
    if (!gpu_v2_present_validate(request))
        return OS_GPU_OUTPUT_V2_STATUS_INVALID;

    ipc_msg_t v1_request = *request;
    v1_request.label = OS_GPU_OUTPUT_PRESENT_REQUEST_LABEL;
    v1_request.data[0] = os_gpu_output_pack_dimensions(gpu.width,
                                                        gpu.height);
    v1_request.data[1] = request->data[1];
    return gpu_present_request(&v1_request) == 0
        ? OS_GPU_OUTPUT_V2_STATUS_OK : OS_GPU_OUTPUT_V2_STATUS_ERROR;
}

static u32 gpu_3d_feature_flags(void) {
    u32 features = OS_GPU_3D_FEATURE_SYNCHRONOUS;
    if (gpu.capset_blob_valid && gpu.capset_id)
        features |= OS_GPU_3D_FEATURE_VIRGL;
    if (gpu.capset2_blob_valid && gpu.capset2_id)
        features |= OS_GPU_3D_FEATURE_VIRGL2;
    if (gpu.capset_blob_valid || gpu.capset2_blob_valid)
        features |= OS_GPU_3D_FEATURE_CAPSET_BLOB;
    if (gpu.capset_blob_valid || gpu.capset2_blob_valid)
        features |= OS_GPU_3D_FEATURE_CONTEXT_CREATE |
                    OS_GPU_3D_FEATURE_SESSION_CLOSE |
                    OS_GPU_3D_FEATURE_RESOURCE_CREATE |
                    OS_GPU_3D_FEATURE_RESOURCE_ATTACH |
                    OS_GPU_3D_FEATURE_EXECBUFFER |
                    OS_GPU_3D_FEATURE_FENCE_WAIT |
                    OS_GPU_3D_FEATURE_TRANSFER;
    return features;
}

static u32 gpu_3d_capset_count(void) {
    u32 count = 0;
    if (gpu.capset_blob_valid && gpu.capset_id) ++count;
    if (gpu.capset2_blob_valid && gpu.capset2_id) ++count;
    return count;
}

static int gpu_3d_capset_at(u32 ordinal, u32 *id, u32 *version,
                            u32 *max_size) {
    u32 count = 0;
    if (gpu.capset_blob_valid && gpu.capset_id) {
        if (ordinal == count++) {
            *id = gpu.capset_id;
            *version = gpu.capset_version;
            *max_size = gpu.capset_max_size;
            return 1;
        }
    }
    if (gpu.capset2_blob_valid && gpu.capset2_id) {
        if (ordinal == count) {
            *id = gpu.capset2_id;
            *version = gpu.capset2_version;
            *max_size = gpu.capset2_max_size;
            return 1;
        }
    }
    return 0;
}

static int gpu_3d_info_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle != -1 || request->cap_rights ||
        request->cap_flags || request->reserved ||
        request->data[0] != os_gpu_3d_info_request_data() ||
        request->data[1] || request->data[2])
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    request->data[1] = os_gpu_3d_pack_info(gpu_3d_feature_flags(),
                                           gpu_3d_capset_count());
    request->data[2] = os_gpu_3d_pack_limits(OS_GPU_3D_MAX_COMMAND_BYTES,
                                             GPU_3D_CLIENT_RESOURCE_MAX);
    return OS_GPU_3D_STATUS_OK;
}

static int gpu_3d_capset_info_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle != -1 || request->cap_rights ||
        request->cap_flags || request->reserved || request->data[1] ||
        request->data[2] || request->data[0] > OS_GPU_3D_MAX_CAPSETS)
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    u32 id = 0, version = 0, max_size = 0;
    if (!gpu_3d_capset_at((u32)request->data[0], &id, &version, &max_size))
        return OS_GPU_3D_STATUS_NOT_FOUND;
    request->data[1] = os_gpu_3d_pack_capset_info(id, version);
    request->data[2] = max_size;
    return OS_GPU_3D_STATUS_OK;
}

static const u8 *gpu_3d_find_blob(u32 id, u32 version, u32 *size) {
    if (gpu.capset_blob_valid && gpu.capset_id == id &&
        gpu.capset_version == version) {
        *size = gpu.capset_blob_size;
        return gpu.capset_blob;
    }
    if (gpu.capset2_blob_valid && gpu.capset2_id == id &&
        gpu.capset2_version == version) {
        *size = gpu.capset2_blob_size;
        return gpu.capset2_blob;
    }
    return 0;
}

static int gpu_3d_capset_blob_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle < 0 ||
        request->cap_flags != IPC_CAP_PRESENT ||
        request->cap_rights != (CAP_READ | CAP_WRITE) || request->reserved)
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    u32 id = os_gpu_3d_capset_ref_id(request->data[0]);
    u32 version = os_gpu_3d_capset_ref_version(request->data[0]);
    u32 blob_size = 0;
    const u8 *blob = gpu_3d_find_blob(id, version, &blob_size);
    if (!blob) return OS_GPU_3D_STATUS_NOT_FOUND;
    u64 offset = request->data[1];
    u64 length = request->data[2];
    if (offset > blob_size || length > (u64)blob_size - offset)
        return OS_GPU_3D_STATUS_INVALID;
    if (!length) {
        request->data[1] = 0U;
        request->data[2] = 0U;
        return OS_GPU_3D_STATUS_OK;
    }
    u64 pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                         (u64)(u32)request->cap_handle);
    if (pages == UINT64_MAX || !pages ||
        length > pages * GPU_PAGE_SIZE)
        return OS_GPU_3D_STATUS_INVALID;
    if (syscall3(SYS_MEMOBJ_MAP, (u64)(u32)request->cap_handle,
                 GPU_CAPSET_BLOB_VIRT, MEMOBJ_MAP_WRITE) != 0)
        return OS_GPU_3D_STATUS_ERROR;
    u8 *destination = (u8 *)(uintptr_t)GPU_CAPSET_BLOB_VIRT;
    for (u64 i = 0; i < length; ++i)
        destination[i] = blob[offset + i];
    if (syscall2(SYS_MEMOBJ_UNMAP, (u64)(u32)request->cap_handle,
                 GPU_CAPSET_BLOB_VIRT) != 0) {
        gpu.provider_failed = 1U;
        return OS_GPU_3D_STATUS_ERROR;
    }
    request->data[1] = length;
    request->data[2] = 0U;
    return OS_GPU_3D_STATUS_OK;
}

static int gpu_3d_release_resource(gpu_3d_client_resource_t *entry);

static gpu_3d_client_context_t *gpu_3d_client_context_lookup(
    u64 reference, u64 owner_group, int *status) {
    u32 handle = os_gpu_3d_object_ref_handle(reference);
    u32 generation = os_gpu_3d_object_ref_generation(reference);
    if (!handle || handle > GPU_3D_CLIENT_CONTEXT_MAX) {
        if (status) *status = OS_GPU_3D_STATUS_NOT_FOUND;
        return 0;
    }
    gpu_3d_client_context_t *entry = &gpu_3d_contexts[handle - 1U];
    if (!entry->used || entry->generation != generation) {
        if (status) *status = OS_GPU_3D_STATUS_STALE;
        return 0;
    }
    if (entry->owner_group != owner_group) {
        if (status) *status = OS_GPU_3D_STATUS_NOT_FOUND;
        return 0;
    }
    return entry;
}

static int gpu_3d_context_create_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle != -1 || request->cap_rights ||
        request->cap_flags || request->reserved || request->data[1] ||
        request->data[2] || !request->sender_group_id)
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    u32 capset_id = os_gpu_3d_capset_ref_id(request->data[0]);
    u32 capset_version = os_gpu_3d_capset_ref_version(request->data[0]);
    u32 blob_size = 0;
    if (!gpu_3d_find_blob(capset_id, capset_version, &blob_size))
        return OS_GPU_3D_STATUS_NOT_FOUND;
    gpu_3d_client_context_t *entry = 0;
    for (u32 i = 0; i < GPU_3D_CLIENT_CONTEXT_MAX; ++i) {
        if (!gpu_3d_contexts[i].used) {
            entry = &gpu_3d_contexts[i];
            break;
        }
    }
    if (!entry) return OS_GPU_3D_STATUS_LIMIT;
    gpu_ctx_create_t create = {0};
    create.header.type = GPU_CMD_CTX_CREATE;
    create.header.context_id = GPU_3D_CLIENT_CONTEXT_FIRST +
        (u32)(entry - gpu_3d_contexts);
    create.nlen = 0U;
    create.context_init = 0U;
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&create, sizeof(create), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return OS_GPU_3D_STATUS_ERROR;
    entry->used = 1U;
    entry->host_id = create.header.context_id;
    entry->generation++;
    if (!entry->generation) entry->generation = 1U;
    entry->owner_group = request->sender_group_id;
    entry->resource_count = 0U;
    entry->last_fence = 0U;
    request->data[1] = os_gpu_3d_pack_object_ref(
        (u32)(entry - gpu_3d_contexts) + 1U, entry->generation);
    request->data[2] = 0U;
    return OS_GPU_3D_STATUS_OK;
}

static int gpu_3d_context_detach_resources(
    gpu_3d_client_context_t *context) {
    for (u32 i = 0; i < context->resource_count; ++i) {
        u32 handle = context->attached_handles[i];
        if (!handle || handle > GPU_3D_CLIENT_RESOURCE_MAX) continue;
        gpu_ctx_resource_t detach = {0};
        detach.header.type = GPU_CMD_CTX_DETACH_RESOURCE;
        detach.header.context_id = context->host_id;
        detach.resource_id = GPU_3D_CLIENT_RESOURCE_FIRST + handle - 1U;
        gpu_ctrl_header_t response = {0};
        u32 response_bytes = 0;
        if (virtio_command(&detach, sizeof(detach), &response,
                           sizeof(response), &response_bytes) != 0 ||
            response_bytes < sizeof(response) ||
            response.type != GPU_RESP_OK_NODATA) {
            syscall2(SYS_DEBUG_U64,
                     (u64)"virtio-gpu: 3D client context detach failed",
                     response.type);
            return -1;
        }
    }
    context->resource_count = 0U;
    return 0;
}

static int gpu_3d_context_destroy_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle != -1 || request->cap_rights ||
        request->cap_flags || request->reserved || request->data[1] ||
        request->data[2] || !request->sender_group_id)
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    int status = OS_GPU_3D_STATUS_OK;
    gpu_3d_client_context_t *entry = gpu_3d_client_context_lookup(
        request->data[0], request->sender_group_id, &status);
    if (!entry) return status;
    u32 had_resources = entry->resource_count ? 1U : 0U;
    if (had_resources &&
        gpu_3d_context_detach_resources(entry) != 0)
        return OS_GPU_3D_STATUS_ERROR;
    gpu_ctrl_header_t destroy = {0};
    destroy.type = GPU_CMD_CTX_DESTROY;
    destroy.context_id = entry->host_id;
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&destroy, sizeof(destroy), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: 3D client context destroy failed",
                 response.type);
        return OS_GPU_3D_STATUS_ERROR;
    }
    entry->used = 0U;
    entry->owner_group = 0U;
    entry->resource_count = 0U;
    entry->last_fence = 0U;
    request->data[1] = had_resources;
    request->data[2] = 0U;
    return OS_GPU_3D_STATUS_OK;
}

static int gpu_3d_session_close_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle != -1 || request->cap_rights ||
        request->cap_flags || request->reserved || request->data[0] ||
        request->data[1] || request->data[2] || !request->sender_group_id)
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    u32 released = 0U;
    for (u32 i = 0; i < GPU_3D_CLIENT_RESOURCE_MAX; ++i) {
        gpu_3d_client_resource_t *entry = &gpu_3d_resources[i];
        if (!entry->used || entry->owner_group != request->sender_group_id)
            continue;
        if (gpu_3d_release_resource(entry) != 0)
            return OS_GPU_3D_STATUS_ERROR;
        released++;
    }
    for (u32 i = 0; i < GPU_3D_CLIENT_CONTEXT_MAX; ++i) {
        gpu_3d_client_context_t *entry = &gpu_3d_contexts[i];
        if (!entry->used || entry->owner_group != request->sender_group_id)
            continue;
        if (entry->resource_count &&
            gpu_3d_context_detach_resources(entry) != 0)
            return OS_GPU_3D_STATUS_ERROR;
        gpu_ctrl_header_t destroy = {0};
        destroy.type = GPU_CMD_CTX_DESTROY;
        destroy.context_id = entry->host_id;
        gpu_ctrl_header_t response = {0};
        u32 response_bytes = 0;
        if (virtio_command(&destroy, sizeof(destroy), &response,
                           sizeof(response), &response_bytes) != 0 ||
            response_bytes < sizeof(response) ||
            response.type != GPU_RESP_OK_NODATA)
            return OS_GPU_3D_STATUS_ERROR;
        entry->used = 0U;
        entry->owner_group = 0U;
        entry->resource_count = 0U;
        entry->last_fence = 0U;
        released++;
    }
    request->data[1] = released;
    request->data[2] = 0U;
    return OS_GPU_3D_STATUS_OK;
}

static gpu_3d_client_resource_t *gpu_3d_client_resource_lookup(
    u64 reference, u64 owner_group, int *status) {
    u32 handle = os_gpu_3d_object_ref_handle(reference);
    u32 generation = os_gpu_3d_object_ref_generation(reference);
    if (!handle || handle > GPU_3D_CLIENT_RESOURCE_MAX) {
        if (status) *status = OS_GPU_3D_STATUS_NOT_FOUND;
        return 0;
    }
    gpu_3d_client_resource_t *entry = &gpu_3d_resources[handle - 1U];
    if (!entry->used || entry->generation != generation) {
        if (status) *status = OS_GPU_3D_STATUS_STALE;
        return 0;
    }
    if (entry->owner_group != owner_group) {
        if (status) *status = OS_GPU_3D_STATUS_NOT_FOUND;
        return 0;
    }
    return entry;
}

static int gpu_3d_release_resource(gpu_3d_client_resource_t *entry) {
    if (!entry || !entry->used) return -1;
    /* The QEMU host can stall in virgl resource teardown while the resource
     * still has a backing. Do not send RESOURCE_UNREF from the client ABI;
     * retire the client-visible reference and keep the host id/mapping until
     * the device/context lifetime ends. */
    entry->used = 0U;
    entry->retired = 1U;
    entry->owner_group = 0U;
    return 0;
}

static int gpu_3d_resource_create_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle < 0 ||
        request->cap_flags != IPC_CAP_PRESENT ||
        request->cap_rights != CAP_READ || request->reserved ||
        request->data[0] !=
            (((u64)OS_GPU_3D_DESCRIPTOR_VERSION << 32) |
             OS_GPU_3D_RESOURCE_CREATE_DESCRIPTOR_BYTES) ||
        request->data[1] || request->data[2] ||
        !request->sender_group_id)
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    u64 pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                         (u64)(u32)request->cap_handle);
    if (pages == UINT64_MAX || !pages) return OS_GPU_3D_STATUS_INVALID;
    if (syscall3(SYS_MEMOBJ_MAP, (u64)(u32)request->cap_handle,
                 GPU_3D_DESCRIPTOR_VIRT, 0U) != 0)
        return OS_GPU_3D_STATUS_ERROR;
    os_gpu_3d_resource_create_t descriptor;
    for (u32 i = 0; i < sizeof(descriptor); ++i)
        ((u8 *)&descriptor)[i] =
            ((const volatile u8 *)(uintptr_t)GPU_3D_DESCRIPTOR_VIRT)[i];
    if (syscall2(SYS_MEMOBJ_UNMAP, (u64)(u32)request->cap_handle,
                 GPU_3D_DESCRIPTOR_VIRT) != 0)
        return OS_GPU_3D_STATUS_ERROR;
    if (!os_gpu_3d_resource_create_descriptor_valid(
            &descriptor, (u32)sizeof(descriptor)))
        return OS_GPU_3D_STATUS_INVALID;
    if (descriptor.size_bytes > GPU_3D_CLIENT_RESOURCE_BYTES_MAX ||
        descriptor.size_bytes > UINT32_MAX)
        return OS_GPU_3D_STATUS_LIMIT;
    gpu_3d_client_resource_t *entry = 0;
    for (u32 i = 0; i < GPU_3D_CLIENT_RESOURCE_MAX; ++i) {
        if (!gpu_3d_resources[i].used && !gpu_3d_resources[i].retired) {
            entry = &gpu_3d_resources[i];
            break;
        }
    }
    if (!entry) {
        (void)syscall2(SYS_DEBUG_U64,
                       (u64)"virtio-gpu: 3D resource table full",
                       GPU_3D_CLIENT_RESOURCE_MAX);
        return OS_GPU_3D_STATUS_LIMIT;
    }
    u32 slot = (u32)(entry - gpu_3d_resources);
    gpu_resource_create_3d_t create = {0};
    create.header.type = GPU_CMD_RESOURCE_CREATE_3D;
    create.resource_id = GPU_3D_CLIENT_RESOURCE_FIRST + slot;
    create.target = descriptor.target;
    create.format = descriptor.format;
    create.bind = descriptor.bind;
    create.width = descriptor.width;
    create.height = descriptor.height;
    create.depth = descriptor.depth;
    create.array_size = descriptor.array_size;
    create.last_level = descriptor.last_level;
    create.nr_samples = descriptor.nr_samples;
    create.flags = descriptor.flags;
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&create, sizeof(create), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return OS_GPU_3D_STATUS_ERROR;
    entry->used = 1U;
    entry->host_id = create.resource_id;
    entry->generation++;
    if (!entry->generation) entry->generation = 1U;
    entry->owner_group = request->sender_group_id;
    entry->target = descriptor.target;
    entry->format = descriptor.format;
    entry->bind = descriptor.bind;
    entry->width = descriptor.width;
    entry->height = descriptor.height;
    entry->depth = descriptor.depth;
    entry->array_size = descriptor.array_size;
    entry->last_level = descriptor.last_level;
    entry->nr_samples = descriptor.nr_samples;
    entry->flags = descriptor.flags;
    entry->size_bytes = descriptor.size_bytes;
    entry->stride = descriptor.stride;
    entry->backing_attached = 0U;
    entry->backing_iova = 0U;
    entry->backing_pages = 0U;
    entry->backing_cap_handle = 0U;
    entry->retired = 0U;
    request->data[1] = os_gpu_3d_pack_object_ref(slot + 1U,
                                                  entry->generation);
    request->data[2] = 0U;
    return OS_GPU_3D_STATUS_OK;
}

static int gpu_3d_resource_attach_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle < 0 ||
        request->cap_flags != IPC_CAP_PRESENT ||
        request->cap_rights != (CAP_READ | CAP_WRITE) ||
        request->reserved || request->data[2] ||
        !request->sender_group_id)
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    int status = OS_GPU_3D_STATUS_OK;
    gpu_3d_client_resource_t *entry =
        gpu_3d_client_resource_lookup(request->data[0],
                                      request->sender_group_id, &status);
    if (!entry) return status;
    if (entry->backing_attached) return OS_GPU_3D_STATUS_BUSY;
    u64 offset_pages = request->data[1];
    u64 needed_pages = (entry->size_bytes + GPU_PAGE_SIZE - 1U) /
                       GPU_PAGE_SIZE;
    u64 pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                         (u64)(u32)request->cap_handle);
    if (pages == UINT64_MAX || !pages ||
        offset_pages > pages || needed_pages > pages - offset_pages)
        return OS_GPU_3D_STATUS_INVALID;
    u64 iova = syscall6(SYS_DMA_MAP_AUTO, GPU_DEVICE_CAP,
                        (u64)(u32)request->cap_handle, offset_pages,
                        needed_pages,
                        DMA_DEVICE_READ | DMA_DEVICE_WRITE |
                            DMA_DEVICE_SHARED, 48U);
    if (iova == UINT64_MAX) return OS_GPU_3D_STATUS_ERROR;
    gpu_resource_attach_backing_t attach = {0};
    attach.header.type = GPU_CMD_RESOURCE_ATTACH_BACKING;
    attach.resource_id = entry->host_id;
    attach.entries = 1U;
    attach.address = iova;
    attach.length = (u32)entry->size_bytes;
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&attach, sizeof(attach), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        (void)syscall3(SYS_DMA_UNMAP, GPU_DEVICE_CAP, iova, needed_pages);
        return OS_GPU_3D_STATUS_ERROR;
    }
    entry->backing_attached = 1U;
    entry->backing_iova = iova;
    entry->backing_pages = (u32)needed_pages;
    entry->backing_cap_handle = (u32)request->cap_handle;
    request->data[1] = 0U;
    request->data[2] = 0U;
    return OS_GPU_3D_STATUS_OK;
}

static int gpu_3d_resource_info_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle < 0 ||
        request->cap_flags != IPC_CAP_PRESENT ||
        request->cap_rights != (CAP_READ | CAP_WRITE) ||
        request->reserved || request->data[1] || request->data[2] ||
        !request->sender_group_id)
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    int status = OS_GPU_3D_STATUS_OK;
    gpu_3d_client_resource_t *entry =
        gpu_3d_client_resource_lookup(request->data[0],
                                      request->sender_group_id, &status);
    if (!entry) return status;
    u64 pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                         (u64)(u32)request->cap_handle);
    if (pages == UINT64_MAX || !pages) return OS_GPU_3D_STATUS_INVALID;
    if (syscall3(SYS_MEMOBJ_MAP, (u64)(u32)request->cap_handle,
                 GPU_3D_INFO_VIRT, MEMOBJ_MAP_WRITE) != 0)
        return OS_GPU_3D_STATUS_ERROR;
    os_gpu_3d_resource_info_t info = {0};
    info.size = (u32)sizeof(info);
    info.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    info.target = entry->target;
    info.format = entry->format;
    info.bind = entry->bind;
    info.width = entry->width;
    info.height = entry->height;
    info.depth = entry->depth;
    info.array_size = entry->array_size;
    info.last_level = entry->last_level;
    info.nr_samples = entry->nr_samples;
    info.flags = entry->flags;
    info.size_bytes = entry->size_bytes;
    info.stride = entry->stride;
    info.resource_handle = entry->host_id;
    u8 *destination = (u8 *)(uintptr_t)GPU_3D_INFO_VIRT;
    for (u32 i = 0; i < sizeof(info); ++i) destination[i] = ((u8 *)&info)[i];
    if (syscall2(SYS_MEMOBJ_UNMAP, (u64)(u32)request->cap_handle,
                 GPU_3D_INFO_VIRT) != 0)
        return OS_GPU_3D_STATUS_ERROR;
    request->data[1] = (u64)sizeof(info);
    request->data[2] = 0U;
    return OS_GPU_3D_STATUS_OK;
}

static int gpu_3d_resource_destroy_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle != -1 || request->cap_rights ||
        request->cap_flags || request->reserved || request->data[1] ||
        request->data[2] || !request->sender_group_id)
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    int status = OS_GPU_3D_STATUS_OK;
    gpu_3d_client_resource_t *entry =
        gpu_3d_client_resource_lookup(request->data[0],
                                      request->sender_group_id, &status);
    if (!entry) return status;
    if (gpu_3d_release_resource(entry) != 0)
        return OS_GPU_3D_STATUS_ERROR;
    request->data[1] = 1U;
    request->data[2] = 0U;
    return OS_GPU_3D_STATUS_OK;
}

static gpu_3d_client_resource_t *gpu_3d_client_resource_lookup_handle(
    u32 handle, u64 owner_group, int *status) {
    if (!handle || handle > GPU_3D_CLIENT_RESOURCE_MAX) {
        if (status) *status = OS_GPU_3D_STATUS_NOT_FOUND;
        return 0;
    }
    gpu_3d_client_resource_t *entry = &gpu_3d_resources[handle - 1U];
    if (!entry->used || entry->owner_group != owner_group) {
        if (status) *status = OS_GPU_3D_STATUS_NOT_FOUND;
        return 0;
    }
    return entry;
}

static int gpu_3d_context_attach_resource(gpu_3d_client_context_t *context,
                                          u32 handle, u32 host_id,
                                          int *status_out) {
    for (u32 i = 0; i < context->resource_count; ++i) {
        if (context->attached_handles[i] == handle) return 0;
    }
    if (context->resource_count >= OS_GPU_3D_MAX_RESOURCES) {
        (void)syscall2(SYS_DEBUG_U64,
                       (u64)"virtio-gpu: 3D context resource limit",
                       OS_GPU_3D_MAX_RESOURCES);
        if (status_out) *status_out = OS_GPU_3D_STATUS_LIMIT;
        return -1;
    }
    gpu_ctx_resource_t attach = {0};
    attach.header.type = GPU_CMD_CTX_ATTACH_RESOURCE;
    attach.header.context_id = context->host_id;
    attach.resource_id = host_id;
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&attach, sizeof(attach), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D client attach failed",
                 response.type);
        if (status_out) *status_out = OS_GPU_3D_STATUS_ERROR;
        return -1;
    }
    context->attached_handles[context->resource_count++] = handle;
    return 0;
}

static int gpu_3d_execbuffer_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle < 0 ||
        request->cap_flags != IPC_CAP_PRESENT ||
        request->cap_rights != CAP_READ || request->reserved ||
        request->data[2] || !request->sender_group_id)
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    u32 total_bytes = (u32)request->data[1];
    if (request->data[1] > GPU_3D_EXECBUFFER_BYTES_MAX ||
        request->data[1] > UINT32_MAX || total_bytes <
            OS_GPU_3D_EXECBUFFER_HEADER_BYTES)
        return OS_GPU_3D_STATUS_INVALID;
    int status = OS_GPU_3D_STATUS_OK;
    gpu_3d_client_context_t *context = gpu_3d_client_context_lookup(
        request->data[0], request->sender_group_id, &status);
    if (!context) return status;
    u64 pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                         (u64)(u32)request->cap_handle);
    if (pages == UINT64_MAX || !pages ||
        (u64)total_bytes > pages * GPU_PAGE_SIZE)
        return OS_GPU_3D_STATUS_INVALID;
    if (syscall3(SYS_MEMOBJ_MAP, (u64)(u32)request->cap_handle,
                 GPU_3D_EXECBUFFER_VIRT, 0U) != 0)
        return OS_GPU_3D_STATUS_ERROR;
    const u8 *mapped = (const u8 *)(uintptr_t)GPU_3D_EXECBUFFER_VIRT;
    os_gpu_3d_execbuffer_header_t header;
    for (u32 i = 0; i < sizeof(header); ++i)
        ((u8 *)&header)[i] = mapped[i];
    if (!os_gpu_3d_execbuffer_layout_valid(total_bytes, &header,
                                           OS_GPU_3D_MAX_RESOURCES,
                                           OS_GPU_3D_MAX_COMMAND_BYTES) ||
        !header.command_length) {
        (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)(u32)request->cap_handle,
                       GPU_3D_EXECBUFFER_VIRT);
        return OS_GPU_3D_STATUS_INVALID;
    }
    u32 handles[OS_GPU_3D_MAX_RESOURCES] = {0};
    for (u32 i = 0; i < header.resource_count; ++i) {
        const u8 *at = mapped + sizeof(header) + i * 4U;
        u32 value = (u32)at[0] | ((u32)at[1] << 8) |
                    ((u32)at[2] << 16) | ((u32)at[3] << 24);
        int handle_status = OS_GPU_3D_STATUS_OK;
        gpu_3d_client_resource_t *resource =
            gpu_3d_client_resource_lookup_handle(
                value, request->sender_group_id, &handle_status);
        if (!resource || !resource->backing_attached) {
            (void)syscall2(SYS_MEMOBJ_UNMAP,
                           (u64)(u32)request->cap_handle,
                           GPU_3D_EXECBUFFER_VIRT);
            return resource ? OS_GPU_3D_STATUS_INVALID : handle_status;
        }
        handles[i] = value;
    }
    u32 command_bytes = header.command_length + 32U;
    u8 *staging = (u8 *)gpu.command3d_region.cpu_address;
    if (!staging || command_bytes > gpu.command3d_region.length) {
        (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)(u32)request->cap_handle,
                       GPU_3D_EXECBUFFER_VIRT);
        return OS_GPU_3D_STATUS_LIMIT;
    }
    for (u32 i = 0; i < 32U; ++i) staging[i] = 0U;
    gpu_ctrl_header_t command_header = {0};
    command_header.type = GPU_CMD_SUBMIT_3D;
    command_header.context_id = context->host_id;
    for (u32 i = 0; i < sizeof(command_header); ++i)
        staging[i] = ((u8 *)&command_header)[i];
    ((u32 *)(void *)(staging + sizeof(command_header)))[0] =
        header.command_length;
    ((u32 *)(void *)(staging + sizeof(command_header) + 4U))[0] = 0U;
    for (u32 i = 0; i < header.command_length; ++i)
        staging[32U + i] = mapped[header.command_offset + i];
    if (syscall2(SYS_MEMOBJ_UNMAP, (u64)(u32)request->cap_handle,
                 GPU_3D_EXECBUFFER_VIRT) != 0)
        return OS_GPU_3D_STATUS_ERROR;
    for (u32 i = 0; i < header.resource_count; ++i) {
        int handle_status = OS_GPU_3D_STATUS_OK;
        gpu_3d_client_resource_t *resource =
            gpu_3d_client_resource_lookup_handle(
                handles[i], request->sender_group_id, &handle_status);
        if (!resource) return handle_status;
        int attach_status = OS_GPU_3D_STATUS_OK;
        if (gpu_3d_context_attach_resource(context, handles[i],
                                           resource->host_id,
                                           &attach_status) != 0)
            return attach_status;
    }
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command_ext(staging, command_bytes, &response,
                           sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D client submit failed",
                 response.type);
        return OS_GPU_3D_STATUS_ERROR;
    }
    u64 fence = gpu_3d_next_fence;
    if (!fence || fence == UINT64_MAX) {
        gpu_3d_next_fence = 2U;
        fence = 1U;
    } else {
        gpu_3d_next_fence = fence + 1U;
    }
    context->last_fence = fence;
    request->data[1] = fence;
    request->data[2] = 0U;
    return OS_GPU_3D_STATUS_OK;
}

static int gpu_3d_fence_wait_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle != -1 || request->cap_rights ||
        request->cap_flags || request->reserved || !request->sender_group_id)
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    int status = OS_GPU_3D_STATUS_OK;
    gpu_3d_client_context_t *context = gpu_3d_client_context_lookup(
        request->data[0], request->sender_group_id, &status);
    if (!context) return status;
    u64 fence = request->data[1];
    if (!fence) return OS_GPU_3D_STATUS_INVALID;
    if (fence > context->last_fence)
        return OS_GPU_3D_STATUS_TIMEOUT;
    request->data[1] = 0U;
    request->data[2] = 0U;
    return OS_GPU_3D_STATUS_OK;
}

static int gpu_3d_transfer_request(ipc_msg_t *request, int gpu_ready,
                                   int from_host) {
    if (!request || request->cap_handle < 0 ||
        request->cap_flags != IPC_CAP_PRESENT ||
        request->cap_rights != CAP_READ || request->reserved ||
        request->data[1] || request->data[2] ||
        !request->sender_group_id)
        return OS_GPU_3D_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_3D_STATUS_ERROR;
    int status = OS_GPU_3D_STATUS_OK;
    gpu_3d_client_resource_t *resource =
        gpu_3d_client_resource_lookup(request->data[0],
                                      request->sender_group_id, &status);
    if (!resource) return status;
    if (!resource->backing_attached) return OS_GPU_3D_STATUS_INVALID;
    u64 pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                         (u64)(u32)request->cap_handle);
    if (pages == UINT64_MAX || !pages) return OS_GPU_3D_STATUS_INVALID;
    if (syscall3(SYS_MEMOBJ_MAP, (u64)(u32)request->cap_handle,
                 GPU_3D_TRANSFER_VIRT, 0U) != 0)
        return OS_GPU_3D_STATUS_ERROR;
    os_gpu_3d_transfer_t transfer;
    for (u32 i = 0; i < sizeof(transfer); ++i)
        ((u8 *)&transfer)[i] =
            ((const volatile u8 *)(uintptr_t)GPU_3D_TRANSFER_VIRT)[i];
    if (syscall2(SYS_MEMOBJ_UNMAP, (u64)(u32)request->cap_handle,
                 GPU_3D_TRANSFER_VIRT) != 0)
        return OS_GPU_3D_STATUS_ERROR;
    if (!os_gpu_3d_transfer_valid(&transfer, (u32)sizeof(transfer)))
        return OS_GPU_3D_STATUS_INVALID;
    if (transfer.level > resource->last_level ||
        transfer.x > resource->width ||
        transfer.w > resource->width - transfer.x ||
        transfer.y > resource->height ||
        transfer.h > resource->height - transfer.y ||
        transfer.offset >= resource->size_bytes)
        return OS_GPU_3D_STATUS_INVALID;
    u32 z_extent = resource->array_size > 1U ? resource->array_size
                                             : resource->depth;
    if (!z_extent || transfer.z > z_extent ||
        transfer.d > z_extent - transfer.z)
        return OS_GPU_3D_STATUS_INVALID;
    gpu_transfer_host_3d_t command = {0};
    command.header.type = from_host ? GPU_CMD_TRANSFER_FROM_HOST_3D
                                    : GPU_CMD_TRANSFER_TO_HOST_3D;
    command.box.x = transfer.x;
    command.box.y = transfer.y;
    command.box.z = transfer.z;
    command.box.w = transfer.w;
    command.box.h = transfer.h;
    command.box.d = transfer.d;
    command.offset = transfer.offset;
    command.resource_id = resource->host_id;
    command.level = transfer.level;
    command.stride = transfer.stride;
    command.layer_stride = transfer.layer_stride;
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&command, sizeof(command), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D client transfer failed",
                 response.type);
        return OS_GPU_3D_STATUS_ERROR;
    }
    request->data[1] = 0U;
    request->data[2] = 0U;
    return OS_GPU_3D_STATUS_OK;
}

static void gpu_3d_blob_selftest(void) {
    if (!gpu.virgl_enabled ||
        (!gpu.capset_blob_valid && !gpu.capset2_blob_valid))
        return;
    int ok = 1;
    u64 cap = syscall2(SYS_MEMOBJ_CREATE, GPU_BROKER_CAP, 1U);
    if (cap == UINT64_MAX || cap >= CAP_HANDLE_LIMIT) {
        cap = UINT64_MAX;
        ok = 0;
    }
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D blob selftest cap",
             ok ? 1U : 0U);
    if (ok) {
        u32 id = 0, version = 0, size = 0;
        if (!gpu_3d_capset_at(0U, &id, &version, &size)) ok = 0;
        u32 blob_size = 0;
        const u8 *blob = ok ? gpu_3d_find_blob(id, version, &blob_size) : 0;
        ipc_msg_t request = {0};
        request.cap_handle = (int32_t)cap;
        request.cap_flags = IPC_CAP_PRESENT;
        request.cap_rights = CAP_READ | CAP_WRITE;
        request.data[0] = os_gpu_3d_pack_capset_ref(id, version);
        request.data[1] = 0U;
        request.data[2] = 16U;
        int status = ok ? gpu_3d_capset_blob_request(&request, 1) : -1;
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D blob selftest handler",
                 (u64)status);
        ok = ok && status == OS_GPU_3D_STATUS_OK && request.data[1] == 16U &&
             blob && blob_size >= 16U;
        if (ok &&
            syscall3(SYS_MEMOBJ_MAP, cap, GPU_FRAME_SOURCE_VIRT, 0U) == 0) {
            const u8 *mapped = (const u8 *)(uintptr_t)GPU_FRAME_SOURCE_VIRT;
            for (u32 i = 0; i < 16U; ++i)
                if (mapped[i] != blob[i]) ok = 0;
            (void)syscall2(SYS_MEMOBJ_UNMAP, cap, GPU_FRAME_SOURCE_VIRT);
        } else {
            ok = 0;
        }
    }
    if (cap != UINT64_MAX)
        (void)syscall2(SYS_CAP_REVOKE, cap, GPU_CAP_REVOKE_MASK);
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D capset blob selftest",
             ok ? 1U : 0U);
}

static void gpu_3d_query_selftest(void) {
    if (!gpu.virgl_enabled) return;
    int ok = 1;
    ipc_msg_t request = {0};
    request.cap_handle = -1;
    request.data[0] = os_gpu_3d_info_request_data();
    ok = ok && gpu_3d_info_request(&request, 1) == OS_GPU_3D_STATUS_OK;
    ok = ok && os_gpu_3d_info_feature_flags(request.data[1]) ==
                   gpu_3d_feature_flags();
    ok = ok && os_gpu_3d_info_capset_count(request.data[1]) ==
                   gpu_3d_capset_count();

    for (u32 ordinal = 0; ordinal < gpu_3d_capset_count(); ++ordinal) {
        request = (ipc_msg_t){0};
        request.cap_handle = -1;
        request.data[0] = ordinal;
        u32 expected_id = 0, expected_version = 0, expected_size = 0;
        ok = ok && gpu_3d_capset_at(ordinal, &expected_id,
                                    &expected_version, &expected_size);
        ok = ok && gpu_3d_capset_info_request(&request, 1) ==
                       OS_GPU_3D_STATUS_OK;
        ok = ok && os_gpu_3d_capset_info_id(request.data[1]) == expected_id;
        ok = ok && os_gpu_3d_capset_info_max_version(request.data[1]) ==
                       expected_version;
        ok = ok && request.data[2] == expected_size;
    }
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D query ABI selftest",
             ok ? 1U : 0U);
}

static int virtio_enable_device(void) {
    volatile u8 *common = (volatile u8 *)gpu.common;
    if (!common) return -1;
    mmio_write8(common + 20U, 0U);
    u64 deadline = gpu_ticks() + GPU_COMMAND_TIMEOUT_TICKS;
    while (mmio_read8(common + 20U) != 0U) {
        if (gpu_ticks() >= deadline) return -1;
        syscall1(SYS_YIELD, 0);
    }
    mmio_write8(common + 20U, VIRTIO_STATUS_ACKNOWLEDGE);
    mmio_write8(common + 20U,
                VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);

    mmio_write32((volatile u32 *)(common + 0U), 0U);
    u32 features_low = mmio_read32((volatile u32 *)(common + 4U));
    mmio_write32((volatile u32 *)(common + 0U), 1U);
    u32 features_high = mmio_read32((volatile u32 *)(common + 4U));
    if (!(features_high & (1U << (VIRTIO_F_VERSION_1 - 32U))) ||
        !(features_high & (1U << (VIRTIO_F_ACCESS_PLATFORM - 32U))))
        return -1;

    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: features low", features_low);
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: features high", features_high);
    u32 selected_features_low = 0U;
    if (features_low & (1U << VIRTIO_GPU_F_EDID)) {
        selected_features_low |= 1U << VIRTIO_GPU_F_EDID;
        gpu.edid_enabled = 1U;
    }
    if (features_low & (1U << VIRTIO_GPU_F_VIRGL)) {
        selected_features_low |= 1U << VIRTIO_GPU_F_VIRGL;
        gpu.virgl_enabled = 1U;
    }
    if (features_low & (1U << VIRTIO_GPU_F_CONTEXT_INIT))
        gpu.context_init_supported = 1U;

    mmio_write32((volatile u32 *)(common + 8U), 0U);
    mmio_write32((volatile u32 *)(common + 12U), selected_features_low);
    mmio_write32((volatile u32 *)(common + 8U), 1U);
    mmio_write32((volatile u32 *)(common + 12U),
                 (1U << (VIRTIO_F_VERSION_1 - 32U)) |
                 (1U << (VIRTIO_F_ACCESS_PLATFORM - 32U)));
    mmio_write8(common + 20U, VIRTIO_STATUS_ACKNOWLEDGE |
                              VIRTIO_STATUS_DRIVER |
                              VIRTIO_STATUS_FEATURES_OK);
    if (!(mmio_read8(common + 20U) & VIRTIO_STATUS_FEATURES_OK))
        return -1;
    return 0;
}

static int virtio_gpu_start(void) {
    kernel_device_info_t info = {0};
    if (driver_pci_get_info(GPU_DEVICE_CAP, &info) != 0 ||
        info.vendor_id != 0x1AF4U || info.device_id != 0x1050U ||
        info.class_code >> 16 != 0x03U) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: PCI identity rejected", 0U);
        return -1;
    }
    gpu.pci_vendor_id = info.vendor_id;
    gpu.pci_device_id = info.device_id;
    gpu.pci_subsystem_vendor_id = info.subsystem_vendor_id;
    gpu.pci_subsystem_device_id = info.subsystem_device_id;
    gpu.pci_revision = info.revision;
    gpu.pci_bus = info.bus;
    gpu.pci_device = info.device;
    gpu.pci_function = info.function;
    gpu.reset_epoch++;
    if (!gpu.reset_epoch) gpu.reset_epoch = 1U;

    /* Disable legacy INTx; all queue completions are polled in Ring 3. */
    if (driver_pci_command_update(GPU_DEVICE_CAP, 1U << 10U, 0U) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: PCI command update failed", 0U);
        return -1;
    }
    virtio_caps_t caps = {0};
    if (virtio_find_caps(&caps) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: PCI capabilities rejected", 0U);
        return -1;
    }
    if (virtio_map_caps(&caps, &info) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: capability mapping rejected", 0U);
        return -1;
    }
    if (caps.common_length < 56U) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: common cap too short",
                 caps.common_length);
        return -1;
    }

    if (driver_dma_pool_create(&gpu.dma, GPU_BROKER_CAP, GPU_DEVICE_CAP,
                               GPU_DMA_VIRT, GPU_DMA_PAGES, 512U,
                               DRIVER_DMA_BIDIRECTIONAL,
                               GPU_DMA_ADDRESS_BITS) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: DMA pool setup failed", 0U);
        return -1;
    }
    gpu.next_fence_id = 1U;
    if (virtio_enable_device() != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: feature negotiation failed", 0U);
        return -1;
    }
    if (virtqueue_init() != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: queue setup failed", 0U);
        return -1;
    }
    if (syscall2(SYS_DEVICE_BUS_MASTER, GPU_DEVICE_CAP, 1U) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: bus mastering denied", 0U);
        return -1;
    }
    gpu.device_started = 1;
    mmio_write8((volatile u8 *)gpu.common + 20U,
                VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);
    if (wait_status_bit((volatile u8 *)gpu.common + 20U,
                        VIRTIO_STATUS_DRIVER_OK, 1) != 0)
        return -1;

    if (driver_dma_pool_alloc(&gpu.dma, GPU_PAGE_SIZE, GPU_PAGE_SIZE,
                              &gpu.command_region) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: command buffer allocation failed", 0U);
        return -1;
    }
    if (virtio_read_display() != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: display info request failed", 0U);
        return -1;
    }
    if (virtio_reserve_3d_test_buffers() != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D reservation failed", 0U);
        return -1;
    }
    if (gpu.connected && virtio_read_edid_modes() != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: EDID mode request failed", 0U);
        return -1;
    }
    if (virtio_create_3d_context() != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 3D setup failed", 0U);
        return -1;
    }
    if (virtio_create_surface() != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: surface setup failed", 0U);
        return -1;
    }
    if (gpu.virgl_enabled) {
        gpu.pending_3d_cleanup = 1U;
        gpu.pending_3d_context_cleanup = 1U;
    }
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 2D control queue ready",
             ((u64)gpu.width << 32) | gpu.height);
    return 0;
}

/* Device reset makes every client reference from the old device epoch stale.
 * Clear the per-owner context/resource tables and advance generations so a
 * restarted or reset device cannot alias an old handle. Host resources that
 * were retired rather than unref'd stay in the table until the next full
 * provider lifetime; the client-visible references are gone. */
static void gpu_3d_invalidate_all(void) {
    for (u32 i = 0; i < GPU_3D_CLIENT_CONTEXT_MAX; ++i) {
        gpu_3d_client_context_t *entry = &gpu_3d_contexts[i];
        if (!entry->used) continue;
        entry->used = 0U;
        entry->owner_group = 0U;
        entry->last_fence = 0U;
        entry->generation++;
        if (!entry->generation) entry->generation = 1U;
    }
    for (u32 i = 0; i < GPU_3D_CLIENT_RESOURCE_MAX; ++i) {
        gpu_3d_client_resource_t *entry = &gpu_3d_resources[i];
        if (!entry->used) continue;
        entry->used = 0U;
        entry->owner_group = 0U;
        entry->retired = 1U;
        entry->generation++;
        if (!entry->generation) entry->generation = 1U;
    }
    gpu_3d_next_fence = 1U;
}

static int gpu_shutdown(void) {
    int reset_confirmed = gpu.common == 0;
    if (gpu.common) {
        /* Reset before revoking DMA so the device stops consuming the queue. */
        mmio_write8((volatile u8 *)gpu.common + 20U, 0U);
        u64 deadline = gpu_ticks() + GPU_COMMAND_TIMEOUT_TICKS;
        while (mmio_read8((volatile u8 *)gpu.common + 20U) != 0U &&
               gpu_ticks() < deadline)
            syscall1(SYS_YIELD, 0);
        reset_confirmed = mmio_read8((volatile u8 *)gpu.common + 20U) == 0U;
    }
    if (gpu.device_started) {
        if (syscall2(SYS_DEVICE_BUS_MASTER, GPU_DEVICE_CAP, 0U) == 0)
            gpu.device_started = 0U;
    }
    if (!reset_confirmed || gpu.device_started) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: retaining DMA after failed quiescence", 0U);
        return -1;
    }
    if (gpu.dma.backing.object_cap != UINT64_MAX &&
        driver_dma_pool_destroy(GPU_DEVICE_CAP, &gpu.dma) != 0) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: DMA pool revoke failed; retaining MMIO", 0U);
        return -1;
    }
    if (gpu.mmio.mapped && driver_mmio_mapping_destroy(&gpu.mmio) != 0) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: MMIO unmap failed; retaining mapping", 0U);
        return -1;
    }
    gpu.common = 0;
    gpu.notify = 0;
    gpu.device_config = 0;
    gpu.notify_length = 0;
    gpu.notify_multiplier = 0;
    gpu_3d_invalidate_all();
    gpu.reset_epoch++;
    if (!gpu.reset_epoch) gpu.reset_epoch = 1U;
    return 0;
}

/* ---- GPU information/capability query surface (gpu_info.h) --------------
 *
 * These queries are answerable on the display endpoint without a capability.
 * They report only what this driver can prove. The capability list covers
 * driver-owned paths; OpenGL/GLES/EGL and the software fallback are
 * userspace/platform layers and are not claimed here. A missing entry is
 * "no opinion", not "supported".
 */
static const u8 gpu_info_capability_ids[] = {
    OS_GPU_CAP_DISPLAY,
    OS_GPU_CAP_RENDER_2D_ACCEL,
    OS_GPU_CAP_RENDER_3D,
    OS_GPU_CAP_VULKAN,
    OS_GPU_CAP_DMABUF,
    OS_GPU_CAP_VSYNC,
    OS_GPU_CAP_PAGE_FLIP,
    OS_GPU_CAP_MULTI_OUTPUT,
    OS_GPU_CAP_HOTPLUG,
    OS_GPU_CAP_EDID,
    OS_GPU_CAP_ROTATION,
    OS_GPU_CAP_SCALING,
    OS_GPU_CAP_BRIGHTNESS,
    OS_GPU_CAP_COLOR_MANAGEMENT,
    OS_GPU_CAP_HARDWARE_CURSOR,
    OS_GPU_CAP_RESET,
    OS_GPU_CAP_POWER_MANAGEMENT,
    OS_GPU_CAP_HYBRID_GRAPHICS,
    OS_GPU_CAP_PROCESS_ISOLATION,
    OS_GPU_CAP_SHARED_MEMORY,
    OS_GPU_CAP_DMA_IOMMU,
    OS_GPU_CAP_VIDEO_DECODE,
    OS_GPU_CAP_VIDEO_ENCODE,
    OS_GPU_CAP_FENCE_TIMEOUT,
    OS_GPU_CAP_KMS_MODESET,
};
#define GPU_INFO_CAPABILITY_COUNT \
    ((u32)(sizeof(gpu_info_capability_ids) / sizeof(gpu_info_capability_ids[0])))

static void gpu_info_capability_at(u32 ordinal, int gpu_ready, u8 *capability_id,
                                   u8 *status, u8 *reason, u32 *detail) {
    u8 id = gpu_info_capability_ids[ordinal];
    u8 state = OS_GPU_CAP_STATUS_UNSUPPORTED;
    u8 why = OS_GPU_REASON_NOT_IMPLEMENTED;
    u32 info = 0U;
    switch (id) {
    case OS_GPU_CAP_DISPLAY:
        if (gpu_ready) {
            state = OS_GPU_CAP_STATUS_SUPPORTED;
            why = OS_GPU_REASON_NONE;
            info = gpu.connected ? 1U : 0U;
        } else {
            why = OS_GPU_REASON_DRIVER_FAILED;
        }
        break;
    case OS_GPU_CAP_RENDER_2D_ACCEL:
        if (gpu_ready) {
            state = OS_GPU_CAP_STATUS_SUPPORTED;
            why = OS_GPU_REASON_NONE;
        } else {
            why = OS_GPU_REASON_DRIVER_FAILED;
        }
        break;
    case OS_GPU_CAP_RENDER_3D:
        if (!gpu_ready)
            why = OS_GPU_REASON_DRIVER_FAILED;
        else if (gpu.virgl_enabled && gpu.context_created) {
            state = OS_GPU_CAP_STATUS_EXPERIMENTAL;
            why = OS_GPU_REASON_PARTIAL_IMPLEMENTATION;
            info = (gpu.capset_id << 16) | gpu.capset_version;
        } else
            why = OS_GPU_REASON_NOT_IMPLEMENTED;
        break;
    case OS_GPU_CAP_VULKAN:
        why = gpu_ready ? OS_GPU_REASON_NOT_IMPLEMENTED
                        : OS_GPU_REASON_DRIVER_FAILED;
        break;
    case OS_GPU_CAP_DMABUF:
        if (!gpu_ready)
            why = OS_GPU_REASON_DRIVER_FAILED;
        else {
            state = OS_GPU_CAP_STATUS_EXPERIMENTAL;
            why = OS_GPU_REASON_PARTIAL_IMPLEMENTATION;
        }
        break;
    case OS_GPU_CAP_VSYNC:
        why = gpu_ready ? OS_GPU_REASON_NOT_IMPLEMENTED
                        : OS_GPU_REASON_DRIVER_FAILED;
        break;
    case OS_GPU_CAP_PAGE_FLIP:
        if (!gpu_ready)
            why = OS_GPU_REASON_DRIVER_FAILED;
        else {
            state = OS_GPU_CAP_STATUS_EXPERIMENTAL;
            why = OS_GPU_REASON_PARTIAL_IMPLEMENTATION;
        }
        break;
    case OS_GPU_CAP_MULTI_OUTPUT:
        why = gpu_ready ? OS_GPU_REASON_NOT_IMPLEMENTED
                        : OS_GPU_REASON_DRIVER_FAILED;
        break;
    case OS_GPU_CAP_HOTPLUG:
        if (!gpu_ready)
            why = OS_GPU_REASON_DRIVER_FAILED;
        else {
            state = OS_GPU_CAP_STATUS_EXPERIMENTAL;
            why = OS_GPU_REASON_SIMULATION_ONLY;
        }
        break;
    case OS_GPU_CAP_EDID:
        if (!gpu_ready)
            why = OS_GPU_REASON_DRIVER_FAILED;
        else if (!gpu.edid_enabled)
            why = OS_GPU_REASON_NOT_EXPOSED;
        else if (gpu.edid_bytes) {
            state = OS_GPU_CAP_STATUS_SUPPORTED;
            why = OS_GPU_REASON_NONE;
            info = gpu.edid_bytes;
        } else
            why = OS_GPU_REASON_NOT_VALIDATED;
        break;
    case OS_GPU_CAP_ROTATION:
    case OS_GPU_CAP_SCALING:
        why = gpu_ready ? OS_GPU_REASON_NOT_IMPLEMENTED
                        : OS_GPU_REASON_DRIVER_FAILED;
        break;
    case OS_GPU_CAP_BRIGHTNESS:
    case OS_GPU_CAP_COLOR_MANAGEMENT:
    case OS_GPU_CAP_HARDWARE_CURSOR:
    case OS_GPU_CAP_VIDEO_DECODE:
    case OS_GPU_CAP_VIDEO_ENCODE:
        why = gpu_ready ? OS_GPU_REASON_NOT_IMPLEMENTED
                        : OS_GPU_REASON_DRIVER_FAILED;
        break;
    case OS_GPU_CAP_RESET:
        if (gpu_ready) {
            state = OS_GPU_CAP_STATUS_EXPERIMENTAL;
            why = OS_GPU_REASON_PARTIAL_IMPLEMENTATION;
        } else {
            why = OS_GPU_REASON_DRIVER_FAILED;
        }
        break;
    case OS_GPU_CAP_POWER_MANAGEMENT:
        why = gpu_ready ? OS_GPU_REASON_NOT_IMPLEMENTED
                        : OS_GPU_REASON_DRIVER_FAILED;
        break;
    case OS_GPU_CAP_HYBRID_GRAPHICS:
        why = OS_GPU_REASON_DEVICE_UNSUPPORTED;
        break;
    case OS_GPU_CAP_PROCESS_ISOLATION:
        if (!gpu_ready)
            why = OS_GPU_REASON_DRIVER_FAILED;
        else {
            state = OS_GPU_CAP_STATUS_EXPERIMENTAL;
            why = OS_GPU_REASON_PARTIAL_IMPLEMENTATION;
        }
        break;
    case OS_GPU_CAP_SHARED_MEMORY:
#if defined(__aarch64__)
        why = OS_GPU_REASON_NOT_EXPOSED;
#else
        if (gpu_ready) {
            state = OS_GPU_CAP_STATUS_SUPPORTED;
            why = OS_GPU_REASON_NONE;
        } else {
            why = OS_GPU_REASON_DRIVER_FAILED;
        }
#endif
        break;
    case OS_GPU_CAP_DMA_IOMMU:
        if (gpu_ready) {
            state = OS_GPU_CAP_STATUS_SUPPORTED;
            why = OS_GPU_REASON_NONE;
        } else {
            why = OS_GPU_REASON_DRIVER_FAILED;
        }
        break;
    case OS_GPU_CAP_FENCE_TIMEOUT:
        if (gpu_ready) {
            state = OS_GPU_CAP_STATUS_SUPPORTED;
            why = OS_GPU_REASON_NONE;
        } else {
            why = OS_GPU_REASON_DRIVER_FAILED;
        }
        break;
    case OS_GPU_CAP_KMS_MODESET:
        if (gpu_ready) {
            state = OS_GPU_CAP_STATUS_EXPERIMENTAL;
            why = OS_GPU_REASON_PARTIAL_IMPLEMENTATION;
        } else {
            why = OS_GPU_REASON_DRIVER_FAILED;
        }
        break;
    default:
        break;
    }
    *capability_id = id;
    *status = state;
    *reason = why;
    *detail = info;
}

static u8 gpu_info_device_state(int gpu_ready) {
    if (!gpu_ready) return OS_GPU_DEVICE_STATE_FAILED;
    /* A ready driver with no connected scanout is active with a documented
     * loss of function; start-up fallback treats it as DEGRADED, not as a
     * clean GPU display. */
    return gpu.connected ? OS_GPU_DEVICE_STATE_INITIALIZED
                         : OS_GPU_DEVICE_STATE_DEGRADED;
}

static u32 gpu_info_provider_flags(int gpu_ready) {
    u32 flags = OS_GPU_INFO_PROVIDER_FLAG_RESET;
    if (gpu_ready) {
        flags |= OS_GPU_INFO_PROVIDER_FLAG_DISPLAY |
                 OS_GPU_INFO_PROVIDER_FLAG_MODESET |
                 OS_GPU_INFO_PROVIDER_FLAG_HOTPLUG;
        if (gpu.edid_enabled) flags |= OS_GPU_INFO_PROVIDER_FLAG_EDID;
        if (gpu.virgl_enabled)
            flags |= OS_GPU_INFO_PROVIDER_FLAG_3D_ENDPOINT;
#if !defined(__aarch64__)
        flags |= OS_GPU_INFO_PROVIDER_FLAG_SHARED_DMA;
#endif
    }
    return flags;
}

static u64 gpu_info_reply_label(u64 request_label) {
    switch (request_label) {
    case OS_GPU_INFO_INFO_REQUEST_LABEL: return OS_GPU_INFO_INFO_REPLY_LABEL;
    case OS_GPU_INFO_DEVICE_REQUEST_LABEL: return OS_GPU_INFO_DEVICE_REPLY_LABEL;
    case OS_GPU_INFO_DRIVER_REQUEST_LABEL: return OS_GPU_INFO_DRIVER_REPLY_LABEL;
    case OS_GPU_INFO_MEMORY_REQUEST_LABEL: return OS_GPU_INFO_MEMORY_REPLY_LABEL;
    case OS_GPU_INFO_CAPABILITY_AT_REQUEST_LABEL:
        return OS_GPU_INFO_CAPABILITY_AT_REPLY_LABEL;
    case OS_GPU_INFO_CONNECTOR_AT_REQUEST_LABEL:
        return OS_GPU_INFO_CONNECTOR_AT_REPLY_LABEL;
    case OS_GPU_INFO_DISPLAY_STATE_REQUEST_LABEL:
        return OS_GPU_INFO_DISPLAY_STATE_REPLY_LABEL;
    case OS_GPU_INFO_LOCATION_REQUEST_LABEL:
        return OS_GPU_INFO_LOCATION_REPLY_LABEL;
    default: return 0ULL;
    }
}

static u32 gpu_info_location(char *out, u32 capacity) {
    static const char hex[] = "0123456789abcdef";
    u32 length = 0U;
    const char *prefix = "pci:";
    for (u32 i = 0; prefix[i] && length + 1U < capacity; ++i)
        out[length++] = prefix[i];
    for (u32 i = 0; i < 4U && length + 1U < capacity; ++i)
        out[length++] = '0';
    if (length + 1U < capacity) out[length++] = ':';
    out[length++] = hex[(gpu.pci_bus >> 4) & 0xFU];
    out[length++] = hex[gpu.pci_bus & 0xFU];
    if (length + 1U < capacity) out[length++] = ':';
    out[length++] = hex[(gpu.pci_device >> 4) & 0xFU];
    out[length++] = hex[gpu.pci_device & 0xFU];
    if (length + 1U < capacity) out[length++] = '.';
    out[length++] = hex[gpu.pci_function & 0xFU];
    if (length < capacity) out[length++] = '\0';
    return length;
}

static int gpu_info_request(ipc_msg_t *request, int gpu_ready) {
    if (!request) return OS_GPU_INFO_STATUS_INVALID;
    u64 request_label = request->label;
    u64 reply_label = gpu_info_reply_label(request_label);
    if (!reply_label) return OS_GPU_INFO_STATUS_INVALID;
    int status = OS_GPU_INFO_STATUS_INVALID;
    u64 arg1 = request->data[1];
    u64 arg2 = request->data[2];
    request->data[1] = 0U;
    request->data[2] = 0U;
    if (request->cap_handle == -1 && request->cap_flags == 0U &&
        request->cap_rights == 0U && request->reserved == 0U &&
        request->data[0] == os_gpu_info_request_data()) {
        switch (request_label) {
        case OS_GPU_INFO_INFO_REQUEST_LABEL:
            if (!arg1 && !arg2) {
                request->data[1] = os_gpu_info_pack_counts(
                    GPU_INFO_CAPABILITY_COUNT, gpu_ready ? 1U : 0U);
                request->data[2] = os_gpu_info_pack_provider(
                    gpu_info_provider_flags(gpu_ready),
                    gpu.reset_epoch ? gpu.reset_epoch : 1U);
                status = OS_GPU_INFO_STATUS_OK;
            }
            break;
        case OS_GPU_INFO_DEVICE_REQUEST_LABEL:
            if (!arg1 && !arg2) {
                request->data[1] = os_gpu_info_pack_identity(
                    (u16)gpu.pci_vendor_id, (u16)gpu.pci_device_id,
                    (u16)gpu.pci_subsystem_vendor_id,
                    (u16)gpu.pci_subsystem_device_id);
                request->data[2] = os_gpu_info_pack_bus(
                    (u8)gpu.pci_revision, OS_GPU_BUS_PCI,
                    gpu_info_device_state(gpu_ready), (u8)gpu.pci_function,
                    0U, (u8)gpu.pci_bus, (u8)gpu.pci_device);
                status = OS_GPU_INFO_STATUS_OK;
            }
            break;
        case OS_GPU_INFO_DRIVER_REQUEST_LABEL:
            if (!arg1 && !arg2) {
                request->data[1] = os_gpu_info_pack_driver(
                    OS_GPU_DRIVER_VIRTIO_GPU, 0x00010000U,
                    gpu_info_device_state(gpu_ready),
                    OS_GPU_INFO_DRIVER_FLAG_NATIVE);
                request->data[2] = os_gpu_info_pack_firmware(0U, 0U);
                status = OS_GPU_INFO_STATUS_OK;
            }
            break;
        case OS_GPU_INFO_MEMORY_REQUEST_LABEL:
            if (arg1 >= OS_GPU_MEMORY_VRAM &&
                arg1 <= OS_GPU_MEMORY_SHARED) {
                /* The host VRAM size is not exposed by this 2D device and the
                 * driver does not own system memory. Zero total means
                 * "not exposed", not zero bytes installed. */
                request->data[1] = 0U;
                request->data[2] = 0U;
                status = OS_GPU_INFO_STATUS_OK;
            }
            break;
        case OS_GPU_INFO_CAPABILITY_AT_REQUEST_LABEL:
            if (arg1 < GPU_INFO_CAPABILITY_COUNT) {
                u8 capability_id = 0U, cap_status = 0U, reason = 0U;
                u32 detail = 0U;
                gpu_info_capability_at((u32)arg1, gpu_ready,
                                       &capability_id, &cap_status, &reason,
                                       &detail);
                request->data[1] = os_gpu_info_capability_head(
                    capability_id, cap_status, reason,
                    OS_GPU_INFO_CAP_FLAG_RUNTIME);
                request->data[2] = detail;
                status = OS_GPU_INFO_STATUS_OK;
            } else {
                status = OS_GPU_INFO_STATUS_NOT_FOUND;
            }
            break;
        case OS_GPU_INFO_CONNECTOR_AT_REQUEST_LABEL: {
            u32 connector_count = gpu_ready ? 1U : 0U;
            if (arg1 < connector_count) {
                u8 flags = OS_GPU_CONNECTOR_FLAG_HOTPLUGGABLE;
                if (gpu.connected)
                    flags |= OS_GPU_CONNECTOR_FLAG_CONNECTED |
                             OS_GPU_CONNECTOR_FLAG_PRIMARY;
                if (gpu.edid_bytes)
                    flags |= OS_GPU_CONNECTOR_FLAG_EDID_VALID;
                request->data[1] = os_gpu_info_pack_connector(
                    0U, OS_GPU_CONNECTOR_TYPE_VIRTUAL, flags);
                request->data[2] = os_gpu_info_pack_connector_modes(
                    (u32)(gpu.mode_count & 0xFFFFU),
                    (u32)(gpu.edid_bytes & 0xFFFFU), gpu.current_mode_index);
                status = OS_GPU_INFO_STATUS_OK;
            } else {
                status = OS_GPU_INFO_STATUS_NOT_FOUND;
            }
            break;
        }
        case OS_GPU_INFO_DISPLAY_STATE_REQUEST_LABEL:
            if (!arg1 && !arg2) {
                request->data[1] = os_gpu_info_pack_dimensions(
                    gpu_ready && gpu.connected ? gpu.width : 0U,
                    gpu_ready && gpu.connected ? gpu.height : 0U);
                request->data[2] = os_gpu_info_pack_display_state(
                    gpu_ready && gpu.connected
                        ? OS_GPU_DISPLAY_PATH_GPU_PROVIDER
                        : OS_GPU_DISPLAY_PATH_NONE,
                    0U, OS_GPU_DISPLAY_REASON_NONE,
                    gpu_info_provider_flags(gpu_ready));
                status = OS_GPU_INFO_STATUS_OK;
            }
            break;
        case OS_GPU_INFO_LOCATION_REQUEST_LABEL:
            if (!arg2) {
                char location[OS_GPU_INFO_MAX_LOCATION_BYTES];
                u32 bytes = gpu_info_location(location, sizeof(location));
                u32 chunk = (u32)arg1;
                if (chunk < OS_GPU_INFO_MAX_LOCATION_BYTES / 8U) {
                    u32 offset = chunk * 8U;
                    if (offset >= bytes) {
                        status = OS_GPU_INFO_STATUS_NOT_FOUND;
                    } else {
                        u32 remaining = bytes - offset;
                        u32 written = remaining > 8U ? 8U : remaining;
                        u64 data = 0U;
                        for (u32 i = 0; i < 8U; ++i)
                            data |= (u64)(i < written
                                              ? (u8)location[offset + i]
                                              : 0U)
                                    << (8U * i);
                        request->data[1] =
                            os_gpu_info_pack_location(bytes, written);
                        request->data[2] = data;
                        status = OS_GPU_INFO_STATUS_OK;
                    }
                }
            }
            break;
        default:
            break;
        }
    }
    request->data[0] = os_gpu_info_pack_status(status);
    request->label = reply_label;
    return status;
}

void _start(void) {
    int gpu_ready = virtio_gpu_start() == 0;
    if (gpu_ready) gpu_3d_query_selftest();
    if (gpu_ready) gpu_3d_blob_selftest();
    if (!gpu_ready) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: initialization rejected",
                 0U);
        gpu_shutdown();
    }

    for (;;) {
        ipc_msg_t request = {0};
        request.cap_handle = -1;
        if (gpu_ready) {
#ifdef OS_VIRTIO_GPU_TEST_HOTPLUG
            gpu_test_hotplug_poll();
#endif
            (void)virtio_refresh_display();
            if (gpu.queue_faulted || gpu.provider_failed) {
                gpu_ready = 0;
                (void)gpu_shutdown();
            }
        }
        int endpoint_cap = (int)GPU_ENDPOINT_CAP;
        int64_t receive = (int64_t)syscall2(SYS_EP_TRY_RECV, GPU_ENDPOINT_CAP,
                                           (u64)(uintptr_t)&request);
        if (receive != 0) {
            /* Keep display latency first; only poll the render endpoint when
             * the display endpoint has no queued request. */
            request = (ipc_msg_t){0};
            request.cap_handle = -1;
            receive = (int64_t)syscall2(SYS_EP_TRY_RECV,
                                        GPU_RENDER_ENDPOINT_CAP,
                                        (u64)(uintptr_t)&request);
            if (receive == 0) endpoint_cap = (int)GPU_RENDER_ENDPOINT_CAP;
        }
        if (receive != 0) {
            /* Poll device configuration at most once per tick while idle. */
            (void)syscall1(SYS_SLEEP_TICKS, receive == -2 ? 1U : 10U);
            continue;
        }
        int render_endpoint = endpoint_cap == (int)GPU_RENDER_ENDPOINT_CAP;
        u64 request_label = request.label;
        int query_opcode = !render_endpoint && request_label ==
            OS_GPU_OUTPUT_QUERY_REQUEST_LABEL;
        int present_opcode = !render_endpoint && request_label ==
            OS_GPU_OUTPUT_PRESENT_REQUEST_LABEL;
        int v2_info_opcode = !render_endpoint && request_label ==
            OS_GPU_OUTPUT_V2_INFO_REQUEST_LABEL;
        int v2_output_opcode = !render_endpoint && request_label ==
            OS_GPU_OUTPUT_V2_OUTPUT_AT_REQUEST_LABEL;
        int v2_mode_opcode = !render_endpoint && request_label ==
            OS_GPU_OUTPUT_V2_MODE_AT_REQUEST_LABEL;
        int v2_set_mode_opcode = !render_endpoint && request_label ==
            OS_GPU_OUTPUT_V2_SET_MODE_REQUEST_LABEL;
        int v2_present_opcode = !render_endpoint && request_label ==
            OS_GPU_OUTPUT_V2_PRESENT_REQUEST_LABEL;
        /* Read-only capability queries are safe on either endpoint the
         * provider grants; they never carry a capability or grant authority. */
        int gpu_info_opcode =
            gpu_info_reply_label(request_label) != 0ULL;
        int gpu3d_info_opcode = render_endpoint && request_label ==
            OS_GPU_3D_INFO_REQUEST_LABEL;
        int gpu3d_capset_info_opcode = render_endpoint && request_label ==
            OS_GPU_3D_CAPSET_INFO_REQUEST_LABEL;
        int gpu3d_capset_blob_opcode = render_endpoint && request_label ==
            OS_GPU_3D_CAPSET_BLOB_REQUEST_LABEL;
        int gpu3d_context_create_opcode = render_endpoint && request_label ==
            OS_GPU_3D_CONTEXT_CREATE_REQUEST_LABEL;
        int gpu3d_context_destroy_opcode = render_endpoint && request_label ==
            OS_GPU_3D_CONTEXT_DESTROY_REQUEST_LABEL;
        int gpu3d_session_close_opcode = render_endpoint && request_label ==
            OS_GPU_3D_SESSION_CLOSE_REQUEST_LABEL;
        int gpu3d_resource_create_opcode = render_endpoint && request_label ==
            OS_GPU_3D_RESOURCE_CREATE_REQUEST_LABEL;
        int gpu3d_resource_attach_opcode = render_endpoint && request_label ==
            OS_GPU_3D_RESOURCE_ATTACH_REQUEST_LABEL;
        int gpu3d_resource_info_opcode = render_endpoint && request_label ==
            OS_GPU_3D_RESOURCE_INFO_REQUEST_LABEL;
        int gpu3d_resource_destroy_opcode = render_endpoint && request_label ==
            OS_GPU_3D_RESOURCE_DESTROY_REQUEST_LABEL;
        int gpu3d_execbuffer_opcode = render_endpoint && request_label ==
            OS_GPU_3D_EXECBUFFER_REQUEST_LABEL;
        int gpu3d_fence_wait_opcode = render_endpoint && request_label ==
            OS_GPU_3D_FENCE_WAIT_REQUEST_LABEL;
        int gpu3d_transfer_to_host_opcode = render_endpoint &&
            request_label == OS_GPU_3D_TRANSFER_TO_HOST_REQUEST_LABEL;
        int gpu3d_transfer_from_host_opcode = render_endpoint &&
            request_label == OS_GPU_3D_TRANSFER_FROM_HOST_REQUEST_LABEL;
        int gpu3d_opcode = gpu3d_info_opcode || gpu3d_capset_info_opcode ||
            gpu3d_capset_blob_opcode || gpu3d_context_create_opcode ||
            gpu3d_context_destroy_opcode || gpu3d_session_close_opcode ||
            gpu3d_resource_create_opcode || gpu3d_resource_attach_opcode ||
            gpu3d_resource_info_opcode || gpu3d_resource_destroy_opcode ||
            gpu3d_execbuffer_opcode || gpu3d_fence_wait_opcode ||
            gpu3d_transfer_to_host_opcode ||
            gpu3d_transfer_from_host_opcode;
        int v2_control_opcode = v2_info_opcode || v2_output_opcode ||
            v2_mode_opcode || v2_set_mode_opcode;
        int query = query_opcode &&
            request.cap_handle == -1 && request.cap_flags == 0U &&
            request.cap_rights == 0U && request.reserved == 0U &&
            request.data[0] == os_gpu_output_query_request_data() &&
            request.data[1] == 0U && request.data[2] == 0U;
        int status = OS_GPU_OUTPUT_V2_STATUS_INVALID;
        if (query_opcode) {
            status = query && gpu_ready && gpu.connected ? 0 : -1;
        } else if (present_opcode) {
            status = gpu_ready ? gpu_present_request(&request) : -1;
        } else if (v2_control_opcode) {
            status = gpu_v2_control_request(&request, gpu_ready);
        } else if (v2_present_opcode) {
            status = gpu_ready ? gpu_v2_present_request(&request)
                               : OS_GPU_OUTPUT_V2_STATUS_ERROR;
        } else if (gpu_info_opcode) {
            status = gpu_info_request(&request, gpu_ready);
        } else if (gpu3d_info_opcode) {
            status = gpu_3d_info_request(&request, gpu_ready);
        } else if (gpu3d_capset_info_opcode) {
            status = gpu_3d_capset_info_request(&request, gpu_ready);
        } else if (gpu3d_capset_blob_opcode) {
            status = gpu_3d_capset_blob_request(&request, gpu_ready);
        } else if (gpu3d_context_create_opcode) {
            status = gpu_3d_context_create_request(&request, gpu_ready);
        } else if (gpu3d_context_destroy_opcode) {
            status = gpu_3d_context_destroy_request(&request, gpu_ready);
        } else if (gpu3d_session_close_opcode) {
            status = gpu_3d_session_close_request(&request, gpu_ready);
        } else if (gpu3d_resource_create_opcode) {
            status = gpu_3d_resource_create_request(&request, gpu_ready);
        } else if (gpu3d_resource_attach_opcode) {
            status = gpu_3d_resource_attach_request(&request, gpu_ready);
        } else if (gpu3d_resource_info_opcode) {
            status = gpu_3d_resource_info_request(&request, gpu_ready);
        } else if (gpu3d_resource_destroy_opcode) {
            status = gpu_3d_resource_destroy_request(&request, gpu_ready);
        } else if (gpu3d_execbuffer_opcode) {
            status = gpu_3d_execbuffer_request(&request, gpu_ready);
        } else if (gpu3d_fence_wait_opcode) {
            status = gpu_3d_fence_wait_request(&request, gpu_ready);
        } else if (gpu3d_transfer_to_host_opcode) {
            status = gpu_3d_transfer_request(&request, gpu_ready, 0);
        } else if (gpu3d_transfer_from_host_opcode) {
            status = gpu_3d_transfer_request(&request, gpu_ready, 1);
        }
        if (gpu_ready && (gpu.queue_faulted || gpu.provider_failed)) {
            gpu_ready = 0;
            (void)gpu_shutdown();
        }
        /* A DMA mapping is derived from the exact MemoryObject capability
         * used to create it. Keep the attach request's cap valid for the
         * resource lifetime; revoking it would unmap the backing behind the
         * device. */
        int keep_request_cap = gpu3d_resource_attach_opcode &&
            status == OS_GPU_3D_STATUS_OK;
        if (request.cap_handle >= 0 && !keep_request_cap)
            (void)syscall2(SYS_CAP_REVOKE,
                           (u64)(u32)request.cap_handle,
                           GPU_CAP_REVOKE_MASK);
        if (query_opcode) {
            request.label = OS_GPU_OUTPUT_QUERY_REPLY_LABEL;
        } else if (present_opcode) {
            request.label = OS_GPU_OUTPUT_PRESENT_REPLY_LABEL;
        } else if (v2_info_opcode) {
            request.label = OS_GPU_OUTPUT_V2_INFO_REPLY_LABEL;
        } else if (v2_output_opcode) {
            request.label = OS_GPU_OUTPUT_V2_OUTPUT_AT_REPLY_LABEL;
        } else if (v2_mode_opcode) {
            request.label = OS_GPU_OUTPUT_V2_MODE_AT_REPLY_LABEL;
        } else if (v2_set_mode_opcode) {
            request.label = OS_GPU_OUTPUT_V2_SET_MODE_REPLY_LABEL;
        } else if (v2_present_opcode) {
            request.label = OS_GPU_OUTPUT_V2_PRESENT_REPLY_LABEL;
        } else if (gpu3d_info_opcode) {
            request.label = OS_GPU_3D_INFO_REPLY_LABEL;
        } else if (gpu3d_capset_info_opcode) {
            request.label = OS_GPU_3D_CAPSET_INFO_REPLY_LABEL;
        } else if (gpu3d_capset_blob_opcode) {
            request.label = OS_GPU_3D_CAPSET_BLOB_REPLY_LABEL;
        } else if (gpu3d_context_create_opcode) {
            request.label = OS_GPU_3D_CONTEXT_CREATE_REPLY_LABEL;
        } else if (gpu3d_context_destroy_opcode) {
            request.label = OS_GPU_3D_CONTEXT_DESTROY_REPLY_LABEL;
        } else if (gpu3d_session_close_opcode) {
            request.label = OS_GPU_3D_SESSION_CLOSE_REPLY_LABEL;
        } else if (gpu3d_resource_create_opcode) {
            request.label = OS_GPU_3D_RESOURCE_CREATE_REPLY_LABEL;
        } else if (gpu3d_resource_attach_opcode) {
            request.label = OS_GPU_3D_RESOURCE_ATTACH_REPLY_LABEL;
        } else if (gpu3d_resource_info_opcode) {
            request.label = OS_GPU_3D_RESOURCE_INFO_REPLY_LABEL;
        } else if (gpu3d_resource_destroy_opcode) {
            request.label = OS_GPU_3D_RESOURCE_DESTROY_REPLY_LABEL;
        } else if (gpu3d_execbuffer_opcode) {
            request.label = OS_GPU_3D_EXECBUFFER_REPLY_LABEL;
        } else if (gpu3d_fence_wait_opcode) {
            request.label = OS_GPU_3D_FENCE_WAIT_REPLY_LABEL;
        } else if (gpu3d_transfer_to_host_opcode) {
            request.label = OS_GPU_3D_TRANSFER_TO_HOST_REPLY_LABEL;
        } else if (gpu3d_transfer_from_host_opcode) {
            request.label = OS_GPU_3D_TRANSFER_FROM_HOST_REPLY_LABEL;
        }
        request.data[0] = gpu_info_opcode
            ? os_gpu_info_pack_status(status)
            : (gpu3d_opcode
                ? os_gpu_3d_pack_status(status)
                : (v2_control_opcode || v2_present_opcode
                    ? os_gpu_output_v2_pack_status(status)
                    : os_gpu_output_pack_status(status)));
        if (query_opcode) {
            request.data[1] = status == 0
                ? os_gpu_output_pack_dimensions(gpu.width, gpu.height) : 0U;
            request.data[2] = status == 0
                ? os_gpu_output_pack_format_limit(
                      OS_GPU_OUTPUT_PIXEL_FORMAT_XRGB8888,
                      gpu.max_frame_bytes)
                : 0U;
        } else if (present_opcode) {
            request.data[1] = os_gpu_output_present_sequence(request.data[2]);
            request.data[2] = 0U;
        } else if (v2_present_opcode) {
            request.data[1] = os_gpu_output_present_sequence(request.data[2]);
            request.data[2] = 0U;
        } else if (v2_info_opcode && status == OS_GPU_OUTPUT_V2_STATUS_OK) {
            /* data[1..2] were populated by gpu_v2_control_request(). */
        } else if (v2_output_opcode &&
                   status == OS_GPU_OUTPUT_V2_STATUS_OK) {
            /* data[1..2] were populated by gpu_v2_control_request(). */
        } else if ((v2_mode_opcode || v2_set_mode_opcode) &&
                   status == OS_GPU_OUTPUT_V2_STATUS_OK) {
            /* data[1..2] were populated by gpu_v2_control_request(). */
        } else if (v2_control_opcode) {
            request.data[1] = 0U;
            request.data[2] = 0U;
        } else if (gpu_info_opcode) {
            /* gpu_info_request() populated data[1..2] or zeroed them on a
             * validation failure. */
        } else if (gpu3d_opcode) {
            if (status != OS_GPU_3D_STATUS_OK) {
                request.data[1] = 0U;
                request.data[2] = 0U;
            }
        } else if (!query_opcode) {
            request.data[1] = 0U;
            request.data[2] = 0U;
        }
        request.cap_handle = -1;
        request.cap_rights = 0;
        request.cap_flags = 0;
        request.reserved = 0;
        if (syscall2(SYS_EP_REPLY, (u64)(u32)endpoint_cap,
                     (u64)(uintptr_t)&request) != 0)
            syscall1(SYS_YIELD, 0U);
        if (gpu.pending_3d_cleanup && gpu.first_present_logged) {
            gpu.pending_3d_cleanup = 0U;
            if (gpu_ready) {
                int cleanup_failed = 0;
                if (virtio_test_3d_clear() != 0) cleanup_failed = 1;
                if (virtio_test_3d_extended_command() != 0)
                    cleanup_failed = 1;
                if (virtio_test_3d_upload() != 0) cleanup_failed = 1;
                if (virtio_test_3d_blit() != 0) cleanup_failed = 1;
                if (virtio_test_3d_shaders() != 0) cleanup_failed = 1;
                if (virtio_test_3d_draw() != 0) cleanup_failed = 1;
                if (virtio_test_3d_negative() != 0) cleanup_failed = 1;
                if (virtio_cleanup_test_3d_resource() != 0) cleanup_failed = 1;
                if (cleanup_failed) gpu.provider_failed = 1U;
            }
        }
        if (gpu.pending_3d_context_cleanup && gpu.first_present_logged) {
            gpu.pending_3d_context_cleanup = 0U;
            if (gpu_ready && virtio_cleanup_test_3d_context() != 0)
                gpu.provider_failed = 1U;
        }
    }
}

_Static_assert(sizeof(gpu_ctrl_header_t) == 24,
               "VirtIO-GPU control header layout changed");
_Static_assert(sizeof(gpu_mode_t) == 12,
               "VirtIO-GPU mode table layout changed");
_Static_assert(GPU_MAX_MODES <= OS_GPU_OUTPUT_V2_MAX_MODES,
               "VirtIO-GPU mode count exceeds GPU Output ABI v2");
_Static_assert(sizeof(gpu_get_edid_t) == 32,
               "VirtIO-GPU EDID request layout changed");
_Static_assert(sizeof(gpu_edid_response_t) == 1056,
               "VirtIO-GPU EDID response layout changed");
_Static_assert(sizeof(gpu_display_one_t) == 24,
               "VirtIO-GPU scanout descriptor layout changed");
_Static_assert(sizeof(virtq_desc_t) == 16,
               "VirtIO descriptor layout changed");
