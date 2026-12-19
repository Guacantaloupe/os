#ifndef KERNEL_USER_INTEL_GUC_DMA_STAGE_H
#define KERNEL_USER_INTEL_GUC_DMA_STAGE_H

/* Shared constants for the opt-in Intel ADLP GuC read-only DMA-staging
 * service. This header describes only the CPU/DMA preparation profile; it
 * grants no MMIO, GGTT, Bus Master, or GuC-start authority. */

#include <stdint.h>

#define INTEL_GUC_DMA_STAGE_PCI_VENDOR_ID 0x8086U
#define INTEL_GUC_DMA_STAGE_PCI_DEVICE_ID 0xA7A8U
#define INTEL_GUC_DMA_STAGE_PCI_CLASS_CODE 0x030000U

#define INTEL_GUC_DMA_STAGE_PAGE_SIZE 4096U
#define INTEL_GUC_DMA_STAGE_MAX_FIRMWARE_BYTES (8ULL * 1024ULL * 1024ULL)
#define INTEL_GUC_DMA_STAGE_CSS_HEADER_BYTES 128U
#define INTEL_GUC_DMA_STAGE_CSS_HEADER_DWORDS 32U
#define INTEL_GUC_DMA_STAGE_RSA_SCRATCH_DWORDS 64U
#define INTEL_GUC_DMA_STAGE_EXPECTED_GUC_MAJOR 70U
#define INTEL_GUC_DMA_STAGE_DMA_ADDRESS_BITS 48U
#define INTEL_GUC_DMA_STAGE_IOVA_ALIGNMENT_PAGES 1U

#define INTEL_GUC_DMA_STAGE_REQUEST_LABEL 0x4F534947444D4130ULL
#define INTEL_GUC_DMA_STAGE_REPLY_LABEL   0x4F534947444D4131ULL
#define INTEL_GUC_DMA_STAGE_PROTOCOL_VERSION 1U

enum {
    INTEL_GUC_DMA_STAGE_STATUS_OK = 0U,
    INTEL_GUC_DMA_STAGE_STATUS_BAD_REQUEST = 1U,
};

typedef struct {
    uint32_t header_size_dwords;
    uint32_t image_size_dwords;
    uint32_t key_size_dwords;
    uint32_t modulus_size_dwords;
    uint32_t exponent_size_dwords;
    uint32_t firmware_version;
    uint32_t submission_version;
    uint64_t ucode_bytes;
    uint64_t upload_bytes;
    uint64_t rsa_offset;
    uint64_t rsa_bytes;
} intel_guc_dma_css_info_t;

#endif
