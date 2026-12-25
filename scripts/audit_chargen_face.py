#!/usr/bin/env python3
"""Audit script for anime_v2 chargen face geometry proportions and body/neck invariants.

Reads baked glTF (.gltf + .bin) models and computes:
  - Body bounding box, Skin/Face neck seam positions, Hair/Clothes bounds, and body bones
  - Front/side face metrics: vertical thirds, eye line ratio, midface, lower third, mouth position
  - Lower cheek (buccal) fullness & convexity, jaw curve, chin roundness & tuck
  - Nose tip height, distance from lower eyelid, bridge concavity, bridge prominence
  - Eye opening aspect ratio, inter-eye spacing, brow height (from UV brow band)
  - Internal component synchronization (eyes, eye bones, eyelashes, mouth cavity, cranium)

Usage:
  python3 scripts/audit_chargen_face.py <model.gltf> [--baseline <before.gltf>] [--json <out.json>]
"""
import argparse
import json
import math
import os
import struct
import sys


def load_gltf(gltf_path):
    with open(gltf_path, "r", encoding="utf-8") as f:
        doc = json.load(f)
    base_dir = os.path.dirname(os.path.abspath(gltf_path))
    buf_uri = doc["buffers"][0]["uri"]
    with open(os.path.join(base_dir, buf_uri), "rb") as f:
        buf = f.read()

    def read_accessor(acc_idx):
        acc = doc["accessors"][acc_idx]
        bv = doc["bufferViews"][acc["bufferView"]]
        offset = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
        count = acc["count"]
        ctype = acc["componentType"]
        atype = acc["type"]
        fmt_map = {5126: "f", 5123: "H", 5125: "I"}
        cnt_map = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
        c = cnt_map[atype]
        fch = fmt_map[ctype]
        step = struct.calcsize(fch) * c
        stride = bv.get("byteStride", step)
        out = []
        for i in range(count):
            vals = struct.unpack_from(f"<{c}{fch}", buf, offset + i * stride)
            out.append(vals[0] if c == 1 else vals)
        return out

    materials = [m["name"] for m in doc["materials"]]
    parts = {}
    for prim in doc["meshes"][0]["primitives"]:
        mat = materials[prim["material"]]
        pos = read_accessor(prim["attributes"]["POSITION"])
        nrm = read_accessor(prim["attributes"]["NORMAL"])
        uv = read_accessor(prim["attributes"]["TEXCOORD_0"])
        idx = read_accessor(prim["indices"])
        parts[mat] = {"pos": pos, "nrm": nrm, "uv": uv, "idx": idx}

    # Reconstruct world bind positions of skeleton bones
    nodes = doc["nodes"]
    skin = doc["skins"][0]
    ibms = read_accessor(skin["inverseBindMatrices"])
    bones = {}
    for ji, node_idx in enumerate(skin["joints"]):
        name = nodes[node_idx]["name"]
        m = ibms[ji]
        # IBM is pure translation T(-bind_pos) in column-major: m[12], m[13], m[14]
        bones[name] = (-m[12], -m[13], -m[14])

    return parts, bones


def bbox(pts):
    mn = [min(p[k] for p in pts) for k in range(3)]
    mx = [max(p[k] for p in pts) for k in range(3)]
    return mn, mx


def slice_triangles(pos, idx, axis, val):
    """Yield (p0, p1) segments where triangles intersect plane coord[axis] == val."""
    for t in range(0, len(idx), 3):
        tri = (pos[idx[t]], pos[idx[t + 1]], pos[idx[t + 2]])
        hits = []
        for k in range(3):
            a, b = tri[k], tri[(k + 1) % 3]
            if (a[axis] <= val) != (b[axis] <= val):
                f = (val - a[axis]) / (b[axis] - a[axis])
                hits.append((
                    a[0] + (b[0] - a[0]) * f,
                    a[1] + (b[1] - a[1]) * f,
                    a[2] + (b[2] - a[2]) * f,
                ))
        if len(hits) == 2:
            yield hits[0], hits[1]


