#!/usr/bin/env python3
"""Draws made-up app icons, in mixed sizes and shapes, for the previews. usage: make_icons.py OUT_DIR"""
import math, os, sys
from PIL import Image, ImageDraw

out = sys.argv[1]
os.makedirs(out, exist_ok=True)
W = (255, 255, 255, 255)
S = 512


def poly(d, cx, cy, r, n, fill, rot=-90):
    d.polygon([(cx + r * math.cos(math.radians(rot + 360 * i / n)), cy + r * math.sin(math.radians(rot + 360 * i / n))) for i in range(n)], fill=fill)


def bar(d, x0, y0, x1, y1, fill=W, r=18):
    d.rounded_rectangle((x0, y0, x1, y1), r, fill=fill)


def dot(d, x, y, r, fill=W):
    d.ellipse((x - r, y - r, x + r, y + r), fill=fill)


def ring(d, x, y, r, w, fill=W):
    d.ellipse((x - r, y - r, x + r, y + r), outline=fill, width=w)


def glyph(name, d, c):
    if name == "photos": dot(d, 350, 170, 42); d.polygon([(90, 400), (220, 200), (330, 400)], fill=W); d.polygon([(250, 400), (340, 270), (430, 400)], fill=W)
    elif name == "music": bar(d, 200, 120, 228, 370); bar(d, 350, 100, 378, 340); d.polygon([(200, 120), (378, 90), (378, 160), (200, 190)], fill=W); dot(d, 176, 370, 52); dot(d, 326, 340, 52)
    elif name == "cameras": bar(d, 90, 170, 330, 350, r=40); d.polygon([(340, 240), (430, 180), (430, 340), (340, 285)], fill=W)
    elif name == "movies": poly(d, 270, 256, 150, 3, W, rot=0)
    elif name == "shows": bar(d, 90, 150, 422, 360, r=36); bar(d, 180, 385, 332, 410); d.polygon([(225, 200), (225, 310), (315, 255)], fill=c)
    elif name == "books": bar(d, 120, 110, 190, 400); bar(d, 210, 110, 280, 400); d.polygon([(300, 130), (366, 112), (430, 385), (364, 402)], fill=W)
    elif name == "notes": bar(d, 130, 90, 382, 422, r=30); [bar(d, 175, y, 337, y + 22, c, 8) for y in (170, 235, 300)]
    elif name == "passwords": ring(d, 190, 256, 80, 44); bar(d, 260, 234, 430, 278); bar(d, 370, 256, 410, 330)
    elif name == "files": d.polygon([(80, 150), (210, 150), (245, 190), (432, 190), (432, 380), (80, 380)], fill=W)
    elif name == "downloads": bar(d, 232, 90, 280, 270); d.polygon([(150, 240), (362, 240), (256, 350)], fill=W); bar(d, 110, 385, 402, 425)
    elif name == "home": d.polygon([(256, 90), (430, 250), (82, 250)], fill=W); bar(d, 130, 240, 382, 410, r=10); bar(d, 225, 300, 287, 410, c, 8)
    elif name == "dns": ring(d, 256, 256, 160, 30); d.ellipse((190, 96, 322, 416), outline=W, width=26); bar(d, 100, 242, 412, 270, r=6)
    elif name == "proxy": [dot(d, x, y, 46) for x, y in ((120, 256), (392, 140), (392, 372))]; d.line([(392, 140), (120, 256), (392, 372)], fill=W, width=26)
    elif name in ("database", "notes-db", "photos-db"): [(d.ellipse((126, y - 45, 386, y + 45), fill=W), d.arc((126, y - 45, 386, y + 45), 0, 180, fill=c, width=12)) for y in (370, 260, 150)]
    elif name == "metrics": [bar(d, 100 + i * 85, 400 - h, 160 + i * 85, 400, r=10) for i, h in enumerate((110, 190, 150, 290))]
    elif name == "wiki": d.line([(90, 150), (170, 380), (256, 200), (342, 380), (422, 150)], fill=W, width=44, joint="curve")
    elif name == "mail": bar(d, 80, 140, 432, 372, r=26); d.line([(100, 165), (256, 280), (412, 165)], fill=c, width=24)
    elif name == "backup": ring(d, 256, 256, 150, 40); d.polygon([(330, 60), (440, 150), (320, 200)], fill=W); bar(d, 240, 170, 272, 270); bar(d, 240, 240, 340, 270)
    elif name == "speedtest": d.arc((90, 110, 422, 442), 180, 360, fill=W, width=44); d.polygon([(240, 290), (370, 160), (275, 315)], fill=W); dot(d, 256, 300, 34)
    elif name == "git": ring(d, 170, 130, 40, 28); ring(d, 170, 382, 40, 28); ring(d, 360, 200, 40, 28); bar(d, 156, 160, 184, 355); d.line([(360, 235), (330, 300), (180, 320)], fill=W, width=26)
    elif name == "recipes": dot(d, 256, 270, 130); bar(d, 60, 250, 452, 290); dot(d, 256, 130, 30)
    elif name == "printer": bar(d, 100, 200, 412, 360, r=26); bar(d, 165, 100, 347, 220, r=8); bar(d, 165, 300, 347, 420, c, 8); bar(d, 185, 320, 327, 420, W, 6)
    elif name == "chat": bar(d, 80, 120, 432, 340, r=60); d.polygon([(150, 320), (150, 430), (260, 330)], fill=W)
    elif name == "weather": dot(d, 190, 200, 80); dot(d, 240, 320, 80); dot(d, 340, 300, 95); bar(d, 200, 320, 380, 400, r=30)


