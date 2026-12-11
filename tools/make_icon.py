# usage: make_icon.py <res-dir> [preview.png]
# Draws Glowfly's launcher icon: a glowing firefly over a night sky with a moon and tree tops.
import os, sys, math
from PIL import Image, ImageDraw, ImageFilter

def draw(size=384):
    s = size / 96.0
    def R(x0, y0, x1, y1): return [x0 * s, y0 * s, x1 * s, y1 * s]
    bg = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).rounded_rectangle(R(2, 2, 94, 94), radius=16 * s, fill=255)
    sky = Image.new("RGBA", (size, size))
    d = ImageDraw.Draw(sky)
    for y in range(size):                                   # night gradient
        t = (y / size) ** 1.3
        d.line([(0, y), (size, y)], fill=(int(8 + 32 * t), int(12 + 42 * t), int(30 + 64 * t), 255))
    d.ellipse(R(66, 12, 80, 26), fill=(232, 229, 208, 255))                     # moon
    for x, y in ((14, 14), (30, 22), (48, 10), (86, 40), (22, 40), (58, 30)):     # stars
        d.ellipse(R(x - 0.8, y - 0.8, x + 0.8, y + 0.8), fill=(220, 225, 255, 255))
    for cx, h, w in ((10, 40, 22), (30, 30, 20), (50, 44, 24), (72, 34, 22), (90, 42, 22)):   # tree tops
        d.polygon([(cx * s, (96 - h) * s), ((cx - w / 2) * s, 96 * s), ((cx + w / 2) * s, 96 * s)], fill=(13, 19, 36, 255))
    glow = Image.new("RGBA", (size, size), (0, 0, 0, 0))   # the firefly's light
    ImageDraw.Draw(glow).ellipse(R(22, 34, 62, 74), fill=(170, 255, 90, 150))
    glow = glow.filter(ImageFilter.GaussianBlur(9 * s))
    sky = Image.alpha_composite(sky, glow)
    d = ImageDraw.Draw(sky)
    d.ellipse(R(31, 48, 45, 58), fill=(225, 255, 120, 255))                    # glowing abdomen
    d.ellipse(R(42, 45, 54, 57), fill=(54, 42, 31, 255))                       # body
    d.ellipse(R(51, 45, 59, 53), fill=(40, 31, 25, 255))                       # head
    d.ellipse(R(55.5, 47.5, 57.5, 49.5), fill=(235, 225, 175, 255))            # eye
    d.line([(56 * s, 46 * s), (62 * s, 38 * s)], fill=(64, 52, 40, 255), width=int(1.4 * s))
    d.line([(54 * s, 45.5 * s), (57 * s, 37 * s)], fill=(64, 52, 40, 255), width=int(1.4 * s))
    wing = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    ImageDraw.Draw(wing).ellipse(R(36, 34, 54, 46), fill=(185, 215, 255, 150))
    sky = Image.alpha_composite(sky, wing)
    bg.paste(sky, (0, 0), mask)
    return bg

out = sys.argv[1]
big = draw()
for name, px in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96)):
    os.makedirs(f"{out}/drawable-{name}", exist_ok=True)
    big.resize((px, px), Image.LANCZOS).save(f"{out}/drawable-{name}/ic_launcher.png")
if len(sys.argv) > 2:
    big.resize((192, 192), Image.LANCZOS).save(sys.argv[2])
