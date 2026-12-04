#ifndef KERNEL_STORAGE_FATFS_MOUNT_H
#define KERNEL_STORAGE_FATFS_MOUNT_H

#include <stdint.h>
#include "../../../third_party/fatfs/include/ff.h"

FRESULT fatfs_mount_root(void);
void fatfs_unmount_root(void);
int fatfs_vfs_register_root(void);
/* FatFs physical drive numbers are the matching kernel block-device IDs. */
FRESULT fatfs_mount_drive(uint8_t drive);
void fatfs_unmount_drive(uint8_t drive);
int fatfs_vfs_register_drive(uint8_t drive, const char *mount_point);
int fatfs_vfs_register_drive_readonly(uint8_t drive,
                                      const char *mount_point);

#endif
