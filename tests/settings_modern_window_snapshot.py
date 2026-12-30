"""Crop a QMP PPM screenshot to the modern Settings client window.

Usage: python settings_modern_window_snapshot.py FULL.ppm WINDOW.ppm X Y W H

The runner parses the Settings bounds from the serial log, captures a full
display screenshot with QEMU's screendump command, and calls this helper to
retain a 960x620 client-area image.  Only the standard library is used so the
acceptance runner does not depend on an image package.
"""
import re
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 7:
        print("usage: settings_modern_window_snapshot.py FULL WINDOW X Y W H")
        return 2
    source = Path(sys.argv[1])
    destination = Path(sys.argv[2])
    x, y, width, height = (int(value) for value in sys.argv[3:7])
    data = source.read_bytes()
    header = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255[ \t\r\n]", data)
    if not header:
        raise SystemExit("invalid PPM header")
    image_width, image_height = (int(value) for value in header.groups())
    pixels = data[header.end():]
    if len(pixels) != image_width * image_height * 3:
        raise SystemExit("invalid PPM pixel payload")
    if width <= 0 or height <= 0 or x < 0 or y < 0:
        raise SystemExit("invalid crop geometry")
    if x + width > image_width or y + height > image_height:
        raise SystemExit(
            f"crop rectangle {x},{y} {width}x{height} is outside "
            f"{image_width}x{image_height}")
    stride = image_width * 3
    row_bytes = width * 3
    rows = []
    for row in range(height):
        start = (y + row) * stride + x * 3
        rows.append(pixels[start:start + row_bytes])
    destination.write_bytes(
        f"P6\n{width} {height}\n255\n".encode("ascii") + b"".join(rows))
    # A uniform all-black crop usually means the window was occluded or the
    # compositor did not present the frame yet.  Do not fail the capture, but
    # make the condition visible in the log.
    distinct = set()
    for index in range(0, min(len(rows[0]), 4096), 3):
        distinct.add(rows[0][index:index + 3])
    if len(distinct) <= 1:
        print("WARNING: cropped Settings image has a uniform first row")
    print(
        f"Settings modern window snapshot: {width}x{height} "
        f"from {image_width}x{image_height} at {x},{y} -> {destination}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
