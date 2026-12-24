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
    if B.V2: h += .22 * max(0.0, h - .205)  # the ball is higher than the skull the keys were set on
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
# Cross-sections as (side, out, u). LENS is the sculpted lock, WISP a cheap three-sided strand.
LENS = ((-1.0, 0.0, 0.0), (-.48, .82, .26), (.48, .82, .74), (1.0, 0.0, 1.0), (0.0, -.55, .5))
WISP = ((-1.0, 0.0, 0.0), (.10, 1.0, .5), (1.0, 0.0, 1.0))


def hair_ribbon(sub, path, widths, thicks, wfn, u_range=(0, 1), up=None, blunt=False, section=LENS, cup=0.0):
    """Tapered strand with a lens section, closed at the root and in a tip vertex.

    widths / thicks: half width and half thickness keys, spread evenly from root to tip. `up` is
    the outward direction: one vector per path point, or a function of the point (default: away
    from the head's axis). blunt: cut end instead of a point. cup: how far the edges bend inwards,
    in half widths, so that wide locks wrap around the head instead of standing off like planks.
    Triangles: 10 per path segment - 2 for LENS, 6 per segment - 2 for WISP.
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
    k = len(section)
    rings = []
    for i in range(last):
        t = B.norm(B.sub(path[i + 1], path[max(i - 1, 0)]))
        n = B.norm(B.mad(ups[i], t, -B.dot(ups[i], t)), (0, 0, 1))
        side = B.cross(t, n)
        v = dist[i] / dist[-1]
        w, th = max(B.curve(widths, v), .0008), max(B.curve(thicks, v), .0005)
        ring = []
        for sx, sy, su in section:
            p = B.mad(B.mad(path[i], side, w * sx), n, th * sy - cup * w * sx * sx)
            ring.append(sub.vert(p, (B.mix(u_range[0], u_range[1], su), v), wfn(p), g))
        rings.append(ring)
    tip = sub.vert(path[-1], (B.mix(u_range[0], u_range[1], .5), 1.0), wfn(path[-1]), g)
    for r0, r1 in zip(rings, rings[1:]):
        for i in range(k):
            sub.faces.append((r0[i], r0[(i + 1) % k], r1[(i + 1) % k], r1[i]))
    for i in range(k):
        sub.faces.append((rings[-1][i], rings[-1][(i + 1) % k], tip))
    sub.faces.append(tuple(reversed(rings[0])))


# Width profiles, root to tip.
FEATHER = (.40, .84, 1.0, .98, .82, .50, .02)              # long soft taper
POINTED = (.45, .92, 1.0, .88, .55, .02)
LEAF = (.35, .75, 1.0, .95, .62, .02)                      # chunky spike
HIME = (.40, .76, .94, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, .97, .80, .02)  # full width, then a short crisp point
FINE = (.35, .80, 1.0, .96, .78, .46, .02)                 # wisps
THICK = (.7, 1, 1, .9, .7, .3)


def lock(sub, keys, width, wfn, thick=.0052, seg=7, shape=FEATHER, u_range=(0, 1), section=LENS, cup=.15,
         crisp=.30):
    """One strand over the skull through (theta, h, lift[, dz]) keys. crisp > 0 moves path points
    towards the tip, where the outline bends most."""
    ctl = []
    for k in keys:
        th = B.rad(k[0])
        ctl.append((th, row_at(th, k[1]), k[2], k[3] if len(k) > 3 else 0.0))
    path, ups = [], []
    for i in range(seg + 1):
        f = i / seg
        th, u, lift, dz = B.curve(ctl, f + crisp * f * (1 - f))
        p, n = shell(th, u, lift)
        path.append((p[0], p[1], p[2] + dz))
        ups.append(n)
    hair_ribbon(sub, path, [width * s for s in shape], [thick * s for s in THICK], wfn, u_range, ups,
                section=section, cup=cup)


def wisp(sub, keys, width, wfn, seg=6, u=.3, thick=.0032):
    """Fine single strand; u selects the part of the hair texture it shows."""
    lock(sub, keys, width, wfn, thick, seg, FINE, (u, u + .35), WISP, .10)


def feathered(sub, keys, width, wfn, splits=(), **kw):
    """Lock whose tip feathers out. splits: (theta offset, height offset, width factor) of the
    strands that run hidden inside the lock and leave it towards the tip."""
    lock(sub, keys, width, wfn, **kw)
    m = len(keys) - 1
    for j, (dth, dh, k) in enumerate(splits):
        path = [(q[0] + dth * (i / m) ** 1.5, q[1] + dh * (i / m) ** 2, q[2] - (.0012 if 0 < i < m else 0)) +
                tuple(q[3:]) for i, q in enumerate(keys)]
        wisp(sub, path, width * k, wfn, min(kw.get("seg", 7), 7), (.12 + .37 * j) % .65)


def both(fn):
    for s in (1, -1): fn(s)


HAIRLINE = [(0, .172), (30, .168), (58, .142), (80, .118), (100, .110), (122, .066), (150, .034), (180, .026)]


def hairline(deg):
    a = abs((deg + 180) % 360 - 180)
    for (a0, h0), (a1, h1) in zip(HAIRLINE, HAIRLINE[1:]):
        if a <= a1: return B.mix(h0, h1, B.smooth(a, a0, a1))
    return HAIRLINE[-1][1]


CROWN_ROWS = (.45, 1.0, 1.75)  # closely spaced, or the skull's crown would pierce the cap


def hair_cap(sub, n=24, m=4, lift=CAP_LIFT):
    """Fitted skull cap down to the hairline, slightly domed at the crown; the last row dips into
    the skin."""
    dome = lambda u: lift + .0018 * (1 - B.smooth(u, 0, 2.4))
    top = shell(0, 0, dome(0))[0]
    g = B.new_group()
    pole = [sub.vert((0, top[1], 0), ((i + .5) / n * 4, 0.0), {"Head": 1.0}, g) for i in range(n)]
    rows = []
    for r in range(len(CROWN_ROWS) + m):
        row = []
        for i in range(n + 1):
            deg = 360.0 * (i % n) / n
            th = B.rad(deg)
            limit = row_at(th, hairline(deg))
            k = r - len(CROWN_ROWS) + 1
            u = CROWN_ROWS[r] if k <= 0 else B.mix(CROWN_ROWS[-1], limit, k / m)
            p, _ = shell(th, u, dome(u) if k < m else -.0015)
            row.append(sub.vert(p, (4.0 * i / n, .5 * u / limit), {"Head": 1.0}, g))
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
# Forehead landmarks (height over the chin): hairline .172, brows .134-.138, upper lashes .116.
# Locks swell away from the forehead above the brows and end in a point next to the lashes, so
# skin and brows show in the notches between two tips.
def _cheek(sub, s, end, theta=68, width=.0135, tuck=-.003, shape=FEATHER, splits=(), seg=8, under=0.0):
    """Face-framing lock: down the temple, then curving in along the cheekbone and the jaw. under:
    how far it lies below the other layers."""
    feathered(sub, [(s * 46, .231, ROOT), (s * (theta - 9), .190, .0125 - under), (s * (theta + 1), .132, .0165 - under),
                    (s * (theta + 2), B.mix(.132, end, .55), .0115), (s * (theta - 5), end, tuck)],
              width, B.front_hair_weights, [(s * a, b, c) for a, b, c in splits], seg=seg, shape=shape)


def _cheek_wisp(sub, s, end, theta=57, turn=-9, width=.0048, u=.2):
    """Loose strand in front of the cheek; `turn` bends the tip towards the face."""
    wisp(sub, [(s * 40, .232, ROOT), (s * (theta - 6), .190, .0150), (s * (theta + 2), .130, .0195),
               (s * (theta + 3), B.mix(.130, end, .55), .0150), (s * (theta + turn), end, .0020)],
         width, B.front_hair_weights, 8, u)


def _sweep(root, tip, end, belly=.0190, rise=.0125, turn=0.0):
    """Keys of an S-curved bang: it leaves the part, crosses the forehead and drops into the tip."""
    at = lambda f: B.mix(root, tip, f)
    return [(root, .2385, ROOT), (at(.18), .213, .0125), (at(.50), B.mix(.213, end, .40), belly),
            (at(.88), B.mix(.213, end, .76), belly - .0015), (tip + turn, end, rise)]


def side_swept():
    h = _hair()
    w = B.front_hair_weights
    # Part on the character's right; the long sweep crosses the forehead to the left.
    for root, tip, end, width, splits in (
            (27, 69, .070, .0160, ((8, -.012, .40),)), (16, 53, .089, .0172, ((-8, .012, .42), (6, -.010, .30))),
            (4, 36, .1015, .0178, ((8, -.005, .40),)), (-8, 19, .1090, .0165, ((-7, .011, .42),)),
            (-20, -3, .1165, .0152, ((7, -.006, .40),))):
        feathered(h, _sweep(root, tip, end), width, w, splits)
    for root, tip, end, width, splits in ((-28, -32, .1050, .0150, ((8, .010, .40),)),
                                          (-35, -51, .0890, .0168, ((-7, -.012, .42),)),
                                          (-43, -69, .0700, .0140, ())):
        feathered(h, _sweep(root, tip, end, .0170, .0105), width, w, splits)
    # Fine strands laid over the big shapes, across their direction.
    wisp(h, _sweep(-25, 27, .1085, .0245, .0190, 2), .0062, w, 7, .1)
    wisp(h, _sweep(-14, 45, .0930, .0245, .0180), .0055, w, 7, .5)
    wisp(h, _sweep(-31, -19, .1140, .0225, .0170, -3), .0055, w, 7, .3)
    _cheek(h, 1, .006, 70, .0125, splits=((-7, .018, .42),))
    _cheek(h, -1, .020, 71, .0130, splits=((-7, -.016, .42),))
    _cheek_wisp(h, 1, .040, 60, -8)
    _cheek_wisp(h, -1, .050, 61, -10, u=.5)
    return [h]


def hime_bangs():
    h = _hair()
    w = B.front_hair_weights
    # A soft arc of uneven locks. They lean together in twos and threes, so that narrow partings open
    # between the groups: theta, half width, height of the tip, lean of the tip, layer, outline.
    for th, width, end, lean, over, shape, splits in (
            (-60, .0138, .1020, -1.5, 0, HIME, ()), (-48, .0146, .1085, 1.0, 1, HIME, ((-7, .010, .34),)),
            (-35, .0136, .1140, 2.5, 0, FEATHER, ()), (-18, .0150, .1140, -2.0, 1, HIME, ()),
            (-6, .0136, .1185, -1.0, 0, HIME, ()), (6, .0144, .1155, 1.5, 1, FEATHER, ((-7, .012, .36),)),
            (22, .0136, .1180, -1.0, 0, HIME, ()), (33, .0148, .1135, -2.0, 1, HIME, ((7, .010, .34),)),
            (47, .0140, .1090, 3.0, 0, FEATHER, ()), (60, .0142, .1010, 1.0, 1, HIME, ())):
        lift = .0026 * over
        feathered(h, [(th * .86, .2385, ROOT), (th * .97, .211, .0115 + lift), (th - lean * .45, .172, .0170 + lift),
                      (th - lean * .10, .140, .0165 + lift), (th + lean, end, .0112 + lift)],
                  width, w, splits, shape=shape, thick=.0050, seg=8, crisp=.50)
    # Stray strands in front of two of the partings.
    wisp(h, [(-17, .2385, ROOT), (-20, .210, .0170), (-23, .170, .0225), (-20, .138, .0215), (-15, .1085, .0160)],
         .0050, w, 7, .2)
    wisp(h, [(20, .2385, ROOT), (21, .210, .0165), (20, .170, .0220), (23, .140, .0210), (30, .1120, .0160)],
         .0046, w, 7, .5)
    for s in (1, -1):  # hime sidelocks: cheek and jaw length, with wisps escaping towards the cheek
        d = .006 if s > 0 else 0
        _cheek(h, s, .010 - d, 70, .0158, -.001, HIME, ((-8, .016, .32), (6, -.016, .34)), 9)
        _cheek(h, s, -.014 + d, 85, .0140, .003, HIME, ((-6, -.012, .36),), 8, .0055)
        _cheek_wisp(h, s, .044 + d, 60, -10, .0046, .2 if s > 0 else .5)
    return [h]


def center_part():
    h = _hair()
    w = B.front_hair_weights
    def side(s):
        d = 0 if s > 0 else 1   # the right side hangs a little shorter and wider
        # Two drapes fall from the part, clear the brows in an arch and turn down at the temple.
        for root, tip, end, width, splits in (
                (4, 33 + 2 * d, .1100, .0145, ((-8, .012, .40),)), (8, 48 - d, .0890 + .004 * d, .0166, ((-7, .014, .40),)),
                (17, 61, .0650, .0166, ((6, -.014, .38),)), (29, 73, .0420 + .006 * d, .0150, ())):
            keys = _sweep(root, tip, end, .0195, .0105, -2)
            keys[2] = (B.mix(root, tip, .42),) + keys[2][1:]
            feathered(h, [(s * k[0],) + k[1:] for k in keys], width, w, [(s * a, b, c) for a, b, c in splits], seg=8)
        wisp(h, [(s * 5, .2385, ROOT), (s * 10, .212, .0175), (s * 23, .172, .0240), (s * 41, .128, .0215),
                 (s * 47, .088 + .008 * d, .0140)], .0058, w, 7, .15 + .3 * d)
        # Baby hair next to the part.
        wisp(h, [(s * 2, .2385, ROOT), (s * 5, .212, .0125), (s * (10 + 2 * d), .176, .0160), (s * 18, .146, .0160),
                 (s * (20 + 3 * d), .1190 + .007 * d, .0125)], .0044, w, 7, .5)
        _cheek(h, s, -.002 + .012 * d, 70, .0122, splits=((-8, .020, .42),))
        _cheek_wisp(h, s, .030 + .012 * d, 61, -10, .0046, .4 - .2 * d)
    both(side)
    return [h]


def spiky_shonen():
    h = _hair()
    w = B.front_hair_weights
    # Lower row: chunky locks swinging to alternating sides, open notches over the brows.
    for th, bend, end, width, splits in (
            (-61, -8, .083, .0158, ()), (-42, 9, .0985, .0172, ((-11, .014, .42),)), (-21, -8, .1060, .0166, ()),
            (-3, 10, .0990, .0176, ((-10, .014, .42),)), (19, -7, .1110, .0156, ()),
            (38, 9, .0960, .0174, ((-11, .013, .42),)), (59, 8, .0860, .0160, ())):
        feathered(h, [(th * .74, .2385, ROOT), (th * .96, .212, .0150), (th - bend * .55, .172, .0225),
                      (th - bend * .05, .134, .0215), (th + bend, end, .0145)],
                  width, w, splits, thick=.0066, shape=LEAF)
    # Raised second row: spikes that leave the head and flick up at the tip.
    for th, bend, end, out, width in ((-50, -17, .150, .040, .0142), (-27, -14, .141, .041, .0154),
                                      (-1, 15, .137, .040, .0156), (26, 14, .146, .042, .0148),
                                      (49, 17, .154, .040, .0138)):
        lock(h, [(th * .62, .2400, ROOT), (th * .86, .2270, .0180), (th - bend * .20, .200, .0295),
                 (th + bend * .35, .172, .0350), (th + bend, end, out)], width, w, .0074, 7, LEAF)
    for th, bend, end, u in ((-36, 12, .128, .1), (12, -13, .125, .5)):   # thin spikes between the rows
        wisp(h, [(th * .7, .2390, ROOT), (th, .216, .0200), (th - bend * .3, .176, .0290), (th + bend, end, .0290)],
             .0070, w, 6, u, .0045)
    for s in (1, -1):
        feathered(h, [(s * 50, .228, ROOT), (s * 65, .182, .0130), (s * 72, .122, .0165), (s * 71, .072, .0125),
                      (s * 63, .034 + .008 * s, .0060)], .0128, w, [(s * 9, .016, .45)], thick=.0058, shape=LEAF)
    return [h]


def curtain():
    h = _hair()
    w = B.front_hair_weights
    def side(s):
        d = 0 if s > 0 else 1
        # Swoop up and away from the part, tuck in at the cheekbone and flick out again.
        for root, mid, tip, end, width, splits in (
                (4, 21, 43, .0900, .0160, ((-8, .012, .40),)), (10, 35, 56, .0640 + .005 * d, .0172, ((-7, .014, .38),)),
                (21, 49, 66, .0370, .0168, ((-8, .013, .38),)), (33, 61, 75, .0100 + .008 * d, .0148, ((6, .016, .40),))):
            feathered(h, [(s * root, .2390, ROOT), (s * B.mix(root, mid, .45), .2190, .0195), (s * mid, .176, .0255),
                          (s * B.mix(mid, tip, .72), B.mix(.176, end, .52), .0165),
                          (s * (tip - 3), B.mix(.176, end, .84), .0120), (s * (tip + 2), end, .0215)],
                      width, w, [(s * a, b, c) for a, b, c in splits], seg=8)
        wisp(h, [(s * 7, .2390, ROOT), (s * 16, .217, .0245), (s * 32, .170, .0300), (s * 49, .122, .0215),
                 (s * 56, .092, .0170), (s * 65, .068 + .008 * d, .0265)], .0056, w, 8, .15 + .3 * d)
        lock(h, [(s * 50, .230, ROOT), (s * 70, .184, .0120), (s * 80, .128, .0160), (s * 82, .078, .0125),
                 (s * 79, .046 + .008 * d, .0180)], .0140, w)
        # Short strands falling from the part soften the opening.
        wisp(h, [(s * 2, .2385, ROOT), (s * 6, .212, .0140), (s * 14, .172, .0185), (s * 24, .140, .0165),
                 (s * (25 + 3 * d), .1130 + .008 * d, .0125)], .0056, w, 7, .5)
        _cheek_wisp(h, s, .024 + .012 * d, 63, -11, .0048, .2 + .3 * d)
    both(side)
    return [h]


# ---------------------------------------------------------------- back hair
def _layer(sub, rng, n, spread, root_h, tip_h, lifts, width, drift=0.0, shape=FEATHER, seg=7, thick=.0056,
           jitter=1.0, dz=0.0, converge=1.0, split=0.0, fine=False, lean=0.0, wave=.30):
    """n locks fanned over +-spread degrees around the back.

    lifts: clearance at evenly spaced heights from below the crown to the tip; the last one flares
    or curls the tip. converge < 1 gathers the tips towards the back. drift: amplitude in degrees
    of the sideways sweep, wave: how much of an S it is, lean: common sideways offset of the tips.
    split: share of the locks with a feathered tip. fine: wisps instead of full locks."""
    m = len(lifts)
    for i in range(n):
        a = B.mix(-spread, spread, i / (n - 1)) if n > 1 else 0.0
        a += rng.uniform(-2.5, 2.5) * jitter
        end = tip_h(abs(a)) + rng.uniform(-.013, .013) * jitter
        sway = drift * rng.uniform(.6, 1.15) * (1 if i % 2 else -1)
        puff = rng.uniform(.90, 1.10)
        keys = [(180 + a * .90, root_h, ROOT)]
        if root_h > .23: keys.append((180 + a * .96, .222, lifts[0] * .72))   # round the crown
        for j, lift in enumerate(lifts):
            f = j / (m - 1)
            s = f ** 1.4 - wave * math.sin(2 * B.PI * f)
            keys.append((180 + B.mix(a, a * converge, f) + sway * s + lean * f * f,
                         B.mix(B.mix(root_h, .150, .55), end, f), lift * (puff if j else 1), dz * f))
        wd = width * rng.uniform(.86, 1.10)
        if fine:
            wisp(sub, keys, wd, B.back_hair_weights, seg, rng.uniform(0, .65), thick)
        else:
            out = 1 if rng.random() < .5 else -1
            splits = [(out * rng.uniform(5, 8) * (1 if m < 5 else .75), rng.uniform(-.016, .018), .40)] \
                if rng.random() < split else []
            feathered(sub, keys, wd, B.back_hair_weights, splits, thick=thick, seg=seg, shape=shape, crisp=.12)


def short_bob():
    h, r = _capped(), random.Random(11)
    # Shadow layer closing the nape, a rounded shell curling in under the jaw, loose strands on top.
    _layer(h, r, 8, 96, .178, lambda a: .004 + .00006 * a, (.0060, .0120, .0125, -.0020), .0225, 2, HIME, 5, jitter=.6)
    _layer(h, r, 11, 105, .2400, lambda a: .006 + .00010 * a, (.0140, .0205, .0225, .0040), .0190, 3, HIME, 9,
           .0062, .7, split=.3)
    _layer(h, r, 5, 84, .2400, lambda a: .020, (.0205, .0265, .0275, .0130), .0060, 5, seg=8, thick=.0034, fine=True)
    return [h]


def medium_layered():
    h, r = _capped(), random.Random(23)
    side = lambda a: .045 * B.smooth(a, 55, 100)
    _layer(h, r, 7, 90, .178, lambda a: -.078 + side(a), (.0060, .0120, .0130, .0100), .0225, 4, seg=6, converge=.88)
    _layer(h, r, 9, 101, .2380, lambda a: -.050 + side(a), (.0130, .0190, .0195, .0290), .0190, 5, seg=8,
           converge=.93, split=.3)
    _layer(h, r, 6, 80, .2405, lambda a: .028 + .3 * side(a), (.0165, .0235, .0245, .0340), .0172, 6, FEATHER, 7,
           split=.3, wave=.15)
    _layer(h, r, 5, 84, .2400, lambda a: -.030 + side(a), (.0215, .0275, .0280, .0370), .0058, 6, seg=7,
           thick=.0034, fine=True)
    return [h]


def long_flowing():
    h, r = _capped(), random.Random(37)
    _layer(h, r, 7, 94, .178, lambda a: -.385 + .0006 * a, (.0055, .0155, .022, .027, .030), .0275, 3, LEAF, 7,
           converge=.48, dz=-.018)
    _layer(h, r, 8, 101, .2400, lambda a: -.345 + .0010 * a, (.0145, .0245, .0310, .0320, .0500), .0240, 5, FEATHER, 10,
           converge=.53, dz=-.020, split=.3, lean=2)
    _layer(h, r, 4, 62, .2405, lambda a: -.200 - .0008 * a, (.0180, .0300, .0385, .0400, .0580), .0158, 6, FEATHER, 9,
           .0048, converge=.66, dz=-.014, lean=3)
    _layer(h, r, 4, 84, .2400, lambda a: -.290 + .0012 * a, (.0210, .0305, .0370, .0385, .0590), .0062, 7, seg=9,
           thick=.0036, converge=.56, dz=-.018, fine=True)
    return [h]


def short_crop():
    h, r = _capped(), random.Random(41)
    line = lambda a: .034 + .060 * B.smooth(a, 40, 85)
    _layer(h, r, 9, 88, .176, lambda a: line(a) - .008, (.006, .010, .004), .0165, 2, LEAF, 5, jitter=.6, wave=.05)
    _layer(h, r, 9, 97, .215, lambda a: line(a) + .020, (.0120, .0165, .0155, .0185), .0172, 4, LEAF, 6, split=.3,
           wave=.05)
    _layer(h, r, 8, 92, .2400, lambda a: .112 + .0002 * a, (.0165, .0220, .0265), .0168, 7, LEAF, 7, .0064, wave=.05)
    _layer(h, r, 5, 74, .2405, lambda a: .092, (.0185, .0250, .0320), .0064, 9, seg=6, thick=.0040, fine=True,
           wave=.05)
    return [h]


def wolf_cut():
    h, r = _capped(), random.Random(53)
    # Choppy volume on top, thin long tails at the nape.
    _layer(h, r, 7, 78, .176, lambda a: -.108 + .0011 * a, (.007, .011, .010, .028), .0165, 6, FEATHER, 6,
           converge=.84, split=.2)
    _layer(h, r, 9, 107, .215, lambda a: .004 + .0003 * a, (.0140, .0215, .0220, .0360), .0182, 6, LEAF, 6, split=.3,
           wave=.12)
    _layer(h, r, 8, 96, .2405, lambda a: .096, (.0190, .0295, .0420), .0178, 8, LEAF, 7, .0070, wave=.05)
    _layer(h, r, 5, 62, .2000, lambda a: -.055, (.0140, .0205, .0215, .0360), .0058, 7, seg=6, thick=.0034,
           converge=.84, fine=True)
    return [h]


# ---------------------------------------------------------------- accents
def _transported(pts, up=(.35, 0, 1)):
    """(side, up) per path point without twist: a fixed up vector would spin the section where a
    tail turns from pointing out of the head to hanging down."""
    out, u = [], up
    for i in range(len(pts)):
        t = B.norm(B.sub(pts[min(i + 1, len(pts) - 1)], pts[max(i - 1, 0)]))
        u = B.norm(B.mad(u, t, -B.dot(u, t)), (0, 0, 1))
        out.append((B.cross(t, u), u))
    return out


def _bundle(sub, axis, radii, n, width, wfn, rng, seg=10, core=True, wisps=0, ends=(.78, .98)):
    """Tail made of n locks around an axis curve: they leave the tie, swell and part at the tips,
    which end at different lengths. radii: distance of the locks from the axis, root to tip.
    wisps: extra fine strands on the outside."""
    total = n + wisps + (1 if core else 0)
    for k in range(total):
        centre, fine = k == total - 1 and core, n <= k < n + wisps
        a0 = 2 * B.PI * (k / n if not fine else (k - n + .5) / wisps) + rng.uniform(-.15, .15)
        end = 1.0 if centre else rng.uniform(*ends)
        twist = rng.uniform(.25, .75)            # all locks wind the same way round the tail
        grow = 0.0 if centre else 1.12 if fine else 1.0
        path, ups = [], []
        ts = [end * (f + .08 * f * (1 - f)) for f in (i / seg for i in range(seg + 1))]
        pts = [B.curve(axis, t) for t in ts]
        for t, p, (s, u) in zip(ts, pts, _transported(pts)):
            a = a0 + twist * t / end
            d = B.add(B.mul(s, math.cos(a)), B.mul(u, math.sin(a)))
            path.append(B.mad(p, d, grow * B.curve(radii, t)))
            ups.append(d)
        if fine:
            u0 = rng.uniform(0, .65)
            hair_ribbon(sub, path, [width * .34 * q for q in FINE], [.0036 * q for q in THICK], wfn, (u0, u0 + .35),
                        ups, section=WISP, cup=.1)
        else:
            wd = width * (rng.uniform(.88, 1.12) if n > 4 else 1)
            hair_ribbon(sub, path, [wd * q for q in (.40, .86, 1.08, 1.08, .92, .56, .02)],
                        [.0068 * q for q in (.7, 1, 1, .9, .6, .3)], wfn, (0, 1), ups, cup=.18)


def _tie(p, axis, r, half, wfn, n=12):
    """Padded hair tie around `axis` at p; its ends close on the hair."""
    t = B.Sub("TopAccent", "hair")
    axis = B.norm(axis)
    B.tube(t, [B.mad(p, axis, half * k) for k in (-1, -.72, 0, .72, 1)],
           lambda f: r * (.70 + .30 * math.sin(B.PI * f) ** .55), wfn, n=n, up=lambda q: (.35, 0, 1))
    return t


def ahoge():
    h = _hair()
    top = B.CHIN + .247
    out = lambda p: (.25, .35, 1.0)
    # A springy S: up, over the forehead, and the tip flicks up again.
    hair_ribbon(h, [B.curve([(.000, top - .002, -.008), (-.007, top + .024, -.012), (-.001, top + .052, -.004),
                             (.021, top + .067, .013), (.043, top + .055, .030), (.055, top + .034, .039),
                             (.069, top + .029, .046)], i / 12) for i in range(13)],
                [.0032, .0062, .0084, .0090, .0072, .0042, .0002], [.0026, .0036, .0038, .0032, .0022, .0004],
                B.head_weights, up=out, cup=.12)
    hair_ribbon(h, [B.curve([(-.002, top - .002, -.013), (-.010, top + .019, -.018), (-.024, top + .034, -.014),
                             (-.039, top + .030, -.004), (-.049, top + .017, .003)], i / 8) for i in range(9)],
                [.0028, .0054, .0060, .0040, .0002], [.0022, .0030, .0028, .0018, .0004], B.head_weights, up=out,
                cup=.12)
    hair_ribbon(h, [B.curve([(.003, top - .002, -.010), (.010, top + .017, -.013), (.022, top + .027, -.010),
                             (.033, top + .023, -.004)], i / 6) for i in range(7)],
                [.0020, .0034, .0028, .0002], [.0016, .0024, .0018, .0004], B.head_weights, up=out, section=WISP)
    return [h]


def _tail_both(p):
    """Centred tail: both twin-tail chains in equal parts, so it swings as one piece."""
    return B.top4(B.blend(B.tail_weights("L")(p), B.tail_weights("R")(p), .5))


def ponytail():
    h, r = _hair(), random.Random(61)
    root, n = on_head(180, .200, .012)
    tie = B.mad(root, n, .015)
    y, z = tie[1], tie[2]
    # Springs up from the tie, falls in an S and flicks out at the end.
    axis = [B.mad(root, n, -.004), (0, y + .014, z - .024), (0, y + .008, z - .054), (.002, y - .030, z - .078),
            (.005, y - .100, z - .086), (.009, y - .185, z - .070), (.009, y - .265, z - .054),
            (0, y - .335, z - .058), (-.018, y - .395, z - .086)]
    _bundle(h, axis, [.0045, .0115, .0205, .0275, .0300, .0285, .0225, .0150, .0100], 7, .0182, _tail_both, r, 12,
            wisps=4)
    # Hair pulled over the cap into the tie.
    for th in (-152, -108, -64, 64, 108, 152):
        lock(h, [(180 + th, .198 if abs(th) > 80 else .150, ROOT), (180 + th * .62, .213, .0190),
                 (180 + th * .24, .208, .0215), (180 + th * .02, .201, .0215)], .0132, B.head_weights, .0048, 6,
             (.5, 1, 1, .9, .7, .4), crisp=0)
    return [h, _tie(tie, n, .0172, .0100, B.head_weights)]


def twintails():
    h, r = _hair(), random.Random(71)
    subs = [h]
    for s, name in ((1, "L"), (-1, "R")):
        root, n = on_head(s * 106, .174, .010)
        tie = B.mad(root, n, .013)
        x, y, z = tie
        d = .012 if s > 0 else 0        # the tails are not exact mirror images
        axis = [B.mad(root, n, -.004), (x + s * .024, y + .010, z - .004), (x + s * .050, y - .004, z - .012),
                (x + s * .068, y - .055, z - .028), (x + s * .074, y - .135, z - .050), (x + s * .070, y - .225, -.106),
                (x + s * .058, y - .312, -.112), (x + s * .062, y - .392, -.103), (x + s * .090, y - .450 + d, -.086)]
        _bundle(h, axis, [.0040, .0100, .0170, .0230, .0250, .0240, .0190, .0125, .0085], 6, .0166,
                B.tail_weights(name), r, 11, wisps=2)
        for th, y0 in ((58, .200), (150, .196)):    # combed over the cap into the tie
            lock(h, [(s * th, y0, ROOT), (s * B.mix(th, 106, .45), .194, .0195), (s * B.mix(th, 106, .80), .181, .0225),
                     (s * 106, .175, .0215)], .0120, B.head_weights, .0046, 5, (.5, 1, 1, .9, .7, .4), crisp=0)
        subs.append(_tie(tie, n, .0158, .0090, B.head_weights))
    return subs


def side_braid():
    h, r = _hair(), random.Random(83)
    w = B.tail_weights("L")
    # From behind the left ear, over the collarbone, down the chest; the end swings outwards.
    axis = [(.078, B.CHIN + .085, -.052), (.096, B.CHIN + .020, -.022), (.094, B.CHIN - .050, .042),
            (.081, B.CHIN - .125, .099), (.072, B.CHIN - .200, .119), (.076, B.CHIN - .275, .113)]
    m, turns = 24, 2.75
    pts = [B.curve(axis, i / m) for i in range(m + 1)]
    fr = B.frames(pts, lambda p: (.55, 0, 1))
    for k in range(3):  # three plaits on a figure of eight, fullest below the shoulder
        path, ups = [], []
        for i, (p, (_, s, u)) in enumerate(zip(pts, fr)):
            f = i / m
            a = 2 * B.PI * (turns * f + k / 3)
            size = B.curve((.92, 1.08, 1.04, .90, .62), f)
            path.append(B.mad(B.mad(p, s, .0128 * size * math.sin(a)), u, .0066 * size * math.sin(2 * a)))
            ups.append(u)
        hair_ribbon(h, path, [.0095, .0112, .0108, .0094, .0060], [.0082, .0098, .0094, .0080, .0054], w,
                    (0, 1), ups, True, cup=.12)
    end, t = pts[-1], fr[-1][0]
    tuft = [B.mad(end, t, -.004), B.mad(end, t, .020), B.add(B.mad(end, t, .046), (.004, 0, .003)),
            B.add(B.mad(end, t, .078), (.014, 0, .010))]
    _bundle(h, tuft, [.0015, .0085, .0080, .0045], 5, .0088, w, r, 6, False, 2, (.70, 1.0))
    # Strands working loose from the plait.
    for i0, dx, dz, dy in ((7, .016, .012, -.052), (14, -.015, .014, -.046)):
        p = pts[i0]
        hair_ribbon(h, [B.curve([p, B.add(p, (dx, dy * .35, dz)), B.add(p, (dx * 1.25, dy, dz * 1.1))], i / 5)
                        for i in range(6)], [.0030, .0036, .0024, .0002], [.0020, .0022, .0014, .0003], w, (.3, .6),
                    lambda q: (.55, 0, 1), section=WISP)
    # Hair gathered from the temple and the nape into the start of the braid.
    for th, y in ((62, .188), (88, .182), (150, .122), (178, .086)):
        lock(h, [(th, y, ROOT), (B.mix(th, 122, .45), B.mix(y, .100, .4), .0125), (118, .088, .0140),
                 (117, .062, .0110)], .0136, B.head_weights, .0054, 6, POINTED, crisp=0)
    return [h, _tie(end, t, .0112, .0068, w)]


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
        base, _ = on_head(s * 60, .213, -.004)
        up = B.norm((s * .34, 1.0, -.02))
        front = B.norm((s * .30, 0, 1.0))       # the openings turn slightly outwards
        front = B.norm(B.mad(front, up, -B.dot(front, up)))
        side = B.cross(up, front)               # towards the character's left for both ears
        rings, m, k = [], 10, 6
        for r in range(m + 1):
            t = r / m * .988
            half = .0350 * (1 - t ** 1.35) ** .82 * (1 + .16 * math.sin(B.PI * t))    # full, convex flanks
            deep = .0200 * (1 - t) ** .58
            # The ear leans back, then its tip nods forward and in towards the crown.
            c = B.mad(B.mad(base, up, .094 * t), front, -.0095 * math.sin(B.PI * .85 * t) + .0020 * t ** 3)
            c = B.mad(c, side, s * (.0050 * math.sin(B.PI * t) - .0060 * t ** 3))
            ring = []
            for i in range(k + 1):      # rounded back, left rim to right rim
                q = B.PI * i / k
                ring.append(B.mad(B.mad(c, side, -half * math.cos(q)), front, -deep * math.sin(q)))
            # Front: a soft rolled rim, then the recess of the inner ear.
            for x, d in ((.91, .40), (.74, -.16), (0, -.60), (-.74, -.16), (-.91, .40)):
                ring.append(B.mad(B.mad(c, side, half * x), front, deep * d))
            rings.append(ring)
        # u 0-.5 fur, .5-1 inner ear, so a texture can tint the recess.
        B.loft(a, rings, B.head_weights, lambda u, v: (u, v), cap1=True)
    return [a]


def fin_ears():
    """Two upright bands on the sides of the head, like the ears of a robot."""
    a = _acc()
    for s in (1, -1):
        path = _arc([(.0760, .186, .038), (.0900, .222, .036), (.1080, .262, .022), (.1170, .286, .000),
                     (.1130, .264, -.024), (.0980, .224, -.040), (.0830, .188, -.044)], 24)
        path = [(s * x, B.CHIN + y, z) for x, y, z in path]
        # Broad side outwards and a bit to the front, so it reads from there too.
        B.tube(a, path, lambda f: (.0185 * math.sin(B.PI * B.mix(.10, .90, f)) ** .45, .0050), B.head_weights, n=12,
               up=lambda p: (s, -.30, .75))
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
    if B.V2:  # a wider and higher skull
        a.pos = [(x + B.sgn(x) * .0125 * B.smooth(abs(x), 0, .080), y + .0095 * B.smooth(y - B.CHIN, .11, .23), z)
                 for x, y, z in a.pos]
    return [a]


def ribbon_bow():
    a = _acc()
    w = B.head_weights
    c, n = on_head(180, .206, .0215)
    n = B.norm((0, n[1] * .45, n[2]))
    up = B.cross(n, (-1, 0, 0))
    if up[1] < 0: up = B.mul(up, -1)
    def at(x, y, z): return B.mad(B.mad((c[0] + x, c[1], c[2]), up, y), n, z)
    for s in (1, -1):
        # Loop: a wide band running out along the front and back along the rear. It is gathered at
        # the knot, where the folds are deepest, and opens towards the outer end.
        droop = .003 if s > 0 else 0
        keys = [(.003, 0, .0030, .0070), (.021, .006, .0150, .0150), (.046, .011 - droop, .0205, .0250),
                (.069, .012 - droop, .0125, .0295), (.075, .010 - droop, -.0010, .0290),
                (.055, .009 - droop, -.0100, .0245), (.026, .005, -.0085, .0155), (.003, 0, -.0030, .0070)]
        mid = (.042, .003)
        rings = []
        for q, (x, y, z, half) in enumerate(_arc(keys, 16)):
            d = B.norm((x - mid[0], 0, z - mid[1]))
            pleat = .0042 * (1 - B.smooth(x, .008, .062))
            front, back = [], []
            for f in (-1, -.62, -.26, .10, .48, 1):
                # Pleats fan out of the knot; the free edges curl outwards a little.
                r = pleat * math.cos(3.1 * B.PI * f + .5) + .0028 * f * f * B.smooth(x, .02, .07)
                t = .0011 if abs(f) < 1 else .0003
                yy = y + half * f * (1 + .05 * f)
                front.append(at(s * (x + d[0] * (r + t)), yy, z + d[2] * (r + t)))
                back.append(at(s * (x + d[0] * (r - t)), yy, z + d[2] * (r - t)))
            rings.append(front + back[::-1])
        B.loft(a, rings, w, lambda u, v: (u, v), cap0=True, cap1=True)
        # Tail with a rippling S-curve and a swallow-tail end.
        rings, m = [], 9
        long_ = 1.10 if s > 0 else 1.0
        for i, (x, y, z, half) in enumerate(_arc([(.002, -.003, .0015, .0055), (.013, -.026, .0065, .0095),
                                                  (.021, -.054, .0010, .0120), (.027, -.084, -.0020, .0140),
                                                  (.041, -.112, .0040, .0160)], m)):
            notch = .013 if i == m else 0
            v = i / m
            front, back = [], []
            for f in (-1, -.5, 0, .5, 1):
                fold = .0034 * (1 - .45 * v) * math.cos(B.PI * f) + .0020 * math.sin(2 * B.PI * v + f)
                t = .0009 if abs(f) < 1 else .0003
                p = (s * (x + half * f), long_ * y + .28 * half * f + notch * (1 - abs(f)), z + fold)
                front.append(at(p[0], p[1], p[2] + t))
                back.append(at(p[0], p[1], p[2] - t))
            rings.append(front + back[::-1])
        B.loft(a, rings, w, lambda u, v: (u, v), cap0=True, cap1=True)
    # Knot: a pinched band with two soft creases, wrapped around the gathered middle.
    rings = []
    for j, (y, r) in enumerate(((-.0135, .62), (-.0125, .88), (-.0070, 1.0), (0, .95), (.0070, 1.0), (.0125, .88),
                                (.0135, .62))):
        ring = []
        for i in range(14):
            t = 2 * B.PI * i / 14
            k = r * (1 + .06 * math.cos(4 * t + .6))
            ring.append(at(.0098 * k * B.spow(math.cos(t), .85), y + .0010 * math.sin(t), .0010 + .0118 * k * B.spow(math.sin(t), .85)))
        rings.append(ring)
    B.loft(a, rings, w, lambda u, v: (u, v), cap0=True, cap1=True)
    return [a]


def beret():
    a = _acc()
    roll, pitch = B.rad(-13), B.rad(-8)     # down on the character's left and at the back
    c = (0, B.CHIN + .177, -.010)
    def place(x, y, z):
        y, z = y * math.cos(pitch) - z * math.sin(pitch), y * math.sin(pitch) + z * math.cos(pitch)
        x, y = x * math.cos(roll) - y * math.sin(roll), x * math.sin(roll) + y * math.cos(roll)
        return (c[0] + x, c[1] + y, c[2] + z)
    # (scale, height, slouch towards the left): rolled band, overhang, soft crown.
    prof = [(.95, .004, 0), (.995, -.007, 0), (1.05, -.0085, 0), (1.075, .001, 0), (1.045, .010, 0),
            (1.14, .0145, .005), (1.23, .026, .011), (1.255, .041, .015), (1.17, .059, .017), (.98, .074, .016),
            (.70, .086, .012), (.38, .0935, .007), (.06, .0955, .002)]
    n, rings, wide = 30, [], 1.09 if B.V2 else 1.0
    for k, (r, y, slouch) in enumerate(prof):
        soft = B.smooth(k, 4, 7) * (1 - .85 * B.smooth(k, 8, 12))
        ring = []
        for i in range(n):
            t = 2 * B.PI * i / n
            low = max(0.0, math.sin(t - .35))       # the side the felt slumps to: left, a bit to the front
            # Folds radiate from the band and fade out over the crown; the slumped side sags over it.
            fold = soft * (.0030 * math.sin(5 * t + .6) + .0018 * math.sin(8 * t + 2.0))
            sag = soft * low ** 2
            rr = r * (1 + .050 * sag) + .45 * fold / .1
            dent = -.0060 * B.smooth(k, 7, 10) * B.gauss(math.sin((t + 2.2) / 2), 0, .42) * (1 - B.smooth(k, 10, 12))
            ring.append(place(.1030 * wide * rr * math.sin(t) + slouch, y + fold - .0125 * sag + dent,
                              .1130 * wide * rr * math.cos(t) - .4 * slouch))
        rings.append(ring)
    B.loft(a, rings, B.head_weights, lambda u, v: (u, v), cap1=True)
    # Stalk with a slight bend.
    B.tube(a, [place(.002 + .0016 * i + .0010 * i * i, .0945 + .0056 * i, -.0008 * i) for i in range(4)],
           lambda f: B.mix(.0036, .0026, f), B.head_weights, n=7)
    return [a]


HAIR_FRONT_BUILDERS = {"side_swept": side_swept, "hime_bangs": hime_bangs, "center_part": center_part,
                       "spiky_shonen": spiky_shonen, "curtain": curtain}
HAIR_BACK_BUILDERS = {"short_bob": short_bob, "medium_layered": medium_layered, "long_flowing": long_flowing,
                      "short_crop": short_crop, "wolf_cut": wolf_cut}
HAIR_ACCENT_BUILDERS = {"ahoge": ahoge, "ponytail": ponytail, "twintails": twintails, "side_braid": side_braid}
ACCESSORY_BUILDERS = {"glasses": glasses, "cat_ears": cat_ears, "fin_ears": fin_ears, "headphones": headphones,
                      "ribbon_bow": ribbon_bow, "beret": beret}
