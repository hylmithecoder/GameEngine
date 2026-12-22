#!/usr/bin/env python3
"""Hair and accessory parts for the "anime_v1" character template (see build_anime_template.py).

Exposes HAIR_FRONT_BUILDERS, HAIR_BACK_BUILDERS, HAIR_ACCENT_BUILDERS and ACCESSORY_BUILDERS:
id -> function without arguments returning a list of B.Sub.

Hair locks are described by a few keys (theta, h, lift[, dz]) over the skull:
  theta  degrees around the head, 0 = front, +90 = the character's left
  h      height above the chin; below the widest skull row the footprint stays constant, so a
         lock with a fixed theta simply hangs down
  lift   distance outside the skull, dz an extra world-space z offset
Every root starts inside the cap (CAP_LIFT), so it needs no visible seam. The cap belongs to the
back hair; front and accent parts expect one to be present.

Hair UV: u across the lock (outer and inner face mirrored), v 0 at the scalp -> 1 at the tip.
"""
import math
import random

import build_anime_template as B

ROW_WIDE = 5          # HEAD_ROWS index of the widest skull row
ROW_DROP = .027       # height per row unit below it
CAP_LIFT = .0055      # hair cap clearance over the skull
ROOT = .003           # root lift of a lock: just below the cap


# ---------------------------------------------------------------- skull shell
def _skull(theta, u):
    """Skull without face relief; continues as a straight prism below the widest row."""
    yf, ys, yb, a, zf, zb, n = B.head_row(min(u, ROW_WIDE))
    s, c = math.sin(theta), math.cos(theta)
    y = ys + ((yf if c >= 0 else yb) - ys) * c * c - max(0.0, u - ROW_WIDE) * ROW_DROP
    return (a * B.spow(s, 2 / n), y, (zf if c >= 0 else zb) * B.spow(c, 2 / n))


def row_at(theta, h):
    """Row coordinate of height h (relative to the chin) at angle theta."""
    wide = _skull(theta, ROW_WIDE)[1]
    if h <= wide: return ROW_WIDE + (wide - h) / ROW_DROP
    lo, hi = 0.0, float(ROW_WIDE)
    for _ in range(30):
        m = (lo + hi) / 2
        if _skull(theta, m)[1] > h: lo = m
        else: hi = m
    return (lo + hi) / 2


def shell(theta, u, lift):
    """(model-space point, outward normal) at `lift` metres outside the skull."""
    u = max(u, 0.0)
    e, k = .06, max(u, .15)
    n = B.norm(B.cross(B.sub(_skull(theta, k + .1), _skull(theta, k - .1)),
                       B.sub(_skull(theta + e, k), _skull(theta - e, k))))
    p = B.mad(_skull(theta, u), n, lift)
    return (p[0], p[1] + B.CHIN, p[2]), n


def on_head(deg, h, lift):
    t = B.rad(deg)
    return shell(t, row_at(t, h), lift)


# ---------------------------------------------------------------- hair primitives
def hair_ribbon(sub, path, widths, thicks, wfn, u_range=(0, 1), up=None, blunt=False):
    """Tapered strand with a five-point lens section, closed at the root and in a tip vertex.

    widths / thicks: half width and half thickness keys, spread evenly from root to tip. `up` is
    the outward direction: one vector per path point, or a function of the point (default: away
    from the head's axis). blunt: cut end instead of a point. Triangles: 10 per path segment - 2.
    """
    if up is None:
        up = lambda p: (p[0], .25 * (p[1] - B.CHIN - .13), p[2] + .01)
    ups = [up(p) for p in path] if callable(up) else up
    dist = [0.0]
    for a, b in zip(path, path[1:]): dist.append(dist[-1] + B.length(B.sub(b, a)))
    last, g = len(path) - 1, B.new_group()
    if blunt:  # the final ring moves next to the end point
        path = path[:-2] + [B.vmix(path[-2], path[-1], .93), path[-1]]
        dist[-2] = B.mix(dist[-2], dist[-1], .93)
    section = ((-1.0, 0.0, 0.0), (-.48, .82, .26), (.48, .82, .74), (1.0, 0.0, 1.0), (0.0, -.55, .5))
    rings = []
    for i in range(last):
        t = B.norm(B.sub(path[i + 1], path[max(i - 1, 0)]))
        n = B.norm(B.mad(ups[i], t, -B.dot(ups[i], t)), (0, 0, 1))
        side = B.cross(t, n)
        v = dist[i] / dist[-1]
        w, th = max(B.curve(widths, v), .0008), max(B.curve(thicks, v), .0005)
        ring = []
        for sx, sy, su in section:
            p = B.mad(B.mad(path[i], side, w * sx), n, th * sy)
            ring.append(sub.vert(p, (B.mix(u_range[0], u_range[1], su), v), wfn(p), g))
        rings.append(ring)
    tip = sub.vert(path[-1], (B.mix(u_range[0], u_range[1], .5), 1.0), wfn(path[-1]), g)
    for r0, r1 in zip(rings, rings[1:]):
        for i in range(5):
            k = (i + 1) % 5
            sub.faces.append((r0[i], r0[k], r1[k], r1[i]))
    for i in range(5):
        sub.faces.append((rings[-1][i], rings[-1][(i + 1) % 5], tip))
    sub.faces.append(tuple(reversed(rings[0])))


