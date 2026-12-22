#!/usr/bin/env python3
"""Builds the "anime_v1" character template pack used by core_engine/CharacterGenerator.

    python3 scripts/build_anime_template.py [output_dir]

Standard library only. Output (default assets/character_templates/anime_v1):
  manifest.json            presets, morph / part catalog, UV landmarks for the texture baker
  base_body.glb            submeshes Face, Eyes, Skin + face, body and expression morph targets
  parts/<slot>/<id>.glb    hair, outfit, shoes and accessories on the same skeleton

Space: metres, Y up, the character faces +Z and +X is its left (AnimationAuthoring.hpp).

How the shapes are made:
  * Head: guide-curve loft (front / side / back profile per row) + sculpted bumps. The grid is
    warped so that edge loops run exactly along the eye openings and the lip line; the eyes are
    real holes with recessed eye surfaces, the lips a real slit with a mouth cavity behind it.
  * Body and garments: quad cages (torso with arm and leg loops) smoothed by Catmull-Clark.
  * Hair: swept, tapered ribbons with a lens cross-section, laid over the skull.
  * Morphs are functions of position + skin weights, evaluated on every mesh, so clothes and
    hair follow the body exactly.
"""
import json
import math
import os
import random
import struct
import sys

PI = math.pi
CHIN = 1.370  # model-space height of the chin; face code uses heights relative to it


# ---------------------------------------------------------------- math
def add(a, b): return (a[0] + b[0], a[1] + b[1], a[2] + b[2])
def sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def mul(a, s): return (a[0] * s, a[1] * s, a[2] * s)
def mad(a, b, s): return (a[0] + b[0] * s, a[1] + b[1] * s, a[2] + b[2] * s)
def dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def length(a): return math.sqrt(dot(a, a))
def norm(a, fallback=(0.0, 1.0, 0.0)):
    n = length(a)
    return (a[0] / n, a[1] / n, a[2] / n) if n > 1e-12 else fallback
def mix(a, b, t): return a + (b - a) * t
def vmix(a, b, t): return (mix(a[0], b[0], t), mix(a[1], b[1], t), mix(a[2], b[2], t))
def clamp(x, a=0.0, b=1.0): return a if x < a else b if x > b else x
def smooth(x, a, b):
    t = clamp((x - a) / (b - a))
    return t * t * (3 - 2 * t)
def gauss(x, c, s): return math.exp(-((x - c) / s) ** 2)
def sgn(x): return -1.0 if x < 0 else 1.0
def spow(x, e): return sgn(x) * abs(x) ** e
def mirror(p): return (-p[0], p[1], p[2])
def rad(d): return d * PI / 180


def catmull(p0, p1, p2, p3, t):
    return 0.5 * (2 * p1 + (p2 - p0) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t +
                  (3 * p1 - p0 - 3 * p2 + p3) * t * t * t)


def curve(keys, t):
    """Catmull-Rom through equally spaced keys (floats or tuples), t in 0..1."""
    n = len(keys) - 1
    x = clamp(t) * n
    i = min(int(x), n - 1)
    f = x - i
    a, b, c, d = keys[max(i - 1, 0)], keys[i], keys[i + 1], keys[min(i + 2, n)]
    if isinstance(b, tuple):
        return tuple(catmull(a[k], b[k], c[k], d[k], f) for k in range(len(b)))
    return catmull(a, b, c, d, f)


# ---------------------------------------------------------------- skeleton
ARM_L = (0.137, 1.282, -0.012)
ARM_DIR = norm((0.766, -0.643, 0.0))
ARM_UP = (0.643, 0.766, 0.0)
ELBOW, WRIST = 0.232, 0.452  # distance along the arm


def arm_point(s, up=0.0, front=0.0):
    p = mad(ARM_L, ARM_DIR, s)
    return (p[0] + ARM_UP[0] * up, p[1] + ARM_UP[1] * up, p[2] + front)


def build_skeleton():
    b = [("Hips", None, (0, 0.930, 0)), ("Spine", "Hips", (0, 1.020, 0)),
         ("Chest", "Spine", (0, 1.130, -0.004)), ("Neck", "Chest", (0, 1.318, -0.014)),
         ("Head", "Neck", (0, 1.392, -0.008)),
         ("LeftEye", "Head", (0.0365, CHIN + .098, 0.060)),
         ("RightEye", "Head", (-0.0365, CHIN + .098, 0.060))]
    for side, s in (("Left", 1), ("Right", -1)):
        def m(p): return p if s > 0 else mirror(p)
        b += [(side + "Shoulder", "Chest", m((0.028, 1.292, -0.010))),
              (side + "Arm", side + "Shoulder", m(ARM_L)),
              (side + "ForeArm", side + "Arm", m(arm_point(ELBOW))),
              (side + "Hand", side + "ForeArm", m(arm_point(WRIST)))]
    for side, s in (("Left", 1), ("Right", -1)):
        def m(p): return p if s > 0 else mirror(p)
        b += [(side + "UpLeg", "Hips", m((0.079, 0.885, 0.0))),
              (side + "Leg", side + "UpLeg", m((0.082, 0.480, 0.003))),
              (side + "Foot", side + "Leg", m((0.084, 0.078, -0.016)))]
    for side, s in (("L", 1), ("R", -1)):
        b += [("Hair_Front_%s_1" % side, "Head", (s * .066, CHIN + .125, .060)),
              ("Hair_Front_%s_2" % side, "Hair_Front_%s_1" % side, (s * .080, CHIN + .040, .050))]
    b += [("Hair_Back_1", "Head", (0, 1.455, -.108)), ("Hair_Back_2", "Hair_Back_1", (0, 1.290, -.125)),
          ("Hair_Back_3", "Hair_Back_2", (0, 1.100, -.135))]
    for side, s in (("L", 1), ("R", -1)):
        b += [("Hair_Tail_%s_1" % side, "Head", (s * .105, 1.540, -.045)),
              ("Hair_Tail_%s_2" % side, "Hair_Tail_%s_1" % side, (s * .165, 1.290, -.050))]
    for n, d in (("F", (0, 1)), ("B", (0, -1)), ("L", (1, 0)), ("R", (-1, 0))):
        b += [("Skirt_%s_1" % n, "Hips", (d[0] * .135, .950, d[1] * .095)),
              ("Skirt_%s_2" % n, "Skirt_%s_1" % n, (d[0] * .185, .810, d[1] * .150))]
    return [(n, p, tuple(float(c) for c in q)) for n, p, q in b]


SKELETON = build_skeleton()
BONE = {n: i for i, (n, _, _) in enumerate(SKELETON)}
BPOS = {n: p for n, _, p in SKELETON}
HEAD_SET = {"Head", "LeftEye", "RightEye"} | {n for n in BONE if n.startswith("Hair_")}
ARM_SET = {s + b for s in ("Left", "Right") for b in ("Arm", "ForeArm", "Hand")}
LEG_SET = {s + b for s in ("Left", "Right") for b in ("UpLeg", "Leg", "Foot")}


def blend(a, b, t):
    if t <= 0: return dict(a)
    if t >= 1: return dict(b)
    out = {k: w * (1 - t) for k, w in a.items()}
    for k, w in b.items():
        out[k] = out.get(k, 0) + w * t
    return out


def top4(w):
    items = sorted(((v, k) for k, v in w.items() if v > 0.004), reverse=True)[:4]
    t = sum(v for v, _ in items)
    return {k: v / t for v, k in items}


def arm_space(p):
    """(distance along the arm, distance from its axis) for the arm on p's side."""
    d = sub((abs(p[0]), p[1], p[2]), ARM_L)
    s = dot(d, ARM_DIR)
    return s, length(mad(d, ARM_DIR, -s))


