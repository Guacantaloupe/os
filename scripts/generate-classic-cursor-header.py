#!/usr/bin/env python3
"""Rasterize the supplied 32x32 SVG cursor theme into a freestanding C header.

The OS build consumes the checked-in header and does not depend on Pillow.
Pillow is only needed when regenerating it after changing the source SVGs.
"""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET

try:
    from PIL import Image, ImageDraw
except ImportError as error:
    raise SystemExit("regeneration requires Pillow") from error


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_SOURCE = ROOT / "assets/cursors/Classic_Cursors"
DEFAULT_OUTPUT = ROOT / "kernel/user/classic_cursor_assets.h"
CURSOR_SIZE = 32
SUPERSAMPLE = 8
TOKEN_RE = re.compile(r"[A-Za-z]|[-+]?(?:\d*\.\d+|\d+\.?\d*)(?:[eE][-+]?\d+)?")
TRANSFORM_RE = re.compile(r"([A-Za-z]+)\s*\(([^)]*)\)")
NUMBER_RE = re.compile(r"[-+]?(?:\d*\.\d+|\d+\.?\d*)(?:[eE][-+]?\d+)?")
SVG_NS = "{http://www.w3.org/2000/svg}"


def matrix_multiply(left: tuple[float, ...],
                    right: tuple[float, ...]) -> tuple[float, ...]:
    a, b, c, d, e, f = left
    g, h, i, j, k, l = right
    return (a * g + c * h, b * g + d * h,
            a * i + c * j, b * i + d * j,
            a * k + c * l + e, b * k + d * l + f)


IDENTITY = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)


def transform_matrix(value: str | None) -> tuple[float, ...]:
    result = IDENTITY
    if not value:
        return result
    for name, arguments in TRANSFORM_RE.findall(value):
        args = [float(token) for token in NUMBER_RE.findall(arguments)]
        if name == "translate" and len(args) in (1, 2):
            operation = (1.0, 0.0, 0.0, 1.0, args[0],
                         args[1] if len(args) == 2 else 0.0)
        elif name == "scale" and len(args) in (1, 2):
            operation = (args[0], 0.0, 0.0,
                         args[1] if len(args) == 2 else args[0], 0.0, 0.0)
        elif name == "rotate" and len(args) in (1, 3):
            radians = math.radians(args[0])
            cosine, sine = math.cos(radians), math.sin(radians)
            rotation = (cosine, sine, -sine, cosine, 0.0, 0.0)
            if len(args) == 3:
                cx, cy = args[1], args[2]
                operation = matrix_multiply(
                    (1.0, 0.0, 0.0, 1.0, cx, cy),
                    matrix_multiply(
                        rotation,
                        (1.0, 0.0, 0.0, 1.0, -cx, -cy)))
            else:
                operation = rotation
        else:
            raise ValueError(f"unsupported SVG transform: {name}({arguments})")
        result = matrix_multiply(result, operation)
    return result


def apply_matrix(matrix: tuple[float, ...], point: tuple[float, float]
                 ) -> tuple[float, float]:
    a, b, c, d, e, f = matrix
    x, y = point
    return a * x + c * y + e, b * x + d * y + f


def matrix_scale(matrix: tuple[float, ...]) -> float:
    a, b, c, d, _, _ = matrix
    return math.sqrt(abs(a * d - b * c))


