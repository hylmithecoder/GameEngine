#!/usr/bin/env python3
"""Outfit and shoe builders for the "anime_v1" character template.

    python3 scripts/anime_template_clothes.py     # self-test: builds every part, prints triangles

TOP_BUILDERS / BOTTOM_BUILDERS / SHOES_BUILDERS map a part id to a function without arguments
that returns a list of build_anime_template.Sub (materials Top, Bottom, Shoes, TopAccent).

Garments are quad cages derived from the body rows plus an offset. After smoothing, `fit` pushes
every vertex to at least a minimum distance from the real (subdivided) body surface, so nothing
depends on hand-tuned offsets alone. Small details (lapels, pockets, belts, laces) are laid onto
the finished garment by casting horizontal rays at it (Surface.front / Surface.radial).

Layers, as distance from the skin: shirts and trousers 5-8 mm, waistbands up to 10 mm, tops from
9 mm, so any top can be worn over any bottom. Slim trousers go inside boots, cargo pants over them.
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_anime_template as B
from build_anime_template import add, sub, mul, mad, dot, cross, norm, mix, vmix, clamp, smooth, mirror

PI = math.pi

# UV cells of the TopAccent atlas; the texture baker can tint each kind of trim separately.
UV_SHIRT, UV_COLLAR = (.01, .01, .49, .49), (.51, .01, .99, .24)
UV_TIE, UV_TRIM = (.51, .26, .99, .49), (.01, .51, .99, .74)
UV_LINING, UV_CORD = (.01, .76, .49, .99), (.51, .76, .99, .99)
# Free strip under the torso / sleeve / leg islands of B.body_cage, for details in the main colour.
UV_DETAIL, UV_DETAIL2 = (.01, .92, .49, .99), (.51, .92, .99, .99)


# ---------------------------------------------------------------- surfaces
def tri_closest(p, a, b, c):
    """Closest point on a triangle, as barycentric weights (Ericson)."""
    ab, ac, ap = sub(b, a), sub(c, a), sub(p, a)
    d1, d2 = dot(ab, ap), dot(ac, ap)
    if d1 <= 0 and d2 <= 0: return 1.0, 0.0, 0.0
    bp = sub(p, b)
    d3, d4 = dot(ab, bp), dot(ac, bp)
    if d3 >= 0 and d4 <= d3: return 0.0, 1.0, 0.0
    vc = d1 * d4 - d3 * d2
    if vc <= 0 <= d1 and d3 <= 0:
        v = d1 / (d1 - d3)
        return 1 - v, v, 0.0
    cp = sub(p, c)
    d5, d6 = dot(ab, cp), dot(ac, cp)
    if d6 >= 0 and d5 <= d6: return 0.0, 0.0, 1.0
    vb = d5 * d2 - d1 * d6
    if vb <= 0 <= d2 and d6 <= 0:
        w = d2 / (d2 - d6)
        return 1 - w, 0.0, w
    va = d3 * d6 - d5 * d4
    if va <= 0 and d4 >= d3 and d5 >= d6:
        w = (d4 - d3) / ((d4 - d3) + (d5 - d6))
        return 0.0, 1 - w, w
    s = 1 / (va + vb + vc)
    return 1 - (vb + vc) * s, vb * s, vc * s


class Surface:
    """Triangle soup with smooth normals: closest point and horizontal ray queries."""
    CELL, BAND = .03, .01

    def __init__(self, points, faces):
        self.p = points
        self.t = [(f[0], f[i], f[i + 1]) for f in faces for i in range(1, len(f) - 1)]
        acc = {}
        key = [tuple(round(c, 6) for c in p) for p in points]
        for a, b, c in self.t:
            n = cross(sub(points[b], points[a]), sub(points[c], points[a]))
            for i in (a, b, c): acc[key[i]] = add(acc.get(key[i], (0, 0, 0)), n)
        self.n = [norm(acc.get(k, (0, 1, 0))) for k in key]
        self.cells, self.bands = {}, {}
        for i, t in enumerate(self.t):
            lo = [min(points[j][k] for j in t) for k in range(3)]
            hi = [max(points[j][k] for j in t) for k in range(3)]
            r = [range(math.floor(lo[k] / self.CELL), math.floor(hi[k] / self.CELL) + 1) for k in range(3)]
            for x in r[0]:
                for y in r[1]:
                    for z in r[2]: self.cells.setdefault((x, y, z), []).append(i)
            for y in range(math.floor(lo[1] / self.BAND), math.floor(hi[1] / self.BAND) + 1):
                self.bands.setdefault(y, []).append(i)

    def at(self, tri, w):
        q = n = (0.0, 0.0, 0.0)
        for i, k in zip(tri, w): q, n = mad(q, self.p[i], k), mad(n, self.n[i], k)
        return q, norm(n)

    def closest(self, p):
        """(signed distance, normal) or None when farther than a cell."""
        c = [math.floor(v / self.CELL) for v in p]
        best = None
        seen = set()
        for x in (-1, 0, 1):
            for y in (-1, 0, 1):
                for z in (-1, 0, 1): seen.update(self.cells.get((c[0] + x, c[1] + y, c[2] + z), ()))
        for i in sorted(seen):
            t = self.t[i]
            w = tri_closest(p, *(self.p[j] for j in t))
            q = tuple(sum(self.p[j][k] * w[m] for m, j in enumerate(t)) for k in range(3))
            d = B.length(sub(p, q))
            if best is None or d < best[0] - 1e-9: best = (d, t, w)
        if best is None: return None
        q, n = self.at(best[1], best[2])
        return (best[0] if dot(sub(p, q), n) >= 0 else -best[0]), n

    def ray(self, o, d):
        """Hits (distance, point, normal) of the horizontal ray o + d * s, s > 0, nearest first."""
        hits = []
        for i in self.bands.get(math.floor(o[1] / self.BAND), ()):
            a, b, c = (self.p[j] for j in self.t[i])
            e1, e2 = sub(b, a), sub(c, a)
            h = cross(d, e2)
            det = dot(e1, h)
            if abs(det) < 1e-14: continue
            s = sub(o, a)
            u = dot(s, h) / det
            q = cross(s, e1)
            v = dot(d, q) / det
            if u < -1e-6 or v < -1e-6 or u + v > 1 + 1e-6: continue
            k = dot(e2, q) / det
            if k > 0: hits.append((k,) + self.at(self.t[i], (1 - u - v, u, v)))
        return sorted(hits)

    def front(self, x, y, off=0.0, sign=1):
        """Outermost point facing +Z (sign -1: -Z) at (x, y), moved out along the normal."""
        h = self.ray((x, y, sign * 1.0), (0.0, 0.0, -1.0 * sign))
        if not h: raise ValueError("no surface at x=%.3f y=%.3f" % (x, y))
        return mad(h[0][1], h[0][2], off)

    def radial(self, theta, y, off=0.0, cz=-.004, last=False):
        """First surface seen from the body axis (0 = front, 90 degrees = left)."""
        d = (math.sin(theta), 0.0, math.cos(theta))
        h = self.ray((0.0, y, cz), d)
        if not h: raise ValueError("no surface at angle %.2f y=%.3f" % (theta, y))
        return mad(h[-1 if last else 0][1], d, off)


_body = []
def body():
    """The base body exactly as build_base() emits it (without fingers)."""
    if not _body:
        arms = [B.arm_ring(s, rz, ru) for s, rz, ru in B.ARM] + [B.arm_ring(.472, .025, .0165)]
        c = B.body_cage(B.BODY, arms, [B.leg_ring(k) for k in B.LEG] + B.foot_rings(), hand=True, foot=True)
        c.subdivide()
        _body.append(Surface(c.v, [f for f, _ in c.f]))
    return _body[0]


def inner_thigh(p): return abs(p[0]) < .022 and p[1] < .870


def fit(points, gap, surface=None):
    """Moves points out until they keep `gap` (number or function of the point) from the body.
    The touching inner thighs are left alone: the trouser legs overlap there, out of sight."""
    s = surface or body()
    out = []
    for p in points:
        if not (surface is None and inner_thigh(p)):
            for _ in range(4):
                g = gap(p) if callable(gap) else gap
                hit = s.closest(p)
                if hit is None or hit[0] >= g - 1e-5: break
                p = mad(p, hit[1], g - hit[0])
        out.append(p)
    return out


# ---------------------------------------------------------------- pieces
def sheet(sub_, rings, rect, want, closed=False, wfn=B.body_weights, flat=False, ref=-1):
    """Single-sided loft. want(point) is the wanted facing at the middle of strip `ref`."""
    a, b = (rings[ref - 1], rings[ref]) if ref < 0 else (rings[ref], rings[ref + 1])
    total, n = 0.0, len(a)
    for i in range(n if closed else n - 1):
        j = (i + 1) % n
        total += dot(cross(sub(b[j], a[i]), sub(a[j], b[i])), want(vmix(a[i], b[j], .5)))
    uv = lambda u, v: (mix(rect[0], rect[2], u), mix(rect[1], rect[3], v))
    B.loft(sub_, rings, wfn, uv, closed, flat=flat, flip=total < 0)


def outward(p): return (p[0], 0.0, p[2] + .004)
def inward(p): return mul(outward(p), -1)


def patch(sub_, surface, grid, thick, rect, wfn=B.body_weights, tuck=.0015, sign=1):
    """Thin raised panel on a garment. grid: rows of (x, y); its border is sunk into the surface."""
    m, n = len(grid), len(grid[0])
    rows = [[surface.front(x, y, thick, sign) for x, y in r] for r in grid]
    edge = lambda r: [surface.front(x, y, -tuck, sign) for x, y in r]
    # The rim sits at the same (x, y), which gives the panel a vertical wall of its own.
    full = [edge(grid[0])] + rows + [edge(grid[-1])]
    sides = [edge([grid[max(0, min(m - 1, r - 1))][k] for r in range(m + 2)]) for k in (0, n - 1)]
    full = [[sides[0][r]] + full[r] + [sides[1][r]] for r in range(m + 2)]
    sheet(sub_, full, rect, lambda p: (0, 0, sign), wfn=wfn, ref=(m + 1) // 2)


def quad_grid(tl, tr, br, bl, nu, nv):
    """Rows of (x, y) between four corners (each corner (x, y))."""
    lerp = lambda a, b, t: (mix(a[0], b[0], t), mix(a[1], b[1], t))
    return [[lerp(lerp(tl, bl, v / nv), lerp(tr, br, v / nv), u / nu) for u in range(nu + 1)]
            for v in range(nv + 1)]


def spline_ring(ctrl, n):
    """Samples the closed cubic B-spline of a control ring: the curve its cage converges to."""
    out, m = [], len(ctrl)
    for k in range(n):
        x = k * m / n
        i, f = int(x), x - int(x)
        w = ((1 - f) ** 3 / 6, (3 * f ** 3 - 6 * f * f + 4) / 6, (-3 * f ** 3 + 3 * f * f + 3 * f + 1) / 6,
             f ** 3 / 6)
        p = (0.0, 0.0, 0.0)
        for j in range(4): p = mad(p, ctrl[(i + j - 1) % m], w[j])
        out.append(p)
    return out


def band(sub_, surface, y0, y1, off, rect, n=24, wfn=B.body_weights, tuck=.002):
    """Belt / rib around the torso, laid on a garment from y0 (top) to y1."""
    prof = [(y0, -tuck), (y0, off), (y1, off), (y1, -tuck)]
    sheet(sub_, [[surface.radial(2 * PI * k / n, y, o) for k in range(n)] for y, o in prof], rect,
          outward, closed=True, wfn=wfn, ref=1)


def key_at(keys, y):
    """Linear lookup in (position, value...) tuples sorted by descending or ascending position."""
    for a, b in zip(keys, keys[1:]):
        if min(a[0], b[0]) <= y <= max(a[0], b[0]):
            t = (y - a[0]) / (b[0] - a[0])
            return tuple(mix(u, v, t) for u, v in zip(a, b))
    return min((keys[0], keys[-1]), key=lambda k: abs(k[0] - y))


BODY_KEYS = [tuple(r[k] for k in ("y", "a", "zf", "zb", "cz", "dyf", "dyb", "bust")) for r in B.BODY]


def torso(spec):
    """Rows from (y, grow[, overrides]): the body's own row at y, enlarged."""
    rows = []
    for y, g, *o in spec:
        _, a, zf, zb, cz, dyf, dyb, bust = key_at(BODY_KEYS, y)
        r = B.row(y, a + g, zf + g, zb + g, cz, dyf, dyb, bust)
        r.update(o[0] if o else {})
        rows.append(r)
    return rows


