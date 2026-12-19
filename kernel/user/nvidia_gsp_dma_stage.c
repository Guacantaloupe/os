/* Bounded NVIDIA Ada GSP/UCODES/boot-asset firmware DMA staging preflight.
 *
 * This is a native Ring 3 service, not a Linux .ko runner. It binds only to
 * the RTX 4060 Laptop profile (10de:28a0 / class 030000), reads the paired
 * manifest-installed read-only GSP and UCODES firmware objects plus the exact
 * validated AD102-family bootloader, booter_load, and booter_unload firmware
 * objects selected for AD107 by the upstream nvidia/ad107 -> ad102 alias,
 * validates the GSP ELF, bootloader descriptor, and booter load descriptors,
 * copies
 * .fwimage, .fwsignature_ad10x, the raw bootloader payload, and the embedded
 * booter ucode images into brokered MemoryObjects, and maps the immutable
 * UCODES object directly for device reads. It maps all ranges device-read-only through
 * the Device DMA capability, synchronizes them, then tears down every mapping.
 * UCODES remains opaque; the booter assets are structurally parsed into a
 * CPU-only SEC2 BOOT_FROM_HS handoff descriptor with a fuse-selected
 * signature-patch plan, but nothing is executed. The only hardware
 * observation is one kernel-mediated read of the pinned SEC2 ucode fuse dword
 * for this exact device; the derived version selects a signature but does not
 * authenticate it. The service has no PCI write right, though the kernel may
 * set only Memory Space Enable inside that exact accessor when it is clear.
 * The service never maps or writes GPU MMIO, resets Falcon, executes firmware,
 * and never enables Bus Master.
 */

#include "../include/abi/syscall.h"
#include "driver_dma.h"
#include "driver_pci.h"
#include "nvidia_gsp_boot_prepare.h"
#include "nvidia_gsp_boot_handoff.h"

#include "nvidia_gsp_dma_stage_profile.h"

#define NVIDIA_VENDOR_ID 0x10DEU
#define NVIDIA_DEVICE_ID 0x28A0U
#define NVIDIA_DISPLAY_CLASS 0x030000U
/* Manifest resource order is load-bearing and must match the builder:
 * 0 PCI Device, 1 GSP, 2 UCODES, 3 bootloader, 4 booter_load,
 * 5 booter_unload, 6 Memory Broker. */
#define NVIDIA_DEVICE_CAP 0U
#define NVIDIA_GSP_FIRMWARE_CAP 1U
#define NVIDIA_UCODES_FIRMWARE_CAP 2U
#define NVIDIA_BOOTLOADER_FIRMWARE_CAP 3U
#define NVIDIA_BOOTER_LOAD_FIRMWARE_CAP 4U
#define NVIDIA_BOOTER_UNLOAD_FIRMWARE_CAP 5U
#define NVIDIA_MEMORY_BROKER_CAP 6U
#define NVIDIA_DMA_ADDRESS_BITS 48U
#define NVIDIA_PAGE_SIZE 4096U
/* NVIDIA/open-gpu-kernel-modules 620.85.02, generated AD107 HAL table:
 * fwHeapParamBaseSize=8 MiB and fwHeapParamUcodeReclaim=55 MiB. The pinned
 * RM registry paging default is zero; AD107's generated HAL disables IMEM
 * paging. These constants describe that initial no-override policy. */
#define NVIDIA_GSP_AD107_FRTS_BYTES (1ULL << 20U)
#define NVIDIA_GSP_AD107_PAGING_CONFIG 0U
#if NVIDIA_AD107_FW_HEAP_BASE_BYTES != 0U
_Static_assert(NVIDIA_AD107_FW_HEAP_OS_CARVEOUT_BYTES +
                   NVIDIA_AD107_FW_HEAP_BASE_BYTES +
                   NVIDIA_GSP_WPR_HEAP_ALIGNMENT +
                   NVIDIA_AD107_FW_HEAP_CLIENT_ALLOC_BYTES +
                   NVIDIA_AD107_UCODE_RECLAIM_BYTES == (167ULL << 20U),
               "the pinned 8-GiB AD107 heap formula must remain 167 MiB");
#endif
#define NVIDIA_CEIL_PAGES(bytes) \
    (((bytes) + NVIDIA_PAGE_SIZE - 1U) / NVIDIA_PAGE_SIZE)
#define NVIDIA_MAX_FIRMWARE_BYTES (64U * 1024U * 1024U)
#define NVIDIA_MAX_DMA_PAGES 32768U /* Current x86 per-requester IOMMU ABI limit. */
#define NVIDIA_MAX_GLOBAL_PAGES 32768U /* Existing system-wide driver budget. */
#define NVIDIA_MAX_SYNC_BYTES (1024U * 1024U)
#define NVIDIA_CEIL_DIV(value, divisor) \
    (((value) + (divisor) - 1U) / (divisor))
#define NVIDIA_RADIX3_TABLE_PAGES_FOR_IMAGE_BYTES(bytes) \
    (2U + NVIDIA_CEIL_DIV(NVIDIA_CEIL_PAGES(bytes), 512U))
#define NVIDIA_GSP_SOURCE_VA 0x50000000ULL
#define NVIDIA_UCODES_SOURCE_VA 0x54000000ULL
#define NVIDIA_BOOTLOADER_SOURCE_VA 0x58000000ULL
#define NVIDIA_BOOTER_LOAD_SOURCE_VA 0x5C000000ULL
#define NVIDIA_BOOTER_UNLOAD_SOURCE_VA 0x60000000ULL
#define NVIDIA_GSP_IMAGE_VA 0x30000000ULL
#define NVIDIA_GSP_SIGNATURE_VA 0x34000000ULL
#define NVIDIA_RADIX3_TABLE_VA 0x38000000ULL
#define NVIDIA_BOOTLOADER_DMA_VA 0x3C000000ULL
#define NVIDIA_BOOTER_LOAD_DMA_VA 0x40000000ULL
#define NVIDIA_BOOTER_UNLOAD_DMA_VA 0x44000000ULL
#define NVIDIA_WPR_METADATA_VA 0x48000000ULL
#define NVIDIA_PCI_COMMAND_OFFSET 0x04U
#define NVIDIA_PCI_COMMAND_BUS_MASTER (1U << 2)
#define NVIDIA_ELF_HEADER_BYTES 64U
#define NVIDIA_ELF_SECTION_BYTES 64U
#define NVIDIA_ELF_MAX_SECTIONS 1024U
#define NVIDIA_ELF_SHT_NULL 0U
#define NVIDIA_ELF_SHT_PROGBITS 1U
#define NVIDIA_ELF_SHT_STRTAB 3U
#define NVIDIA_ELF_SHT_NOBITS 8U
#define NVIDIA_ELF_SHF_COMPRESSED 0x800ULL
#define NVIDIA_NVFW_BIN_HEADER_BYTES 24U
#define NVIDIA_ADA_BOOTLOADER_DESC_BYTES 84U
#define NVIDIA_ADA_BOOTLOADER_DESC_WORDS 14U
#define NVIDIA_FLCN_BLOCK_BYTES 256U

#if NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES == 0U
_Static_assert(NVIDIA_GSP_PROFILE_FWIMAGE_SIZE_BYTES == 0U &&
                   NVIDIA_GSP_PROFILE_SIGNATURE_SIZE_BYTES == 0U &&
                   NVIDIA_GSP_PROFILE_DMA_PAGES == 0U &&
                   NVIDIA_UCODES_PROFILE_FIRMWARE_SIZE_BYTES == 0U &&
                   NVIDIA_UCODES_PROFILE_DMA_PAGES == 0U &&
                   NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_SIZE_BYTES == 0U &&
                   NVIDIA_BOOTLOADER_PROFILE_DMA_PAGES == 0U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_SIZE_BYTES == 0U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_DMA_PAGES == 0U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_SIZE_BYTES == 0U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_DMA_PAGES == 0U &&
                   NVIDIA_ADA_BOOT_ASSETS_PROFILE_DMA_PAGES == 0U &&
                   NVIDIA_RADIX3_PROFILE_TABLE_PAGES == 0U &&
                    NVIDIA_WPR_METADATA_PROFILE_PAGES == 0U &&
                   NVIDIA_STAGE_PROFILE_DMA_PAGES == 0U &&
                   NVIDIA_STAGE_PROFILE_BROKER_PAGES == 0U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_FUSE_VERSION == 0U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_ENGINE_ID == 0U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_UCODE_ID == 0U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_SIGNATURE_COUNT == 0U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_APP_COUNT == 0U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_PATCH_LOCATION == 0U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_OS_DATA_OFFSET == 0U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_OS_DATA_SIZE == 0U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_FUSE_VERSION == 0U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_ENGINE_ID == 0U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_UCODE_ID == 0U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_SIGNATURE_COUNT == 0U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_APP_COUNT == 0U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_PATCH_LOCATION == 0U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_OS_DATA_OFFSET == 0U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_OS_DATA_SIZE == 0U,
               "compile-only profile must contain no firmware or booter metadata extents");
#else
_Static_assert(NVIDIA_GSP_PROFILE_FIRMWARE_ID >= 0x4E000000U &&
                   NVIDIA_GSP_PROFILE_FIRMWARE_ID <= 0x4EFFFFFFU,
               "NVIDIA firmware ID is outside its globally reserved range");
_Static_assert(NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES <=
                   NVIDIA_MAX_FIRMWARE_BYTES,
               "NVIDIA GSP input firmware exceeds 64 MiB");
_Static_assert(NVIDIA_GSP_PROFILE_FWIMAGE_SIZE_BYTES > 0U &&
                   NVIDIA_GSP_PROFILE_FWIMAGE_SIZE_BYTES <=
                       NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES,
               "NVIDIA GSP .fwimage profile size is invalid");
_Static_assert(NVIDIA_GSP_PROFILE_SIGNATURE_SIZE_BYTES > 0U &&
                   NVIDIA_GSP_PROFILE_SIGNATURE_SIZE_BYTES <=
                       NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES,
               "NVIDIA GSP signature profile size is invalid");
_Static_assert(NVIDIA_GSP_PROFILE_DMA_PAGES ==
                   NVIDIA_CEIL_PAGES(NVIDIA_GSP_PROFILE_FWIMAGE_SIZE_BYTES) +
                       NVIDIA_CEIL_PAGES(
                           NVIDIA_GSP_PROFILE_SIGNATURE_SIZE_BYTES),
               "NVIDIA GSP DMA pages do not match section extents");
_Static_assert(NVIDIA_RADIX3_PROFILE_TABLE_PAGES ==
                   NVIDIA_RADIX3_TABLE_PAGES_FOR_IMAGE_BYTES(
                       NVIDIA_GSP_PROFILE_FWIMAGE_SIZE_BYTES),
               "NVIDIA Radix3 table pages do not match .fwimage size");
_Static_assert(NVIDIA_UCODES_PROFILE_FIRMWARE_ID >= 0x4E000000U &&
                   NVIDIA_UCODES_PROFILE_FIRMWARE_ID <= 0x4EFFFFFFU &&
                   NVIDIA_UCODES_PROFILE_FIRMWARE_ID !=
                       NVIDIA_GSP_PROFILE_FIRMWARE_ID,
               "NVIDIA UCODES firmware ID is invalid or duplicated");
_Static_assert(NVIDIA_UCODES_PROFILE_FIRMWARE_SIZE_BYTES > 0U &&
                   NVIDIA_UCODES_PROFILE_FIRMWARE_SIZE_BYTES <=
                       NVIDIA_MAX_FIRMWARE_BYTES,
               "NVIDIA UCODES input exceeds 64 MiB");
_Static_assert(NVIDIA_UCODES_PROFILE_DMA_PAGES ==
                   NVIDIA_CEIL_PAGES(
                       NVIDIA_UCODES_PROFILE_FIRMWARE_SIZE_BYTES),
               "NVIDIA UCODES DMA pages do not match its exact size");
_Static_assert(NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_ID >= 0x4E000000U &&
                   NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_ID <= 0x4EFFFFFFU &&
                   NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_ID !=
                       NVIDIA_GSP_PROFILE_FIRMWARE_ID &&
                   NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_ID !=
                       NVIDIA_UCODES_PROFILE_FIRMWARE_ID,
               "NVIDIA bootloader firmware ID is invalid or duplicated");
_Static_assert(NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_SIZE_BYTES > 0U &&
                   NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_SIZE_BYTES <=
                       NVIDIA_MAX_FIRMWARE_BYTES,
               "NVIDIA bootloader input exceeds 64 MiB");
_Static_assert(NVIDIA_BOOTLOADER_PROFILE_DMA_PAGES ==
                   NVIDIA_CEIL_PAGES(
                       NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_SIZE_BYTES),
               "NVIDIA bootloader DMA pages do not match its exact size");
_Static_assert(NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_ID >= 0x4E000000U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_ID <= 0x4EFFFFFFU &&
                   NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_ID !=
                       NVIDIA_GSP_PROFILE_FIRMWARE_ID &&
                   NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_ID !=
                       NVIDIA_UCODES_PROFILE_FIRMWARE_ID &&
                   NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_ID !=
                       NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_ID,
               "NVIDIA booter_load firmware ID is invalid or duplicated");
_Static_assert(NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_SIZE_BYTES > 0U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_SIZE_BYTES <=
                       NVIDIA_MAX_FIRMWARE_BYTES,
               "NVIDIA booter_load input exceeds 64 MiB");
_Static_assert(NVIDIA_BOOTER_LOAD_PROFILE_DMA_PAGES ==
                   NVIDIA_CEIL_PAGES(
                       NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_SIZE_BYTES),
               "NVIDIA booter_load DMA pages do not match its exact size");
_Static_assert(NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_ID >= 0x4E000000U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_ID <= 0x4EFFFFFFU &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_ID !=
                       NVIDIA_GSP_PROFILE_FIRMWARE_ID &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_ID !=
                       NVIDIA_UCODES_PROFILE_FIRMWARE_ID &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_ID !=
                       NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_ID &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_ID !=
                       NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_ID,
               "NVIDIA booter_unload firmware ID is invalid or duplicated");
