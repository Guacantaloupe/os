#!/usr/bin/env python3
"""Render a host-side design preview of the Windows 11-style Start menu.

This is an illustration of the geometry in kernel/user/desktop_start_menu.h,
not a screenshot from the compositor or QEMU. The real renderer lives in
kernel/user/wayland_framebuffer_demo.c and uses the compositor Acrylic blur.
"""

from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont

WIDTH, HEIGHT = 1024, 768
DOCK = 48

# Geometry from desktop_start_menu_layout(1024, 768, 48, 3, 2, 0, 0, 3).
PANEL = (192, 112, 640, 600)
SEARCH = (208, 128, 608, 40)
CONTENT_X, CONTENT_Y = 208, 184
CONTENT_W, CONTENT_H = 608, 480
FOOTER_Y = 664
PIN_COLUMNS = 6
PIN_CELL_W, PIN_CELL_H = 101, 88
PINNED_TOP = 212
REC_HEADING_Y, REC_TOP = 300, 328
REC_COL_W, REC_CELL_H = 304, 56

PINS = [("File Manager", "#2f7de1", "F"),
        ("Settings", "#3f8f6b", "S"),
        ("Terminal", "#343a46", ">")]
RECENT = [("Clock", "#1f6f9c", "C"),
          ("Hello OS", "#6b55c7", "H")]

FONT_DIR = Path(r"C:\Windows\Fonts")


def font(name, size):
    for candidate in (FONT_DIR / name, FONT_DIR / "segoeui.ttf"):
        if candidate.is_file():
            return ImageFont.truetype(str(candidate), size)
    return ImageFont.load_default()


F_TITLE = font("segoeui.ttf", 19)
F_BODY = font("segoeui.ttf", 16)
F_SMALL = font("segoeui.ttf", 15)
F_TINY = font("segoeui.ttf", 12)


def rounded(draw, box, radius, fill=None, outline=None, width=1):
    draw.rounded_rectangle(box, radius=radius, fill=fill, outline=outline, width=width)


def centered_text(draw, box, text, font_obj, fill, lines=1):
    x0, y0, x1, y1 = box
    while True:
        bbox = draw.textbbox((0, 0), text, font=font_obj)
        if bbox[2] - bbox[0] <= x1 - x0 or " " not in text:
            break
        # Break at the last space that fits.
        words = text.split(" ")
        cut = len(words) - 1
        while cut > 0:
            candidate = " ".join(words[:cut])
            bbox = draw.textbbox((0, 0), candidate, font=font_obj)
            if bbox[2] - bbox[0] <= x1 - x0:
                break
            cut -= 1
        break
    draw.text(((x0 + x1) / 2, (y0 + y1) / 2), text, font=font_obj, fill=fill, anchor="mm")


