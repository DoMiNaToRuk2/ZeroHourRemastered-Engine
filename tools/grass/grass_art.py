"""0 Hour Remastered - ground cover ART (grass, flowers, weeds, shrubs, dry scrub, frozen tufts). Our own procedural art,
no third-party or Reforged images, no downloads. Deterministic (fixed seeds): the same files byte for byte on every run.

  <python with numpy + cv2> -I -B tools\\grass\\grass_art.py build [--gamedata <GameData>]   (about 1 minute)

Writes tools\\grass\\out\\ :
  ZHR_GrassAtlas.dds     2048 x 1024 BC3, 8 x 4 cells of 256 x 256, 7 mip levels (down to 4 x 4 texels per cell, so a
                         cell never bleeds into its neighbour). RGB = colour (sRGB), A = coverage (alpha test at 0.5 / 128,
                         coverage-preserving mips per cell: a tuft keeps its thickness far away, it does not thin out).
  ZHR_GrassAtlas_N.dds   same layout, BC3. RGB = tangent-space normal * 0.5 + 0.5 (+X = card right, +Y = card up, +Z =
                         towards the viewer), A = ground-tint weight (255 = take the ground's colour, 0 = keep own colour:
                         flower petals, frost, dry twigs).
  grass_cards.txt        one row per card (cell): id, column, row, kind, set, width, height (game units), sway, mean RGB.
  grass_sets.txt         ground-cover sets: which cards with which weight, base density, tint strength.
  grass_terrain.txt      every Terrain.ini terrain type -> set + density (0 = none) + mask rule (needs --gamedata;
                         read-only, otherwise the committed table is kept).
  grass_atlas_preview.png, grass_preview.jpg  (boards)
"""
import os
import struct
import sys

import cv2
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "out")
CELL = 256
SS = 4                      # supersampling: cards are drawn at 1024 x 1024 and box-filtered down
BIG = CELL * SS
COLS, ROWS = 8, 4
MIPS = 7
ALPHA_REF = 128
MARGIN = 0.94               # content kept inside the cell (no bleeding between cells in the mips)
FIT = [MARGIN]              # drawing scale of the card being painted (build() shrinks a card until nothing is cut off)
TIP_FREE = 0.45             # how much of the ground tint the top of a live blade drops (0 = all ground colour)
EDGE = 0.04                 # left / right / top band of a cell that must stay empty (no cut-off tips, no mip bleeding)


# ------------------------------------------------------------------------------------------------ drawing
class Card:
    def __init__(self):
        self.rgb = np.zeros((BIG, BIG, 3), np.float32)
        self.a = np.zeros((BIG, BIG), np.float32)
        self.n = np.zeros((BIG, BIG, 3), np.float32)
        self.n[..., 2] = 1.0
        self.tint = np.zeros((BIG, BIG), np.float32)

    def ribbon(self, pts, widths, col0, col1, tint=1.0, ao=0.68, curl=0.65, shade=None, root_tint=True):
        """A tapered ribbon along a centre line (blade, leaf, stem, twig, petal). pts: (K,2) in card units 0..1
        (x right, y up, root at y=0); widths: (K,) in card units. col0 at the root, col1 at the tip."""
        P = np.asarray(pts, np.float64).copy()
        P[:, 0] = 0.5 + (P[:, 0] - 0.5) * FIT[0]
        P[:, 1] *= FIT[0]
        P *= BIG
        P[:, 1] = BIG - P[:, 1]
        W = np.asarray(widths, np.float64) * BIG * 0.5 * FIT[0]
        d = np.gradient(P, axis=0)
        d /= np.maximum(np.linalg.norm(d, axis=1, keepdims=True), 1e-9)
        perp = np.stack([-d[:, 1], d[:, 0]], 1)
        L = P + perp * W[:, None]
        R = P - perp * W[:, None]
        poly = np.concatenate([L, R[::-1]])
        x0, y0 = np.floor(poly.min(0)).astype(int) - 2
        x1, y1 = np.ceil(poly.max(0)).astype(int) + 2
        x0, y0 = max(x0, 0), max(y0, 0)
        x1, y1 = min(x1, BIG), min(y1, BIG)
        if x1 <= x0 or y1 <= y0:
            return
        m = np.zeros((y1 - y0, x1 - x0), np.uint8)
        cv2.fillPoly(m, [np.rint((poly - [x0, y0]) * 16).astype(np.int32)], 1, lineType=cv2.LINE_8, shift=4)
        ys, xs = np.nonzero(m)
        if len(xs) == 0:
            return
        px = np.stack([xs + x0 + 0.5, ys + y0 + 0.5], 1)
        # nearest centre-line sample -> t (0 root .. 1 tip) and s (-1 left edge .. 1 right edge)
        best = np.full(len(px), 1e18)
        k_of = np.zeros(len(px), np.int64)
        for k in range(len(P)):
            dd = ((px - P[k]) ** 2).sum(1)
            better = dd < best
            best[better] = dd[better]
            k_of[better] = k
        t = k_of / max(len(P) - 1, 1)
        rel = px - P[k_of]
        s = (rel * perp[k_of]).sum(1) / np.maximum(W[k_of], 0.5)
        s = np.clip(s, -1, 1)
        c0, c1 = np.asarray(col0, np.float32), np.asarray(col1, np.float32)
        col = c0[None] + (c1 - c0)[None] * (t[:, None] ** 0.8)
        col *= (ao + (1 - ao) * np.minimum(t * 1.6, 1.0) ** 0.7)[:, None]
        col *= (1.0 - 0.18 * np.abs(s) ** 2)[:, None]         # rounded edges a touch darker
        if shade is not None:
            col *= shade(t, s)[:, None]
        # normal: the ribbon curls about its centre line (sideways tilt along perp, a little back-tilt towards the tip)
        pn = perp[k_of].copy()
        pn[:, 1] = -pn[:, 1]                                    # image y down -> normal +Y up
        nx = pn[:, 0] * s * curl
        ny = pn[:, 1] * s * curl + 0.15 * t
        nz = np.sqrt(np.maximum(1 - nx * nx - ny * ny, 0.05))
        nn = np.stack([nx, ny, nz], 1)
        nn /= np.linalg.norm(nn, axis=1, keepdims=True)
        yy, xx = ys + y0, xs + x0
        self.rgb[yy, xx] = np.clip(col, 0, 1)
        self.a[yy, xx] = 1.0
        self.n[yy, xx] = nn
        tv = np.full(len(t), tint, np.float32)
        if tint >= 0.9:                              # round 2: blade tips keep part of their own fresh colour (TIP_FREE),
            tv *= 1.0 - TIP_FREE * np.clip((t - 0.35) / 0.65, 0, 1) ** 1.2   # so tufts read against the ground
        if root_tint and P[0, 1] > BIG * 0.9:        # parts rooted on the ground: the lowest 15 % blend into the ground colour
            tv = np.maximum(tv, np.clip(1 - t / 0.15, 0, 1))
        self.tint[yy, xx] = tv

    def disc(self, cx, cy, r, col, tint=0.0, bump=0.6):
        cx, cy, r = (0.5 + (cx - 0.5) * FIT[0]) * BIG, (1 - cy * FIT[0]) * BIG, r * BIG * FIT[0]
        x0, x1 = int(max(cx - r - 2, 0)), int(min(cx + r + 2, BIG))
        y0, y1 = int(max(cy - r - 2, 0)), int(min(cy + r + 2, BIG))
        if x1 <= x0 or y1 <= y0:
            return
        yy, xx = np.mgrid[y0:y1, x0:x1]
        dx, dy = (xx + 0.5 - cx) / r, (yy + 0.5 - cy) / r
        d2 = dx * dx + dy * dy
        m = d2 <= 1
        yy, xx, dx, dy, d2 = yy[m], xx[m], dx[m], dy[m], d2[m]
        nz = np.sqrt(np.maximum(1 - d2 * bump, 0.05))
        nn = np.stack([dx * np.sqrt(bump), -dy * np.sqrt(bump), nz], 1)
        nn /= np.linalg.norm(nn, axis=1, keepdims=True)
        c = np.asarray(col, np.float32)[None] * (1.0 - 0.25 * d2)[:, None]
        self.rgb[yy, xx] = c
        self.a[yy, xx] = 1.0
        self.n[yy, xx] = nn
        self.tint[yy, xx] = tint


