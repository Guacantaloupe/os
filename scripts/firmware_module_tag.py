#!/usr/bin/env python3
"""Print the boot-module tag for one bounded OS driver firmware blob."""

import argparse
import hashlib
from pathlib import Path

MAX_FIRMWARE_BYTES = 64 * 1024 * 1024
UINT32_MAX = 0xFFFFFFFF


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware_id", help="opaque 32-bit ID (decimal or 0x-prefixed hex)")
    parser.add_argument("firmware_file", type=Path)
    args = parser.parse_args()
    try:
        firmware_id = int(args.firmware_id, 0)
    except ValueError as error:
        parser.error(f"invalid firmware ID: {error}")
    if firmware_id < 0 or firmware_id > UINT32_MAX:
        parser.error("firmware ID must fit in 32 bits")
    try:
        payload = args.firmware_file.read_bytes()
    except OSError as error:
        parser.error(f"cannot read firmware file: {error}")
    if not payload or len(payload) > MAX_FIRMWARE_BYTES:
        parser.error("firmware file must contain 1 through 67108864 bytes")
    print(f"firmware:{firmware_id:08x}:{hashlib.sha256(payload).hexdigest()}")
    print(f"size_bytes: {len(payload)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
