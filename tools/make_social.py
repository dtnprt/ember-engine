#!/usr/bin/env python3
"""GitHub social preview (1280x640) and a square icon (512x512) from the logo drawn by make_logo.py.
Usage: make_social.py OUTDIR"""
import sys, os
from PIL import Image, ImageDraw
sys.path.insert(0, os.path.dirname(__file__))
import make_logo as L

BG = (24, 12, 10)

def draw(px, img, ox, oy, s):
    d = ImageDraw.Draw(img)
    for x, y, n, c in px:
        d.rectangle([ox + x * s, oy + y * s, ox + (x + n) * s - 1, oy + (y + n) * s - 1], fill=c + (255,))

def main():
    od = sys.argv[1]
    px, w, h = L.pixels()
    # social preview: logo centred, 14 px per unit
    img = Image.new("RGBA", (1280, 640), BG + (255,))
    s = 14
    draw(px, img, (1280 - w * s) // 2, (640 - h * s) // 2, s)
    img.save(os.path.join(od, "social-preview.png"))
    # icon: flame only (x < 17), on dark rounded square
    fl = [p for p in px if p[0] < 17]
    fw, fh = 17, 24
    ic = Image.new("RGBA", (512, 512), (0, 0, 0, 0))
    ImageDraw.Draw(ic).rounded_rectangle([0, 0, 511, 511], 96, fill=BG + (255,))
    s = 18
    miny = min(p[1] for p in fl)
    fl = [(x, y - miny, n, c) for x, y, n, c in fl]
    fh = max(p[1] for p in fl) + 1
    draw(fl, ic, (512 - fw * s) // 2, (512 - fh * s) // 2, s)
    ic.save(os.path.join(od, "icon.png"))

if __name__ == "__main__":
    main()
