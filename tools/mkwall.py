"""Draw Emberix's own default wallpaper: the deep blue glass field the Aero frame is measured
against. Original artwork, generated here at build time, no third-party image."""
import math
from PIL import Image, ImageFilter

W, H = 800, 600
px = [[None] * W for _ in range(H)]
for y in range(H):
    v = y / (H - 1)
    # deep at the top, a lit horizon a third of the way down, deep again at the bottom
    if v < 0.42:
        k = v / 0.42
        c = (10 + 30 * k, 34 + 58 * k, 66 + 84 * k)
    else:
        k = (v - 0.42) / 0.58
        c = (40 - 24 * k, 92 - 40 * k, 150 - 54 * k)
    for x in range(W):
        px[y][x] = list(c)

def glow(cx, cy, r, col, strength):
    for y in range(max(0, cy - r), min(H, cy + r)):
        for x in range(max(0, cx - r), min(W, cx + r)):
            d = math.hypot(x - cx, y - cy) / r
            if d >= 1:
                continue
            a = (1 - d) ** 2 * strength
            p = px[y][x]
            for i in range(3):
                p[i] = p[i] + (col[i] - p[i]) * a

glow(560, 430, 420, (150, 205, 250), 0.45)
glow(180, 120, 360, (70, 140, 210), 0.35)
glow(120, 520, 300, (30, 90, 150), 0.30)

# the sweep: a wide band of light crossing the field, the way Aero's wallpaper curves
for y in range(H):
    for x in range(W):
        t = (x / W) * 0.7 + (y / H) * 0.9
        band = math.exp(-((t - 1.05) ** 2) / 0.045)
        p = px[y][x]
        for i in range(3):
            p[i] += (255 - p[i]) * band * 0.16

img = Image.new('RGB', (W, H))
img.putdata([tuple(min(255, max(0, int(v))) for v in px[y][x]) for y in range(H) for x in range(W)])
img = img.filter(ImageFilter.GaussianBlur(1.2)).resize((400, 300), Image.LANCZOS)
img.save('media/wall-ember.png')
print('wrote media/wall-ember.png', img.size)
