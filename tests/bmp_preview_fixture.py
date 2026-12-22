"""Create the two-row BMP fixture or verify its colors in a QEMU PPM capture."""
import re
import struct
import sys
from pathlib import Path

COLORS = [(197, 41, 83), (32, 181, 107), (57, 92, 213), (224, 152, 39)]


def create(path):
    pixels = bytearray()
    for row in (COLORS[2:], COLORS[:2]):
        for r, g, b in row:
            pixels.extend((b, g, r))
        pixels.extend(b"\0\0")
    header = struct.pack("<2sIHHI", b"BM", 54 + len(pixels), 0, 0, 54)
    header += struct.pack("<IiiHHIIiiII", 40, 2, 2, 1, 24, 0, len(pixels), 0, 0, 0, 0)
    Path(path).write_bytes(header + pixels)


def create_large(path):
    width, height = 128, 64
    pixels = bytearray()
    for y in reversed(range(height)):
        for x in range(width):
            r, g, b = COLORS[(2 if y >= height // 2 else 0) + (x >= width // 2)]
            pixels.extend((b, g, r))
    header = struct.pack("<2sIHHI", b"BM", 54 + len(pixels), 0, 0, 54)
    header += struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, len(pixels), 0, 0, 0, 0)
    Path(path).write_bytes(header + pixels)


def check(path, minimum=64, right_only=False, region=None):
    data = Path(path).read_bytes()
    match = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255[ \t\r\n]", data)
    if not match:
        raise ValueError("invalid PPM header")
    width, height = map(int, match.groups())
    pixels = data[match.end():]
    if len(pixels) != width * height * 3:
        raise ValueError("invalid PPM size")
    if region is not None:
        x, y, w, h = region
        if min(x, y) < 0 or min(w, h) <= 0 or x + w > width or y + h > height:
            raise ValueError("invalid PPM region")
        pixels = b"".join(pixels[((y + row) * width + x) * 3:
                                  ((y + row) * width + x + w) * 3] for row in range(h))
    counts = [0] * len(COLORS)
    colors = {bytes(color): index for index, color in enumerate(COLORS)}
    for offset in range(0, len(pixels), 3):
        index = colors.get(pixels[offset:offset + 3])
        if index is not None:
            counts[index] += 1
    if right_only:
        if counts[0] >= minimum or counts[2] >= minimum or min(counts[1], counts[3]) < minimum:
            raise ValueError(f"unexpected panned preview colors: {counts}")
    elif min(counts) < minimum:
        raise ValueError(f"missing preview colors: {counts}")
    print(f"BMP preview framebuffer colors PASS: {counts}")


if __name__ == "__main__":
    if sys.argv[1] == "check-right":
        check(sys.argv[2], 64, True, tuple(map(int, sys.argv[3:7])))
    elif sys.argv[1] == "check":
        check(sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 64)
    else:
        {"create": create, "create-large": create_large}[sys.argv[1]](sys.argv[2])