def sleeves(spec):
    """Arm rings from (distance along the arm, grow)."""
    return [B.arm_ring(s, k[1] + g, k[2] + g) for s, g in spec for k in [key_at(B.ARM, s)]]


def trousers(spec):
    """Leg rings from (y, grow)."""
    return [B.leg_ring((y,) + key_at(B.LEG, y)[1:], g) for y, g in spec]


def garment(sub_, rows, gap, wfn=B.body_weights, **kw):
    """Cage -> smooth -> fit -> emit; returns the surface for laying details on it."""
    c = B.body_cage(rows, **kw).subdivide()
    c.v = fit(c.v, gap)
    c.emit(sub_, wfn)
    return Surface(c.v, [f for f, _ in c.f])


def cuff(sub_, s0, s1, g, rect, n=12, thick=.003, wall=.004):
    """Sleeve cuff on both arms from s0 to s1 with a turned-in opening; g = grow of the sleeve."""
    prof = [(s0, g - .002), (s0 + .003, g + thick), (s1, g + thick), (s1 - .002, g + thick - wall)]
    limb_band(sub_, [spline_ring(r, n) for r in sleeves(prof)], rect)


def limb_band(sub_, rings, rect):
    """Closed loft around a left limb, mirrored to the right. Faces outwards."""
    uv = lambda u, v: (mix(rect[0], rect[2], u), mix(rect[1], rect[3], v))
    for m in (False, True):
        rr = [[mirror(p) for p in r] for r in rings] if m else rings
        B.loft(sub_, rr, B.body_weights, uv)


