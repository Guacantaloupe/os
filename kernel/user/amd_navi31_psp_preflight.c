/*
 * Opt-in Navi 31 PSP SOS firmware preflight.
 *
 * This Ring 3 service binds one firmware blob to the existing exact PCI
 * profile 1002:744C and validates the read-only AMDGPU firmware container
 * before any future device-facing staging work. It never maps MMIO, creates
 * DMA mappings, enables Bus Master, writes a register, sends a PSP mailbox
 * command, copies firmware to a device, or starts the PSP.
 */

#include "../include/abi/syscall.h"
#include "driver_pci.h"
#include "amd_navi31_psp_profile.h"

#define AMD_NAVI31_PCI_CAP 0U
#define AMD_NAVI31_FIRMWARE_CAP 1U
#define AMD_NAVI31_SOURCE_VA 0x50000000ULL
#define AMD_NAVI31_PAGE_SIZE 4096U
#define AMD_NAVI31_MAX_FIRMWARE_BYTES AMD_NAVI31_PSP_MAX_FIRMWARE_BYTES

typedef unsigned char amd_u8;
typedef unsigned short amd_u16;
typedef unsigned int amd_u32;
typedef unsigned long long amd_u64;

#include "amd_navi31_psp_layout.h"

#if AMD_NAVI31_PSP_PROFILE_SIZE_BYTES == 0U
_Static_assert(AMD_NAVI31_PSP_PROFILE_PAGE_COUNT == 0U,
               "compile-only profile must not claim firmware pages");
#else
_Static_assert(AMD_NAVI31_PSP_PROFILE_SIZE_BYTES >=
                   AMD_NAVI31_PSP_V2_HEADER_BYTES &&
                   AMD_NAVI31_PSP_PROFILE_SIZE_BYTES <=
                       AMD_NAVI31_MAX_FIRMWARE_BYTES,
               "Navi 31 PSP firmware profile has an unsupported size");
_Static_assert(AMD_NAVI31_PSP_PROFILE_PAGE_COUNT ==
                   (AMD_NAVI31_PSP_PROFILE_SIZE_BYTES +
                    AMD_NAVI31_PAGE_SIZE - 1U) / AMD_NAVI31_PAGE_SIZE,
               "Navi 31 PSP firmware page count does not match exact size");
_Static_assert(AMD_NAVI31_PSP_PROFILE_FIRMWARE_ID >= 0x4A000000U &&
                   AMD_NAVI31_PSP_PROFILE_FIRMWARE_ID <= 0x4AFFFFFFU,
               "Navi 31 PSP firmware ID is outside the AMD profile range");
#endif

static const amd_u8 expected_sha256[32] =
    AMD_NAVI31_PSP_PROFILE_SHA256_BYTES;

static void log_value(const char *label, amd_u64 value) {
    (void)syscall2(SYS_DEBUG_U64, (amd_u64)(uintptr_t)label, value);
}

static int bytes_equal(const amd_u8 *left, const amd_u8 *right,
                       amd_u64 size) {
    if (!left || !right) return 0;
    amd_u8 difference = 0U;
    for (amd_u64 index = 0U; index < size; ++index)
        difference |= (amd_u8)(left[index] ^ right[index]);
    return difference == 0U;
}

static int pci_profile_matches(void) {
    kernel_device_info_t info = {0};
    if (driver_pci_get_info(AMD_NAVI31_PCI_CAP, &info) != 0 ||
        info.size < KERNEL_DEVICE_INFO_LEGACY_SIZE ||
        info.vendor_id != 0x1002U || info.device_id != 0x744CU ||
        (info.class_code & 0xFF0000U) != 0x030000U)
        return 0;

    log_value("amd-navi31-psp-preflight: exact PCI identity accepted",
              ((amd_u64)info.vendor_id << 16) | info.device_id);
    return 1;
}

