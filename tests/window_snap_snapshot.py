"""Check that the compositor's snap preview border reached QEMU scanout."""
import re
import sys
from pathlib import Path

data = Path(sys.argv[1]).read_bytes()
header = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255[ \t\r\n]", data)
if not header:
    raise ValueError("invalid PPM")
width, height = map(int, header.groups())
pixels = data[header.end():]
if len(pixels) != width * height * 3:
    raise ValueError("invalid PPM size")
border = bytes((0x72, 0xb7, 0xff))
count = sum(pixels[i:i + 3] == border for i in range(0, len(pixels), 3))
if count < 100:
    raise ValueError(f"snap preview border missing ({count} pixels)")
if len(sys.argv) > 2:
    tile = int(sys.argv[2])
    if tile not in (3, 4, 5, 6):
        raise ValueError("expected a corner tile")
    work_height = height - 48  # QEMU acceptance uses the visible Dock.
    right, bottom = tile in (4, 6), tile in (5, 6)
    middle_x, middle_y = width // 2, work_height // 2
    vertical_x = middle_x if right else middle_x - 1
    horizontal_y = middle_y if bottom else middle_y - 1
    x_start, x_end = (middle_x, width) if right else (0, middle_x)
    y_start, y_end = (middle_y, work_height) if bottom else (0, middle_y)

    def is_border(x, y):
        offset = (y * width + x) * 3
        return pixels[offset:offset + 3] == border

    vertical = [is_border(vertical_x, y) for y in range(y_start + 16, y_end - 16)]
    horizontal = [is_border(x, horizontal_y) for x in range(x_start + 16, x_end - 16)]
    if not vertical or not horizontal or sum(vertical) < len(vertical) * 0.8 or sum(horizontal) < len(horizontal) * 0.8:
        raise ValueError("snap preview border is outside the expected corner")
print(f"Snap preview scanout PASS: {count} border pixels")