def body_weights(p):
    """Capsule skinning for body and clothes: smooth hand-over at every joint, with the arm
    capsule limited by its radial distance so that the flank stays on the spine."""
    x, y, z = p
    ax = abs(x)
    side = "Left" if x >= 0 else "Right"
    w = blend({"Hips": 1.0}, {"Spine": 1.0}, smooth(y, .955, 1.055))
    w = blend(w, {"Chest": 1.0}, smooth(y, 1.075, 1.175))
    w = blend(w, {side + "Shoulder": 1.0}, .75 * smooth(ax, .035, .115) * smooth(y, 1.17, 1.265))
    w = blend(w, {"Neck": 1.0}, smooth(y, 1.295, 1.345) * (1 - smooth(ax, .050, .090)))
    w = blend(w, {"Head": 1.0}, smooth(y + .45 * (z + .010), 1.362, 1.408) * (1 - smooth(ax, .09, .13)))
    s, r = arm_space(p)
    if y < .95 and ax < .30:
        leg = {"LeftUpLeg": smooth(x, -.022, .022), "RightUpLeg": 1 - smooth(x, -.022, .022)}
        leg = blend(leg, {side + "Leg": 1.0}, 1 - smooth(y, .435, .530))
        leg = blend(leg, {side + "Foot": 1.0}, 1 - smooth(y, .055, .110))
        w = blend(w, leg, 1 - smooth(y + .10 * ax, .800, .935))
    arm = blend({side + "Arm": 1.0}, {side + "ForeArm": 1.0}, smooth(s, ELBOW - .038, ELBOW + .038))
    arm = blend(arm, {side + "Hand": 1.0}, smooth(s, WRIST - .022, WRIST + .020))
    return top4(blend(w, arm, smooth(s, -.040, .050) * (1 - smooth(r, .095, .140))))


def skirt_weights(p):
    x, y, z = p
    a = math.atan2(x, z)
    c, s = math.cos(a), math.sin(a)
    fb, lr = ("F" if c >= 0 else "B"), ("L" if s >= 0 else "R")
    low = 1 - smooth(y, .765, .865)
    w = {}
    for n, k in ((fb, c * c), (lr, s * s)):
        w["Skirt_%s_1" % n] = k * (1 - low)
        w["Skirt_%s_2" % n] = k * low
    return top4(blend(body_weights((x * .5, max(y, .96), z)), w, 1 - smooth(y, .905, .990)))


def head_weights(_p): return {"Head": 1.0}


def chain_weights(p, chain, start, soft=.05):
    """Head -> bones of a hair chain, handing over around each bone's height."""
    w = {"Head": 1.0}
    for i, b in enumerate(chain):
        y = BPOS[b][1] if i else start
        w = blend(w, {b: 1.0}, 1 - smooth(p[1], y - soft, y + soft * .6))
    return top4(w)


def front_hair_weights(p):
    s = "L" if p[0] >= 0 else "R"
    w = chain_weights(p, ["Hair_Front_%s_1" % s, "Hair_Front_%s_2" % s], CHIN + .135, .04)
    return top4(blend({"Head": 1.0}, w, .35 + .65 * smooth(abs(p[0]), .015, .060)))


def back_hair_weights(p):
    return chain_weights(p, ["Hair_Back_1", "Hair_Back_2", "Hair_Back_3"], 1.430, .06)


def tail_weights(side):
    chain = ["Hair_Tail_%s_1" % side, "Hair_Tail_%s_2" % side]
    return lambda p: chain_weights(p, chain, 1.545, .05)


# ---------------------------------------------------------------- mesh containers
class Sub:
    """A submesh: vertices with uv, weights, smoothing key; expression deltas per vertex."""
    def __init__(self, mat, kind):
        self.mat, self.kind = mat, kind
        self.pos, self.uv, self.w, self.key, self.faces = [], [], [], [], []
        self.expr = {}  # name -> {vertex: delta}

    def vert(self, p, uv, w, group=0):
        self.pos.append(p)
        self.uv.append(uv)
        self.w.append(w)
        self.key.append((round(p[0], 6), round(p[1], 6), round(p[2], 6), group))
        return len(self.pos) - 1

    def tris(self):
        for f in self.faces:
            for i in range(1, len(f) - 1):
                yield f[0], f[i], f[i + 1]


_group = [0]
def new_group():
    _group[0] += 1
    return _group[0]


def orient(points, faces, centre_of):
    """Flips all faces if they point inwards (towards centre_of(face index)) on average."""
    total = 0.0
    for i, f in enumerate(faces):
        a, b, c = points[f[0]], points[f[1]], points[f[2]]
        n = cross(sub(b, a), sub(c, a))
        if len(f) == 4:
            n = add(n, cross(sub(c, a), sub(points[f[3]], a)))
        mid = mul(add(add(a, b), c), 1 / 3)
        total += dot(n, sub(mid, centre_of(i)))
    return [tuple(reversed(f)) for f in faces] if total < 0 else faces


def centroid(ring):
    n = len(ring)
    return (sum(p[0] for p in ring) / n, sum(p[1] for p in ring) / n, sum(p[2] for p in ring) / n)


def loft(sub_, rings, wfn, uvfn, closed=True, cap0=False, cap1=False, group=None, flat=False,
         flip=None):
    """Skins equal-size rings of points. uvfn(i / n, r / (rows - 1)) -> uv. A closed loft gets a
    duplicated uv seam. flat: every strip of faces between two columns is its own smooth group."""
    g = new_group() if group is None else group
    n, m = len(rings[0]), len(rings)
    cols = n if closed else n - 1
    cents = [centroid(r) for r in rings]
    faces, centres = [], []
    if flat:
        for i in range(cols):
            gg = new_group()
            ids = [[sub_.vert(rings[r][(i + k) % n], uvfn((i + k) / cols, r / (m - 1)),
                              wfn(rings[r][(i + k) % n]), gg) for r in range(m)] for k in (0, 1)]
            for r in range(m - 1):
                faces.append((ids[0][r], ids[0][r + 1], ids[1][r + 1], ids[1][r]))
                centres.append(r)
    else:
        ids = []
        for r in range(m):
            ids.append([sub_.vert(rings[r][i % n], uvfn(i / cols, r / (m - 1)), wfn(rings[r][i % n]), g)
                        for i in range(cols + 1)])
        for r in range(m - 1):
            for i in range(cols):
                faces.append((ids[r][i], ids[r + 1][i], ids[r + 1][i + 1], ids[r][i + 1]))
                centres.append(r)
    if flip is None:
        good = orient(sub_.pos, faces, lambda k: vmix(cents[centres[k]], cents[centres[k] + 1], .5))
    else:
        good = [tuple(reversed(f)) for f in faces] if flip else faces
    flipped = good is not faces
    sub_.faces += good
    for do, r in ((cap0, 0), (cap1, m - 1)):
        if not do: continue
        c = sub_.vert(cents[r], uvfn(.5, r / (m - 1)), wfn(cents[r]), g)
        ring = [sub_.vert(rings[r][i], uvfn(i / cols, r / (m - 1)), wfn(rings[r][i]), g) for i in range(n)]
        for i in range(n):
            f = (c, ring[i], ring[(i + 1) % n])
            if (r == 0) == flipped: f = (f[0], f[2], f[1])
            sub_.faces.append(f)
    return g


def frames(path, up):
    """Tangent / side / up for each path point; `up` is a function of the point."""
    out = []
    for i, p in enumerate(path):
        t = norm(sub(path[min(i + 1, len(path) - 1)], path[max(i - 1, 0)]))
        u = up(p)
        u = norm(mad(u, t, -dot(u, t)), (0, 0, 1))
        out.append((t, cross(t, u), u))
    return out


def tube(sub_, path, radius, wfn, rect=(0, 0, 1, 1), n=8, up=lambda p: (0, 0, 1), closed=False,
         caps=True, group=None):
    """Tube with elliptical section; radius(t) -> r or (side, up)."""
    fr = frames(path, up)
    if closed:
        path = path + [path[0]]
        k = len(path) - 1
        fr = []
        for i in range(k + 1):
            t = norm(sub(path[(i + 1) % k], path[(i - 1) % k]))
            u = up(path[i % k])
            u = norm(mad(u, t, -dot(u, t)), (0, 0, 1))
            fr.append((t, cross(t, u), u))
    rings = []
    for i, p in enumerate(path):
        r = radius(i / (len(path) - 1))
        rs, ru = r if isinstance(r, tuple) else (r, r)
        rings.append([mad(mad(p, fr[i][1], rs * math.cos(2 * PI * k / n)), fr[i][2],
                          ru * math.sin(2 * PI * k / n)) for k in range(n)])
    uv = lambda a, b: (mix(rect[0], rect[2], a), mix(rect[1], rect[3], b))
    return loft(sub_, rings, wfn, uv, True, caps and not closed, caps and not closed, group)