POINTED = (.45, .92, 1.0, .88, .55, .02)
LEAF = (.35, .75, 1.0, .95, .62, .02)
CUT = (.50, .95, 1.0, 1.0, 1.0, .97)


def lock(sub, keys, width, wfn, thick=.0050, seg=7, shape=POINTED, blunt=False, u_range=(0, 1)):
    """One strand over the skull through (theta, h, lift[, dz]) keys."""
    ctl = []
    for k in keys:
        th = B.rad(k[0])
        ctl.append((th, row_at(th, k[1]), k[2], k[3] if len(k) > 3 else 0.0))
    path, ups = [], []
    for i in range(seg + 1):
        th, u, lift, dz = B.curve(ctl, i / seg)
        p, n = shell(th, u, lift)
        path.append((p[0], p[1], p[2] + dz))
        ups.append(n)
    hair_ribbon(sub, path, [width * s for s in shape], [thick * s for s in (.7, 1, 1, .9, .7, .3)],
                wfn, u_range, ups, blunt)


def both(fn):
    for s in (1, -1): fn(s)


HAIRLINE = [(0, .172), (30, .168), (58, .142), (80, .118), (100, .110), (122, .066), (150, .034), (180, .026)]


def hairline(deg):
    a = abs((deg + 180) % 360 - 180)
    for (a0, h0), (a1, h1) in zip(HAIRLINE, HAIRLINE[1:]):
        if a <= a1: return B.mix(h0, h1, B.smooth(a, a0, a1))
    return HAIRLINE[-1][1]


def hair_cap(sub, n=24, m=5, lift=CAP_LIFT):
    """Fitted skull cap down to the hairline; the last row dips into the skin."""
    top = shell(0, 0, lift)[0]
    g = B.new_group()
    pole = [sub.vert((0, top[1], 0), ((i + .5) / n * 4, 0.0), {"Head": 1.0}, g) for i in range(n)]
    rows = []
    for r in range(1, m + 1):
        row = []
        for i in range(n + 1):
            deg = 360.0 * (i % n) / n
            th = B.rad(deg)
            f = r / m
            p, _ = shell(th, row_at(th, hairline(deg)) * f, lift if r < m else -.0015)
            row.append(sub.vert(p, (4.0 * i / n, .5 * f), {"Head": 1.0}, g))
        rows.append(row)
    for i in range(n):
        sub.faces.append((pole[i], rows[0][i], rows[0][i + 1]))
        for a, b in zip(rows, rows[1:]):
            sub.faces.append((a[i], b[i], b[i + 1], a[i + 1]))


def _hair(): return B.Sub("Hair", "hair")


def _capped():
    s = _hair()
    hair_cap(s)
    return s


# ---------------------------------------------------------------- front hair
def _sidelock(sub, s, end=.020, width=.0125, flare=.010, blunt=False, theta=70):
    lock(sub, [(s * 48, .226, ROOT), (s * (theta - 8), .180, .012), (s * theta, .110, .014),
               (s * (theta + 1), (.110 + end) / 2, .012), (s * (theta - 3), end, flare)],
         width, B.front_hair_weights, seg=8, shape=CUT if blunt else POINTED, blunt=blunt)


