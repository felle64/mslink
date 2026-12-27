"""Draws the MSLink app icon. Needs Pillow. Run from App/: python3 tools/make_icon.py"""
import json
import math
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter

SIZE, SS = 1024, 4                      # final size, supersampling
N = SIZE * SS
C = (N / 2, N * 0.525)                  # dial centre, lowered a little to look centred
R, W = N * 0.335, N * 0.088             # arc radius and thickness
START, SWEEP = 135, 270                 # degrees, clockwise from 3 o'clock
NEEDLE = 0.62                           # needle position along the arc

# Same colours as Theme.swift
BLUE, YELLOW, RED = (90, 200, 250), (255, 210, 70), (255, 80, 80)
WHITE = (245, 245, 245)


def at(frac, r):
    a = math.radians(START + SWEEP * frac)
    return C[0] + r * math.cos(a), C[1] + r * math.sin(a)


def dot(d, p, r, fill):
    d.ellipse([p[0] - r, p[1] - r, p[0] + r, p[1] + r], fill=fill)


def arc(d, a, b, fill):
    """Arc with round ends; a and b run from 0 to 1 along the dial."""
    o = R + W / 2
    d.arc([C[0] - o, C[1] - o, C[0] + o, C[1] + o], START + SWEEP * a, START + SWEEP * b, fill=fill, width=round(W))
    dot(d, at(a, R), W / 2, fill)
    dot(d, at(b, R), W / 2, fill)


def needle(d, fill, grow=0.0):
    tip, a = at(NEEDLE, R * 0.80), math.radians(START + SWEEP * NEEDLE + 90)
    hub, end = N * 0.040 + grow, N * 0.013 + grow
    dx, dy = math.cos(a), math.sin(a)
    d.polygon([(C[0] + dx * hub, C[1] + dy * hub), (tip[0] + dx * end, tip[1] + dy * end),
               (tip[0] - dx * end, tip[1] - dy * end), (C[0] - dx * hub, C[1] - dy * hub)], fill=fill)
    dot(d, tip, end, fill)
    dot(d, C, N * 0.074 + grow, fill)


def draw():
    # Background: dark, slightly lighter at the top
    grad = Image.new("RGB", (1, 256))
    for y in range(256):
        t = y / 255
        grad.putpixel((0, y), tuple(round(a + (b - a) * t) for a, b in zip((44, 48, 60), (12, 12, 15))))
    img = grad.resize((N, N), Image.BICUBIC)

    # Soft glow behind the blue arc
    glow = Image.new("RGB", (SIZE // 4,) * 2)
    k = SIZE / 4 / N
    o = (R + W / 2) * k
    ImageDraw.Draw(glow).arc([C[0] * k - o, C[1] * k - o, C[0] * k + o, C[1] * k + o],
                             START, START + SWEEP * NEEDLE, fill=(26, 64, 84), width=round(W * k))
    glow = glow.filter(ImageFilter.GaussianBlur(14)).resize((N, N), Image.BICUBIC)
    img = ImageChops.add(img, glow)

    d = ImageDraw.Draw(img)
    arc(d, 0.0, 1.0, (58, 61, 72))
    arc(d, 0.895, 1.0, RED)
    arc(d, 0.735, 0.78, YELLOW)
    arc(d, 0.0, NEEDLE, BLUE)
    needle(d, WHITE)
    dot(d, C, N * 0.034, (24, 25, 30))
    return img.resize((SIZE, SIZE), Image.LANCZOS)


if __name__ == "__main__":
    cat = Path(__file__).parent.parent / "Resources" / "Assets.xcassets"
    icon = cat / "AppIcon.appiconset"
    icon.mkdir(parents=True, exist_ok=True)
    draw().save(icon / "AppIcon.png", optimize=True)
    info = {"author": "xcode", "version": 1}
    (cat / "Contents.json").write_text(json.dumps({"info": info}, indent=2) + "\n")
    (icon / "Contents.json").write_text(json.dumps({
        "images": [{"filename": "AppIcon.png", "idiom": "universal", "platform": "ios", "size": "1024x1024"}],
        "info": info}, indent=2) + "\n")