def neck_sheet(sub_, prof, rect, start=0.0, n=20, ref=-1, facing=outward):
    """Collars and hoods: a sheet around the neck. prof rows: (distance from the neck front, back,
    height front, back, minimum gap to the body). start > 0 opens it at the front (radians)."""
    closed = start == 0
    rings = []
    for df, db, yf, yb, gap in prof:
        ring = []
        for k in range(n if closed else n + 1):
            t = mix(start, 2 * PI - start, k / n)
            b = .5 - .5 * math.cos(t)
            p = body().radial(t, 1.336, mix(df, db, b), cz=-.012)
            ring.append((p[0], mix(yf, yb, b), p[2]))
        rings.append(fit(ring, gap))
    sheet(sub_, rings, rect, facing, closed=closed, ref=ref)


def neckband(sub_, rows, rect, side=.0035, up=.0065, n=18):
    """Rib along the neckline of a closed top."""
    path = fit(spline_ring(B.ring12(rows[0], False), n), .0095)
    B.tube(sub_, path, lambda t: (side, up), B.body_weights, rect, n=5, up=lambda p: (0, 1, 0), closed=True)


def cord(sub_, path, r, rect, n=5, wfn=B.body_weights):
    B.tube(sub_, path, lambda t: r, wfn, rect, n=n)


