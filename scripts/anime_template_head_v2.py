#!/usr/bin/env python3
"""Head surface of the "anime_v2" character template.

Drawn the way an artist starts a head: a ball for the skull, then one jaw line. Two curves
describe the jaw - outline() from the front, jaw_z() from the side - and one loop of vertices
lies exactly on it, from the tip of the chin to below the ears and around the nape. Above the
loop is the face, below it one plane that runs straight to the neck.

Heights are relative to the chin, in metres. EYE is the height of the eye line; the outline is
given in units of it (chin 0, eye line 1), like the face styles.
"""
import math

EYE = .0970
SKULL_Y, SKULL_RY, SKULL_X, SKULL_F, SKULL_B = .1575, .0965, .0950, .0855, .1010  # the ball
T_BALL, T_JAW, T_NECK, T_END = 5.0, 11.0, 12.0, 14.0  # rows: widest skull, jaw line, neck, its end


def clamp(x, a=0.0, b=1.0): return a if x < a else b if x > b else x
def mix(a, b, t): return a + (b - a) * t
def smooth(x, a, b):
    t = clamp((x - a) / (b - a))
    return t * t * (3 - 2 * t)


class Curve:
    """Monotone cubic through (x, y) keys: no overshoot, so no dents between two keys."""
    def __init__(self, keys):
        self.keys = keys
        self.x, self.y = [k[0] for k in keys], [k[1] for k in keys]
        n = len(keys)
        d = [(self.y[i + 1] - self.y[i]) / (self.x[i + 1] - self.x[i]) for i in range(n - 1)]
        self.m = [d[0]] + [0.0 if d[i - 1] * d[i] <= 0 else 2 * d[i - 1] * d[i] / (d[i - 1] + d[i])
                           for i in range(1, n - 1)] + [d[-1]]

    def __call__(self, x):
        xs = self.x
        x = clamp(x, xs[0], xs[-1])
        i = 0
        while i < len(xs) - 2 and x > xs[i + 1]: i += 1
        h = xs[i + 1] - xs[i]
        t = (x - xs[i]) / h
        a, b = self.y[i], self.y[i + 1]
        return ((2 * t - 3) * t * t + 1) * a + ((t - 2) * t + 1) * t * h * self.m[i] + \
            (3 - 2 * t) * t * t * b + (t - 1) * t * t * h * self.m[i + 1]


# Half width of the face from the front: chin, a straight run to the corner of the jaw (.40),
# then the cheek, which leaves the ball at about the brows.
CHIN_R, CHIN_W = .05, .150
_outline = Curve([(CHIN_R, CHIN_W), (.10, .240), (.20, .400), (.30, .537), (.40, .644), (.50, .717), (.65, .793),
                  (.80, .846), (1.0, .900), (1.2, .942), (1.4, .968), (SKULL_Y / EYE, SKULL_X / EYE)])
# The jaw line from below: one convex bow from the tip of the chin to where the head is widest above
# the neck. With the outline it gives the side view, a straight line that climbs to the ear.
CHIN_Z, JAW_Y, JAW_BOW = .0745, .0455, 1.5
# Behind that point: up to the lobe of the ear, which hides the turn, then down to the nape.
_behind = Curve([(90, JAW_Y), (100, .0530), (111, .0570), (124, .0530), (145, .0450), (165, .0408), (180, .0400)])
# Middle line of the face without its relief, and the back of the head.
_front = Curve([(0, CHIN_Z), (.004, .0782), (.010, .0808), (.020, .0834), (.034, .0856), (.056, .0868), (.080, .0868),
                (.106, .0869), (.130, .0868), (SKULL_Y, SKULL_F)])
_back = Curve([(.036, .0530), (.041, .0560), (.050, .0625), (.060, .0705), (.072, .0790), (.088, .0875), (.110, .0955),
               (.134, .1000), (SKULL_Y, SKULL_B)])
_power = Curve([(0, 2.0), (.030, 2.0), (.075, 2.18), (.120, 2.15), (SKULL_Y, 2.0)])
NAPE_Y = .0400


def outline(y):
    level = y / EYE
    if level < CHIN_R: return EYE * CHIN_W * (max(level, 0.0) / CHIN_R) ** .60  # rounded tip
    return EYE * _outline(level)


def jaw_z(y): return CHIN_Z * (1 - clamp(outline(y) / outline(JAW_Y)) ** JAW_BOW)


def _section(y):
    """Half width, front depth, back depth and exponent of the shell of the face at height y."""
    zf, zb, n, x = _front(y), _back(y), _power(y), outline(y)
    if y >= JAW_Y: return x, zf, zb, n
    y = max(y, 1e-6)
    return outline(y) / max(1 - (jaw_z(y) / _front(y)) ** n, 1e-9) ** (1 / n), zf, zb, n


def _jaw_table():
    out, m = [(0.0, 0.0)], 400
    for i in range(1, m + 1):
        y = JAW_Y * (i / m) ** 2
        a, zf, _, n = _section(y)
        out.append((math.atan2((outline(y) / a) ** (n / 2), (jaw_z(y) / zf) ** (n / 2)), y))
    return out


