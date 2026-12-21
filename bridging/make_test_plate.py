#!/usr/bin/env python3
"""Bridge and overhang test plate for the bridging-improvements builds (standard library only).

One print, about 125 x 70 mm, no supports. Sections (see bridging/README.md for what to look at):

  A  Span ladder, two rows: bridges of 10, 20, 30, 40, 50 and 60 mm between 5 x 8 mm pillars,
     8 mm above the bed, 1.2 mm thick decks. Tick marks on each deck: one per 10 mm of span.
  B  L-shaped lid: a 50 x 40 mm box whose lid bridges an L-shaped cavity with 12 mm wide arms
     (tests the bridge direction search).
  C  Cantilever shelves on one wall (arc overhangs): rectangular shelves sticking out 5, 10, 15 and 20 mm
     on one side (ticks: one per 5 mm), and a half-disc shelf of 12 mm radius on the other side.

Usage: python3 make_test_plate.py [output.stl] [preview.svg]
"""
import math
import os
import struct
import sys

LAYER = 0.2
DECK = 1.2           # 6 layers
TICK_H = 0.6


def prism(poly, z0, z1):
    """Triangles of a vertical prism over a convex polygon given counter-clockwise in XY."""
    n = len(poly)
    tris = []
    for i in range(1, n - 1):
        a, b, c = poly[0], poly[i], poly[i + 1]
        tris.append(((a[0], a[1], z0), (c[0], c[1], z0), (b[0], b[1], z0)))   # bottom, facing down
        tris.append(((a[0], a[1], z1), (b[0], b[1], z1), (c[0], c[1], z1)))   # top, facing up
    for i in range(n):
        p, q = poly[i], poly[(i + 1) % n]
        tris.append(((p[0], p[1], z0), (q[0], q[1], z0), (q[0], q[1], z1)))
        tris.append(((p[0], p[1], z0), (q[0], q[1], z1), (p[0], p[1], z1)))
    return tris


def box(x0, y0, z0, x1, y1, z1):
    return prism([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], z0, z1)


def ticks(cx, cy, count, z):
    """A row of 1 x 1 mm marks centred on (cx, cy), on top of a surface at height z."""
    out = []
    width = count * 1.0 + (count - 1) * 1.0
    x = cx - width / 2
    for _ in range(count):
        out += box(x, cy - 0.5, z, x + 1, cy + 0.5, z + TICK_H)
        x += 2.0
    return out