def shirt_front(sub_, neck, bottom, half, nu=6, nv=6, off=.0055):
    """Visible front of a shirt worn under an open jacket; follows the bare body."""
    rows = []
    for v in range(nv + 1):
        r = []
        for u in range(nu + 1):
            k = 2 * u / nu - 1
            x = k * mix(min(half, .052), half, smooth(v / nv, 0, .35))
            r.append(body().front(x, mix(neck + .020 * k * k, bottom, v / nv), off))
        rows.append(r)
    sheet(sub_, [fit(r, off - .0005) for r in rows], UV_SHIRT, lambda p: (0, 0, 1))


# ---------------------------------------------------------------- tops
def school_blazer():
    top, acc = B.Sub("Top", "body"), B.Sub("TopAccent", "body")
    gap = [(1.322, .036), (1.304, .044), (1.286, .046), (1.243, .037), (1.196, .024), (1.150, .010),
           (1.115, .0), (.930, .0), (.885, .010)]
    at = lambda y: key_at(gap, y)[1]
    spec = [(1.320, .008), (1.304, .010), (1.286, .010), (1.243, .010), (1.196, .010), (1.115, .010),
            (1.048, .010), (.985, .015), (.930, .021), (.885, .031)]
    s = garment(top, torso([(y, g, {"gap": at(y)}) for y, g in spec]), .009, open_front=True, arm_at=2,
                arms=sleeves([(.022, .011), (.090, .010), (.195, .010), (.290, .010), (.432, .012)]))
    cuff(top, .410, .443, .012, UV_DETAIL2)
    shirt_front(acc, 1.290, 1.095, .058, nu=6, nv=4)
    # Shirt collar: stand, fold, wings.
    neck_sheet(acc, [(.005, .005, 1.300, 1.316, .005), (.006, .006, 1.322, 1.346, .005),
                     (.010, .010, 1.323, 1.349, .008), (.022, .018, 1.290, 1.322, .0085)], UV_COLLAR, start=.16, n=16)
    # Blazer collar behind the neck, running into the lapels.
    neck_sheet(acc, [(.016, .012, 1.302, 1.318, .012), (.022, .016, 1.312, 1.334, .013),
                     (.036, .030, 1.296, 1.304, .0145), (.038, .032, 1.293, 1.300, .010)], UV_COLLAR, start=.80, n=14)
    for sg in (1, -1):
        grid = []
        for i in range(7):
            t = i / 6
            y = mix(1.112, 1.284, t)
            w = .034 * math.sin(PI * min(1, t * .62 + .02)) + (.006 if i == 5 else 0)
            x0 = at(y) + .004
            grid.append([(sg * (x0 + w * u / 2), y - .010 * t * u / 2) for u in range(3)])
        patch(acc, s, grid, .0035, UV_COLLAR)
        patch(top, s, quad_grid((sg * .042, .985), (sg * .088, .990), (sg * .092, .974), (sg * .044, .969), 2, 1),
              .003, UV_DETAIL)
    for y in (1.090, 1.040):
        c = s.front(.006, y, .001)
        B.blob(acc, c, ((.0065, 0, 0), (0, 0, .0030), (0, .0065, 0)), B.body_weights, UV_CORD, n=6, m=3)
    # Ribbon: knot, two loops, two tails, resting on the shirt.
    k = body().front(0, 1.276, .017)
    B.blob(acc, k, ((.0085, 0, 0), (0, .0085, 0), (0, 0, .0065)), B.body_weights, UV_TIE, n=6, m=4, power=.8)
    for sg in (1, -1):
        B.blob(acc, add(k, (sg * .025, .002, .000)), ((sg * .021, .003, -.003), (-sg * .002, .0125, 0), (0, 0, .0055)),
               B.body_weights, UV_TIE, n=6, m=4, power=.85)
        rows = []
        for i in range(4):
            t = i / 3
            c = body().front(sg * mix(.004, .020, t), mix(1.272, 1.212, t), .0125)
            w = mix(.004, .0085, t)
            rows.append([add(c, (-w, sg * .004 * t, 0)), add(c, (w, -sg * .004 * t, 0))])
        sheet(acc, rows, UV_TIE, lambda p: (0, 0, 1))
    return [top, acc]


def hoodie():
    top, acc = B.Sub("Top", "body"), B.Sub("TopAccent", "body")
    spec = [(1.318, .010), (1.304, .014), (1.286, .015), (1.243, .016), (1.196, .015), (1.118, .019),
            (1.040, .030), (.965, .028), (.905, .024)]
    s = garment(top, torso(spec), .012, arm_at=2,
                arms=sleeves([(.022, .016), (.090, .017), (.195, .020), (.300, .021), (.400, .021), (.422, .013)]))
    band(top, s, .932, .908, .0025, UV_DETAIL, n=20)
    cuff(top, .412, .446, .010, UV_DETAIL2, n=10)
    # Hood lying on the shoulders: lining inside, shell outside, sharing the rim.
    rim = (.020, .050, 1.308, 1.352, .014)
    neck_sheet(acc, [(.008, .008, 1.294, 1.314, .010), (.011, .024, 1.302, 1.330, .012), rim], UV_LINING,
               facing=inward, n=18)
    neck_sheet(top, [rim, (.029, .070, 1.305, 1.336, .018), (.034, .082, 1.292, 1.295, .021),
                     (.032, .070, 1.280, 1.240, .021), (.026, .036, 1.274, 1.212, .010)], UV_DETAIL, n=18, ref=1)
    # Kangaroo pocket.
    prof = [(1.045, .046), (1.030, .052), (.985, .078), (.945, .080)]
    patch(top, s, [[(hw * (u / 3 - 1), y) for u in range(7)] for y, hw in prof], .004, UV_DETAIL)
    for sg in (1, -1):
        path = [s.front(sg * mix(.020, .027, i / 5), mix(1.276, 1.165, i / 5), .0075 if i == 0 else .0035)
                for i in range(6)]
        cord(acc, path, .0026, UV_CORD, n=5)
        B.blob(acc, path[-1], ((.0040, 0, 0), (0, .0080, 0), (0, 0, .0036)), B.body_weights, UV_CORD, n=5, m=3)
    return [top, acc]