_jaw = _jaw_table()


def jaw_height(theta):
    """Height of the jaw line around the head."""
    th = min(abs(theta), math.pi)
    if th >= math.pi / 2: return _behind(math.degrees(th))
    lo, hi = 0, len(_jaw) - 1
    while hi - lo > 1:
        m = (lo + hi) // 2
        if _jaw[m][0] <= th: lo = m
        else: hi = m
    (a, ya), (b, yb) = _jaw[lo], _jaw[hi]
    return mix(ya, yb, clamp((th - a) / max(b - a, 1e-9)))


def _spow(x, e): return math.copysign(abs(x) ** e, x)


def _shell(theta, y, bumps):
    a, zf, zb, n = _section(y)
    s, c = math.sin(theta), math.cos(theta)
    x, z = a * _spow(s, 2 / n), (zf if c >= 0 else zb) * _spow(c, 2 / n)
    if c < 0: x *= 1 - .22 * (1 - smooth(y, .045, .085)) * math.sin(2 * abs(theta)) ** 2  # behind the jaw
    if c > 0: z += bumps(x, y) * smooth(c, .05, .5)
    return (x, y, z)


# Neck: (height front, side, back, half width, depth front, back).
# The last ring dips into the neck of the body, so no edge shows where they meet.
_NECK = [(.0050, .0330, .0300, .0358, .0340, .0500), (-.0085, -.0020, .0040, .0332, .0262, .0480),
         (-.0330, -.0330, -.0330, .0318, .0205, .0465)]


def _neck(theta, k):
    s, c = math.sin(theta), math.cos(theta)
    yf, ys, yb, a, zf, zb = _NECK[k]
    return (a * s, ys + ((yf if c >= 0 else yb) - ys) * c * c, (zf if c >= 0 else zb) * c)


# Rows below the jaw line, from it. The plane under the chin turns into the neck in a small bend.
UNDER_ROWS = (0, .30, .55, .72, .86, 1.0, 1.14, 1.30, 1.50, 2, 3)
_BEND = (T_JAW + .55, T_JAW + 1.50)


def head_point(theta, t, bumps):
    """theta 0 = front, +90 deg = the character's left; t = row."""
    if _BEND[0] < t < _BEND[1]:
        f = (t - _BEND[0]) / (_BEND[1] - _BEND[0])
        a, b, c = (_row_point(theta, q, bumps) for q in (_BEND[0], T_NECK, _BEND[1]))
        return tuple((1 - f) ** 2 * p + 2 * f * (1 - f) * q + f * f * r for p, q, r in zip(a, b, c))
    return _row_point(theta, t, bumps)


def _row_point(theta, t, bumps):
    if t <= T_BALL:
        phi = max(t, .01) / T_BALL * math.pi / 2
        s, c, r = math.sin(theta), math.cos(theta), math.sin(phi)
        x, y = SKULL_X * r * s, SKULL_Y + SKULL_RY * math.cos(phi)
        z = (SKULL_F if c >= 0 else SKULL_B) * r * c
        if c > 0: z += bumps(x, y) * smooth(c, .05, .5)
        return (x, y, z)
    if t <= T_JAW:
        return _shell(theta, mix(SKULL_Y, jaw_height(theta), (t - T_BALL) / (T_JAW - T_BALL)), bumps)
    if t <= T_NECK:
        p, q, f = _shell(theta, jaw_height(theta), bumps), _neck(theta, 0), t - T_JAW
    else:
        k = min(int(t - T_NECK), len(_NECK) - 2)
        p, q, f = _neck(theta, k), _neck(theta, k + 1), t - T_NECK - k
    return tuple(mix(a, b, f) for a, b in zip(p, q))


def manifest():
    """The curves for core_engine/CharacterFaceFit (HeadCurves), which rebuilds the head from them
    when a face style or a reference changes them."""
    return {"eye": EYE, "skull": [SKULL_Y, SKULL_RY, SKULL_X, SKULL_F, SKULL_B], "outline": _outline.keys,
            "tip": [CHIN_R, CHIN_W], "jaw": [CHIN_Z, JAW_Y, JAW_BOW], "behind": _behind.keys, "front": _front.keys,
            "back": _back.keys, "power": _power.keys, "neck": _NECK, "bend": _BEND, "rows": [T_BALL, T_JAW, T_NECK]}


def head_row(t):
    """(front height, side height, back height, half width, front, back, exponent), as HEAD_ROWS."""
    if t <= T_BALL:
        phi = max(t, .01) / T_BALL * math.pi / 2
        y, r = SKULL_Y + SKULL_RY * math.cos(phi), math.sin(phi)
        return (y, y, y, SKULL_X * r, SKULL_F * r, SKULL_B * r, 2.0)
    f = min((t - T_BALL) / (T_JAW - T_BALL), 1.0)
    y = SKULL_Y * (1 - f)
    a, zf, zb, n = _section(y)
    return (y, mix(SKULL_Y, JAW_Y, f), mix(SKULL_Y, NAPE_Y, f), a, zf, zb, n)