def curve(root, angle, length, bend, k=16, wobble=0.0, rng=None):
    """Centre line from root going up at `angle` (radians from vertical, + = right), bending by `bend` (radians over
    the length, + = droops right)."""
    pts = []
    x, y = root
    a = angle
    step = length / (k - 1)
    for i in range(k):
        pts.append((x, y))
        a += bend / (k - 1)
        if rng is not None and wobble:
            a += rng.normal(0, wobble)
        x += np.sin(a) * step
        y += np.cos(a) * step
    return np.array(pts)


def taper(k, w0, w1=0.0, p=1.0):
    t = np.linspace(0, 1, k)
    return w0 + (w1 - w0) * t ** p


def leafw(k, w):
    t = np.linspace(0, 1, k)
    return w * np.sin(np.pi * np.clip(t * 0.92 + 0.04, 0, 1)) ** 0.8


def jitter(rng, c, amt):
    c = np.asarray(c, np.float32)
    lum = rng.normal(1.0, amt)
    hue = rng.normal(0, amt * 0.5, 3)
    return np.clip(c * lum + hue * c.mean(), 0, 1)


# ------------------------------------------------------------------------------------------------ palettes
GREEN0, GREEN1 = (0.10, 0.17, 0.05), (0.40, 0.55, 0.17)
LUSH0, LUSH1 = (0.07, 0.15, 0.04), (0.30, 0.50, 0.14)
DRY0, DRY1 = (0.30, 0.25, 0.13), (0.80, 0.70, 0.43)
OLIVE0, OLIVE1 = (0.20, 0.21, 0.08), (0.62, 0.62, 0.30)
FROST0, FROST1 = (0.22, 0.27, 0.22), (0.70, 0.76, 0.74)
TWIG = (0.33, 0.25, 0.17)
BLEACHED = (0.60, 0.52, 0.40)   # sun-bleached desert twigs (round 3: dark twigs read as black blobs on sand)
SAGE = (0.46, 0.50, 0.37)


# ------------------------------------------------------------------------------------------------ card painters
def tuft(c, rng, n, h, spread, w, c0, c1, droop=0.5, tint=1.0, seedheads=0, base_w=0.30):
    blades = []
    for _ in range(n):
        rx = 0.5 + rng.normal(0, base_w * 0.13)
        ang = rng.normal(0, spread)
        L = h * rng.uniform(0.55, 1.0)
        bend = np.sign(ang + rng.normal(0, 0.1)) * rng.uniform(0.1, droop) * (L / h)
        blades.append((rng.uniform(), rx, ang, L, bend))
    blades.sort()                                   # random paint order (back to front)
    for i, (_, rx, ang, L, bend) in enumerate(blades):
        pts = curve((rx, 0.02), ang, L, bend, k=18, wobble=0.01, rng=rng)
        front = 0.85 + 0.3 * (i / max(n - 1, 1))      # later (front) blades a little brighter
        c.ribbon(pts, taper(18, w * rng.uniform(0.7, 1.3), 0.0, 1.3), jitter(rng, c0, 0.12) * front,
                 jitter(rng, c1, 0.12) * front, tint=tint)
    for _ in range(seedheads):
        ang = rng.normal(0, spread * 0.7)
        L = h * rng.uniform(0.9, 1.15)
        pts = curve((0.5 + rng.normal(0, 0.03), 0.02), ang, L, np.sign(ang) * 0.3, k=18)
        c.ribbon(pts, taper(18, w * 0.35, w * 0.25), c0, c1, tint=tint)
        tip = pts[-1]
        hp = curve(tip, ang + np.sign(ang) * 0.3, h * 0.16, np.sign(ang) * 0.2, k=10)
        c.ribbon(hp, leafw(10, w * 1.6), jitter(rng, DRY1, 0.1) * 0.8, jitter(rng, DRY1, 0.1), tint=0.4,
                 shade=lambda t, s: 0.8 + 0.2 * np.cos(t * 40))


def flowers(c, rng, petal, centre, n_heads, h, kind="daisy"):
    tuft(c, rng, 14, h * 0.55, 0.5, 0.045, GREEN0, GREEN1, tint=1.0)
    for _ in range(n_heads):
        ang = float(np.clip(rng.normal(0, 0.3), -0.45, 0.45))
        L = h * rng.uniform(0.6, 1.0)
        pts = curve((0.5 + rng.normal(0, 0.06), 0.02), ang, L, rng.normal(0, 0.25), k=16)
        c.ribbon(pts, taper(16, 0.014, 0.009), GREEN0, GREEN1, tint=1.0)
        x, y = pts[-1]
        r = rng.uniform(0.05, 0.07)
        pc = jitter(rng, petal, 0.06)
        if kind == "daisy":
            k = rng.integers(9, 13)
            for j in range(k):
                a = j * 2 * np.pi / k + rng.normal(0, 0.1)
                # petals foreshortened (seen from above-ish): flatten vertically
                p = np.array([(x + np.cos(a) * r * 0.25 * u, y + np.sin(a) * r * 0.18 * u) for u in np.linspace(0, 4, 6)])
                c.ribbon(p, leafw(6, r * 0.6), pc * 0.88, pc, tint=0.0, ao=0.92, curl=0.3, root_tint=False)
            c.disc(x, y, r * 0.38, centre, tint=0.0)
        elif kind == "cup":                            # buttercup / dandelion: a small bright cup
            c.disc(x, y, r * 0.75, pc, tint=0.0, bump=0.8)
            c.disc(x, y + r * 0.15, r * 0.35, centre, tint=0.0)
        else:                                          # clover / thistle: a fuzzy spike of small dots
            for _ in range(22):
                c.disc(x + rng.normal(0, r * 0.35), y + rng.normal(r * 0.2, r * 0.4), r * 0.22,
                       jitter(rng, pc, 0.1), tint=0.0)


def broadleaf(c, rng, n, size, c0, c1, tint=1.0, upright=0.6):
    order = sorted(range(n), key=lambda i: rng.uniform())
    for i in order:
        ang = (i / max(n - 1, 1) - 0.5) * 2 * upright * 1.6 + rng.normal(0, 0.15)
        L = size * rng.uniform(0.7, 1.0)
        pts = curve((0.5 + rng.normal(0, 0.02), 0.03), ang, L, np.sign(ang) * rng.uniform(0.2, 0.7), k=20)
        cc0, cc1 = jitter(rng, c0, 0.1), jitter(rng, c1, 0.1)
        c.ribbon(pts, leafw(20, L * rng.uniform(0.22, 0.30)), cc0, cc1, tint=tint, curl=0.45,
                 shade=lambda t, s: 1.0 - 0.35 * np.exp(-(s / 0.08) ** 2) + 0.06 * np.cos(s * 9 + t * 4))


def fern(c, rng, fronds, size):
    for _ in range(fronds):
        ang = rng.normal(0, 0.6)
        L = size * rng.uniform(0.7, 1.0)
        pts = curve((0.5 + rng.normal(0, 0.02), 0.02), ang, L, np.sign(ang) * rng.uniform(0.5, 1.1), k=24)
        c.ribbon(pts, taper(24, 0.012, 0.004), LUSH0, LUSH1, tint=1.0)
        for j in range(3, 23, 2):
            p = pts[j]
            d = pts[j + 1] - pts[j - 1]
            base = np.arctan2(d[0], d[1])
            ln = L * 0.22 * (1 - j / 26)
            for side in (-1, 1):
                q = curve(p, base + side * 1.1, ln, side * 0.3, k=8)
                c.ribbon(q, leafw(8, ln * 0.35), jitter(rng, LUSH0, 0.08), jitter(rng, LUSH1, 0.08), tint=1.0)