def side_swept():
    h = _hair()
    w = B.front_hair_weights
    # Part on the character's right; the long sweep crosses the forehead to the left.
    for tip, end, width in ((66, .086, .0160), (50, .096, .0175), (33, .103, .0180), (15, .110, .0175),
                            (-3, .116, .0155)):
        lock(h, [(B.mix(-28, 25, (tip + 3) / 69), .234, ROOT), (B.mix(-26, 34, (tip + 3) / 69), .205, .013),
                 (tip - 13, .160, .0165), (tip, end, .0120)], width, w)
    for tip, end, width in ((-36, .106, .0150), (-54, .092, .0160), (-68, .078, .0140)):
        lock(h, [(-30 + .3 * (tip + 30), .233, ROOT), (tip * .8 - 6, .200, .012), (tip + 3, .152, .0145),
                 (tip, end, .0100)], width, w)
    # Thin overlapping accents break up the big shapes.
    lock(h, [(-26, .234, ROOT), (-20, .204, .018), (-2, .160, .0215), (24, .112, .0170)], .0075, w, .0035)
    lock(h, [(-32, .234, ROOT), (-33, .200, .016), (-28, .155, .0195), (-17, .120, .0150)], .0070, w, .0035)
    _sidelock(h, 1, .012)
    _sidelock(h, -1, .024)
    return [h]


def hime_bangs():
    h = _hair()
    w = B.front_hair_weights
    n = 9
    for i in range(n):
        th = B.mix(-54, 54, i / (n - 1))
        over = .0022 * (i % 2)
        lock(h, [(th * .9, .234, ROOT), (th, .205, .011 + over), (th, .160, .0145 + over),
                 (th, .1165 - .003 * abs(th) / 54, .0110 + over)], .0140, w, .0045, 6, CUT, True)
    for s in (1, -1):  # cheek-length cut locks in two layers
        _sidelock(h, s, .018, .0150, .012, True, 70)
        _sidelock(h, s, .010, .0135, .009, True, 86)
        lock(h, [(s * 46, .228, ROOT), (s * 58, .190, .016), (s * 61, .120, .0175), (s * 60, .040, .0135)],
             .0070, w, .0035, 7, CUT, True)
    return [h]


def center_part():
    h = _hair()
    w = B.front_hair_weights
    def side(s):
        for root, mid, tip, end, width in ((5, 15, 30, .112, .0150), (9, 27, 46, .092, .0165),
                                           (18, 42, 60, .070, .0165), (30, 56, 72, .046, .0150)):
            lock(h, [(s * root, .235, ROOT), (s * (root + mid) * .55, .207, .014), (s * mid, .165, .0170),
                     (s * (mid + tip) * .53, (.165 + end) * .5, .0150), (s * tip, end, .0090)], width, w)
        lock(h, [(s * 7, .235, ROOT), (s * 13, .205, .018), (s * 26, .160, .0215), (s * 50, .104, .0165)],
             .0070, w, .0035)
        _sidelock(h, s, .006 if s > 0 else .014, .0120)
    both(side)
    return [h]


def spiky_shonen():
    h = _hair()
    w = B.front_hair_weights
    for th, bend, end, width in ((-60, -6, .092, .0165), (-40, 7, .100, .0175), (-20, -8, .104, .0170),
                                 (0, 9, .100, .0180), (21, -6, .108, .0165), (41, 8, .097, .0175),
                                 (60, 6, .090, .0165)):
        lock(h, [(th * .8, .233, ROOT), (th, .208, .016), (th - bend * .5, .162, .0220), (th + bend, end, .0150)],
             width, w, .0065, shape=LEAF)
    # Raised second row: chunky spikes that leave the head at the tip.
    for th, bend, end, out in ((-48, -14, .146, .036), (-24, -13, .140, .038), (4, 14, .136, .038),
                               (30, 14, .142, .038), (52, 14, .150, .036)):
        lock(h, [(th * .7, .237, ROOT), (th * .9, .224, .020), (th, .190, .0310), (th + bend, end, out)],
             .0150, w, .0070, 6, LEAF)
    for s in (1, -1):
        lock(h, [(s * 52, .222, ROOT), (s * 66, .175, .013), (s * 71, .110, .0150), (s * 66, .042, .0120)],
             .0125, w, .0055, shape=LEAF)
    return [h]