def parse_path(data: str) -> list[tuple[list[tuple[float, float]], bool]]:
    tokens = TOKEN_RE.findall(data)
    paths: list[tuple[list[tuple[float, float]], bool]] = []
    points: list[tuple[float, float]] = []
    current = (0.0, 0.0)
    start = current
    closed = False
    command: str | None = None
    cursor = 0

    def finish() -> None:
        nonlocal points, closed
        if points:
            paths.append((points, closed))
        points = []
        closed = False

    def read_number() -> float:
        nonlocal cursor
        if cursor >= len(tokens) or tokens[cursor].isalpha():
            raise ValueError("incomplete SVG path command")
        value = float(tokens[cursor])
        cursor += 1
        return value

    while cursor < len(tokens):
        if tokens[cursor].isalpha():
            command = tokens[cursor]
            cursor += 1
        if command is None or command.islower():
            raise ValueError("only absolute SVG path commands are accepted")
        if command == "M":
            finish()
            current = (read_number(), read_number())
            start = current
            points = [current]
            command = "L"  # Additional pairs after M are line-to commands.
        elif command == "L":
            current = (read_number(), read_number())
            points.append(current)
        elif command == "H":
            current = (read_number(), current[1])
            points.append(current)
        elif command == "V":
            current = (current[0], read_number())
            points.append(current)
        elif command == "C":
            p0 = current
            c1 = (read_number(), read_number())
            c2 = (read_number(), read_number())
            p3 = (read_number(), read_number())
            for step in range(1, 17):
                t = step / 16.0
                u = 1.0 - t
                point = (
                    u * u * u * p0[0] + 3 * u * u * t * c1[0] +
                    3 * u * t * t * c2[0] + t * t * t * p3[0],
                    u * u * u * p0[1] + 3 * u * u * t * c1[1] +
                    3 * u * t * t * c2[1] + t * t * t * p3[1],
                )
                points.append(point)
            current = p3
        elif command == "Z":
            current = start
            closed = True
            finish()
            command = None
        else:
            raise ValueError(f"unsupported SVG path command: {command}")
    finish()
    return paths


def svg_color(value: str | None) -> tuple[int, int, int, int] | None:
    if not value or value == "none":
        return None
    color = value.strip().lower()
    if color == "black":
        return (0, 0, 0, 255)
    if color == "white":
        return (255, 255, 255, 255)
    if color.startswith("#"):
        digits = color[1:]
        if len(digits) == 3:
            digits = "".join(char * 2 for char in digits)
        if len(digits) != 6:
            raise ValueError(f"unsupported SVG color: {value}")
        return tuple(int(digits[index:index + 2], 16)
                     for index in (0, 2, 4)) + (255,)  # type: ignore[return-value]
    raise ValueError(f"unsupported SVG color: {value}")


def draw_node(node: ET.Element, parent: tuple[float, ...],
              draw: ImageDraw.ImageDraw) -> None:
    tag = node.tag.removeprefix(SVG_NS)
    matrix = matrix_multiply(parent, transform_matrix(node.get("transform")))
    scale = matrix_scale(matrix) * SUPERSAMPLE
    if tag == "path":
        subpaths = parse_path(node.get("d", ""))
        fill = svg_color(node.get("fill", "black"))
        stroke = svg_color(node.get("stroke"))
        stroke_width = float(node.get("stroke-width", "1")) * scale
        for points, closed in subpaths:
            transformed = [apply_matrix(matrix, point) for point in points]
            scaled = [(round(x * SUPERSAMPLE), round(y * SUPERSAMPLE))
                      for x, y in transformed]
            if fill and len(scaled) >= 3:
                draw.polygon(scaled, fill=fill)
            if stroke and len(scaled) >= 2:
                if closed and scaled[-1] != scaled[0]:
                    scaled.append(scaled[0])
                draw.line(scaled, fill=stroke,
                          width=max(1, round(stroke_width)), joint="curve")
                if node.get("stroke-linecap") == "round":
                    radius = max(0.5, stroke_width / 2.0)
                    for x, y in (scaled[0], scaled[-1]):
                        draw.ellipse((x - radius, y - radius,
                                      x + radius, y + radius), fill=stroke)
    elif tag == "circle":
        center = apply_matrix(
            matrix, (float(node.get("cx", "0")),
                     float(node.get("cy", "0"))))
        radius = float(node.get("r", "0")) * scale
        cx, cy = center[0] * SUPERSAMPLE, center[1] * SUPERSAMPLE
        bounds = (round(cx - radius), round(cy - radius),
                  round(cx + radius), round(cy + radius))
        fill = svg_color(node.get("fill", "black"))
        stroke = svg_color(node.get("stroke"))
        if fill:
            draw.ellipse(bounds, fill=fill)
        if stroke:
            draw.ellipse(bounds, outline=stroke,
                         width=max(1, round(float(node.get(
                             "stroke-width", "1")) * scale)))
    for child in list(node):
        draw_node(child, matrix, draw)


