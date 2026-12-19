#ifndef NVIDIA_GSP_BOOT_HANDOFF_H
#define NVIDIA_GSP_BOOT_HANDOFF_H

/* CPU-only, bounded SEC2 Booter handoff planning for the AD107 profile.
 *
 * The field values below are taken from the pinned NVIDIA 620.85.02 kernel
 * sources, not guessed from the extracted binaries:
 *
 * - s_allocateUcodeFromBinArchive() in
 *   src/nvidia/src/kernel/gpu/gsp/kernel_gsp_booter.c selects the boot-from-HS
 *   layout: appCodeOffset/appCodeSize become IMEM VA/size, osDataOffset/
 *   osDataSize become DMEM offset/size, hsSigDmemAddr is patchLoc-dataOffset,
 *   and engineId/ucodeId come from the patch metadata.
 * - s_patchBooterUcodeSignature() in the same file selects
 *   numSigs-1-fuseVersion when more than one signature is present and copies
 *   one full signature to patchLoc inside the image.
 * - kgspExecuteHsFalcon_GA102() and s_dmaTransfer_GA102() in
 *   src/nvidia/src/kernel/gpu/gsp/arch/ampere/kernel_gsp_falcon_ga102.c define
 *   the 256-byte IMEM/DMEM DMA, BROM PKC parameters, BOOTVEC, mailbox, start,
 *   and halt sequence.
 * - kgspExecuteBooterLoad_TU102() in
 *   src/nvidia/src/kernel/gpu/gsp/arch/turing/kernel_gsp_booter_tu102.c runs
 *   that Falcon sequence on SEC2 and passes the WPR metadata address in
 *   MAILBOX0/MAILBOX1.
 * - ksec2ReadUcodeFuseVersion_GA100() in
 *   src/nvidia/src/kernel/gpu/sec2/arch/ampere/kernel_sec2_ga100.c is the
 *   fuse read used for the signature selection above. AD107 selects this
 *   HAL in src/nvidia/generated/g_kernel_sec2_nvoc.c.
 *
 * This header builds a descriptor and signature-patch plan only. It does not
 * map MMIO, reset SEC2, program BROM registers, DMA a booter onto the device,
 * write mailboxes, execute firmware, or boot GSP. The service still refuses
 * to execute because reserved WPR/FB placement, SEC2 MMIO grant, reset
 * ownership, and GPU ownership interface are not available. */

#include <stdint.h>

#include "nvidia_gsp_boot_prepare.h"

#define NVIDIA_GSP_SEC2_BOOT_FROM_HS 1U
#define NVIDIA_GSP_SEC2_DMA_BLOCK_BYTES 256U
#define NVIDIA_GSP_SEC2_INVALID_DMEM_VA 0xFFFFFFFFU
#define NVIDIA_GSP_SEC2_PKC_ALGO_RSA3K 1U
#define NVIDIA_GSP_SEC2_WPR_META_BYTES 256U
#define NVIDIA_GSP_SEC2_MAILBOX_NO_DATA 0xFFU

/* The fuse provider may return READY only
 * after reading the exact SEC2 fuse register for ucode_id through the
 * kernel-mediated exact-device accessor. That accessor requires the caller's
 * existing exact live sealed read-only DMA_DEVICE_READ lease, so the service
 * prepares and seals its .fwimage/signature mappings before querying the fuse.
 * The kernel may set only Memory Space Enable inside that accessor after its
 * exact BAR0/MSI-X and Bus Master checks; the service has no PCI write right.
 * The manifest, extracted firmware, and compiled profile are not valid fuse
 * sources. This value selects a signature; it does not authenticate it. */
#define NVIDIA_GSP_FUSE_PROVIDER_UNAVAILABLE 0
#define NVIDIA_GSP_FUSE_PROVIDER_READY 1

/* Reasons a complete Booter handoff cannot be executed yet. */
#define NVIDIA_GSP_BOOT_BLOCKED_WPR_LAYOUT (1U << 0)
#define NVIDIA_GSP_BOOT_BLOCKED_WPR_METADATA (1U << 1)
#define NVIDIA_GSP_BOOT_BLOCKED_UCODE_FUSE (1U << 2)
#define NVIDIA_GSP_BOOT_BLOCKED_SIGNATURE_PATCH (1U << 3)
#define NVIDIA_GSP_BOOT_BLOCKED_SEC2_MMIO (1U << 4)
#define NVIDIA_GSP_BOOT_BLOCKED_RESET_OWNERSHIP (1U << 5)
#define NVIDIA_GSP_BOOT_BLOCKED_GPU_OWNERSHIP (1U << 6)
#define NVIDIA_GSP_BOOT_BLOCKED_WPR_SNAPSHOT (1U << 7)
#define NVIDIA_GSP_BOOT_BLOCKED_REQUIRED \
    ((1U << 8) - 1U)