def blob(sub_, c, axes, wfn, rect=(0, 0, 1, 1), n=10, m=6, power=1.0):
    """Ellipsoid / rounded box (power < 1) with half-axis vectors `axes`."""
    rings = []
    for j in range(m + 1):
        t = PI * (j + (.02 if j == 0 else -.02 if j == m else 0)) / m
        ring = []
        for i in range(n):
            a = 2 * PI * i / n
            x, y, z = (spow(math.sin(t), power) * spow(math.cos(a), power), spow(math.cos(t), power),
                       spow(math.sin(t), power) * spow(math.sin(a), power))
            ring.append(mad(mad(mad(c, axes[0], x), axes[1], y), axes[2], z))
        rings.append(ring)
    return loft(sub_, rings, wfn, lambda a, b: (mix(rect[0], rect[2], a), mix(rect[1], rect[3], b)))


# ---------------------------------------------------------------- Catmull-Clark cages
class Cage:
    def __init__(self):
        self.v, self.f = [], []  # points; faces as (indices, corner uvs)

    def add(self, pts):
        n = len(self.v)
        self.v += pts
        return list(range(n, n + len(pts)))

    def subdivide(self):
        nv = len(self.v)
        face_pts, edges = [], {}
        vf = [[] for _ in range(nv)]
        for fi, (f, _) in enumerate(self.f):
            face_pts.append(centroid([self.v[i] for i in f]))
            for k, a in enumerate(f):
                b = f[(k + 1) % len(f)]
                edges.setdefault((min(a, b), max(a, b)), []).append(fi)
                vf[a].append(fi)
        ve = [[] for _ in range(nv)]
        for (a, b), fs in edges.items():
            ve[a].append((b, len(fs)))
            ve[b].append((a, len(fs)))
        out = []
        for i, p in enumerate(self.v):
            border = [b for b, c in ve[i] if c == 1]
            if border:
                if len(border) == 2:
                    p = add(mul(p, .75), mul(add(self.v[border[0]], self.v[border[1]]), .125))
            elif vf[i]:
                n = len(vf[i])
                fa = centroid([face_pts[k] for k in vf[i]])
                ea = centroid([vmix(p, self.v[b], .5) for b, _ in ve[i]])
                p = mul(add(add(fa, mul(ea, 2)), mul(p, n - 3)), 1 / n)
            out.append(p)
        base_e = len(out)
        eidx = {}
        for (a, b), fs in edges.items():
            eidx[(a, b)] = len(out)
            m = vmix(self.v[a], self.v[b], .5)
            out.append(m if len(fs) == 1 else vmix(m, vmix(face_pts[fs[0]], face_pts[fs[1]], .5), .5))
        del base_e
        base_f = len(out)
        out += face_pts
        nf = []
        for fi, (f, uv) in enumerate(self.f):
            k = len(f)
            cu = (sum(c[0] for c in uv) / k, sum(c[1] for c in uv) / k)
            for i in range(k):
                a, b, z = f[i], f[(i + 1) % k], f[i - 1]
                ub, uz = uv[(i + 1) % k], uv[i - 1]
                nf.append(((a, eidx[(min(a, b), max(a, b))], base_f + fi, eidx[(min(a, z), max(a, z))]),
                           (uv[i], ((uv[i][0] + ub[0]) / 2, (uv[i][1] + ub[1]) / 2), cu,
                            ((uv[i][0] + uz[0]) / 2, (uv[i][1] + uz[1]) / 2))))
        self.v, self.f = out, nf
        return self

    def emit(self, sub_, wfn):
        g = new_group()
        ids, cache = {}, {}
        for f, uv in self.f:
            out = []
            for i, t in zip(f, uv):
                k = (i, round(t[0], 5), round(t[1], 5))
                if k not in ids:
                    if i not in cache: cache[i] = wfn(self.v[i])
                    ids[k] = sub_.vert(self.v[i], t, cache[i], g)
                out.append(ids[k])
            sub_.faces.append(tuple(out))
        return self

    def strip(self, rings, uv, flip, closed=True):
        """Quads between index rings; uv(column, row) in ring units."""
        n = len(rings[0])
        for r in range(len(rings) - 1):
            for j in range(n if closed else n - 1):
                k = (j + 1) % n
                f = [rings[r][j], rings[r + 1][j], rings[r + 1][k], rings[r][k]]
                t = [uv(j, r), uv(j, r + 1), uv(j + 1, r + 1), uv(j + 1, r)]
                if flip: f.reverse(); t.reverse()
                self.f.append((tuple(f), tuple(t)))

    def cap(self, ring, t, flip):
        c = self.add([centroid([self.v[i] for i in ring])])[0]
        for j in range(0, len(ring), 2):
            f = [c, ring[j], ring[(j + 1) % len(ring)], ring[(j + 2) % len(ring)]]
            if not flip: f.reverse()
            self.f.append((tuple(f), (t, t, t, t)))


GROW12 = 3 / (2 + math.cos(rad(30)))  # undo the shrink of a cubic B-spline through n points
GROW8 = 3 / (2 + math.cos(rad(45)))


def row(y, a, zf, zb, cz=0.0, dyf=0.0, dyb=0.0, bust=0.0, gap=None, side=0.0):
    return dict(y=y, a=a, zf=zf, zb=zb, cz=cz, dyf=dyf, dyb=dyb, bust=bust, gap=gap, side=side)


def ring12(r, open_front):
    pts = []
    for k in range(13 if open_front else 12):
        t = rad(30 * k)
        s, c = math.sin(t), math.cos(t)
        z = (r["zf"] if c >= 0 else r["zb"]) * c * GROW12
        y = r["y"] + (r["dyf"] * c * c if c > 0 else r["dyb"] * c * c)
        if k in (1, 11): z += r["bust"]
        if k in (2, 10): z += r["bust"] * .55
        x = r["a"] * s * GROW12
        if open_front and k in (0, 12):
            x = r["gap"] if k == 0 else -r["gap"]
            z = r["zf"] * GROW12 * math.sqrt(max(0, 1 - (x / r["a"] / GROW12) ** 2))
        elif open_front and k in (1, 11) and r["gap"] > r["a"] * .30:
            x = sgn(x) * max(abs(x), r["gap"] + .018)
        pts.append((x, y, z + r["cz"]))
    return pts


def limb_ring(c, side, front, back=None):
    """8 points; angle 0 = front, 90 = side."""
    back = mul(front, -1) if back is None else back
    out = []
    for j in range(8):
        a = rad(45 * j)
        q = mad(c, side, math.sin(a) * GROW8)
        out.append(mad(q, front if math.cos(a) >= 0 else back, abs(math.cos(a)) * GROW8))
    return out


def arm_ring(s, rz, ru=None, up=0.0, bend=0.0):
    ru = rz if ru is None else ru
    return limb_ring(arm_point(s, up, bend), mul(ARM_UP, ru), (0, 0, rz))


# Body rows, top to bottom. Row 4..6 hold the arm loops, the last row the leg loops.
BODY = [row(1.388, .0320, .0230, .042, -.004), row(1.352, .0338, .0285, .0440, -.005),
        row(1.322, .043, .032, .054, -.008, -.010, .008), row(1.304, .076, .048, .064, -.008, -.018, .006),
        row(1.286, .124, .070, .076, -.008, -.026, .0), row(1.243, .142, .089, .083, -.006, -.010, 0, .006),
        row(1.196, .128, .092, .080, -.003, 0, 0, .020), row(1.163, .118, .090, .075, 0, 0, 0, .024),
        row(1.118, .107, .080, .069, .001, 0, 0, .007), row(1.048, .093, .071, .062, .001),
        row(.990, .110, .076, .073, 0), row(.930, .141, .083, .094, -.002), row(.872, .152, .080, .098, -.004)]
