#!/usr/bin/env python3
"""The docs' charts, as SVG files in docs/img/ (each in a light and a -dark version).

No dependencies: plain Python writing SVG. tools/coverage.py --write calls this for the coverage
charts; run it on its own to redraw the skeleton diagram and the vocabulary chart:

    python tools/charts.py

Colours: verdicts are one ordered scale, so they're a blue ramp (correct, partial), a neutral
grey midpoint (nothing came out) and red (wrong). Checked for colour-vision deficiency and
normal-vision separation in both themes; every chart also carries a legend and counts, and
docs/COVERAGE.md has the same numbers as tables.
"""
import datetime
import math
import os
import re
import struct

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IMG = os.path.join(ROOT, 'docs', 'img')
FONT = 'system-ui, -apple-system, Segoe UI, Helvetica, Arial, sans-serif'

THEMES = {
    'light': dict(surface='#ffffff', ink='#191919', ink2='#666666', grid='#e7e7e7', axis='#c2c2c2',
                  ring='rgba(11,11,11,0.10)',
                  correct='#1757ac', partial='#84b9f3', none='#dadada', wrong='#ec4647',
                  on_correct='#ffffff', on_partial='#0b0b0b', on_none='#0b0b0b', on_wrong='#ffffff',
                  s1='#257de0', s2='#f47230', s3='#00b894', s4='#f2a600', body='#e9ecf1', bone='#1757ac', joint='#257de0',
                  seq=['#cce3fd', '#9dc8f7', '#6aabf1', '#338ced', '#2370cd', '#1757ac', '#0e3d7e']),
    'dark': dict(surface='#191919', ink='#efefef', ink2='#9c9c9c', grid='#303030', axis='#474747',
                 ring='rgba(255,255,255,0.10)',
                 correct='#519ced', partial='#1b64be', none='#404040', wrong='#eb6263',
                 on_correct='#0b0b0b', on_partial='#ffffff', on_none='#efefef', on_wrong='#0b0b0b',
                 s1='#338ced', s2='#e76624', s3='#00a888', s4='#d28e05', body='#2a2d33', bone='#84b9f3', joint='#519ced',
                 seq=['#0e3d7e', '#0f4a96', '#1757ac', '#1b64be', '#2370cd', '#338ced', '#6aabf1']),
}
VERDICTS = [('correct', 'Correct'), ('partial', 'Partial'), ('none', 'Nothing'), ('wrong', 'Wrong')]


def esc(s):
    return str(s).replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;').replace('"', '&quot;')


def text_w(s, size):
    """Rough width of a string in the UI sans (no font metrics here)."""
    w = 0.0
    for ch in str(s):
        w += 0.3 if ch in 'il.,:;|!\'' else 0.62 if ch.isupper() or ch in 'mw%' else 0.55 if ch.isdigit() else 0.52
    return w * size


class Svg:
    def __init__(self, w, h, t, title, subtitle=''):
        self.w, self.h, self.t = w, h, t
        self.out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}" '
                    f'font-family="{FONT}" role="img" aria-label="{esc(title)}">',
                    f'<title>{esc(title)}</title>',
                    f'<rect x="0.5" y="0.5" width="{w - 1}" height="{h - 1}" rx="10" fill="{t["surface"]}" '
                    f'stroke="{t["ring"]}"/>',
                    self.label(24, 34, title, 16, t['ink'], weight=600)]
        if subtitle:
            self.out.append(self.label(24, 54, subtitle, 12, t['ink2']))

    @staticmethod
    def label(x, y, s, size, fill, anchor='start', weight=400, extra=''):
        return (f'<text x="{x:.1f}" y="{y:.1f}" font-size="{size}" fill="{fill}" text-anchor="{anchor}" '
                f'font-weight="{weight}"{extra}>{esc(s)}</text>')

    def add(self, s):
        self.out.append(s)

    def legend(self, x, y, items):
        """items: [(colour, label)] in one row: a rounded swatch, then the label in secondary ink."""
        for col, name in items:
            self.add(f'<rect x="{x}" y="{y - 9}" width="12" height="12" rx="3" fill="{col}"/>')
            self.add(self.label(x + 17, y + 1, name, 12, self.t['ink2']))
            x += 17 + text_w(name, 12) + 18
        return x

    def save(self, name):
        os.makedirs(IMG, exist_ok=True)
        path = os.path.join(IMG, name)
        open(path, 'w', encoding='utf-8', newline='\n').write('\n'.join(self.out + ['</svg>']) + '\n')
        return path