def curtain():
    h = _hair()
    w = B.front_hair_weights
    def side(s):
        d = .004 if s > 0 else 0
        # Swoop away from the part, tuck in at the cheekbone and flick out again.
        for root, mid, tip, end, width in ((5, 20, 42, .092, .0165), (11, 34, 55, .066, .0175),
                                           (22, 48, 65, .040, .0170), (34, 60, 74, .014, .0150)):
            lock(h, [(s * root, .236, ROOT), (s * (root + mid) * .5, .216, .021), (s * mid, .172, .0250),
                     (s * (mid * .35 + tip * .65), (.172 + end) * .5, .0150), (s * tip, end + d, .0200)],
                 width, w, seg=8)
        lock(h, [(s * 8, .236, ROOT), (s * 17, .214, .026), (s * 32, .164, .0285), (s * 50, .115, .0190),
                 (s * 63, .078, .0250)], .0070, w, .0035)
        lock(h, [(s * 3, .235, ROOT), (s * 8, .208, .015), (s * 15, .165, .0170), (s * 27, .118, .0125)],
             .0085, w, .0040)
    both(side)
    return [h]


# ---------------------------------------------------------------- back hair
def _layer(sub, rng, n, spread, root_h, tip_h, lifts, width, drift=0.0, shape=POINTED, seg=7, thick=.0055,
           jitter=1.0, dz=0.0, converge=1.0):
    """n locks fanned over +-spread degrees around the back. lifts: middle, lower, tip.
    converge < 1 gathers the tips towards the back; drift bends them sideways."""
    for i in range(n):
        a = B.mix(-spread, spread, i / (n - 1)) if n > 1 else 0.0
        a += rng.uniform(-2.5, 2.5) * jitter
        end = tip_h(abs(a)) + rng.uniform(-.010, .010) * jitter
        bend = drift * (1 if i % 2 else -1)
        lo = a * converge
        mid = B.mix(root_h, end, .55)
        lock(sub, [(180 + a * .92, root_h, ROOT), (180 + a, B.mix(root_h, .150, .55), lifts[0]),
                   (180 + B.mix(a, lo, .5), mid, lifts[1], dz * .5),
                   (180 + lo + bend, end, lifts[2], dz)],
             width * rng.uniform(.93, 1.07), B.back_hair_weights, thick, seg, shape)


def short_bob():
    h, r = _capped(), random.Random(11)
    # Under layer closes the nape, the outer layer curls in under it.
    _layer(h, r, 8, 92, .150, lambda a: .006, (.007, .011, .000), .0200, jitter=.6)
    _layer(h, r, 11, 104, .232, lambda a: .012 + .00008 * a, (.015, .024, .006), .0190, 2, jitter=.7, seg=8)
    return [h]


def medium_layered():
    h, r = _capped(), random.Random(23)
    side = lambda a: .045 * B.smooth(a, 55, 100)
    _layer(h, r, 8, 92, .150, lambda a: -.075 + side(a), (.007, .013, .012), .0210, 4, converge=.88)
    _layer(h, r, 9, 100, .215, lambda a: -.045 + side(a), (.014, .019, .024), .0190, 6, converge=.93)
    _layer(h, r, 6, 80, .234, lambda a: .030 + .3 * side(a), (.017, .026, .031), .0170, 7)
    return [h]


def long_flowing():
    h, r = _capped(), random.Random(37)
    _layer(h, r, 7, 86, .160, lambda a: -.395 + .0006 * a, (.008, .021, .032), .0270, 4, LEAF, 8,
           converge=.48, dz=-.018)
    _layer(h, r, 8, 100, .234, lambda a: -.350 + .0010 * a, (.016, .032, .044), .0240, 7, POINTED, 9,
           converge=.53, dz=-.020)
    _layer(h, r, 4, 60, .235, lambda a: -.190, (.021, .039, .054), .0150, 9, POINTED, 7, .0045,
           converge=.70, dz=-.010)
    return [h]