def shrub(c, rng, size, c0, c1, leaves=260, twig=TWIG, tint=1.0, width=0.75, dry=False):
    # twigs
    for _ in range(9):
        ang = rng.normal(0, 0.7)
        pts = curve((0.5 + rng.normal(0, 0.03), 0.02), ang, size * rng.uniform(0.5, 0.9), rng.normal(0, 0.4), k=12,
                    wobble=0.05, rng=rng)
        c.ribbon(pts, taper(12, 0.016, 0.005), twig, np.array(twig) * 1.2, tint=0.2)
    # leaves in a dome, inner ones darker (self-shadow), drawn back to front by height
    pts = []
    for _ in range(leaves):
        u = rng.uniform(-1, 1)
        v = rng.uniform(0, 1) ** 0.7
        x = 0.5 + u * width * 0.5 * np.sqrt(max(1 - (v * 0.95) ** 2, 0.05))
        y = 0.04 + v * size
        pts.append((rng.uniform(), x, y, v, u))
    pts.sort()
    for _, x, y, v, u in pts:
        ang = rng.uniform(-np.pi, np.pi)
        ln = rng.uniform(0.035, 0.06) * (0.7 if dry else 1.0)
        q = curve((x, y), ang, ln, rng.normal(0, 0.4), k=7)
        lit = 0.55 + 0.45 * v * (1 - 0.3 * abs(u))
        c.ribbon(q, leafw(7, ln * 0.55), jitter(rng, c0, 0.1) * lit, jitter(rng, c1, 0.1) * lit, tint=tint, ao=0.8,
                 curl=0.4)


def scrub(c, rng, size, ball=False, leaves=True):
    if ball:                                           # tumbleweed-like tangle sitting on the ground
        cx, cy, r = 0.5, 0.04 + size * 0.5, size * 0.5
        for _ in range(110):
            a0 = rng.uniform(0, 2 * np.pi)
            rr = r * rng.uniform(0.25, 0.6)              # small loops anywhere inside the ball: a tangle, not a ring
            ox, oy = rng.normal(0, r * 0.3, 2)
            k = 14
            a = a0 + np.linspace(0, rng.uniform(1.5, 3.5), k) * rng.choice([-1, 1])
            pts = np.stack([cx + ox + np.cos(a) * rr, cy + oy * 0.85 + np.sin(a) * rr * 0.85], 1)
            pts += rng.normal(0, 0.006, pts.shape)
            c.ribbon(pts, taper(k, 0.006, 0.004), np.array(BLEACHED) * 0.85, np.array(DRY1) * 0.95, tint=0.5, ao=0.85)
        return

    def branch(p, ang, ln, depth):
        q = curve(p, ang, ln, rng.normal(0, 0.5), k=8, wobble=0.06, rng=rng)
        c.ribbon(q, taper(8, 0.004 + 0.004 * depth, 0.003 + 0.002 * depth), BLEACHED, np.minimum(np.array(BLEACHED) * 1.25, 1), tint=0.5,
                 ao=0.85)
        if depth > 0:
            for _ in range(rng.integers(2, 4)):
                j = rng.integers(3, 8)
                branch(q[j], ang + rng.normal(0, 0.7), ln * rng.uniform(0.45, 0.7), depth - 1)
        elif leaves and rng.uniform() < 0.8:
            for j in (4, 7):
                c.disc(q[j][0], q[j][1], rng.uniform(0.008, 0.014), jitter(rng, SAGE, 0.1) * 1.1, tint=0.5)
    for _ in range(6):
        branch((0.5 + rng.normal(0, 0.03), 0.02), rng.normal(0, 0.65), size * rng.uniform(0.35, 0.5), 2)


def frozen(c, rng, n, h):
    tuft(c, rng, n, h, 0.55, 0.04, FROST0, FROST1, droop=0.9, tint=0.45)
    # frost: a few white crystals near tips
    for _ in range(40):
        c.disc(0.5 + rng.normal(0, 0.15), rng.uniform(0.2, 0.9) * h, rng.uniform(0.004, 0.009), (0.92, 0.95, 0.97),
               tint=0.0)


# ------------------------------------------------------------------------------------------------ card list
# id, kind, set tag, width, height (game units), sway (0 stiff .. 1 floppy), painter
def cards():
    L = []
    def add(kind, tag, w, h, sway, fn):
        L.append((kind, tag, w, h, sway, fn))
    # row 0: green grass (8)
    add("grass", "G", 3.0, 2.6, 1.0, lambda c, r: tuft(c, r, 34, 0.80, 0.42, 0.040, GREEN0, GREEN1))
    add("grass", "G", 3.2, 2.2, 1.0, lambda c, r: tuft(c, r, 24, 0.65, 0.55, 0.045, GREEN0, GREEN1, droop=0.8))
    add("grass", "G", 2.6, 3.0, 1.0, lambda c, r: tuft(c, r, 22, 0.92, 0.30, 0.034, LUSH0, LUSH1, seedheads=3))
    add("grass", "G", 3.4, 1.8, 0.9, lambda c, r: tuft(c, r, 40, 0.55, 0.65, 0.050, LUSH0, LUSH1, droop=0.9, base_w=0.6))
    add("grass", "G", 2.8, 2.8, 1.0, lambda c, r: tuft(c, r, 30, 0.85, 0.38, 0.038, GREEN0, OLIVE1, seedheads=2))
    add("grass", "G", 3.0, 2.0, 0.9, lambda c, r: tuft(c, r, 18, 0.60, 0.50, 0.060, GREEN0, GREEN1, droop=0.6))
    add("grass", "G", 3.6, 2.4, 1.0, lambda c, r: tuft(c, r, 46, 0.72, 0.60, 0.036, LUSH0, GREEN1, base_w=0.7))
    add("grass", "G", 2.4, 2.6, 1.0, lambda c, r: tuft(c, r, 16, 0.85, 0.25, 0.042, GREEN0, GREEN1, seedheads=4))
    # row 1: flowers and weeds (8)
    add("flower", "F", 2.6, 2.4, 0.8, lambda c, r: flowers(c, r, (0.94, 0.94, 0.90), (0.95, 0.75, 0.15), 5, 0.85))
    add("flower", "F", 2.4, 2.2, 0.8, lambda c, r: flowers(c, r, (0.97, 0.82, 0.12), (0.90, 0.55, 0.05), 6, 0.80, "cup"))
    add("flower", "F", 2.4, 2.6, 0.8, lambda c, r: flowers(c, r, (0.58, 0.36, 0.72), (0.45, 0.25, 0.55), 4, 0.90, "spike"))
    add("flower", "F", 2.8, 2.0, 0.8, lambda c, r: flowers(c, r, (0.95, 0.93, 0.92), (0.98, 0.85, 0.30), 8, 0.70))
    add("weed", "W", 2.6, 1.6, 0.4, lambda c, r: broadleaf(c, r, 9, 0.42, LUSH0, GREEN1, upright=0.9))
    add("weed", "W", 2.4, 2.2, 0.5, lambda c, r: broadleaf(c, r, 7, 0.55, GREEN0, OLIVE1, upright=0.5))
    add("weed", "W", 3.0, 2.6, 0.6, lambda c, r: fern(c, r, 5, 0.85))
    add("flower", "F", 2.4, 2.2, 0.8, lambda c, r: flowers(c, r, (0.90, 0.20, 0.12), (0.15, 0.10, 0.05), 3, 0.85, "cup"))
    # row 2: shrubs (3) + dry grass (5)
    add("shrub", "S", 4.6, 3.8, 0.35, lambda c, r: shrub(c, r, 0.80, LUSH0, GREEN1))
    add("shrub", "S", 4.2, 3.2, 0.35, lambda c, r: shrub(c, r, 0.70, GREEN0, OLIVE1, leaves=220, width=0.85))
    add("shrub", "S", 3.6, 3.4, 0.30, lambda c, r: shrub(c, r, 0.78, OLIVE0, OLIVE1, leaves=200, width=0.6))
    add("dry", "D", 3.0, 2.6, 1.0, lambda c, r: tuft(c, r, 30, 0.80, 0.45, 0.038, DRY0, DRY1, droop=0.7, tint=0.55))
    add("dry", "D", 3.2, 2.2, 1.0, lambda c, r: tuft(c, r, 26, 0.65, 0.60, 0.042, OLIVE0, DRY1, droop=1.0, tint=0.55))
    add("dry", "D", 2.6, 3.0, 1.0, lambda c, r: tuft(c, r, 20, 0.92, 0.30, 0.034, DRY0, DRY1, seedheads=4, tint=0.5))
    add("dry", "D", 3.4, 1.8, 0.9, lambda c, r: tuft(c, r, 38, 0.55, 0.70, 0.045, OLIVE0, OLIVE1, droop=1.0, base_w=0.6, tint=0.7))
    add("dry", "D", 2.8, 2.4, 1.0, lambda c, r: tuft(c, r, 24, 0.75, 0.40, 0.040, OLIVE0, DRY1, seedheads=2, tint=0.6))
    # row 3: desert scrub (4), frozen (3), dead stubble (1)
    add("scrub", "X", 4.0, 3.2, 0.25, lambda c, r: scrub(c, r, 0.85))
    add("scrub", "X", 3.4, 2.6, 0.25, lambda c, r: scrub(c, r, 0.70))
    add("scrub", "X", 3.2, 2.8, 0.15, lambda c, r: scrub(c, r, 0.80, ball=True))
    add("scrub", "X", 3.6, 2.2, 0.30, lambda c, r: shrub(c, r, 0.55, (0.36, 0.36, 0.25), SAGE, leaves=160, width=0.9,
                                                       twig=BLEACHED, tint=0.55, dry=True))
    add("frozen", "Z", 2.6, 1.8, 0.6, lambda c, r: frozen(c, r, 22, 0.60))
    add("frozen", "Z", 2.2, 2.2, 0.6, lambda c, r: frozen(c, r, 16, 0.75))
    add("frozen", "Z", 3.0, 1.4, 0.5, lambda c, r: frozen(c, r, 30, 0.45))
    add("dry", "D", 3.0, 1.2, 0.4, lambda c, r: tuft(c, r, 34, 0.40, 0.80, 0.040, DRY0, DRY1, droop=1.3, base_w=0.8, tint=0.45))
    return L