def rasterize(svg_path: Path) -> bytes:
    root = ET.fromstring(svg_path.read_bytes())
    if root.get("viewBox") != "0 0 32 32":
        raise ValueError(f"{svg_path.name}: expected a 32x32 viewBox")
    image = Image.new("RGBA", (CURSOR_SIZE * SUPERSAMPLE,
                                CURSOR_SIZE * SUPERSAMPLE), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image, "RGBA")
    for child in list(root):
        draw_node(child, IDENTITY, draw)
    image = image.resize((CURSOR_SIZE, CURSOR_SIZE), Image.Resampling.LANCZOS)
    packed = bytearray()
    for red, green, blue, alpha in image.getdata():
        if alpha == 0:
            packed.append(0)
            continue
        luminance = (red * 299 + green * 587 + blue * 114) // 1000
        color = 0 if luminance < 64 else 1 if luminance < 192 else 2
        alpha6 = max(1, min(63, round(alpha * 63 / 255)))
        packed.append((color << 6) | alpha6)
    return bytes(packed)


def c_identifier(name: str) -> str:
    return re.sub(r"[^A-Za-z0-9_]", "_", name).upper()


def render_header(source_dir: Path) -> str:
    metadata = json.loads((source_dir / "hotspots.json").read_text(
        encoding="utf-8"))
    cursors = metadata["cursors"]
    output = [
        "/* Generated from assets/cursors/Classic_Cursors. Do not edit. */",
        "#ifndef OS_USER_CLASSIC_CURSOR_ASSETS_H",
        "#define OS_USER_CLASSIC_CURSOR_ASSETS_H",
        "",
        "#include <stdint.h>",
        "",
        "#define OS_CLASSIC_CURSOR_SIZE 32U",
        "#define OS_CLASSIC_CURSOR_PIXELS \\",
        "    (OS_CLASSIC_CURSOR_SIZE * OS_CLASSIC_CURSOR_SIZE)",
        "",
        "typedef struct {",
        "    const uint8_t *pixels; /* 2-bit gray palette, 6-bit alpha */",
        "    uint8_t hotspot_x;",
        "    uint8_t hotspot_y;",
        "} os_classic_cursor_image_t;",
        "",
        "typedef enum {",
    ]
    names = list(cursors)
    for index, name in enumerate(names):
        output.append(f"    OS_CLASSIC_CURSOR_{c_identifier(name)} = {index},")
    output.extend([
        f"    OS_CLASSIC_CURSOR_COUNT = {len(names)}",
        "} os_classic_cursor_id_t;",
        "",
    ])
    for name, item in cursors.items():
        pixels = rasterize(source_dir / item["file"])
        values = [f"0x{pixel:02X}" for pixel in pixels]
        output.append(f"static const uint8_t os_classic_cursor_{name.lower()}[")
        output.append("    OS_CLASSIC_CURSOR_PIXELS] = {")
        for start in range(0, len(values), 16):
            output.append("    " + ", ".join(values[start:start + 16]) + ",")
        output.extend(["};", ""])
    output.append("static const os_classic_cursor_image_t os_classic_cursors[] = {")
    for name, item in cursors.items():
        hotspot = item["hotspot"]
        output.append(
            f"    {{os_classic_cursor_{name.lower()}, {hotspot[0]}U, "
            f"{hotspot[1]}U}},")
    output.extend([
        "};",
        "",
        "#endif /* OS_USER_CLASSIC_CURSOR_ASSETS_H */",
        "",
    ])
    return "\n".join(output)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-dir", type=Path, default=DEFAULT_SOURCE)
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    arguments = parser.parse_args()
    try:
        header = render_header(arguments.source_dir)
        arguments.output.parent.mkdir(parents=True, exist_ok=True)
        arguments.output.write_text(header, encoding="utf-8", newline="\n")
    except (OSError, ValueError, KeyError, ET.ParseError) as error:
        print(f"classic cursor generation failed: {error}", file=sys.stderr)
        return 1
    print(f"wrote {len(json.loads((arguments.source_dir / 'hotspots.json').read_text(encoding='utf-8'))['cursors'])} 32x32 cursor sprites to {arguments.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