def each_theme(draw, name):
    """draw(theme) -> Svg; saves name.svg and name-dark.svg."""
    paths = []
    for key, t in THEMES.items():
        svg = draw(t)
        paths.append(svg.save(f'{name}.svg' if key == 'light' else f'{name}-dark.svg'))
    return paths


# ------------------------------------------------------------------ verdict bars

def verdict_bars(name, title, subtitle, rows, label_w=None, width=760, legend=None):
    """rows: [(label, {'correct': n, 'partial': n, 'none': n, 'wrong': n})] -> 100% stacked bars.
    legend: [(key, label)] to name the verdicts differently, or show fewer (default: all four)."""
    legend = legend or VERDICTS
    bar_h, gap_y = 20, 10
    label_w = label_w or int(max(text_w(r[0], 13) for r in rows)) + 16
    top = 96 if subtitle else 76

    def draw(t):
        h = top + len(rows) * (bar_h + gap_y) + 34
        svg = Svg(width, h, t, title, subtitle)
        svg.legend(24, top - 22, [(t[k], n) for k, n in legend])
        x0, x1 = 24 + label_w, width - 92
        span = x1 - x0
        # gridlines at 25/50/75/100%, hairline, behind the bars
        for q in (0, 25, 50, 75, 100):
            gx = x0 + span * q / 100
            svg.add(f'<line x1="{gx:.1f}" y1="{top - 6}" x2="{gx:.1f}" y2="{top + len(rows) * (bar_h + gap_y) - gap_y + 6}" '
                    f'stroke="{t["grid"] if q else t["axis"]}" stroke-width="1"/>')
            svg.add(svg.label(gx, top + len(rows) * (bar_h + gap_y) + 12, f'{q}%', 11, t['ink2'], 'middle'))
        for i, (name_, c) in enumerate(rows):
            y = top + i * (bar_h + gap_y)
            total = sum(c.get(k, 0) for k, _ in VERDICTS)
            svg.add(svg.label(x0 - 12, y + bar_h / 2 + 4.5, name_, 13, t['ink'], 'end'))
            cid = f'c{i}'
            svg.add(f'<clipPath id="{cid}"><rect x="{x0}" y="{y}" width="{span}" height="{bar_h}" rx="4"/></clipPath>')
            svg.add(f'<g clip-path="url(#{cid})">')
            x = x0
            segs = [(k, c.get(k, 0)) for k, _ in VERDICTS if c.get(k, 0)]
            for j, (k, n) in enumerate(segs):
                w = span * n / total
                gap = 2 if j < len(segs) - 1 else 0     # a 2px surface gap between segments
                kname = dict(legend).get(k, k).lower()
                svg.add(f'<rect x="{x:.1f}" y="{y}" width="{max(w - gap, 0.5):.1f}" height="{bar_h}" fill="{t[k]}">'
                        f'<title>{esc(name_)}: {n} {kname} of {total}</title></rect>')
                if w - gap >= text_w(str(n), 11) + 10:
                    svg.add(svg.label(x + (w - gap) / 2, y + bar_h / 2 + 4, n, 11, t['on_' + k], 'middle', 600))
                x += w
            svg.add('</g>')
            pct = round(100 * c.get('correct', 0) / total) if total else 0
            svg.add(svg.label(x1 + 12, y + bar_h / 2 + 4.5, f'{pct}%', 13, t['ink'], weight=600))
            svg.add(svg.label(x1 + 48, y + bar_h / 2 + 4.5, f'of {total}', 11, t['ink2']))
        return svg

    return each_theme(draw, name)


# ------------------------------------------------------------------ correct over time