def short_crop():
    h, r = _capped(), random.Random(41)
    line = lambda a: .034 + .060 * B.smooth(a, 40, 85)
    _layer(h, r, 9, 88, .130, lambda a: line(a) - .006, (.006, .009, .005), .0160, 3, LEAF, 5, jitter=.6)
    _layer(h, r, 9, 96, .205, lambda a: line(a) + .026, (.012, .016, .014), .0170, 6, LEAF, 6)
    _layer(h, r, 7, 88, .237, lambda a: .120 + .0002 * a, (.018, .023, .026), .0165, 9, LEAF, 6, .0060)
    return [h]


def wolf_cut():
    h, r = _capped(), random.Random(53)
    # Choppy volume on top, thin long tails at the nape.
    _layer(h, r, 7, 78, .130, lambda a: -.100 + .0010 * a, (.007, .010, .024), .0165, 9, POINTED, 7, converge=.86)
    _layer(h, r, 9, 100, .205, lambda a: .010 + .0003 * a, (.014, .024, .036), .0180, 9, LEAF)
    _layer(h, r, 8, 96, .237, lambda a: .098, (.022, .034, .044), .0180, 10, LEAF, 6, .0070)
    return [h]


# ---------------------------------------------------------------- accents
def _bundle(sub, axis, radii, n, width, wfn, rng, seg=10, core=True):
    """Tail made of n locks around an axis curve: they leave the tie, swell and gather again.
    The section is slightly flattened by the lens shape; lengths vary per lock."""
    for k in range(n + (1 if core else 0)):
        centre = k == n
        a0 = 2 * B.PI * k / n + rng.uniform(-.12, .12)
        end = 1.0 if centre else rng.uniform(.80, .97)
        twist = rng.uniform(-.35, .35)
        pts = [B.curve(axis, end * i / seg) for i in range(seg + 1)]
        path, ups = [], []
        for i, (p, (_, s, u)) in enumerate(zip(pts, B.frames(pts, lambda q: (.35, 0, 1)))):
            f = i / seg
            a = a0 + twist * f
            d = B.add(B.mul(s, math.cos(a)), B.mul(u, math.sin(a)))
            path.append(B.mad(p, d, 0.0 if centre else B.curve(radii, end * f)))
            ups.append(d)
        hair_ribbon(sub, path, [width * q for q in (.45, .95, 1.1, 1.0, .65, .02)],
                    [.0065 * q for q in (.8, 1, 1, .9, .6, .3)], wfn, (0, 1), ups)


def _tie(p, axis, r, half, wfn):
    """Padded hair tie around `axis` at p."""
    t = B.Sub("TopAccent", "hair")
    axis = B.norm(axis)
    B.tube(t, [B.mad(p, axis, half * k) for k in (-1, -.55, .55, 1)],
           lambda f: r * (1.0 if .2 < f < .8 else .80), wfn, n=10, up=lambda q: (.35, 0, 1))
    return t


def ahoge():
    h = _hair()
    top = B.CHIN + .245
    out = lambda p: (.25, .35, 1.0)
    hair_ribbon(h, [B.curve([(.002, top + .002, -.006), (-.004, top + .036, -.004), (.012, top + .064, .008),
                             (.040, top + .060, .024), (.056, top + .034, .034)], i / 10) for i in range(11)],
                [.0040, .0085, .0095, .0070, .0002], [.0025, .0035, .0035, .0025, .0004], B.head_weights, up=out)
    hair_ribbon(h, [B.curve([(-.002, top + .002, -.012), (-.012, top + .024, -.014), (-.028, top + .036, -.008),
                             (-.044, top + .026, .002)], i / 7) for i in range(8)],
                [.0035, .0062, .0055, .0002], [.0022, .0030, .0025, .0004], B.head_weights, up=out)
    return [h]


def _tail_both(p):
    """Centred tail: both twin-tail chains in equal parts, so it swings as one piece."""
    return B.top4(B.blend(B.tail_weights("L")(p), B.tail_weights("R")(p), .5))