def span_ladder(y0, spans):
    pw, pd, h = 5.0, 8.0, 8.0
    tris = []
    x = 0.0
    tris += box(x, y0, 0, x + pw, y0 + pd, h)
    for span in spans:
        deck_x0 = x
        x += pw + span
        tris += box(x, y0, 0, x + pw, y0 + pd, h)
        tris += box(deck_x0, y0, h, x + pw, y0 + pd, h + DECK)
        tris += ticks(deck_x0 + pw + span / 2, y0 + pd / 2, int(span // 10), h + DECK)
    return tris


def l_lid():
    x0, y0, w, d, wall, h = 0.0, 30.0, 50.0, 40.0, 2.4, 8.8
    t = []
    t += box(x0, y0, 0, x0 + w, y0 + wall, h)                       # front
    t += box(x0, y0 + d - wall, 0, x0 + w, y0 + d, h)               # back
    t += box(x0, y0 + wall, 0, x0 + wall, y0 + d - wall, h)         # left
    t += box(x0 + w - wall, y0 + wall, 0, x0 + w, y0 + d - wall, h)  # right
    arm = 12.0
    # Solid block filling the cavity except for an L: arm along X at the front, arm along Y at the left.
    t += box(x0 + wall + arm, y0 + wall + arm, 0, x0 + w - wall, y0 + d - wall, h)
    t += box(x0, y0, h, x0 + w, y0 + d, h + DECK)                   # lid
    return t


def shelves():
    wx0, wx1, wy0, wy1, wh = 60.0, 125.0, 40.0, 44.0, 16.0
    z0 = 8.0
    t = box(wx0, wy0, 0, wx1, wy1, wh)                              # wall
    # Rectangular shelves on the +Y side.
    x = 62.0
    for depth in (5, 10, 15, 20):
        t += box(x, wy1, z0, x + 12.0, wy1 + depth, z0 + DECK)
        t += ticks(x + 6.0, wy1 + depth / 2.0, depth // 5, z0 + DECK)
        x += 16.0
    # Half-disc shelf on the -Y side, radius 12 mm.
    r, cx = 12.0, (wx0 + wx1) / 2
    n = 48
    poly = [(cx + r * math.cos(math.pi + math.pi * i / n), wy0 + r * math.sin(math.pi + math.pi * i / n)) for i in range(n + 1)]
    # counter-clockwise: from (cx - r, wy0) down around to (cx + r, wy0)
    t += prism(poly, z0, z0 + DECK)
    return t


def plate():
    return span_ladder(0.0, (10, 20, 30, 40)) + span_ladder(14.0, (50, 60)) + l_lid() + shelves()


def write_stl(path, tris):
    with open(path, 'wb') as f:
        f.write(b'Squishy Byteworks bridge test plate'.ljust(80, b' '))
        f.write(struct.pack('<I', len(tris)))
        for a, b, c in tris:
            u = [b[i] - a[i] for i in range(3)]
            v = [c[i] - a[i] for i in range(3)]
            nrm = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
            ln = math.sqrt(sum(x * x for x in nrm)) or 1.0
            f.write(struct.pack('<3f', *(x / ln for x in nrm)))
            for p in (a, b, c):
                f.write(struct.pack('<3f', *p))
            f.write(b'\0\0')


def write_preview(path, tris=None):
    """Top-down layout diagram with the sections labelled (SVG)."""
    S, M = 7.0, 30.0                      # px per mm, margin
    W, H = 125.0, 70.0
    def X(x): return M + x * S
    def Y(y): return M + (H - y) * S      # +Y up
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{W * S + 2 * M:.0f}" height="{H * S + 2 * M + 50:.0f}" '
           f'font-family="Helvetica, Arial, sans-serif">',
           f'<rect width="100%" height="100%" fill="#faf8f4"/>']
    def rect(x0, y0, x1, y1, fill, stroke='#6b5a3e', dash=''):
        d = f' stroke-dasharray="{dash}"' if dash else ''
        out.append(f'<rect x="{X(x0):.1f}" y="{Y(y1):.1f}" width="{(x1 - x0) * S:.1f}" height="{(y1 - y0) * S:.1f}" '
                   f'fill="{fill}" stroke="{stroke}" stroke-width="1.2"{d}/>')
    def text(x, y, t, size=13, anchor='middle', weight='normal', fill='#222'):
        out.append(f'<text x="{X(x):.1f}" y="{Y(y):.1f}" font-size="{size}" text-anchor="{anchor}" '
                   f'font-weight="{weight}" fill="{fill}">{t}</text>')
    PILLAR, DECK_C, WALL, SHELF = '#b89466', '#f1d9a8', '#a8835a', '#cfe3f3'
    # A: ladders
    for y0, spans in ((0.0, (10, 20, 30, 40)), (14.0, (50, 60))):
        x = 0.0
        rect(x, y0, x + 5, y0 + 8, PILLAR)
        for sp in spans:
            rect(x + 5, y0, x + 5 + sp, y0 + 8, DECK_C)
            text(x + 5 + sp / 2, y0 + 2.6, f'{sp} mm', 12)
            x += 5 + sp
            rect(x, y0, x + 5, y0 + 8, PILLAR)
    text(-1.5, 11, 'A', 18, 'end', 'bold')
    # B: L lid
    rect(0, 30, 50, 70, DECK_C)
    out.append(f'<path d="M{X(2.4):.1f},{Y(2.4 + 30):.1f} H{X(47.6):.1f} V{Y(44.4):.1f} H{X(14.4):.1f} V{Y(67.6):.1f} H{X(2.4):.1f} Z" '
               f'fill="none" stroke="#c0392b" stroke-width="1.5" stroke-dasharray="5,4"/>')
    text(25, 37, 'L cavity under the lid (12 mm arms)', 11, fill='#c0392b')
    text(-1.5, 50, 'B', 18, 'end', 'bold')
    # C: wall and shelves
    x = 62.0
    for depth in (5, 10, 15, 20):
        rect(x, 44, x + 12, 44 + depth, SHELF, '#2e6f9e')
        text(x + 6, 44 + depth + 1.2, f'{depth} mm', 11)
        x += 16.0
    out.append(f'<path d="M{X(80.5):.1f},{Y(40):.1f} A{12 * S:.1f},{12 * S:.1f} 0 0,0 {X(104.5):.1f},{Y(40):.1f} Z" '
               f'fill="{SHELF}" stroke="#2e6f9e" stroke-width="1.2"/>')
    text(92.5, 33, 'half disc, r 12 mm', 11)
    rect(60, 40, 125, 44, WALL)
    text(126.5, 41, 'C', 18, 'start', 'bold')
    text(0, H + 2.2, 'Top view, 125 x 70 mm. Bridges and shelves 8 mm above the bed. Print without supports.', 12, 'start', fill='#444')
    for k, line in enumerate(('A  span ladder: ticks on each deck, 1 per 10 mm of span',
                              'B  bridge direction over an L-shaped hole',
                              'C  one-sided shelves and half disc (arc overhangs): ticks 1 per 5 mm of depth')):
        out.append(f'<text x="{M:.0f}" y="{H * S + 2 * M + 4 + 16 * k:.0f}" font-size="12" fill="#444">{line}</text>')
    out.append('</svg>')
    with open(path, 'w') as f:
        f.write('\n'.join(out))


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    stl = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, 'models', 'bridge_test_plate.stl')
    svg = sys.argv[2] if len(sys.argv) > 2 else os.path.splitext(stl)[0] + '.svg'
    os.makedirs(os.path.dirname(stl), exist_ok=True)
    tris = plate()
    write_stl(stl, tris)
    write_preview(svg, tris)
    print('wrote', stl, f'({len(tris)} triangles)')
    print('wrote', svg)


if __name__ == '__main__':
    main()