_Static_assert(NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_SIZE_BYTES > 0U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_SIZE_BYTES <=
                       NVIDIA_MAX_FIRMWARE_BYTES,
               "NVIDIA booter_unload input exceeds 64 MiB");
_Static_assert(NVIDIA_BOOTER_UNLOAD_PROFILE_DMA_PAGES ==
                   NVIDIA_CEIL_PAGES(
                       NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_SIZE_BYTES),
               "NVIDIA booter_unload DMA pages do not match its exact size");
_Static_assert(NVIDIA_ADA_BOOT_ASSETS_PROFILE_DMA_PAGES ==
                   NVIDIA_BOOTLOADER_PROFILE_DMA_PAGES +
                       NVIDIA_BOOTER_LOAD_PROFILE_DMA_PAGES +
                       NVIDIA_BOOTER_UNLOAD_PROFILE_DMA_PAGES,
               "NVIDIA AD102 boot asset DMA pages do not match the three files");
_Static_assert(NVIDIA_STAGE_PROFILE_DMA_PAGES ==
                   NVIDIA_GSP_PROFILE_DMA_PAGES +
                       NVIDIA_UCODES_PROFILE_DMA_PAGES +
                       NVIDIA_ADA_BOOT_ASSETS_PROFILE_DMA_PAGES +
                       NVIDIA_RADIX3_PROFILE_TABLE_PAGES +
                       NVIDIA_WPR_METADATA_PROFILE_PAGES,
               "NVIDIA DMA pages do not match mapped sources and output buffers");
_Static_assert(NVIDIA_STAGE_PROFILE_BROKER_PAGES ==
                   NVIDIA_GSP_PROFILE_DMA_PAGES +
                       NVIDIA_ADA_BOOT_ASSETS_PROFILE_DMA_PAGES +
                        NVIDIA_RADIX3_PROFILE_TABLE_PAGES +
                        NVIDIA_WPR_METADATA_PROFILE_PAGES,
                "NVIDIA broker quota must cover every copied DMA output");
_Static_assert(NVIDIA_WPR_METADATA_PROFILE_PAGES <= 1U &&
                   (NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES == 0U
                        ? NVIDIA_WPR_METADATA_PROFILE_PAGES == 0U
                        : NVIDIA_WPR_METADATA_PROFILE_PAGES == 1U),
               "NVIDIA WPR metadata budget must be absent or one exact page");
_Static_assert(NVIDIA_STAGE_PROFILE_DMA_PAGES > 0U &&
                   NVIDIA_STAGE_PROFILE_DMA_PAGES <= NVIDIA_MAX_DMA_PAGES,
               "NVIDIA staged DMA profile exceeds one device domain");
_Static_assert(
    NVIDIA_CEIL_PAGES(NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES) +
        NVIDIA_CEIL_PAGES(NVIDIA_UCODES_PROFILE_FIRMWARE_SIZE_BYTES) +
        NVIDIA_CEIL_PAGES(NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_SIZE_BYTES) +
        NVIDIA_CEIL_PAGES(NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_SIZE_BYTES) +
        NVIDIA_CEIL_PAGES(NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_SIZE_BYTES) +
        NVIDIA_STAGE_PROFILE_BROKER_PAGES <= NVIDIA_MAX_GLOBAL_PAGES,
    "NVIDIA sources plus broker-backed DMA copies exceed the global page budget");
_Static_assert(NVIDIA_BOOTER_LOAD_PROFILE_ENGINE_ID != 0U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_UCODE_ID >= 1U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_UCODE_ID <= 16U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_APP_COUNT == 1U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_SIGNATURE_COUNT >= 1U &&
                   (NVIDIA_BOOTER_LOAD_PROFILE_SIGNATURE_COUNT == 1U ||
                    NVIDIA_BOOTER_LOAD_PROFILE_FUSE_VERSION <
                        NVIDIA_BOOTER_LOAD_PROFILE_SIGNATURE_COUNT) &&
                   NVIDIA_BOOTER_LOAD_PROFILE_OS_DATA_SIZE >= 4U &&
                   NVIDIA_BOOTER_LOAD_PROFILE_PATCH_LOCATION >=
                       NVIDIA_BOOTER_LOAD_PROFILE_OS_DATA_OFFSET &&
                   NVIDIA_BOOTER_LOAD_PROFILE_PATCH_LOCATION -
                       NVIDIA_BOOTER_LOAD_PROFILE_OS_DATA_OFFSET <=
                       NVIDIA_BOOTER_LOAD_PROFILE_OS_DATA_SIZE - 4U,
               "NVIDIA booter_load profile metadata is invalid");
_Static_assert(NVIDIA_BOOTER_UNLOAD_PROFILE_ENGINE_ID != 0U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_UCODE_ID >= 1U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_UCODE_ID <= 16U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_APP_COUNT == 1U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_SIGNATURE_COUNT >= 1U &&
                   (NVIDIA_BOOTER_UNLOAD_PROFILE_SIGNATURE_COUNT == 1U ||
                    NVIDIA_BOOTER_UNLOAD_PROFILE_FUSE_VERSION <
                        NVIDIA_BOOTER_UNLOAD_PROFILE_SIGNATURE_COUNT) &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_OS_DATA_SIZE >= 4U &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_PATCH_LOCATION >=
                       NVIDIA_BOOTER_UNLOAD_PROFILE_OS_DATA_OFFSET &&
                   NVIDIA_BOOTER_UNLOAD_PROFILE_PATCH_LOCATION -
                       NVIDIA_BOOTER_UNLOAD_PROFILE_OS_DATA_OFFSET <=
                       NVIDIA_BOOTER_UNLOAD_PROFILE_OS_DATA_SIZE - 4U,
               "NVIDIA booter_unload profile metadata is invalid");
#endif

_Static_assert(NVIDIA_GSP_SOURCE_VA + NVIDIA_MAX_FIRMWARE_BYTES <=
                   NVIDIA_UCODES_SOURCE_VA,
               "NVIDIA GSP and UCODES source mappings overlap");
_Static_assert(NVIDIA_UCODES_SOURCE_VA + NVIDIA_MAX_FIRMWARE_BYTES <=
                   NVIDIA_BOOTLOADER_SOURCE_VA,
               "NVIDIA UCODES and bootloader source mappings overlap");
_Static_assert(NVIDIA_BOOTLOADER_SOURCE_VA + NVIDIA_MAX_FIRMWARE_BYTES <=
                   NVIDIA_BOOTER_LOAD_SOURCE_VA,
               "NVIDIA bootloader and booter_load source mappings overlap");
_Static_assert(NVIDIA_BOOTER_LOAD_SOURCE_VA + NVIDIA_MAX_FIRMWARE_BYTES <=
                   NVIDIA_BOOTER_UNLOAD_SOURCE_VA,
               "NVIDIA booter_load and booter_unload source mappings overlap");
_Static_assert(NVIDIA_BOOTER_UNLOAD_SOURCE_VA + NVIDIA_MAX_FIRMWARE_BYTES <=
                   0x80000000ULL,
               "NVIDIA firmware source mappings overlap the user stack");
_Static_assert(NVIDIA_GSP_IMAGE_VA +
                       NVIDIA_MAX_FIRMWARE_BYTES <=
                   NVIDIA_GSP_SIGNATURE_VA,
               "NVIDIA .fwimage and signature mappings overlap");
_Static_assert(NVIDIA_GSP_SIGNATURE_VA +
                       NVIDIA_MAX_FIRMWARE_BYTES <=
                   NVIDIA_RADIX3_TABLE_VA,
               "NVIDIA signature and Radix3 mappings overlap");
_Static_assert(NVIDIA_RADIX3_TABLE_VA +
                       NVIDIA_GSP_RADIX3_MAX_TABLE_BYTES <=
                   NVIDIA_BOOTLOADER_DMA_VA,
               "NVIDIA Radix3 table and bootloader mappings overlap");
_Static_assert(NVIDIA_BOOTLOADER_DMA_VA +
                       NVIDIA_MAX_FIRMWARE_BYTES <=
                   NVIDIA_BOOTER_LOAD_DMA_VA,
               "NVIDIA bootloader and booter_load mappings overlap");
_Static_assert(NVIDIA_BOOTER_LOAD_DMA_VA +
                       NVIDIA_MAX_FIRMWARE_BYTES <=
                   NVIDIA_BOOTER_UNLOAD_DMA_VA,
               "NVIDIA booter_load and booter_unload mappings overlap");
_Static_assert(NVIDIA_BOOTER_UNLOAD_DMA_VA +
                       NVIDIA_MAX_FIRMWARE_BYTES <=
                   NVIDIA_GSP_SOURCE_VA,
               "NVIDIA staged DMA mappings overlap firmware sources");
_Static_assert(NVIDIA_BOOTER_UNLOAD_DMA_VA +
                       NVIDIA_MAX_FIRMWARE_BYTES <=
                   NVIDIA_WPR_METADATA_VA,
               "NVIDIA WPR metadata mapping overlaps the booter unload image");
_Static_assert(NVIDIA_WPR_METADATA_VA + NVIDIA_PAGE_SIZE <=
                   NVIDIA_GSP_SOURCE_VA,
               "NVIDIA WPR metadata mapping overlaps firmware sources");

typedef struct {
    uint64_t offset;
    uint64_t size;
} firmware_span_t;

typedef struct {
    firmware_span_t image;
    firmware_span_t bootloader;
    firmware_span_t bootloader_params;
    firmware_span_t riscv_elf;
    firmware_span_t manifest;
    firmware_span_t monitor_data;
    firmware_span_t monitor_code;
    uint32_t descriptor_version;
} ada_bootloader_layout_t;

typedef struct {
    uint32_t firmware_id;
    uint32_t capability;
    uint64_t source_va;
    uint64_t source_bytes;
    uint64_t source_pages;
    uint64_t copy_offset;
    uint64_t copy_bytes;
    uint64_t output_va;
    uint64_t profile_dma_pages;
    driver_dma_buffer_t *buffer;
    const uint8_t *expected_sha256;
    int source_mapped;
} boot_asset_stage_t;

static driver_dma_buffer_t image_dma = DRIVER_DMA_BUFFER_INITIALIZER;
static driver_dma_buffer_t signature_dma = DRIVER_DMA_BUFFER_INITIALIZER;
static driver_dma_buffer_t ucodes_dma = DRIVER_DMA_BUFFER_INITIALIZER;
static driver_dma_buffer_t radix3_dma = DRIVER_DMA_BUFFER_INITIALIZER;
static driver_dma_buffer_t bootloader_dma = DRIVER_DMA_BUFFER_INITIALIZER;
static driver_dma_buffer_t booter_load_dma = DRIVER_DMA_BUFFER_INITIALIZER;
static driver_dma_buffer_t booter_unload_dma = DRIVER_DMA_BUFFER_INITIALIZER;
static driver_dma_buffer_t wpr_metadata_dma = DRIVER_DMA_BUFFER_INITIALIZER;
static int source_mapped;
static int ucodes_source_mapped;
static int ucodes_dma_direct;
static int bus_master_anomaly;
static ada_bootloader_layout_t bootloader_layout;
static nvidia_gsp_booter_layout_t booter_layouts[2];
static nvidia_gsp_booter_signature_patch_t booter_signature_patches[2];
static nvidia_gsp_sec2_boot_plan_t sec2_boot_plan;
static uint32_t sec2_fuse_version;
static uint32_t sec2_fuse_version_valid;

_Static_assert(sizeof(booter_layouts) / sizeof(booter_layouts[0]) == 2U,
               "NVIDIA booter load/unload layout count changed");
_Static_assert(sizeof(booter_signature_patches) /
                   sizeof(booter_signature_patches[0]) == 2U,
               "NVIDIA booter signature patch count changed");

/* The kernel exposes only the derived fuse version for the exact device. The
 * service never names a register, BAR, or raw MMIO address here. Require the
 * feature bit before making the observation so an older kernel returns
 * unavailable instead of falling back to a profile constant or firmware
 * field. */
static int sec2_fuse_abi_present(void) {
    kernel_abi_info_t abi = {0};
    uint64_t copied = syscall2(SYS_ABI_INFO, (uint64_t)(uintptr_t)&abi,
                               sizeof(abi));
    return copied == sizeof(abi) && abi.size == sizeof(abi) &&
        abi.abi_major == KERNEL_ABI_MAJOR &&
        abi.architecture == KERNEL_ABI_ARCH_X86_64 &&
        abi.reserved == 0U &&
        (abi.features & KERNEL_ABI_FEATURE_SEC2_UCODE_FUSE_VERSION) != 0U;
}

static int nvidia_wpr_hw_state_abi_present(void) {
    kernel_abi_info_t abi = {0};
    uint64_t copied = syscall2(SYS_ABI_INFO, (uint64_t)(uintptr_t)&abi,
                               sizeof(abi));
    return copied == sizeof(abi) && abi.size == sizeof(abi) &&
        abi.abi_major == KERNEL_ABI_MAJOR && abi.abi_minor >= 43U &&
        abi.architecture == KERNEL_ABI_ARCH_X86_64 && abi.reserved == 0U &&
        (abi.features & KERNEL_ABI_FEATURE_NVIDIA_WPR_HW_STATE) != 0U;
}

/* Ask the kernel for three exact-device AD107 WPR inputs. The kernel exposes
 * decoded values, not BAR mappings or raw register contents. AD107's pinned
 * MMU-lock HAL reports no valid range without reading the GA100 registers. */
