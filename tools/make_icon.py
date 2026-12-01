#!/usr/bin/env python3
"""Draw the crawl-cz icon: a lit cave in Crawl's console style.

Writes assets/icon-256.png (store listing) and assets/crawl-cz.png
(100x100, installed for APPLaunch). Needs Pillow and DejaVu Sans Mono Bold.
"""
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf"
S = 1024  # supersampled canvas

TILE, EDGE = (20, 26, 30), (52, 70, 76)
WALL, FLOOR = (150, 120, 70), (70, 84, 90)
HERO, RED, AMBER = (240, 240, 240), (235, 70, 60), (255, 190, 40)

# 5x5 cave: '#' wall, '.' floor, ' ' unseen
CAVE = [
    " ### ",
    "#...#",
    "#...#",
    "#...#",
    " ### ",
]


def draw():
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    m = 40
    d.rounded_rectangle([m, m, S - m, S - m], radius=150, fill=TILE + (255,), outline=EDGE + (255,), width=18)
    cell = 170
    ox, oy = (S - 5 * cell) // 2, (S - 5 * cell) // 2
    wf = ImageFont.truetype(FONT, 190)
    for r, row in enumerate(CAVE):
        for c, ch in enumerate(row):
            cx, cy = ox + c * cell + cell // 2, oy + r * cell + cell // 2
            if ch == "#":
                d.text((cx, cy), "#", font=wf, fill=WALL, anchor="mm")
            elif ch == ".":
                d.ellipse([cx - 11, cy - 11, cx + 11, cy + 11], fill=FLOOR)
    # hero '@' (centre), a red dragon 'D' and amber stairs '>'
    hf = ImageFont.truetype(FONT, 300)
    pieces = [((ox + 2 * cell + cell // 2, oy + 2 * cell + cell // 2 + 6), "@", HERO, hf),
              ((ox + 3 * cell + cell // 2, oy + 1 * cell + cell // 2 + 4), "D", RED, wf),
              ((ox + 1 * cell + cell // 2, oy + 3 * cell + cell // 2 + 4), ">", AMBER, wf)]
    mask = Image.new("L", (S, S), 0)
    md = ImageDraw.Draw(mask)
    glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    for (xy, ch, col, f) in pieces:
        md.text(xy, ch, font=f, fill=255, anchor="mm", stroke_width=24)
        gd.text(xy, ch, font=f, fill=col + (140,), anchor="mm")
    img.paste(Image.new("RGBA", (S, S), TILE + (255,)), (0, 0), mask)
    img.alpha_composite(glow.filter(ImageFilter.GaussianBlur(26)))
    d = ImageDraw.Draw(img)
    for (xy, ch, col, f) in pieces:
        d.text(xy, ch, font=f, fill=col, anchor="mm")
    return img


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "assets"
    big = draw()
    big.resize((256, 256), Image.LANCZOS).save(f"{out}/icon-256.png")
    big.resize((100, 100), Image.LANCZOS).save(f"{out}/crawl-cz.png")
