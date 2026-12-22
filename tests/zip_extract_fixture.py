"""Generate deterministic ZIP extraction fixtures for the desktop QEMU test."""

import pathlib
import struct
import sys
import zipfile


def create(directory):
    directory = pathlib.Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(directory / "good.zip", "w") as archive:
        archive.writestr("nested/", b"", compress_type=zipfile.ZIP_STORED)
        archive.writestr("README.txt", b"stored archive contents\n",
                         compress_type=zipfile.ZIP_STORED)
        archive.writestr("nested/payload.txt", b"deflate test data\n" * 5000,
                         compress_type=zipfile.ZIP_DEFLATED)
        archive.writestr("nested/empty.txt", b"", compress_type=zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(directory / "bad.zip", "w") as archive:
        archive.writestr("broken.txt", b"checksum must fail",
                         compress_type=zipfile.ZIP_STORED)
    path = directory / "bad.zip"
    with zipfile.ZipFile(path) as archive:
        offset = archive.infolist()[0].header_offset
    data = bytearray(path.read_bytes())
    name_length, extra_length = struct.unpack_from("<HH", data, offset + 26)
    data[offset + 30 + name_length + extra_length] ^= 1
    path.write_bytes(data)


if __name__ == "__main__":
    create(sys.argv[1])
