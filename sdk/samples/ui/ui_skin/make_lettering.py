#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""Draws the sample's bitmap font: Orbitron's characters 32 to 95 (capitals, digits, punctuation) in white on a transparent
256 x 256 picture, assets/lettering.png, and their places as lettering.hpp. Run it again only to change the lettering:
    python3 make_lettering.py ../ui_fonts/assets/orbitron.ttf
It needs Pillow. The build compresses the picture into assets/lettering.dds (XODK_TEXTURES)."""

import pathlib
import sys

from PIL import Image, ImageDraw, ImageFont

SIZE = 256
CELL_HEIGHT = 32
FIRST, LAST = 32, 95
SPACE = 2  # transparent texels between glyphs, so linear filtering takes nothing from a neighbour


def main():
    here = pathlib.Path(__file__).parent
    font = ImageFont.truetype(sys.argv[1], 26)
    try:
        font.set_variation_by_axes([800])
    except OSError:
        pass
    ascent, descent = font.getmetrics()
    top = (CELL_HEIGHT - (ascent + descent)) // 2
    picture = Image.new("RGBA", (SIZE, SIZE), (255, 255, 255, 0))
    draw = ImageDraw.Draw(picture)
    glyphs = []
    x, y = SPACE, 0
    for code in range(FIRST, LAST + 1):
        character = chr(code)
        left, _, right, _ = font.getbbox(character)
        width = 0 if character == " " else right - left
        if x + width + SPACE > SIZE:
            x, y = SPACE, y + CELL_HEIGHT
        if width:
            draw.text((x - left, y + top), character, font=font, fill=(255, 255, 255, 255))
        glyphs.append((x, y, width))
        x += width + SPACE
    assert y + CELL_HEIGHT <= SIZE, "the characters do not fit the picture"
    picture.save(here / "assets" / "lettering.png")
    rows = [", ".join(f"{{{gx}, {gy}, {width}}}" for gx, gy, width in glyphs[start:start + 6]) for start in range(0, len(glyphs), 6)]
    (here / "lettering.hpp").write_text(
        "// SPDX-License-Identifier: MIT\n// SPDX-FileCopyrightText: 2026 XODK contributors\n\n"
        "// Where each glyph is in assets/lettering.png, written by make_lettering.py: characters 32 to 95, every glyph\n"
        f"// {CELL_HEIGHT} texels tall.\n\n#pragma once\n\n#include <xodk.hpp>\n\n"
        f"inline constexpr int LETTERING_GLYPH_HEIGHT = {CELL_HEIGHT};\n"
        f"inline constexpr uint32_t LETTERING_FIRST_CHARACTER = {FIRST};\n"
        "inline constexpr xodk::graphics::canvas::BitmapGlyph LETTERING_GLYPHS[] = {\n    " + ",\n    ".join(rows) + ",\n};\n")


if __name__ == "__main__":
    main()
