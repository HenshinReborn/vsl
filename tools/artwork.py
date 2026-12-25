#!/usr/bin/env python3
"""Draws the app's icon and LiveArea pictures into sce_sys/. Needs Pillow.

The Vita only accepts PNGs with a palette of at most 256 colours here."""
import math
import pathlib

from PIL import Image, ImageDraw

DUSK, NIGHT, LAMP, CREAM, HILL = (92, 52, 82), (36, 26, 36), (242, 158, 76), (250, 226, 190), (58, 38, 58)
OUT = pathlib.Path(__file__).resolve().parent.parent / "sce_sys"
SCALE = 4


def scene(width, height, house_x, house_y, size, waves=True):
    """A small house at dusk, with a signal leaving its lit window."""
    w, h = width * SCALE, height * SCALE
    image = Image.new("RGB", (w, h))
    draw = ImageDraw.Draw(image)
    for y in range(h):
        t = y / h
        draw.line([(0, y), (w, y)], fill=tuple(round(a + (b - a) * t) for a, b in zip(NIGHT, DUSK)))
    x, y, s = house_x * SCALE, house_y * SCALE, size * SCALE
    if waves:
        for i in range(3):
            r = s * (0.95 + 0.42 * i)
            draw.arc([x - r, y - r, x + r, y + r], -62, -28, fill=LAMP if i == 0 else CREAM if i == 1 else DUSK_LIGHT,
                     width=round(s * 0.11))
    ground = y + s * 0.62
    points = [(px, ground + math.sin(px / w * 5 + 1) * h * 0.012) for px in range(0, w + 1, SCALE)]
    draw.polygon(points + [(w, h), (0, h)], fill=HILL)
    draw.rectangle([x - s * 0.5, y - s * 0.12, x + s * 0.5, ground + h * 0.02], fill=CREAM)
    draw.polygon([(x - s * 0.68, y - s * 0.08), (x, y - s * 0.68), (x + s * 0.68, y - s * 0.08)], fill=(196, 92, 74))
    draw.rounded_rectangle([x - s * 0.24, y + s * 0.06, x + s * 0.24, y + s * 0.38], s * 0.05, fill=LAMP)
    draw.line([(x, y + s * 0.06), (x, y + s * 0.38)], fill=CREAM, width=round(s * 0.05))
    return image.resize((width, height), Image.LANCZOS)


DUSK_LIGHT = (176, 116, 140)


def save(image, name):
    path = OUT / name
    path.parent.mkdir(parents=True, exist_ok=True)
    image.quantize(256, dither=Image.Dither.FLOYDSTEINBERG).save(path)


save(scene(128, 128, 48, 80, 50), "icon0.png")
save(scene(960, 544, 460, 310, 140), "pic0.png")
save(scene(840, 500, 590, 290, 140), "livearea/contents/bg0.png")
save(scene(280, 158, 126, 100, 54), "livearea/contents/startup.png")