def tshirt_jacket():
    top, acc = B.Sub("Top", "body"), B.Sub("TopAccent", "body")
    gap = [(1.322, .034), (1.304, .044), (1.286, .046), (1.196, .044), (1.048, .044), (.905, .052)]
    spec = [(1.320, .012), (1.304, .013), (1.286, .013), (1.243, .013), (1.196, .013), (1.118, .015),
            (1.040, .022), (.965, .024), (.900, .025)]
    s = garment(top, torso([(y, g, {"gap": key_at(gap, y)[1]}) for y, g in spec]), .0115, open_front=True, arm_at=2,
                arms=sleeves([(.022, .014), (.080, .014), (.160, .015), (.235, .016), (.320, .016), (.430, .015)]))
    cuff(top, .405, .441, .014, UV_DETAIL2)
    neck_sheet(top, [(.012, .010, 1.300, 1.318, .012), (.016, .015, 1.322, 1.344, .013),
                     (.022, .021, 1.323, 1.345, .016), (.040, .034, 1.288, 1.306, .018)], UV_DETAIL, start=.72, n=14)
    shirt_front(acc, 1.290, .915, .072, nu=8, nv=9)
    neck = torso([(1.317, .004)])
    neckband(acc, neck, UV_TRIM)
    for sg in (1, -1):  # zip tapes along the opening, flap pockets
        ys = [mix(1.265, .918, i / 7) for i in range(8)]
        patch(acc, s, [[(sg * (key_at(gap, y)[1] + d), y) for d in (.006, .013)] for y in ys], .002, UV_CORD)
        patch(top, s, quad_grid((sg * .066, 1.020), (sg * .100, 1.030), (sg * .106, .990), (sg * .070, .980), 2, 2),
              .003, UV_DETAIL)
    return [top, acc]


def coat_weights(p):
    return B.skirt_weights(p) if p[1] < .990 and abs(p[0]) < .30 else B.body_weights(p)


def tunic_coat():
    top, acc = B.Sub("Top", "body"), B.Sub("TopAccent", "body")
    flare = lambda a, f, b: dict(a=a, zf=f, zb=b, cz=-.003, dyf=0, dyb=0, bust=0)
    spec = [(1.320, .008), (1.304, .010), (1.286, .010), (1.243, .010), (1.196, .010), (1.100, .010),
            (1.040, .010), (.990, .016), (.930, .0, flare(.170, .113, .122)), (.850, .0, flare(.200, .143, .152)),
            (.750, .0, flare(.226, .167, .174)), (.655, .0, flare(.246, .185, .192))]
    s = garment(top, torso(spec), .009, wfn=coat_weights, arm_at=2,
                arms=sleeves([(.022, .011), (.090, .009), (.195, .009), (.290, .010), (.430, .010)]))
    cuff(acc, .385, .441, .011, UV_TRIM, n=10)
    neck_sheet(acc, [(.012, .010, 1.292, 1.312, .0105), (.013, .012, 1.330, 1.348, .008),
                     (.009, .008, 1.331, 1.349, .005), (.007, .006, 1.322, 1.340, .004)], UV_COLLAR, start=.10, n=16, ref=0)
    band(acc, s, 1.062, 1.030, .0035, UV_TIE, n=20, wfn=coat_weights)
    band(acc, s, .690, .672, .0020, UV_TRIM, n=20, wfn=coat_weights)
    for ys in ([1.268, 1.220, 1.170, 1.115, 1.064], [1.028, .960, .880, .785, .692]):
        patch(acc, s, [[(-.008, y), (.008, y)] for y in ys], .0025, UV_TRIM, wfn=coat_weights)
    # Sash: knot at the left hip and one hanging end.
    k = s.front(.050, 1.045, .006)
    B.blob(acc, k, ((.011, 0, 0), (0, .014, 0), (0, 0, .007)), coat_weights, UV_TIE, n=6, m=4, power=.8)
    patch(acc, s, quad_grid((.042, 1.035), (.058, 1.035), (.080, .880), (.052, .875), 1, 4), .0045, UV_TIE,
          wfn=coat_weights)
    return [top, acc]


