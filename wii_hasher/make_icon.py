"""Draws the app's picture for the Homebrew Channel (icon.png, 128x48):  python make_icon.py
The trophy is RA-WiiFi's own pixel art (wii_popup/icons), the letters are Inter, the colours the app's."""
import os
import sys

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(HERE, '..', 'wii_popup', 'icons'))
import make_icons as art  # noqa: E402

W, H, K = 128, 48, 8
BG, EDGE, WHITE, GOLD = '#1A1A1A', '#3A3A3A', '#EEEEEE', '#E0A800'


def trophy():
    g = art.outlined([r.replace(' ', '') for r in art.TROPHY.split('\n') if r])
    im = Image.new('RGBA', (art.N, art.N))
    for y, r in enumerate(g):
        for x, c in enumerate(r):
            if art.PAL[c]:
                im.putpixel((x, y), art.PAL[c] + (255,))
    return im.crop(im.getbbox())


def icon():
    big = Image.new('RGBA', (W * K, H * K))
    d = ImageDraw.Draw(big)
    d.rounded_rectangle((0, 0, W * K - 1, H * K - 1), 6 * K, fill=EDGE)
    d.rounded_rectangle((K, K, (W - 1) * K - 1, (H - 1) * K - 1), 5 * K, fill=BG)
    f = ImageFont.truetype(os.path.join(HERE, '..', 'pc_app', 'fonts', 'InterVariable.ttf'), 17 * K)
    f.set_variation_by_axes([20, 700])
    x, mid = 51, 51 + 71 / 2
    n = f.getlength('RA-WiiFi')
    d.text((mid * K - n / 2, 41 * K), 'RA-WiiFi', font=f, fill=WHITE, anchor='ls')
    cx, cy = mid * K, 23 * K                          # Wi-Fi waves over the name
    for r in (15, 9.5):
        d.arc((cx - r * K, cy - r * K, cx + r * K, cy + r * K), 225, 315, fill=GOLD, width=round(2.6 * K))
    d.ellipse((cx - 2.2 * K, cy - 4.2 * K, cx + 2.2 * K, cy + .2 * K), fill=GOLD)
    im = big.resize((W, H), Image.LANCZOS)
    t = trophy()
    t = t.resize((t.width * 2, t.height * 2), Image.NEAREST)
    im.alpha_composite(t, (4, (H - t.height) // 2))
    return im


if __name__ == '__main__':
    icon().save(os.path.join(HERE, 'icon.png'), optimize=True)