/* The SEC2 fuse value is 1-indexed by ucode id in NVIDIA's HAL. */
int nvidia_gsp_sec2_ucode_fuse_version_provider_v1(
    uint32_t ucode_id, uint32_t *fuse_version_out);

typedef struct {
    uint64_t image_iova;
    uint64_t image_bytes;
    uint32_t boot_type;
    uint32_t imem_pa;
    uint32_t imem_va;
    uint32_t imem_bytes;
    uint32_t imem_src_offset;
    uint32_t dmem_pa;
    uint32_t dmem_va;
    uint32_t dmem_bytes;
    uint32_t dmem_src_offset;
    uint32_t hs_sig_dmem_addr;
    uint32_t engine_id_mask;
    uint32_t ucode_id;
    uint32_t bootvec;
    uint32_t mailbox0;
    uint32_t mailbox1;
    uint32_t dma_block_bytes;
    uint32_t pkc_mod_sel_algo;
    uint32_t imem_sec;
    uint32_t dmem_sec;
    uint32_t dmem_set_dmtag;
} nvidia_gsp_sec2_booter_handoff_t;

typedef struct {
    uint32_t apply_required;
    uint32_t applied;
    uint32_t signature_count;
    uint32_t signature_bytes;
    uint32_t selected_index;
    uint32_t fuse_version;
    uint32_t fuse_version_valid;
    uint32_t fuse_required;
    uint32_t patch_offset;
} nvidia_gsp_booter_signature_patch_t;

typedef struct {
    nvidia_gsp_sec2_booter_handoff_t load;
    nvidia_gsp_sec2_booter_handoff_t unload;
    nvidia_gsp_booter_signature_patch_t load_patch;
    nvidia_gsp_booter_signature_patch_t unload_patch;
    uint64_t wpr_meta_iova;
    uint32_t wpr_meta_bytes;
    uint32_t wpr_policy_snapshot_valid;
    uint32_t wpr_fb_placement_ready;
    uint32_t blocked;
    uint32_t ready_to_execute;
} nvidia_gsp_sec2_boot_plan_t;

typedef struct {
    const nvidia_gsp_booter_layout_t *load_layout;
    const nvidia_gsp_booter_layout_t *unload_layout;
    const nvidia_gsp_booter_signature_patch_t *load_patch;
    const nvidia_gsp_booter_signature_patch_t *unload_patch;
    uint64_t load_image_iova;
    uint64_t load_image_bytes;
    uint64_t unload_image_iova;
    uint64_t unload_image_bytes;
    uint64_t wpr_meta_iova;
    uint64_t suspend_resume_iova;
    uint32_t wpr_policy_snapshot_valid;
    uint32_t wpr_fb_placement_ready;
    uint32_t sec2_mmio_authorized;
    uint32_t reset_ownership_available;
    uint32_t gpu_ownership_available;
} nvidia_gsp_sec2_boot_inputs_t;

/* Build the per-booter signature selection and patch extent. If more than one
 * signature is present and no trusted fuse value is available, the descriptor
 * is still returned with selected_index == UINT32_MAX so the caller can report
 * the exact blocked reason. */
static inline int nvidia_gsp_booter_signature_patch_build(
    const nvidia_gsp_booter_layout_t *layout,
    uint32_t fuse_version, uint32_t fuse_version_valid,
    nvidia_gsp_booter_signature_patch_t *patch_out) {
    if (!layout || !patch_out || !layout->signature_count ||
        layout->signature_count > NVIDIA_GSP_BOOTER_MAX_SIGNATURES ||
        !layout->signature_bytes_each ||
        (uint64_t)layout->signature_count * layout->signature_bytes_each !=
            layout->signature_bytes ||
        layout->patch_location >= layout->image_bytes ||
        layout->signature_bytes_each >
            layout->image_bytes - layout->patch_location)
        return -1;

    nvidia_gsp_booter_signature_patch_t patch = {0};
    patch.apply_required = 1U;
    patch.signature_count = layout->signature_count;
    patch.signature_bytes = layout->signature_bytes_each;
    patch.patch_offset = layout->patch_location;
    patch.fuse_version = fuse_version;
    patch.fuse_version_valid = fuse_version_valid ? 1U : 0U;
    patch.fuse_required = layout->signature_count > 1U;
    if (patch.fuse_required) {
        patch.selected_index = (patch.fuse_version_valid &&
            fuse_version < layout->signature_count)
            ? layout->signature_count - 1U - fuse_version
            : UINT32_MAX;
    } else {
        patch.selected_index = 0U;
    }
    *patch_out = patch;
    return 0;
}

/* Select and copy one signature into the staged booter image before the
 * object is made read-only. This is the CPU equivalent of
 * s_patchBooterUcodeSignature(); it does not authenticate the signature. */