# ------------------------------------------------------------------------------------------------ sets
# set id, description, tint strength (how far grass takes the ground colour), [(card tag or index, weight)]
SETS = [
    ("GREEN", "temperate green grass + flowers + weeds + a few shrubs", 0.70,
     [("G", 70), ("F", 7), ("W", 13), ("S", 4), ("D", 6)]),
    ("MEADOW", "lush park / residential lawn, more flowers", 0.65, [("G", 65), ("F", 18), ("W", 12), ("S", 5)]),
    ("STEPPE", "olive / yellow grassland, mostly dry grass", 0.60, [("D", 60), ("G", 25), ("W", 8), ("X", 4), ("S", 3)]),
    ("SCRUB", "desert: sparse dry scrub, tumbleweed-like tufts, dry grass", 0.60, [("X", 35), ("D", 65)]),
    ("DIRT", "dirt / field edges: weeds and stubble", 0.60, [("W", 40), ("D", 40), ("G", 20)]),
    ("FROZEN", "snow maps: very sparse frozen tufts", 0.35, [("Z", 85), ("D", 15)]),
]


# ------------------------------------------------------------------------------------------------ terrain mapping
NONE_WORDS = ("asphalt", "parkinglot", "concrete", "cobble", "rock", "cliff", "wood", "bridge", "toxic", "crops",
              "blue", "wet", "road")
# hand-checked per terrain type name (from the contact sheets of every Terrain.ini tile), overrides the rules
OVERRIDE = {
    # grassy cliffs / rocks that are flat ground in practice (slope test in the renderer removes the steep parts)
    "CliffLargeType3": ("STEPPE", 0.25, "green"), "CliffLargeType3b": ("STEPPE", 0.20, "green"),
    "CliffMediumType14": ("GREEN", 0.30, "green"), "CliffMediumType11": ("GREEN", 0.20, "green"),
    "CliffLargeType6b": ("STEPPE", 0.15, "green"),
    # leaf litter: weeds only, sparse
    "GrassMediumType12Leaves": ("DIRT", 0.25, "all"), "GrassMediumType13Leaves": ("DIRT", 0.25, "all"),
    "GrassType2Leaves": ("DIRT", 0.25, "all"),
    # grey / pale "grass" tiles that are really gravel or frost
    "GrassMediumType19": ("DIRT", 0.15, "green"), "GrassMediumType4": ("DIRT", 0.25, "all"),
    "GrassMediumType9": ("DIRT", 0.30, "all"),
    # snow types with grass showing through
    "SnowType7": ("FROZEN", 0.20, "green"), "SnowType7b": ("FROZEN", 0.10, "green"),
    "GrassLargeType1Snow": ("FROZEN", 0.25, "green"), "GrassMediumType23": ("FROZEN", 0.30, "all"),
    "GrassMediumType27brown": ("SCRUB", 0.20, "all"), "GrassMediumType23brown": ("STEPPE", 0.35, "all"),
    "SandMediumType13grassy2": ("FROZEN", 0.15, "green"), "SandMediumType13grassy3": ("SCRUB", 0.10, "green"),
    # dirt
    "DirtMediumType1": ("DIRT", 0.35, "all"), "DirtMediumType2": ("DIRT", 0.40, "all"),
    "DirtMediumType3": ("DIRT", 0.15, "all"), "DirtMediumType5": ("DIRT", 0.25, "all"),
    "DirtMediumType14": ("DIRT", 0.10, "all"), "DirtType1": ("DIRT", 0.20, "all"), "DirtType2": ("DIRT", 0.15, "all"),
    "DirtType3": ("DIRT", 0.20, "all"), "DirtMediumType4": (None, 0, "-"), "DirtMediumType7": (None, 0, "-"),
    "DirtMediumType15Snow": (None, 0, "-"), "DirtSnowType1": (None, 0, "-"),
    "DirtMediumType8": ("SCRUB", 0.12, "all"), "DirtMediumType9": ("SCRUB", 0.10, "all"),
    "DirtMediumType10": ("SCRUB", 0.12, "all"), "DirtMediumType11": ("SCRUB", 0.10, "all"),
    "DirtMediumType12": ("SCRUB", 0.10, "all"), "DirtMediumType13": ("SCRUB", 0.10, "all"),
    "GreeceSand01": ("SCRUB", 0.12, "all"), "SandMediumType5c": (None, 0, "-"),
    "SandMediumType1": (None, 0, "-"),
}


def classify(name, tex, cls, rgb, sat):
    if name in OVERRIDE:
        return OVERRIDE[name]
    low = name.lower()
    if any(w in low for w in NONE_WORDS) or cls.upper() in ("ASPHALT", "CONCRETE", "ROCK_ACCENT"):
        return (None, 0, "-")
    if "snow" in low:
        return (None, 0, "-")
    if "transition" in low:
        return (None, 0, "-")
    if "sand" in low or "desert" in low:
        if "grassy" in low:
            return ("SCRUB", 0.30, "green")
        return (None, 0, "-")                         # dunes / beaches: nothing
    if "grass" in low:
        if rgb is None:
            return ("GREEN", 0.6, "all")
        r, g, b = rgb
        green = g - (r + b) / 2
        if r > g * 1.04 and green < 10:                # brown / straw coloured "grass"
            return ("STEPPE", 0.45, "all")
        if cls.upper().startswith("DESERT"):
            return ("STEPPE", 0.55 if green > 15 else 0.4, "all")
        if green > 25 and sat > 140:
            return ("MEADOW" if cls.upper() in ("RESIDENTIAL", "BEACH_PARK") else "GREEN", 1.0, "all")
        if green > 12:
            return ("GREEN", 0.85, "all")
        return ("STEPPE", 0.6, "all")
    return (None, 0, "-")


