#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Draws the fpvNOW logo, the app icon and the Steam pictures into this folder (logo.svg into ../docs/images/, and the menu's
prop and paint strokes, as outlines, into ../src/propwash_art.h, if those exist).
Needs numpy, scipy, shapely, pycairo, PIL and gi with Rsvg 2.0; every letter is a brush stroke defined below, no font is used."""
import io
from pathlib import Path

import cairo
import gi
import numpy as np
from PIL import Image
from scipy.interpolate import PchipInterpolator
from shapely import affinity
from shapely.geometry import MultiPolygon, Polygon, box
from shapely.ops import unary_union

gi.require_version("Rsvg", "2.0")
from gi.repository import Rsvg  # noqa: E402

HERE = Path(__file__).resolve().parent
INK, ORANGE, WHITE = "#0b0b0c", "#ff5a1f", "#ffffff"
TAU = 2 * np.pi


# ---- lines and strokes

def catmull(points, n=40):
    """Centripetal Catmull-Rom curve through the points."""
    p = np.asarray(points, float)
    p = np.vstack([2 * p[0] - p[1], p, 2 * p[-1] - p[-2]])
    out = []
    for p0, p1, p2, p3 in zip(p, p[1:], p[2:], p[3:]):
        gap = [max(np.hypot(*(b - a)) ** .5, 1e-6) for a, b in ((p0, p1), (p1, p2), (p2, p3))]
        t0, t1 = 0, gap[0]
        t2 = t1 + gap[1]
        t3 = t2 + gap[2]
        t = np.linspace(t1, t2, n, endpoint=False)[:, None]
        a1 = ((t1 - t) * p0 + (t - t0) * p1) / (t1 - t0)
        a2 = ((t2 - t) * p1 + (t - t1) * p2) / (t2 - t1)
        a3 = ((t3 - t) * p2 + (t - t2) * p3) / (t3 - t2)
        b1 = ((t2 - t) * a1 + (t - t0) * a2) / (t2 - t0)
        b2 = ((t3 - t) * a2 + (t - t1) * a3) / (t3 - t1)
        out.append(((t2 - t) * b1 + (t - t1) * b2) / (t2 - t1))
    return np.vstack(out + [p[-2:-1]])


def normals(p):
    t = np.gradient(p, axis=0)
    t /= np.maximum(np.hypot(*t.T), 1e-9)[:, None]
    return t, np.c_[-t[:, 1], t[:, 0]]


def ribbon(centre, half):
    n = normals(centre)[1] * np.asarray(half)[:, None]
    return Polygon(np.vstack([centre + n, (centre - n)[::-1]])).buffer(0)


def profile(knots, x):
    k = np.asarray(knots, float)
    if k.ndim == 1:
        k = np.c_[np.linspace(0, 1, len(k)), k]
    return PchipInterpolator(k[:, 0], k[:, 1])(x)


def parts(g):
    if g.geom_type == "Polygon":
        return [] if g.is_empty else [g]
    return [p for q in getattr(g, "geoms", []) for p in parts(q)]


def bold(g, gap, hair, area):
    """Close every gap and drop every hair that would be lost at the size the logo is used at."""
    frame = box(*g.buffer(50).bounds)
    for size in gap, hair:      # black grown over the gaps, then white over the hairs; what stays keeps its pointed tip
        kept = frame.difference(g).buffer(-size / 2, join_style=2).buffer(size / 2, join_style=2, mitre_limit=3)
        g = frame.difference(g).intersection(kept.buffer(size * 1.6))
    return MultiPolygon([Polygon(p.exterior, [h for h in p.interiors if Polygon(h).area > area / 2])
                         for p in parts(g) if p.area > area])


class Brush:
    """One dry-brush stroke: torn into a few long fangs at both ends, with slits running on from the notches.

    tear: how far the start and the end are torn; fangs: how many each; slits: extra ones in the body."""

    def __init__(self, points, width, seed, tear, fangs=(3, 3), slits=1, bow=0, slit=3.2, notch=3.2):
        r = np.random.default_rng(seed)
        p = np.asarray(points, float)
        if len(p) == 2:
            d = p[1] - p[0]
            p = np.array([p[0], (p[0] + p[1]) / 2 + np.array([-d[1], d[0]]) * bow, p[1]])
        p = catmull(p)
        s = np.r_[0, np.cumsum(np.hypot(*np.diff(p, axis=0).T))]
        self.length = s[-1]
        self.s = np.linspace(0, s[-1], max(int(s[-1] / 2.5), 8))
        self.p = np.c_[np.interp(self.s, s, p[:, 0]), np.interp(self.s, s, p[:, 1])]
        self.w = profile(width, self.s / self.length)
        self.t, self.n = normals(self.p)
        self.wave = r.uniform(0, 6, 2), r.uniform(.4, 1.0)
        start, start_notches = self._end(r, fangs[0], tear[0], self.w[0], notch)
        end, end_notches = self._end(r, fangs[1], tear[1], self.w[-1], notch)
        x = np.linspace(0, 1, max(int(self.length / 5), 12))
        side = lambda u, a, b: [self.at(u, v) for v in a + (b - a) * x]  # noqa: E731
        total = self.length
        ring = (side(-1, -start[0][1], total + end[0][1]) + self._contour(end, lambda h: total + h)
                + side(1, -start[-1][1], total + end[-1][1])[::-1] + self._contour(start, lambda h: -h)[::-1])
        cuts = []
        for u, h in end_notches:
            cuts.append(self.lens(u, total + h - tear[1] * r.uniform(.5, 1.3), total + h + 6, slit * r.uniform(.9, 1.3), .96))
        for u, h in start_notches:
            cuts.append(self.lens(u, -h - 6, -h + tear[0] * r.uniform(.5, 1.3), slit * r.uniform(.9, 1.3), .04))
        for _ in range(slits):
            u, n = r.uniform(-.6, .6), r.uniform(.2, .34) * total
            a = total - tear[1] * r.uniform(.5, 1.2) - n if r.random() < .6 else tear[0] * r.uniform(.5, 1.2)
            cuts.append(self.lens(u, a, a + n, slit * r.uniform(.9, 1.3)))
        self.shape = Polygon(ring).buffer(0).difference(unary_union(cuts))

    @staticmethod
    def _end(r, count, tear, width, notch):
        """The torn edge as (place across the stroke, length beyond its end), and its notches."""
        edges = np.sort(np.r_[-1, np.linspace(-1, 1, count + 1)[1:-1] + r.uniform(-.45, .45, count - 1) / count, 1])
        du = 2 * notch / width
        line, notches = [(-1, -tear * r.uniform(.1, .6))], []
        for i, (a, b) in enumerate(zip(edges, edges[1:])):
            line.append((a + (b - a) * r.uniform(.25, .75), tear * (r.random() ** 1.5 * .85 + .2)))
            if i < count - 1:
                depth = -tear * (.15 + r.random() * .75)
                line += [(b - du, depth), (b + du, depth)]
                notches.append((b, depth))
        return line + [(1, -tear * r.uniform(.1, .6))], notches

    def _contour(self, line, place):
        out = []
        for (u0, h0), (u1, h1) in zip(line, line[1:]):
            for x in np.arange(24) / 24:    # the flanks of a fang are slightly hollow
                h = h0 + (h1 - h0) * (x ** 1.35 if h1 > h0 else 1 - (1 - x) ** 1.35)
                out.append(self.at(u0 + (u1 - u0) * x, place(h)))
        return out

    def at(self, u, s):
        """Point at u (-1..1 across the stroke) and s along it; s may run past the ends."""
        inside = np.clip(s, 0, self.length)
        i = np.interp(inside, self.s, np.arange(len(self.s)))
        j = int(min(i, len(self.s) - 2))
        p, n, t, w = (q[j] * (1 - i + j) + q[j + 1] * (i - j) for q in (self.p, self.n, self.t, self.w))
        phase, freq = self.wave
        return p + n * (u * w / 2 + 1.1 * np.sin(s / self.length * TAU * freq + phase[0] + u)) + t * (s - inside)

    def lens(self, u, a, b, half, peak=.5):
        """A thin sliver along the stroke, from a to b."""
        x = np.linspace(0, 1, max(int((b - a) / 2), 26))
        k = np.where(x < peak, x / peak, (1 - x) / (1 - peak)) ** .75
        return ribbon(np.array([self.at(u, a + (b - a) * v) for v in x]), half * np.maximum(k, .03))

    def light(self, u, a, b, half=3.3):
        return self.lens(u, a * self.length, b * self.length, half, .35)


def die_cut(g, width, close=16, limit=2.4):
    """The white edge of a sticker around g, its holes filled."""
    solid = lambda q: unary_union([Polygon(p.exterior) for p in parts(q)])  # noqa: E731
    g = solid(g.buffer(close).buffer(-close)).simplify(1.2)
    g = g.buffer(width + 14, join_style=2, mitre_limit=limit).buffer(-14, join_style=2, mitre_limit=2)
    return solid(g)


# ---- the prop

def prop(place, radius, width, seeds, turn, tear=(16, 120), fangs=(3, 4), slits=2, hub=.2, gap=6, rib=3.2, chord=1, sweep=1.99, **brush):
    """Tri-blade prop in a ring of three strokes that fade out behind the blades.

    place(angle, distance) gives a point. Returns ring and hub, blades, whole outline."""
    tips = [turn + i * TAU / 3 for i in range(3)]
    ring = unary_union([Brush([place(a, radius * (1 + .05 * j / 15)) for j, a in enumerate(np.linspace(t + .11, t - sweep, 16))],
                              width, seed, tear, fangs, slits, **brush).shape for t, seed in zip(tips, seeds)])
    x = np.linspace(0, 1, 161)
    k = radius / 128
    lead = chord * k * profile([[0, 7], [.12, 9], [.36, 36], [.6, 40], [.88, 27], [.97, 16], [1, 8]], x)
    trail = chord * k * profile([[0, 7], [.12, 8], [.36, 13], [.6, 16], [.88, 18], [.97, 15], [1, 8]], x)
    blades, ribs = [], []
    for t in tips:
        c = np.array([place(t - .62 * (1 - v) ** 1.8, k * 12 + v * radius * 1.015) for v in x])
        n = normals(c)[1]
        blades.append(Polygon(np.vstack([c - n * lead[:, None], (c + n * trail[:, None])[::-1]])).buffer(0))
        ribs.append(ribbon((c - n * (lead * .35)[:, None])[38:141], rib * np.sin(np.linspace(.05, 3, 103))))
    blades, ribs = unary_union(blades), unary_union(ribs)
    disc = Polygon([place(a, radius * hub) for a in np.linspace(0, TAU, 121)])
    nut = Polygon([place(a, radius * hub * .4) for a in np.linspace(0, TAU, 7)])
    whole = unary_union([ring, blades, disc])
    ring = ring.difference(blades.buffer(gap)).difference(disc.buffer(gap)).union(disc.difference(nut))
    return ring, blades.difference(disc.buffer(gap * .75)).difference(ribs), whole


# ---- the lettering

SLANT, RISE = .27, .085


def slanted(x, y):
    return x + SLANT * (600 - y), y - RISE * x


# letter -> strokes: points, width along the stroke, seed, tear and the rest of Brush
LETTERS = {
    "F": [([(196, 292), (202, 92)], [58, 70, 64], 21, (36, 6), dict(fangs=(3, 2), slits=0)),
          ([(104, 88), (230, 76), (366, 73)], [[0, 48], [.35, 70], [1, 46]], 22, (76, 34), dict(slits=1)),
          ([(200, 186), (262, 180), (326, 178)], [58, 56, 44], 23, (0, 40), dict(fangs=(2, 3), slits=0))],
    "P": [([(414, 300), (420, 110)], [54, 68, 62], 24, (40, 6), dict(fangs=(3, 2), slits=0)),
          ([(384, 90), (488, 72), (562, 122), (518, 188), (416, 208)], [[0, 54], [.35, 70], [.62, 74], [1, 38]], 25, (22, 30),
           dict(fangs=(2, 3), slits=1))],
    "V": [([(618, 44), (688, 280)], [[0, 74], [.4, 88], [1, 58]], 29, (44, 10), dict(fangs=(3, 2), slits=1)),
          ([(678, 288), (842, 16)], [[0, 42], [.5, 58], [1, 40]], 27, (6, 80), dict(fangs=(2, 3), bow=.03, slits=0))],
    "N": [([(98, 640), (108, 290)], [66, 62, 56], 3, (52, 10), dict(bow=.02)),
          ([(58, 268), (282, 616)], [[0, 64], [.3, 98], [1, 88]], 6, (54, 22), dict(bow=-.02, slits=1)),
          ([(300, 634), (306, 262)], [66, 68, 56], 8, (12, 60), dict(fangs=(2, 3), bow=.02, slits=1))],
    "W": [([(674, 290), (736, 624)], [[0, 84], [.4, 100], [1, 78]], 11, (40, 14), dict(bow=.012, slits=1)),
          ([(734, 622), (858, 330)], [44, 52, 40], 12, (8, 24), dict(fangs=(2, 2), slits=0)),
          ([(832, 300), (882, 646)], [[0, 70], [.4, 86], [1, 74]], 17, (44, 18), dict(bow=.01, slits=0)),
          ([(876, 648), (990, 190)], [[0, 56], [.45, 72], [.8, 62], [1, 44]], 14, (10, 90), dict(fangs=(2, 3), bow=.03, slits=1))],
}
O_CENTRE, O_RADIUS = (522, 460), 118
# orange light on the strokes: letter, stroke, place across, from, to
LIGHTS = [("N", 0, -.5, .2, .8), ("N", 2, .45, .2, .7), ("W", 0, -.5, .2, .8), ("W", 3, .45, .12, .66),
          ("F", 1, .5, .35, .9), ("P", 1, .5, .4, .85), ("V", 0, -.4, .2, .8)]


def logo():
    strokes = {k: [Brush([slanted(*q) for q in p], w, seed, tear, **more) for p, w, seed, tear, more in v] for k, v in LETTERS.items()}
    shapes = {k: unary_union([b.shape for b in v]) for k, v in strokes.items()}

    def place(a, d):
        return slanted(O_CENTRE[0] + d * np.cos(a), O_CENTRE[1] + d * 1.08 * np.sin(a))
    ring, blades, whole = prop(place, O_RADIUS, [[0, 68], [.3, 78], [.75, 60], [1, 32]], (40, 51, 62), -.55, tear=(14, 100), notch=2)
    order = ["F", "P", "V", "N", "W"]
    for i, k in enumerate(order):       # each letter keeps clear of those in front of it
        for front in [shapes[j] for j in order[i + 1:]] + [whole]:
            shapes[k] = shapes[k].difference(front.buffer(9))
    black = bold(unary_union([*shapes.values(), ring]), 4.4, 3.6, 220)
    lights = unary_union([strokes[k][i].light(u, a, b) for k, i, u, a, b in LIGHTS]).intersection(black.buffer(-3))
    orange = bold(unary_union([lights, blades]), 1, 1.2, 40)
    return [(die_cut(black.union(orange), 13), WHITE), (black, INK), (orange, ORANGE)]


def icon():
    ring, blades, _ = prop(lambda a, d: (d * np.cos(a) - .1 * d * np.sin(a), d * 1.03 * np.sin(a)), 150,
                           [[0, 86], [.3, 92], [.75, 70], [1, 38]], (40, 51, 62), -.62, tear=(14, 84), fangs=(2, 2), slits=0, hub=.27, gap=10, rib=0, chord=1.12, slit=6, notch=6)
    black, orange = bold(ring, 6, 5, 80), bold(blades, 1, 1, 80)
    return [(die_cut(black.union(orange), 15, limit=2), WHITE), (black, INK), (orange, ORANGE)]


def backdrop(w, h, centre, radius, turn, width=.5):
    """Orange ground with the prop, huge and cropped, in black."""
    ring, blades, _ = prop(lambda a, d: (centre[0] + d * np.cos(a), centre[1] + d * np.sin(a)), radius,
                           np.array([[0, .86], [.3, 1], [.75, .72], [1, .3]]) * [1, radius * width], (60, 61, 62), turn,
                           sweep=1.84, tear=(radius * .06, radius * .45), fangs=(5, 5), slits=4, hub=.17, gap=radius * .04, rib=radius * .02,
                           slit=radius * .011, notch=radius * .0095)
    frame = box(0, 0, w, h)
    return [(frame, ORANGE), (bold(ring.union(blades), 3, 3, 60).intersection(frame), INK)]


# ---- the app's menu (src/propwash.cpp)

PROP_BOX = 430          # the prop's square, its hub in the middle
STROKE_BOX = 1072, 240  # a tab's stroke (its row: 188 x 42 dp); what is right of STROKE_END is the torn end, never stretched
STROKE_END = 838


def menu_prop():
    """The prop taken apart: what stays still (the white edge, the torn ring), and what turns (the white round the blades, they, the hub)."""
    def at(a, d):
        return d * np.cos(a), d * np.sin(a)
    wash, seeds, turn = [[0, 86], [.3, 92], [.75, 70], [1, 38]], (40, 51, 62), -.62
    _, blades, _ = prop(at, 150, wash, seeds, turn, tear=(14, 84), fangs=(2, 2), slits=0, hub=.27, gap=10, rib=0, chord=1.12, slit=6, notch=6)
    ring = []   # (whole: without the room prop() leaves for its blades)
    for i, seed in enumerate(seeds):
        tip = turn + i * TAU / 3
        line = [at(a, 150 * (1 + .05 * j / 15)) for j, a in enumerate(np.linspace(tip + .11, tip - 1.99, 16))]
        ring.append(Brush(line, wash, seed, (14, 84), (2, 2), 0, slit=6, notch=6).shape)
    ring, blades = bold(unary_union(ring), 6, 5, 80), bold(blades, 1, 1, 80)
    hub = Polygon([at(a, 150 * .27) for a in np.linspace(0, TAU, 121)])
    nut = Polygon([at(a, 150 * .27 * .4) for a in np.linspace(0, TAU, 7)])
    room = unary_union([blades.buffer(10), hub.buffer(10)])
    edge = die_cut(ring.union(blades).union(hub), 15, limit=2)
    # (the blades rest 96 degrees on from the icon's: with the menu over its foot, the icon's look like a face)
    turned = lambda g: affinity.rotate(g, 96, origin=(0, 0))  # noqa: E731
    layers = {"Edge": edge, "Ring": ring, "Room": turned(room), "Blades": turned(blades), "Hub": turned(hub.difference(nut))}
    return {k: affinity.translate(g, PROP_BOX / 2, PROP_BOX / 2) for k, g in layers.items()}


def menu_strokes():
    """Three strokes for the chosen tab: each whole, and its torn end alone. (The seeds: ones whose tears stay right of STROKE_END, clear of the words.)"""
    out = []
    for points, width, seed, fangs, end in (
            ([(20, 128), (500, 112), (985, 120)], [[0, 206], [.3, 222], [.75, 214], [1, 176]], 5, (4, 5), 9),
            ([(24, 116), (480, 126), (975, 118)], [[0, 196], [.25, 218], [.7, 220], [1, 184]], 7, (3, 4), 14),
            ([(18, 122), (520, 124), (990, 116)], [[0, 212], [.35, 216], [.8, 206], [1, 168]], 24, (5, 4), 21)):
        whole = bold(Brush(points, width, seed, (20, 120), fangs, slits=0, slit=5, notch=5).shape, 3, 3, 200)
        wet = Brush([(862, 124), (960, 118), (1120, 120)], [[0, 200], [.2, 240], [1, 240]], end, (50, 1), (5, 2), slits=0, slit=5, notch=5).shape
        whole = whole.intersection(box(0, 0, *STROKE_BOX))
        out.append((whole, bold(whole.intersection(affinity.translate(wet, STROKE_END + 2 - wet.bounds[0])), 3, 3, 120)))
    return out


def menu_art():
    def words(g):  # (a path in lines of a source file)
        d, lines = path(g, .6), []
        while d:
            n = len(d) if len(d) <= 150 else max(d.rfind(c, 0, 150) for c in " MLCZ")
            lines.append(f'    "{d[:n]}"')
            d = d[n:]
        return "\n".join(lines)
    text = ("// SPDX-License-Identifier: GPL-2.0-only\n// Written by art/make.py: change it there. Outlines as an SVG's paths (M, L, C, Z; even-odd)\n"
            "#pragma once\n\nnamespace fpv::art {\n\n"
            f"constexpr float kPropBox = {PROP_BOX}, kStrokeW = {STROKE_BOX[0]}, kStrokeH = {STROKE_BOX[1]}, kStrokeEnd = {STROKE_END};\n\n")
    for name, g in menu_prop().items():
        text += f"constexpr const char *kProp{name} =\n{words(g)};\n"
    text += "\nstruct Stroke {\n  const char *whole, *end;\n};\nconstexpr Stroke kStrokes[] = {\n"
    for whole, end in menu_strokes():
        text += "    {\n" + words(whole) + ",\n" + words(end) + "},\n"
    return text + "};\n\n} // namespace fpv::art\n"


# ---- SVG

def fit(p, err):
    """Cubic Bezier curves along the points (Schneider's method)."""
    unit = lambda v: v / max(np.hypot(*v), 1e-9)  # noqa: E731

    def split(p, t1, t2):
        seg = np.hypot(*(p[-1] - p[0]))
        if len(p) == 2:
            return [(p[0] + t1 * seg / 3, p[1] + t2 * seg / 3, p[1])]
        u = np.r_[0, np.cumsum(np.hypot(*np.diff(p, axis=0).T))]
        u /= u[-1]
        for _ in range(4):
            v = 1 - u
            b = np.c_[v ** 3, 3 * u * v ** 2, 3 * u * u * v, u ** 3]
            a1, a2 = t1 * b[:, 1:2], t2 * b[:, 2:3]
            q = p - p[0] * (b[:, :1] + b[:, 1:2]) - p[-1] * (b[:, 2:3] + b[:, 3:])
            m = np.array([[(a1 * a1).sum(), (a1 * a2).sum()], [(a1 * a2).sum(), (a2 * a2).sum()]])
            k = np.linalg.solve(m, [(a1 * q).sum(), (a2 * q).sum()]) if abs(np.linalg.det(m)) > 1e-9 else np.zeros(2)
            if k.min() < seg * 1e-3 or k.max() > seg * 1.2:
                k = np.full(2, seg / 3)
            c = np.array([p[0], p[0] + t1 * k[0], p[-1] + t2 * k[1], p[-1]])
            off = b @ c - p
            e = (off ** 2).sum(1)
            worst = e.argmax()
            if e[worst] < err ** 2:
                return [tuple(c[1:])]
            if e[worst] > (err * 6) ** 2:
                break
            d1 = 3 * np.c_[v ** 2, 2 * u * v, u * u] @ np.diff(c, axis=0)
            d2 = 6 * np.c_[v, u] @ np.diff(c, 2, axis=0)
            den = (d1 ** 2).sum(1) + (off * d2).sum(1)
            u = np.clip(u - (off * d1).sum(1) / np.where(abs(den) > 1e-9, den, np.inf), 0, 1)
            u[0], u[-1] = 0, 1
            if (np.diff(u) < 0).any():
                break
        i = min(max(worst, 1), len(p) - 2)
        t = unit(p[i - 1] - p[i + 1])
        return split(p[:i + 1], t1, t) + split(p[i:], -t, t2)
    return split(p, unit(p[1] - p[0]), unit(p[-2] - p[-1]))


def path(g, err=.3):
    def number(v):
        v = f"{v:.1f}".removesuffix(".0")
        return "0" if v == "-0" else v

    def point(p):
        return number(p[0]) + " " + number(p[1])
    d = ""
    for ring in [r for p in parts(g) for r in (p.exterior, *p.interiors)]:
        c = np.asarray(ring.simplify(.04).coords)[:-1]
        if len(c) < 3:
            continue
        a, b = c - np.roll(c, 1, 0), np.roll(c, -1, 0) - c
        angle = abs(np.arctan2(a[:, 0] * b[:, 1] - a[:, 1] * b[:, 0], (a * b).sum(1)))
        corner = np.where((angle > .42) | ((angle > .2) & (np.maximum(np.hypot(*a.T), np.hypot(*b.T)) > 40)))[0]
        if not len(corner):
            corner = np.array([0])
        c = np.roll(c, -corner[0], 0)
        c = np.vstack([c, c[:1]])
        corner = np.r_[corner - corner[0], len(c) - 1]
        d += "M" + point(c[0])
        for i, j in zip(corner, corner[1:]):
            if j - i == 1:
                d += "L" + point(c[j])
            else:
                d += "".join("C" + " ".join(map(point, q)) for q in fit(c[i:j + 1], err))
        d += "Z"
    return d


def bounds(layers):
    return unary_union([g for g, _ in layers]).bounds


def moved(layers, k, dx, dy):
    return [(affinity.affine_transform(g, [k, 0, 0, k, dx, dy]), c) for g, c in layers]


def boxed(layers, w, h, x, y, width):
    """The layers scaled to a width and centred on x, y."""
    x0, y0, x1, y1 = bounds(layers)
    k = width / (x1 - x0)
    return svg(moved(layers, k, x - k * (x0 + x1) / 2, y - k * (y0 + y1) / 2), w, h)


def svg(layers, w, h):
    body = "".join(f'<path fill="{c}" d="{path(g)}"/>\n' for g, c in layers)
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" role="img" aria-label="fpvNOW" fill-rule="evenodd">\n'
            f"{body}</svg>\n")


