#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver_compat_windows_srb.h"
#include "driver_compat_windows_storport_layout.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

int main(void) {
    CHECK(driver_compat_windows_storport_features_valid(0x0003B1B8U));
    CHECK(!driver_compat_windows_storport_features_valid(0x00040000U));
#if defined(OS_STORPORT_PROBE_OPAQUE_FEATURES) && OS_STORPORT_PROBE_OPAQUE_FEATURES
    CHECK(driver_compat_windows_storport_features_valid(0xC003B1B8U));
    CHECK(!driver_compat_windows_storport_features_valid(0xC007B1B8U));
#else
    CHECK(!driver_compat_windows_storport_features_valid(0xC003B1B8U));
#endif
    const uint8_t code[] = {0xC3U};
    const uint8_t cdb[16] = {0x28U, 0U, 0U, 0U, 0U, 1U, 0U, 0U, 1U};
    uint8_t packet[OS_WINDOWS_SRB_EXT_PACKET_SIZE];
    os_windows_srb_view_t view;
    uint64_t address = 0;
    driver_compat_x64_instance_t *guest = calloc(1, sizeof(*guest));
    CHECK(guest != NULL);
    CHECK(driver_compat_x64_init(guest, code, sizeof(code), NULL, 0U) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, sizeof(packet), &address) == 0);

    const uint8_t inquiry[16] = {0x12U};
    const uint8_t write16[16] = {0x8AU};
    CHECK(!os_windows_srb_scsi_buffer_mapped(0U, inquiry));
    CHECK(!os_windows_srb_scsi_buffer_mapped(0U, cdb));
    CHECK(os_windows_srb_scsi_buffer_mapped(1U, inquiry));
    CHECK(os_windows_srb_scsi_buffer_mapped(2U, inquiry));
    CHECK(!os_windows_srb_scsi_buffer_mapped(2U, cdb));
    CHECK(!os_windows_srb_scsi_buffer_mapped(2U, write16));
    CHECK(!os_windows_srb_scsi_buffer_mapped(2U, NULL));
    CHECK(!os_windows_srb_scsi_buffer_mapped(255U, inquiry));

    for (int extended = 0; extended < 2; ++extended) {
        int size = os_windows_srb_build_scsi(packet, sizeof(packet), extended,
            cdb, 10U, 512U, 0xFFFF680000001000ULL, 0x40U, 0x12340U);
        CHECK(size == (int)(extended ? OS_WINDOWS_SRB_EXT_PACKET_SIZE : OS_WINDOWS_SRB_LEGACY_SIZE));
        CHECK(driver_compat_x64_guest_copy_to(guest, address, packet, (uint32_t)size) == 0);
        CHECK(os_windows_srb_read(guest, address, &view, 1) == 0);
        CHECK(view.extended == extended && view.packet_size == (uint32_t)size);
        CHECK(view.transfer_length == 512U && view.flags == 0x40U);
        CHECK(view.data_buffer == 0xFFFF680000001000ULL && view.miniport_context == 0x12340U);
        CHECK(view.cdb_length == 10U && memcmp(view.cdb, cdb, 16U) == 0);
    }

    const uint32_t bad_offsets[] = {0U, 0x78U, 0x80U, 0xB0U, UINT32_MAX};
    for (unsigned i = 0; i < sizeof(bad_offsets) / sizeof(bad_offsets[0]); ++i) {
        CHECK(os_windows_srb_build_scsi(packet, sizeof(packet), 1, cdb, 10U, 0U, 0U, 0U, 0U) > 0);
        os_windows_srb_put32(packet + 0x78U, bad_offsets[i]);
        CHECK(driver_compat_x64_guest_copy_to(guest, address, packet, sizeof(packet)) == 0);
        CHECK(os_windows_srb_read(guest, address, &view, 1) < 0);
    }
    const uint32_t corrupt_fields[] = {0x8U, 0xCU, 0x10U, 0x30U, 0x38U, 0x48U, 0x84U, 0x90U, 0x94U};
    for (unsigned i = 0; i < sizeof(corrupt_fields) / sizeof(corrupt_fields[0]); ++i) {
        CHECK(os_windows_srb_build_scsi(packet, sizeof(packet), 1, cdb, 10U, 0U, 0U, 0U, 0U) > 0);
        os_windows_srb_put32(packet + corrupt_fields[i], UINT32_MAX);
        CHECK(driver_compat_x64_guest_copy_to(guest, address, packet, sizeof(packet)) == 0);
        CHECK(os_windows_srb_read(guest, address, &view, 1) < 0);
    }
    CHECK(os_windows_srb_read(guest, UINT64_MAX - 7U, &view, 1) < 0);
    CHECK(os_windows_srb_read(guest, address + 1U, &view, 1) < 0);
    CHECK(os_windows_srb_build_scsi(packet, 8U, 1, cdb, 10U, 0U, 0U, 0U, 0U) < 0);
    CHECK(os_windows_srb_build_scsi(packet, sizeof(packet), 1, cdb, 17U, 0U, 0U, 0U, 0U) < 0);
    driver_compat_x64_destroy(guest);
    free(guest);
    puts("PASS legacy and extended SRB wire layout, malformed offsets, guards and truncation");
    return 0;
}