def history(name, title, subtitle, series, width=760, height=300):
    """series: [(label, [(date, percent)])] -> a line per series on one 0-100% axis."""
    dates = sorted({d for _, pts in series for d, _ in pts})

    def draw(t):
        svg = Svg(width, height, t, title, subtitle)
        cols = [t['s1'], t['s2']]
        svg.legend(24, 84, [(cols[i], s[0]) for i, s in enumerate(series)])
        x0, x1, y0, y1 = 64, width - 150, height - 44, 108
        for q in (0, 25, 50, 75, 100):
            gy = y0 - (y0 - y1) * q / 100
            svg.add(f'<line x1="{x0}" y1="{gy:.1f}" x2="{x1}" y2="{gy:.1f}" stroke="{t["grid"] if q else t["axis"]}"/>')
            svg.add(svg.label(x0 - 10, gy + 4, f'{q}%', 11, t['ink2'], 'end'))

        def px(d):
            return x0 + 20 + (x1 - x0 - 40) * (dates.index(d) / max(len(dates) - 1, 1))

        for d in dates:
            svg.add(svg.label(px(d), y0 + 20, d, 11, t['ink2'], 'middle'))
        ends = []
        for i, (lab, pts) in enumerate(series):
            pts = sorted(pts)
            xy = [(px(d), y0 - (y0 - y1) * v / 100) for d, v in pts]
            svg.add(f'<polyline points="{" ".join(f"{x:.1f},{y:.1f}" for x, y in xy)}" fill="none" '
                    f'stroke="{cols[i]}" stroke-width="2" stroke-linejoin="round" stroke-linecap="round"/>')
            for (x, y), (d, v) in zip(xy, pts):
                svg.add(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="5" fill="{cols[i]}" stroke="{t["surface"]}" stroke-width="2">'
                        f'<title>{esc(lab)}, {d}: {v:.0f}% correct</title></circle>')
            ends.append([xy[-1][1], f'{lab} {pts[-1][1]:.0f}%', xy[-1][0]])
        # end labels, pushed apart if they'd collide
        ends.sort()
        for k in range(1, len(ends)):
            ends[k][0] = max(ends[k][0], ends[k - 1][0] + 16)
        for y, s, x in ends:
            svg.add(svg.label(x + 12, y + 4, s, 12, t['ink'], weight=600))
        return svg

    return each_theme(draw, name)


# ------------------------------------------------------------------ how much it covers, over time

def growth(name, title, subtitle, series, width=760, height=340):
    """series: [(label, [(date, height 0-100, count)])] -> a line per series, the days spaced as they
    fell, with each line's count where it starts and where it ends. No scale up the side: a height is
    a share of that line's own count, and "100%" would read as finished."""
    day = datetime.date.fromisoformat
    days = sorted({day(d) for _, pts in series for d, _, _ in pts})
    first, span = days[0], max((days[-1] - days[0]).days, 1)
    step = next((s for s in (7, 14, 28, 56, 91, 182) if span / s <= 7), 364)
    months = 'Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec'.split()

    def draw(t):
        svg = Svg(width, height, t, title, subtitle)
        cols = [t['s1'], t['s2'], t['s3'], t['s4']]
        svg.legend(24, 84, [(cols[i], s[0]) for i, s in enumerate(series)])
        x0, x1, y0, y1 = 24, width - 176, height - 44, 116

        def px(d):
            return x0 + 62 + (x1 - x0 - 70) * (day(d) - first).days / span

        def py(v):
            return y0 - (y0 - y1) * v / 100

        svg.add(f'<line x1="{x0}" y1="{y0}" x2="{x1}" y2="{y0}" stroke="{t["axis"]}"/>')
        for k in range(0, span + 1, step):
            d = first + datetime.timedelta(days=k)
            svg.add(svg.label(px(d.isoformat()), y0 + 20, f'{d.day} {months[d.month - 1]}', 11, t['ink2'], 'middle'))
        ends = []
        for i, (lab, pts) in enumerate(series):
            pts = sorted(pts)
            svg.add(f'<polyline points="{" ".join(f"{px(d):.1f},{py(v):.1f}" for d, v, _ in pts)}" fill="none" '
                    f'stroke="{cols[i]}" stroke-width="2" stroke-linejoin="round" stroke-linecap="round"/>')
            ends.append((py(pts[-1][1]), i, f'{lab} {pts[-1][2]}', px(pts[-1][0])))
        for i, (lab, pts) in enumerate(series):
            pts = sorted(pts)
            for k, (d, v, n) in enumerate(pts):   # (a dot at either end; the days between only have a tooltip)
                look = (f'r="4" fill="{cols[i]}" stroke="{t["surface"]}" stroke-width="2"' if k in (0, len(pts) - 1)
                        else 'r="7" fill="transparent"')
                svg.add(f'<circle cx="{px(d):.1f}" cy="{py(v):.1f}" {look}><title>{esc(lab)}, {d}: {n}</title></circle>')
            svg.add(svg.label(px(pts[0][0]) - 9, py(pts[0][1]) + 4, pts[0][2], 11, t['ink2'], 'end'))
        # the lines end close together: their labels one under the other, each on a thin leader
        ends.sort()
        y = ends[0][0] - 9 * (len(ends) - 1) if ends else 0
        for ey, i, s, ex in ends:
            y = max(y, ey - 27)
            svg.add(f'<polyline points="{ex + 7:.1f},{ey:.1f} {ex + 14:.1f},{ey:.1f} {x1 + 14},{y:.1f} {x1 + 20},{y:.1f}" '
                    f'fill="none" stroke="{t["axis"]}"/>')
            svg.add(f'<circle cx="{x1 + 27}" cy="{y:.1f}" r="4" fill="{cols[i]}"/>')
            svg.add(svg.label(x1 + 37, y + 4, s, 12, t['ink'], weight=600))
            y += 18
        return svg

    return each_theme(draw, name)