def ponytail():
    h, r = _hair(), random.Random(61)
    root, n = on_head(180, .198, .010)
    tie = B.mad(root, n, .016)
    y, z = tie[1], tie[2]
    axis = [B.mad(root, n, -.004), (0, y + .012, z - .030), (0, y - .045, z - .066), (.004, y - .150, z - .070),
            (.008, y - .270, z - .054), (-.006, y - .390, z - .056)]
    _bundle(h, axis, [.007, .021, .031, .029, .019, .004], 7, .0185, _tail_both, r, 11)
    # Hair pulled over the cap into the tie.
    for th in (-150, -105, -62, 62, 105, 150):
        lock(h, [(180 + th, .196 if abs(th) > 80 else .150, ROOT), (180 + th * .62, .212, .009),
                 (180 + th * .22, .204, .012), (180, .199, .016)], .0130, B.head_weights, .0045, 6)
    return [h, _tie(tie, n, .0200, .0100, B.head_weights)]


def twintails():
    h, r = _hair(), random.Random(71)
    subs = [h]
    for s, name in ((1, "L"), (-1, "R")):
        root, n = on_head(s * 106, .172, .008)
        tie = B.mad(root, n, .014)
        x, y, z = tie
        axis = [B.mad(root, n, -.004), (x + s * .030, y + .006, z - .006), (x + s * .062, y - .070, z - .030),
                (x + s * .072, y - .190, -.098), (x + s * .062, y - .320, -.104),
                (x + s * .078, y - .440, -.092)]
        _bundle(h, axis, [.006, .017, .025, .024, .015, .003], 6, .0170, B.tail_weights(name), r, 10)
        subs.append(_tie(tie, n, .0180, .0090, B.head_weights))
    return subs


def side_braid():
    h, r = _hair(), random.Random(83)
    w = B.tail_weights("L")
    # From behind the left ear, over the collarbone, down the chest.
    axis = [(.078, B.CHIN + .085, -.052), (.094, B.CHIN + .020, -.022), (.092, B.CHIN - .050, .040),
            (.082, B.CHIN - .125, .097), (.076, B.CHIN - .200, .118), (.072, B.CHIN - .275, .112)]
    m, turns = 22, 2.75
    pts = [B.curve(axis, i / m) for i in range(m + 1)]
    fr = B.frames(pts, lambda p: (.55, 0, 1))
    for k in range(3):  # three plaits on a figure of eight
        path, ups = [], []
        for i, (p, (_, s, u)) in enumerate(zip(pts, fr)):
            f = i / m
            a = 2 * B.PI * (turns * f + k / 3)
            size = B.mix(1.0, .72, f)
            path.append(B.mad(B.mad(p, s, .0125 * size * math.sin(a)), u, .0062 * size * math.sin(2 * a)))
            ups.append(u)
        hair_ribbon(h, path, [.0095, .0105, .0100, .0090, .0070], [.0080, .0090, .0085, .0075, .0060], w,
                    (0, 1), ups, True)
    end, t = pts[-1], fr[-1][0]
    tuft = [B.mad(end, t, -.004), B.mad(end, t, .022), B.mad(end, t, .046), B.mad(end, t, .072)]
    _bundle(h, tuft, [.002, .0085, .0070, .001], 4, .0095, w, r, 5, False)
    # Hair gathered from the temple and the nape into the start of the braid.
    for th, y in ((62, .185), (88, .180), (150, .120), (178, .085)):
        lock(h, [(th, y, ROOT), (B.mix(th, 122, .45), B.mix(y, .100, .4), .011), (118, .088, .012),
                 (117, .062, .010)], .0130, B.head_weights, .0050, 6)
    return [h, _tie(end, t, .0125, .0065, w)]


# ---------------------------------------------------------------- accessories
def _acc(): return B.Sub("Accessory", "head")


def _arc(keys, n): return [B.curve(keys, i / n) for i in range(n + 1)]