static int nvidia_wpr_hw_state_read(
    kernel_nvidia_wpr_hw_state_v1_t *state_out) {
    if (!state_out || !nvidia_wpr_hw_state_abi_present()) return -1;
    kernel_nvidia_wpr_hw_state_v1_t state = {0};
    uint64_t copied = syscall3(SYS_DEVICE_NVIDIA_WPR_HW_STATE,
                               NVIDIA_DEVICE_CAP,
                               (uint64_t)(uintptr_t)&state, sizeof(state));
    const uint32_t required_fields =
        KERNEL_NVIDIA_WPR_HW_FB_SIZE_VALID |
        KERNEL_NVIDIA_WPR_HW_VGA_OFFSET_VALID |
        KERNEL_NVIDIA_WPR_HW_MMU_LOCK_QUERY_VALID;
    const uint32_t known_flags =
        KERNEL_NVIDIA_WPR_HW_DISPLAY_SUPPORTED |
        KERNEL_NVIDIA_WPR_HW_VGA_REGISTER_VALID |
        KERNEL_NVIDIA_WPR_HW_MMU_LOCK_VALID;
    if (copied != sizeof(state) || state.size != sizeof(state) ||
        state.version != 1U || state.present_fields != required_fields ||
        (state.state_flags & ~known_flags) != 0U ||
        !state.usable_fb_bytes || state.usable_fb_bytes < 0x100000ULL ||
        state.usable_fb_bytes >= (1ULL << 48) ||
        state.vga_workspace_offset >= state.usable_fb_bytes ||
        (state.vga_workspace_offset & 0xFFFFULL) ||
        (state.state_flags & KERNEL_NVIDIA_WPR_HW_MMU_LOCK_VALID) ||
        state.mmu_lock_low != 0U || state.mmu_lock_high != 0U ||
        ((state.state_flags & KERNEL_NVIDIA_WPR_HW_VGA_REGISTER_VALID) &&
         !(state.state_flags & KERNEL_NVIDIA_WPR_HW_DISPLAY_SUPPORTED)))
        return -1;
    *state_out = state;
    return 0;
}

/* Supply exact-device observations and the fixed source profile subset. The
 * constants below are accepted only for the matching pinned image profile;
 * they are not represented as kernel-authenticated runtime state. */
static void nvidia_wpr_snapshot_populate_kernel_policy_v1(
    nvidia_gsp_wpr_layout_snapshot_v1_t *snapshot,
    const kernel_nvidia_wpr_hw_state_v1_t *hw_state) {
    if (!snapshot || !hw_state) return;
    snapshot->version = NVIDIA_GSP_WPR_LAYOUT_SNAPSHOT_VERSION;
    snapshot->present_fields =
        NVIDIA_GSP_WPR_SNAPSHOT_FB_SIZE_VALID |
        NVIDIA_GSP_WPR_SNAPSHOT_VGA_OFFSET_VALID |
        NVIDIA_GSP_WPR_SNAPSHOT_MMU_LOCK_VALID |
        NVIDIA_GSP_WPR_SNAPSHOT_NON_WPR_HEAP_VALID |
        NVIDIA_GSP_WPR_SNAPSHOT_FRTS_SIZE_VALID |
        NVIDIA_GSP_WPR_SNAPSHOT_MARGIN_VALID |
        NVIDIA_GSP_WPR_SNAPSHOT_BOOT_MODE_VALID |
        NVIDIA_GSP_WPR_SNAPSHOT_CRASHCAT_STATE_VALID |
        NVIDIA_GSP_WPR_SNAPSHOT_RM_POLICY_VALID;
    snapshot->usable_fb_bytes = hw_state->usable_fb_bytes;
    snapshot->vga_workspace_offset = hw_state->vga_workspace_offset;
    snapshot->mmu_lock_range_valid = 0U;
    snapshot->mmu_lock_low = 0U;
    snapshot->gsp_non_wpr_heap_portion_bytes =
        NVIDIA_AD107_GSP_NON_WPR_HEAP_PORTION_BYTES;
    snapshot->pmu_reserved_non_wpr_bytes =
        NVIDIA_AD107_PMU_NON_WPR_RESERVED_BYTES;
    snapshot->frts_bytes = NVIDIA_GSP_AD107_FRTS_BYTES;
    snapshot->effective_wpr_end_margin_bytes = 0U;
    snapshot->crashcat_queue_absent = 1U;
    snapshot->assets.boot_mode_policy_valid = 1U;
    snapshot->assets.crashcat_queue_absent = 1U;
    snapshot->assets.vf_partition_count = 0U;
    snapshot->assets.flags = NVIDIA_GSP_WPR_META_V1_FLAG_CLOCK_BOOST;
    snapshot->assets.paging_config = NVIDIA_GSP_AD107_PAGING_CONFIG;
}

/* Reproduce the two kgspPopulateWprMeta_TU102 heap arguments from the already
 * trusted FB/VGA state and the exact GSP/bootloader extents. The anterior
 * argument additionally depends on GSP and PMU non-WPR reservations; the
 * posterior argument is fully known from the framebuffer and image offset. */
static int nvidia_wpr_heap_args_calculate_v1(
    const nvidia_gsp_wpr_layout_snapshot_v1_t *snapshot,
    uint64_t *anterior_out, uint64_t *posterior_out) {
    if (!snapshot || !anterior_out || !posterior_out ||
        !snapshot->usable_fb_bytes ||
        snapshot->vga_workspace_offset >= snapshot->usable_fb_bytes ||
        !snapshot->frts_bytes ||
        !snapshot->assets.gsp_image_bytes ||
        !snapshot->assets.bootloader_bytes)
        return -1;

    uint64_t reserved_offset = snapshot->vga_workspace_offset;
    if (snapshot->mmu_lock_range_valid) {
        if (snapshot->mmu_lock_low >= snapshot->usable_fb_bytes) return -1;
        if (snapshot->mmu_lock_low < reserved_offset)
            reserved_offset = snapshot->mmu_lock_low;
    }
    if (snapshot->effective_wpr_end_margin_bytes >= reserved_offset)
        return -1;
    uint64_t wpr_end = (reserved_offset -
        snapshot->effective_wpr_end_margin_bytes) &
        ~(NVIDIA_GSP_WPR_ALIGNMENT - 1U);
    if (snapshot->frts_bytes > wpr_end) return -1;
    uint64_t frts_offset = wpr_end - snapshot->frts_bytes;
    if (snapshot->assets.bootloader_bytes > frts_offset) return -1;
    uint64_t boot_image_offset = (frts_offset -
        snapshot->assets.bootloader_bytes) & ~0xFFFULL;
    if (snapshot->assets.gsp_image_bytes > boot_image_offset) return -1;
    uint64_t gsp_image_offset = (boot_image_offset -
        snapshot->assets.gsp_image_bytes) & ~0xFFFFULL;
    if (gsp_image_offset > snapshot->usable_fb_bytes) return -1;

    uint64_t non_wpr_unaligned;
    uint64_t non_wpr_carveout;
    uint64_t non_wpr_heap;
    if (snapshot->gsp_non_wpr_heap_portion_bytes >
            UINT64_MAX - snapshot->pmu_reserved_non_wpr_bytes)
        return -1;
    non_wpr_unaligned = snapshot->gsp_non_wpr_heap_portion_bytes +
        snapshot->pmu_reserved_non_wpr_bytes;
    if (nvidia_gsp_wpr_align_up(non_wpr_unaligned,
            NVIDIA_GSP_NON_WPR_CARVEOUT_ALIGNMENT,
            &non_wpr_carveout) != 0 ||
        nvidia_gsp_wpr_align_up(non_wpr_carveout,
            NVIDIA_GSP_NON_WPR_HEAP_ALIGNMENT, &non_wpr_heap) != 0 ||
        non_wpr_heap > UINT64_MAX - NVIDIA_GSP_WPR_HEAP_ALIGNMENT)
        return -1;

    uint64_t posterior_unaligned =
        snapshot->usable_fb_bytes - gsp_image_offset;
    if (nvidia_gsp_wpr_align_up(posterior_unaligned,
            NVIDIA_GSP_WPR_HEAP_ALIGNMENT, posterior_out) != 0)
        return -1;
    *anterior_out = NVIDIA_GSP_WPR_HEAP_ALIGNMENT + non_wpr_heap;
    return 0;
}

/* Reproduce the bare-metal AD107 620.85.02 kgspGetFwHeapSize result. The
 * profile constants are emitted only after every release-bound firmware
 * object passes the pinned identity/hash checks. This service has no registry
 * override path, boots no vGPU, and runs only the initial no-retry policy. */
static int nvidia_ad107_wpr_heap_request_calculate_v1(
    const nvidia_gsp_wpr_layout_snapshot_v1_t *snapshot,
    uint64_t anterior_fb_bytes,
    uint64_t posterior_fb_bytes,
    uint64_t *heap_bytes_out) {
    const uint64_t mib = NVIDIA_GSP_WPR_HEAP_ALIGNMENT;
    const uint64_t gib = 1ULL << 30U;
    if (!snapshot || !heap_bytes_out || !snapshot->usable_fb_bytes ||
        !anterior_fb_bytes || !posterior_fb_bytes ||
        !NVIDIA_AD107_HAL_PROFILE_RELEASE[0] ||
        !NVIDIA_AD107_FW_HEAP_BASE_BYTES ||
        !NVIDIA_AD107_UCODE_RECLAIM_BYTES ||
        !NVIDIA_AD107_FW_HEAP_OS_CARVEOUT_BYTES ||
        !NVIDIA_AD107_FW_HEAP_PER_GB_BYTES ||
        !NVIDIA_AD107_FW_HEAP_CLIENT_ALLOC_BYTES ||
        !NVIDIA_AD107_FW_HEAP_MINIMUM_MB ||
        NVIDIA_AD107_FW_HEAP_OVERRIDE_MB != 0U ||
        NVIDIA_AD107_SCRUBBER_UCODE_SUPPORTED != 1U ||
        snapshot->assets.vf_partition_count != 0U)
        return -1;

    /* AD107's HAL sets bScrubberUcodeSupported, so upstream leaves
     * maxScrubbedHeapSizeMB at UINT32_MAX instead of constraining the heap
     * by the 256-MiB pre-scrubbed region. This computes the exact no-override
     * bare-metal path and fails closed if that profile changes. */
    if (snapshot->usable_fb_bytes > UINT64_MAX - (gib - 1U)) return -1;
    uint64_t mem_size_gb =
        (snapshot->usable_fb_bytes + gib - 1U) >> 30U;
    uint64_t per_gb_parameter_bytes =
        NVIDIA_AD107_FW_HEAP_PER_GB_BYTES;
    if (!mem_size_gb || mem_size_gb > UINT32_MAX ||
        !per_gb_parameter_bytes ||
        mem_size_gb > UINT64_MAX / per_gb_parameter_bytes)
        return -1;

    uint64_t per_gb_unaligned =
        per_gb_parameter_bytes * mem_size_gb;
    uint64_t per_gb_bytes;
    uint64_t client_alloc_bytes;
    if (nvidia_gsp_wpr_align_up(per_gb_unaligned, mib, &per_gb_bytes) != 0 ||
        nvidia_gsp_wpr_align_up(NVIDIA_AD107_FW_HEAP_CLIENT_ALLOC_BYTES,
                                mib, &client_alloc_bytes) != 0)
        return -1;

    uint64_t heap_bytes = NVIDIA_AD107_FW_HEAP_OS_CARVEOUT_BYTES;
    const uint64_t components[] = {
        NVIDIA_AD107_FW_HEAP_BASE_BYTES,
        per_gb_bytes,
        client_alloc_bytes,
        NVIDIA_AD107_UCODE_RECLAIM_BYTES,
    };
    for (uint32_t i = 0U; i < sizeof(components) / sizeof(components[0]); ++i) {
        if (heap_bytes > UINT64_MAX - components[i]) return -1;
        heap_bytes += components[i];
    }

    uint64_t min_heap_bytes = (uint64_t)NVIDIA_AD107_FW_HEAP_MINIMUM_MB * mib;
    if (heap_bytes < min_heap_bytes) heap_bytes = min_heap_bytes;
    uint64_t max_scrubbed_heap_bytes = (uint64_t)UINT32_MAX * mib;
    if (heap_bytes > max_scrubbed_heap_bytes)
        heap_bytes = max_scrubbed_heap_bytes;
    if (!heap_bytes || (heap_bytes & (mib - 1U))) return -1;
    *heap_bytes_out = heap_bytes;
    return 0;
}

/* Check the serialized Booter ABI against the exact layout that passed the
 * source-derived planner. This catches field-offset/endianness mistakes and
 * confirms that initial-boot counters, reserved bytes, CrashCat pointers, and
 * the verified bit remain zero before the bytes become DMA-visible. */
static uint16_t read_le16(const uint8_t *p);
static uint64_t read_le64(const uint8_t *p);

static int nvidia_wpr_meta_v1_matches_layout(
    const uint8_t metadata[NVIDIA_GSP_WPR_META_V1_BYTES],
    const nvidia_gsp_wpr_meta_v1_input_t *layout) {
    if (!metadata || !layout ||
        read_le64(metadata) != NVIDIA_GSP_WPR_META_V1_MAGIC ||
        read_le64(metadata + 8U) != NVIDIA_GSP_WPR_META_V1_REVISION)
        return -1;

    const uint32_t field_offsets[] = {
        16U, 24U, 32U, 40U, 48U, 56U, 64U, 72U, 80U, 88U, 96U,
        104U, 112U, 120U, 128U, 136U, 144U, 152U, 160U, 168U, 176U,
        184U, 192U,
    };
    const uint64_t expected_fields[] = {
        layout->radix3_iova, layout->gsp_image_bytes,
        layout->bootloader_iova, layout->bootloader_bytes,
        layout->bootloader_code_offset, layout->bootloader_data_offset,
        layout->bootloader_manifest_offset, layout->signature_iova,
        layout->signature_bytes, layout->non_wpr_heap_offset,
        layout->non_wpr_heap_offset, layout->non_wpr_heap_bytes,
        layout->wpr_start, layout->wpr_heap_offset, layout->wpr_heap_bytes,
        layout->gsp_image_fb_offset, layout->boot_image_fb_offset,
        layout->frts_offset, layout->frts_bytes, layout->wpr_end,
        layout->fb_bytes, layout->vga_workspace_offset,
        layout->vga_workspace_bytes,
    };
    for (uint32_t i = 0U;
         i < sizeof(field_offsets) / sizeof(field_offsets[0]); ++i)
        if (read_le64(metadata + field_offsets[i]) != expected_fields[i])
            return -1;

    if (metadata[240U] != layout->vf_partition_count ||
        metadata[241U] != layout->flags ||
        read_le16(metadata + 242U) != layout->paging_config)
        return -1;
    /* Boot count, reserved1, absent CrashCat queue and size, reserved2,
     * reserved3, and verified are all zero for this initial boot profile. */
    for (uint32_t i = 200U; i < 240U; ++i)
        if (metadata[i]) return -1;
    for (uint32_t i = 244U; i < 248U; ++i)
        if (metadata[i]) return -1;
    if (read_le64(metadata + 248U) != 0U) return -1;
    return 0;
}