def find_open_loops(pos, idx):
    """Group boundary edges (used by exactly one triangle) into connected loops."""
    spots = {}
    spot_of = []
    for p in pos:
        key = (round(p[0] * 1e5), round(p[1] * 1e5), round(p[2] * 1e5))
        if key not in spots:
            spots[key] = len(spots)
        spot_of.append(spots[key])

    uses = {}
    for t in range(0, len(idx), 3):
        f = (idx[t], idx[t + 1], idx[t + 2])
        for k in range(3):
            a, b = spot_of[f[k]], spot_of[f[(k + 1) % 3]]
            if a == b:
                continue
            ek = (min(a, b), max(a, b))
            if ek not in uses:
                uses[ek] = [1, f[k], f[(k + 1) % 3]]
            else:
                uses[ek][0] += 1

    parent = list(range(len(spots)))

    def root(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    open_edges = []
    for ek, (cnt, va, vb) in uses.items():
        if cnt == 1:
            sa, sb = spot_of[va], spot_of[vb]
            parent[root(sa)] = root(sb)
            open_edges.append((sa, pos[va], pos[vb]))

    groups = {}
    for sa, pa, pb in open_edges:
        groups.setdefault(root(sa), []).append((pa, pb))
    return list(groups.values())


def span_at_x(edges, x):
    lo, hi = float("inf"), float("-inf")
    for a, b in edges:
        if (a[0] <= x) != (b[0] <= x):
            f = (x - a[0]) / (b[0] - a[0])
            y = a[1] + (b[1] - a[1]) * f
            lo = min(lo, y)
            hi = max(hi, y)
    return lo, hi


def analyze_model(gltf_path):
    parts, bones = load_gltf(gltf_path)
    face = parts["Face"]
    eyes = parts["Eyes"]
    skin = parts["Skin"]

    fpos, fuv, fidx = face["pos"], face["uv"], face["idx"]
    epos = eyes["pos"]

    # Eyes bounding boxes (left x > 0, right x < 0)
    eye_l_pts = [p for p in epos if p[0] > 0]
    eye_r_pts = [p for p in epos if p[0] < 0]
    el_mn, el_mx = bbox(eye_l_pts)
    er_mn, er_mx = bbox(eye_r_pts)
    eye_l_c = [(el_mn[k] + el_mx[k]) * 0.5 for k in range(3)]
    eye_r_c = [(er_mn[k] + er_mx[k]) * 0.5 for k in range(3)]
    eye_y = 0.5 * (eye_l_c[1] + eye_r_c[1])
    eye_dist = eye_l_c[0] - eye_r_c[0]

    # Chin detection (same logic as CharacterFaceShape.cpp)
    front = float("-inf")
    for a, b in slice_triangles(fpos, fidx, 0, 0.0):
        for p in (a, b):
            if abs(p[1] - eye_y) < 1.5 * eye_dist:
                front = max(front, p[2])
    turn = float("-inf")
    chin_y = 0.0
    chin_z = 0.0
    for a, b in slice_triangles(fpos, fidx, 0, 0.0):
        for p in (a, b):
            if p[1] < eye_y - 0.3 * eye_dist and p[2] > front - 0.6 * eye_dist and (p[2] - p[1]) > turn:
                turn = p[2] - p[1]
                chin_y = p[1]
                chin_z = p[2]

    head_top_y = max(p[1] for p in fpos)
    head_height = head_top_y - chin_y
    face_height = eye_y - chin_y

    def level_y(lv):
        return chin_y + lv * face_height

    # Slice front halfWidth and midline profile at dense levels
    def measure_level(lv):
        y = level_y(lv)
        back = front - (0.4 + (1.05 - 0.4) * max(0.0, min(1.0, lv / 0.2))) * face_height
        hw = 0.0
        pz = float("-inf")
        for a, b in slice_triangles(fpos, fidx, 1, y):
            if a[2] < b[2]:
                a, b = b, a
            if a[2] <= back:
                continue
            if b[2] < back:
                f = (a[2] - back) / (a[2] - b[2])
                b = tuple(a[k] + (b[k] - a[k]) * f for k in range(3))
            hw = max(hw, abs(a[0]), abs(b[0]))
            if (a[0] <= 0.0) != (b[0] <= 0.0):
                f = a[0] / (a[0] - b[0])
                pz = max(pz, a[2] + (b[2] - a[2]) * f)
        return hw, (pz if math.isfinite(pz) else back)

    _, eye_z = measure_level(1.0)

    # Dense nose search
    nose_tip_lv = 0.62
    nose_tip_z = float("-inf")
    for k in range(35, 92):
        lv = k * 0.01
        _, z = measure_level(lv)
        if z > nose_tip_z:
            nose_tip_z = z
            nose_tip_lv = lv
    nose_tip_y = level_y(nose_tip_lv)

    # Profile samples relative to eye_z
    def prof_rel(lv):
        return measure_level(lv)[1] - eye_z

    # Bridge concavity: midpoint between nose tip and eye line (lv = (nose_tip_lv + 1.0) * 0.5)
    bridge_mid_lv = 0.5 * (nose_tip_lv + 1.0)
    bridge_actual = prof_rel(bridge_mid_lv)
    bridge_chord = 0.5 * (prof_rel(nose_tip_lv) + prof_rel(1.0))
    bridge_concavity_mm = (bridge_actual - bridge_chord) * 1000.0  # negative = concave scoop!

    # Upper & lower nose tip slope (upturn)
    z_above_tip = prof_rel(min(0.95, nose_tip_lv + 0.06))
    z_below_tip = prof_rel(max(0.25, nose_tip_lv - 0.06))
    nose_tip_protrusion_mm = (nose_tip_z - eye_z) * 1000.0
    nose_bridge_prominence_mm = prof_rel(0.84) * 1000.0

    # Outline half widths
    hw_levels = [0.05, 0.10, 0.20, 0.30, 0.40, 0.50, 0.60, 0.80, 1.00, 1.30]
    hw_mm = {lv: measure_level(lv)[0] * 1000.0 for lv in hw_levels}

    # Lower cheek convexity at mouth level (0.30) vs chord from chin (0.05) to upper cheek (0.60)
    t_chord = (0.30 - 0.05) / (0.60 - 0.05)
    chord_030 = hw_mm[0.05] + (hw_mm[0.60] - hw_mm[0.05]) * t_chord
    buccal_convexity_mm = hw_mm[0.30] - chord_030

    # Eye opening and mouth slit from open edges
    loops = find_open_loops(fpos, fidx)
    eye_inner = eye_outer = 0.0
    lid_top_mid = lid_bot_mid = 0.0
    found_eyes = 0
    for side in (1.0, -1.0):
        best_hole = None
        best_area = float("inf")
        ex = side * eye_dist * 0.5
        for edges in loops:
            xs = [p[0] for e in edges for p in e]
            ys = [p[1] for e in edges for p in e]
            sx, sy = max(xs) - min(xs), max(ys) - min(ys)
            if sx < 0.25 * eye_dist or sx > 0.95 * eye_dist or sy < 0.1 * eye_dist or sy > 0.9 * eye_dist:
                continue
            if not (min(xs) <= ex <= max(xs) and min(ys) <= eye_y <= max(ys)):
                continue
            lo, hi = span_at_x(edges, ex)
            if lo < eye_y < hi and sx * sy < best_area:
                best_area = sx * sy
                best_hole = (edges, min(xs), max(xs))
        if best_hole:
            edges, x0, x1 = best_hole
            inner = abs(x0) if side > 0 else abs(x1)
            outer = abs(x1) if side > 0 else abs(x0)
            mid_x = side * 0.5 * (inner + outer)
            lo, hi = span_at_x(edges, mid_x)
            eye_inner += inner * 0.5
            eye_outer += outer * 0.5
            lid_top_mid += hi * 0.5
            lid_bot_mid += lo * 0.5
            found_eyes += 1

    eye_w_mm = (eye_outer - eye_inner) * 1000.0
    eye_h_mm = (lid_top_mid - lid_bot_mid) * 1000.0
    eye_aspect = eye_w_mm / max(eye_h_mm, 1e-4)

    # Mouth slit (using UV band v ~ 0.755..0.775 at front |x| < 0.015 or open edge)
    mouth_y = None
    mouth_z = None
    mouth_half = 0.0
    for edges in loops:
        xs = [p[0] for e in edges for p in e]
        ys = [p[1] for e in edges for p in e]
        zs = [p[2] for e in edges for p in e]
        mx, my = 0.5 * (min(xs) + max(xs)), 0.5 * (min(ys) + max(ys))
        sx, sy = max(xs) - min(xs), max(ys) - min(ys)
        if abs(mx) < 0.05 * eye_dist and 0.12 * eye_dist < sx < 0.9 * eye_dist and sy < 0.35 * sx and level_y(0.12) < my < level_y(0.65):
            if sx * 0.5 > mouth_half:
                mouth_half = sx * 0.5
                lo, hi = span_at_x(edges, 0.0)
                if math.isfinite(lo):
                    mouth_y = 0.5 * (lo + hi)
                    mouth_z = max(zs)
    if mouth_y is None:
        # Fallback: lip center vertices from UV (u near 0.5, v near 0.7652)
        lip_pts = [p for p, uv in zip(fpos, fuv) if abs(uv[0] - 0.5) < 0.02 and abs(uv[1] - 0.7652) < 0.012 and p[2] > eye_z - 0.02]
        if lip_pts:
            mouth_y = sum(p[1] for p in lip_pts) / len(lip_pts)
            mouth_z = max(p[2] for p in lip_pts)

    # Eyebrow height from exact triangle-UV interpolation along the painted brow line (v = 0.330)
    brow_ys = []
    target_v = 0.330
    for t in range(0, len(fidx), 3):
        ia, ib, ic = fidx[t], fidx[t + 1], fidx[t + 2]
        vs = (fuv[ia][1], fuv[ib][1], fuv[ic][1])
        if min(vs) <= target_v <= max(vs) and max(vs) - min(vs) > 1e-6:
            ps = (fpos[ia], fpos[ib], fpos[ic])
            us = (fuv[ia][0], fuv[ib][0], fuv[ic][0])
            for k in range(3):
                k2 = (k + 1) % 3
                if (vs[k] <= target_v) != (vs[k2] <= target_v):
                    frac = (target_v - vs[k]) / (vs[k2] - vs[k])
                    u_mid = us[k] + (us[k2] - us[k]) * frac
                    y_mid = ps[k][1] + (ps[k2][1] - ps[k][1]) * frac
                    z_mid = ps[k][2] + (ps[k2][2] - ps[k][2]) * frac
                    if 0.60 <= 0.5 + abs(u_mid - 0.5) <= 0.74 and z_mid > eye_z - 0.04:
                        brow_ys.append(y_mid)
    brow_y = sum(brow_ys) / len(brow_ys) if brow_ys else level_y(1.38)
    brow_gap_mm = (brow_y - lid_top_mid) * 1000.0
    brow_level = (brow_y - chin_y) / face_height

    # Buccal forward Z at cheek around mouth height (|x| in [30..50mm], y near mouth_y)
    buccal_pts = [
        p for p in fpos
        if 0.030 <= abs(p[0]) <= 0.052 and abs(p[1] - mouth_y) < 0.010 and p[2] > eye_z - 0.055
    ]
    buccal_z_mm = ((sum(p[2] for p in buccal_pts) / len(buccal_pts)) - eye_z) * 1000.0 if buccal_pts else 0.0

    # Under-chin midline profile (z behind eye_z: 0.2, 0.3, 0.4, 0.5 face heights)
    mid_segs = list(slice_triangles(fpos, fidx, 0, 1e-5))
    under_mm = []
    for k in range(4):
        d = 0.2 + 0.1 * k
        z_target = eye_z - d * face_height
        low_y = float("inf")
        for a, b in mid_segs:
            if (a[2] <= z_target) != (b[2] <= z_target):
                f = (z_target - a[2]) / (b[2] - a[2])
                y = a[1] + (b[1] - a[1]) * f
                low_y = min(low_y, y)
        under_mm.append((low_y - chin_y) * 1000.0 if math.isfinite(low_y) else float("nan"))

    # Internal sync checks
    # 1) Eye patch center vs eye opening center
    open_cx = 0.5 * (eye_inner + eye_outer)
    open_cy = 0.5 * (lid_top_mid + lid_bot_mid)
    eye_sync_dx_mm = abs(eye_l_c[0] - open_cx) * 1000.0
    eye_sync_dy_mm = abs(eye_l_c[1] - open_cy) * 1000.0
    eye_bone_err_mm = math.hypot(bones["LeftEye"][0] - eye_l_c[0], bones["LeftEye"][1] - eye_l_c[1]) * 1000.0

    # 2) Eye patch clearance behind front face skin at eye center
    eye_patch_front_z = max(p[2] for p in eye_l_pts)
    eye_rim_z = max(
        p[2] for p, uv in zip(fpos, fuv)
        if abs(p[0] - open_cx) < 0.015 and abs(p[1] - open_cy) < 0.015 and uv[1] > 0.15
    )
    eye_recess_mm = (eye_rim_z - eye_patch_front_z) * 1000.0

    # 3) Mouth cavity clearance behind lips (CAVITY_RECT: u in [0.12..0.30], v in [0.01..0.10])
    cav_pts = [p for p, uv in zip(fpos, fuv) if 0.115 <= uv[0] <= 0.305 and 0.005 <= uv[1] <= 0.105]
    cav_max_z = max(p[2] for p in cav_pts) if cav_pts else -1.0
    cav_clearance_mm = (mouth_z - cav_max_z) * 1000.0 if mouth_z is not None else 0.0

    # 4) Eyelash vertices (LASH_UV: u < 0.11, v < 0.11) vertical alignment with upper lid
    lash_pts = [p for p, uv in zip(fpos, fuv) if uv[0] < 0.10 and uv[1] < 0.10 and p[0] > 0]
    lash_y_mid = (min(p[1] for p in lash_pts) + max(p[1] for p in lash_pts)) * 0.5 if lash_pts else 0.0
    lash_max_y = max(p[1] for p in lash_pts) if lash_pts else 0.0

    # Body & neck seam metrics
    skin_mn, skin_mx = bbox(skin["pos"])
    skin_neck_pts = [p for p in skin["pos"] if p[1] > skin_mx[1] - 0.045]
    face_neck_pts = [p for p in fpos if p[1] < min(p[1] for p in fpos) + 0.025]
    hair_mn, hair_mx = bbox(parts["Hair"]["pos"]) if "Hair" in parts else ([0, 0, 0], [0, 0, 0])

    # Cranium top/back vertices (above brows + behind eye_z - 0.03)
    cranium_pts = [p for p in fpos if p[1] > brow_y + 0.025 or p[2] < eye_z - 0.05]
    cran_mn, cran_mx = bbox(cranium_pts)

    return {
        "head_height_mm": head_height * 1000.0,
        "face_height_mm": face_height * 1000.0,
        "eye_line_ratio": face_height / head_height,
        "midface_mm": (eye_y - nose_tip_y) * 1000.0,
        "lower_third_mm": (nose_tip_y - chin_y) * 1000.0,
        "mouth_above_chin_mm": (mouth_y - chin_y) * 1000.0,
        "mouth_level": (mouth_y - chin_y) / face_height,
        "nose_to_mouth_mm": (nose_tip_y - mouth_y) * 1000.0,
        "mouth_to_chin_mm": (mouth_y - chin_y) * 1000.0,
        "mouth_ratio_nose_over_chin": (nose_tip_y - mouth_y) / max(mouth_y - chin_y, 1e-5),
        "face_width_to_height": (2.0 * hw_mm[1.00]) / (face_height * 1000.0),
        "cheek_width_to_height": (2.0 * hw_mm[0.50]) / (face_height * 1000.0),
        "hw_mm": hw_mm,
        "buccal_convexity_mm": buccal_convexity_mm,
        "buccal_z_mm": buccal_z_mm,
        "nose_tip_level": nose_tip_lv,
        "nose_below_lower_lid_mm": (lid_bot_mid - nose_tip_y) * 1000.0,
        "nose_tip_protrusion_mm": nose_tip_protrusion_mm,
        "nose_bridge_prominence_mm": nose_bridge_prominence_mm,
        "bridge_concavity_mm": bridge_concavity_mm,
        "nose_slope_above_mm": (nose_tip_z - (eye_z + z_above_tip)) * 1000.0,
        "nose_slope_below_mm": (nose_tip_z - (eye_z + z_below_tip)) * 1000.0,
        "chin_y_m": chin_y,
        "chin_z_rel_eye_mm": (chin_z - eye_z) * 1000.0,
        "chin_z_rel_mouth_mm": (chin_z - mouth_z) * 1000.0 if mouth_z is not None else 0.0,
        "under_chin_mm": under_mm,
        "eye_width_mm": eye_w_mm,
        "eye_height_mm": eye_h_mm,
        "eye_aspect": eye_aspect,
        "eye_spacing_inner_mm": 2.0 * eye_inner * 1000.0,
        "eye_distance_mm": eye_dist * 1000.0,
        "brow_level": brow_level,
        "brow_gap_mm": brow_gap_mm,
        "eye_sync_dx_mm": eye_sync_dx_mm,
        "eye_sync_dy_mm": eye_sync_dy_mm,
        "eye_bone_err_mm": eye_bone_err_mm,
        "eye_recess_mm": eye_recess_mm,
        "mouth_cavity_clearance_mm": cav_clearance_mm,
        "lash_max_y_m": lash_max_y,
        "skin_bbox": [skin_mn, skin_mx],
        "hair_bbox": [hair_mn, hair_mx],
        "cranium_bbox": [cran_mn, cran_mx],
        "skin_neck_bbox": list(bbox(skin_neck_pts)),
        "face_neck_bbox": list(bbox(face_neck_pts)),
        "body_bones": {k: bones[k] for k in ("Hips", "Spine", "Chest", "Neck", "Head", "LeftShoulder", "RightShoulder")},
        "_raw_parts": parts,
    }


def max_part_diff_mm(a_parts, b_parts, mat, pred=None):
    pa, pb = a_parts[mat]["pos"], b_parts[mat]["pos"]
    if len(pa) != len(pb):
        return float("inf")
    worst = 0.0
    for u, v in zip(pa, pb):
        if pred and not pred(u):
            continue
        d = math.sqrt((u[0] - v[0]) ** 2 + (u[1] - v[1]) ** 2 + (u[2] - v[2]) ** 2)
        if d > worst:
            worst = d
    return worst * 1000.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("model", help="Path to baked .gltf model to audit")
    ap.add_argument("--baseline", help="Optional baseline .gltf for Before vs After comparison")
    ap.add_argument("--json", help="Optional path to write JSON metrics")
    args = ap.parse_args()

    after = analyze_model(args.model)
    before = analyze_model(args.baseline) if args.baseline else None

    rows = [
        ("Head total height (mm)", "head_height_mm", ".2f"),
        ("Face height chin->eye (mm)", "face_height_mm", ".2f"),
        ("Eye line / total head height", "eye_line_ratio", ".4f"),
        ("Midface eye->nose (mm)", "midface_mm", ".2f"),
        ("Lower third nose->chin (mm)", "lower_third_mm", ".2f"),
        ("Mouth level (0=chin, 1=eye)", "mouth_level", ".3f"),
        ("Nose->mouth (mm)", "nose_to_mouth_mm", ".2f"),
        ("Mouth->chin (mm)", "mouth_to_chin_mm", ".2f"),
        ("Ratio (nose->mouth)/(mouth->chin)", "mouth_ratio_nose_over_chin", ".3f"),
        ("Face width(eye) / face height", "face_width_to_height", ".3f"),
        ("Face width(cheek 0.5) / face height", "cheek_width_to_height", ".3f"),
        ("Lower cheek convexity @0.30 (mm)", "buccal_convexity_mm", ".2f"),
        ("Buccal cheek forward Z (mm)", "buccal_z_mm", ".2f"),
        ("Nose tip level (0=chin, 1=eye)", "nose_tip_level", ".3f"),
        ("Lower lid -> nose tip (mm)", "nose_below_lower_lid_mm", ".2f"),
        ("Nose bridge prominence @0.84 (mm)", "nose_bridge_prominence_mm", ".2f"),
        ("Nose bridge concavity (mm, <0=scoop)", "bridge_concavity_mm", ".2f"),
        ("Nose tip protrusion (mm)", "nose_tip_protrusion_mm", ".2f"),
        ("Chin tip Y (m)", "chin_y_m", ".4f"),
        ("Chin Z rel eye line (mm)", "chin_z_rel_eye_mm", ".2f"),
        ("Chin Z rel mouth (mm)", "chin_z_rel_mouth_mm", ".2f"),
        ("Eye opening width (mm)", "eye_width_mm", ".2f"),
        ("Eye opening height (mm)", "eye_height_mm", ".2f"),
        ("Eye aspect ratio (W/H)", "eye_aspect", ".3f"),
        ("Inter-eye inner gap (mm)", "eye_spacing_inner_mm", ".2f"),
        ("Eye center distance (mm)", "eye_distance_mm", ".2f"),
        ("Brow level (0=chin, 1=eye)", "brow_level", ".3f"),
        ("Brow gap above upper lid (mm)", "brow_gap_mm", ".2f"),
        ("Sync: Eye patch vs opening dX (mm)", "eye_sync_dx_mm", ".2f"),
        ("Sync: Eye patch vs opening dY (mm)", "eye_sync_dy_mm", ".2f"),
        ("Sync: LeftEye bone vs patch (mm)", "eye_bone_err_mm", ".2f"),
        ("Sync: Eye recess behind rim (mm)", "eye_recess_mm", ".2f"),
        ("Sync: Mouth cavity behind lips (mm)", "mouth_cavity_clearance_mm", ".2f"),
    ]

    if before:
        print(f"{'Metric':38s} | {'Before':>10s} | {'After':>10s} | {'Delta':>10s}")
        print("-" * 77)
        for label, key, fmt in rows:
            b, a = before[key], after[key]
            print(f"{label:38s} | {format(b, fmt):>10s} | {format(a, fmt):>10s} | {format(a - b, '+' + fmt):>10s}")
        print("\nFront outline half-width (mm):")
        for lv in sorted(after["hw_mm"].keys()):
            b, a = before["hw_mm"][lv], after["hw_mm"][lv]
            print(f"  level {lv:4.2f} : {b:6.2f} -> {a:6.2f} ({a - b:+6.2f} mm)")
        print("\nUnder-chin profile above chin tip (mm at depth 0.2..0.5):")
        print("  Before:", [round(x, 2) for x in before["under_chin_mm"]])
        print("  After :", [round(x, 2) for x in after["under_chin_mm"]])

        print("\nBody, Hair & Neck Seam Invariant Verification (max vertex drift in mm):")
        for mat in ("Skin", "Hair", "Top", "Bottom", "Shoes"):
            if mat in before["_raw_parts"] and mat in after["_raw_parts"]:
                d = max_part_diff_mm(before["_raw_parts"], after["_raw_parts"], mat)
                print(f"  {mat:12s} max vertex drift : {d:.4f} mm")
        # Face base neck seam (lowest 2.5 cm of Face mesh)
        fmin_y = min(p[1] for p in before["_raw_parts"]["Face"]["pos"])
        neck_drift = max_part_diff_mm(before["_raw_parts"], after["_raw_parts"], "Face", lambda p: p[1] < fmin_y + 0.025)
        print(f"  {'Face base neck':12s} max drift : {neck_drift:.4f} mm")
        # Cranium top & back drift
        cran_top_drift = max_part_diff_mm(
            before["_raw_parts"], after["_raw_parts"], "Face",
            lambda p: p[1] > before["chin_y_m"] + before["face_height_mm"] * 0.001 * 1.55 or p[2] < -0.02
        )
        print(f"  {'Cranium top/back':16s} drift : {cran_top_drift:.4f} mm")
        bone_drift = max(
            math.sqrt(sum((before["body_bones"][k][i] - after["body_bones"][k][i]) ** 2 for i in range(3))) * 1000.0
            for k in before["body_bones"]
        )
        print(f"  {'Body rig bones':16s} drift : {bone_drift:.4f} mm")
        print(f"  Skin bbox before: min={[round(x,5) for x in before['skin_bbox'][0]]}, max={[round(x,5) for x in before['skin_bbox'][1]]}")
        print(f"  Skin bbox after : min={[round(x,5) for x in after['skin_bbox'][0]]}, max={[round(x,5) for x in after['skin_bbox'][1]]}")
    else:
        print(f"{'Metric':38s} | {'Value':>10s}")
        print("-" * 51)
        for label, key, fmt in rows:
            print(f"{label:38s} | {format(after[key], fmt):>10s}")
        print("\nFront outline half-width (mm):")
        for lv in sorted(after["hw_mm"].keys()):
            print(f"  level {lv:4.2f} : {after['hw_mm'][lv]:6.2f} mm")
        print("Under-chin (mm):", [round(x, 2) for x in after["under_chin_mm"]])

    if args.json:
        clean = {k: v for k, v in after.items() if not k.startswith("_")}
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(clean, f, indent=2)


if __name__ == "__main__":
    main()
