#!/usr/bin/env python3
"""Write STL test models for the bridging changes (standard library only).

bridge_ladder.stl  - four bridges over gaps of 10, 20, 40 and 60 mm, on a common base.
hole_lid.stl       - a 60 x 40 mm box whose lid bridges an L-shaped cavity (direction search).
shelf.stl          - a wall with a 15 mm deep, 40 mm wide flat shelf supported on one side only.

Usage: python3 make_test_models.py [output_dir]
"""
import os
import struct
import sys


def box(x0, y0, z0, x1, y1, z1):
    v = [(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0),
         (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]
    quads = [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]
    tris = []
    for a, b, c, d in quads:
        tris.append((v[a], v[b], v[c]))
        tris.append((v[a], v[c], v[d]))
    return tris


def write_stl(path, tris):
    with open(path, 'wb') as f:
        f.write(b'bridging test model'.ljust(80, b' '))
        f.write(struct.pack('<I', len(tris)))
        for t in tris:
            f.write(struct.pack('<3f', 0, 0, 0))
            for p in t:
                f.write(struct.pack('<3f', *p))
            f.write(b'\0\0')


def bridge_ladder():
    tris = box(0, 0, 0, 175, 20, 1.6)              # base
    x = 5
    for span in (10, 20, 40, 60):
        tris += box(x, 5, 1.6, x + 6, 15, 12)      # left pillar
        tris += box(x + 6 + span, 5, 1.6, x + 12 + span, 15, 12)  # right pillar
        tris += box(x, 5, 12, x + 12 + span, 15, 14)  # deck
        x += 12 + span + 3
    return tris


def hole_lid():
    # Outer walls 2.4 mm, cavity is an L: long arm along X, short arm along Y. Lid at z 15..17.
    t = []
    t += box(0, 0, 0, 60, 40, 1.6)                 # floor
    t += box(0, 0, 1.6, 60, 2.4, 15)               # front wall
    t += box(0, 37.6, 1.6, 60, 40, 15)             # back wall
    t += box(0, 2.4, 1.6, 2.4, 37.6, 15)           # left wall
    t += box(57.6, 2.4, 1.6, 60, 37.6, 15)         # right wall
    t += box(14.4, 14.4, 1.6, 57.6, 37.6, 15)      # solid block that turns the cavity into an L
    t += box(0, 0, 15, 60, 40, 17)                 # lid
    return t


def shelf():
    t = []
    t += box(0, 0, 0, 50, 10, 1.6)                 # foot
    t += box(0, 0, 1.6, 50, 4, 30)                 # wall
    t += box(5, 4, 20, 45, 19, 22)                 # shelf sticking out 15 mm, held by the wall only
    return t


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), 'models')
    os.makedirs(out, exist_ok=True)
    for name, tris in (('bridge_ladder', bridge_ladder()), ('hole_lid', hole_lid()), ('shelf', shelf())):
        write_stl(os.path.join(out, name + '.stl'), tris)
        print('wrote', os.path.join(out, name + '.stl'))


if __name__ == '__main__':
    main()