ARM_AT = 4
ARM = [(.022, .047, .046), (.070, .0425, .0425), (.150, .0355, .036), (.205, .0315, .032),
       (.240, .0310, .0315), (.285, .0325, .032), (.350, .0285, .027), (.415, .0225, .021), (.447, .0205, .0185)]
LEG = [(.800, .081, .079, .082, .082, -.004), (.700, .082, .070, .074, .072, 0), (.590, .082, .0575, .061, .060, .002),
       (.520, .082, .050, .053, .052, .003), (.478, .082, .0465, .051, .046, .004), (.430, .083, .0450, .046, .048, 0),
       (.350, .084, .0475, .044, .056, -.004), (.240, .084, .0385, .037, .045, -.007),
       (.140, .084, .0275, .028, .032, -.012)]


def leg_ring(k, grow=0.0):
    y, cx, rx, f, b, cz = k
    return limb_ring((cx, y, cz), (rx + grow, 0, 0), (0, 0, f + grow), (0, 0, -b - grow))


def torso_v(y): return clamp((1.40 - y) / .57)


def body_cage(rows, arms=None, legs=None, open_front=False, torso_rect=(0, 0, .60, .9),
              arm_rect=(.63, 0, .80, .9), leg_rect=(.83, 0, 1, .9), crotch=.838, arm_at=ARM_AT,
              hand=False, foot=False, vfn=None):
    """Torso rings with optional sleeves / trouser legs. arms: list of 8-point rings for the left
    arm (mirrored for the right); legs likewise. Winding is outward."""
    c = Cage()
    rings = [c.add(ring12(r, open_front)) for r in rows]
    n = 12
    y0, y1 = rows[0]["y"], rows[-1]["y"]
    vfn = vfn or (lambda y: clamp((y0 - y) / max(y0 - y1, 1e-6)))
    def tuv(k, r):
        # u = .5 of the island is the front centre.
        u = k / 12 + .5
        return (mix(torso_rect[0], torso_rect[2], u), mix(torso_rect[1], torso_rect[3], vfn(rows[r]["y"])))
    def tuv_at(k, r, cell):
        u = k / 12 + (.5 if cell < 6 else -.5)
        return (mix(torso_rect[0], torso_rect[2], u), tuv(k, r)[1])
    m = 13 if open_front else 12
    for r in range(len(rows) - 1):
        for k in range(n):
            if arms is not None and r in (arm_at, arm_at + 1) and k in (2, 3, 8, 9): continue
            q = (k + 1) % m
            c.f.append(((rings[r][k], rings[r + 1][k], rings[r + 1][q], rings[r][q]),
                        (tuv_at(k, r, k), tuv_at(k, r + 1, k), tuv_at(k + 1, r + 1, k), tuv_at(k + 1, r, k))))
    def limb(loop, pts, rect, right, cap_end, shift):
        rr = [loop] + [c.add([mirror(p) for p in ring] if right else ring) for ring in pts]
        nr = len(rr) - 1
        uv = lambda j, r: (mix(rect[0], rect[2], ((j + shift) / 8)), mix(rect[1], rect[3], r / nr))
        c.strip(rr, uv, right)
        if cap_end: c.cap(rr[-1], (mix(rect[0], rect[2], .5), rect[3]), right)
    if arms:
        a, b, d = (rings[arm_at + i] for i in range(3))
        # Angles 0 front, 45 top-front, 90 top ... matching limb_ring.
        limb([b[2], a[2], a[3], a[4], b[4], d[4], d[3], d[2]], arms, arm_rect, False, hand, 0)
        limb([b[10], a[10], a[9], a[8], b[8], d[8], d[9], d[10]], arms, arm_rect, True, hand, 0)
    if legs:
        x = c.add([(0, crotch, -.006)])[0]
        q = rings[-1]
        # Leg ring angles: 0 front, 90 outer side, 270 inner side.
        limb([q[1], q[2], q[3], q[4], q[5], q[6], x, q[0]], legs, leg_rect, False, foot, 0)
        limb([q[11], q[10], q[9], q[8], q[7], q[6], x, q[0]], legs, leg_rect, True, foot, 0)
    return c


# ---------------------------------------------------------------- head surface
# yF, yS, yB: height of the row at the front, side and back; a: half width; zF, zB: depth;
# n: superellipse exponent (2 = ellipse, more = boxier). Heights relative to the chin.
HEAD_ROWS = [
    (.2450, .2450, .2450, .0010, .0010, .0010, 2.0),
    (.2385, .2395, .2380, .0330, .0320, .0420, 2.0),
    (.2200, .2210, .2180, .0580, .0580, .0740, 2.0),
    (.1940, .1940, .1920, .0740, .0755, .0940, 2.05),
    (.1640, .1640, .1640, .0815, .0845, .1030, 2.15),
    (.1340, .1340, .1360, .0835, .0875, .1040, 2.25),
    (.1060, .1060, .1100, .0825, .0865, .0985, 2.25),
    (.0800, .0820, .0880, .0800, .0865, .0890, 2.2),
    (.0560, .0610, .0720, .0755, .0870, .0790, 2.1),
    (.0340, .0440, .0600, .0685, .0865, .0690, 2.0),
    (.0180, .0310, .0500, .0600, .0855, .0610, 1.95),
    (.0050, .0200, .0410, .0510, .0820, .0550, 1.9),
    (-.0030, .0120, .0320, .0430, .0690, .0520, 1.95),
    (.0020, .0060, .0220, .0385, .0450, .0500, 2.0),
    (-.0080, -.0060, .0020, .0360, .0265, .0490, 2.0),
    (-.0300, -.0300, -.0300, .0350, .0238, .0500, 2.0)]

EYE_X, EYE_Y, EYE_HX, EYE_HT, EYE_HB = .0365, .0970, .0215, .0190, .0185
MOUTH_Y, MOUTH_W = .0325, .0150


def mouth_y(x): return MOUTH_Y + .0016 * min(1.6, (x / MOUTH_W) ** 2)


def bumps(x, y):
    """Sculpted relief added along +z on the front of the face."""
    ax = abs(x)
    d = .0115 * gauss(x, 0, .0058) * gauss(y, .0600, .0085 if y < .060 else .0140)   # nose tip
    d += .0040 * gauss(x, 0, .0070) * gauss(y, .0880, .0180)                          # bridge
    d -= .0050 * gauss(ax, EYE_X, .0200) * gauss(y, EYE_Y, .0170)                     # eye sockets
    d += .0015 * gauss(ax, .034, .022) * gauss(y, .1300, .0110)                       # brow ridge
    d += .0022 * gauss(x, 0, .0110) * gauss(y, .0375, .0042)                          # upper lip
    d += .0024 * gauss(x, 0, .0095) * gauss(y, .0275, .0042)                          # lower lip
    d -= .0022 * gauss(x, 0, .0130) * gauss(y, .0200, .0040)                          # under the lip
    d += .0022 * gauss(x, 0, .0120) * gauss(y, .0080, .0070)                          # chin
    d += .0020 * gauss(ax, .042, .020) * gauss(y, .0560, .0180)                       # cheeks
    return d


def head_row(t):
    t = clamp(t, 0, len(HEAD_ROWS) - 1)
    return curve(HEAD_ROWS, t / (len(HEAD_ROWS) - 1))


def head_point(theta, t):
    """theta 0 = front, +90 deg = the character's left. Height is relative to the chin."""
    yf, ys, yb, a, zf, zb, n = head_row(t)
    s, c = math.sin(theta), math.cos(theta)
    e = 2 / n
    x = a * spow(s, e)
    z = (zf if c >= 0 else zb) * spow(c, e)
    y = ys + ((yf if c >= 0 else yb) - ys) * c * c
    if c > 0: z += bumps(x, y) * smooth(c, .05, .5)
    return (x, y, z)


