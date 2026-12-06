"""Export the canonical Tiny VS SVG into native icon assets.

Requires Pillow and PyQt6 only when regenerating the artwork.
"""

from pathlib import Path

from PIL import Image
from PyQt6.QtGui import QImage, QPainter
from PyQt6.QtSvg import QSvgRenderer


RESOURCES = Path(__file__).resolve().parents[1] / "resources"
ICON_SIZES = (16, 24, 32, 48, 64, 128, 256)
LOGO_SIZE = 96


def render_frames():
    svg = QSvgRenderer(str(RESOURCES / "tinyvs.svg"))
    if not svg.isValid():
        raise ValueError("Could not render resources/tinyvs.svg")

    frames = {}
    for size in (*ICON_SIZES, LOGO_SIZE):
        raster_size = size * 3
        raster = QImage(raster_size, raster_size, QImage.Format.Format_RGBA8888)
        raster.fill(0)
        painter = QPainter(raster)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing)
        svg.render(painter)
        painter.end()
        pixels = raster.constBits().asstring(raster.sizeInBytes())
        frame = Image.frombytes("RGBA", (raster_size, raster_size), pixels)
        frames[size] = frame.resize((size, size), Image.Resampling.LANCZOS)
    return frames


def write_logo_header(frame):
    indexed = frame.quantize(colors=96, method=Image.Quantize.FASTOCTREE)
    colors = indexed.getpalette("RGBA")
    pixels = indexed.tobytes()
    palette = [f"0x{bytes(colors[i:i + 4]).hex().upper()}u" for i in range(0, (max(pixels) + 1) * 4, 4)]

    def rows(values, width):
        return "\n".join("    " + ", ".join(values[i:i + width]) + "," for i in range(0, len(values), width))

    header = (
        "// Generated from tinyvs.svg by tools/gen_icon.py.\n"
        "#pragma once\n\n#include <cstdint>\n\nnamespace tvs::logo {\n\n"
        f"inline constexpr int size = {LOGO_SIZE};\n"
        f"inline constexpr uint32_t palette[] = {{\n{rows(palette, 8)}\n}};\n"
        f"inline constexpr uint8_t pixels[] = {{\n{rows([str(value) for value in pixels], 32)}\n}};\n\n"
        "} // namespace tvs::logo\n"
    )
    (RESOURCES / "tinyvs_logo.h").write_text(header, encoding="ascii")


def main():
    frames = render_frames()
    frames[256].save(
        RESOURCES / "tinyvs.ico",
        sizes=[(size, size) for size in ICON_SIZES],
        append_images=[frames[size] for size in ICON_SIZES if size != 256],
    )
    write_logo_header(frames[LOGO_SIZE])


if __name__ == "__main__":
    main()
