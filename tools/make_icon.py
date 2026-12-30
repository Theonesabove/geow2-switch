#!/usr/bin/env python3
"""Draws res/switch/icon.jpg, the HOME menu icon (256 x 256): an original
neon design (a lit grid, nested polygons, the name), nothing from the game.

    python3 tools/make_icon.py
"""
import math
import os

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

S = 256
K = 4  # drawn at 4x, then scaled down (smooth lines)
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def poly(cx, cy, r, n, turn):
    return [(cx + r * math.cos(turn + 2 * math.pi * i / n), cy + r * math.sin(turn + 2 * math.pi * i / n))
            for i in range(n)]


def layer():
    return Image.new('RGB', (S * K, S * K))


def glow(img, radius):
    # The line plus two blurred copies of it.
    soft = img.filter(ImageFilter.GaussianBlur(radius * K))
    wide = img.filter(ImageFilter.GaussianBlur(radius * 3 * K))
    return ImageChops.add(ImageChops.add(img, soft), wide)


bg = Image.new('RGB', (S * K, S * K), (6, 4, 16))

# A grid bent towards the centre, dim blue.
grid = layer()
d = ImageDraw.Draw(grid)
c = S * K / 2
for i in range(-8, 9):
    for vertical in (True, False):
        pts = []
        for j in range(-40, 41):
            u, v = i * 18 * K, j * 8 * K
            x, y = (u, v) if vertical else (v, u)
            r = math.hypot(x, y) + 1
            pull = 1 - 0.35 * math.exp(-(r / (70 * K)) ** 2)
            pts.append((c + x * pull, c + y * pull))
        d.line(pts, fill=(20, 40, 110), width=2 * K)
bg = Image.composite(glow(grid, 2), bg, glow(grid, 2).convert('L'))

# Nested shapes: a cyan hexagon, a magenta square, an orange triangle.
shapes = layer()
d = ImageDraw.Draw(shapes)
cy = c - 22 * K
for r, n, turn, col in ((74, 6, math.pi / 6, (40, 230, 255)), (50, 4, math.pi / 4 + 0.3, (255, 60, 200)),
                        (26, 3, -math.pi / 2, (255, 170, 40))):
    p = poly(c, cy, r * K, n, turn)
    d.line(p + [p[0]], fill=col, width=5 * K, joint='curve')
img = Image.composite(glow(shapes, 4), bg, glow(shapes, 4).convert('L').point(lambda v: min(255, v * 2)))

# The name.
text = layer()
d = ImageDraw.Draw(text)
font = ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf', 50 * K)
d.text((c, c + 84 * K), 'geow2', font=font, fill=(150, 255, 120), anchor='mm')
img = Image.composite(glow(text, 3), img, glow(text, 3).convert('L').point(lambda v: min(255, v * 2)))

out = os.path.join(root, 'res', 'switch', 'icon.jpg')
os.makedirs(os.path.dirname(out), exist_ok=True)
img.resize((S, S), Image.LANCZOS).save(out, quality=92)
print('wrote', out)