def icon_tile(draw, x, y, size, color, letter):
    rounded(draw, (x, y, x + size, y + size), size // 5, fill=color)
    draw.text((x + size / 2, y + size / 2), letter, font=font("segoeuib.ttf", max(12, size // 2)),
              fill="white", anchor="mm")


def build():
    image = Image.new("RGB", (WIDTH, HEIGHT), "#111827")
    pixels = image.load()
    for y in range(HEIGHT):
        for x in range(WIDTH):
            t = (x / WIDTH * 0.55 + y / HEIGHT * 0.45)
            pixels[x, y] = (int(12 + 36 * t), int(22 + 55 * t), int(38 + 82 * t))

    glow = Image.new("RGB", (WIDTH, HEIGHT), "#111827")
    gd = ImageDraw.Draw(glow)
    gd.ellipse((620, -130, 1160, 410), fill="#1f5fa8")
    gd.ellipse((-180, 360, 500, 1040), fill="#4b2a86")
    gd.ellipse((360, 460, 860, 960), fill="#14506b")
    glow = glow.filter(ImageFilter.GaussianBlur(150))
    image = Image.blend(image, glow, 0.62)

    draw = ImageDraw.Draw(image)

    # Dock and Start button.
    draw.rectangle((0, HEIGHT - DOCK, WIDTH, HEIGHT), fill="#17191d")
    start_box = (8, HEIGHT - DOCK, 56, HEIGHT)
    rounded(draw, start_box, 8, fill="#2b2f36")
    for row in range(2):
        for column in range(2):
            x = 20 + column * 13
            y = HEIGHT - DOCK + 13 + row * 13
            rounded(draw, (x, y, x + 11, y + 11), 2, fill="#4aa8ff")
    draw.text((70, HEIGHT - 30), "File Manager", font=F_SMALL, fill="#8f9bab", anchor="lm")
    draw.text((190, HEIGHT - 30), "Settings", font=F_SMALL, fill="#8f9bab", anchor="lm")

    # Panel: sample the scene, blur it, and use the dark translucent panel tint.
    panel_crop = image.crop((PANEL[0], PANEL[1], PANEL[0] + PANEL[2], PANEL[1] + PANEL[3]))
    panel_crop = panel_crop.filter(ImageFilter.GaussianBlur(28))
    tint = Image.new("RGB", panel_crop.size, "#202020")
    panel_crop = Image.blend(panel_crop, tint, 0.80)
    mask = Image.new("L", panel_crop.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, panel_crop.size[0] - 1, panel_crop.size[1] - 1),
                                           radius=16, fill=255)
    shadow = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
    ImageDraw.Draw(shadow).rounded_rectangle((PANEL[0] + 4, PANEL[1] + 6,
                                              PANEL[0] + PANEL[2] + 4,
                                              PANEL[1] + PANEL[3] + 6),
                                             radius=18, fill=(0, 0, 0, 120))
    image = Image.alpha_composite(image.convert("RGBA"), shadow).convert("RGB")
    image.paste(panel_crop, (PANEL[0], PANEL[1]), mask)
    draw = ImageDraw.Draw(image)
    rounded(draw, (PANEL[0], PANEL[1], PANEL[0] + PANEL[2], PANEL[1] + PANEL[3]), 16,
            outline="#4d4d4d")

    # Search pill.
    rounded(draw, (SEARCH[0], SEARCH[1], SEARCH[0] + SEARCH[2], SEARCH[1] + SEARCH[3]), 20,
            fill="#2b2b2b", outline="#3d3d3d")
    draw.ellipse((SEARCH[0] + 14, SEARCH[1] + 13, SEARCH[0] + 25, SEARCH[1] + 24), outline="#b9cadd", width=2)
    draw.line((SEARCH[0] + 23, SEARCH[1] + 22, SEARCH[0] + 28, SEARCH[1] + 27), fill="#b9cadd", width=2)
    draw.text((SEARCH[0] + 40, SEARCH[1] + 20), "Search for apps", font=F_BODY, fill="#b9cadd", anchor="lm")

    # Pinned grid.
    draw.text((CONTENT_X + 2, CONTENT_Y + 12), "Pinned", font=F_TITLE, fill="#ffffff", anchor="lm")
    draw.text((CONTENT_X + CONTENT_W - 142, CONTENT_Y + 12), "Right-click to pin", font=F_SMALL,
              fill="#9eacbd", anchor="lm")
    for index, (label, color, letter) in enumerate(PINS):
        column = index % PIN_COLUMNS
        cell_x = CONTENT_X + column * PIN_CELL_W
        cell_y = PINNED_TOP
        icon_tile(draw, cell_x + (PIN_CELL_W - 40) // 2, cell_y + 6, 40, color, letter)
        draw.text((cell_x + PIN_CELL_W / 2, cell_y + 60), label, font=F_SMALL, fill="#f4f7fb", anchor="mm")

    # Recommended list.
    draw.text((CONTENT_X + 2, REC_HEADING_Y + 12), "Recommended", font=F_TITLE, fill="#ffffff", anchor="lm")
    for index, (label, color, letter) in enumerate(RECENT):
        column = index % 2
        cell_x = CONTENT_X + column * REC_COL_W
        cell_y = REC_TOP
        icon_tile(draw, cell_x + 10, cell_y + 12, 32, color, letter)
        draw.text((cell_x + 50, cell_y + 28), label, font=F_BODY, fill="#f4f7fb", anchor="lm")

    # Footer.
    draw.line((PANEL[0] + 12, FOOTER_Y, PANEL[0] + PANEL[2] - 12, FOOTER_Y), fill="#3a3a3a")
    draw.text((PANEL[0] + 22, FOOTER_Y + 24), "All apps", font=F_BODY, fill="#f4f7fb", anchor="lm")
    lock_x = PANEL[0] + PANEL[2] - 8 - 88 + 16
    lock_y = FOOTER_Y + 14
    rounded(draw, (lock_x, lock_y + 9, lock_x + 14, lock_y + 19), 2, fill="#f4f7fb")
    draw.arc((lock_x + 3, lock_y + 1, lock_x + 11, lock_y + 12), 180, 360, fill="#f4f7fb", width=2)
    draw.text((PANEL[0] + PANEL[2] - 8 - 88 + 38, FOOTER_Y + 24), "Lock", font=F_BODY, fill="#f4f7fb",
              anchor="lm")

    # Make it explicit that this is a host design preview, not a QEMU capture.
    draw.text((16, HEIGHT - DOCK - 22), "host design preview (not a QEMU capture)",
              font=F_TINY, fill="#b8c4d4")
    return image


if __name__ == "__main__":
    output = Path("docs/evidence/windows-start-menu/20261230-start-menu-design-preview.png")
    output.parent.mkdir(parents=True, exist_ok=True)
    build().save(output)
    print(output)