# ------------------------------------------------------------------ vocabulary heatmap

def heatmap(name, title, subtitle, rows, cols, width=760):
    """rows: [(label, [(hit, n), ...])] -> a grid of cells shaded by hit/n, with the share and counts."""
    cell_h, cell_gap = 40, 2
    label_w = int(max(text_w(r[0], 13) for r in rows)) + 20
    top = 100

    def draw(t):
        h = top + len(rows) * (cell_h + cell_gap) + 52
        svg = Svg(width, h, t, title, subtitle)
        x0 = 24 + label_w
        cw = (width - 24 - x0 - cell_gap * (len(cols) - 1)) / len(cols)
        for j, c in enumerate(cols):
            svg.add(svg.label(x0 + j * (cw + cell_gap) + cw / 2, top - 10, c, 12, t['ink2'], 'middle', 600))
        for i, (lab, cells) in enumerate(rows):
            y = top + i * (cell_h + cell_gap)
            svg.add(svg.label(x0 - 12, y + cell_h / 2 + 4.5, lab, 13, t['ink'], 'end'))
            for j, (hit, n) in enumerate(cells):
                x = x0 + j * (cw + cell_gap)
                f = hit / n if n else 0
                step = min(int(f * len(t['seq'])), len(t['seq']) - 1)
                fill = t['seq'][step]
                light_cell = (step <= 2) if t is THEMES['light'] else (step >= 5)
                ink = '#0b0b0b' if light_cell else '#ffffff'
                svg.add(f'<rect x="{x:.1f}" y="{y}" width="{cw:.1f}" height="{cell_h}" rx="4" fill="{fill}">'
                        f'<title>{esc(lab)}, {cols[j]}: {hit} of {n}</title></rect>')
                svg.add(svg.label(x + cw / 2, y + 18, f'{round(100 * f)}%', 13, ink, 'middle', 600))
                svg.add(svg.label(x + cw / 2, y + 32, f'{hit}/{n}', 10, ink, 'middle'))
        # the scale
        ly = top + len(rows) * (cell_h + cell_gap) + 22
        svg.add(svg.label(x0, ly + 4, '0%', 11, t['ink2'], 'end'))
        for k, col in enumerate(t['seq']):
            svg.add(f'<rect x="{x0 + 8 + k * 30}" y="{ly - 7}" width="28" height="12" rx="2" fill="{col}"/>')
        svg.add(svg.label(x0 + 8 + len(t['seq']) * 30 + 4, ly + 4, '100% of the level\'s words', 11, t['ink2']))
        return svg

    return each_theme(draw, name)


# ------------------------------------------------------------------ the skeleton

def read_bones():
    """(names, parents) from src/character/skeleton.c's HUMANOID table, in BoneId order."""
    src = open(os.path.join(ROOT, 'src', 'character', 'skeleton.c'), encoding='utf-8').read()
    ids = re.findall(r'\[(BONE_\w+)\]\s*=\s*\{\s*"([^"]+)",\s*(-1|BONE_\w+)\s*\}', src)
    order = [i for i, _, _ in ids]
    return [n for _, n, _ in ids], [-1 if p == '-1' else order.index(p) for _, _, p in ids]


def read_chr(path):
    """bind positions of the bones and the body's triangles (model space) from a .chr file."""
    b = open(path, 'rb').read()
    assert b[:5] == b'BTCHR', path
    off = 6 + 4
    nb, = struct.unpack_from('<I', b, off); off += 4
    bones = [struct.unpack_from('<3f', b, off + 12 * i) for i in range(nb)]; off += 12 * nb
    nv, = struct.unpack_from('<I', b, off); off += 4
    pos = [struct.unpack_from('<3f', b, off + 12 * i) for i in range(nv)]
    return bones, pos


