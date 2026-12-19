#ifndef AMD_NAVI31_PSP_BOOT_H
#define AMD_NAVI31_PSP_BOOT_H

/* Source-pinned PSP 13.0.0 SOS boot constants for the Navi 31 profile.
 *
 * Pinned upstream:
 * ROCm/amdgpu f818e1c3fa05eb652ece8680f63a5eae22daadba
 *
 * - drivers/gpu/drm/amd/amdgpu/psp_v13_0.c:
 *   psp_v13_0_wait_for_bootloader() waits for the complete C2PMSG_35 value to
 *   equal 0x80000000 (bit 31 set, all other bits clear); for MP0 13.0.0 the
 *   retry count is 10. psp_v13_0_bootloader_load_component() copies a
 *   component to psp->fw_pri_bo, writes (fw_pri_mc_addr >> 20) to C2PMSG_36,
 *   writes the bootloader command to C2PMSG_35, and waits again.
 *   psp_v13_0_bootloader_load_sos() does the same for SOS, delays 20 ms,
 *   waits for C2PMSG_81 to change, then reads C2PMSG_58 as the SOS version.
 * - drivers/gpu/drm/amd/amdgpu/amdgpu_psp.h:
 *   PSP_BL__LOAD_SYSDRV = 0x10000, PSP_BL__LOAD_SOSDRV = 0x20000.
 * - drivers/gpu/drm/amd/amdgpu/amdgpu_psp.c:
 *   psp_hw_start() loads SysDrv before SOS. psp_wait_for() polls at 1 us for
 *   adev->usec_timeout iterations; psp_early_init() sets that timeout to
 *   20000 us for the v13 family.
 * - drivers/gpu/drm/amd/include/asic_reg/mp/mp_13_0_2_offset.h:
 *   regMP0_SMN_C2PMSG_35=0x0063, _36=0x0064, _58=0x007A, _81=0x0091.
 *   amdgpu's mm* values are dword indices, so the BAR5 byte offsets are
 *   0x18C, 0x190, 0x1E8, and 0x244 respectively.
 *
 * This header describes the sequence only. It does not authorize or perform
 * a register write, Bus Master enable, reset, firmware handoff, or PSP start.
 */

#define AMD_NAVI31_PSP_BL_LOAD_SYSDRV 0x00010000U
#define AMD_NAVI31_PSP_BL_LOAD_SOSDRV 0x00020000U
#define AMD_NAVI31_PSP_BOOTLOADER_READY_MASK 0x80000000U

/* MP0 IP 13.0.0 uses the short bootloader wait. Other PSP 13.0.x revisions
 * select PSP_VMBX_POLLING_LIMIT (3000), which this Navi 31 profile does not
 * claim. */
#define AMD_NAVI31_PSP_BOOTLOADER_RETRY_COUNT 10U
#define AMD_NAVI31_PSP_WAIT_USEC_TIMEOUT 20000U
#define AMD_NAVI31_PSP_BOOTLOADER_TOTAL_WAIT_US \
    (AMD_NAVI31_PSP_BOOTLOADER_RETRY_COUNT * \
     AMD_NAVI31_PSP_WAIT_USEC_TIMEOUT)
#define AMD_NAVI31_PSP_POLL_STALL_US 100U
#define AMD_NAVI31_PSP_POLLS_PER_RETRY \
    (AMD_NAVI31_PSP_WAIT_USEC_TIMEOUT / AMD_NAVI31_PSP_POLL_STALL_US)
#define AMD_NAVI31_PSP_SOS_HANDSHAKE_DELAY_US 20000U
#define AMD_NAVI31_PSP_SOS_ALIVE_WAIT_US 20000U
#define AMD_NAVI31_PSP_MAILBOX_ADDRESS_SHIFT 20U

#define AMD_NAVI31_PSP_MMIO_BAR 5U
#define AMD_NAVI31_PSP_C2PMSG_35_DWORD 0x0063U
#define AMD_NAVI31_PSP_C2PMSG_36_DWORD 0x0064U
#define AMD_NAVI31_PSP_C2PMSG_58_DWORD 0x007AU
#define AMD_NAVI31_PSP_C2PMSG_81_DWORD 0x0091U
#define AMD_NAVI31_PSP_C2PMSG_35_BYTE \
    (AMD_NAVI31_PSP_C2PMSG_35_DWORD * 4U)
