#!/usr/bin/env python3
"""Summarize the bridge-related parts of PrusaSlicer G-code files, to compare slicer builds or settings.

For every layer with bridge infill it prints the main line direction, the longest bridge line, the
direction of the solid infill on the next layer, how many seconds of print time the fan speed-up
command comes before the bridge starts, and any nozzle temperature changes around it.

Usage: python3 compare.py a.gcode [b.gcode ...]
"""
import math
import re
import sys
from collections import defaultdict

WORD = re.compile(r'([A-Z])(-?\d*\.?\d+)')


def parse(path):
    layers = []          # list of dicts
    cur = None
    x = y = 0.0
    f = 0.0
    t = 0.0
    role = None
    events = []          # (time, kind, text, layer_index)
    with open(path, errors='replace') as fh:
        for raw in fh:
            line = raw.rstrip('\n')
            if line.startswith(';LAYER_CHANGE'):
                cur = {'bridge': [], 'solid': [], 'bridge_start': None, 'z': None}
                layers.append(cur)
                continue
            if line.startswith(';Z:') and cur is not None:
                cur['z'] = float(line[3:])
                continue
            if line.startswith(';TYPE:'):
                role = line[6:].strip()
                if role == 'Bridge infill' and cur is not None and cur['bridge_start'] is None:
                    cur['bridge_start'] = t
                continue
            code = line.split(';', 1)[0].strip()
            if not code:
                continue
            cmd = code.split()[0].upper()
            if cmd in ('M106', 'M107', 'M104', 'M109'):
                events.append((t, cmd, code, len(layers) - 1))
                continue
            if cmd not in ('G0', 'G1', 'G2', 'G3'):
                continue
            w = dict((k, float(v)) for k, v in WORD.findall(code[len(cmd):].upper()))
            if 'F' in w:
                f = w['F']
            nx, ny = w.get('X', x), w.get('Y', y)
            d = math.hypot(nx - x, ny - y)
            if f > 0:
                t += d / (f / 60.0)
            if cur is not None and 'E' in w and w['E'] > 0 and d > 0:
                seg = (x, y, nx, ny, d)
                if role == 'Bridge infill':
                    cur['bridge'].append(seg)
                elif role == 'Solid infill':
                    cur['solid'].append(seg)
            x, y = nx, ny
    return layers, events


def main_angle(segs):
    hist = defaultdict(float)
    for x0, y0, x1, y1, d in segs:
        a = math.degrees(math.atan2(y1 - y0, x1 - x0)) % 180.0
        hist[round(a / 5.0) * 5 % 180] += d
    if not hist:
        return None
    return max(hist.items(), key=lambda kv: kv[1])[0]


def summarize(path):
    layers, events = parse(path)
    print(f'== {path}')
    for i, L in enumerate(layers):
        if not L['bridge']:
            continue
        ang = main_angle(L['bridge'])
        longest = max(s[4] for s in L['bridge'])
        total = sum(s[4] for s in L['bridge'])
        nxt = layers[i + 1] if i + 1 < len(layers) else None
        nang = main_angle(nxt['solid']) if nxt else None
        start = L['bridge_start']
        # How long before the bridge starts the fan was commanded to (at least) the speed it has at the start.
        fan = [e for e in events if e[1] in ('M106', 'M107') and e[0] <= start + 0.001]
        lead = '-'
        if fan:
            def val(e):
                m = re.search(r'S(\d*\.?\d+)', e[2])
                return 0.0 if e[1] == 'M107' or not m else float(m.group(1))
            v = val(fan[-1])
            since = fan[-1][0]
            for e in reversed(fan):
                if val(e) + 0.5 < v:
                    break
                since = e[0]
            lead = f'{start - since:5.2f}s at >= S{v:g}'
        temps = [e[2] for e in events if e[1] == 'M104' and e[3] in (i - 1, i, i + 1)]
        print(f'  z={L["z"]:.2f}  bridge {ang:>3}°  longest {longest:5.1f} mm  total {total:6.0f} mm  '
              f'next layer solid {nang if nang is not None else "-":>3}°  fan up: {lead}  '
              f'M104: {", ".join(temps) if temps else "-"}')


for p in sys.argv[1:]:
    summarize(p)
