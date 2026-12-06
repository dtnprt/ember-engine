#!/usr/bin/env python3
"""Draws the ember-engine logo (pixel flame + pixel lettering) as SVG and PNG, and the Switch icon.
Usage: make_logo.py OUTDIR [ICON.jpg]"""
import sys, os
from PIL import Image, ImageDraw

PAL = {'k': (58, 14, 10), 'd': (122, 31, 18), 'r': (196, 54, 27), 'o': (239, 106, 31),
       'y': (255, 180, 59), 'w': (255, 241, 184)}
FLAME = """
.......k........
.......kk.......
......krk.......
......krrk....k.
.....krrrk...kk.
....krrork..krk.
....kroork..krk.
...krroook.krrk.
...kroooork.krk.
..krroyyoorkrrk.
..kroooyyoorrrk.
.krrooyywyoorrk.
.kroooyywwyoork.
kroooyywwwyyork.
krooyyywwwwyork.
krooyywwwwwyork.
.kroyyywwwyyok..
.krooyyyyyyook..
..krrooyyyoork..
...kkrrooorkk...
.....kkkkkk.....
"""
SPARKS = [(14, 1, 'y'), (15, 6, 'o'), (1, 4, 'o'), (0, 8, 'y')]
FY = 3                                    # flame offset, so it is centred on the lettering
FONT = {  # 5x7
 'E': ["#####", "#....", "#....", "####.", "#....", "#....", "#####"],
 'M': ["#...#", "##.##", "#.#.#", "#.#.#", "#...#", "#...#", "#...#"],
 'B': ["####.", "#...#", "#...#", "####.", "#...#", "#...#", "####."],
 'R': ["####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"],
 'N': ["#...#", "##..#", "#.#.#", "#.#.#", "#..##", "#...#", "#...#"],
 'G': [".###.", "#...#", "#....", "#.###", "#...#", "#...#", ".###."],
 'I': ["#####", "..#..", "..#..", "..#..", "..#..", "..#..", "#####"],
}

def pixels():
    """list of (x, y, size, colour) in logo units"""
    out = []
    rows = [r for r in FLAME.strip('\n').split('\n')]
    for y, row in enumerate(rows):
        for x, c in enumerate(row):
            if c in PAL: out.append((x, y, 1, PAL[c]))
    for x, y, c in SPARKS: out.append((x, y, 1, PAL[c]))
    def word(s, x0, y0, sc, cols):
        for i, ch in enumerate(s):
            for y, row in enumerate(FONT[ch]):
                for x, c in enumerate(row):
                    if c == '#':
                        col = cols[min(len(cols) - 1, y * len(cols) // 7)]
                        out.append((x0 + (i * 6 + x) * sc, y0 + y * sc, sc, col))
    # EMBER: hot gradient top->bottom, with a dark shadow one unit below/right
    grad = [PAL['y'], PAL['y'], PAL['o'], PAL['o'], PAL['r'], PAL['r'], PAL['d']]
    sh = []
    word("EMBER", 21, 1, 2, [PAL['k']]); sh = out[:]; out.clear()
    shadow = [(x + 1, y + 1, s, c) for x, y, s, c in sh]
    out2 = []
    rows_flame = []
    for y, row in enumerate(rows):
        for x, c in enumerate(row):
            if c in PAL: rows_flame.append((x, y + FY, 1, PAL[c]))
    for x, y, c in SPARKS: rows_flame.append((x, y + FY, 1, PAL[c]))
    out2 += rows_flame + shadow
    out = []
    word("EMBER", 21, 1, 2, grad)
    out2 += out; out = []
    word("ENGINE", 32, 19, 1, [(176, 112, 84)])
    out2 += out
    return out2, 80, 26

def main():
    od = sys.argv[1]
    px, w, h = pixels()
    os.makedirs(od, exist_ok=True)
    pad = 2
    with open(os.path.join(od, 'logo.svg'), 'w') as f:
        f.write('<svg xmlns="http://www.w3.org/2000/svg" viewBox="%d %d %d %d" width="%d" height="%d" '
                'shape-rendering="crispEdges">\n' % (-pad, -pad, w + 2 * pad, h + 2 * pad, (w + 2 * pad) * 8, (h + 2 * pad) * 8))
        f.write('<title>ember-engine</title>\n')
        for x, y, s, c in px:
            f.write('<rect x="%d" y="%d" width="%d" height="%d" fill="#%02x%02x%02x"/>\n' % (x, y, s, s, *c))
        f.write('</svg>\n')
    def render(sc, bg):
        im = Image.new('RGBA', ((w + 2 * pad) * sc, (h + 2 * pad) * sc), bg)
        d = ImageDraw.Draw(im)
        for x, y, s, c in px:
            d.rectangle([(x + pad) * sc, (y + pad) * sc, (x + pad + s) * sc - 1, (y + pad + s) * sc - 1], fill=c)
        return im
    render(8, (0, 0, 0, 0)).save(os.path.join(od, 'logo.png'))
    if len(sys.argv) > 2:                                   # Switch icon: flame on a dark warm background
        sc = 10
        im = Image.new('RGB', (256, 256), (28, 12, 10))
        d = ImageDraw.Draw(im)
        for r in range(120, 0, -4):                         # soft glow
            t = 1 - r / 120
            d.ellipse([128 - r, 118 - r, 128 + r, 118 + r], fill=(int(28 + 70 * t), int(12 + 22 * t), int(10 + 8 * t)))
        ox, oy = 128 - 8 * sc, 18
        for x, y, s, c in px:
            if x < 17 and s == 1: y -= FY; d.rectangle([ox + x * sc, oy + y * sc, ox + (x + 1) * sc - 1, oy + (y + 1) * sc - 1], fill=c)
        im.save(sys.argv[2], quality=95)

main()