/* This is a device observation, not signature authentication. The kernel
 * reads the pinned SEC2 fuse dword once through the exact Device capability
 * and returns only NVIDIA's derived ucode version. The service has no PCI
 * write right: after its own BAR/MSI-X and Bus Master checks, the kernel may
 * set only Memory Space Enable inside the accessor if that bit is clear. It
 * still exposes no PCI-write or MMIO API. */
int nvidia_gsp_sec2_ucode_fuse_version_provider_v1(
    uint32_t ucode_id, uint32_t *fuse_version_out) {
    if (!fuse_version_out || ucode_id < 1U || ucode_id > 16U)
        return NVIDIA_GSP_FUSE_PROVIDER_UNAVAILABLE;
    *fuse_version_out = 0U;
    if (!sec2_fuse_abi_present())
        return NVIDIA_GSP_FUSE_PROVIDER_UNAVAILABLE;
    uint32_t version = 0U;
    if (syscall3(SYS_DEVICE_SEC2_UCODE_FUSE_VERSION, NVIDIA_DEVICE_CAP,
                 ucode_id, (uint64_t)(uintptr_t)&version) != 0)
        return NVIDIA_GSP_FUSE_PROVIDER_UNAVAILABLE;
    *fuse_version_out = version;
    return NVIDIA_GSP_FUSE_PROVIDER_READY;
}

static const uint8_t expected_firmware_sha256[32] =
    NVIDIA_GSP_PROFILE_FIRMWARE_SHA256_BYTES;
static const uint8_t expected_ucodes_sha256[32] =
    NVIDIA_UCODES_PROFILE_FIRMWARE_SHA256_BYTES;
static const uint8_t expected_bootloader_sha256[32] =
    NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_SHA256_BYTES;
static const uint8_t expected_booter_load_sha256[32] =
    NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_SHA256_BYTES;
static const uint8_t expected_booter_unload_sha256[32] =
    NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_SHA256_BYTES;

static boot_asset_stage_t boot_assets[] = {
    {
        .firmware_id = NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_ID,
        .capability = NVIDIA_BOOTLOADER_FIRMWARE_CAP,
        .source_va = NVIDIA_BOOTLOADER_SOURCE_VA,
        .source_bytes = NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_SIZE_BYTES,
        .copy_offset = 0U,
        .copy_bytes = NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_SIZE_BYTES,
        .output_va = NVIDIA_BOOTLOADER_DMA_VA,
        .profile_dma_pages = NVIDIA_BOOTLOADER_PROFILE_DMA_PAGES,
        .buffer = &bootloader_dma,
        .expected_sha256 = expected_bootloader_sha256,
    },
    {
        .firmware_id = NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_ID,
        .capability = NVIDIA_BOOTER_LOAD_FIRMWARE_CAP,
        .source_va = NVIDIA_BOOTER_LOAD_SOURCE_VA,
        .source_bytes = NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_SIZE_BYTES,
        .copy_offset = 0U,
        .copy_bytes = NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_SIZE_BYTES,
        .output_va = NVIDIA_BOOTER_LOAD_DMA_VA,
        .profile_dma_pages = NVIDIA_BOOTER_LOAD_PROFILE_DMA_PAGES,
        .buffer = &booter_load_dma,
        .expected_sha256 = expected_booter_load_sha256,
    },
    {
        .firmware_id = NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_ID,
        .capability = NVIDIA_BOOTER_UNLOAD_FIRMWARE_CAP,
        .source_va = NVIDIA_BOOTER_UNLOAD_SOURCE_VA,
        .source_bytes = NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_SIZE_BYTES,
        .copy_offset = 0U,
        .copy_bytes = NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_SIZE_BYTES,
        .output_va = NVIDIA_BOOTER_UNLOAD_DMA_VA,
        .profile_dma_pages = NVIDIA_BOOTER_UNLOAD_PROFILE_DMA_PAGES,
        .buffer = &booter_unload_dma,
        .expected_sha256 = expected_booter_unload_sha256,
    },
};

#define NVIDIA_BOOT_ASSET_COUNT 3U
_Static_assert(sizeof(boot_assets) / sizeof(boot_assets[0]) ==
                   NVIDIA_BOOT_ASSET_COUNT,
               "NVIDIA boot asset table length changed");

static void log_value(const char *message, uint64_t value) {
    (void)syscall2(SYS_DEBUG_U64, (uint64_t)(uintptr_t)message, value);
}

static void stop_service(int status) {
    (void)syscall1(SYS_THREAD_EXIT, (uint64_t)(int64_t)status);
    for (;;) { }
}

/* Freestanding code generation can lower struct copies and zero-initialized
 * locals to memcpy/memset. This service links without a C library. */
void *memset(void *destination, int value, size_t count) {
    volatile uint8_t *out = (volatile uint8_t *)destination;
    while (count) {
        *out++ = (uint8_t)value;
        --count;
    }
    return destination;
}

void *memcpy(void *destination, const void *source, size_t count) {
    volatile uint8_t *out = (volatile uint8_t *)destination;
    const volatile uint8_t *in = (const volatile uint8_t *)source;
    while (count) {
        *out++ = *in++;
        --count;
    }
    return destination;
}

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t read_le64(const uint8_t *p) {
    return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4) << 32);
}

static int span_in_bounds(uint64_t total, uint64_t offset, uint64_t size) {
    return offset <= total && size <= total - offset;
}

static int spans_overlap(uint64_t a, uint64_t a_size,
                         uint64_t b, uint64_t b_size) {
    if (!a_size || !b_size) return 0;
    return a < b + b_size && b < a + a_size;
}

static int section_name_equals(const uint8_t *names, uint64_t names_size,
                               uint32_t name_offset, const char *expected,
                               uint32_t expected_size, int *valid_out) {
    if (name_offset >= names_size) {
        *valid_out = 0;
        return 0;
    }
    uint64_t end = name_offset;
    while (end < names_size && names[end] != 0U) ++end;
    if (end == names_size) {
        *valid_out = 0;
        return 0;
    }
    uint64_t length = end - name_offset;
    *valid_out = 1;
    if (length != expected_size) return 0;
    for (uint32_t i = 0; i < expected_size; ++i)
        if (names[name_offset + i] != (uint8_t)expected[i]) return 0;
    return 1;
}

static int validate_gsp_elf(const uint8_t *data, uint64_t size,
                            firmware_span_t *fwimage_out,
                            firmware_span_t *signature_out) {
    if (!data || !fwimage_out || !signature_out ||
        size != NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES ||
        size < NVIDIA_ELF_HEADER_BYTES || size > NVIDIA_MAX_FIRMWARE_BYTES)
        return -1;
    if (data[0] != 0x7FU || data[1] != 'E' || data[2] != 'L' ||
        data[3] != 'F' || data[4] != 2U || data[5] != 1U ||
        data[6] != 1U || read_le32(data + 20U) != 1U ||
        read_le16(data + 52U) != NVIDIA_ELF_HEADER_BYTES ||
        read_le16(data + 58U) != NVIDIA_ELF_SECTION_BYTES)
        return -1;

    uint64_t section_offset = read_le64(data + 40U);
    uint16_t section_count = read_le16(data + 60U);
    uint16_t names_index = read_le16(data + 62U);
    if (section_offset < NVIDIA_ELF_HEADER_BYTES || (section_offset & 7U) ||
        !section_count || section_count > NVIDIA_ELF_MAX_SECTIONS ||
        names_index >= section_count)
        return -1;
    uint64_t table_size = (uint64_t)section_count * NVIDIA_ELF_SECTION_BYTES;
    if (!span_in_bounds(size, section_offset, table_size)) return -1;
    const uint8_t *section_table = data + section_offset;
    if (read_le32(section_table + 4U) != NVIDIA_ELF_SHT_NULL) return -1;

    const uint8_t *names_header = section_table +
        (uint64_t)names_index * NVIDIA_ELF_SECTION_BYTES;
    if (read_le32(names_header + 4U) != NVIDIA_ELF_SHT_STRTAB) return -1;
    uint64_t names_offset = read_le64(names_header + 24U);
    uint64_t names_size = read_le64(names_header + 32U);
    if (!names_size || !span_in_bounds(size, names_offset, names_size) ||
        names_offset < NVIDIA_ELF_HEADER_BYTES || data[names_offset] != 0U ||
        spans_overlap(names_offset, names_size, section_offset, table_size))
        return -1;
    const uint8_t *names = data + names_offset;

    firmware_span_t fwimage = {0};
    firmware_span_t signature = {0};
    firmware_span_t fwversion = {0};
    uint32_t fwimage_count = 0U;
    uint32_t signature_count = 0U;
    uint32_t fwversion_count = 0U;
    static const char fwimage_name[] = ".fwimage";
    static const char signature_name[] = ".fwsignature_ad10x";
    static const char fwversion_name[] = ".fwversion";
    uint32_t release_size = 0U;
    while (NVIDIA_GSP_PROFILE_RELEASE[release_size]) {
        if (release_size >= 62U) return -1;
        ++release_size;
    }

    for (uint32_t index = 0U; index < section_count; ++index) {
        const uint8_t *section = section_table +
            (uint64_t)index * NVIDIA_ELF_SECTION_BYTES;
        uint32_t name_offset = read_le32(section);
        uint32_t type = read_le32(section + 4U);
        uint64_t flags = read_le64(section + 8U);
        uint64_t offset = read_le64(section + 24U);
        uint64_t section_size = read_le64(section + 32U);
        if ((type == NVIDIA_ELF_SHT_NOBITS &&
             !span_in_bounds(size, offset, section_size)) ||
            (type != NVIDIA_ELF_SHT_NOBITS &&
             !span_in_bounds(size, offset, section_size)))
            return -1;

        int name_valid = 0;
        int is_fwimage = section_name_equals(names, names_size, name_offset,
            fwimage_name, sizeof(fwimage_name) - 1U, &name_valid);
        if (!name_valid) return -1;
        int is_signature = section_name_equals(names, names_size, name_offset,
            signature_name, sizeof(signature_name) - 1U, &name_valid);
        if (!name_valid) return -1;
        int is_fwversion = section_name_equals(names, names_size, name_offset,
            fwversion_name, sizeof(fwversion_name) - 1U, &name_valid);
        if (!name_valid) return -1;

        if (is_fwimage || is_signature) {
            if (type != NVIDIA_ELF_SHT_PROGBITS || !section_size ||
                (flags & NVIDIA_ELF_SHF_COMPRESSED)) return -1;
            if (is_fwimage) {
                ++fwimage_count;
                fwimage = (firmware_span_t){offset, section_size};
            }
            if (is_signature) {
                ++signature_count;
                signature = (firmware_span_t){offset, section_size};
            }
        }
        if (is_fwversion) {
            ++fwversion_count;
            fwversion = (firmware_span_t){offset, section_size};
            if (type == NVIDIA_ELF_SHT_NOBITS ||
                (flags & NVIDIA_ELF_SHF_COMPRESSED) ||
                section_size != (uint64_t)release_size + 1U)
                return -1;
        }
    }
    if (fwimage_count != 1U || signature_count != 1U ||
        fwversion_count != 1U ||
        fwimage.size != NVIDIA_GSP_PROFILE_FWIMAGE_SIZE_BYTES ||
        signature.size != NVIDIA_GSP_PROFILE_SIGNATURE_SIZE_BYTES ||
        fwversion.size != (uint64_t)release_size + 1U ||
        data[fwversion.offset + fwversion.size - 1U] != 0U)
        return -1;
    for (uint32_t i = 0U; i < release_size; ++i)
        if (data[fwversion.offset + i] !=
            (uint8_t)NVIDIA_GSP_PROFILE_RELEASE[i]) return -1;

    if (fwimage.offset < NVIDIA_ELF_HEADER_BYTES ||
        signature.offset < NVIDIA_ELF_HEADER_BYTES ||
        fwversion.offset < NVIDIA_ELF_HEADER_BYTES ||
        spans_overlap(fwimage.offset, fwimage.size,
                      signature.offset, signature.size) ||
        spans_overlap(fwimage.offset, fwimage.size,
                      fwversion.offset, fwversion.size) ||
        spans_overlap(signature.offset, signature.size,
                      fwversion.offset, fwversion.size))
        return -1;
    const firmware_span_t critical[] = {fwimage, signature, fwversion};
    for (uint32_t i = 0U; i < sizeof(critical) / sizeof(critical[0]); ++i) {
        if (spans_overlap(critical[i].offset, critical[i].size,
                          section_offset, table_size) ||
            spans_overlap(critical[i].offset, critical[i].size,
                          names_offset, names_size))
            return -1;
    }

    *fwimage_out = fwimage;
    *signature_out = signature;
    return 0;
}

