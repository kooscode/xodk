# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors

"""Generate the gpu_bumpenv_ripple sample's picture (media/xodk.png): "XODK" in bevelled orange letters with a cream
face over a soft glow, on black, 512 x 512. The letters are drawn with a bold sans-serif font (Noto Sans Black).

usage: python3 gen_logo.py FONT.ttf [OUT]   (default "media/xodk.png"; needs Pillow)
"""
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

SIZE = 512
TEXT = "XODK"
font_path = sys.argv[1]
out = sys.argv[2] if len(sys.argv) > 2 else "media/xodk.png"
picture = Image.new("RGB", (SIZE, SIZE), (0, 0, 0))


def paint(colour, mask):
    picture.paste(Image.new("RGB", (SIZE, SIZE), colour), (0, 0), mask)


# The glow under the letters: an ellipse, brightest at its centre.
glow = Image.new("L", (SIZE, SIZE), 0)
glow_drawing = ImageDraw.Draw(glow)
centre_x, centre_y, radius_x, radius_y = 256, 432, 210, 62
for ring in range(60, 0, -1):
    fraction = ring / 60
    glow_drawing.ellipse((centre_x - radius_x * fraction, centre_y - radius_y * fraction, centre_x + radius_x * fraction,
                          centre_y + radius_y * fraction), fill=int(255 * (1 - fraction) ** 1.6))
paint((240, 232, 170), glow.filter(ImageFilter.GaussianBlur(6)))

font = ImageFont.truetype(font_path, 128)
left, top, right, bottom = font.getbbox(TEXT)
text_x = (SIZE - (right - left)) // 2 - left - 8
text_y = 412 - (bottom - top) - top - 8


def letters(offset_x, offset_y, outline):
    mask = Image.new("L", (SIZE, SIZE), 0)
    ImageDraw.Draw(mask).text((text_x + offset_x, text_y + offset_y), TEXT, font=font, fill=255, stroke_width=outline, stroke_fill=255)
    return mask


# The depth: the letters repeated towards the back right, darker the deeper.
DEPTH = 18
for step in range(DEPTH, 0, -1):
    deeper = step / DEPTH
    paint((int(196 - 70 * deeper), int(120 - 50 * deeper), int(30 - 15 * deeper)), letters(step * 0.9, -step * 0.75, 6))
# The front: an orange rim, then the cream face, then a light edge along the face's top.
paint((226, 150, 52), letters(0, 0, 6))
paint((236, 170, 70), letters(0, 0, 3))
face = letters(0, 0, 0).filter(ImageFilter.MinFilter(5))
paint((218, 200, 176), face)
lowered = face.filter(ImageFilter.MinFilter(3)).transform((SIZE, SIZE), Image.AFFINE, (1, 0, 0, 0, 1, -3))
paint((245, 235, 215), Image.composite(Image.new("L", (SIZE, SIZE), 0), face, lowered))
picture.save(out)