def tga_decode(b):
    idl, cmt, it = b[0], b[1], b[2]
    w, h = struct.unpack_from("<HH", b, 12)
    n = b[16] // 8
    p = 18 + idl + (struct.unpack_from("<H", b, 5)[0] * ((b[7] + 7) // 8) if cmt else 0)
    if it == 2:
        px = np.frombuffer(b, np.uint8, w * h * n, p).reshape(h, w, n)
    elif it == 10:
        out = bytearray()
        i = p
        while len(out) < w * h * n:
            c = b[i]
            i += 1
            k = (c & 127) + 1
            if c & 128:
                out += b[i:i + n] * k
                i += n
            else:
                out += b[i:i + n * k]
                i += n * k
        px = np.frombuffer(bytes(out[:w * h * n]), np.uint8).reshape(h, w, n)
    else:
        return None
    if not b[17] & 32:
        px = px[::-1]
    return px[..., [2, 1, 0]].copy()


def terrain_table(gamedata):
    import re
    sys.path.insert(0, os.path.join(gamedata, "..", "tools", "hdtex"))
    import zhfs  # noqa: E402 (read-only view of the game's files)
    fs = zhfs.EngineFS(gamedata)
    txt = fs.winner("data\\ini\\terrain.ini")[1].decode("latin-1")
    rows, tiles = [], {}
    for m in re.finditer(r"^Terrain\s+(\S+)(.*?)^End", txt, re.S | re.I | re.M):
        name, body = m.group(1), m.group(2)
        tex = (re.search(r"Texture\s*=\s*(\S+)", body, re.I) or [None, "?"])[1]
        cls = (re.search(r"Class\s*=\s*(\S+)", body, re.I) or [None, "?"])[1]
        img = fs.winner("art\\terrain\\" + tex.lower())[1]
        arr = tga_decode(img) if img and tex.lower().endswith(".tga") else None
        rgb, sat = None, 0
        if arr is not None:
            rgb = arr.reshape(-1, 3).mean(0)
            sat = cv2.cvtColor(arr.reshape(1, -1, 3), cv2.COLOR_RGB2HSV)[0][:, 1].mean()
            tiles[name] = arr
        st, dens, mask = classify(name, tex, cls, rgb, sat)
        rows.append((name, tex, cls, st or "-", dens if st else 0.0, mask if st else "-",
                     "%d,%d,%d" % tuple(rgb) if rgb is not None else "?"))
    return rows, tiles


# ------------------------------------------------------------------------------------------------ output
def downsample(card):
    """1024 -> 256: colour averaged over covered texels only (no dark fringes), then bled into the empty texels so
    the mips and bilinear filtering never pull black in."""
    def box(x):
        return cv2.resize(x, (CELL, CELL), interpolation=cv2.INTER_AREA)
    a = box(card.a)
    w = np.maximum(a, 1e-6)
    rgb = box(card.rgb * card.a[..., None]) / w[..., None]
    n = box(card.n * card.a[..., None]) / w[..., None]
    tint = box(card.tint * card.a) / w
    filled = a > 0.004
    rgb, n, tint = bleed(rgb, filled), bleed(n, filled), bleed(tint[..., None], filled)[..., 0]
    n[~filled] = (0, 0, 1)
    n /= np.maximum(np.linalg.norm(n, axis=2, keepdims=True), 1e-6)
    return rgb, a, n, tint


def bleed(x, filled, steps=24):
    x = x.copy()
    f = filled.astype(np.float32)
    for _ in range(steps):
        s = cv2.blur(x * f[..., None], (3, 3)).reshape(x.shape)
        c = cv2.blur(f, (3, 3))
        new = (c > 0) & (f == 0)
        x[new] = s[new] / c[new][:, None]
        f = np.maximum(f, (c > 0).astype(np.float32))
    mean = (x * f[..., None]).sum((0, 1)) / max(f.sum(), 1)
    x[f == 0] = mean
    return x


def srgb8(x):
    return np.clip(np.rint(x * 255), 0, 255).astype(np.uint8)


def mip_levels(atlas, cutout_alpha):
    """atlas: uint8 (H, W, 4). Box-filtered mips; with cutout_alpha the alpha of each 256-cell is scaled per level so
    the share of texels passing the alpha test stays that of the top level (coverage-preserving)."""
    levels = [atlas]
    cur = atlas.astype(np.float32)
    cov0 = None
    if cutout_alpha:
        cov0 = [[(atlas[r * CELL:(r + 1) * CELL, c * CELL:(c + 1) * CELL, 3] >= ALPHA_REF).mean()
                 for c in range(COLS)] for r in range(ROWS)]
    for lv in range(1, MIPS):
        h, w = cur.shape[0] // 2, cur.shape[1] // 2
        cur = cv2.resize(cur, (w, h), interpolation=cv2.INTER_AREA)
        lvl = np.clip(np.rint(cur), 0, 255).astype(np.uint8)
        if cutout_alpha:
            cs = CELL >> lv
            for r in range(ROWS):
                for c in range(COLS):
                    a = cur[r * cs:(r + 1) * cs, c * cs:(c + 1) * cs, 3]
                    target = cov0[r][c]
                    lo, hi = 0.0, 8.0
                    for _ in range(24):
                        mid = (lo + hi) / 2
                        if (np.clip(a * mid, 0, 255) >= ALPHA_REF).mean() < target:
                            lo = mid
                        else:
                            hi = mid
                    lvl[r * cs:(r + 1) * cs, c * cs:(c + 1) * cs, 3] = np.clip(np.rint(a * hi), 0, 255)
        levels.append(lvl)
    return levels


def write_dds(path, levels):
    sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "tools", "hdtex"))
    import bcn  # our own BC1/BC3 encoder (main repo tools\hdtex\bcn.py)
    h, w = levels[0].shape[:2]
    blocks = [bcn.encode(np.ascontiguousarray(l), "DXT5") for l in levels]
    DDSD = 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x80000
    caps = 0x1000 | 0x8 | 0x400000
    head = struct.pack("<4s7I", b"DDS ", 124, DDSD, h, w, len(blocks[0]), 0, len(levels)) + b"\0" * 44
    head += struct.pack("<2I4s5I", 32, 0x4, b"DXT5", 0, 0, 0, 0, 0)
    head += struct.pack("<5I", caps, 0, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(head + b"".join(blocks))


def build(gamedata):
    os.makedirs(OUT, exist_ok=True)
    L = cards()
    assert len(L) == COLS * ROWS
    alb = np.zeros((ROWS * CELL, COLS * CELL, 4), np.uint8)
    nrm = np.zeros((ROWS * CELL, COLS * CELL, 4), np.uint8)
    card_rows = []
    for i, (kind, tag, w, h, sway, fn) in enumerate(L):
        # paint; if anything reaches the left / right / top edge band (a cut-off tip, or bleeding into the next cell in
        # the small mips) paint again a little smaller. The card's game size grows by the same factor, so the plant
        # keeps its size in the world and is no longer cut off.
        FIT[0] = MARGIN
        while True:
            rng = np.random.default_rng(1000 + i)
            c = Card()
            fn(c, rng)
            e = int(EDGE * BIG)
            if FIT[0] < 0.55 or not ((c.a[:, :e] > 0).any() or (c.a[:, -e:] > 0).any() or (c.a[:e, :] > 0).any()):
                break
            FIT[0] *= 0.93
        w, h = w * MARGIN / FIT[0], h * MARGIN / FIT[0]
        FIT[0] = MARGIN
        rgb, a, n, tint = downsample(c)
        r, col = divmod(i, COLS)
        ys, xs = slice(r * CELL, (r + 1) * CELL), slice(col * CELL, (col + 1) * CELL)
        alb[ys, xs, :3] = srgb8(rgb)
        alb[ys, xs, 3] = srgb8(a)
        nrm[ys, xs, :3] = srgb8(n * 0.5 + 0.5)
        nrm[ys, xs, 3] = srgb8(tint)
        m = a > 0.5
        mean = (rgb[m].mean(0) * 255).astype(int) if m.any() else (0, 0, 0)
        # real drawn extent (for tight quads): lowest/highest covered texel rows and columns
        yy, xx = np.nonzero(a > 0.5)
        ext = (xx.min(), xx.max() + 1, CELL - 1 - yy.max(), CELL - yy.min()) if len(xx) else (0, CELL, 0, CELL)
        card_rows.append("%d\t%d\t%d\t%s\t%s\t%.1f\t%.1f\t%.2f\t%d,%d,%d\t%d,%d,%d,%d" % (
            (i, col, r, kind, tag, w, h, sway) + tuple(mean) + tuple(int(v) for v in ext)))
    write_dds(os.path.join(OUT, "ZHR_GrassAtlas.dds"), mip_levels(alb, True))
    write_dds(os.path.join(OUT, "ZHR_GrassAtlas_N.dds"), mip_levels(nrm, False))
    hdr = ("# 0 Hour Remastered ground cover cards (tools\\grass\\grass_art.py). Atlas ZHR_GrassAtlas.dds / _N.dds, "
           "%d x %d cells of %d px, cell (col,row) from the top-left.\n"
           "# Card: the root (where it meets the ground) is the bottom centre of the cell; draw the cell as a quad "
           "width x height game units, standing up. Extent = drawn texels x0,x1,y0,y1 (y from the cell bottom) for a "
           "tighter quad.\n# sway 0..1 = how much the wind bends it. mean = average colour of the covered texels "
           "(sRGB 0..255), use to tint towards the ground colour: col *= lerp(1, ground / mean, tintStrength * N.a).\n"
           "# id\tcol\trow\tkind\ttag\twidth\theight\tsway\tmeanRGB\textent\n") % (COLS, ROWS, CELL)
    open(os.path.join(OUT, "grass_cards.txt"), "w", newline="\r\n").write(hdr + "\n".join(card_rows) + "\n")
    # sets
    s_rows = []
    for sid, desc, tint, mix in SETS:
        parts = []
        for tag, wgt in mix:
            ids = [i for i, x in enumerate(L) if x[1] == tag]
            for i in ids:
                parts.append("%d:%g" % (i, round(wgt / len(ids), 2)))
        s_rows.append("%s\t%.2f\t%s\t# %s" % (sid, tint, " ".join(parts), desc))
    open(os.path.join(OUT, "grass_sets.txt"), "w", newline="\r\n").write(
        "# set\ttintStrength\tcard:weight ... (weights add up to ~100; pick a card per instance with a hash)\n"
        + "\n".join(s_rows) + "\n")
    # terrain mapping
    tiles = {}
    tpath = os.path.join(OUT, "grass_terrain.txt")
    if gamedata and os.path.isdir(gamedata):
        rows, tiles = terrain_table(gamedata)
        open(tpath, "w", newline="\r\n").write(
            "# Terrain.ini terrain type -> ground cover. density 0..1 = share of the full (Ultra) instance density; "
            "'-' / 0 = none.\n# mask: all = everywhere on this tile; green = only where the ground texel is greener than "
            "its neighbourhood (grass patches in sand / snow tiles): greenness = G - (R + B) / 2 of the ground colour.\n"
            "# Always none (renderer): water, cliffs / slopes steeper than ~35 deg, roads, under structures, bridges, "
            "build footprints.\n# name\ttexture\tclass\tset\tdensity\tmask\tavgRGB\n"
            + "\n".join("%s\t%s\t%s\t%s\t%.2f\t%s\t%s" % r for r in rows) + "\n")
        # the same table as a C header (engine side: look up the map's terrain type name, case-insensitive)
        coarse = {"GREEN": "SET_LUSH", "MEADOW": "SET_LUSH", "STEPPE": "SET_FIELD", "DIRT": "SET_FIELD",
                  "SCRUB": "SET_DRY", "FROZEN": "SET_FROZEN"}
        fine = {sid: i + 1 for i, (sid, _, _, _) in enumerate(SETS)}
        h = ["// Generated by tools/grass/grass_art.py from Terrain.ini (grassart track). Do not edit by hand.",
             "// name, coarse set (W3DRemasterGrassMath.h ZhrGrass::Set), fine set (1 GREEN 2 MEADOW 3 STEPPE 4 SCRUB",
             "// 5 DIRT 6 FROZEN, 0 none), density 0..1, greenMask (1 = only on the greener texels of the tile).",
             "struct ZhrGrassTerrainRow { const char* name; int coarseSet; int fineSet; float density; int greenMask; };",
             "static const ZhrGrassTerrainRow kZhrGrassTerrain[] = {"]
        for r in rows:
            if r[3] == "-":
                h.append('\t{ "%s", ZhrGrass::SET_NONE, 0, 0.0f, 0 },' % r[0])
            else:
                h.append('\t{ "%s", ZhrGrass::%s, %d, %.2ff, %d },' % (r[0], coarse[r[3]], fine[r[3]], r[4],
                                                                       1 if r[5] == "green" else 0))
        h += ["};", "static const int kZhrGrassTerrainCount = (int)(sizeof(kZhrGrassTerrain) / sizeof(kZhrGrassTerrain[0]));", ""]
        open(os.path.join(OUT, "grass_terrain_table.h"), "w", newline="\r\n").write("\n".join(h))
        build_api(rows)
    return L, alb, nrm, tiles



# ------------------------------------------------------------------------------------------------ grasscore API drop
# tracks\grass-api.md (grasscore e44256a8a): Art\Textures\ZHR_GrassAtlas.dds 2048 x 1024, 4 x 2 cards of 512, A8R8G8B8,
# full mip chain with per-card coverage-preserving alpha; RGB = albedo MULTIPLIER (0.6..1.0, near neutral; the renderer
# multiplies by the ground colour x 1.25); alpha 254 = keep own colour (flower heads only); plant on the bottom edge, 10 %
# side margin; top at ~90 % (GRASS_B, SHRUB) or ~75 % of the card. Art\Textures\ZHR_GrassSets.txt = name / class rules.
API_CELL = 512
API_COLS, API_ROWS = 4, 2


def api_cards():
    def flowers_mix(c, r):
        flowers(c, r, (0.94, 0.94, 0.90), (0.95, 0.75, 0.15), 3, 0.85)
        flowers(c, r, (0.97, 0.82, 0.12), (0.90, 0.55, 0.05), 2, 0.80, "cup")
        flowers(c, r, (0.58, 0.36, 0.72), (0.45, 0.25, 0.55), 1, 0.90, "spike")

    def weeds_mix(c, r):
        broadleaf(c, r, 9, 0.42, LUSH0, GREEN1, upright=0.9)
        tuft(c, r, 8, 0.45, 0.6, 0.04, GREEN0, GREEN1)
    # (name, painter, top fill, hue: 'live' | 'dry' | 'cool')
    return [
        ("GRASS_A", lambda c, r: tuft(c, r, 44, 0.78, 0.48, 0.040, GREEN0, GREEN1, base_w=0.45), 0.75, "live"),
        ("GRASS_B", lambda c, r: tuft(c, r, 26, 0.92, 0.30, 0.034, LUSH0, LUSH1, seedheads=4), 0.90, "live"),
        ("FLOWERS", flowers_mix, 0.75, "live"),
        ("WEEDS", weeds_mix, 0.75, "live"),
        ("SHRUB", lambda c, r: shrub(c, r, 0.80, LUSH0, GREEN1, leaves=320), 0.90, "live"),
        ("DRY_A", lambda c, r: scrub(c, r, 0.85), 0.75, "dry"),
        ("DRY_B", lambda c, r: (tuft(c, r, 30, 0.80, 0.50, 0.038, DRY0, DRY1, droop=0.8, tint=0.55, seedheads=2)), 0.75, "dry"),
        ("FROZEN", lambda c, r: frozen(c, r, 24, 0.70), 0.75, "cool"),
    ]


def to_multiplier(rgb, tint, hue, keep):
    """Natural colours -> the renderer's near-neutral multiplier (0.6..1.0 by brightness, a hint of hue)."""
    lum = rgb @ np.array([0.30, 0.59, 0.11], np.float32)
    lo, hi = np.percentile(lum[lum > 0], 5), np.percentile(lum[lum > 0], 98)
    v = np.clip((lum - lo) / max(hi - lo, 1e-3), 0, 1)
    v = 0.58 + 0.42 * v
    h = {"live": (0.94, 1.0, 0.86), "dry": (1.0, 0.96, 0.86), "cool": (0.93, 0.98, 1.0)}[hue]
    out = v[..., None] * np.array(h, np.float32)[None, None]
    # a little of the card's own colour variation (relative to its average) so blades are not all one tone
    mean = rgb.reshape(-1, 3).mean(0) + 1e-3
    out *= np.clip(1 + 0.25 * (rgb / mean - 1), 0.8, 1.2)
    out = np.clip(out, 0, 1)
    out[keep] = rgb[keep]
    return out


def fit_card(rgb, a, n, keep, top):
    """Crop the plant to its covered box and place it on the bottom edge: 80 % of the width at most, its top at `top`."""
    S = API_CELL
    yy, xx = np.nonzero(a > 0.02)
    y0, y1, x0, x1 = yy.min(), yy.max() + 1, xx.min(), xx.max() + 1
    cx = (x0 + x1) / 2.0
    half = max(cx - x0, x1 - cx)
    x0, x1 = int(np.floor(cx - half)), int(np.ceil(cx + half))
    pad = lambda img: np.pad(img, ((0, 0), (max(-x0, 0), max(x1 - img.shape[1], 0))) + ((0, 0),) * (img.ndim - 2))
    off = max(-x0, 0)
    crop = [pad(x)[y0:y1, x0 + off:x1 + off] for x in (rgb, a, n, keep.astype(np.float32))]
    h, w = crop[1].shape
    sc = min(top * S / h, 0.80 * S / w)
    nh, nw = max(int(round(h * sc)), 1), max(int(round(w * sc)), 1)
    out = [np.zeros((S, S, 3), np.float32), np.zeros((S, S), np.float32), np.zeros((S, S, 3), np.float32),
           np.zeros((S, S), np.float32)]
    out[2][...] = (0, 0, 1)
    ox = (S - nw) // 2
    for i, x in enumerate(crop):
        r = cv2.resize(x * (crop[1][..., None] if x.ndim == 3 else 1) if i != 1 else x, (nw, nh),
                       interpolation=cv2.INTER_AREA)
        out[i][S - nh:, ox:ox + nw] = r
    w = np.maximum(out[1], 1e-6)
    out[0] = out[0] / w[..., None]
    out[2] = out[2] / w[..., None]
    filled = out[1] > 0.004
    out[0] = bleed(out[0], filled)
    out[2] = bleed(out[2], filled)
    out[2][~filled] = (0, 0, 1)
    out[2] /= np.maximum(np.linalg.norm(out[2], axis=2, keepdims=True), 1e-6)
    return out[0], out[1], out[2], out[3] > 0.5


def full_mips(atlas, cutout, cols, rows, cell):
    levels = [atlas]
    cur = atlas.astype(np.float32)
    cov0 = [[(atlas[r * cell:(r + 1) * cell, c * cell:(c + 1) * cell, 3] >= ALPHA_REF).mean() for c in range(cols)]
            for r in range(rows)] if cutout else None
    lv = 0
    while cur.shape[0] > 1 or cur.shape[1] > 1:
        lv += 1
        h, w = max(cur.shape[0] // 2, 1), max(cur.shape[1] // 2, 1)
        cur = cv2.resize(cur, (w, h), interpolation=cv2.INTER_AREA).reshape(h, w, 4)
        lvl = np.clip(np.rint(cur), 0, 255).astype(np.uint8)
        if cutout:
            cs = cell >> lv
            for r in range(rows):
                for c in range(cols):
                    sl = (slice(r * cs, (r + 1) * cs), slice(c * cs, (c + 1) * cs)) if cs >= 1 else (slice(None), slice(None))
                    a = cur[sl + (3,)]
                    target = cov0[r][c] if cs >= 1 else np.mean(cov0)
                    lo, hi = 0.0, 8.0
                    for _ in range(24):
                        mid = (lo + hi) / 2
                        if (np.clip(a * mid, 0, 255) >= ALPHA_REF).mean() < target:
                            lo = mid
                        else:
                            hi = mid
                    v = np.clip(np.rint(a * hi), 0, 255)
                    v[(v == 254)] = 255                  # 254 is the renderer's "keep own colour" marker
                    lvl[sl + (3,)] = v
                    if cs < 1:
                        break
                if cs < 1:
                    break
        levels.append(lvl)
    return levels


def write_dds_argb(path, levels):
    """Uncompressed A8R8G8B8 DDS (BGRA byte order), full mip chain."""
    h, w = levels[0].shape[:2]
    DDSD = 0x1 | 0x2 | 0x4 | 0x1000 | 0x8 | 0x20000      # CAPS HEIGHT WIDTH PIXELFORMAT PITCH MIPMAPCOUNT
    caps = 0x1000 | 0x8 | 0x400000
    head = struct.pack("<4s7I", b"DDS ", 124, DDSD, h, w, w * 4, 0, len(levels)) + b"\0" * 44
    head += struct.pack("<2I4s5I", 32, 0x41, b"\0\0\0\0", 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000)
    head += struct.pack("<5I", caps, 0, 0, 0, 0)
    assert len(head) == 128
    with open(path, "wb") as f:
        f.write(head)
        for l in levels:
            f.write(np.ascontiguousarray(l[..., [2, 1, 0, 3]]).tobytes())


SET_API = {"GREEN": ("lush", 1.0), "MEADOW": ("lush", 1.0), "STEPPE": ("field", 1.0), "DIRT": ("field", 1.0),
           "SCRUB": ("dry", 0.5), "FROZEN": ("frozen", 0.25)}


def build_api(rows):
    out = os.path.join(OUT, "api", "Art", "Textures")
    os.makedirs(out, exist_ok=True)
    S = API_CELL
    alb = np.zeros((API_ROWS * S, API_COLS * S, 4), np.uint8)
    nrm = np.zeros((API_ROWS * S, API_COLS * S, 4), np.uint8)
    for i, (name, fn, top, hue) in enumerate(api_cards()):
        c = Card()
        fn(c, np.random.default_rng(5000 + i))
        keep_big = (c.tint < 0.01) & (c.a > 0) & (name == "FLOWERS")
        keep = cv2.resize(keep_big.astype(np.float32), (S * 2, S * 2), interpolation=cv2.INTER_AREA)
        def half(x):
            return cv2.resize(x, (S * 2, S * 2), interpolation=cv2.INTER_AREA)
        a = half(c.a)
        w = np.maximum(a, 1e-6)
        rgb = half(c.rgb * c.a[..., None]) / w[..., None]
        n = half(c.n * c.a[..., None]) / w[..., None]
        rgb, a, n, keepm = fit_card(rgb, a, n, keep > 0.5, top)
        mult = to_multiplier(rgb, None, hue, keepm & (a > 0.5))
        r_, col = divmod(i, API_COLS)
        ys, xs = slice(r_ * S, (r_ + 1) * S), slice(col * S, (col + 1) * S)
        al = srgb8(a)
        al[al == 254] = 255
        al[keepm & (al >= ALPHA_REF)] = 254
        alb[ys, xs, :3] = srgb8(mult)
        alb[ys, xs, 3] = al
        nrm[ys, xs, :3] = srgb8(n * 0.5 + 0.5)
        nrm[ys, xs, 3] = 255
    write_dds_argb(os.path.join(out, "ZHR_GrassAtlas.dds"), full_mips(alb, True, API_COLS, API_ROWS, S))
    write_dds_argb(os.path.join(out, "ZHR_GrassAtlas_n.dds"), full_mips(nrm, False, API_COLS, API_ROWS, S))
    lines = ["# 0 Hour Remastered ground cover: terrain type -> set + density (client-only, grassart track,",
             "# generated by tools/grass/grass_art.py from every Terrain.ini terrain type, checked on contact sheets).",
             "# name rules first (exact type names, longest first so GrassMediumType13 wins over GrassMediumType1),",
             "# then class rules for custom maps' unknown names. Sets: none lush field dry frozen."]
    named = sorted(rows, key=lambda r: -len(r[0]))
    for r in named:
        if r[3] == "-":
            lines.append("name %s none 0" % r[0])
        else:
            st, k = SET_API[r[3]]
            lines.append("name %s %s %.2f" % (r[0], st, round(r[4] * k, 3)))
    lines += ["# classes (fallback)",
              "class GRASS lush 0.9", "class ACCENT_GRASS lush 0.8", "class RESIDENTIAL lush 0.6", "class FIELD field 0.5",
              "class BEACH_PARK lush 0.4", "class COBBLESTONE_GRASS lush 0.3", "class EASTERN_EUROPE_1 lush 0.6",
              "class EASTERN_EUROPE_2 lush 0.6", "class EASTERN_EUROPE_3 field 0.4", "class SWISS_1 lush 0.7",
              "class SWISS_2 lush 0.7", "class SWISS_3 lush 0.5", "class DIRT field 0.3", "class LIVE_DESERT dry 0.15",
              "class DESERT_1 dry 0.06", "class DESERT_2 dry 0.06", "class DESERT_3 dry 0.05", "class DRY_DESERT dry 0.04",
              "class SNOW_1 frozen 0.03", "class SNOW_2 frozen 0.03", "class SNOW_3 frozen 0.02", "class FLAT_SNOW frozen 0.03",
              "class CHINA field 0.2", "class TRANSITION none 0"]
    open(os.path.join(out, "ZHR_GrassSets.txt"), "w", newline="\r\n").write("\n".join(lines) + "\n")
    # preview of the drop: albedo over a mid ground colour (tinted x1.25 like the renderer) + raw multiplier + normals
    H, W = alb.shape[:2]
    ground = np.array([110, 120, 70], np.float32)
    a = (alb[..., 3:4] >= ALPHA_REF).astype(np.float32)
    keepv = (alb[..., 3:4] == 254)
    tinted = np.where(keepv, alb[..., :3], np.clip(alb[..., :3] / 255.0 * ground * 1.25, 0, 255))
    chk = ((np.indices((H, W)).sum(0) // 16) % 2 * 30 + 70).astype(np.float32)[..., None]
    img = np.concatenate([tinted * a + chk * (1 - a), alb[..., :3] * a + chk * (1 - a), nrm[..., :3] * a + chk * (1 - a)], 0)
    cv2.imwrite(os.path.join(OUT, "api_preview.png"), cv2.cvtColor(cv2.resize(img.astype(np.uint8), (W // 2, img.shape[0] // 2),
                                                                             interpolation=cv2.INTER_AREA), cv2.COLOR_RGB2BGR))

# ------------------------------------------------------------------------------------------------ boards
def preview(L, alb, nrm, tiles):
    # 1) atlas sheet on grey + checker so alpha shows
    H, W = alb.shape[:2]
    chk = ((np.indices((H, W)).sum(0) // 16) % 2 * 30 + 70).astype(np.float32)[..., None]
    a = alb[..., 3:4] / 255.0
    sheet = alb[..., :3] * a + chk * (1 - a)
    nview = nrm[..., :3].astype(np.float32)
    tv = np.repeat(nrm[..., 3:4], 3, 2).astype(np.float32)
    top = np.concatenate([sheet, nview * a + chk * (1 - a)], 0)
    big = np.concatenate([top, tv * a + chk * (1 - a)], 0)
    cv2.imwrite(os.path.join(OUT, "grass_atlas_preview.png"),
                cv2.cvtColor(cv2.resize(big.astype(np.uint8), (W // 2, big.shape[0] // 2), interpolation=cv2.INTER_AREA),
                             cv2.COLOR_RGB2BGR))
    # 2) scattered field per map family on its own ground tile, RTS-ish camera (cards squashed by the view pitch)
    fam = [("GrassType1", "GREEN"), ("GrassMediumType18", "MEADOW"), ("GrassMediumType32", "STEPPE"),
           ("SandLargeType4Grassy", "SCRUB"), ("GrassLargeType1Snow", "FROZEN"), ("DirtMediumType2", "DIRT")]
    panels = []
    sets = {s[0]: s for s in SETS}
    for tname, sid in fam:
        tile = tiles.get(tname)
        if tile is None:
            continue
        PW, PH = 640, 400
        g = cv2.resize(np.tile(tile, (4, 4, 1)), (PW, PW), interpolation=cv2.INTER_AREA)[:PH].astype(np.float32)
        out = g.copy()
        rng = np.random.default_rng(7)
        _, _, tint, mix = sets[sid]
        ids, wts = [], []
        for tag, wgt in mix:
            tid = [i for i, x in enumerate(L) if x[1] == tag]
            ids += tid
            wts += [wgt / len(tid)] * len(tid)
        wts = np.array(wts) / sum(wts)
        pts = sorted((rng.uniform(0, PH + 40), rng.uniform(-20, PW + 20)) for _ in range(380))
        scale = 13.0                                   # px per game unit at this zoom
        for y, x in pts:
            i = ids[rng.choice(len(ids), p=wts)]
            w_u, h_u = L[i][2], L[i][3]
            r, c = divmod(i, COLS)
            cell = alb[r * CELL:(r + 1) * CELL, c * CELL:(c + 1) * CELL].astype(np.float32)
            tw = nrm[r * CELL:(r + 1) * CELL, c * CELL:(c + 1) * CELL, 3].astype(np.float32) / 255
            s = rng.uniform(0.8, 1.2)
            qw, qh = int(w_u * scale * s), int(h_u * scale * s * 0.75)   # pitch squash
            if qw < 2 or qh < 2:
                continue
            cs = cv2.resize(cell, (qw, qh), interpolation=cv2.INTER_AREA)
            ts = cv2.resize(tw, (qw, qh), interpolation=cv2.INTER_AREA)
            if rng.uniform() < 0.5:
                cs, ts = cs[:, ::-1], ts[:, ::-1]
            gx, gy = int(np.clip(x, 0, PW - 1)), int(np.clip(y, 0, PH - 1))
            ground = g[max(gy - 6, 0):gy + 6, max(gx - 6, 0):gx + 6].reshape(-1, 3).mean(0)
            mean = np.array([int(v) for v in open(os.path.join(OUT, "grass_cards.txt")).read().splitlines()[4 + i]
                             .split("\t")[8].split(",")], np.float32)
            k = tint * ts[..., None]
            col = cs[..., :3] * (1 - k + k * (ground / np.maximum(mean, 1))[None, None])
            al = (cs[..., 3:4] >= ALPHA_REF).astype(np.float32)
            x0, y0 = int(x - qw / 2), int(y - qh)
            xa, ya, xb, yb = max(x0, 0), max(y0, 0), min(x0 + qw, PW), min(y0 + qh, PH)
            if xb <= xa or yb <= ya:
                continue
            sub = (slice(ya - y0, yb - y0), slice(xa - x0, xb - x0))
            out[ya:yb, xa:xb] = col[sub] * al[sub] + out[ya:yb, xa:xb] * (1 - al[sub])
        pan = np.clip(np.concatenate([g, out], 1), 0, 255).astype(np.uint8)
        cv2.putText(pan, "%s  (%s)  off | on" % (tname, sid), (8, 22), cv2.FONT_HERSHEY_SIMPLEX, 0.6, (255, 255, 255), 2)
        panels.append(np.clip(pan, 0, 255).astype(np.uint8))
    if panels:
        cv2.imwrite(os.path.join(OUT, "grass_preview.jpg"), cv2.cvtColor(np.concatenate(panels, 0), cv2.COLOR_RGB2BGR),
                    [cv2.IMWRITE_JPEG_QUALITY, 88])


def write_pack(pack_dir):
    """Install pack 0HR_Grass.hdbig (goes to GameData\\RemasterModels\\): art\\textures\\ZHR_GrassAtlas.dds + _N.dds, the
    paths the renderer (grasscore) looks up through the game file system. Not in git (assets stay out of git)."""
    sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "tools", "hdtex"))
    import zhfs  # our own BIG reader / writer (main repo tools\\hdtex\\zhfs.py)
    os.makedirs(pack_dir, exist_ok=True)
    files = [("art\\textures\\" + n, open(os.path.join(OUT, n), "rb").read())
             for n in ("ZHR_GrassAtlas.dds", "ZHR_GrassAtlas_N.dds")]
    path = os.path.join(pack_dir, "0HR_Grass.hdbig")
    zhfs.write_big(path, files)
    got = sorted(p.lower() for p, _, _ in zhfs.read_big_index(path))
    assert got == ["art\\textures\\zhr_grassatlas.dds", "art\\textures\\zhr_grassatlas_n.dds"], got
    print("PACK", path, os.path.getsize(path))


def main():
    if len(sys.argv) < 2 or sys.argv[1] != "build":
        print(__doc__)
        return 1
    gd = None
    if "--gamedata" in sys.argv:
        gd = sys.argv[sys.argv.index("--gamedata") + 1]
    L, alb, nrm, tiles = build(gd)
    if "--no-board" not in sys.argv:
        preview(L, alb, nrm, tiles)
    pack_dir = os.path.abspath(os.path.join(HERE, "..", "..", "..", "tests", "x64stage", "grass"))
    if "--pack-out" in sys.argv:
        pack_dir = sys.argv[sys.argv.index("--pack-out") + 1]
    write_pack(pack_dir)
    print("BUILD OK", OUT)
    return 0


if __name__ == "__main__":
    sys.exit(main())