ICONS = [  # name, colour, shape, size
    ("photos", "#E0653A", "sq", 512), ("music", "#7B4FC4", "ro", 256), ("cameras", "#2B7BBB", "sq", 512), ("movies", "#C93A5B", "ro", 512),
    ("shows", "#2C9C8F", "sq", 256), ("books", "#8A6237", "sq", 128), ("notes", "#D6A21E", "sq", 512), ("passwords", "#2F5FC4", "sh", 512),
    ("files", "#3488D8", "sq", 1024), ("downloads", "#3E9A4B", "ro", 256), ("home", "#1FA3D6", "sq", 192), ("dns", "#B5402F", "ro", 512),
    ("proxy", "#157F6B", "hx", 512), ("database", "#4A6078", "sq", 100), ("metrics", "#E2822B", "ro", 512), ("wiki", None, "dark", 512),
    ("mail", "#C74646", "sq", 256), ("backup", "#5B6BCB", "ro", 512), ("speedtest", "#141B36", "sq", 512), ("git", "#D9512C", "di", 512),
    ("recipes", "#72A02B", "sq", 256), ("printer", None, "dark", 256), ("chat", "#8E3FA8", "sq", 512), ("weather", "#4C9BE0", "ro", 512)]

for name, color, shape, size in ICONS:
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    if shape == "sq": d.rounded_rectangle((8, 8, 504, 504), 96, fill=color)
    elif shape == "ro": d.ellipse((4, 4, 508, 508), fill=color)
    elif shape == "hx": poly(d, 256, 256, 252, 6, color)
    elif shape == "di": poly(d, 256, 256, 254, 4, color)
    elif shape == "sh": d.polygon([(256, 8), (480, 80), (460, 330), (256, 504), (52, 330), (32, 80)], fill=color)
    glyph(name, d, color or (0, 0, 0, 0))
    if shape == "dark":  # a black drawing on nothing, which needs a light tile to be seen
        im = Image.merge("RGBA", [Image.new("L", (S, S), 24)] * 3 + [im.getchannel("A")])
    im.resize((size, size), Image.LANCZOS).save(f"{out}/{name}.png")