static inline int nvidia_gsp_booter_signature_patch_apply(
    uint8_t *image_copy, uint64_t image_copy_bytes,
    const uint8_t *source, uint64_t source_bytes,
    const nvidia_gsp_booter_layout_t *layout,
    nvidia_gsp_booter_signature_patch_t *patch) {
    if (!image_copy || !source || !layout || !patch ||
        !patch->apply_required || patch->applied ||
        patch->selected_index == UINT32_MAX ||
        patch->selected_index >= layout->signature_count ||
        patch->signature_count != layout->signature_count ||
        patch->signature_bytes != layout->signature_bytes_each ||
        patch->patch_offset != layout->patch_location ||
        layout->image_bytes != image_copy_bytes ||
        !patch->signature_bytes ||
        patch->patch_offset > image_copy_bytes ||
        patch->signature_bytes > image_copy_bytes - patch->patch_offset)
        return -1;

    uint64_t signature_offset = layout->signature_offset +
        (uint64_t)patch->selected_index * patch->signature_bytes;
    if (signature_offset > source_bytes ||
        patch->signature_bytes > source_bytes - signature_offset)
        return -1;

    uint8_t difference = 0U;
    for (uint32_t i = 0U; i < patch->signature_bytes; ++i) {
        image_copy[patch->patch_offset + i] = source[signature_offset + i];
        difference |= (uint8_t)(image_copy[patch->patch_offset + i] ^
                                source[signature_offset + i]);
    }
    if (difference)
        return -1;
    patch->applied = 1U;
    return 0;
}

/* Build the SEC2 BOOT_FROM_HS descriptor for one parsed booter asset. */
static inline int nvidia_gsp_sec2_booter_handoff_build(
    const nvidia_gsp_booter_layout_t *layout,
    uint64_t image_iova, uint64_t image_bytes,
    uint64_t mailbox_data_iova, uint32_t mailbox_empty_value,
    const nvidia_gsp_booter_signature_patch_t *patch,
    nvidia_gsp_sec2_booter_handoff_t *handoff_out) {
    if (!layout || !patch || !handoff_out || layout->app_count != 1U ||
        !image_iova || (image_iova & (NVIDIA_GSP_SEC2_DMA_BLOCK_BYTES - 1U)) ||
        image_iova >= (1ULL << 48) || !image_bytes ||
        image_bytes != layout->image_bytes ||
        image_bytes > (1ULL << 48) - image_iova ||
        !layout->app_code_bytes || !layout->os_data_bytes ||
        layout->app_code_bytes > image_bytes ||
        (layout->app_code_offset % NVIDIA_GSP_SEC2_DMA_BLOCK_BYTES) ||
        (layout->app_code_bytes % NVIDIA_GSP_SEC2_DMA_BLOCK_BYTES) ||
        (layout->os_data_bytes % NVIDIA_GSP_SEC2_DMA_BLOCK_BYTES) ||
        (layout->os_data_offset % NVIDIA_GSP_SEC2_DMA_BLOCK_BYTES) ||
        layout->patch_location < layout->os_data_offset ||
        layout->patch_location >= layout->image_bytes ||
        layout->signature_bytes_each >
            layout->image_bytes - layout->patch_location ||
        layout->signature_bytes_each != patch->signature_bytes ||
        layout->patch_location != patch->patch_offset ||
        !patch->signature_bytes ||
        !nvidia_gsp_booter_span_ok(image_bytes, layout->app_code_offset,
                                   layout->app_code_bytes) ||
        !nvidia_gsp_booter_span_ok(image_bytes, layout->os_data_offset,
                                   layout->os_data_bytes))
        return -1;

    uint32_t hs_sig_dmem_addr =
        layout->patch_location - layout->os_data_offset;
    if ((uint64_t)hs_sig_dmem_addr + patch->signature_bytes >
            layout->os_data_bytes)
        return -1;
    if (mailbox_data_iova) {
        if ((mailbox_data_iova & (NVIDIA_GSP_SEC2_DMA_BLOCK_BYTES - 1U)) ||
            mailbox_data_iova >= (1ULL << 48))
            return -1;
    } else if (mailbox_empty_value != 0U &&
               mailbox_empty_value != NVIDIA_GSP_SEC2_MAILBOX_NO_DATA) {
        return -1;
    }

    nvidia_gsp_sec2_booter_handoff_t handoff = {0};
    handoff.image_iova = image_iova;
    handoff.image_bytes = image_bytes;
    handoff.boot_type = NVIDIA_GSP_SEC2_BOOT_FROM_HS;
    handoff.imem_pa = 0U;
    /* NVIDIA sets imemVa = header.appCodeOffset and DMAs the first
     * appCodeSize bytes from the image base to IMEM at that VA. */
    handoff.imem_va = layout->app_code_offset;
    handoff.imem_bytes = layout->app_code_bytes;
    handoff.imem_src_offset = 0U;
    handoff.dmem_pa = 0U;
    handoff.dmem_va = NVIDIA_GSP_SEC2_INVALID_DMEM_VA;
    handoff.dmem_bytes = layout->os_data_bytes;
    handoff.dmem_src_offset = layout->os_data_offset;
    handoff.hs_sig_dmem_addr = hs_sig_dmem_addr;
    handoff.engine_id_mask = layout->engine_id;
    handoff.ucode_id = layout->ucode_id;
    handoff.bootvec = handoff.imem_va;
    handoff.mailbox0 = mailbox_data_iova
        ? (uint32_t)mailbox_data_iova : mailbox_empty_value;
    handoff.mailbox1 = mailbox_data_iova
        ? (uint32_t)(mailbox_data_iova >> 32) : mailbox_empty_value;
    handoff.dma_block_bytes = NVIDIA_GSP_SEC2_DMA_BLOCK_BYTES;
    handoff.pkc_mod_sel_algo = NVIDIA_GSP_SEC2_PKC_ALGO_RSA3K;
    handoff.imem_sec = 1U;
    handoff.dmem_sec = 0U;
    handoff.dmem_set_dmtag = 0U;
    *handoff_out = handoff;
    return 0;
}

