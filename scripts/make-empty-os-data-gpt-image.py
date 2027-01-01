#!/usr/bin/env python3
"""Create an empty OS /data GPT disk with an unformatted ext4 partition.

This is the no-copy variant of make-os-data-gpt-image.py.  It writes only the
protective MBR, primary/backup GPT headers and partition entry; the partition
area stays sparse until a filesystem is created in it with the loop offset
used by the OS data-image tooling (1048576 bytes).  The partition type GUID is
the same OS_DATA_TYPE_GUID used by make-os-data-gpt-image.py.
"""

from __future__ import annotations

import argparse
import os
import struct
import sys
import uuid
import zlib
from pathlib import Path

SECTOR_SIZE = 512
PARTITION_START_LBA = 2048
GPT_ENTRY_COUNT = 128
GPT_ENTRY_SIZE = 128
GPT_TABLE_SECTORS = GPT_ENTRY_COUNT * GPT_ENTRY_SIZE // SECTOR_SIZE
OS_DATA_TYPE_GUID = uuid.UUID("a9d5c020-317c-4d7a-9000-4f5344415441")
GPT_SIGNATURE = b"EFI PART"


def fail(message: str) -> "NoReturn":
    raise SystemExit(f"make-empty-os-data-gpt-image: {message}")


def gpt_header(*, current_lba: int, backup_lba: int, first_usable: int,
               last_usable: int, disk_guid: uuid.UUID, entries_lba: int,
               entries_crc: int) -> bytes:
    header = struct.pack(
        "<8sIIIIQQQQ16sQIII",
        GPT_SIGNATURE,
        0x00010000,
        92,
        0,
        0,
        current_lba,
        backup_lba,
        first_usable,
        last_usable,
        disk_guid.bytes_le,
        entries_lba,
        GPT_ENTRY_COUNT,
        GPT_ENTRY_SIZE,
        entries_crc,
    )
    checksum = zlib.crc32(header) & 0xFFFFFFFF
    return header[:16] + struct.pack("<I", checksum) + header[20:]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--partition-mib", required=True, type=int)
    args = parser.parse_args()

    if args.partition_mib < 2 or args.partition_mib > 4096:
        fail("--partition-mib must be in 2..4096")
    if args.output.exists():
        fail(f"refusing to overwrite existing data disk: {args.output}")

    partition_sectors = args.partition_mib * 1024 * 1024 // SECTOR_SIZE
    backup_header_lba = PARTITION_START_LBA + partition_sectors + GPT_TABLE_SECTORS
    last_usable_lba = backup_header_lba - GPT_TABLE_SECTORS - 1
    partition_last_lba = PARTITION_START_LBA + partition_sectors - 1
    if partition_last_lba > last_usable_lba:
        fail("partition does not fit before the backup GPT")
    total_sectors = backup_header_lba + 1

    disk_guid = uuid.uuid4()
    partition_guid = uuid.uuid4()
    partition_name = "OS Data".encode("utf-16le").ljust(72, b"\x00")
    entry = struct.pack(
        "<16s16sQQQ72s",
        OS_DATA_TYPE_GUID.bytes_le,
        partition_guid.bytes_le,
        PARTITION_START_LBA,
        partition_last_lba,
        0,
        partition_name,
    )
    entries = entry + bytes(GPT_ENTRY_COUNT * GPT_ENTRY_SIZE - len(entry))
    entries_crc = zlib.crc32(entries) & 0xFFFFFFFF
    first_usable_lba = GPT_TABLE_SECTORS + 2
    primary_header = gpt_header(
        current_lba=1,
        backup_lba=backup_header_lba,
        first_usable=first_usable_lba,
        last_usable=last_usable_lba,
        disk_guid=disk_guid,
        entries_lba=2,
        entries_crc=entries_crc,
    )
    backup_entries_lba = backup_header_lba - GPT_TABLE_SECTORS
    backup_header = gpt_header(
        current_lba=backup_header_lba,
        backup_lba=1,
        first_usable=first_usable_lba,
        last_usable=last_usable_lba,
        disk_guid=disk_guid,
        entries_lba=backup_entries_lba,
        entries_crc=entries_crc,
    )

    protective_mbr = bytearray(SECTOR_SIZE)
    struct.pack_into("<B3sB3sII", protective_mbr, 446,
                     0, b"\x00\x02\x00", 0xEE, b"\xff\xff\xff",
                     1, min(total_sectors - 1, 0xFFFFFFFF))
    protective_mbr[510:512] = b"\x55\xaa"

    try:
        with args.output.open("xb") as disk:
            disk.truncate(total_sectors * SECTOR_SIZE)
            disk.seek(0)
            disk.write(protective_mbr)
            disk.seek(SECTOR_SIZE)
            disk.write(primary_header)
            disk.seek(2 * SECTOR_SIZE)
            disk.write(entries)
            disk.seek(backup_entries_lba * SECTOR_SIZE)
            disk.write(entries)
            disk.seek(backup_header_lba * SECTOR_SIZE)
            disk.write(backup_header)
            disk.flush()
            os.fsync(disk.fileno())
    except OSError as error:
        args.output.unlink(missing_ok=True)
        fail(f"failed while writing {args.output}: {error}")

    print(
        f"created empty {args.output}: partition_mib={args.partition_mib} "
        f"partition_sectors={partition_sectors} total_bytes="
        f"{total_sectors * SECTOR_SIZE} type_guid={OS_DATA_TYPE_GUID}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
