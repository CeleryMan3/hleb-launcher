"""Hleb Launcher's loaf, flat: one colour, its four scores cut out so the ground shows through.

Run: python3 make_hleb_art.py   (Pillow; writes next to this file)
hleb_loaf.png: crust gold, the master (make_hleb_icon.py).  The launcher's own are made at the size they are
drawn (scaling them there leaves stepped edges): hleb_loaf_big.png (loading), hleb_loaf_mark.png (beside the
name), hleb_loaf_dark.png (espresso, on the gold card).
"""
import math
import os
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))


def loaf(colour, w=900, h=420, ss=6):
    W, H = w * ss, h * ss
    m = Image.new('L', (W, H), 0)
    d = ImageDraw.Draw(m)
    cx, cy, a = W / 2, H * 0.56, W * 0.495
    top, bottom = H * 0.54, H * 0.42   # a domed top, a flatter base
    pts = []
    for i in range(1440):
        t = math.tau * i / 1440
        c, s = math.cos(t), math.sin(t)
        x = math.copysign(abs(c) ** (2 / 2.5), c) * a
        y = math.copysign(abs(s) ** (2 / (2.1 if s < 0 else 2.9)), s) * (top if s < 0 else bottom)
        pts.append((cx + x, cy + y))
    d.polygon(pts, fill=255)
    ang = math.radians(-38)
    length, width = W * 0.098, H * 0.052
    for k in (-0.48, -0.16, 0.16, 0.48):
        px, py = cx + k * a, cy - top * 0.12
        cut = []
        for i in range(360):
            t = math.tau * i / 360
            u, v = math.cos(t) * length, math.copysign(abs(math.sin(t)) ** 1.25, math.sin(t)) * width
            cut.append((px + u * math.cos(ang) - v * math.sin(ang), py + u * math.sin(ang) + v * math.cos(ang)))
        d.polygon(cut, fill=0)
    img = Image.new('RGBA', (w, h), colour + (0,))
    img.putalpha(m.resize((w, h), Image.LANCZOS))
    return img


if __name__ == '__main__':
    loaf((232, 172, 104)).save(os.path.join(HERE, 'hleb_loaf.png'), optimize=True)
    for name, colour, width in (('big', (232, 172, 104), 480), ('mark', (232, 172, 104), 52), ('dark', (43, 27, 16), 432)):
        loaf(colour, width, round(width * 420 / 900), 4500 // width).save(os.path.join(HERE, f'hleb_loaf_{name}.png'), optimize=True)
