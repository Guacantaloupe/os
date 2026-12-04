#include "block.h"

#include "../../../third_party/fatfs/include/ff.h"
#include "../../../third_party/fatfs/include/diskio.h"

/* Physical drive numbers map to matching block-device IDs. */
static const block_device_t *drive(BYTE pdrv) {
    const block_device_t *device = block_device_get(pdrv);
    if (!device || device->sector_size != FF_MIN_SS) return 0;
#if !FF_FS_READONLY
    if (!device->write || !device->flush) return 0;
#endif
    return device;
}

DSTATUS disk_initialize(BYTE pdrv) {
    return drive(pdrv) ? 0 : STA_NOINIT;
}

DSTATUS disk_status(BYTE pdrv) {
    return drive(pdrv) ? 0 : STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count) {
    if (!buff || !count) return RES_PARERR;
    if (!drive(pdrv)) return RES_NOTRDY;
    return block_device_read(pdrv, (uint64_t)sector, count, buff) == 0
               ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count) {
    if (!buff || !count) return RES_PARERR;
    if (!drive(pdrv)) return RES_NOTRDY;
    return block_device_write(pdrv, (uint64_t)sector, count, buff) == 0
               ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff) {
    const block_device_t *device;
    device = drive(pdrv);
    if (!device) return RES_NOTRDY;

    switch (cmd) {
    case CTRL_SYNC:
        return block_device_flush(pdrv) == 0 ? RES_OK : RES_ERROR;
    case GET_SECTOR_COUNT:
        if (!buff || device->sector_count > UINT32_MAX) return RES_PARERR;
        *(DWORD *)buff = (DWORD)device->sector_count;
        return RES_OK;
    case GET_SECTOR_SIZE:
        if (!buff || device->sector_size > UINT16_MAX) return RES_PARERR;
        *(WORD *)buff = (WORD)device->sector_size;
        return RES_OK;
    case GET_BLOCK_SIZE:
        if (!buff) return RES_PARERR;
        *(DWORD *)buff = 1;
        return RES_OK;
    default:
        return RES_PARERR;
    }
}
