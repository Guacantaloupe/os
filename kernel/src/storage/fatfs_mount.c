#include "../../../third_party/fatfs/include/ff.h"
#include "fatfs_mount.h"

static FATFS volumes[FF_VOLUMES];
static uint8_t mounted[FF_VOLUMES];

FRESULT fatfs_mount_drive(uint8_t drive) {
    if (drive >= FF_VOLUMES) return FR_INVALID_DRIVE;
    char logical_drive[3] = {(char)('0' + drive), ':', '\0'};
    FRESULT result = f_mount(&volumes[drive], logical_drive, 1);
    mounted[drive] = result == FR_OK;
    return result;
}

void fatfs_unmount_drive(uint8_t drive) {
    if (drive >= FF_VOLUMES || !mounted[drive]) return;
    char logical_drive[3] = {(char)('0' + drive), ':', '\0'};
    (void)f_mount(0, logical_drive, 0);
    mounted[drive] = 0;
}

/* Mount the first registered block device as the root FAT volume. Returns a
 * FatFs status so boot policy can decide whether to continue without a root. */
FRESULT fatfs_mount_root(void) {
    return fatfs_mount_drive(0);
}

void fatfs_unmount_root(void) {
    fatfs_unmount_drive(0);
}