def silhouette(pos, scale, ox, oy, cell=2.0):
    """The body seen from the front, as runs of filled cells: rasterise every triangle (x, y)."""
    rows = {}
    for k in range(0, len(pos) - 2, 3):
        tri = [(ox + p[0] * scale, oy - p[1] * scale) for p in pos[k:k + 3]]
        ys = [p[1] for p in tri]
        for gy in range(int(min(ys) // cell), int(max(ys) // cell) + 1):
            yc = (gy + 0.5) * cell
            xs = []
            for a in range(3):
                (xa, ya), (xb, yb) = tri[a], tri[(a + 1) % 3]
                if (ya <= yc < yb) or (yb <= yc < ya):
                    xs.append(xa + (yc - ya) * (xb - xa) / (yb - ya))
            if len(xs) == 2:
                lo, hi = sorted(xs)
                spans = rows.setdefault(gy, [])
                spans.append((int(lo // cell), int(hi // cell)))
    out = []
    for gy, spans in rows.items():
        spans.sort()
        merged = []
        for lo, hi in spans:
            if merged and lo <= merged[-1][1] + 1:
                merged[-1][1] = max(merged[-1][1], hi)
            else:
                merged.append([lo, hi])
        out += [(lo * cell, gy * cell, (hi - lo + 1) * cell, cell) for lo, hi in merged]
    return out


def skeleton(name='skeleton', chr_name='you'):
    names, parents = read_bones()
    bones, pos = read_chr(os.path.join(ROOT, 'data', 'characters', f'{chr_name}.chr'))
    width, height = 760, 596
    fig_h = 440
    top_y = max(p[1] for p in pos)
    scale = fig_h / top_y
    ox, oy = width / 2, 90 + fig_h
    runs = silhouette(pos, scale, ox, oy, cell=1.0)
    pts = [(ox + b[0] * scale, oy - b[1] * scale) for b in bones]

    def draw(t):
        svg = Svg(width, height, t, 'The skeleton bonneteer animates',
                  f'{len(names)} bones, front view, on one of the viewer\'s characters. Your mesh skins to these.')
        path = ''.join(f'M{x:.0f} {y:.0f}h{w:.0f}v{h:.0f}h{-w:.0f}z' for x, y, w, h in runs)
        svg.add(f'<path d="{path}" fill="{t["body"]}"/>')
        for i, p in enumerate(parents):
            if p >= 0:
                (xa, ya), (xb, yb) = pts[p], pts[i]
                svg.add(f'<line x1="{xa:.1f}" y1="{ya:.1f}" x2="{xb:.1f}" y2="{yb:.1f}" stroke="{t["bone"]}" '
                        f'stroke-width="2.5" stroke-linecap="round"/>')
        # labels: the character's right side (screen left) and the spine on the left, its left side
        # and the head on the right; pushed apart vertically, joined to the joint by a hairline
        left, right = [], []
        for i, n in enumerate(names):
            (right if n.endswith('.L') or n in ('neck', 'head') else left).append([pts[i][1], i])
        for side, items, lx, anchor in ((0, left, 150, 'end'), (1, right, width - 150, 'start')):
            items.sort()
            for k in range(1, len(items)):
                items[k][0] = max(items[k][0], items[k - 1][0] + 17)
            for y, i in items:
                x, jy = pts[i]
                svg.add(f'<polyline points="{x:.1f},{jy:.1f} {lx + (6 if side == 0 else -6):.1f},{y:.1f} '
                        f'{lx + (2 if side == 0 else -2):.1f},{y:.1f}" fill="none" stroke="{t["axis"]}" stroke-width="1"/>')
                svg.add(svg.label(lx + (-2 if side == 0 else 2), y + 4, names[i], 12, t['ink'], anchor))
        for i, (x, y) in enumerate(pts):
            r = 5 if parents[i] >= 0 else 6
            svg.add(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{r}" fill="{t["joint"]}" stroke="{t["surface"]}" stroke-width="2">'
                    f'<title>{esc(names[i])}{" (parent: " + esc(names[parents[i]]) + ")" if parents[i] >= 0 else ""}</title></circle>')
        svg.add(svg.label(width / 2, height - 14, '.L / .R are the character\'s own left and right: facing you, .L is on your right',
                          11, t['ink2'], 'middle'))
        return svg

    return each_theme(draw, name)


# ------------------------------------------------------------------ vocabulary (static data)

def vocabulary():
    path = os.path.join(ROOT, 'tests', 'coverage', 'vocabulary.txt')
    when, rows = '?', []
    for line in open(path, encoding='utf-8'):
        m = re.match(r'#\s*snapshot (\S+)', line)
        if m:
            when = m.group(1)
        if line.startswith('#') or not line.strip():
            continue
        parts = [p.strip() for p in line.split('|')]
        cells = [tuple(int(x) for x in p.split('/')) for p in parts[1:]]
        cells.append((sum(c[0] for c in cells), sum(c[1] for c in cells)))
        rows.append((parts[0], cells))
    return heatmap('vocabulary', 'Oxford 5000 words the parser acts on, by CEFR level',
                   f'A1 is the easiest English. Snapshot from {when}.', rows, ['A1', 'A2', 'B1', 'B2', 'C1', 'All'])


if __name__ == '__main__':
    for p in skeleton() + vocabulary():
        print('wrote', os.path.relpath(p, ROOT))