_solve = {}
def front_param(x, y):
    """(theta, t) of the front-surface point at frontal position (x, y)."""
    k = (round(x, 6), round(y, 6))
    if k in _solve: return _solve[k]
    lo, hi = 0.0, 11.5
    for _ in range(30):  # front height falls monotonically down to the chin
        m = (lo + hi) / 2
        if head_row(m)[0] > y: lo = m
        else: hi = m
    t, th = lo, math.asin(clamp(x / max(head_row(lo)[3], 1e-4), -.97, .97))
    for _ in range(25):
        p = head_point(th, t)
        ex, ey = x - p[0], y - p[1]
        if abs(ex) + abs(ey) < 1e-7: break
        h = 1e-4
        pa, pb = head_point(th + h, t), head_point(th, t + h)
        a, b, c, d = (pa[0] - p[0]) / h, (pb[0] - p[0]) / h, (pa[1] - p[1]) / h, (pb[1] - p[1]) / h
        det = a * d - b * c
        if abs(det) < 1e-9: break
        th += clamp((ex * d - b * ey) / det, -.2, .2)
        t = clamp(t + clamp((a * ey - ex * c) / det, -.5, .5), 0, 11.8)
        th = clamp(th, -1.5, 1.5)
    _solve[k] = (th, t)
    return th, t


def front_z(x, y): return head_point(*front_param(x, y))[2]


# Face UV: arc length along the row from the face centre, equal scale in both directions for
# the visible face; the back and crown (under hair) are compressed into the remaining border.
UV_SCALE, FACE_ARC, CHIN_V = 4.3, .083, .905


def face_uv(theta, t):
    n = 10
    arc, prev = 0.0, head_point(0, t)
    for i in range(1, n + 1):
        p = head_point(theta * i / n, t)
        arc += length(sub(p, prev))
        prev = p
    arc_uv = min(arc, FACE_ARC) * UV_SCALE + max(0, arc - FACE_ARC) * .45
    y = prev[1]
    if t < 11.5: v = CHIN_V - min(y, .165) * UV_SCALE
    else: v = CHIN_V + .020 + (t - 11.5) * .017
    if t < 11.5 and y > .165: v -= (y - .165) * .95
    return (.5 + sgn(theta) * min(arc_uv, .47), v)


def front_uv(x, y): return face_uv(*front_param(x, y))


# Reserved swatches of the face texture (top strip, clear of the head's own uv).
LASH_UV, CAVITY_RECT, EAR_RECT = (.05, .05), (.12, .01, .30, .10), (.34, .01, .46, .10)


def eye_outline(alpha):
    """Eye opening, eye-local for the left eye (x towards the temple)."""
    c, s = math.cos(alpha), math.sin(alpha)
    x = EYE_HX * spow(c, .86)
    y = (EYE_HT if s > 0 else EYE_HB) * spow(s, .84)
    y += .0022 * (x / EYE_HX) - .0010 * (x / EYE_HX) ** 2   # outer corner slightly higher
    return x, y


OUT_N = 180
_top = [eye_outline(PI - PI * i / OUT_N) for i in range(OUT_N + 1)]
_bot = [eye_outline(PI + PI * i / OUT_N) for i in range(OUT_N + 1)]


def lid(points, x):
    if x <= points[0][0]: return points[0][1]
    for (x0, y0), (x1, y1) in zip(points, points[1:]):
        if x <= x1: return mix(y0, y1, (x - x0) / max(x1 - x0, 1e-9))
    return points[-1][1]


def blink_delta(p):
    """The upper lid (and the skin above it) slides down over the recessed eye."""
    x, y = abs(p[0]) - EYE_X, p[1] - CHIN - EYE_Y
    k = 1 - smooth(abs(x) / EYE_HX, .985, 1.12)
    if k <= 0 or p[2] < 0: return (0, 0, 0)
    xc = clamp(x, -EYE_HX, EYE_HX)
    top, bot = lid(_top, xc), lid(_bot, xc) - .0007
    if y <= bot: return (0, 0, 0)
    dy = -(y - bot) if y < top else -(top - bot) * (1 - smooth(y, top, top + .021))
    return (0, dy * k, .0022 * k * clamp(-dy / .02))


def smile_delta(p, lower):
    ax, y = abs(p[0]), p[1] - CHIN
    if p[2] < 0: return (0, 0, 0)
    c = gauss(ax, MOUTH_W + .001, .010) * gauss(y, MOUTH_Y + .002, .013)
    ch = gauss(ax, .038, .016) * gauss(y, .062, .014)
    mid = gauss(ax, 0, .009) * gauss(y, MOUTH_Y, .008)
    lidw = gauss(ax, EYE_X, .016) * gauss(y, EYE_Y - EYE_HB, .008)
    return (sgn(p[0]) * .0036 * c if ax > 1e-6 else 0,
            .0052 * c + .0016 * ch - .0010 * mid + .0030 * lidw - (.0012 * mid if lower else 0),
            -.0010 * c + .0022 * ch)


def mouth_delta(p, lower):
    ax, y = abs(p[0]), p[1] - CHIN
    if p[2] < 0: return (0, 0, 0)
    open_ = math.sqrt(max(0, 1 - (ax / MOUTH_W) ** 2))
    if lower:
        lip = open_ * smooth(y, MOUTH_Y - .024, MOUTH_Y - .001)
        jaw = (1 - smooth(ax, .02, .055)) * (1 - smooth(y, MOUTH_Y + .004, MOUTH_Y + .012))
        return (-p[0] * .10 * lip, -.0100 * lip - .0040 * jaw * (1 - lip * .3), -.0012 * lip)
    return (-p[0] * .10 * open_ * gauss(y, MOUTH_Y, .008), .0026 * open_ * (1 - smooth(y, MOUTH_Y, .050)), 0)


EYE_PATCH = .0275  # half size of the square eye surface


def eye_surface_z(x, y):
    """Depth of the recessed eye surface at frontal position (x, y)."""
    ex = abs(x) - EYE_X
    r2 = (ex ** 2 + (y - EYE_Y) ** 2) / EYE_PATCH ** 2
    return front_z(EYE_X, EYE_Y) - .0052 + .0008 * (1 - r2) - .20 * max(0, ex) - 10.0 * max(0, ex) ** 2 \
        - .02 * min(0, ex)