/* Assemble the load and unload descriptors plus the explicit execution gates.
 * The function validates every source-derived extent even when an execution
 * gate is closed, so a malformed asset cannot be reported as merely blocked. */
static inline int nvidia_gsp_sec2_boot_plan_build(
    const nvidia_gsp_sec2_boot_inputs_t *in,
    nvidia_gsp_sec2_boot_plan_t *plan_out) {
    if (!in || !plan_out || !in->load_layout || !in->unload_layout ||
        !in->load_patch || !in->unload_patch)
        return -1;

    nvidia_gsp_sec2_boot_plan_t plan = {0};
    if (nvidia_gsp_sec2_booter_handoff_build(
            in->load_layout, in->load_image_iova, in->load_image_bytes,
            in->wpr_meta_iova, 0U, in->load_patch, &plan.load) != 0 ||
        nvidia_gsp_sec2_booter_handoff_build(
            in->unload_layout, in->unload_image_iova, in->unload_image_bytes,
            in->suspend_resume_iova, NVIDIA_GSP_SEC2_MAILBOX_NO_DATA,
            in->unload_patch, &plan.unload) != 0)
        return -1;
    plan.load_patch = *in->load_patch;
    plan.unload_patch = *in->unload_patch;
    plan.wpr_meta_iova = in->wpr_meta_iova;
    plan.wpr_meta_bytes = in->wpr_meta_iova
        ? NVIDIA_GSP_SEC2_WPR_META_BYTES : 0U;
    plan.wpr_policy_snapshot_valid =
        in->wpr_policy_snapshot_valid ? 1U : 0U;
    plan.wpr_fb_placement_ready = in->wpr_fb_placement_ready ? 1U : 0U;

    if (!plan.wpr_fb_placement_ready)
        plan.blocked |= NVIDIA_GSP_BOOT_BLOCKED_WPR_LAYOUT;
    if (!in->wpr_meta_iova)
        plan.blocked |= NVIDIA_GSP_BOOT_BLOCKED_WPR_METADATA;
    if (!plan.wpr_policy_snapshot_valid)
        plan.blocked |= NVIDIA_GSP_BOOT_BLOCKED_WPR_SNAPSHOT;
    if ((plan.load_patch.fuse_required &&
         (!plan.load_patch.fuse_version_valid ||
          plan.load_patch.selected_index == UINT32_MAX)) ||
        (plan.unload_patch.fuse_required &&
         (!plan.unload_patch.fuse_version_valid ||
          plan.unload_patch.selected_index == UINT32_MAX)))
        plan.blocked |= NVIDIA_GSP_BOOT_BLOCKED_UCODE_FUSE;
    if (!plan.load_patch.applied || !plan.unload_patch.applied)
        plan.blocked |= NVIDIA_GSP_BOOT_BLOCKED_SIGNATURE_PATCH;
    if (!in->sec2_mmio_authorized)
        plan.blocked |= NVIDIA_GSP_BOOT_BLOCKED_SEC2_MMIO;
    if (!in->reset_ownership_available)
        plan.blocked |= NVIDIA_GSP_BOOT_BLOCKED_RESET_OWNERSHIP;
    if (!in->gpu_ownership_available)
        plan.blocked |= NVIDIA_GSP_BOOT_BLOCKED_GPU_OWNERSHIP;
    plan.ready_to_execute = plan.blocked == 0U;
    *plan_out = plan;
    return 0;
}

#endif