def tshirt():
    top, acc = B.Sub("Top", "body"), B.Sub("TopAccent", "body")
    rows = torso([(1.317, .007), (1.304, .0095), (1.286, .010), (1.243, .010), (1.196, .010), (1.163, .010),
                  (1.118, .010), (1.048, .012), (.985, .015), (.930, .016), (.900, .017)])
    garment(top, rows, .009, arm_at=2, arms=sleeves([(.022, .011), (.070, .011), (.118, .012), (.150, .013)]))
    cuff(top, .128, .156, .013, UV_DETAIL2, thick=.0015)
    neckband(acc, rows, UV_TRIM)
    return [top, acc]


# ---------------------------------------------------------------- bottoms
def bare_band(sub_, y0, y1, off, rect, n=24, inner=.0050):
    """Waistband on the bare body with a turned-in top edge."""
    prof = [(y0 - .002, inner), (y0, off), (y1, off), (y1, inner)]
    rings = [fit([body().radial(2 * PI * k / n, y, o) for k in range(n)], o - .0005) for y, o in prof]
    sheet(sub_, rings, rect, outward, closed=True, ref=1)


def skirt_ring(y):
    """(half width, front, back) of the skirt's inner pleat line."""
    return key_at([(.950, .1445, .0920, .1010), (.910, .1580, .1000, .1110), (.870, .1690, .1090, .1190),
                   (.800, .1840, .1230, .1330), (.720, .2000, .1390, .1480), (.630, .2160, .1550, .1630),
                   (.540, .2300, .1690, .1760)], y)[1:]


def pleated_skirt():
    b = B.Sub("Bottom", "body")
    pleats = 16
    rings = []
    for y in (.950, .910, .860, .760, .650, .540):
        a, zf, zb = skirt_ring(y)
        depth = mix(.0015, .0190, smooth(y, .960, .560))
        ring = []
        for k in range(pleats):
            # Knife pleat: broad outer face, sharp edge, short return to the inner fold.
            for f, d in ((.04, 1.0), (.66, .80), (.72, .0), (.98, .10)):
                t = 2 * PI * (k + f - .35) / pleats
                s, c = math.sin(t), math.cos(t)
                r = (a * s, y, (zf if c >= 0 else zb) * c - .003)
                ring.append(mad(r, norm((s, 0, c)), depth * d))
        rings.append(ring)
    uv = lambda u, v: (mix(0, 1, u), mix(.10, .98, v))
    B.loft(b, rings, B.skirt_weights, uv, flat=True)
    n = 32
    prof = [(.978, .0050), (.980, .0085), (.946, .0090), (.944, .0050)]
    rr = [fit([body().radial(2 * PI * k / n, y, o) for k in range(n)], o - .0005) for y, o in prof]
    sheet(b, rr, (0, .01, 1, .08), outward, closed=True, wfn=B.skirt_weights, ref=1)
    return [b]


WAIST = [(.975, .006), (.945, .006), (.905, .0065), (.872, .0075)]


def leg_cuff(sub_, spec, rect, n=14):
    """Turned hem on both trouser legs. spec: (y, grow) rows, ending inside."""
    limb_band(sub_, [spline_ring(r, n) for r in trousers(spec)], rect)


def shorts():
    b, acc = B.Sub("Bottom", "body"), B.Sub("TopAccent", "body")
    s = garment(b, torso(WAIST), .0055, crotch=.829,
                legs=trousers([(.800, .008), (.740, .011), (.690, .014), (.655, .016)]))
    leg_cuff(b, [(.684, .010), (.682, .019), (.648, .020), (.650, .008)], UV_DETAIL)
    bare_band(b, .980, .950, .0090, UV_DETAIL2)
    for sg in (1, -1):
        patch(b, s, quad_grid((sg * .078, .935), (sg * .112, .915), (sg * .114, .907), (sg * .076, .927), 2, 1),
              .0015, UV_DETAIL)
        path = [body().front(sg * mix(.004, .014, i / 3), mix(.962, .905, i / 3), .0115) for i in range(4)]
        cord(acc, path, .0020, UV_CORD, n=4)
    return [b, acc]


def slim_pants():
    b = B.Sub("Bottom", "body")
    s = garment(b, torso(WAIST), .0052, crotch=.829,
                legs=trousers([(.800, .007), (.700, .007), (.590, .007), (.500, .007), (.430, .007), (.340, .007),
                               (.230, .007), (.140, .0075)]))
    leg_cuff(b, [(.150, .004), (.148, .0085), (.110, .0090), (.112, .0050)], UV_DETAIL, n=12)
    bare_band(b, .980, .950, .0090, UV_DETAIL2)
    patch(b, s, quad_grid((-.004, .944), (.006, .944), (.005, .885), (-.003, .885), 1, 2), .0015, UV_DETAIL)
    return [b]