static int firmware_capability_matches(void) {
    kernel_firmware_blob_info_t info = {0};
    if (syscall3(SYS_FIRMWARE_BLOB_INFO, AMD_NAVI31_FIRMWARE_CAP,
                 (amd_u64)(uintptr_t)&info, sizeof(info)) != sizeof(info) ||
        info.size < sizeof(info) || info.version != 1U ||
        info.reserved != 0U || info.reserved1 != 0U ||
        info.firmware_id != AMD_NAVI31_PSP_PROFILE_FIRMWARE_ID ||
        info.byte_size != AMD_NAVI31_PSP_PROFILE_SIZE_BYTES ||
        !bytes_equal(info.sha256, expected_sha256, sizeof(info.sha256)))
        return 0;
    return 1;
}

static int run_preflight(void) {
    if (!AMD_NAVI31_PSP_PROFILE_SIZE_BYTES) {
        log_value("amd-navi31-psp-preflight: compile-only profile refuses runtime",
                  1U);
        return -1;
    }
    if (!pci_profile_matches()) {
        log_value("amd-navi31-psp-preflight: refusing non-Navi31 PCI function",
                  1U);
        return -1;
    }
    if (!firmware_capability_matches()) {
        log_value("amd-navi31-psp-preflight: firmware ID/size/SHA256 mismatch",
                  1U);
        return -1;
    }

    amd_u64 expected_pages = AMD_NAVI31_PSP_PROFILE_PAGE_COUNT;
    amd_u64 actual_pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                                    AMD_NAVI31_FIRMWARE_CAP);
    if (!expected_pages || actual_pages != expected_pages) {
        log_value("amd-navi31-psp-preflight: source page count mismatch",
                  actual_pages);
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, AMD_NAVI31_FIRMWARE_CAP,
                 AMD_NAVI31_SOURCE_VA, 0U) != 0) {
        log_value("amd-navi31-psp-preflight: read-only source map failed", 1U);
        return -1;
    }

    const amd_u8 *firmware =
        (const amd_u8 *)(uintptr_t)AMD_NAVI31_SOURCE_VA;
    amd_psp_sos_info_t info = {0};
    int valid = amd_psp_parse_v2_0(firmware,
                                   AMD_NAVI31_PSP_PROFILE_SIZE_BYTES, &info);
    int unmap_status = syscall2(SYS_MEMOBJ_UNMAP, AMD_NAVI31_FIRMWARE_CAP,
                                AMD_NAVI31_SOURCE_VA);
    if (valid != 0) {
        log_value("amd-navi31-psp-preflight: PSP v2.0 descriptors invalid", 1U);
        return -1;
    }
    if (unmap_status != 0) {
        log_value("amd-navi31-psp-preflight: firmware source unmap failed", 1U);
        return -1;
    }

    log_value("amd-navi31-psp-preflight: PSP firmware IP version",
              ((amd_u64)info.ip_major << 32) | info.ip_minor);
    log_value("amd-navi31-psp-preflight: PSP firmware ucode version",
              info.ucode_version);
    log_value("amd-navi31-psp-preflight: required SysDrv bytes",
              ((amd_u64)info.sysdrv.absolute_offset_bytes << 32) |
                  info.sysdrv.size_bytes);
    log_value("amd-navi31-psp-preflight: SOS payload offset/bytes",
              ((amd_u64)info.sos.absolute_offset_bytes << 32) |
                  info.sos.size_bytes);
    log_value("amd-navi31-psp-preflight: SOS version/size",
              ((amd_u64)info.sos.version << 32) | info.sos.size_bytes);
    log_value("amd-navi31-psp-preflight: PSP v2 descriptor count",
              info.descriptor_count);
    log_value("amd-navi31-psp-preflight: validated only; firmware not staged or started",
              1U);
    return 0;
}

void _start(void) {
    int status = run_preflight();
    (void)syscall1(SYS_THREAD_EXIT, status == 0 ? 0U : 1U);
    for (;;) { }
}