def png(text, file, w, h):
    surface = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, h)
    area = Rsvg.Rectangle()
    area.x, area.y, area.width, area.height = 0, 0, w, h
    Rsvg.Handle.new_from_data(text.encode()).render_document(cairo.Context(surface), area)
    raw = io.BytesIO()
    surface.write_to_png(raw)
    image = Image.open(raw).convert("RGBA")
    if image.getextrema()[3][0] == 255:
        image = image.convert("RGB")
    image.save(HERE / file, optimize=True)


def main():
    letters = logo()
    x0, y0, x1, y1 = bounds(letters)
    pad = 12
    w, h = round(x1 - x0) + 2 * pad, round(y1 - y0) + 2 * pad
    text = svg(moved(letters, 1, pad - x0, pad - y0), w, h)
    images = HERE.parent / "docs" / "images"
    (images if images.is_dir() else HERE).joinpath("logo.svg").write_text(text)
    png(text, "steam-logo.png", 1000, round(1000 * h / w))

    source = HERE.parent / "src"
    if source.is_dir():
        (source / "propwash_art.h").write_text(menu_art())

    prop_o = icon()
    x0, y0, x1, y1 = bounds(prop_o)
    text = boxed(prop_o, 256, 256, 128, 128, 250 * min(1, (x1 - x0) / (y1 - y0)))
    (HERE / "fpvnow.svg").write_text(text)
    png(text, "fpvnow.png", 256, 256)

    def scene(file, w, h, ground, lettering=None):
        text = svg(ground, w, h)
        if lettering:
            text = text.replace("</svg>\n", boxed(letters, w, h, *lettering).split("\n", 1)[1])
        png(text, file, w, h)
    scene("steam-cover.png", 600, 900, backdrop(600, 900, (400, 700), 330, -.9), (300, 245, 524))
    scene("steam-wide.png", 920, 430, backdrop(920, 430, (850, 325), 270, -1.0), (293, 215, 478))
    scene("steam-hero.png", 1920, 620, backdrop(1920, 620, (1440, 350), 480, -.8))


if __name__ == "__main__":
    main()
