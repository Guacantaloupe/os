"""Create a valid v8 desktop journal slot and a corrupt newer v9 slot."""
import pathlib
import struct
import sys


def slot(version, generation, preferences):
    header = struct.pack("<IIQ6I", 0x31534B4F, version, generation,
                         0, 25, 600, 100, 100, 0)
    data = bytearray(header + bytes(64 * 16) + struct.pack("<I", preferences))
    checksum = 2166136261
    for byte in data:
        checksum = ((checksum ^ byte) * 16777619) & 0xFFFFFFFF
    return data + struct.pack("<I", checksum)


directory = pathlib.Path(sys.argv[1])
legacy = slot(8, 41, 1)
corrupt = slot(9, 42, 1 | (24 << 8))
corrupt[-1] ^= 0x80
assert len(legacy) == len(corrupt) == 1072
(directory / "legacy-v8.bin").write_bytes(legacy)
(directory / "corrupt-v9.bin").write_bytes(corrupt)