def build_head(face, eyes):
    """Fills the Face and Eyes submeshes."""
    half = [0, 3.4, 6.8] + [10.2 + 4.75 * i for i in range(9)] + [55.5, 64, 74, 87, 103, 124, 151, 180]
    eye_c0, eye_nc, eye_nr = 3, 8, 6
    nh = len(half) - 1
    rows_y = [.236, .216, .192, .168, .149, .134] + [.1185 - i * .0072 for i in range(7)] + \
             [.0655, .0560, .0470, .0395, MOUTH_Y, .0265, .0195, .0115]
    eye_r0 = 7  # row index including the crown row
    ts = [.35] + [front_param(0, y)[1] for y in rows_y] + [11.05, 11.6, 12.2, 12.8, 13.3, 14.0, 15.0]
    mouth_r = 1 + rows_y.index(MOUTH_Y)
    nr = len(ts)
    # Right half is the mirror image, so relax the left half only.
    grid = {(i, j): (rad(half[i]), ts[j]) for i in range(nh + 1) for j in range(nr)}
    pins = {}
    def pin(i, j, x, y): pins[(i, j)] = front_param(x, y)
    corner = rad(38)
    def eye_pin(i, j, alpha):
        x, y = eye_outline(alpha)
        pin(i, j, EYE_X + x, EYE_Y + y)
    for k in range(eye_nc + 1):
        f = k / eye_nc
        eye_pin(eye_c0 + k, eye_r0, mix(PI - corner, corner, f))
        eye_pin(eye_c0 + k, eye_r0 + eye_nr, mix(PI + corner, 2 * PI - corner, f))
    for k in range(1, eye_nr):
        f = k / eye_nr
        eye_pin(eye_c0, eye_r0 + k, mix(PI - corner, PI + corner, f))
        eye_pin(eye_c0 + eye_nc, eye_r0 + k, mix(corner, -corner, f))
    for i, x in enumerate((0, .0040, .0079, .0116, MOUTH_W)):
        pin(i, mouth_r, x, mouth_y(x))
    inside = {(i, j) for i in range(eye_c0 + 1, eye_c0 + eye_nc) for j in range(eye_r0 + 1, eye_r0 + eye_nr)}
    disp = {k: (0.0, 0.0) for k in grid}
    for k, (th, t) in pins.items():
        disp[k] = (th - grid[k][0], t - grid[k][1])
    for _ in range(160):
        for (i, j), d in list(disp.items()):
            if (i, j) in pins or (i, j) in inside or j in (0, nr - 1) or i >= nh - 2 or j > nr - 6: continue
            nb = [disp[q] for q in ((i - 1, j), (i + 1, j), (i, j - 1), (i, j + 1))
                  if q in disp and q not in inside]
            if i == 0:
                disp[(i, j)] = (0.0, sum(q[1] for q in nb) / len(nb) * .9)
            else:
                disp[(i, j)] = (sum(q[0] for q in nb) / len(nb) * .985, sum(q[1] for q in nb) / len(nb) * .985)
    g = new_group()
    ids, info = {}, []

    def vert(i, j, low):
        ai = abs(i)
        th, t = grid[(ai, j)]
        dth, dt = disp[(ai, j)]
        th, t = th + dth, t + dt
        if i < 0: th = -th
        p = head_point(th, t)
        v = face.vert((p[0], p[1] + CHIN, p[2]), face_uv(th, t), None, g)
        face.w[v] = body_weights(face.pos[v]) if j > nr - 7 else {"Head": 1.0}
        info.append((v, low))
        return v

    split = set(range(-3, 4))
    for j in range(nr):
        for i in range(-nh, nh + 1):
            if (abs(i), j) in inside: continue
            if j == mouth_r and i in split:
                ids[(i, j, 0)] = vert(i, j, False)
                ids[(i, j, 1)] = vert(i, j, True)
            else:
                ids[(i, j, 0)] = ids[(i, j, 1)] = vert(i, j, j >= mouth_r)
    for j in range(nr - 1):
        for i in range(-nh, nh):
            ai = i if i >= 0 else -i - 1
            if eye_c0 <= ai < eye_c0 + eye_nc and eye_r0 <= j < eye_r0 + eye_nr: continue
            face.faces.append((ids[(i, j, 1)], ids[(i, j + 1, 0)], ids[(i + 1, j + 1, 0)], ids[(i + 1, j, 1)]))
    crown = face.vert((0, CHIN + .2452, -.004), (.5, .115), {"Head": 1.0}, g)
    info.append((crown, False))
    for i in range(-nh, nh):
        face.faces.append((crown, ids[(i, 0, 0)], ids[(i + 1, 0, 0)]))

    # Rim of each eye opening, folded back to the recessed eye.
    loop = [(eye_c0 + k, eye_r0) for k in range(eye_nc)] + \
           [(eye_c0 + eye_nc, eye_r0 + k) for k in range(eye_nr)] + \
           [(eye_c0 + eye_nc - k, eye_r0 + eye_nr) for k in range(eye_nc)] + \
           [(eye_c0, eye_r0 + eye_nr - k) for k in range(eye_nr)]
    for s in (1, -1):
        gg = new_group()
        front, back = [], []
        for i, j in loop:
            p = face.pos[ids[(s * i, j, 0)]]
            uv = face.uv[ids[(s * i, j, 0)]]
            c = (s * EYE_X, CHIN + EYE_Y, p[2])
            q = vmix(p, c, .03)
            front.append(face.vert(p, uv, {"Head": 1.0}, gg))
            back.append(face.vert((q[0], q[1], min(p[2] - .0085, eye_surface_z(q[0], q[1] - CHIN) - .0015)), uv,
                                  {"Head": 1.0}, gg))
            info.extend([(front[-1], False), (back[-1], False)])
        n = len(loop)
        for k in range(n):
            f = (front[k], back[k], back[(k + 1) % n], front[(k + 1) % n])
            face.faces.append(f if s > 0 else tuple(reversed(f)))

        # Upper lash: a thin ridge that follows the lid and ends in a wing.
        gg = new_group()
        prev = None
        steps = 13
        for k in range(steps + 1):
            f = k / steps
            al = rad(mix(166, 4, f))
            x, y = eye_outline(al)
            x2, y2 = eye_outline(al - .02)
            tx, ty = x2 - x, y2 - y
            tl = math.hypot(tx, ty)
            nx, ny = -ty / tl, tx / tl
            w = mix(.0010, .0036, smooth(f, 0, .55)) + .0016 * smooth(f, .6, .92)
            if k == steps: w = .0004
            wing = .0062 * smooth(f, .74, .95)
            pts = []
            for a, dz in ((-.0006, .0002), (w * .62, .0030), (w, .0008)):
                px, py = x + nx * a + wing * .95, y + ny * a + wing * .50
                z = front_z(EYE_X + min(px, EYE_HX + .004), EYE_Y + py)
                pts.append((s * (EYE_X + px), CHIN + EYE_Y + py, z + dz - .10 * max(0, px - EYE_HX)))
            row_ = [face.vert(p, LASH_UV, {"Head": 1.0}, gg) for p in pts]
            root = (s * (EYE_X + x), CHIN + EYE_Y + y, .08)
            d = blink_delta(root)
            for v in row_: face.expr.setdefault("blink", {})[v] = (0, d[1] * .97, d[2])
            if prev:
                for a in (0, 1):
                    q = (prev[a], row_[a], row_[a + 1], prev[a + 1])
                    face.faces.append(q if s > 0 else tuple(reversed(q)))
            prev = row_

        # Eye surface: one patch with its own full 0..1 uv, not mirrored so that both eyes
        # catch the light on the same side.
        gg = new_group()
        nn, ext = 10, EYE_PATCH
        eg = {}
        for a in range(nn + 1):
            for b in range(nn + 1):
                u, v = a / nn, b / nn
                x, y = s * EYE_X + (u - .5) * 2 * ext, EYE_Y + (.5 - v) * 2 * ext
                eg[(a, b)] = eyes.vert((x, CHIN + y, eye_surface_z(x, y)), (u, v),
                                       {"Head": .15, "LeftEye" if s > 0 else "RightEye": .85}, gg)
        for a in range(nn):
            for b in range(nn):
                # Cells that lie behind the skin at any view angle would pierce the cheek.
                near = min(math.hypot((q[0] / nn - .5) * 2 * ext / .0250, (q[1] / nn - .5) * 2 * ext / .0225)
                           for q in ((a, b), (a + 1, b), (a, b + 1), (a + 1, b + 1)))
                if near > 1: continue
                eyes.faces.append((eg[(a, b)], eg[(a, b + 1)], eg[(a + 1, b + 1)], eg[(a + 1, b)]))

        ear(face, s)

    # Mouth cavity, only visible while the lips are apart.
    gg = new_group()
    cg = {}
    for a in range(7):
        for b in range(5):
            u, v = a / 6, b / 4
            x, y = (u - .5) * .040, MOUTH_Y + .010 - v * .032
            z = front_z(x, max(y, .006)) - .0055 - .010 * (1 - (2 * u - 1) ** 2) * (1 - (2 * v - 1) ** 2)
            r = CAVITY_RECT
            cg[(a, b)] = face.vert((x, CHIN + y, z), (mix(r[0], r[2], u), mix(r[1], r[3], v)), {"Head": 1.0}, gg)
    for a in range(6):
        for b in range(4):
            face.faces.append((cg[(a, b)], cg[(a, b + 1)], cg[(a + 1, b + 1)], cg[(a + 1, b)]))

    for v, low in info:
        for name, d in (("blink", blink_delta(face.pos[v])), ("smile", smile_delta(face.pos[v], low)),
                        ("mouth_a", mouth_delta(face.pos[v], low))):
            if length(d) > 2e-5: face.expr.setdefault(name, {})[v] = d