static int validate_ada_bootloader(const uint8_t *data, uint64_t size,
                                   ada_bootloader_layout_t *layout_out) {
    if (!data || !layout_out ||
        size != NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_SIZE_BYTES ||
        size < NVIDIA_NVFW_BIN_HEADER_BYTES +
                   NVIDIA_ADA_BOOTLOADER_DESC_BYTES ||
        size > NVIDIA_MAX_FIRMWARE_BYTES)
        return -1;
    uint32_t magic = read_le32(data);
    uint32_t version = read_le32(data + 4U);
    uint32_t padded_size = read_le32(data + 8U);
    uint32_t descriptor_offset = read_le32(data + 12U);
    uint32_t image_offset = read_le32(data + 16U);
    uint32_t image_size = read_le32(data + 20U);
    uint64_t expected_padded_size = size +
        ((NVIDIA_FLCN_BLOCK_BYTES -
          (size % NVIDIA_FLCN_BLOCK_BYTES)) % NVIDIA_FLCN_BLOCK_BYTES);
    if (magic != 0x10DEU || version != 1U ||
        padded_size != expected_padded_size ||
        descriptor_offset != NVIDIA_NVFW_BIN_HEADER_BYTES ||
        image_offset != NVIDIA_NVFW_BIN_HEADER_BYTES +
                            NVIDIA_ADA_BOOTLOADER_DESC_BYTES ||
        !span_in_bounds(size, descriptor_offset,
                        NVIDIA_ADA_BOOTLOADER_DESC_BYTES) ||
        image_offset > size || image_size != size - image_offset ||
        !image_size)
        return -1;

    const uint8_t *descriptor = data + descriptor_offset;
    uint32_t words[NVIDIA_ADA_BOOTLOADER_DESC_WORDS];
    for (uint32_t i = 0U; i < NVIDIA_ADA_BOOTLOADER_DESC_WORDS; ++i)
        words[i] = read_le32(descriptor + i * 4U);
    if (words[0] < 4U) return -1;

    ada_bootloader_layout_t result = {0};
    result.image = (firmware_span_t){image_offset, image_size};
    result.descriptor_version = words[0];
    firmware_span_t *sections[] = {
        &result.bootloader, &result.bootloader_params, &result.riscv_elf,
        &result.manifest, &result.monitor_data, &result.monitor_code,
    };
    const uint32_t word_pairs[][2] = {
        {1U, 2U}, {3U, 4U}, {5U, 6U}, {8U, 9U}, {10U, 11U}, {12U, 13U},
    };
    for (uint32_t i = 0U; i < sizeof(sections) / sizeof(sections[0]); ++i) {
        uint64_t offset = read_le32(descriptor + word_pairs[i][0] * 4U);
        uint64_t bytes = read_le32(descriptor + word_pairs[i][1] * 4U);
        if (!span_in_bounds(image_size, offset, bytes)) return -1;
        if ((i == 3U || i == 4U || i == 5U) &&
            (offset & (NVIDIA_FLCN_BLOCK_BYTES - 1U)))
            return -1;
        *sections[i] = (firmware_span_t){offset, bytes};
    }
    for (uint32_t i = 0U; i < sizeof(sections) / sizeof(sections[0]); ++i) {
        for (uint32_t j = i + 1U;
             j < sizeof(sections) / sizeof(sections[0]); ++j) {
            if (spans_overlap(sections[i]->offset, sections[i]->size,
                              sections[j]->offset, sections[j]->size))
                return -1;
        }
    }
    *layout_out = result;
    return 0;
}

static int read_pci_command(uint32_t *command_out) {
    if (!command_out) return -1;
    return driver_pci_config_read(NVIDIA_DEVICE_CAP, NVIDIA_PCI_COMMAND_OFFSET,
                                  16U, command_out);
}

/* The PCI capability intentionally has no CAP_WRITE, so this service cannot
 * change Bus Master. The kernel clears it before handing out the capability;
 * any later set bit is unexpected and must fail closed. */
static int ensure_bus_master_off(void) {
    uint32_t command = 0U;
    if (read_pci_command(&command) != 0) return -1;
    if (!(command & NVIDIA_PCI_COMMAND_BUS_MASTER)) return 0;
    bus_master_anomaly = 1;
    log_value("nvidia-gsp-stage: unexpected Bus Master state; refusing to stage",
              command);
    return -1;
}

static void copy_bytes(uint8_t *destination, const uint8_t *source,
                       uint64_t bytes) {
    for (uint64_t i = 0U; i < bytes; ++i) destination[i] = source[i];
}

static void zero_bytes(uint8_t *destination, uint64_t bytes) {
    for (uint64_t i = 0U; i < bytes; ++i) destination[i] = 0U;
}

static int bytes_equal(const uint8_t *left, const uint8_t *right,
                       uint64_t bytes) {
    if (!left || !right) return 0;
    uint8_t difference = 0U;
    for (uint64_t i = 0U; i < bytes; ++i)
        difference |= (uint8_t)(left[i] ^ right[i]);
    return difference == 0U;
}

static int release_bindings_match(void) {
    uint32_t index = 0U;
    for (;;) {
        char gsp = NVIDIA_GSP_PROFILE_RELEASE[index];
        char ucodes = NVIDIA_UCODES_PROFILE_RELEASE[index];
        char ada_boot = NVIDIA_ADA_BOOT_ASSETS_PROFILE_RELEASE[index];
        char hal_profile = NVIDIA_AD107_HAL_PROFILE_RELEASE[index];
        if (gsp != ucodes || gsp != ada_boot || gsp != hal_profile) return 0;
        if (!gsp) return index != 0U;
        if (index >= 62U) return 0;
        ++index;
    }
}

static int firmware_capability_matches(uint32_t capability,
                                       uint32_t expected_id,
                                       uint64_t expected_bytes,
                                       const uint8_t expected_sha256[32]) {
    kernel_firmware_blob_info_t info = {0};
    if (syscall3(SYS_FIRMWARE_BLOB_INFO, capability,
                 (uint64_t)(uintptr_t)&info, sizeof(info)) != sizeof(info) ||
        info.size < sizeof(info) || info.version != 1U ||
        info.reserved != 0U || info.reserved1 != 0U ||
        info.firmware_id != expected_id || info.byte_size != expected_bytes ||
        !bytes_equal(info.sha256, expected_sha256, sizeof(info.sha256)))
        return 0;
    return 1;
}

static uint64_t pages_for_bytes(uint64_t bytes) {
    return bytes / NVIDIA_PAGE_SIZE +
           (bytes % NVIDIA_PAGE_SIZE ? 1U : 0U);
}

static int dma_sync_for_device(driver_dma_buffer_t *buffer, uint64_t bytes) {
    if (!buffer || !buffer->dma_mapped || !bytes ||
        bytes > buffer->dma_pages * NVIDIA_PAGE_SIZE)
        return -1;
    for (uint64_t offset = 0U; offset < bytes;) {
        uint64_t remaining = bytes - offset;
        uint64_t chunk = remaining > NVIDIA_MAX_SYNC_BYTES
            ? NVIDIA_MAX_SYNC_BYTES : remaining;
        if (syscall5(SYS_DMA_SYNC, NVIDIA_DEVICE_CAP, buffer->iova,
                     offset, chunk, DMA_SYNC_FOR_DEVICE) != 0)
            return -1;
        offset += chunk;
    }
    return 0;
}

/* Map the immutable UCODES firmware object itself for device reads. Its
 * verified source object is page-aligned, unlike the .fwimage ELF section.
 * The CPU alias is dropped before acquiring the DMA lease, as required by the
 * MemoryObject DMA exclusivity rules. */
static int map_readonly_firmware_dma(uint32_t capability,
                                     uint64_t source_va,
                                     uint64_t bytes,
                                     uint64_t pages,
                                     driver_dma_buffer_t *buffer) {
    if (!buffer || buffer->object_cap != UINT64_MAX ||
        capability >= CAP_HANDLE_LIMIT || !bytes || !pages ||
        pages != pages_for_bytes(bytes) ||
        pages > UINT64_MAX / NVIDIA_PAGE_SIZE ||
        !ucodes_source_mapped)
        return -1;
    if (syscall2(SYS_MEMOBJ_UNMAP, capability, source_va) != 0)
        return -1;
    ucodes_source_mapped = 0;

    uint64_t iova = syscall6(SYS_DMA_MAP_AUTO_ALIGNED,
        NVIDIA_DEVICE_CAP, capability, 0U, pages, DMA_DEVICE_READ,
        NVIDIA_DMA_ADDRESS_BITS);
    if (iova == UINT64_MAX)
        return -1;

    *buffer = (driver_dma_buffer_t){
        .object_cap = capability,
        .device_cap = NVIDIA_DEVICE_CAP,
        .virtual_base = source_va,
        .iova = iova,
        .pages = pages,
        .alignment_pages = 1U,
        .dma_offset_pages = 0U,
        .dma_pages = pages,
        .cpu_map_flags = 0U,
        .cpu_mapped = 0U,
        .dma_mapped = 1U,
    };
    ucodes_dma_direct = 1;
    if ((iova & (NVIDIA_PAGE_SIZE - 1U)) != 0U ||
        dma_sync_for_device(buffer, bytes) != 0 ||
        ensure_bus_master_off() != 0)
        return -1;
    return 0;
}

typedef struct {
    const uint8_t *asset_source;
    uint64_t asset_source_bytes;
    const nvidia_gsp_booter_layout_t *layout;
    nvidia_gsp_booter_signature_patch_t *patch;
} booter_patch_ctx_t;

static int create_readonly_dma_copy(const uint8_t *source,
                                    uint64_t source_bytes,
                                    uint64_t source_offset,
                                    uint64_t bytes, uint64_t virtual_base,
                                    driver_dma_buffer_t *buffer,
                                    const booter_patch_ctx_t *patch_ctx) {
    if (!source || !buffer || !bytes || !source_bytes ||
        bytes > NVIDIA_MAX_FIRMWARE_BYTES ||
        source_bytes > NVIDIA_MAX_FIRMWARE_BYTES ||
        !span_in_bounds(source_bytes, source_offset, bytes))
        return -1;
    uint64_t pages = pages_for_bytes(bytes);
    if (!pages || pages > NVIDIA_MAX_DMA_PAGES) return -1;
    int rc = driver_dma_buffer_create_cpu_ex(
        NVIDIA_MEMORY_BROKER_CAP, NVIDIA_DEVICE_CAP, virtual_base,
        pages, 1U, 0U, pages, MEMOBJ_MAP_WRITE, buffer);
    if (rc != 0 || buffer->object_cap == UINT64_MAX) return -1;
    uint64_t allocated_bytes = pages * NVIDIA_PAGE_SIZE;
    zero_bytes((uint8_t *)(uintptr_t)virtual_base, allocated_bytes);
    copy_bytes((uint8_t *)(uintptr_t)virtual_base,
               source + source_offset, bytes);
    /* Patch the selected booter signature into the writable staging copy
     * before the read-only DMA alias and object write seal are installed.
     * This is CPU-only and is skipped when no trusted fuse value exists. */
    if (patch_ctx) {
        if (!patch_ctx->asset_source || !patch_ctx->layout ||
            !patch_ctx->patch ||
            nvidia_gsp_booter_signature_patch_apply(
                (uint8_t *)(uintptr_t)virtual_base, bytes,
                patch_ctx->asset_source, patch_ctx->asset_source_bytes,
                patch_ctx->layout, patch_ctx->patch) != 0)
            return -1;
    }

    /* The service writes only while preparing the payload. Remove CPU write
     * permission before DMA mapping: map_ex() drops this writable alias and
     * restores it read-only after the IOMMU lease is installed. Both CPU and
     * device mappings are therefore read-only before synchronization. */
    buffer->cpu_map_flags = 0U;
    if (driver_dma_buffer_map_direction_ex(
            buffer, NVIDIA_DEVICE_CAP, DRIVER_DMA_TO_DEVICE,
            NVIDIA_DMA_ADDRESS_BITS) != 0)
        return -1;
    if (buffer->object_cap == UINT64_MAX ||
        buffer->device_cap != NVIDIA_DEVICE_CAP ||
        !buffer->cpu_mapped || buffer->cpu_map_flags != 0U ||
        !buffer->dma_mapped ||
        buffer->pages != pages || buffer->dma_pages != pages ||
        (buffer->iova & (NVIDIA_PAGE_SIZE - 1U)) != 0U)
        return -1;
    int bm_state = ensure_bus_master_off();
    /* Seal before the final sync so no independent capability can race a
     * post-sync write into the device-read mapping. */
    if (bm_state != 0 || driver_dma_buffer_seal_writes(buffer) != 0 ||
        dma_sync_for_device(buffer, bytes) != 0)
        return -1;
    return 0;
}

static int create_radix3_dma_table(uint64_t image_bytes,
                                   const nvidia_gsp_radix3_layout_t *expected,
                                   driver_dma_buffer_t *buffer) {
    if (!expected || !buffer || buffer->object_cap != UINT64_MAX ||
        !image_dma.dma_mapped || image_dma.cpu_mapped == 0U ||
        image_dma.cpu_map_flags != 0U ||
        expected->table_pages != NVIDIA_RADIX3_PROFILE_TABLE_PAGES ||
        !expected->table_pages ||
        expected->table_pages > NVIDIA_GSP_RADIX3_MAX_TABLE_PAGES ||
        expected->table_bytes !=
            expected->table_pages * NVIDIA_PAGE_SIZE)
        return -1;
    if (driver_dma_buffer_create_cpu_ex(
            NVIDIA_MEMORY_BROKER_CAP, NVIDIA_DEVICE_CAP,
            NVIDIA_RADIX3_TABLE_VA, expected->table_pages, 1U, 0U,
            expected->table_pages, MEMOBJ_MAP_WRITE, buffer) != 0)
        return -1;
    if (driver_dma_buffer_map_direction_ex(
            buffer, NVIDIA_DEVICE_CAP, DRIVER_DMA_TO_DEVICE,
            NVIDIA_DMA_ADDRESS_BITS) != 0)
        return -1;
    if (!buffer->dma_mapped || !buffer->cpu_mapped ||
        buffer->cpu_map_flags != MEMOBJ_MAP_WRITE ||
        buffer->dma_pages != expected->table_pages ||
        (buffer->iova & (NVIDIA_PAGE_SIZE - 1U)) != 0U ||
        nvidia_gsp_radix3_build(
            (uint8_t *)(uintptr_t)NVIDIA_RADIX3_TABLE_VA,
            expected->table_bytes, buffer->iova, image_dma.iova,
            image_bytes, 0) != 0)
        return -1;

    /* Remove the writable builder alias before object-level write sealing. */
    if (syscall2(SYS_MEMOBJ_UNMAP, buffer->object_cap,
                 buffer->virtual_base) != 0)
        return -1;
    buffer->cpu_mapped = 0U;
    buffer->cpu_map_flags = 0U;
    if (syscall3(SYS_MEMOBJ_MAP, buffer->object_cap,
                 buffer->virtual_base, 0U) != 0)
        return -1;
    buffer->cpu_mapped = 1U;
    /* The object seal closes every writable cap path before syncing the
     * completed, now-stable table for device reads. */
    if (ensure_bus_master_off() != 0 ||
        driver_dma_buffer_seal_writes(buffer) != 0 ||
        dma_sync_for_device(buffer, expected->table_bytes) != 0)
        return -1;
    return 0;
}