def cargo_pants():
    b, acc = B.Sub("Bottom", "body"), B.Sub("TopAccent", "body")
    legs = [(.800, .011), (.700, .017), (.590, .022), (.500, .024), (.400, .024), (.290, .026), (.190, .030),
            (.140, .027)]
    garment(b, torso(WAIST), .0055, crotch=.822, legs=trousers(legs))
    leg_cuff(b, [(.158, .020), (.156, .029), (.112, .023), (.114, .013)], UV_DETAIL, n=12)
    bare_band(b, .980, .950, .0085, UV_DETAIL2)
    # Side pockets: rounded boxes standing on the outer thigh, with a flap.
    for y0, y1, th, tilt in ((.655, .565, .010, UV_DETAIL), (.668, .640, .014, UV_DETAIL2)):
        for m in (1, -1):
            rows = []
            for v in range(4):
                y = mix(y0, y1, clamp((v - 0.0) / 3))
                _, cx, rx, f, bk, cz = key_at(B.LEG, y)
                g = key_at(legs, y)[1]
                r = []
                for u in range(5):
                    a = PI / 2 + mix(.62, -.62, u / 4)
                    rim = u in (0, 4) or v in (0, 3)
                    d = g + (-.004 if rim else th)
                    z = (f if math.cos(a) >= 0 else bk) + d
                    r.append((m * (cx + (rx + d) * math.sin(a)), y, cz + z * math.cos(a)))
                rows.append(r)
            sheet(b, rows, tilt, lambda p, m=m: (m, 0, 0), ref=1)
    # Belt with buckle.
    ring = lambda y, o: fit([body().radial(2 * PI * k / 20, y, o) for k in range(20)], o - .0005)
    sheet(acc, [ring(.973, .006), ring(.973, .0100), ring(.957, .0100), ring(.957, .006)], UV_TRIM, outward,
          closed=True, ref=1)
    B.blob(acc, body().front(0, .965, .0095), ((.011, 0, 0), (0, .010, 0), (0, 0, .0025)), B.body_weights, UV_CORD,
           n=8, m=3, power=.6)
    return [b, acc]


# ---------------------------------------------------------------- shoes
FOOT_X = .0865


def ground(p): return (p[0], max(p[1], 0.0), p[2])


def upper(sub_, head, grow, rect, n=10, toe=0.0, tip=.004):
    """Shoe upper for the left foot, mirrored: `head` rings (8 control points, top first) continue
    over B.foot_rings(grow). Returns the sampled rings."""
    foot = B.foot_rings(grow, toe)
    rings = [spline_ring(r, n) for r in head + foot]
    rings = [[ground(p) for p in fit(r, .0045 if i == 0 else grow - .0015)] for i, r in enumerate(rings)]
    end = mad(B.centroid(rings[-1]), (0, 0, 1), tip)
    rings.append([ground(vmix(end, p, .45)) for p in rings[-1]])
    uv = lambda u, v: (mix(rect[0], rect[2], u), mix(rect[1], rect[3], v))
    for m in (False, True):
        B.loft(sub_, [[mirror(p) for p in r] for r in rings] if m else rings, B.body_weights, uv, cap1=True)
    return rings


SOLE = [(-.0800, .000), (-.0720, .0220), (-.0480, .0360), (.0100, .0420), (.0650, .0480), (.1100, .0525),
        (.1500, .0430), (.1750, .0210), (.1840, .000)]


def sole(sub_, height, rect, grow=0.0, toe=0.0, foot_in=.004):
    """Outsole on the ground for both feet. height(z) is the top of its side wall."""
    side = [(x, z) for z, x in SOLE]
    outline = side + [(-x, z) for x, z in reversed(side[1:-1])]
    def loop(g, yfn):
        out = []
        for x, z in outline:
            n = norm((x / .05, 0, (z - .052) / .132))
            out.append((FOOT_X + x + n[0] * g, yfn(z), z + n[2] * g + toe * smooth(z, .08, .17)))
        return out
    rings = [loop(grow - .010, height), loop(grow, height), loop(grow + .001, lambda z: .003),
             loop(grow - foot_in, lambda z: 0.0)]
    uv = lambda u, v: (mix(rect[0], rect[2], u), mix(rect[1], rect[3], v))
    for m in (False, True):
        B.loft(sub_, [[mirror(p) for p in r] for r in rings] if m else rings, B.body_weights, uv, cap1=True)


def across(rings, v, angle, off):
    """Point on an upper: v in ring units, angle in radians from the instep, moved out by `off`."""
    n = len(rings[0])
    def on(r):
        x = (angle / (2 * PI) * n) % n
        i = int(x)
        return vmix(r[i % n], r[(i + 1) % n], x - i)
    i = min(int(v), len(rings) - 2)
    a, b = rings[i], rings[i + 1]
    p, c = vmix(on(a), on(b), v - i), vmix(B.centroid(a), B.centroid(b), v - i)
    return mad(p, norm(sub(p, c)), off)


def strap(sub_, rings, v, half_angle, size, rect, off=.001, k=4, n=3):
    """Strap or lace over the instep; size = (half width, half thickness)."""
    path = [across(rings, v, mix(-half_angle, half_angle, i / k), off) for i in range(k + 1)]
    c = B.centroid(path)
    c = (c[0], c[1] - .03, c[2])
    for m in (False, True):
        q = [mirror(p) for p in path] if m else path
        cc = mirror(c) if m else c
        B.tube(sub_, q, lambda t: size, B.body_weights, rect, n=n, up=lambda p, cc=cc: sub(p, cc))


def ankle(y, grow, tilt=0.0):
    """Control ring around the ankle / calf; tilt raises the back."""
    k = key_at(B.LEG, y) if y >= .140 else (y, .084, .0285, .032, .040, -.014)
    return [(p[0], p[1] + tilt * smooth(-p[2], -.02, .05), p[2]) for p in B.leg_ring((y,) + tuple(k[1:]), grow)]


