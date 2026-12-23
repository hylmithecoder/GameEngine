#!/usr/bin/env python3
"""Outfit and shoe builders for the "anime_v1" character template.

    python3 scripts/anime_template_clothes.py [part ...]   # self-test: builds parts, prints triangles

TOP_BUILDERS / BOTTOM_BUILDERS / SHOES_BUILDERS map a part id to a function without arguments
that returns a list of build_anime_template.Sub (materials Top, Bottom, Shoes, TopAccent).

Garments are quad cages derived from the body rows plus an offset. After smoothing, a drape field
(sleeve_folds, torso_folds, leg_folds) moves the surface in and out along its normal: creases at
elbow and knee, fabric gathered above cuffs, hanging folds towards the hem. `fit_mesh` then keeps
vertices and face interiors at a minimum distance from the real (subdivided) body surface, so
nothing depends on hand-tuned offsets alone. Small details (lapels, pockets, belts, laces) are laid onto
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
        self.p, self.f = points, faces
        self.t = [(f[0], f[i], f[i + 1]) for f in faces for i in range(1, len(f) - 1)]
        acc = {}
        key = [tuple(round(c, 6) for c in p) for p in points]
        for a, b, c in self.t:
            n = cross(sub(points[b], points[a]), sub(points[c], points[a]))
            for i in (a, b, c): acc[key[i]] = add(acc.get(key[i], (0, 0, 0)), n)
        self.n = [norm(acc.get(k, (0, 1, 0))) for k in key]
        self.cells, self.bands, self.near, self.ball = {}, {}, {}, []
        for i, t in enumerate(self.t):
            mid = B.centroid([points[j] for j in t])
            self.ball.append((mid, max(B.length(sub(points[j], mid)) for j in t)))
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
        c = tuple(math.floor(v / self.CELL) for v in p)
        if c not in self.near:
            seen = set()
            for x in (-1, 0, 1):
                for y in (-1, 0, 1):
                    for z in (-1, 0, 1): seen.update(self.cells.get((c[0] + x, c[1] + y, c[2] + z), ()))
            self.near[c] = sorted(seen)
        best = None
        for reach, i in sorted((math.dist(p, self.ball[i][0]) - self.ball[i][1], i) for i in self.near[c]):
            if best is not None and reach > best[0]: break
            t = self.t[i]
            w = tri_closest(p, *(self.p[j] for j in t))
            q = tuple(sum(self.p[j][k] * w[m] for m, j in enumerate(t)) for k in range(3))
            d = math.dist(p, q)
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

    def contour(self, y):
        """Where the quad edges cross height y around the torso, by angle from the front. Trims built
        on these points lie flat on every facet of the garment, however folded it is."""
        found = {}
        for f in self.f:
            for i, j in zip(f, f[1:] + f[:1]):
                a, b = self.p[i], self.p[j]
                if a[1] == b[1] or not min(a[1], b[1]) <= y <= max(a[1], b[1]): continue
                q = vmix(a, b, (y - a[1]) / (b[1] - a[1]))
                s, r = B.arm_space(q)
                if s < .10 or r > .10: found[tuple(round(c, 5) for c in q)] = q
        return sorted(found.values(), key=lambda q: (math.atan2(q[0], q[2]) + .1) % (2 * PI))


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


def fit_mesh(points, faces, gap, inner=.8):
    """fit() for a mesh: the middle of every face and edge also keeps `inner` of the gap."""
    points = fit(points, gap)
    for _ in range(3):
        push = {}
        for f in faces:
            for ids in [f] + [(i, j) for i, j in zip(f, f[1:] + f[:1]) if i < j]:
                p = B.centroid([points[i] for i in ids])
                if inner_thigh(p): continue
                hit = body().closest(p)
                if hit is None or hit[0] >= gap * inner - 1e-5: continue
                for i in ids:
                    if gap * inner - hit[0] > push.get(i, (0,))[0]: push[i] = (gap * inner - hit[0], hit[1])
        if not push: break
        for i, (d, n) in push.items(): points[i] = mad(points[i], n, d)
    return points


# ---------------------------------------------------------------- drape
def crease(x, at, pitch): return math.cos(2 * PI * (x - at) / pitch)


def arm_share(p): return B.w_sum(B.body_weights(p), B.ARM_SET)


def sleeve_folds(amp, cuff, gather=0.0, pitch=.045):
    """Field for sleeves: creases that converge in the bend of the elbow, slack twisting down the
    forearm and `gather` pleats pushed together above the cuff at distance `cuff`."""
    def field(p):
        s, _ = B.arm_space(p)
        q = sub((abs(p[0]), p[1], p[2]), B.arm_point(s))
        a = math.atan2(dot(q, B.ARM_UP), q[2]) + (.0 if p[0] > 0 else .5)   # 0 front, 90 degrees top
        bend = .5 + .5 * math.cos(a + .35)
        d = -amp * B.gauss(s, B.ELBOW - .007, .055) * crease(s + .005 * math.sin(a), B.ELBOW - .007, pitch) * (.25 + .75 * bend)
        d += .55 * amp * B.gauss(s, .130, .050) * math.cos(2 * a + 38 * s)
        d += .60 * amp * B.gauss(s, .335, .055) * math.cos(2 * a - 44 * s)
        d += gather * smooth(s, cuff - .085, cuff - .035) * (1 - smooth(s, cuff - .012, cuff)) * \
            (.55 * math.cos(4 * a + .4) + .45 * math.cos(3 * a - 1.0))
        return d * smooth(s, .035, .095)
    return field


def torso_folds(waist=0.0, hang=0.0, pit=.0, hem=.90, calm=None):
    """Field for the trunk: tucks across the waist, folds hanging from the chest that open towards
    the hem, drag lines from the armpit. calm(p) in 0..1 keeps areas flat that carry details."""
    def field(p):
        x, y, z = p
        a = math.atan2(x, z)
        side = smooth(abs(math.sin(a)), .15, .75)
        d = waist * B.gauss(y, 1.045, .050) * crease(y + .010 * math.cos(2 * a + .6), 1.080, .066) * (.35 + .65 * side)
        d += hang * smooth(1.13 - y, 0, 1.13 - hem) * (.62 * math.cos(5 * a + .9 + 5 * (y - hem)) +
                                                       .38 * math.cos(3 * a - 1.3 - 4 * (y - hem)))
        d += pit * B.gauss(y, 1.165, .045) * smooth(abs(x), .050, .100) * crease(y + .7 * abs(x), 1.245, .062)
        return d * (1 - (calm(p) if calm else 0))
    return field


def leg_folds(amp, knee=.482, ankle=.150, stack=0.0, pitch=.045, thigh=0.0):
    """Field for trouser legs: creases behind the knee, `stack` of slack cloth above the ankle and
    soft drag lines from the hip."""
    def field(p):
        x, y, z = p
        _, cx, _, _, _, cz = key_at(B.LEG, y)
        a = math.atan2(abs(x) - cx, z - cz) + (0 if x > 0 else .4)    # 0 front, 90 degrees outside
        back = .5 - .5 * math.cos(a)
        d = -amp * B.gauss(y, knee, .058) * crease(y + .006 * math.sin(a), knee, pitch) * (.30 + .70 * back)
        d += .50 * amp * B.gauss(y, .330, .080) * math.cos(2 * a + 30 * y)
        d += thigh * B.gauss(y, .760, .070) * math.cos(2 * a - 26 * y + .8)
        d += stack * B.gauss(y, ankle + .045, .050) * (.65 * crease(y + .007 * math.cos(a), ankle + .040, .040) +
                                                      .35 * math.cos(3 * a + .5))
        return d * smooth(.87 - y, 0, .08) * smooth(y, ankle - .012, ankle + .012)
    return field


def drape(points, faces, torso_field=None, arm_field=None, leg_field=None):
    """Moves vertices along their smooth normal by the fields, handing over at the shoulder."""
    normals = Surface(points, faces).n
    out = []
    for p, n in zip(points, normals):
        aw = arm_share(p) if arm_field else 0.0
        d = 0.0
        if torso_field and aw < 1: d += (1 - aw) * torso_field(p)
        if arm_field and aw > 0: d += aw * arm_field(p)
        if leg_field and p[1] < .87: d += leg_field(p)
        out.append(mad(p, n, d))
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


def swell(ring, off):
    """Moves a closed horizontal ring outwards by `off` along its own normals."""
    n, out = len(ring), []
    for k, p in enumerate(ring):
        t = sub(ring[(k + 1) % n], ring[k - 1])
        d = norm((t[2], 0.0, -t[0]))
        out.append(mad(p, d if dot(d, outward(p)) > 0 else mul(d, -1), off))
    return out


def band(sub_, surface, y0, y1, off, rect, wfn=B.body_weights, tuck=.002):
    """Belt / rib around the torso, laid on the facets of a garment from y0 (top) to y1."""
    prof = [(y0, -tuck), (y0, off), (y1, off), (y1, -tuck)]
    sheet(sub_, [swell(surface.contour(y), o) for y, o in prof], rect, outward, closed=True, wfn=wfn, ref=1)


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


def garment(sub_, rows, gap, wfn=B.body_weights, folds=(None, None, None), **kw):
    """Cage -> smooth -> drape -> fit -> emit; returns the surface for laying details on it.
    folds: (torso, sleeve, leg) fields."""
    c = B.body_cage(rows, **kw).subdivide()
    faces = [f for f, _ in c.f]
    c.v = fit_mesh(drape(c.v, faces, *folds), faces, gap)
    c.emit(sub_, wfn)
    return Surface(c.v, faces)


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
def opening(surface, y):
    """Point at height y on the left edge of an open front."""
    count = {}
    for f in surface.f:
        for i, j in zip(f, f[1:] + f[:1]): count[min(i, j), max(i, j)] = count.get((min(i, j), max(i, j)), 0) + 1
    hits = []
    for (i, j), c in count.items():
        a, b = surface.p[i], surface.p[j]
        if c > 1 or a[1] == b[1] or not min(a[1], b[1]) <= y <= max(a[1], b[1]): continue
        q = vmix(a, b, (y - a[1]) / (b[1] - a[1]))
        if q[2] > 0 and abs(q[0]) < .08: hits.append(q)
    return max(hits)


def lapel(sub_, surface, outline, rect):
    """Folded lapels: they roll out of the front edge and end in a crisp rim on the chest.
    outline: (y, width, rise of the outer end)."""
    for sg in (1, -1):
        rows = []
        for y, w, rise in outline:
            e = opening(surface, y)
            at = lambda u, off: surface.front(sg * (e[0] + .001 + w * u), y + rise * u, off)
            roll = at(0, 0)
            rows.append([(sg * (e[0] - .0010), y, e[2] - .0045), add(roll, (-sg * .0015, 0, .0062)), at(.5, .0056),
                         at(1, .0042), at(1.02, -.0020)])
        sheet(sub_, rows, rect, lambda p: (0, 0, 1), ref=4)


def ribbon_bow(sub_, k, size, rect, wfn=B.body_weights):
    """Tied bow: a knot and two full loops that are pinched where they enter it."""
    B.blob(sub_, k, ((.0075, 0, 0), (0, .0085, 0), (0, 0, .0065)), wfn, rect, n=6, m=4, power=.75)
    for sg in (1, -1):
        rings = []
        for x, h, d, dy in ((.003, .0045, .0030, 0), (.013, .0095, .0062, .0010), (.024, .0148, .0066, .0022),
                            (.0325, .0140, .0044, .0014), (.0350, .0110, .0010, .0006)):
            c = add(k, (sg * x * size, dy * size, -.0032 * (x / .035) ** 2))
            # The front of the section dips in the middle: the crease that runs out of the knot.
            dip = .45 * (1 - x / .035)
            rings.append([add(c, (0, h * size * v, d * f)) for v, f in
                          ((1, 0), (.55, 1), (0, 1 - dip), (-.55, 1), (-1, 0), (0, -.6))])
        B.loft(sub_, rings, wfn, lambda u, v: (mix(rect[0], rect[2], u), mix(rect[1], rect[3], v)), cap1=True)


def school_blazer():
    top, acc = B.Sub("Top", "body"), B.Sub("TopAccent", "body")
    # Half width of the front opening: V neck, closed (overlapping) at the buttons, rounded notch below.
    gap = [(1.322, .036), (1.304, .044), (1.286, .046), (1.243, .037), (1.196, .024), (1.150, .010),
           (1.115, -.003), (1.000, -.003), (.985, .001), (.930, .012), (.885, .034)]
    at = lambda y: key_at(gap, y)[1]
    spec = [(1.320, .008), (1.304, .010), (1.286, .010), (1.243, .010), (1.196, .010), (1.115, .009),
            (1.048, .0085), (.985, .016), (.930, .026), (.885, .038)]
    calm = lambda p: smooth(p[2], .0, .03) * (1 - .75 * smooth(abs(p[0]), .055, .105))
    trunk = torso_folds(waist=.0032, hang=.0040, pit=.0030, hem=.885, calm=calm)
    vent = lambda p: -.007 * B.gauss(p[0], 0, .016) * smooth(1.0 - p[1], 0, .10) if p[2] < 0 else 0.0
    s = garment(top, torso([(y, g, {"gap": at(y)}) for y, g in spec]), .009, open_front=True, arm_at=2,
                folds=(lambda p: trunk(p) + vent(p), sleeve_folds(.0042, .425, gather=.0012), None),
                arms=sleeves([(.022, .011), (.100, .011), (.180, .012), (.225, .013), (.270, .013), (.350, .012),
                              (.432, .012)]))
    cuff(top, .408, .443, .012, UV_DETAIL2)
    shirt_front(acc, 1.290, 1.095, .058, nu=8, nv=4)
    # Shirt collar: stand, fold, wings.
    neck_sheet(acc, [(.005, .005, 1.300, 1.316, .005), (.006, .006, 1.322, 1.346, .005),
                     (.0105, .010, 1.323, 1.349, .008), (.024, .018, 1.286, 1.322, .0085)], UV_COLLAR, start=.13, n=16)
    # Blazer collar: rises behind the neck, folds over and runs down to the notch of the lapels.
    neck_sheet(acc, [(.016, .012, 1.298, 1.318, .012), (.024, .017, 1.308, 1.337, .013),
                     (.029, .022, 1.306, 1.336, .015), (.048, .034, 1.270, 1.298, .0150),
                     (.049, .035, 1.267, 1.294, .010)], UV_COLLAR, start=.74, n=14)
    lapel(acc, s, [(1.106, .003, 0), (1.130, .016, .002), (1.160, .027, .004), (1.190, .035, .006),
                   (1.214, .041, .009), (1.231, .044, .012), (1.236, .024, .004), (1.254, .021, .002),
                   (1.272, .017, 0)], UV_COLLAR)
    for sg in (1, -1):
        patch(top, s, quad_grid((sg * .042, .987), (sg * .088, .993), (sg * .092, .973), (sg * .044, .967), 2, 1),
              .0035, UV_DETAIL)
    for y in (1.088, 1.036):
        c = s.front(.006, y, .0015)
        B.blob(acc, c, ((.0068, 0, 0), (0, 0, .0030), (0, .0068, 0)), B.body_weights, UV_CORD, n=6, m=3)
    k = body().front(0, 1.274, .0175)
    ribbon_bow(acc, k, .92, UV_TIE)
    for sg in (1, -1):  # tails with a fold down the middle and a swallow-tail end
        rows = []
        for i in range(4):
            t = i / 3
            c = body().front(sg * mix(.004, .019, t), mix(1.270, 1.206, t), mix(.0135, .0115, t))
            w, cut = mix(.0035, .0095, t), .008 * (t == 1)
            rows.append([add(c, (-w, sg * .004 * t - cut * .4, -.0005)), add(c, (0, cut, .0028)),
                         add(c, (w, -sg * .004 * t - cut * .4, -.0005))])
        sheet(acc, rows, UV_TIE, lambda p: (0, 0, 1))
    return [top, acc]


def hoodie():
    top, acc = B.Sub("Top", "body"), B.Sub("TopAccent", "body")
    spec = [(1.318, .010), (1.304, .014), (1.286, .016), (1.243, .018), (1.196, .018), (1.118, .022),
            (1.040, .034), (.968, .036), (.932, .032), (.902, .017)]
    pocket = lambda p: smooth(p[2], .0, .04) * (1 - smooth(abs(p[0]), .080, .110))
    s = garment(top, torso(spec), .012, arm_at=2,
                folds=(torso_folds(waist=.0040, hang=.0062, pit=.0045, hem=.930, calm=lambda p: .85 * pocket(p)),
                       sleeve_folds(.0062, .424, gather=.0036), None),
                arms=sleeves([(.022, .017), (.100, .019), (.180, .022), (.225, .023), (.270, .024), (.350, .027),
                              (.397, .028), (.424, .010)]))
    band(top, s, .928, .904, .0035, UV_DETAIL)
    cuff(top, .410, .446, .009, UV_DETAIL2, n=10)
    hood(top, acc, s)
    # Kangaroo pocket with slanted openings, standing off the belly.
    prof = [(1.046, .044), (1.034, .050), (.990, .078), (.946, .081)]
    patch(top, s, [[(hw * (u / 3 - 1), y) for u in range(7)] for y, hw in prof], .0065, UV_DETAIL)
    for sg in (1, -1):  # drawstrings swing out and back in, one a little longer
        drop = 1.150 if sg > 0 else 1.163
        path = [s.front(sg * (.021 + .011 * math.sin(2.5 * t) + .003 * t), mix(1.272, drop, t), mix(.0085, .0036, min(1, 3 * t)))
                for t in (i / 6 for i in range(7))]
        cord(acc, path, .0027, UV_CORD, n=4)
        B.blob(acc, path[-1], ((.0040, 0, 0), (0, .0085, 0), (0, 0, .0038)), B.body_weights, UV_CORD, n=5, m=3)
    return [top, acc]


def hood(top, acc, s, n=18):
    """Hood lying on the shoulders: lining, a thick soft rim that overlaps at the throat, and a pouch
    that sags down the back. The lower edge is laid onto the garment and turned under."""
    def ring(df, db, yf, yb, side=0.0, dip=0.0, wave=0.0):
        out = []
        for k in range(n):
            t = 2 * PI * k / n
            b, sd = .5 - .5 * math.cos(t), math.sin(t) ** 2
            p = body().radial(t, 1.336, mix(df, db, b) + side * sd + wave * math.cos(3 * t + .6), cz=-.012)
            out.append((p[0], mix(yf, yb, b) + dip * sd - .007 * B.gauss(t if t < PI else 2 * PI - t, 0, .35), p[2]))
        return out
    rim = fit(ring(.021, .044, 1.316, 1.356, .004), .014)
    lining = [fit(ring(.008, .008, 1.292, 1.312), .009), fit(ring(.012, .024, 1.306, 1.332), .012), rim]
    sheet(acc, lining, UV_LINING, inward, closed=True)
    shell = [rim, fit(ring(.029, .060, 1.317, 1.355, .010, .0, .0015), .019),
             fit(ring(.040, .084, 1.300, 1.318, .016, -.004, .0035), .024),
             fit(ring(.043, .092, 1.283, 1.262, .018, -.002, .0045), .012, s),
             fit(ring(.036, .066, 1.270, 1.216, .018, .004, .0020), .006, s)]
    # Last ring: straight under the previous one, inside the garment.
    under = []
    for p in shell[-1]:
        hit = s.closest(p)
        under.append(mad(p, hit[1], -hit[0] - .003) if hit else p)
    sheet(top, shell + [under], UV_DETAIL, outward, closed=True, ref=1)


def tshirt_jacket():
    top, acc = B.Sub("Top", "body"), B.Sub("TopAccent", "body")
    gap = [(1.322, .034), (1.304, .044), (1.286, .046), (1.196, .044), (1.048, .044), (.905, .052)]
    spec = [(1.320, .012), (1.304, .013), (1.286, .014), (1.243, .015), (1.196, .015), (1.118, .018),
            (1.040, .027), (.955, .032), (.900, .021)]
    calm = lambda p: smooth(p[2], .0, .04) * (1 - smooth(abs(p[0]), .070, .110))
    s = garment(top, torso([(y, g, {"gap": key_at(gap, y)[1]}) for y, g in spec]), .0115, open_front=True, arm_at=2,
                folds=(torso_folds(waist=.0040, hang=.0055, pit=.0040, hem=.930, calm=lambda p: .8 * calm(p)),
                       sleeve_folds(.0056, .420, gather=.0030), None),
                arms=sleeves([(.022, .014), (.095, .016), (.180, .019), (.225, .020), (.270, .020), (.350, .022),
                              (.396, .022), (.428, .010)]))
    cuff(top, .410, .443, .0095, UV_DETAIL2, n=10)
    neck_sheet(top, [(.012, .010, 1.300, 1.318, .012), (.016, .015, 1.322, 1.346, .013),
                     (.023, .022, 1.324, 1.347, .016), (.044, .036, 1.286, 1.304, .018)], UV_DETAIL, start=.72, n=14)
    shirt_front(acc, 1.290, .915, .072, nu=8, nv=9)
    neck = torso([(1.317, .004)])
    neckband(acc, neck, UV_TRIM)
    for sg in (1, -1):  # zip tapes along the opening, flap pockets
        ys = [mix(1.265, .918, i / 7) for i in range(8)]
        patch(acc, s, [[(sg * (key_at(gap, y)[1] + d), y) for d in (.006, .013)] for y in ys], .0025, UV_CORD)
        patch(top, s, quad_grid((sg * .066, 1.020), (sg * .100, 1.030), (sg * .106, .990), (sg * .070, .980), 2, 2),
              .0045, UV_DETAIL)
    return [top, acc]


def coat_weights(p):
    return B.skirt_weights(p) if p[1] < .990 and abs(p[0]) < .30 else B.body_weights(p)


COAT = [(1.034, .0985, .0790, .0690), (1.008, .1150, .0930, .0860), (.945, .1600, .1130, .1220),
        (.850, .2040, .1500, .1590), (.750, .2340, .1790, .1860), (.655, .2580, .2010, .2070)]


def coat_skirt(n=40):
    """Rings of the coat below the belt: flat over the hips, opening into eight soft hanging folds that
    drift sideways on their way down. Column n / 2 is the front centre."""
    rings = []
    for y, a, zf, zb in COAT:
        k = smooth(1.010 - y, 0, .300)
        ring = []
        for i in range(n):
            t = 2 * PI * i / n - PI
            flat = 1 - smooth(abs(t), .28, .62)
            f = math.cos(8 * t + .7 * math.sin(2 * t + .5) + 1.2 * (1 - k))
            f = (f + .35 * f * f * f) / 1.35 + .22 * math.cos(3 * t + .8)
            c = math.cos(t)
            p = (a * math.sin(t), y + .0035 * k * f * (1 - flat), (zf if c > 0 else zb) * c - .003)
            ring.append(mad(p, norm(outward(p)), .0125 * k * f * (1 - flat)))
        rings.append(fit(ring, .0075 if y > 1.02 else .0105))
    return rings


def tunic_coat():
    top, acc = B.Sub("Top", "body"), B.Sub("TopAccent", "body")
    y0, y1 = 1.320, COAT[-1][0]
    v_at = lambda y: clamp((y0 - y) / (y0 - y1))
    spec = [(1.320, .008), (1.304, .010), (1.286, .010), (1.243, .010), (1.196, .010), (1.110, .010),
            (1.066, .010), (1.026, .0095)]
    calm = lambda p: smooth(p[2], .0, .03) * (1 - smooth(abs(p[0]), .025, .070))
    s = garment(top, torso(spec), .009, arm_at=2, vfn=v_at,
                folds=(torso_folds(waist=.0030, hang=.0030, pit=.0032, hem=1.04, calm=calm),
                       sleeve_folds(.0044, .400, gather=.0024), None),
                arms=sleeves([(.022, .011), (.100, .011), (.180, .012), (.225, .013), (.270, .013), (.350, .014),
                              (.385, .013), (.430, .010)]))
    rings = coat_skirt()
    n = len(rings[0])
    B.loft(top, rings, coat_weights, lambda u, r: (.6 * u, .9 * v_at(COAT[round(r * (len(COAT) - 1))][0])))
    skirt = Surface([p for r in rings for p in r],
                    [(r * n + i, (r + 1) * n + i, (r + 1) * n + (i + 1) % n, r * n + (i + 1) % n)
                     for r in range(len(rings) - 1) for i in range(n)])
    cuff(acc, .385, .441, .011, UV_TRIM, n=10)
    neck_sheet(acc, [(.012, .010, 1.290, 1.312, .0105), (.013, .012, 1.330, 1.348, .008),
                     (.009, .008, 1.331, 1.349, .005), (.007, .006, 1.322, 1.340, .004)], UV_COLLAR, start=.10, n=16, ref=0)
    # Trim above the hem, on the facets of the last strip of the coat.
    hem = [[vmix(a, b, t) for a, b in zip(rings[-2], rings[-1])] for t in (.68, .88)]
    sheet(acc, [swell(r, .0022) for r in hem], UV_TRIM, outward, closed=True, wfn=coat_weights)
    # Front edge of the coat: overlapping placket above and below the belt.
    patch(acc, s, [[(x, mix(1.276, 1.058, i / 9)) for x in (-.008, 0, .008)] for i in range(10)], .0032, UV_TRIM,
          wfn=coat_weights)
    ys = [y for y, *_ in COAT[1:-1]] + [hem[0][n // 2][1]]
    patch(acc, skirt, [[(x, y) for x in (-.008, 0, .008)] for y in ys], .0032, UV_TRIM, wfn=coat_weights)
    # Belt: wide leather band, wrapped end on the left, buckle in front.
    prof = [(1.0655, -.003), (1.0645, .0050), (1.0230, .0085), (1.0220, .0010)]
    belt = [[(p[0], y, p[2]) for p in swell(s.contour(max(y, 1.030)), o)] for y, o in prof]
    sheet(acc, belt, UV_TIE, outward, closed=True, wfn=coat_weights, ref=1)
    mid = max(p[2] for p in belt[1] + belt[2])
    for w, h, d, z, uv in ((.0200, .0180, .0034, .0004, UV_CORD), (.0125, .0105, .0030, .0024, UV_TIE)):
        B.blob(acc, (0, 1.044, mid + z), ((w, 0, 0), (0, h, 0), (0, 0, d)), coat_weights, uv, n=8, m=3, power=.45)
    # Sash: knot on the belt at the left hip and two ends of different length falling over the folds.
    c = max((p for p in belt[1] if p[2] > 0), key=lambda p: -abs(p[0] - .058))
    B.blob(acc, (c[0], 1.044, c[2] + .004), ((.0105, 0, -.004), (0, .0165, 0), (.003, 0, .0075)), coat_weights, UV_TIE,
           n=6, m=4, power=.75)
    for x0, x1, w, end, off in ((.062, .098, .013, .880, .0045), (.054, .070, .012, .845, .0075)):
        patch(acc, skirt, [[(mix(x0, x1, t) + w * (u - 1) * mix(.55, 1, t), mix(1.022, end, t) + .006 * (u - 1) * t)
                            for u in range(3)] for t in (0, .12, .45, 1)], off, UV_TIE, wfn=coat_weights)
    return [top, acc]


def tshirt():
    top, acc = B.Sub("Top", "body"), B.Sub("TopAccent", "body")
    rows = torso([(1.317, .007), (1.304, .0095), (1.286, .010), (1.243, .011), (1.196, .011), (1.163, .011),
                  (1.118, .012), (1.048, .017), (.985, .020), (.930, .021), (.900, .022)])

    # Short sleeves: a drag line from the shoulder and a wavy, open hem.
    def ripple(p):
        s, _ = B.arm_space(p)
        q = sub((abs(p[0]), p[1], p[2]), B.arm_point(s))
        a = math.atan2(dot(q, B.ARM_UP), q[2])
        return .0028 * smooth(s, .05, .10) * (1 - smooth(s, .135, .150)) * math.cos(3 * a + 40 * s + (0 if p[0] > 0 else 1))
    garment(top, rows, .009, arm_at=2, folds=(torso_folds(waist=.0030, hang=.0058, pit=.0035, hem=.90), ripple, None),
            arms=sleeves([(.022, .011), (.070, .012), (.118, .015), (.150, .017)]))
    cuff(top, .130, .157, .0165, UV_DETAIL2, thick=.0015)
    neckband(acc, rows, UV_TRIM)
    return [top, acc]


# ---------------------------------------------------------------- bottoms
def bare_band(sub_, y0, y1, off, rect, n=24, inner=.0050, wfn=B.body_weights):
    """Waistband on the bare body: rounded top edge turned in, lower edge tucked onto the garment."""
    prof = [(y0 - .002, inner), (y0, off), (y1, off), (y1, inner)]
    rings = [fit([body().radial(2 * PI * k / n, y, o) for k in range(n)], o) for y, o in prof]
    sheet(sub_, rings, rect, outward, closed=True, ref=1, wfn=wfn)


SKIRT = [(.950, 0, 0, 0), (.920, .1535, .0965, .1080), (.880, .1650, .1040, .1165), (.820, .1790, .1175, .1290),
         (.750, .1920, .1310, .1405), (.680, .2040, .1430, .1515), (.610, .2160, .1550, .1625), (.540, .2290, .1680, .1745)]


def pleated_skirt():
    b = B.Sub("Bottom", "body")
    pleats = 16
    rings = []
    for y, a, zf, zb in SKIRT:
        low = smooth(y, .930, .540)
        depth = mix(.0022, .0190, smooth(y, .950, .600))
        ring = []
        for k in range(pleats):
            # Knife pleat: broad outer face that rises to a sharp pressed edge, then folds back under
            # itself to the inner line. Every pleat opens a little differently towards the hem.
            own = 1 + .16 * low * math.sin(2.4 * k + .7)
            for f, d in ((.03, .72), (.690, 1.0), (.715, .0), (.975, .06)):
                t = 2 * PI * (k + f - .35) / pleats
                t += low * (.030 * math.sin(2 * t + .6) + .016 * math.sin(5 * t))       # sway of the hem
                s, c = math.sin(t), math.cos(t)
                r = body().radial(t, y, .0060, cz=-.003) if a == 0 else (a * s, y, (zf if c >= 0 else zb) * c - .003)
                wave = .0045 * low * math.cos(3 * t - .8)
                r = mad(r, norm((s, 0, c)), depth * own * d + wave)
                ring.append((r[0], y + .0030 * low * math.cos(3 * t - .8), r[2]))
        rings.append(fit(ring, .0058))
    ys = [y for y, *_ in SKIRT]
    B.loft(b, rings, B.skirt_weights, flat=True,
           uvfn=lambda u, v: (u, mix(.10, .98, (ys[0] - ys[round(v * (len(ys) - 1))]) / (ys[0] - ys[-1]))))
    bare_band(b, .981, .944, .0098, (0, .01, 1, .08), n=32, wfn=B.skirt_weights)
    return [b]


WAIST = [(.975, .006), (.945, .006), (.905, .0068), (.872, .0080)]


def leg_cuff(sub_, spec, rect, n=14):
    """Turned hem on both trouser legs. spec: (y, grow) rows, ending inside."""
    limb_band(sub_, [fit(spline_ring(r, n), .0055) for r in trousers(spec)], rect)


def shorts():
    b, acc = B.Sub("Bottom", "body"), B.Sub("TopAccent", "body")
    s = garment(b, torso(WAIST), .0055, crotch=.829,
                folds=(None, None, leg_folds(.0, ankle=.672, stack=.0036, thigh=.0034)),
                legs=trousers([(.800, .009), (.755, .013), (.715, .017), (.680, .019), (.655, .018)]))
    leg_cuff(b, [(.684, .012), (.682, .0215), (.648, .0225), (.650, .009)], UV_DETAIL)
    bare_band(b, .980, .950, .0095, UV_DETAIL2)
    for sg in (1, -1):
        patch(b, s, quad_grid((sg * .078, .935), (sg * .112, .915), (sg * .114, .907), (sg * .076, .927), 2, 1),
              .0020, UV_DETAIL)
        path = [body().front(sg * (.004 + .013 * math.sin(1.9 * t)), mix(.962, .900 + .008 * (sg > 0), t), .0125)
                for t in (i / 4 for i in range(5))]
        cord(acc, path, .0021, UV_CORD, n=4)
    return [b, acc]


def slim_pants():
    b = B.Sub("Bottom", "body")
    s = garment(b, torso(WAIST), .0052, crotch=.829,
                folds=(None, None, leg_folds(.0030, stack=.0028, thigh=.0020)),
                legs=trousers([(.800, .0075), (.700, .0078), (.600, .0080), (.527, .0085), (.482, .0085), (.437, .0085),
                               (.345, .0078), (.245, .0085), (.205, .0092), (.165, .0085), (.142, .0065)]))
    leg_cuff(b, [(.152, .004), (.150, .0088), (.112, .0092), (.114, .0055)], UV_DETAIL, n=12)
    bare_band(b, .980, .950, .0095, UV_DETAIL2)
    patch(b, s, quad_grid((-.004, .944), (.006, .944), (.005, .885), (-.003, .885), 1, 2), .0018, UV_DETAIL)
    return [b]


def cargo_pants():
    b, acc = B.Sub("Bottom", "body"), B.Sub("TopAccent", "body")
    legs = [(.800, .011), (.700, .018), (.600, .023), (.527, .025), (.482, .026), (.437, .026), (.345, .028),
            (.245, .033), (.205, .035), (.168, .033), (.140, .020)]
    s = garment(b, torso(WAIST), .0055, crotch=.822, legs=trousers(legs),
                folds=(None, None, leg_folds(.0062, stack=.0060, thigh=.0036)))
    leg_cuff(b, [(.156, .012), (.154, .0235), (.112, .0215), (.114, .013)], UV_DETAIL, n=12)
    bare_band(b, .980, .950, .0090, UV_DETAIL2)
    # Side pockets: bellows boxes on the outer thigh, laid onto the folded cloth, with a flap.
    for y0, y1, half, th, rect in ((.662, .560, .040, .0110, UV_DETAIL), (.676, .640, .043, .0150, UV_DETAIL2)):
        for m in (1, -1):
            rows = []
            for v in (0, 0, 1, 2, 2):
                y = mix(y0, y1, v / 2)
                rim_v = len(rows) in (0, 4)
                r = []
                for u in (-1, -1, 0, 1, 1):
                    rim = rim_v or len(r) in (0, 4)
                    h = s.ray((m * .4, y, u * half + .002), (-m, 0, 0))
                    r.append(add(h[0][1], (m * (-.003 if rim else th * (1 if u == 0 else .80)), 0, 0)))
                rows.append(r)
            sheet(b, rows, rect, lambda p, m=m: (m, 0, 0), ref=2)
    # Belt with buckle.
    ring = lambda y, o: fit([body().radial(2 * PI * k / 24, y, o) for k in range(24)], o)
    sheet(acc, [ring(.974, .007), ring(.974, .0115), ring(.956, .0115), ring(.956, .007)], UV_TRIM, outward,
          closed=True, ref=1)
    for w, h, z, uv in ((.0125, .0115, .0125, UV_CORD), (.0075, .0065, .0145, UV_TRIM)):
        B.blob(acc, body().front(0, .965, z), ((w, 0, 0), (0, h, 0), (0, 0, .0022)), B.body_weights, uv, n=8, m=3,
               power=.5)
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
    # Straight facets between the rings must clear the foot as well.
    for _ in range(3):
        for r in range(1, len(rings) - 1):
            for k in range(n):
                for q in ((r, (k + 1) % n), (r + 1, k), (r + 1, (k + 1) % n)):
                    m = vmix(rings[r][k], rings[q[0]][q[1]], .5)
                    hit = body().closest(m)
                    if m[1] < .010 or hit is None or hit[0] >= .0045: continue
                    for i, j in ((r, k), q): rings[i][j] = ground(mad(rings[i][j], hit[1], .0045 - hit[0]))
    end = mad(B.centroid(rings[-1]), (0, 0, 1), tip)
    rings.append([ground(vmix(end, p, .45)) for p in rings[-1]])
    uv = lambda u, v: (mix(rect[0], rect[2], u), mix(rect[1], rect[3], v))
    for m in (False, True):
        B.loft(sub_, [[mirror(p) for p in r] for r in rings] if m else rings, B.body_weights, uv, cap1=True)
    return rings


SOLE = [(-.0800, .000), (-.0720, .0220), (-.0480, .0360), (.0100, .0420), (.0650, .0480), (.1100, .0525),
        (.1500, .0430), (.1750, .0210), (.1840, .000)]


def sole(sub_, height, rect, grow=0.0, toe=0.0, foot_in=.004, lip=.0045, step=.0030):
    """Outsole on the ground for both feet: a welt lip under the upper, a crisp step back and the side
    wall below it. height(z) is the top of the welt; lip and step are its thickness and overhang."""
    side = [(x, z) for z, x in SOLE]
    outline = side + [(-x, z) for x, z in reversed(side[1:-1])]
    def loop(g, yfn):
        out = []
        for x, z in outline:
            n = norm((x / .05, 0, (z - .052) / .132))
            out.append((FOOT_X + x + n[0] * g, yfn(z), z + n[2] * g + toe * smooth(z, .08, .17)))
        return out
    inner = [(p[0], height(p[2]) + .001, p[2]) for p in fit(loop(grow - .009, height), .0045)]
    under = lambda z: height(z) - lip
    welt = [inner, loop(grow, height), loop(grow + .0008, under), loop(grow - step, under)]
    wall = [welt[-1], loop(grow - .0005, lambda z: .003), loop(grow - foot_in, lambda z: 0.0)]
    # Every band is a loft of its own, which keeps the edges of the welt sharp under smooth shading.
    for m in (False, True):
        for i, rings in enumerate((welt[:2], welt[1:3], welt[2:], wall)):
            v0, v1 = (0, .08, .30, .36, 1)[i:i + 2]
            uv = lambda u, v, v0=v0, v1=v1: (mix(rect[0], rect[2], u), mix(rect[1], rect[3], mix(v0, v1, v)))
            c = (FOOT_X * (-1 if m else 1), 0, .052)
            rr = [[mirror(p) for p in r] for r in rings] if m else rings
            want = {0: lambda p: (0, 1, 0), 2: lambda p: (0, -1, 0)}.get(i, lambda p, c=c: (p[0] - c[0], 0, p[2] - c[2]))
            a, b = rr[0], rr[1]
            total = sum(dot(cross(sub(b[(j + 1) % 16], a[j]), sub(a[(j + 1) % 16], b[j])), want(vmix(a[j], b[j], .5)))
                        for j in range(16))
            B.loft(sub_, rr, B.body_weights, uv, cap1=i == 3, flip=total < 0)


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


def strap(sub_, rings, v, half_angle, size, rect, off=.0015, n=4, slant=0.0):
    """Strap or lace over the instep, bent where the facets of the upper bend; size = (half width,
    half thickness). slant moves its two ends to different rings."""
    step = 2 * PI / len(rings[0])
    inner = [i * step for i in range(-4, 5) if abs(i * step) < half_angle - .05]
    path = [across(rings, v + slant * a / half_angle, a, off) for a in [-half_angle] + inner + [half_angle]]
    c = B.centroid(path)
    c = (c[0], c[1] - .03, c[2])
    for m in (False, True):
        q = [mirror(p) for p in path] if m else path
        cc = mirror(c) if m else c
        B.tube(sub_, q, lambda t: size, B.body_weights, rect, n=n, up=lambda p, cc=cc: sub(p, cc))


def both(sub_, c, axes, rect, **kw):
    """Blob on the left shoe and its mirror image."""
    B.blob(sub_, c, axes, B.body_weights, rect, **kw)
    B.blob(sub_, mirror(c), [mirror(a) for a in axes], B.body_weights, rect, **kw)


def ankle(y, grow, tilt=0.0):
    """Control ring around the ankle / calf; tilt raises the back."""
    k = key_at(B.LEG, y) if y >= .140 else (y, .084, .0285, .032, .040, -.014)
    return [(p[0], p[1] + tilt * smooth(-p[2], -.02, .05), p[2]) for p in B.leg_ring((y,) + tuple(k[1:]), grow)]


def sneakers():
    s, acc = B.Sub("Shoes", "body"), B.Sub("TopAccent", "body")
    # Padded collar: rolls over the rim, bulges and is drawn in below.
    r = upper(s, [ankle(.092, .0055, .004), ankle(.107, .0085, .004), ankle(.103, .0140, .004), ankle(.093, .0135, .003)],
              .010, (0, 0, .7, 1))
    sole(acc, lambda z: mix(.025, .020, smooth(z, -.02, .10)) + .006 * smooth(z, .13, .18), UV_TRIM, grow=.004)
    for v, sl in ((5.05, .16), (5.50, -.16), (5.95, .16)):
        strap(acc, r, v, .86, (.0034, .0026), UV_CORD, off=.0022, n=3, slant=sl)
    # Tongue standing out of the collar.
    c = across(r, 1.9, 0.0, .0015)
    both(s, c, ((.0155, 0, 0), (0, .018, -.005), (0, .0015, .0050)), (.72, 0, 1, .5), n=6, m=3, power=.7)
    return [s, acc]


def loafers():
    s, acc = B.Sub("Shoes", "body"), B.Sub("TopAccent", "body")
    # Low opening: slips under the ankle and leaves the instep free.
    r = upper(s, [ankle(.072, .0055, .004), ankle(.081, .0080, .004), ankle(.076, .0105, .004)], .0085, (0, 0, .7, 1), toe=.003)
    sole(s, lambda z: mix(.022, .0115, smooth(z, -.030, -.005)), (.72, 0, 1, .5), grow=.003, toe=.003, lip=.0040)
    # Penny strap with a raised keeper, and the seam of the apron in front of it.
    strap(acc, r, 5.0, 1.257, (.0100, .0026), UV_TRIM, off=.0018)
    both(acc, across(r, 5.0, 0.0, .0042), ((.0085, 0, 0), (0, .0035, -.0060), (0, .0016, .0010)), UV_CORD, n=6, m=3, power=.6)
    strap(s, r, 5.75, 1.00, (.0032, .0024), (.72, .5, 1, .7), off=.0012)
    return [s, acc]


def boots():
    s, acc = B.Sub("Shoes", "body"), B.Sub("TopAccent", "body")
    # Shaft with a rolled top; slack leather creases above the ankle.
    r = upper(s, [ankle(.290, .0110), ankle(.304, .0150), ankle(.298, .0185), ankle(.284, .0170), ankle(.190, .0165),
                  ankle(.150, .0190), ankle(.122, .0150)], .0115, (0, 0, .7, 1))
    sole(s, lambda z: mix(.031, .022, smooth(z, -.030, -.005)), (.72, 0, 1, .5), grow=.006, lip=.0050)
    for v in (3.35, 3.75, 8.35):
        strap(acc, r, v, .70, (.0036, .0030), UV_CORD, off=.0022, n=3)
    # Buckled ankle strap all the way round.
    base = [across(r, 6.35, 2 * PI * k / 10, 0.0) for k in range(10)]
    loop = lambda o, dy: [add(p, (0, dy, 0)) for p in swell_at(base, o)]
    limb_band(acc, [loop(-.003, .009), loop(.0045, .0075), loop(.0045, -.0075), loop(-.003, -.009)], UV_TRIM)
    out = max(base, key=lambda p: p[0])
    both(acc, add(out, (.0050, 0, 0)), ((0, 0, .0085), (0, .0098, 0), (.0026, 0, 0)), UV_CORD, n=6, m=3, power=.5)
    return [s, acc]


def swell_at(ring, off):
    """swell() for a ring around a limb instead of the body axis."""
    c = B.centroid(ring)
    return [mad(p, norm((p[0] - c[0], 0, p[2] - c[2])), off) for p in ring]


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
