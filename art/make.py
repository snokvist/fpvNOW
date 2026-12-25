#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""fpvNOW's artwork: the icon, the README's logo and the pictures for a Steam library, in the menu's own colours.

    art/make.py          writes art/*.svg, art/*.png, docs/images/logo.svg
"""
import math, os
import cairo, gi
gi.require_version("Rsvg", "2.0")
from gi.repository import Rsvg

HERE = os.path.dirname(os.path.abspath(__file__))
MINT, WHITE, DARK, DEEP = "#3ddcb4", "#f4f6f8", "#1d2128", "#0e1013"  # (src/painter.h, skin)


def words(parts, size, x, y, spacing=0):
    """Text as outlines (no font is needed to show it): [(text, colour)] from x on the baseline y. Its SVG and where it ends."""
    c = cairo.Context(cairo.SVGSurface(None, 10, 10))
    c.set_font_size(size)
    out = []
    for text, colour in parts:
        c.select_font_face("Ubuntu Sans", cairo.FontSlant.NORMAL, cairo.FontWeight.BOLD)
        d = []
        for ch in text:
            c.new_path(); c.move_to(x, y); c.text_path(ch)
            for kind, p in c.copy_path():
                d.append("MLCZ"[kind] + " ".join(f"{v:.1f}" for v in p))
            x += c.text_extents(ch).x_advance + spacing
        out.append(f'<path fill="{colour}" d="{"".join(d)}"/>')
    return "".join(out), x - spacing


def mark(plate=True):
    """The icon, 512 x 512: a quadcopter from above, with a play button for its body."""
    s = ""
    if plate:
        s += f'<rect width="512" height="512" rx="112" fill="url(#plate)"/><rect x="3" y="3" width="506" height="506" rx="109" fill="none" stroke="#fff" stroke-opacity=".10" stroke-width="6"/>'
    s += f'<path d="M150 150 362 362M362 150 150 362" stroke="{WHITE}" stroke-width="30" stroke-linecap="round"/>'
    for x in (140, 372):
        for y in (140, 372):
            s += f'<circle cx="{x}" cy="{y}" r="60" fill="{DEEP}" stroke="{MINT}" stroke-width="22"/><circle cx="{x}" cy="{y}" r="12" fill="{WHITE}"/>'
    s += f'<circle cx="256" cy="256" r="72" fill="{WHITE}"/><path d="M236 217v78a7 7 0 0 0 11 6l59-39a7 7 0 0 0 0-12l-59-39a7 7 0 0 0-11 6z" fill="{DEEP}"/>'
    return s


DEFS = f'<defs><linearGradient id="plate" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#2a303a"/><stop offset="1" stop-color="{DEEP}"/></linearGradient>' \
       f'<linearGradient id="sky" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#0c0f14"/><stop offset=".62" stop-color="#122a2f"/><stop offset="1" stop-color="#1c6a5e"/></linearGradient>' \
       f'<linearGradient id="ground" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#12201f"/><stop offset="1" stop-color="#090b0d"/></linearGradient></defs>'


def svg(w, h, body):
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}">{DEFS}{body}</svg>\n'


def scene(w, h, horizon):
    """Dusk over a grid of fields, seen from the air."""
    s = f'<rect width="{w}" height="{horizon}" fill="url(#sky)"/>'
    for k, (amp, col) in enumerate(((.20, "#153239"), (.12, "#10252a"), (.06, "#0d1b1e"))):  # hills
        pts = [f"{x:.0f},{horizon - h * amp * (.45 + .32 * math.sin(x / w * (5 + 3 * k) + 1.7 * k) + .23 * math.sin(x / w * (13 + 5 * k) + k)):.0f}" for x in range(0, w + 41, 40)]
        s += f'<polygon fill="{col}" points="0,{horizon} {" ".join(pts)} {w + 40},{horizon}"/>'
    s += f'<rect y="{horizon}" width="{w}" height="{h - horizon}" fill="url(#ground)"/><g stroke="{MINT}" stroke-opacity=".28" stroke-width="{max(2, w // 700)}">'
    for k in range(-16, 17):
        s += f'<path d="M{w / 2 + k * w * .035:.0f} {horizon}L{w / 2 + k * w * .28:.0f} {h}"/>'
    for k in range(1, 12):
        y = horizon + (h - horizon) * 1.25 / k ** 1.5
        s += f'<path d="M0 {y:.0f}H{w}"/>' if y < h else ""
    return s + "</g>"


def placed(body, x, y, scale):
    return f'<g transform="translate({x:.1f} {y:.1f}) scale({scale:.4f})">{body}</g>'


def name(cx, baseline, size):
    parts = [("fpv", WHITE), ("NOW", MINT)]
    _, end = words(parts, size, 0, 0)
    return words(parts, size, cx - end / 2, baseline)[0]


def png(text, path, w, h):
    s = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, h)
    box = Rsvg.Rectangle(); box.x = box.y = 0; box.width, box.height = w, h
    Rsvg.Handle.new_from_data(text.encode()).render_document(cairo.Context(s), box)
    s.write_to_png(path)


def main():
    out = lambda f: os.path.join(HERE, f)
    icon = svg(512, 512, mark())
    open(out("fpvnow.svg"), "w").write(icon)
    png(icon, out("fpvnow.png"), 256, 256)

    text, end = words([("fpv", WHITE), ("NOW", MINT)], 190, 330, 217)
    w = int(end + 60)
    logo = svg(w, 300, f'<rect width="{w}" height="300" rx="56" fill="url(#plate)"/>' + placed(mark(False), 52, 32, .461) + text)
    open(os.path.join(HERE, "..", "docs", "images", "logo.svg"), "w").write(logo)

    # Steam's library: the upright cover, the wide one, the page's background and the name over it
    png(svg(600, 900, scene(600, 900, 610) + placed(mark(), 140, 190, .625) + name(300, 640, 110)), out("steam-cover.png"), 600, 900)
    png(svg(920, 430, scene(920, 430, 300) + placed(mark(), 80, 105, .43) + words([("fpv", WHITE), ("NOW", MINT)], 122, 340, 257)[0]), out("steam-wide.png"), 920, 430)
    png(svg(1920, 620, scene(1920, 620, 400)), out("steam-hero.png"), 1920, 620)
    text, end = words([("fpv", WHITE), ("NOW", MINT)], 190, 280, 207)
    png(svg(int(end + 20), 260, placed(mark(), 2, 2, .5) + text), out("steam-logo.png"), int(end + 20), 260)


main()