/* Build the initial-boot WPR metadata only from the exact hardware query,
 * the checked release profile, and objects this service just staged. */
static int create_wpr_metadata_dma(
    const firmware_span_t *fwimage,
    const firmware_span_t *signature,
    driver_dma_buffer_t *buffer,
    nvidia_gsp_wpr_fb_plan_v1_t *placement_plan_out) {
    if (!fwimage || !signature || !radix3_dma.dma_mapped ||
        !bootloader_dma.dma_mapped || !image_dma.dma_mapped ||
        !signature_dma.dma_mapped || !buffer || !placement_plan_out ||
        buffer->object_cap != UINT64_MAX)
        return -1;

    kernel_nvidia_wpr_hw_state_v1_t hw_state = {0};
    if (nvidia_wpr_hw_state_read(&hw_state) != 0) {
        log_value("nvidia-gsp-stage: kernel WPR hardware observation unavailable", 1U);
        return 0;
    }
    log_value("nvidia-gsp-stage: kernel-reported usable framebuffer bytes",
              hw_state.usable_fb_bytes);
    log_value("nvidia-gsp-stage: kernel-reported VGA workspace offset",
              hw_state.vga_workspace_offset);
    log_value("nvidia-gsp-stage: NVIDIA display fuse supported",
              (hw_state.state_flags &
               KERNEL_NVIDIA_WPR_HW_DISPLAY_SUPPORTED) != 0U);
    log_value("nvidia-gsp-stage: NVIDIA VGA workspace register valid",
              (hw_state.state_flags &
               KERNEL_NVIDIA_WPR_HW_VGA_REGISTER_VALID) != 0U);
    log_value("nvidia-gsp-stage: AD107 MMU lock range valid", 0U);

    nvidia_gsp_wpr_layout_snapshot_v1_t snapshot = {0};
    nvidia_wpr_snapshot_populate_kernel_policy_v1(&snapshot, &hw_state);
    snapshot.assets.gsp_image_bytes = fwimage->size;
    snapshot.assets.bootloader_bytes = boot_assets[0].copy_bytes;
    /* The inputs below are release-pinned source defaults, checked after the
     * kernel exact-device observation and firmware identity validation. The
     * no-override initial attempt uses margin zero; TU102's FRTS is 1 MiB;
     * AD107 has no IMEM paging, uses no vGPU partitions, and defaults paging
     * config to zero. The service has no registry, retry, resume, or CrashCat
     * queue, so it matches NVIDIA's bare-metal first-boot path. */
    log_value("nvidia-gsp-stage: source-profile AD107 GSP non-WPR heap bytes",
              NVIDIA_AD107_GSP_NON_WPR_HEAP_PORTION_BYTES);
    log_value("nvidia-gsp-stage: source-profile AD107 PMU non-WPR reserved bytes",
              NVIDIA_AD107_PMU_NON_WPR_RESERVED_BYTES);
    log_value("nvidia-gsp-stage: source-profile AD107 scrubber ucode supported",
              NVIDIA_AD107_SCRUBBER_UCODE_SUPPORTED);
    log_value("nvidia-gsp-stage: source-profile AD107 pre-scrubbed top FB bytes",
              NVIDIA_AD107_PRESCRUBBED_TOP_FB_BYTES);
    log_value("nvidia-gsp-stage: source-profile release matches GSP profile",
              release_bindings_match());

    uint32_t fields_before_heap = NVIDIA_GSP_WPR_SNAPSHOT_REQUIRED &
        ~NVIDIA_GSP_WPR_SNAPSHOT_WPR_HEAP_VALID;
    if (snapshot.present_fields != fields_before_heap ||
        !release_bindings_match()) {
        log_value("nvidia-gsp-stage: pinned AD107 WPR profile incomplete",
                  snapshot.present_fields);
        return 0;
    }
    if (nvidia_wpr_heap_args_calculate_v1(
            &snapshot, &snapshot.heap_anterior_fb_bytes,
            &snapshot.heap_posterior_fb_bytes) != 0)
        return -1;
    if (nvidia_ad107_wpr_heap_request_calculate_v1(
            &snapshot, snapshot.heap_anterior_fb_bytes,
            snapshot.heap_posterior_fb_bytes,
            &snapshot.wpr_heap_request_bytes) != 0)
        return 0;
    snapshot.present_fields |= NVIDIA_GSP_WPR_SNAPSHOT_WPR_HEAP_VALID;
    log_value("nvidia-gsp-stage: calculated AD107 WPR heap request bytes",
              snapshot.wpr_heap_request_bytes);

    snapshot.assets.radix3_iova = radix3_dma.iova;
    snapshot.assets.gsp_image_bytes = fwimage->size;
    snapshot.assets.bootloader_iova = bootloader_dma.iova;
    snapshot.assets.bootloader_bytes = boot_assets[0].copy_bytes;
    snapshot.assets.bootloader_code_offset =
        bootloader_layout.monitor_code.offset;
    snapshot.assets.bootloader_code_bytes =
        bootloader_layout.monitor_code.size;
    snapshot.assets.bootloader_data_offset =
        bootloader_layout.monitor_data.offset;
    snapshot.assets.bootloader_data_bytes =
        bootloader_layout.monitor_data.size;
    snapshot.assets.bootloader_manifest_offset =
        bootloader_layout.manifest.offset;
    snapshot.assets.bootloader_manifest_bytes =
        bootloader_layout.manifest.size;
    snapshot.assets.signature_iova = signature_dma.iova;
    snapshot.assets.signature_bytes = signature->size;
    uint8_t metadata[NVIDIA_GSP_WPR_META_V1_BYTES] = {0};
    nvidia_gsp_wpr_meta_v1_input_t wpr_layout = {0};
    nvidia_gsp_wpr_fb_plan_v1_t placement_plan = {0};
    if (ensure_bus_master_off() != 0 ||
        nvidia_gsp_wpr_meta_v1_build_from_snapshot(
            metadata, &snapshot, &wpr_layout) != 0 ||
        nvidia_wpr_meta_v1_matches_layout(metadata, &wpr_layout) != 0 ||
        nvidia_gsp_wpr_fb_plan_v1_build(&wpr_layout,
                                        &placement_plan) != 0)
        return -1;

    /* WPR metadata is a device-readable Booter mailbox payload. Keep it in a
     * separate broker object, remove the writable builder alias, seal the
     * bytes object-wide, then synchronize its read-only DMA lease. */
    if (ensure_bus_master_off() != 0 ||
        driver_dma_buffer_create_cpu_ex(
            NVIDIA_MEMORY_BROKER_CAP, NVIDIA_DEVICE_CAP,
            NVIDIA_WPR_METADATA_VA, 1U, 1U, 0U, 1U,
            MEMOBJ_MAP_WRITE, buffer) != 0)
        return -1;
    uint8_t *metadata_page =
        (uint8_t *)(uintptr_t)NVIDIA_WPR_METADATA_VA;
    for (uint32_t i = 0U; i < NVIDIA_PAGE_SIZE; ++i)
        metadata_page[i] = 0U;
    for (uint32_t i = 0U; i < NVIDIA_GSP_WPR_META_V1_BYTES; ++i)
        metadata_page[i] = metadata[i];
    if (!bytes_equal(metadata_page, metadata,
                     NVIDIA_GSP_WPR_META_V1_BYTES))
        return -1;
    for (uint32_t i = NVIDIA_GSP_WPR_META_V1_BYTES;
         i < NVIDIA_PAGE_SIZE; ++i)
        if (metadata_page[i]) return -1;
    /* Map only after the bytes are final. Setting the desired CPU alias to
     * read-only lets map_ex remove the write alias before creating the device
     * lease and restore only the read-only alias afterward. */
    buffer->cpu_map_flags = 0U;
    if (ensure_bus_master_off() != 0 ||
        driver_dma_buffer_map_direction_ex(
            buffer, NVIDIA_DEVICE_CAP, DRIVER_DMA_TO_DEVICE,
            NVIDIA_DMA_ADDRESS_BITS) != 0)
        return -1;
    if (ensure_bus_master_off() != 0 ||
        driver_dma_buffer_seal_writes(buffer) != 0 ||
        dma_sync_for_device(buffer, NVIDIA_GSP_WPR_META_V1_BYTES) != 0)
        return -1;
    *placement_plan_out = placement_plan;
    log_value("nvidia-gsp-stage: sealed read-only WPR metadata DMA IOVA",
              buffer->iova);
    return 1;
}

static int release_resources(void) {
    int failed = 0;
    int bm_state = ensure_bus_master_off();
    if (bm_state < 0) {
        log_value("nvidia-gsp-stage: Bus Master could not be proven off; retaining DMA state", 1U);
        return -1;
    }
    if (radix3_dma.object_cap != UINT64_MAX &&
        driver_dma_buffer_destroy(NVIDIA_DEVICE_CAP, &radix3_dma) != 0) {
        log_value("nvidia-gsp-stage: Radix3 table DMA teardown failed", 1U);
        failed = 1;
    }
    if (wpr_metadata_dma.object_cap != UINT64_MAX &&
        driver_dma_buffer_destroy(NVIDIA_DEVICE_CAP,
                                  &wpr_metadata_dma) != 0) {
        log_value("nvidia-gsp-stage: WPR metadata DMA teardown failed", 1U);
        failed = 1;
    }
    for (uint32_t index = NVIDIA_BOOT_ASSET_COUNT; index > 0U; --index) {
        boot_asset_stage_t *asset = &boot_assets[index - 1U];
        if (asset->buffer->object_cap != UINT64_MAX) {
            if (driver_dma_buffer_destroy(NVIDIA_DEVICE_CAP,
                                          asset->buffer) != 0) {
                log_value("nvidia-gsp-stage: AD102 boot asset DMA teardown failed",
                          asset->firmware_id);
                failed = 1;
            }
        }
    }
    if (ucodes_dma_direct && ucodes_dma.dma_mapped) {
        if (syscall3(SYS_DMA_UNMAP, NVIDIA_DEVICE_CAP,
                     ucodes_dma.iova, ucodes_dma.dma_pages) != 0) {
            /* Revoke only this service's read-only UCODES capability as the
             * kernel's synchronous fallback for a failed explicit unmap. */
            if (syscall2(SYS_CAP_REVOKE, NVIDIA_UCODES_FIRMWARE_CAP,
                         CAP_READ) != 0) {
                log_value("nvidia-gsp-stage: direct UCODES DMA teardown failed; retaining lease", 1U);
                failed = 1;
            } else {
                log_value("nvidia-gsp-stage: direct UCODES lease revoked after unmap failure", 1U);
                ucodes_dma = (driver_dma_buffer_t)DRIVER_DMA_BUFFER_INITIALIZER;
                ucodes_dma_direct = 0;
            }
        } else {
            ucodes_dma = (driver_dma_buffer_t)DRIVER_DMA_BUFFER_INITIALIZER;
            ucodes_dma_direct = 0;
        }
    } else if (ucodes_dma.object_cap != UINT64_MAX) {
        if (driver_dma_buffer_destroy(NVIDIA_DEVICE_CAP,
                                      &ucodes_dma) != 0) {
            log_value("nvidia-gsp-stage: UCODES DMA teardown failed", 1U);
            failed = 1;
        }
    }
    if (signature_dma.object_cap != UINT64_MAX) {
        if (driver_dma_buffer_destroy(NVIDIA_DEVICE_CAP,
                                      &signature_dma) != 0) {
            log_value("nvidia-gsp-stage: signature DMA teardown failed", 1U);
            failed = 1;
        }
    }
    if (image_dma.object_cap != UINT64_MAX) {
        if (driver_dma_buffer_destroy(NVIDIA_DEVICE_CAP, &image_dma) != 0) {
            log_value("nvidia-gsp-stage: image DMA teardown failed", 1U);
            failed = 1;
        }
    }
    for (uint32_t index = NVIDIA_BOOT_ASSET_COUNT; index > 0U; --index) {
        boot_asset_stage_t *asset = &boot_assets[index - 1U];
        if (!asset->source_mapped) continue;
        if (syscall2(SYS_MEMOBJ_UNMAP, asset->capability,
                     asset->source_va) != 0) {
            log_value("nvidia-gsp-stage: AD102 boot asset source unmap failed",
                      asset->firmware_id);
            failed = 1;
        } else {
            asset->source_mapped = 0;
        }
    }
    if (ucodes_source_mapped) {
        if (syscall2(SYS_MEMOBJ_UNMAP, NVIDIA_UCODES_FIRMWARE_CAP,
                     NVIDIA_UCODES_SOURCE_VA) != 0) {
            log_value("nvidia-gsp-stage: UCODES source unmap failed", 1U);
            failed = 1;
        } else {
            ucodes_source_mapped = 0;
        }
    }
    if (source_mapped) {
        if (syscall2(SYS_MEMOBJ_UNMAP, NVIDIA_GSP_FIRMWARE_CAP,
                     NVIDIA_GSP_SOURCE_VA) != 0) {
            log_value("nvidia-gsp-stage: firmware source unmap failed", 1U);
            failed = 1;
        } else {
            source_mapped = 0;
        }
    }
    bm_state = ensure_bus_master_off();
    if (bm_state < 0) failed = 1;
    if (bus_master_anomaly) failed = 1;
    return failed ? -1 : 0;
}

static int fail(const char *message) {
    log_value(message, 1U);
    if (release_resources() != 0)
        log_value("nvidia-gsp-stage: cleanup incomplete; kernel owner teardown must retry", 1U);
    return -1;
}

static int booter_profile_matches(const nvidia_gsp_booter_layout_t *layout,
                                  uint32_t fuse_version, uint32_t engine_id,
                                  uint32_t ucode_id, uint32_t signature_count,
                                  uint32_t app_count, uint32_t patch_location,
                                  uint32_t os_data_offset,
                                  uint32_t os_data_size) {
    return layout &&
        layout->fuse_version == fuse_version &&
        layout->engine_id == engine_id &&
        layout->ucode_id == ucode_id &&
        layout->signature_count == signature_count &&
        layout->app_count == app_count &&
        layout->patch_location == patch_location &&
        layout->os_data_offset == os_data_offset &&
        layout->os_data_bytes == os_data_size;
}

