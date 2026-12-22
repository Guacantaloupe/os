"""Generate the OS blue wallpaper and its small framebuffer representation.

The artwork generator requires NumPy and Pillow. The --header mode only uses
the Python standard library and is used by the compositor build.
"""
import argparse
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent
ASSETS = ROOT / "assets" / "wallpapers"
RAW_WIDTH, RAW_HEIGHT = 640, 400


def write_header(destination):
    data = (ASSETS / "blue-waves.rgb888").read_bytes()
    if len(data) != RAW_WIDTH * RAW_HEIGHT * 3:
        raise ValueError("Unexpected wallpaper size")
    pixels = [int.from_bytes(data[i:i + 3], "big") for i in range(0, len(data), 3)]
    lines = ["/* Generated from assets/wallpapers/blue-waves.rgb888. */",
             "#define OS_BLUE_WALLPAPER_WIDTH 640U",
             "#define OS_BLUE_WALLPAPER_HEIGHT 400U",
             "static const unsigned int os_blue_wallpaper[] = {"]
    lines.extend(",".join(f"0x{p:06x}" for p in pixels[i:i + 16]) + ","
                 for i in range(0, len(pixels), 16))
    lines.append("};\n")
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text("\n".join(lines), encoding="ascii")


def generate():
    import numpy as np
    from PIL import Image

    width, height = 1600, 1000
    x, y = np.meshgrid(np.linspace(0, 1, width), np.linspace(0, 1, height))
    smooth = lambda v: np.clip(v, 0, 1) ** 2 * (3 - 2 * np.clip(v, 0, 1))
    color = np.empty((height, width, 3), dtype=np.float64)
    glow = np.exp(-((x - .16) ** 2 / .48 + (y - .08) ** 2 / .65))
    color[..., 0] = 26 + 94 * glow - 12 * y
    color[..., 1] = 105 + 65 * glow - 38 * y
    color[..., 2] = 206 + 38 * glow - 40 * y

    # Each folded sheet has a lit leading edge, a broad blue face and a
    # shaded trailing edge. The curves are expressed in screen coordinates.
    def sheet(edge, thickness, rgb, strength):
        nonlocal color
        t = (y - edge) / thickness
        mask = smooth(t / .012) * (1 - smooth((t - .97) / .03))
        light = (np.exp(-((t - .11) / .13) ** 2) * 34
                 - np.exp(-((t - .85) / .19) ** 2) * 49
                 + 9 * np.cos(3.2 * x + 1.1 * y))
        face = np.empty_like(color)
        for channel, base in enumerate(rgb):
            face[..., channel] = base + light * (0.7 if channel == 0 else 1)
        a = (mask * strength)[..., None]
        color = color * (1 - a) + face * a

    sheet(.89 - .86 * smooth((x - .06) / .86),
          .32 + .24 * x, (13, 119, 224), 1.0)
    sheet(1.04 - .69 * smooth((x - .14) / .94),
          .23 + .18 * (1 - x), (8, 83, 192), 1.0)
    sheet(1.03 - .34 * smooth((x - .25) / .79),
          .19 + .14 * x, (19, 124, 230), 1.0)
    sheet(1.12 - .30 * smooth((x - .43) / .65),
          .24 + .13 * x, (7, 75, 169), 1.0)
    image = Image.fromarray(np.clip(color, 0, 255).astype("uint8"))
    ASSETS.mkdir(parents=True, exist_ok=True)
    image.save(ASSETS / "blue-waves.png", optimize=True)
    small = image.resize((RAW_WIDTH, RAW_HEIGHT), Image.Resampling.LANCZOS)
    (ASSETS / "blue-waves.rgb888").write_bytes(small.tobytes())


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--header", type=Path)
    args = parser.parse_args()
    write_header(args.header) if args.header else generate()