def glasses():
    a = _acc()
    w, y0 = B.head_weights, B.CHIN + B.EYE_Y - .001
    plane = lambda x: .0975 - .30 * max(0.0, abs(x) - .010) - 3.2 * max(0.0, abs(x) - .036) ** 2
    def rim(s):
        path = []
        for i in range(22):
            t = -2 * B.PI * i / 22 * s
            x = s * (B.EYE_X + .0010) + .0248 * B.spow(math.cos(t), .82)
            path.append((x, y0 + .0205 * B.spow(math.sin(t), .82), plane(x)))
        B.tube(a, path, lambda f: (.0013, .0015), w, n=6, closed=True)
        # Temple: hinge, along the head, over the ear, hook behind it.
        hx = B.EYE_X + .0252
        temple = [(hx, .1050, plane(hx)), (.0755, .1070, .0580), (.0865, .1100, .0260), (.0880, .1150, -.0080),
                  (.0865, .1110, -.0270), (.0830, .0900, -.0380)]
        B.tube(a, [(s * x, B.CHIN + y, z) for x, y, z in _arc(temple, 11)],
               lambda f: (.0011, B.mix(.0019, .0015, f)), w, n=6, up=lambda p: (0, 1, 0))
    both(rim)
    B.tube(a, _arc([(-.0135, y0 + .004, plane(.0135)), (0, y0 + .0085, .1000), (.0135, y0 + .004, plane(.0135))], 6),
           lambda f: .0013, w, n=6)
    return [a]


def cat_ears():
    a = _acc()
    for s in (1, -1):
        base, _ = on_head(s * 62, .214, -.004)
        up = B.norm((s * .36, 1.0, -.02))
        front = B.norm((s * .22, 0, 1.0))
        front = B.norm(B.mad(front, up, -B.dot(front, up)))
        side = B.cross(up, front)
        rings, m, k = [], 8, 6
        for r in range(m + 1):
            t = r / m * .97
            half = .0350 * (1 - t) ** .80 * (1 + .35 * t)
            deep = .0150 * (1 - t) ** .7
            c = B.mad(B.mad(base, up, .096 * t), front, -.010 * t * t)
            ring = []
            for i in range(k + 1):      # rounded back, left rim to right rim
                q = B.PI * i / k
                ring.append(B.mad(B.mad(c, side, -half * math.cos(q)), front, -deep * math.sin(q)))
            # Front: a rolled rim, then the recess of the inner ear.
            for x, d in ((.90, .45), (.74, -.22), (0, -.62), (-.74, -.22), (-.90, .45)):
                ring.append(B.mad(B.mad(c, side, half * x), front, deep * d))
            rings.append(ring)
        # u 0-.5 fur, .5-1 inner ear, so a texture can tint the recess.
        B.loft(a, rings, B.head_weights, lambda u, v: (u, v), cap1=True)
    return [a]


def headphones():
    a = _acc()
    w = B.head_weights
    c = (0, B.CHIN + .120, -.012)
    band = []
    for i in range(23):
        t = B.mix(-8, 188, i / 22)
        band.append((.1090 * B.spow(math.cos(B.rad(t)), .92), c[1] + .1430 * B.spow(math.sin(B.rad(t)), .92), c[2]))
    out = lambda p: (p[0], p[1] - c[1] + .01, 0)
    B.tube(a, band, lambda f: (B.mix(.0085, .0140, math.sin(B.PI * f)), .0032), w, n=8, up=out)
    pad = [B.mad(p, B.norm(out(p)), -.0055) for p in band[6:17]]
    B.tube(a, pad, lambda f: (.0110 * math.sin(B.PI * B.mix(.12, .88, f)) ** .5, .0045), w, n=6, up=out)
    # Lathe profile (x, radius): cushion, groove, shell, cap.
    prof = [(.0860, .0170), (.0850, .0250), (.0885, .0335), (.0960, .0355), (.1015, .0325), (.1025, .0300),
            (.1050, .0325), (.1130, .0320), (.1180, .0265), (.1185, .0200), (.1165, .0180)]
    for s in (1, -1):
        rings = [[(s * x, B.CHIN + .088 + 1.10 * r * math.cos(2 * B.PI * i / 18), -.013 + r * math.sin(2 * B.PI * i / 18))
                  for i in range(18)] for x, r in prof]
        B.loft(a, rings, w, lambda u, v: (u, v), cap0=True, cap1=True)
    return [a]


