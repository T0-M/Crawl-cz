import sys
from PIL import Image, ImageDraw
src = Image.open(sys.argv[1]).convert('RGB')
out = sys.argv[2]
W, H = 320, 170
# crawl-tiles layout at 1280x680 with 26pt fonts (measured from the frame)
MAP_W = 582; LINE = 32; LX0, LX1 = 586, 862; RX0, RX1 = 874, 1280
PX, PY = 290, 340          # player tile centre (crawl centres the view on the player)
MSG_ROWS = 6

def band(x0, x1, row):
    return src.crop((x0, row * LINE, x1, (row + 1) * LINE))

def trim(im):
    bb = im.point(lambda v: 255 if v > 40 else 0).convert('L').getbbox()
    return im.crop((0, 0, bb[2] + 2, im.height)) if bb else None

def scaled(im, s):
    return im.resize((max(1, round(im.width * s)), max(1, round(im.height * s))), Image.LANCZOS)

def map_crop(s, w, h):
    cw, ch = w / s, h / s
    x0 = max(0, min(MAP_W - cw, PX - cw / 2)); y0 = max(0, min(680 - ch, PY - ch / 2))
    return src.crop((int(x0), int(y0), int(x0 + cw), int(y0 + ch))).resize((w, h), Image.LANCZOS)

def stats_panel(w, h, s, rows_left, rows_right):
    p = Image.new('RGB', (w, h)); y = 1
    for r in rows_left:
        b = trim(band(LX0, LX1, r))
        if b: b = scaled(b, s); p.paste(b.crop((0, 0, min(w, b.width), b.height)), (2, y)); y += b.height
    for r in rows_right:
        b = trim(band(RX0, RX1, r))
        if b: b = scaled(b, s); p.paste(b.crop((0, 0, min(w, b.width), b.height)), (2, y)); y += b.height
    return p

def msgs(n, s, w):
    rows = [trim(band(0, MAP_W, r)) for r in range(MSG_ROWS)]
    rows = [r for r in rows if r][-n:]
    imgs = [scaled(r, s) for r in rows]
    p = Image.new('RGB', (w, sum(i.height for i in imgs)), (20, 20, 24)); y = 0
    for i in imgs: p.paste(i.crop((0, 0, min(w, i.width), i.height)), (2, y)); y += i.height
    return p

views = {}
views['fit'] = src.resize((W, H), Image.LANCZOS)
# Medium: whole line of sight (13px tiles) + stacked stats
m = Image.new('RGB', (W, H)); m.paste(map_crop(0.42, 205, H), (0, 0))
m.paste(stats_panel(W - 207, H, 0.30, [0, 2, 3, 4, 5, 6, 7], [4, 5, 6, 7, 8]), (207, 0))
mm = msgs(2, 0.30, 205); m.paste(mm, (0, H - mm.height)); views['medium'] = m
# Large: 19px tiles, HP / MP top right, 2 message lines
l = map_crop(0.60, W, H).copy()
hp = stats_panel(92, 2 * 10 + 2, 0.30, [2, 3], [])
l.paste(hp, (W - 92, 0)); lm = msgs(2, 0.30, W); l.paste(lm, (0, H - lm.height)); views['large'] = l
# XL: native 32px tiles, 10x5 squares
x = map_crop(1.0, W, H).copy(); x.paste(hp, (W - 92, 0)); xm = msgs(1, 0.30, W); x.paste(xm, (0, H - xm.height))
views['xl'] = x
for k, v in views.items():
    v.save(f'{out}/{k}.png'); v.resize((640, 340), Image.NEAREST).save(f'{out}/{k}@2x.png')
sheet = Image.new('RGB', (1290, 690), (40, 40, 40))
for i, k in enumerate(['fit', 'medium', 'large', 'xl']):
    sheet.paste(views[k].resize((640, 340), Image.NEAREST), ((i % 2) * 650, (i // 2) * 350))
sheet.save(f'{out}/sheet.png')