EAR_C = (.0795, .0860, -.0100)


def ear(face, s):
    """Shell-shaped ear: rim, helix ridge, concha, closed towards the skull behind."""
    out = norm((.80, 0, .42))       # facing direction of the ear's plane
    back = norm((.42, .10, -.90))   # across the ear, towards its rear rim
    up = norm((.10, 1.0, -.16))
    prof = [(.72, -.0110), (.98, -.0010), (1.0, .0040), (.86, .0062), (.66, .0018), (.34, .0004), (.04, .0008)]
    rings = []
    n = 14
    for r, h in prof:
        ring = []
        for i in range(n):
            a = 2 * PI * i / n
            bx, uy = math.cos(a), math.sin(a)
            w = .0145 * (1 + .18 * uy) * (1 if bx > 0 else .55)
            ht = .0270 if uy > 0 else .0235
            p = mad(mad(mad(EAR_C, back, bx * w * r + .0045), up, uy * ht * r), out, h * (.55 + .45 * smooth(bx, -.8, .3)))
            ring.append((s * p[0], p[1] + CHIN, p[2]))
        rings.append(ring)
    g = new_group()
    r = EAR_RECT
    first = len(face.pos)
    ids = []
    for k, ring in enumerate(rings):
        rr = prof[k][0] if k > 1 else 1.0
        ids.append([face.vert(p, (mix(r[0], r[2], .5 + .48 * rr * math.cos(2 * PI * i / n)),
                                  mix(r[1], r[3], .5 - .48 * rr * math.sin(2 * PI * i / n))),
                              {"Head": 1.0}, g) for i, p in enumerate(ring)])
    faces = []
    for k in range(len(rings) - 1):
        for i in range(n):
            faces.append((ids[k][i], ids[k + 1][i], ids[k + 1][(i + 1) % n], ids[k][(i + 1) % n]))
    a, b, c = (face.pos[ids[3][q]] for q in (0, 1, 2))
    q = faces[4 * n]
    nn = cross(sub(face.pos[q[1]], face.pos[q[0]]), sub(face.pos[q[2]], face.pos[q[0]]))
    del a, b, c
    if dot(nn, (s * out[0], 0, out[2])) < 0: faces = [tuple(reversed(f)) for f in faces]
    face.faces += faces
    face.ears = getattr(face, "ears", set()) | set(range(first, len(face.pos)))


# ---------------------------------------------------------------- morph fields
def w_sum(w, names): return sum(v for k, v in w.items() if k in names)


def eye_affine(p, fn):
    """fn(local x (outwards), local y) -> delta, faded out around the eye."""
    if p[2] < .015: return (0, 0, 0)
    s = sgn(p[0])
    x, y = abs(p[0]) - EYE_X, p[1] - CHIN - EYE_Y
    r = math.hypot(x / .0290, y / .0285)
    k = 1 - smooth(r, 1.0, 1.75)
    k *= smooth(abs(p[0]), .0005, .0070)
    if k <= 0: return (0, 0, 0)
    dx, dy = fn(x, y)
    return (s * dx * k, dy * k, 0)


def f_face_roundness(p):
    y, ax = p[1] - CHIN, abs(p[0])
    k = gauss(y, .040, .032) * smooth(p[2], -.03, .03)
    return (p[0] * .11 * k, .0045 * (1 - smooth(y, .0, .040)) * smooth(p[2], .02, .06),
            .0020 * k * gauss(ax, .045, .025))


def f_jaw_width(p):
    y = p[1] - CHIN
    return (p[0] * .20 * gauss(y, .018, .030) * smooth(p[2], -.045, .010), 0, 0)


def f_chin_length(p):
    y = p[1] - CHIN
    k = (1 - smooth(y, .002, .034)) * smooth(p[2], .018, .060)
    return (0, -.0110 * k, .0012 * k)


def f_cheek_fullness(p):
    k = gauss(abs(p[0]), .048, .024) * gauss(p[1] - CHIN, .052, .022) * smooth(p[2], 0, .03)
    return (sgn(p[0]) * .0045 * k, -.0008 * k, .0050 * k)


def f_eye_size(p): return eye_affine(p, lambda x, y: (.13 * x, .19 * y))
def f_eye_slant(p):
    a = rad(9)
    return eye_affine(p, lambda x, y: (-math.sin(a) * y * .6, math.sin(a) * x))
def f_eye_spacing(p): return eye_affine(p, lambda x, y: (.0038, 0))
def f_eye_height(p): return eye_affine(p, lambda x, y: (0, .0060))
def f_nose_length(p):
    k = gauss(p[0], 0, .010) * gauss(p[1] - CHIN, .058, .012) * smooth(p[2], .04, .07)
    return (0, -.0042 * k, .0022 * k)
def f_nose_width(p):
    return (p[0] * .75 * gauss(p[0], 0, .012) * gauss(p[1] - CHIN, .058, .013) * smooth(p[2], .04, .07), 0, 0)
def f_nose_bridge(p):
    return (0, 0, .0050 * gauss(p[0], 0, .0075) * gauss(p[1] - CHIN, .080, .018) * smooth(p[2], .04, .07))
def f_mouth_width(p):
    return (p[0] * .28 * gauss(abs(p[0]), 0, .026) * gauss(p[1] - CHIN, MOUTH_Y, .012) * smooth(p[2], .03, .06), 0, 0)
def f_lip_fullness(p):
    y = p[1] - CHIN - MOUTH_Y
    k = gauss(p[0], 0, .012) * smooth(p[2], .05, .07)
    return (0, .0010 * k * (gauss(y, .006, .004) - gauss(y, -.006, .004)),
            .0030 * k * (gauss(y, .004, .004) + gauss(y, -.005, .004)))
def f_brow_angle(p):
    k = gauss(p[1] - CHIN, .132, .010) * smooth(p[2], .03, .05)
    ax = abs(p[0])
    return (0, .0022 * k * (smooth(ax, .02, .055) - gauss(ax, .012, .012)), .0012 * k * gauss(ax, .014, .012))
def f_brow_thickness(p):
    return (0, 0, .0022 * gauss(abs(p[0]), .034, .022) * gauss(p[1] - CHIN, .131, .009) * smooth(p[2], .03, .05))
def f_ear_elf(p):
    k = smooth(p[1] - CHIN, EAR_C[1] - .004, EAR_C[1] + .030)
    return (sgn(p[0]) * .016 * k, .030 * k, -.030 * k)


FACE_MORPHS = [("face_roundness", "Face Roundness", f_face_roundness), ("jaw_width", "Jaw Width", f_jaw_width),
               ("chin_length", "Chin Length", f_chin_length), ("cheek_fullness", "Cheek Fullness", f_cheek_fullness),
               ("eye_size", "Eye Size", f_eye_size), ("eye_slant", "Eye Slant", f_eye_slant),
               ("eye_spacing", "Eye Spacing", f_eye_spacing), ("eye_height", "Eye Height", f_eye_height),
               ("nose_length", "Nose Length", f_nose_length), ("nose_width", "Nose Width", f_nose_width),
               ("nose_bridge", "Nose Bridge", f_nose_bridge), ("mouth_width", "Mouth Width", f_mouth_width),
               ("lip_fullness", "Lip Fullness", f_lip_fullness), ("brow_angle", "Brow Angle", f_brow_angle),
               ("brow_thickness", "Brow Thickness", f_brow_thickness), ("ear_elf", "Elf Ears", f_ear_elf)]


def b_height(p, w):
    h = BPOS["Head"]
    hw = w_sum(w, HEAD_SET)
    body = (.06 * p[0], .10 * p[1], .06 * p[2])
    head = (.03 * p[0], .10 * h[1] + .03 * (p[1] - h[1]), .06 * h[2] + .03 * (p[2] - h[2]))
    return vmix(body, head, hw)


def b_head_scale(p, w): return mul(sub(p, BPOS["Head"]), .13 * w_sum(w, HEAD_SET))