def ribbon_bow():
    a = _acc()
    w = B.head_weights
    c, n = on_head(180, .212, .019)
    n = B.norm((0, n[1] * .55, n[2]))
    up = B.cross(n, (-1, 0, 0))
    if up[1] < 0: up = B.mul(up, -1)
    def at(x, y, z): return B.mad(B.mad((c[0] + x, c[1], c[2]), up, y), n, z)
    for s in (1, -1):
        # Loop: a wide band running out along the front and back along the rear.
        keys = [(.004, 0, .003, .0085), (.026, .008, .0165, .0190), (.054, .015, .0170, .0275),
                (.072, .018, .0020, .0300), (.054, .014, -.0110, .0265), (.026, .007, -.0090, .0180),
                (.004, 0, -.003, .0085)]
        ks = _arc(keys, 14)
        mid = (.040, .010, .002)
        rings = []
        for x, y, z, half in ks:
            d = B.norm((x - mid[0], 0, z - mid[2]))
            ring = []
            for f, t in ((-1, 0), (-.5, .0022), (.5, .0022), (1, 0), (.5, -.0022), (-.5, -.0022)):
                crease = .0022 * (1 - abs(f))   # soft fold along the middle
                ring.append(at(s * (x + d[0] * (t - crease)), y + half * f, z + d[2] * (t - crease)))
            rings.append(ring)
        B.loft(a, rings, w, lambda u, v: (u, v), cap0=True, cap1=True)
        # Tail with a swallow-tail end.
        rings = []
        for i, (x, y, z, half) in enumerate(_arc([(.003, -.002, .001, .0060), (.016, -.030, .003, .0110),
                                                  (.024, -.066, -.010, .0140), (.038, -.104, -.020, .0165)], 7)):
            notch = .014 if i == 7 else 0
            rings.append([at(s * (x + half * f), y + .25 * half * f + (notch if f == 0 else 0), z + t + (.002 if f == 0 else 0))
                          for f, t in ((-1, 0), (0, .0016), (1, 0), (0, -.0016))])
        B.loft(a, rings, w, lambda u, v: (u, v), cap0=True, cap1=True)
    B.blob(a, at(0, 0, .004), ((.0110, 0, 0), B.mul(up, .0125), B.mul(n, .0115)), w, n=10, m=6, power=.8)
    return [a]


def beret():
    a = _acc()
    roll, pitch = B.rad(-10), B.rad(-7)     # down on the character's left and at the back
    c = (0, B.CHIN + .176, -.010)
    def place(x, y, z):
        y, z = y * math.cos(pitch) - z * math.sin(pitch), y * math.sin(pitch) + z * math.cos(pitch)
        x, y = x * math.cos(roll) - y * math.sin(roll), x * math.sin(roll) + y * math.cos(roll)
        return (c[0] + x, c[1] + y, c[2] + z)
    # (scale, height, slouch towards the left): rolled band, overhang, soft crown.
    prof = [(.90, .004, 0), (.93, -.007, 0), (1.00, -.008, 0), (1.03, .001, 0), (1.01, .010, 0), (1.13, .016, .004),
            (1.23, .030, .008), (1.23, .046, .012), (1.09, .068, .013), (.78, .087, .010), (.40, .097, .005),
            (.06, .099, .001)]
    n, rings = 26, []
    for k, (r, y, slouch) in enumerate(prof):
        ring = []
        for i in range(n):
            t = 2 * B.PI * i / n
            fold = .0022 * math.sin(5 * t + .6) * B.smooth(k, 4, 6) * (1 - B.smooth(k, 8, 10))
            ring.append(place(.1030 * r * math.sin(t) + slouch, y + fold, .1130 * r * math.cos(t) - .4 * slouch))
        rings.append(ring)
    B.loft(a, rings, B.head_weights, lambda u, v: (u, v), cap1=True)
    B.tube(a, [place(.001 + .003 * i, .097 + .007 * i, 0) for i in range(3)], lambda f: B.mix(.0034, .0026, f),
           B.head_weights, n=6)
    return [a]


HAIR_FRONT_BUILDERS = {"side_swept": side_swept, "hime_bangs": hime_bangs, "center_part": center_part,
                       "spiky_shonen": spiky_shonen, "curtain": curtain}
HAIR_BACK_BUILDERS = {"short_bob": short_bob, "medium_layered": medium_layered, "long_flowing": long_flowing,
                      "short_crop": short_crop, "wolf_cut": wolf_cut}
HAIR_ACCENT_BUILDERS = {"ahoge": ahoge, "ponytail": ponytail, "twintails": twintails, "side_braid": side_braid}
ACCESSORY_BUILDERS = {"glasses": glasses, "cat_ears": cat_ears, "headphones": headphones,
                      "ribbon_bow": ribbon_bow, "beret": beret}