#define AMD_NAVI31_PSP_C2PMSG_36_BYTE \
    (AMD_NAVI31_PSP_C2PMSG_36_DWORD * 4U)
#define AMD_NAVI31_PSP_C2PMSG_58_BYTE \
    (AMD_NAVI31_PSP_C2PMSG_58_DWORD * 4U)
#define AMD_NAVI31_PSP_C2PMSG_81_BYTE \
    (AMD_NAVI31_PSP_C2PMSG_81_DWORD * 4U)

/* The plan is always returned as validated-but-blocked. A future executor
 * needs separate authorities and proofs for every blocker below. */
#define AMD_NAVI31_PSP_BOOT_STATUS_VALIDATED_BLOCKED 1U

#define AMD_NAVI31_PSP_BOOT_BLOCKED_PSP_MC_ADDRESS (1U << 0)
#define AMD_NAVI31_PSP_BOOT_BLOCKED_DEVICE_OWNERSHIP_RESET (1U << 1)
#define AMD_NAVI31_PSP_BOOT_BLOCKED_BUS_MASTER_ENABLE (1U << 2)
#define AMD_NAVI31_PSP_BOOT_BLOCKED_HARDWARE_WRITER (1U << 3)
#define AMD_NAVI31_PSP_BOOT_BLOCKED_BOOTLOADER_NOT_READY (1U << 4)
#define AMD_NAVI31_PSP_BOOT_BLOCKED_MAILBOX_OBSERVATION (1U << 5)
#define AMD_NAVI31_PSP_BOOT_BLOCKED_RUNNING_SOS_VERSION_MISMATCH (1U << 6)
#define AMD_NAVI31_PSP_BOOT_BLOCKED_REQUIRED \
    (AMD_NAVI31_PSP_BOOT_BLOCKED_PSP_MC_ADDRESS | \
     AMD_NAVI31_PSP_BOOT_BLOCKED_DEVICE_OWNERSHIP_RESET | \
     AMD_NAVI31_PSP_BOOT_BLOCKED_BUS_MASTER_ENABLE | \
     AMD_NAVI31_PSP_BOOT_BLOCKED_HARDWARE_WRITER)

/* Hardware actions must remain zero. They are named so a profile or log can
 * prove that no action was taken, rather than merely omitting the field. */
#define AMD_NAVI31_PSP_BOOT_ACTION_PCI_WRITE (1U << 0)
#define AMD_NAVI31_PSP_BOOT_ACTION_MMIO_WRITE (1U << 1)
#define AMD_NAVI31_PSP_BOOT_ACTION_BUS_MASTER_ENABLE (1U << 2)
#define AMD_NAVI31_PSP_BOOT_ACTION_PSP_COMMAND (1U << 3)
#define AMD_NAVI31_PSP_BOOT_ACTION_PSP_STARTED (1U << 4)

_Static_assert(AMD_NAVI31_PSP_C2PMSG_35_BYTE == 0x18CU,
               "C2PMSG_35 BAR5 byte offset changed");
_Static_assert(AMD_NAVI31_PSP_C2PMSG_36_BYTE == 0x190U,
               "C2PMSG_36 BAR5 byte offset changed");
_Static_assert(AMD_NAVI31_PSP_C2PMSG_58_BYTE == 0x1E8U,
               "C2PMSG_58 BAR5 byte offset changed");
_Static_assert(AMD_NAVI31_PSP_C2PMSG_81_BYTE == 0x244U,
               "C2PMSG_81 BAR5 byte offset changed");
_Static_assert(AMD_NAVI31_PSP_BOOTLOADER_TOTAL_WAIT_US == 200000U,
               "bootloader wait budget changed");
_Static_assert(AMD_NAVI31_PSP_POLLS_PER_RETRY == 200U,
               "bootloader poll budget changed");

#endif