def b_limb_length(p, w):
    hip = BPOS["LeftUpLeg"][1]
    d = (0, .09 * mix(hip, min(p[1], hip), w_sum(w, LEG_SET)), 0)
    aw = w_sum(w, ARM_SET)
    if aw > 0:
        s = max(0, arm_space(p)[0]) * .08 * aw
        d = add(d, (sgn(p[0]) * ARM_DIR[0] * s, ARM_DIR[1] * s, 0))
    return d


def b_shoulder_width(p, w):
    ax = abs(p[0])
    k = mix(smooth(ax, .025, .125) * smooth(p[1], 1.10, 1.23), 1, w_sum(w, ARM_SET)) * (1 - w_sum(w, HEAD_SET))
    return (sgn(p[0]) * .019 * k, 0, 0)


def b_chest_size(p, w):
    if p[2] < .01: return (0, 0, 0)
    k = gauss(abs(p[0]), .060, .042) * gauss(p[1], 1.172, .046) * smooth(p[2], .01, .06) * \
        (1 - w_sum(w, ARM_SET)) * (1 - w_sum(w, HEAD_SET))
    return (sgn(p[0]) * .004 * k * smooth(abs(p[0]), 0, .03), -.004 * k, .024 * k)


def torso_only(w): return (1 - w_sum(w, ARM_SET)) * (1 - w_sum(w, HEAD_SET))


def b_waist_width(p, w):
    k = .15 * gauss(p[1], 1.045, .062) * torso_only(w)
    return (p[0] * k, 0, p[2] * k * .6)


def b_hip_width(p, w):
    k = torso_only(w) * (1 - w_sum(w, LEG_SET))
    s = .10 * gauss(p[1], .905, .085) if p[1] > .905 else mix(.065, .10, gauss(p[1], .905, .085))
    lw = w_sum(w, LEG_SET)
    axis = .009 * clamp(p[0] / .06, -1, 1)
    return (p[0] * s * k + axis * lw * (1 + .6 * gauss(p[1], .86, .08) * smooth(abs(p[0]), .06, .14)), 0,
            p[2] * s * .7 * k)


def b_build_blend(p, w):
    """+1 broader and more muscular, -1 slighter."""
    aw, lw, hw = w_sum(w, ARM_SET), w_sum(w, LEG_SET), w_sum(w, HEAD_SET)
    t = (1 - aw) * (1 - lw) * (1 - hw)
    y = p[1]
    k = .070 * smooth(y, 1.08, 1.22) * (1 - smooth(y, 1.29, 1.33)) + .10 * gauss(y, 1.045, .05) \
        - .030 * gauss(y, .90, .06) + .15 * gauss(y, 1.345, .035)
    d = (p[0] * k * t, 0, p[2] * k * t)
    if aw > 0:
        s, _ = arm_space(p)
        c = arm_point(s)
        r = .13 * (1 - smooth(s, .38, .46))
        d = add(d, mul((sgn(p[0]) * (abs(p[0]) - c[0]) * r + sgn(p[0]) * .010, (y - c[1]) * r, (p[2] - c[2]) * r), aw))
    if lw > 0:
        cx = sgn(p[0]) * .082 * smooth(abs(p[0]), 0, .03)
        r = .07 * smooth(y, .10, .25) * (1 - .5 * smooth(y, .70, .88))
        d = add(d, mul(((p[0] - cx) * r, 0, p[2] * r), lw))
    return d


BODY_MORPHS = [("height", "Height", b_height), ("head_scale", "Head Scale", b_head_scale),
               ("shoulder_width", "Shoulder Width", b_shoulder_width), ("chest_size", "Chest Size", b_chest_size),
               ("waist_width", "Waist Width", b_waist_width), ("hip_width", "Hip Width", b_hip_width),
               ("limb_length", "Limb Length", b_limb_length), ("build_blend", "Build", b_build_blend)]
EXPRESSIONS = ["blink", "smile", "mouth_a"]


# ---------------------------------------------------------------- base body
def finger(cage_sub, base, d, bend, len_, r, uv):
    """Tapered finger curling towards the palm (-ARM_UP)."""
    path, p = [], base
    down = mul(ARM_UP, -1)
    for k in range(5):
        path.append(p)
        a = bend * (k + .6)
        p = add(p, mul(norm(add(mul(d, math.cos(a)), mul(down, math.sin(a)))), len_ / 4))
    prof = [1.0, 1.03, .96, .86, .52]
    fr = frames(path, lambda _: ARM_UP)
    return path, prof, fr, r, uv


def hand_subs(skin, rect):
    for s in (1, -1):
        def wf(p): return body_weights(p)
        fingers = []
        for z, l, r, spread, start in ((.0255, .062, .0080, .10, .533), (.0085, .070, .0083, .02, .537),
                                       (-.0085, .066, .0080, -.05, .535), (-.0245, .052, .0071, -.13, .528)):
            fingers.append(finger(skin, arm_point(start, .000, z), norm(add(ARM_DIR, (0, 0, spread))), .17, l, r, 0))
        fingers.append(finger(skin, arm_point(.478, -.003, .020), norm(add(mul(ARM_DIR, .74), (0, -.10, .72))),
                              .10, .060, .0092, 0))
        for path, prof, fr, r, _ in fingers:
            rings = []
            for i, p in enumerate(path):
                q = [mad(mad(p, fr[i][1], r * prof[i] * math.cos(PI * k / 3)), fr[i][2],
                         r * prof[i] * .92 * math.sin(PI * k / 3)) for k in range(6)]
                rings.append([mirror(a) for a in q] if s < 0 else q)
            tip = centroid(rings[-1])
            tip = add(tip, mul(norm(sub(tip, centroid(rings[-2]))), r * .55))
            rings.append([vmix(tip, a, .10) for a in rings[-1]])
            loft(skin, rings, wf, lambda a, b: (mix(rect[0], rect[2], a), mix(.93, .995, b)))


def foot_rings(grow=0.0, toe=0.0, lift=0.0):
    """Leg-ring angles continue over the foot: 0 = instep, 180 = heel / sole."""
    def fr(top, bot, rx):
        c = vmix(top, bot, .5)
        f = sub(top, c)
        n = norm(f)
        return limb_ring(c, (rx + grow, 0, 0), mad(f, n, grow), mad(mul(f, -1), n, -grow))
    x = .084
    return [fr((x, .100, .018), (x, .085, -.052), .029), fr((x + .001, .082, .038), (x, .028, -.064), .031),
            fr((x + .002, .064, .066), (x, .004 + lift, -.036), .034),
            fr((x + .003, .046, .098), (x + .002, .001 + lift, .045), .039),
            fr((x + .004, .034, .128), (x + .003, .001 + lift, .100), .042),
            fr((x + .003, .025, .154 + toe * .6), (x + .002, .002 + lift, .142 + toe * .6), .034),
            fr((x + .001, .017, .170 + toe), (x + .001, .006 + lift, .168 + toe), .018)]


SKIN_TORSO, SKIN_ARM, SKIN_LEG = (.02, .02, .48, .90), (.52, 0, .72, .92), (.76, 0, .98, .98)


def build_base():
    face, eyes, skin = Sub("Face", "face"), Sub("Eyes", "face"), Sub("Skin", "body")
    build_head(face, eyes)
    arms = [arm_ring(s, rz, ru) for s, rz, ru in ARM]
    arms += [arm_ring(.472, .0250, .0165), arm_ring(.500, .0335, .0155, -.001), arm_ring(.528, .0350, .0140, -.001),
             arm_ring(.546, .0315, .0110, -.001)]
    legs = [leg_ring(k) for k in LEG] + foot_rings()
    c = body_cage(BODY, arms, legs, hand=True, foot=True, torso_rect=SKIN_TORSO, arm_rect=SKIN_ARM,
                  leg_rect=SKIN_LEG, vfn=torso_v)
    c.subdivide().emit(skin, body_weights)
    hand_subs(skin, SKIN_ARM)
    return [face, eyes, skin]