def sneakers():
    s, acc = B.Sub("Shoes", "body"), B.Sub("TopAccent", "body")
    r = upper(s, [ankle(.092, .005), ankle(.104, .009), ankle(.098, .013)], .010, (0, 0, .7, 1))
    sole(acc, lambda z: mix(.024, .019, smooth(z, -.02, .10)) + .006 * smooth(z, .13, .18), UV_TRIM, grow=.003)
    for v in (4.15, 4.60, 5.05):
        strap(acc, r, v, .75, (.0032, .0022), UV_CORD)
    # Tongue standing out of the collar.
    c = across(r, 1.6, 0.0, .001)
    for m in (False, True):
        q = mirror(c) if m else c
        B.blob(s, q, ((.016, 0, 0), (0, .017, -.006), (0, .002, .0045)), B.body_weights, (.72, 0, 1, .5), n=6, m=3,
               power=.8)
    return [s, acc]


def loafers():
    s, acc = B.Sub("Shoes", "body"), B.Sub("TopAccent", "body")
    # Low opening: slips under the ankle and leaves the instep free.
    r = upper(s, [ankle(.074, .005, .004), ankle(.080, .0085, .004)], .0085, (0, 0, .7, 1), toe=.003)
    sole(s, lambda z: mix(.020, .009, smooth(z, -.030, -.005)), (.72, 0, 1, .5), grow=.002, toe=.003)
    strap(acc, r, 4.0, 1.25, (.0100, .0022), UV_TRIM, k=6, n=4)
    strap(s, r, 4.75, 1.00, (.0030, .0020), (.72, .5, 1, .7))
    return [s, acc]


def boots():
    s, acc = B.Sub("Shoes", "body"), B.Sub("TopAccent", "body")
    r = upper(s, [ankle(.292, .0095), ankle(.303, .0150), ankle(.286, .0160), ankle(.150, .0145)], .0115, (0, 0, .7, 1))
    sole(s, lambda z: mix(.030, .021, smooth(z, -.030, -.005)), (.72, 0, 1, .5), grow=.005)
    for v in (2.45, 2.85, 5.35):
        strap(acc, r, v, .70, (.0036, .0026), UV_CORD, k=3)
    # Buckled ankle strap all the way round.
    base = [across(r, 3.35, 2 * PI * k / 10, 0.0) for k in range(10)]
    cc = B.centroid(base)
    def loop(o, dy): return [add(mad(p, norm((p[0] - cc[0], 0, p[2] - cc[2])), o), (0, dy, 0)) for p in base]
    limb_band(acc, [loop(-.003, .009), loop(.0045, .0), loop(-.003, -.009)], UV_TRIM)
    return [s, acc]


TOP_BUILDERS = {"school_blazer": school_blazer, "hoodie": hoodie, "tshirt_jacket": tshirt_jacket,
                "tunic_coat": tunic_coat, "tshirt": tshirt}
BOTTOM_BUILDERS = {"pleated_skirt": pleated_skirt, "shorts": shorts, "slim_pants": slim_pants,
                   "cargo_pants": cargo_pants}
SHOES_BUILDERS = {"sneakers": sneakers, "loafers": loafers, "boots": boots}


# ---------------------------------------------------------------- self-test
def self_test():
    """Builds every part and checks materials, indices, weights, positions, clearance and budget."""
    failed = False
    for slot, table, main, lo, hi in (("top", TOP_BUILDERS, "Top", 600, 2200),
                                      ("bottom", BOTTOM_BUILDERS, "Bottom", 600, 2200),
                                      ("shoes", SHOES_BUILDERS, "Shoes", 400, 900)):
        for name, build in table.items():
            subs, bad = build(), []
            counts = {s.mat: sum(1 for _ in s.tris()) for s in subs}
            pos = [p for s in subs for p in s.pos]
            if subs[0].mat != main or any(s.mat not in (main, "TopAccent") or s.kind != "body" for s in subs):
                bad.append("materials")
            if not all(math.isfinite(c) for s in subs for v in s.pos + s.uv for c in v): bad.append("not finite")
            if not all(0 <= i < len(s.pos) for s in subs for f in s.faces for i in f): bad.append("indices")
            if not all(-1e-6 <= c <= 1 + 1e-6 for s in subs for t in s.uv for c in t): bad.append("uv range")
            if not all(0 < len(w) <= 4 and abs(sum(w.values()) - 1) < 1e-6 and all(b in B.BONE for b in w)
                       for s in subs for w in s.w): bad.append("weights")
            low = min(p[1] for p in pos)
            if slot == "shoes" and low < -.001: bad.append("below ground")
            near, where = 1.0, None
            for p in pos:
                if inner_thigh(p) or (slot == "shoes" and p[1] < .012): continue
                hit = body().closest(p)
                if hit and hit[0] < near: near, where = hit[0], p
            if near < .001: bad.append("touches skin at %.3f %.3f %.3f" % where)
            total = sum(counts.values())
            if not lo <= total <= hi: bad.append("budget %d-%d" % (lo, hi))
            failed |= bool(bad)
            print("%-6s %-14s %5d tris  %-34s min y %.4f  skin gap %4.1f mm  %s" % (
                slot, name, total, " ".join("%s=%d" % c for c in counts.items()), low, near * 1000,
                "FAIL: " + ", ".join(bad) if bad else "ok"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(self_test())