static int run_stage(void) {
    if (NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES == 0U) {
        log_value("nvidia-gsp-stage: compile-only profile has no firmware; refusing runtime", 1U);
        return -1;
    }
    kernel_device_info_t info = {0};
    if (driver_pci_get_info(NVIDIA_DEVICE_CAP, &info) != 0 ||
        info.size < sizeof(info) || info.vendor_id != NVIDIA_VENDOR_ID ||
        info.device_id != NVIDIA_DEVICE_ID ||
        info.class_code != NVIDIA_DISPLAY_CLASS)
        return fail("nvidia-gsp-stage: exact RTX 4060 Laptop Device capability mismatch");
    int bm_state = ensure_bus_master_off();
    if (bm_state != 0)
        return fail("nvidia-gsp-stage: Bus Master was unexpectedly active at entry");

    /* Validate every release-bound capability identity before mapping any
     * source or allocating/staging any DMA buffer. UCODES stays opaque;
     * boot containers are parsed only after their source capability hashes
     * and sizes match this release profile. */
    if (!release_bindings_match() ||
        !firmware_capability_matches(NVIDIA_GSP_FIRMWARE_CAP,
            NVIDIA_GSP_PROFILE_FIRMWARE_ID,
            NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES,
            expected_firmware_sha256) ||
        !firmware_capability_matches(NVIDIA_UCODES_FIRMWARE_CAP,
            NVIDIA_UCODES_PROFILE_FIRMWARE_ID,
            NVIDIA_UCODES_PROFILE_FIRMWARE_SIZE_BYTES,
            expected_ucodes_sha256))
        return fail("nvidia-gsp-stage: GSP/UCODES/AD102-family release, capability ID, size, or hash mismatch");
    for (uint32_t index = 0U; index < NVIDIA_BOOT_ASSET_COUNT; ++index) {
        boot_asset_stage_t *asset = &boot_assets[index];
        if (!firmware_capability_matches(asset->capability,
                asset->firmware_id, asset->source_bytes,
                asset->expected_sha256))
            return fail("nvidia-gsp-stage: AD102-family boot asset capability ID, size, or hash mismatch");
    }
    log_value("nvidia-gsp-stage: exact 10de:28a0 / AD107 pinned profile matched", 1U);

    uint64_t expected_source_pages = pages_for_bytes(
        NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES);
    uint64_t actual_source_pages =
        syscall1(SYS_MEMOBJ_GET_PAGES, NVIDIA_GSP_FIRMWARE_CAP);
    uint64_t expected_ucodes_pages = pages_for_bytes(
        NVIDIA_UCODES_PROFILE_FIRMWARE_SIZE_BYTES);
    uint64_t actual_ucodes_pages =
        syscall1(SYS_MEMOBJ_GET_PAGES, NVIDIA_UCODES_FIRMWARE_CAP);
    if (!expected_source_pages || actual_source_pages != expected_source_pages ||
        !expected_ucodes_pages || actual_ucodes_pages != expected_ucodes_pages)
        return fail("nvidia-gsp-stage: paired firmware source size/page mismatch");
    uint64_t total_source_pages = actual_source_pages + actual_ucodes_pages;
    for (uint32_t index = 0U; index < NVIDIA_BOOT_ASSET_COUNT; ++index) {
        boot_asset_stage_t *asset = &boot_assets[index];
        uint64_t expected_pages = pages_for_bytes(asset->source_bytes);
        uint64_t actual_pages =
            syscall1(SYS_MEMOBJ_GET_PAGES, asset->capability);
        if (!asset->source_bytes || !expected_pages ||
            actual_pages != expected_pages)
            return fail("nvidia-gsp-stage: AD102 boot asset source size/page mismatch");
        asset->source_pages = actual_pages;
        total_source_pages += actual_pages;
    }
    if (total_source_pages > NVIDIA_MAX_GLOBAL_PAGES ||
        NVIDIA_STAGE_PROFILE_BROKER_PAGES >
            NVIDIA_MAX_GLOBAL_PAGES - total_source_pages)
        return fail("nvidia-gsp-stage: firmware and AD102 boot asset source page budget mismatch");

    log_value("nvidia-gsp-stage: verified GSP firmware capability ID",
              NVIDIA_GSP_PROFILE_FIRMWARE_ID);
    log_value("nvidia-gsp-stage: verified UCODES firmware capability ID",
              NVIDIA_UCODES_PROFILE_FIRMWARE_ID);
    for (uint32_t index = 0U; index < NVIDIA_BOOT_ASSET_COUNT; ++index)
        log_value("nvidia-gsp-stage: verified AD102 boot asset capability ID",
                  boot_assets[index].firmware_id);

    if (syscall3(SYS_MEMOBJ_MAP, NVIDIA_GSP_FIRMWARE_CAP,
                 NVIDIA_GSP_SOURCE_VA, 0U) != 0)
        return fail("nvidia-gsp-stage: read-only firmware mapping failed");
    source_mapped = 1;

    firmware_span_t fwimage = {0};
    firmware_span_t signature = {0};
    const uint8_t *firmware = (const uint8_t *)(uintptr_t)NVIDIA_GSP_SOURCE_VA;
    if (validate_gsp_elf(firmware, NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES,
                         &fwimage, &signature) != 0)
        return fail("nvidia-gsp-stage: GSP ELF section/release/bounds check failed");

    if (syscall3(SYS_MEMOBJ_MAP, NVIDIA_UCODES_FIRMWARE_CAP,
                 NVIDIA_UCODES_SOURCE_VA, 0U) != 0)
        return fail("nvidia-gsp-stage: UCODES read-only firmware mapping failed");
    ucodes_source_mapped = 1;
    for (uint32_t index = 0U; index < NVIDIA_BOOT_ASSET_COUNT; ++index) {
        boot_asset_stage_t *asset = &boot_assets[index];
        if (syscall3(SYS_MEMOBJ_MAP, asset->capability,
                     asset->source_va, 0U) != 0)
            return fail("nvidia-gsp-stage: AD102 boot asset read-only firmware mapping failed");
        asset->source_mapped = 1;
    }

    /* The extracted bootloader is a container, but WPR V1 points to its raw
     * payload and uses offsets relative to that payload. Validate the full
     * descriptor before allocating outputs, then stage only that image range. */
    const uint8_t *bootloader_source = (const uint8_t *)(uintptr_t)
        boot_assets[0].source_va;
    if (validate_ada_bootloader(bootloader_source,
                                boot_assets[0].source_bytes,
                                &bootloader_layout) != 0)
        return fail("nvidia-gsp-stage: AD102 bootloader container/descriptor bounds check failed");
    boot_assets[0].copy_offset = bootloader_layout.image.offset;
    boot_assets[0].copy_bytes = bootloader_layout.image.size;

    /* Match the bounded nvfw_bin_hdr / nvfw_hs_header_v2 / load-header
     * parser used by the package validator. This reads source bytes only; the
     * source-derived signature-patch descriptor is built separately below and
     * no Falcon state is programmed. */
    for (uint32_t index = 1U; index < NVIDIA_BOOT_ASSET_COUNT; ++index) {
        const uint8_t *booter_source = (const uint8_t *)(uintptr_t)
            boot_assets[index].source_va;
        if (nvidia_gsp_booter_parse(booter_source,
                boot_assets[index].source_bytes,
                &booter_layouts[index - 1U]) != 0)
            return fail("nvidia-gsp-stage: AD102-family booter container/descriptor bounds check failed");
    }
    if (!booter_profile_matches(&booter_layouts[0],
            NVIDIA_BOOTER_LOAD_PROFILE_FUSE_VERSION,
            NVIDIA_BOOTER_LOAD_PROFILE_ENGINE_ID,
            NVIDIA_BOOTER_LOAD_PROFILE_UCODE_ID,
            NVIDIA_BOOTER_LOAD_PROFILE_SIGNATURE_COUNT,
            NVIDIA_BOOTER_LOAD_PROFILE_APP_COUNT,
            NVIDIA_BOOTER_LOAD_PROFILE_PATCH_LOCATION,
            NVIDIA_BOOTER_LOAD_PROFILE_OS_DATA_OFFSET,
            NVIDIA_BOOTER_LOAD_PROFILE_OS_DATA_SIZE))
        return fail("nvidia-gsp-stage: exact 620.85.02 AD107 booter_load metadata mismatch");
    if (!booter_profile_matches(&booter_layouts[1],
            NVIDIA_BOOTER_UNLOAD_PROFILE_FUSE_VERSION,
            NVIDIA_BOOTER_UNLOAD_PROFILE_ENGINE_ID,
            NVIDIA_BOOTER_UNLOAD_PROFILE_UCODE_ID,
            NVIDIA_BOOTER_UNLOAD_PROFILE_SIGNATURE_COUNT,
            NVIDIA_BOOTER_UNLOAD_PROFILE_APP_COUNT,
            NVIDIA_BOOTER_UNLOAD_PROFILE_PATCH_LOCATION,
            NVIDIA_BOOTER_UNLOAD_PROFILE_OS_DATA_OFFSET,
            NVIDIA_BOOTER_UNLOAD_PROFILE_OS_DATA_SIZE))
        return fail("nvidia-gsp-stage: exact 620.85.02 AD107 booter_unload metadata mismatch");

    /* NVIDIA copies only the embedded ucode image into its DMA object; the
     * nvfw_bin_hdr, HS header, signature array, and patch metadata stay in
     * sysmem source storage. Stage the same image range so the handoff IOVA
     * is the base NVIDIA passes to DMATRFBASE. */
    boot_assets[1].copy_offset = booter_layouts[0].image_offset;
    boot_assets[1].copy_bytes = booter_layouts[0].image_bytes;
    boot_assets[2].copy_offset = booter_layouts[1].image_offset;
    boot_assets[2].copy_bytes = booter_layouts[1].image_bytes;

    uint64_t image_pages = pages_for_bytes(fwimage.size);
    uint64_t signature_pages = pages_for_bytes(signature.size);
    nvidia_gsp_radix3_layout_t radix3_layout = {0};
    if (nvidia_gsp_radix3_layout(fwimage.size, &radix3_layout) != 0 ||
        radix3_layout.table_pages > NVIDIA_MAX_DMA_PAGES)
        return fail("nvidia-gsp-stage: GSP image exceeds the source-confirmed Nouveau Radix3 table bounds");
    uint64_t ucodes_pages = pages_for_bytes(
        NVIDIA_UCODES_PROFILE_FIRMWARE_SIZE_BYTES);
    uint64_t ada_boot_dma_pages = 0U;
    for (uint32_t index = 0U; index < NVIDIA_BOOT_ASSET_COUNT; ++index) {
        boot_asset_stage_t *asset = &boot_assets[index];
        uint64_t pages = pages_for_bytes(asset->copy_bytes);
        if (!asset->copy_bytes || pages > asset->profile_dma_pages)
            return fail("nvidia-gsp-stage: AD102 boot asset profile page count mismatch");
        ada_boot_dma_pages += pages;
    }
    uint64_t gsp_dma_pages = image_pages + signature_pages;
    uint64_t total_dma_pages =
        gsp_dma_pages + ucodes_pages + ada_boot_dma_pages +
        radix3_layout.table_pages + NVIDIA_WPR_METADATA_PROFILE_PAGES;
    if (gsp_dma_pages != NVIDIA_GSP_PROFILE_DMA_PAGES ||
        ucodes_pages != NVIDIA_UCODES_PROFILE_DMA_PAGES ||
        radix3_layout.table_pages != NVIDIA_RADIX3_PROFILE_TABLE_PAGES ||
        ada_boot_dma_pages > NVIDIA_ADA_BOOT_ASSETS_PROFILE_DMA_PAGES ||
        total_dma_pages > NVIDIA_STAGE_PROFILE_DMA_PAGES ||
        total_dma_pages > NVIDIA_MAX_DMA_PAGES ||
        total_source_pages +
            (gsp_dma_pages + ada_boot_dma_pages +
             radix3_layout.table_pages +
             NVIDIA_WPR_METADATA_PROFILE_PAGES) >
            NVIDIA_MAX_GLOBAL_PAGES)
        return fail("nvidia-gsp-stage: runtime IOMMU or global page budget exceeded");

    /* The kernel fuse gate requires an existing exact live sealed
     * DMA_DEVICE_READ lease. Establish the .fwimage and signature leases
     * before asking for the fuse value; create_readonly_dma_copy seals both
     * objects and rechecks Bus Master before returning. */
    if (create_readonly_dma_copy(firmware,
                                 NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES,
                                 fwimage.offset, fwimage.size,
                                 NVIDIA_GSP_IMAGE_VA, &image_dma, NULL) != 0)
        return fail("nvidia-gsp-stage: .fwimage DMA mapping/sync failed");
    if (create_readonly_dma_copy(firmware,
                                 NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES,
                                 signature.offset, signature.size,
                                 NVIDIA_GSP_SIGNATURE_VA,
                                 &signature_dma, NULL) != 0)
        return fail("nvidia-gsp-stage: signature DMA mapping/sync failed");
    if (ensure_bus_master_off() != 0 || bus_master_anomaly)
        return fail("nvidia-gsp-stage: Bus Master changed before SEC2 fuse query");

    /* Both exact assets use the same SEC2 ucode id, so one fuse read selects
     * both signatures. The kernel accessor reads the device register for this
     * exact device only after proving the sealed read-only lease above; the
     * profile's expected fuse_version remains only a structural check. This
     * observation selects a signature but does not authenticate it. */
    if (booter_layouts[0].ucode_id != booter_layouts[1].ucode_id)
        return fail("nvidia-gsp-stage: booter load/unload SEC2 fuse domains differ");
    sec2_fuse_version = 0U;
    sec2_fuse_version_valid = 0U;
    int fuse_status = nvidia_gsp_sec2_ucode_fuse_version_provider_v1(
        booter_layouts[0].ucode_id, &sec2_fuse_version);
    if (fuse_status != NVIDIA_GSP_FUSE_PROVIDER_READY)
        return fail("nvidia-gsp-stage: exact-device SEC2 ucode fuse accessor unavailable or invalid");
    sec2_fuse_version_valid = 1U;
    log_value("nvidia-gsp-stage: source-derived SEC2 ucode fuse version",
              sec2_fuse_version);
    for (uint32_t index = 0U; index < 2U; ++index) {
        if (nvidia_gsp_booter_signature_patch_build(
                &booter_layouts[index], sec2_fuse_version,
                sec2_fuse_version_valid,
                &booter_signature_patches[index]) != 0)
            return fail("nvidia-gsp-stage: booter signature patch extent is invalid");
    }

    /* UCODES has no parsed sections. Map the already hash-verified immutable
     * source object directly, avoiding a second 56 MiB broker allocation. */
    if (map_readonly_firmware_dma(NVIDIA_UCODES_FIRMWARE_CAP,
                                  NVIDIA_UCODES_SOURCE_VA,
                                  NVIDIA_UCODES_PROFILE_FIRMWARE_SIZE_BYTES,
                                  ucodes_pages, &ucodes_dma) != 0)
        return fail("nvidia-gsp-stage: direct UCODES DMA mapping/sync failed");
    for (uint32_t index = 0U; index < NVIDIA_BOOT_ASSET_COUNT; ++index) {
        boot_asset_stage_t *asset = &boot_assets[index];
        const uint8_t *source =
            (const uint8_t *)(uintptr_t)asset->source_va;
        booter_patch_ctx_t patch_ctx = {0};
        const booter_patch_ctx_t *patch_ctx_ptr = NULL;
        if (index > 0U) {
            nvidia_gsp_booter_signature_patch_t *patch =
                &booter_signature_patches[index - 1U];
            if (patch->selected_index != UINT32_MAX) {
                patch_ctx.asset_source = source;
                patch_ctx.asset_source_bytes = asset->source_bytes;
                patch_ctx.layout = &booter_layouts[index - 1U];
                patch_ctx.patch = patch;
                patch_ctx_ptr = &patch_ctx;
            }
        }
        if (create_readonly_dma_copy(source, asset->source_bytes,
                                     asset->copy_offset, asset->copy_bytes,
                                     asset->output_va,
                                     asset->buffer, patch_ctx_ptr) != 0)
            return fail("nvidia-gsp-stage: AD102 boot asset DMA mapping/sync failed");
    }
    if (create_radix3_dma_table(fwimage.size, &radix3_layout,
                                &radix3_dma) != 0)
        return fail("nvidia-gsp-stage: Radix3 construction/write seal failed");
    nvidia_gsp_wpr_fb_plan_v1_t wpr_placement_plan = {0};
    int wpr_metadata_status = create_wpr_metadata_dma(
        &fwimage, &signature, &wpr_metadata_dma, &wpr_placement_plan);
    if (wpr_metadata_status < 0)
        return fail("nvidia-gsp-stage: trusted WPR snapshot or CPU serialization failed closed");
    if (ensure_bus_master_off() != 0 || bus_master_anomaly)
        return fail("nvidia-gsp-stage: Bus Master changed during staging");

    /* Build the next source-backed boot stage as a CPU-side SEC2 Booter
     * descriptor. Even with WPR metadata present, no framebuffer placement,
     * SEC2 MMIO/reset authority, or GPU ownership handoff exists, so every
     * execution gate stays closed. */
    nvidia_gsp_sec2_boot_inputs_t boot_inputs = {0};
    boot_inputs.load_layout = &booter_layouts[0];
    boot_inputs.unload_layout = &booter_layouts[1];
    boot_inputs.load_patch = &booter_signature_patches[0];
    boot_inputs.unload_patch = &booter_signature_patches[1];
    boot_inputs.load_image_iova = boot_assets[1].buffer->iova;
    boot_inputs.load_image_bytes = boot_assets[1].copy_bytes;
    boot_inputs.unload_image_iova = boot_assets[2].buffer->iova;
    boot_inputs.unload_image_bytes = boot_assets[2].copy_bytes;
    /* A complete source-profile snapshot produces a sealed device-readable
     * WPR metadata object. Framebuffer placement and hardware ownership stay
     * separate execution gates below. */
    boot_inputs.wpr_meta_iova = wpr_metadata_status == 1
        ? wpr_metadata_dma.iova : 0U;
    boot_inputs.suspend_resume_iova = 0U;
    boot_inputs.wpr_policy_snapshot_valid =
        wpr_metadata_status == 1 ? 1U : 0U;
    /* A valid, device-readable metadata payload does not prove that its
     * framebuffer/WPR interval is reserved or placed in device-visible memory. */
    boot_inputs.wpr_fb_placement_ready =
        nvidia_gsp_wpr_fb_plan_v1_reserved(&wpr_placement_plan) ? 1U : 0U;
    /* The opt-in manifest grants no MMIO BAR/region capability, so
     * SYS_MMIO_MAP has no authority. Keep every execution gate hard-closed
     * until framebuffer placement, reset ownership, and GPU ownership exist. */
    boot_inputs.sec2_mmio_authorized = 0U;
    boot_inputs.reset_ownership_available = 0U;
    boot_inputs.gpu_ownership_available = 0U;
    if (nvidia_gsp_sec2_boot_plan_build(&boot_inputs, &sec2_boot_plan) != 0)
        return fail("nvidia-gsp-stage: SEC2 Booter handoff descriptor construction failed closed");

    log_value("nvidia-gsp-stage: validated .fwimage bytes", fwimage.size);
    log_value("nvidia-gsp-stage: validated signature bytes", signature.size);
    log_value("nvidia-gsp-stage: mapped read-only UCODES bytes",
              NVIDIA_UCODES_PROFILE_FIRMWARE_SIZE_BYTES);
    log_value("nvidia-gsp-stage: staged AD102 bootloader bytes",
              boot_assets[0].copy_bytes);
    log_value("nvidia-gsp-stage: parsed AD102 monitor code offset",
              bootloader_layout.monitor_code.offset);
    log_value("nvidia-gsp-stage: parsed AD102 monitor data offset",
              bootloader_layout.monitor_data.offset);
    log_value("nvidia-gsp-stage: parsed AD102 manifest offset",
              bootloader_layout.manifest.offset);
    log_value("nvidia-gsp-stage: parsed AD102 booter_load app count",
              booter_layouts[0].app_count);
    log_value("nvidia-gsp-stage: parsed AD102 booter_unload app count",
              booter_layouts[1].app_count);
    log_value("nvidia-gsp-stage: mapped read-only Nouveau Radix3 table pages",
              radix3_layout.table_pages);
    log_value("nvidia-gsp-stage: staged AD102 booter_load image bytes",
              boot_assets[1].copy_bytes);
    log_value("nvidia-gsp-stage: staged AD102 booter_unload image bytes",
              boot_assets[2].copy_bytes);
    log_value("nvidia-gsp-stage: read-only GSP DMA pages", gsp_dma_pages);
    log_value("nvidia-gsp-stage: read-only UCODES DMA pages", ucodes_pages);
    log_value("nvidia-gsp-stage: read-only AD102 boot asset DMA pages",
              ada_boot_dma_pages);
    log_value("nvidia-gsp-stage: read-only DMA pages total", total_dma_pages);
    log_value("nvidia-gsp-stage: WPR metadata DMA pages",
              wpr_metadata_dma.dma_mapped ? wpr_metadata_dma.dma_pages : 0U);
    log_value("nvidia-gsp-stage: WPR FB relative placement candidate valid",
              wpr_placement_plan.candidate_valid);
    log_value("nvidia-gsp-stage: WPR FB physical base proved",
              wpr_placement_plan.framebuffer_base_valid);
    log_value("nvidia-gsp-stage: WPR FB allocator reservation proved",
              wpr_placement_plan.reservation_proven);
    log_value("nvidia-gsp-stage: WPR FB device visibility proved",
              wpr_placement_plan.device_visible);
    log_value("nvidia-gsp-stage: WPR FB usable bytes",
              wpr_placement_plan.usable_fb_bytes);
    for (uint32_t index = 0U;
         index < wpr_placement_plan.top_region_count &&
             index < NVIDIA_GSP_WPR_FB_TOP_REGION_COUNT; ++index) {
        log_value("nvidia-gsp-stage: WPR FB top region kind",
                  wpr_placement_plan.top_regions[index].kind);
        log_value("nvidia-gsp-stage: WPR FB top region offset",
                  wpr_placement_plan.top_regions[index].offset);
        log_value("nvidia-gsp-stage: WPR FB top region bytes",
                  wpr_placement_plan.top_regions[index].bytes);
    }
    for (uint32_t index = 0U;
         index < wpr_placement_plan.detail_region_count &&
             index < NVIDIA_GSP_WPR_FB_DETAIL_REGION_COUNT; ++index) {
        log_value("nvidia-gsp-stage: WPR FB payload region kind",
                  wpr_placement_plan.detail_regions[index].kind);
        log_value("nvidia-gsp-stage: WPR FB payload region offset",
                  wpr_placement_plan.detail_regions[index].offset);
        log_value("nvidia-gsp-stage: WPR FB payload region bytes",
                  wpr_placement_plan.detail_regions[index].bytes);
    }
    log_value("nvidia-gsp-stage: SEC2 fuse provider status",
              sec2_fuse_version_valid ? 1U : 0U);
    log_value("nvidia-gsp-stage: booter_load selected signature index",
              sec2_boot_plan.load_patch.selected_index);
    log_value("nvidia-gsp-stage: booter_load signature patched into staging copy",
              sec2_boot_plan.load_patch.applied);
    log_value("nvidia-gsp-stage: booter_unload selected signature index",
              sec2_boot_plan.unload_patch.selected_index);
    log_value("nvidia-gsp-stage: booter_unload signature patched into staging copy",
              sec2_boot_plan.unload_patch.applied);
    log_value("nvidia-gsp-stage: SEC2 booter_load image IOVA",
              sec2_boot_plan.load.image_iova);
    log_value("nvidia-gsp-stage: SEC2 booter_load IMEM VA",
              sec2_boot_plan.load.imem_va);
    log_value("nvidia-gsp-stage: SEC2 booter_load IMEM bytes",
              sec2_boot_plan.load.imem_bytes);
    log_value("nvidia-gsp-stage: SEC2 booter_load DMEM image offset",
              sec2_boot_plan.load.dmem_src_offset);
    log_value("nvidia-gsp-stage: SEC2 booter_load DMEM bytes",
              sec2_boot_plan.load.dmem_bytes);
    log_value("nvidia-gsp-stage: SEC2 booter_load BROM signature DMEM address",
              sec2_boot_plan.load.hs_sig_dmem_addr);
    log_value("nvidia-gsp-stage: SEC2 booter_load engine id mask",
              sec2_boot_plan.load.engine_id_mask);
    log_value("nvidia-gsp-stage: SEC2 booter_load ucode id",
              sec2_boot_plan.load.ucode_id);
    log_value("nvidia-gsp-stage: SEC2 booter_load BOOTVEC",
              sec2_boot_plan.load.bootvec);
    log_value("nvidia-gsp-stage: SEC2 booter_load MAILBOX0",
              sec2_boot_plan.load.mailbox0);
    log_value("nvidia-gsp-stage: SEC2 booter_load MAILBOX1",
              sec2_boot_plan.load.mailbox1);
    log_value("nvidia-gsp-stage: SEC2 booter_unload image IOVA",
              sec2_boot_plan.unload.image_iova);
    log_value("nvidia-gsp-stage: SEC2 booter_unload IMEM VA",
              sec2_boot_plan.unload.imem_va);
    log_value("nvidia-gsp-stage: SEC2 booter_unload IMEM bytes",
              sec2_boot_plan.unload.imem_bytes);
    log_value("nvidia-gsp-stage: SEC2 booter_unload DMEM image offset",
              sec2_boot_plan.unload.dmem_src_offset);
    log_value("nvidia-gsp-stage: SEC2 booter_unload DMEM bytes",
              sec2_boot_plan.unload.dmem_bytes);
    log_value("nvidia-gsp-stage: SEC2 booter_unload BROM signature DMEM address",
              sec2_boot_plan.unload.hs_sig_dmem_addr);
    log_value("nvidia-gsp-stage: SEC2 booter_unload engine id mask",
              sec2_boot_plan.unload.engine_id_mask);
    log_value("nvidia-gsp-stage: SEC2 booter_unload ucode id",
              sec2_boot_plan.unload.ucode_id);
    log_value("nvidia-gsp-stage: SEC2 booter_unload BOOTVEC",
              sec2_boot_plan.unload.bootvec);
    log_value("nvidia-gsp-stage: SEC2 booter_unload MAILBOX0",
              sec2_boot_plan.unload.mailbox0);
    log_value("nvidia-gsp-stage: SEC2 booter_unload MAILBOX1",
              sec2_boot_plan.unload.mailbox1);
    log_value("nvidia-gsp-stage: WPR policy snapshot validated",
              sec2_boot_plan.wpr_policy_snapshot_valid);
    log_value("nvidia-gsp-stage: WPR framebuffer placement ready",
              sec2_boot_plan.wpr_fb_placement_ready);
    log_value("nvidia-gsp-stage: SEC2 Booter handoff blocked flags",
              sec2_boot_plan.blocked);
    log_value("nvidia-gsp-stage: SEC2 Booter handoff ready-to-execute",
              sec2_boot_plan.ready_to_execute);
    if (release_resources() != 0)
        return fail("nvidia-gsp-stage: checked teardown failed");
    if (wpr_metadata_status == 0)
        log_value("nvidia-gsp-stage: WPR metadata not generated; hardware/profile inputs unavailable", 1U);
    else
        log_value("nvidia-gsp-stage: WPR metadata DMA mapped; framebuffer placement unavailable", 1U);
    if (sec2_boot_plan.ready_to_execute)
        log_value("nvidia-gsp-stage: SEC2 Booter handoff descriptor validated; execution still not implemented", 1U);
    else
        log_value("nvidia-gsp-stage: SEC2 Booter handoff descriptor built and blocked; no MMIO, reset, DMA start, or execution", 1U);
    log_value("nvidia-gsp-stage: exact 10de:28a0/AD107 GSP/UCODES/boot-asset DMA staging and CPU SEC2 handoff descriptor complete; GSP not booted", 1U);
    return 0;
}

void _start(void) {
    int rc = run_stage();
    stop_service(rc == 0 ? 0 : 1);
}
