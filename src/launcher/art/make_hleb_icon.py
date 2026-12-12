"""Hleb Launcher's icon (hleb.ico): the loaf on a rounded espresso tile, the launcher's palette.

Run after make_hleb_art.py (it reads hleb_loaf.png):  python3 make_hleb_icon.py
Writes hleb.ico (16-256 px, each size drawn from the large master) and hleb_icon.png (1024 px).
"""
import os
import numpy as np
from PIL import Image, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
M = 1024  # master size


def hexrgb(h):
    h = h.lstrip('#')
    return np.array([int(h[i:i + 2], 16) for i in (0, 2, 4)], dtype=np.float32) / 255.0


def squircle_mask(size, margin, n=5.0):
    """An Apple-like rounded square (superellipse), antialiased."""
    s = size * 4
    y, x = np.mgrid[0:s, 0:s].astype(np.float32)
    r = (s - 2 * margin * 4) / 2.0
    c = (s - 1) / 2.0
    d = np.abs((x - c) / r) ** n + np.abs((y - c) / r) ** n
    m = Image.fromarray((np.clip((1.0 - d) * 40.0, 0, 1) * 255).astype(np.uint8))
    return m.resize((size, size), Image.LANCZOS)


def tile(size=M, margin=0.035):
    """One flat espresso colour, the launcher's darkest brown: no gradient."""
    out = Image.new('RGBA', (size, size), (43, 29, 20, 255))
    out.putalpha(squircle_mask(size, size * margin))
    return out


def master(width=0.70, tall=1.0):
    """`width`: the loaf's share of the tile; `tall`: its height stretched (small sizes: a chunkier loaf reads)."""
    t = tile()
    loaf = Image.open(os.path.join(HERE, 'hleb_loaf.png')).convert('RGBA')
    w = int(M * width)
    loaf = loaf.resize((w, int(loaf.height * w / loaf.width * tall)), Image.LANCZOS)
    t.alpha_composite(loaf, ((M - loaf.width) // 2, int(M * 0.5 - loaf.height / 2)))
    # Nothing past the tile's shape.
    mask = squircle_mask(M, M * 0.035)
    t.putalpha(Image.fromarray(np.minimum(np.asarray(t.getchannel('A')), np.asarray(mask))))
    return t


def main():
    big = master()
    big.save(os.path.join(HERE, 'hleb_icon.png'))
    small = master(0.84, 1.3)
    sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
    frames = []
    for s in sizes:
        im = (small if s <= 48 else big).resize((s, s), Image.LANCZOS)
        if s <= 32:   # small sizes: a touch of sharpening so the loaf's cuts still read
            im = im.filter(ImageFilter.UnsharpMask(radius=0.6, percent=60, threshold=1))
        frames.append(im)
    frames[-1].save(os.path.join(HERE, 'hleb.ico'), sizes=[(s, s) for s in sizes], append_images=frames[:-1])
    print('wrote hleb.ico', sizes)


if __name__ == '__main__':
    main()
