"""RA-WiiFi's popup icons: original pixel art, 24x24, 4 bits a pixel.

Each art pixel is shown as 2x2 screen pixels, which is exactly one YUYV word
wide, so colours stay sharp and nothing has to be blended. Writes icons.bin
(palette, trophy, check, loading dots, glimmer) and preview.png."""
import os, struct, sys
from PIL import Image

N = 24
PAL = {'.': None, 'K': (16, 16, 16), 'W': (255, 246, 170), 'Y': (255, 216, 52), 'G': (246, 176, 20),
       'O': (222, 120, 16), 'B': (92, 52, 40), 'M': (132, 84, 56), 'l': (134, 226, 128),
       'g': (62, 188, 82), 'd': (28, 134, 58), 'w': (255, 255, 255), 's': (222, 222, 226), 'a': (160, 160, 168)}
KEYS = list(PAL)

TROPHY = """
....Y YYYYYYYYYYYY Y....
....O OOOOOOOOOOOO O....
.YYYY GWWYGGGGGOOO OOOO.
.Y... GWWYGGGGGOOO ...O.
.Y... GWWYGGGGGOOO ...O.
.Y... GWWYGGGGGOOO ...O.
.YY.. GWWYGGGGGOOO ..OO.
..YY. GWYYGGGGGOOO .OO..
...YY GGYYGGGGOOOO OO...
..... .GGGGGGGOOO. .....
..... ..GGGGGOOO.. .....
..... ...GGGGOO... .....
..... ....GGOO.... .....
..... .....GO..... .....
..... .....GO..... .....
..... ....GGOO.... .....
..... ...YGGGOO... .....
..... ..MBBBBBBB.. .....
..... ..MBYYGGBB.. .....
..... ..MBYGGOBB.. .....
..... .MBBBBBBBBB. .....
"""


def outlined(rows, H=N):
    """Centres the drawing in 24xH and puts a black edge round it."""
    h, w = len(rows), max(map(len, rows))
    g = [['.'] * N for _ in range(H)]
    oy, ox = (H - h) // 2, (N - w) // 2
    for y, r in enumerate(rows):
        for x, c in enumerate(r):
            g[oy + y][ox + x] = c
    out = [r[:] for r in g]
    for y in range(H):
        for x in range(N):
            if g[y][x] == '.' and any(0 <= y + b < H and 0 <= x + a < N and g[y + b][x + a] != '.'
                                      for a, b in ((1, 0), (-1, 0), (0, 1), (0, -1))):
                out[y][x] = 'K'
    return out


def check():
    g = [['.'] * 22 for _ in range(19)]
    for x in range(22):
        y = 9 + x if x <= 7 else 16 - (x - 7)
        for k, c in zip(range(-2, 3), 'lggdd' if x > 7 else 'llggd'):
            if 0 <= y + k < 19:
                g[y + k][x] = c
    return [''.join(r) for r in g]


RAYS = 10            # rows of glimmer above the trophy


def rays(big):
    """Glimmer: five rays fanning out over the trophy (two sizes, for the pulse)."""
    g = [['.'] * N for _ in range(RAYS)]
    lines = [((11, 1), (11, 6)), ((5, 2), (7, 6)), ((1, 6), (2, 7))] if big \
        else [((11, 5), (11, 7)), ((6, 6), (7, 7))]
    for (x0, y0), (x1, y1) in lines:
        for y in range(y0, y1 + 1):
            x = round(x0 + (x1 - x0) * (y - y0) / (y1 - y0))
            g[y][x] = 's'
            g[y][N - 1 - x] = 'a' if x0 == 11 else 's'    # mirrored; the middle ray is two wide
    return outlined([''.join(r) for r in g], RAYS)


def yuv(c):
    r, g, b = c
    y = 16 + (66 * r + 129 * g + 25 * b) / 256
    u = 128 + (-38 * r - 74 * g + 112 * b) / 256
    v = 128 + (112 * r - 94 * g - 18 * b) / 256
    y, u, v = round(y), round(u), round(v)
    return y << 24 | u << 16 | y << 8 | v


# loading dots: centre of each (in quarter pixels), clockwise from the top, then
# size (radius squared, sixteenths) of the leading dot and the ones behind it
D = [(0, -34), (24, -24), (34, 0), (24, 24), (0, 34), (-24, 24), (-34, 0), (-24, -24)]
R = [8, 7, 6, 5, 4, 3, 3, 2]

if __name__ == '__main__':
    out = sys.argv[1]
    t = outlined([r.replace(' ', '') for r in TROPHY.split('\n') if r])
    c = outlined(check())
    pal = b''.join(struct.pack('>I', yuv(PAL[k]) if PAL[k] else 0) for k in KEYS)
    def pack(g):                                          # runs: (length - 1) << 4 | colour
        o = []
        for v in (KEYS.index(k) for r in g for k in r):
            if o and o[-1] & 15 == v and o[-1] < 0xF0:
                o[-1] += 16
            else:
                o.append(v)
        return bytes(o)

    dots = b''.join(struct.pack('bb', 46 + x, 46 + y) for x, y in D) 
    r1, r2 = rays(False), rays(True)
    art, at = b'', []
    for g in (t, c, r1, r2):
        at.append(len(art))
        art += pack(g)
    assert len(pal) == 56                                 # popup.c: pal[14]
    b = bytes(R) + struct.pack('>4H', *at) + pal + dots + art     # entry.S splits it after 16
    open(os.path.join(out, 'icons.bin'), 'wb').write(b)
    im = Image.new('RGB', (N * 3 + 8, N + RAYS + 4), (90, 130, 170))
    for i, g in enumerate((r1 + t, r2 + t, [['.'] * N] * RAYS + c)):
        for y in range(N + RAYS):
            for x in range(N):
                if PAL[g[y][x]]:
                    im.putpixel((2 + i * (N + 2) + x, 2 + y), PAL[g[y][x]])
    im.resize((im.width * 10, im.height * 10), 0).save(os.path.join(out, 'preview.png'))
    print(len(b), 'bytes')
