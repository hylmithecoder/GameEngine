#!/usr/bin/env python3
"""Export the anime_v1 character template pack (base_body.glb, modular parts, manifest.json).

Uses build_anime_template.py (skeleton, head, Catmull-Clark body, morph fields),
anime_template_hair_acc.py (hair & accessories), and anime_template_clothes.py (outfits & shoes).
"""
import json
import math
import os
import struct
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
OUT_DIR = sys.argv[1] if len(sys.argv) > 1 else os.path.join(REPO_ROOT, "assets", "character_templates", "anime_v1")

if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import build_anime_template as B
import anime_template_hair_acc as H
import anime_template_clothes as C


def compute_normals(pos, keys, faces):
    """Area-weighted smooth normals grouped by sub.key (position + smoothing group)."""
    acc = {}
    for f in faces:
        n = len(f)
        for i in range(1, n - 1):
            a, b, c = f[0], f[i], f[i + 1]
            pa, pb, pc = pos[a], pos[b], pos[c]
            fn = B.cross(B.sub(pb, pa), B.sub(pc, pa))
            for idx in (a, b, c):
                k = keys[idx]
                prev = acc.get(k)
                if prev is None:
                    acc[k] = [fn[0], fn[1], fn[2]]
                else:
                    prev[0] += fn[0]
                    prev[1] += fn[1]
                    prev[2] += fn[2]
    normals = []
    for idx in range(len(pos)):
        v = acc.get(keys[idx])
        if v is None:
            normals.append((0.0, 1.0, 0.0))
        else:
            normals.append(B.norm((v[0], v[1], v[2]), (0.0, 1.0, 0.0)))
    return normals


# Face normal transfer: the skin of the face is shaded like a smooth egg, so cel shading shows no
# creases around the nose, cheeks and eye sockets.
FACE_NORMAL_CENTRE = (0.0, B.CHIN + 0.088, -0.018)
FACE_NORMAL_SCALE = (1.0, 1.18, 0.92)
FACE_NORMAL_BLEND = 0.72


def face_normal_weights(sub):
    """Blend weight per vertex, or None if `sub` has no face skin. Only the largest smoothing group
    counts (not lashes, eye rims, mouth cavity, ears). It fades out where the jaw turns into the
    neck, which has to keep the shading of the body it continues into."""
    if sub.mat != "Face" or not sub.key:
        return None
    count = {}
    for k in sub.key:
        count[k[3]] = count.get(k[3], 0) + 1
    skin = max(count, key=count.get)
    ears = getattr(sub, "ears", set())
    weights = []
    for i, (p, k) in enumerate(zip(sub.pos, sub.key)):
        if k[3] != skin or i in ears:
            weights.append(0.0)
            continue
        radius = math.hypot(p[0], p[2] - FACE_NORMAL_CENTRE[2])
        if B.V2:
            lips = B.gauss(p[0], 0, .014) * B.gauss(p[1] - B.CHIN, B.MOUTH_Y, .009) * B.smooth(p[2], .03, .06)
            front = B.smooth(p[2], -.045, -.005)
            weights.append(FACE_NORMAL_BLEND * max(front, B.smooth(p[1] - B.CHIN, .060, .110)) * (1 - .80 * lips))
            continue
        neck = (1 - B.smooth(radius, .046, .064)) * (1 - B.smooth(p[1] - B.CHIN, .010, .040))
        weights.append(FACE_NORMAL_BLEND * (1 - neck))
    return weights


def soften_back(sub, pos, normals, passes=8):
    """anime_v2: evens the normals of the back of the head and the nape out, whose cells differ in
    size, so that the edge of the cel shade runs in one line."""
    if getattr(sub, "back_links", None) is None:
        ears = getattr(sub, "ears", set())
        links = {}
        back = {k for i, k in enumerate(sub.key) if i not in ears and sub.pos[i][2] < .004}
        for f in sub.faces:
            for a, b in zip(f, f[1:] + f[:1]):
                a, b = sub.key[a], sub.key[b]
                if a != b and a in back and b in back:
                    links.setdefault(a, set()).add(b)
                    links.setdefault(b, set()).add(a)
        # The rim towards the face stays as it is.
        sub.back_links = {k: sorted(v) for k, v in links.items() if k[2] < -.004}
        sub.back_ears = ears
    by_key = {}
    for i, k in enumerate(sub.key):
        if i not in sub.back_ears: by_key[k] = normals[i]
    for _ in range(passes):
        now = {}
        for k, near in sub.back_links.items():
            total = B.mul(by_key[k], 2.0)
            for q in near: total = B.add(total, by_key[q])
            now[k] = B.norm(total, by_key[k])
        by_key.update(now)
    for i, k in enumerate(sub.key):
        if k in sub.back_links and i not in sub.back_ears: normals[i] = by_key[k]


def sub_normals(sub, pos, weights=None, centre=FACE_NORMAL_CENTRE):
    """Smooth normals of `sub` with its vertices at `pos`, face skin blended towards the ellipsoid."""
    normals = compute_normals(pos, sub.key, sub.faces)
    if weights is None:
        weights = face_normal_weights(sub)
    if weights is None:
        return normals
    for i, k in enumerate(weights):
        if k > 0.0:
            d = B.sub(pos[i], centre)
            egg = B.norm(tuple(c / (r * r) for c, r in zip(d, FACE_NORMAL_SCALE)))
            normals[i] = B.norm(B.vmix(normals[i], egg, k), normals[i])
    if B.V2 and sub.mat == "Face":
        soften_back(sub, pos, normals)
    return normals


def merge_subs_by_material(subs):
    """Merge Sub objects that share the same material name into one Sub per material."""
    merged = {}
    order = []
    for s in subs:
        if not s.pos or not s.faces:
            continue
        if s.mat not in merged:
            m = B.Sub(s.mat, s.kind)
            m.ears = set()
            merged[s.mat] = m
            order.append(s.mat)
        dst = merged[s.mat]
        base = len(dst.pos)
        dst.pos.extend(s.pos)
        dst.uv.extend(s.uv)
        dst.w.extend(s.w)
        dst.key.extend(s.key)
        for f in s.faces:
            dst.faces.append(tuple(idx + base for idx in f))
        for ename, ed in s.expr.items():
            target = dst.expr.setdefault(ename, {})
            for vi, delta in ed.items():
                target[vi + base] = delta
        for vi, at in s.head.items():
            dst.head[vi + base] = at
        if hasattr(s, "ears"):
            for vi in s.ears:
                dst.ears.add(vi + base)
    return [merged[k] for k in order]


def encode_joints_weights(w_dict):
    """Convert bone weight dict -> (4 uint16 joint indices, 4 float weights summing to 1)."""
    items = sorted(((float(v), B.BONE[k]) for k, v in w_dict.items() if k in B.BONE and v > 0.0),
                   reverse=True)[:4]
    if not items:
        return (0, 0, 0, 0), (1.0, 0.0, 0.0, 0.0)
    total = sum(v for v, _ in items)
    if total <= 1e-8:
        return (0, 0, 0, 0), (1.0, 0.0, 0.0, 0.0)
    js = [0, 0, 0, 0]
    ws = [0.0, 0.0, 0.0, 0.0]
    for i, (v, bi) in enumerate(items):
        js[i] = bi
        ws[i] = v / total
    return tuple(js), tuple(ws)


def compute_sub_morphs(sub, morph_specs):
    """Compute position and normal deltas for each morph spec on `sub`.

    morph_specs: list of (name, kind, fn) where kind is 'face', 'body', or 'expr'.
    Returns list of (pos_deltas, norm_deltas) aligned with morph_specs.
    """
    n_verts = len(sub.pos)
    face_weights = face_normal_weights(sub)
    base_normals = sub_normals(sub, sub.pos, face_weights)
    ears = getattr(sub, "ears", set())
    results = []
    for name, mkind, fn in morph_specs:
        deltas = [(0.0, 0.0, 0.0)] * n_verts
        any_nz = False
        if mkind == "head":
            for vi, (th, t) in sub.head.items():
                deltas[vi] = (th, t, 1.0)
            results.append((deltas, [(0.0, 0.0, 0.0)] * n_verts))
            continue
        if mkind == "face":
            if sub.kind == "face":
                for i, p in enumerate(sub.pos):
                    if name == "ear_elf" and i not in ears:
                        continue
                    d = B.jaw_morph(name, p, sub.head.get(i)) if B.V2 and name in B.JAW_MORPHS else fn(p)
                    if abs(d[0]) > 1e-6 or abs(d[1]) > 1e-6 or abs(d[2]) > 1e-6:
                        deltas[i] = d
                        any_nz = True
        elif mkind == "body":
            for i, p in enumerate(sub.pos):
                d = fn(p, sub.w[i])
                if abs(d[0]) > 1e-6 or abs(d[1]) > 1e-6 or abs(d[2]) > 1e-6:
                    deltas[i] = d
                    any_nz = True
        elif mkind == "expr":
            ed = sub.expr.get(name)
            if ed:
                for vi, d in ed.items():
                    if abs(d[0]) > 1e-6 or abs(d[1]) > 1e-6 or abs(d[2]) > 1e-6:
                        deltas[vi] = d
                        any_nz = True
        if any_nz:
            morphed_pos = [B.add(sub.pos[i], deltas[i]) for i in range(n_verts)]
            centre = FACE_NORMAL_CENTRE
            if mkind == "body":  # the ellipsoid moves with the head
                centre = B.add(centre, fn(centre, {"Head": 1.0}))
            morphed_normals = sub_normals(sub, morphed_pos, face_weights, centre)
            ndeltas = [B.sub(morphed_normals[i], base_normals[i]) for i in range(n_verts)]
        else:
            ndeltas = [(0.0, 0.0, 0.0)] * n_verts
        results.append((deltas, ndeltas))
    return base_normals, results


def write_glb(filepath, subs, include_face_morphs=False, include_expressions=False):
    """Write a self-contained skinned glTF 2.0 binary (.glb) with morph targets."""
    subs = merge_subs_by_material(subs)

    morph_specs = []
    if include_face_morphs:
        for mid, _label, fn in B.FACE_MORPHS:
            morph_specs.append((mid, "face", fn))
    for mid, _label, fn in B.BODY_MORPHS:
        morph_specs.append((mid, "body", fn))
    if include_expressions:
        for ename in B.EXPRESSIONS:
            morph_specs.append((ename, "expr", None))
        if B.V2:  # not a shape: (theta, row, 1) of every vertex on the head surface
            morph_specs.append(("_head", "head", None))

    bin_buf = bytearray()
    buffer_views = []
    accessors = []

    def append_bytes(data, target=None):
        while len(bin_buf) % 4 != 0:
            bin_buf.append(0)
        offset = len(bin_buf)
        bin_buf.extend(data)
        bv = {"buffer": 0, "byteOffset": offset, "byteLength": len(data)}
        if target is not None:
            bv["target"] = target
        bv_idx = len(buffer_views)
        buffer_views.append(bv)
        return bv_idx

    def add_vec3_accessor(vecs, compute_minmax=False, target=34962):
        raw = bytearray(len(vecs) * 12)
        pack_into = struct.pack_into
        if compute_minmax and vecs:
            mn = [float("inf")] * 3
            mx = [float("-inf")] * 3
            for i, (x, y, z) in enumerate(vecs):
                pack_into("<3f", raw, i * 12, x, y, z)
                if x < mn[0]: mn[0] = x
                if y < mn[1]: mn[1] = y
                if z < mn[2]: mn[2] = z
                if x > mx[0]: mx[0] = x
                if y > mx[1]: mx[1] = y
                if z > mx[2]: mx[2] = z
        else:
            for i, (x, y, z) in enumerate(vecs):
                pack_into("<3f", raw, i * 12, x, y, z)
            mn = mx = None
        bv_idx = append_bytes(raw, target=target)
        acc = {
            "bufferView": bv_idx,
            "componentType": 5126,  # FLOAT
            "count": len(vecs),
            "type": "VEC3",
        }
        if mn is not None:
            acc["min"] = [float(v) for v in mn]
            acc["max"] = [float(v) for v in mx]
        idx = len(accessors)
        accessors.append(acc)
        return idx

    def add_vec2_accessor(vecs, target=34962):
        raw = bytearray(len(vecs) * 8)
        pack_into = struct.pack_into
        for i, (u, v) in enumerate(vecs):
            pack_into("<2f", raw, i * 8, u, v)
        bv_idx = append_bytes(raw, target=target)
        idx = len(accessors)
        accessors.append({
            "bufferView": bv_idx,
            "componentType": 5126,
            "count": len(vecs),
            "type": "VEC2",
        })
        return idx

    def add_vec4_float_accessor(vecs, target=34962):
        raw = bytearray(len(vecs) * 16)
        pack_into = struct.pack_into
        for i, (x, y, z, w) in enumerate(vecs):
            pack_into("<4f", raw, i * 16, x, y, z, w)
        bv_idx = append_bytes(raw, target=target)
        idx = len(accessors)
        accessors.append({
            "bufferView": bv_idx,
            "componentType": 5126,
            "count": len(vecs),
            "type": "VEC4",
        })
        return idx

    def add_vec4_u16_accessor(vecs, target=34962):
        raw = bytearray(len(vecs) * 8)
        pack_into = struct.pack_into
        for i, (a, b, c, d) in enumerate(vecs):
            pack_into("<4H", raw, i * 8, a, b, c, d)
        bv_idx = append_bytes(raw, target=target)
        idx = len(accessors)
        accessors.append({
            "bufferView": bv_idx,
            "componentType": 5123,  # UNSIGNED_SHORT
            "count": len(vecs),
            "type": "VEC4",
        })
        return idx

    def add_index_accessor(indices):
        use_u32 = (len(indices) > 0 and max(indices) > 65535)
        if use_u32:
            raw = struct.pack("<%dI" % len(indices), *indices)
            ctype = 5125  # UNSIGNED_INT
        else:
            raw = struct.pack("<%dH" % len(indices), *indices)
            ctype = 5123  # UNSIGNED_SHORT
        bv_idx = append_bytes(raw, target=34963)
        idx = len(accessors)
        accessors.append({
            "bufferView": bv_idx,
            "componentType": ctype,
            "count": len(indices),
            "type": "SCALAR",
        })
        return idx

    # Build skeleton nodes (node 0 = CharacterMesh, nodes 1..N = skeleton joints)
    nodes = [{"name": "CharacterMesh", "mesh": 0, "skin": 0}]
    joint_node_indices = []
    children_of = {i: [] for i in range(len(B.SKELETON))}
    root_joint_idx = None
    for i, (name, parent_name, pos) in enumerate(B.SKELETON):
        node_idx = i + 1
        joint_node_indices.append(node_idx)
        if parent_name is None:
            rel = pos
            root_joint_idx = node_idx
        else:
            ppos = B.BPOS[parent_name]
            rel = B.sub(pos, ppos)
            children_of[B.BONE[parent_name]].append(node_idx)
        nodes.append({
            "name": name,
            "translation": [float(rel[0]), float(rel[1]), float(rel[2])],
        })
    for i, ch in children_of.items():
        if ch:
            nodes[i + 1]["children"] = ch

    # Inverse bind matrices: pure translation T(-bone_world_pos), column-major
    ibm_raw = bytearray()
    for _name, _parent, pos in B.SKELETON:
        mat = (
            1.0, 0.0, 0.0, 0.0,
            0.0, 1.0, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
            -float(pos[0]), -float(pos[1]), -float(pos[2]), 1.0,
        )
        ibm_raw.extend(struct.pack("<16f", *mat))
    ibm_bv = append_bytes(ibm_raw, target=None)
    ibm_acc = len(accessors)
    accessors.append({
        "bufferView": ibm_bv,
        "componentType": 5126,
        "count": len(B.SKELETON),
        "type": "MAT4",
    })

    # Materials and primitives
    materials = []
    primitives = []
    total_tris = 0
    for mat_idx, sub in enumerate(subs):
        materials.append({
            "name": sub.mat,
            "pbrMetallicRoughness": {
                "baseColorFactor": [1.0, 1.0, 1.0, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.85,
            },
            "doubleSided": sub.mat in ("Hair", "Top", "TopAccent", "Bottom", "Accessory"),
        })
        base_normals, morph_data = compute_sub_morphs(sub, morph_specs)
        joints_list = []
        weights_list = []
        for wd in sub.w:
            j4, w4 = encode_joints_weights(wd)
            joints_list.append(j4)
            weights_list.append(w4)
        indices = []
        for a, b, c in sub.tris():
            indices.extend((a, b, c))
        total_tris += len(indices) // 3

        pos_acc = add_vec3_accessor(sub.pos, compute_minmax=True)
        nrm_acc = add_vec3_accessor(base_normals, compute_minmax=False)
        uv_acc = add_vec2_accessor(sub.uv)
        jnt_acc = add_vec4_u16_accessor(joints_list)
        wgt_acc = add_vec4_float_accessor(weights_list)
        idx_acc = add_index_accessor(indices)

        prim = {
            "attributes": {
                "POSITION": pos_acc,
                "NORMAL": nrm_acc,
                "TEXCOORD_0": uv_acc,
                "JOINTS_0": jnt_acc,
                "WEIGHTS_0": wgt_acc,
            },
            "indices": idx_acc,
            "material": mat_idx,
            "mode": 4,
        }
        if morph_specs:
            targets = []
            for p_deltas, n_deltas in morph_data:
                t_pos = add_vec3_accessor(p_deltas, compute_minmax=True)
                t_nrm = add_vec3_accessor(n_deltas, compute_minmax=False)
                targets.append({"POSITION": t_pos, "NORMAL": t_nrm})
            prim["targets"] = targets
        primitives.append(prim)

    mesh_obj = {"name": "CharacterMesh", "primitives": primitives}
    if morph_specs:
        mesh_obj["weights"] = [0.0] * len(morph_specs)
        mesh_obj["extras"] = {"targetNames": [m[0] for m in morph_specs]}

    while len(bin_buf) % 4 != 0:
        bin_buf.append(0)

    gltf = {
        "asset": {"version": "2.0", "generator": "IlmeeeEngine anime_v1 template builder"},
        "scene": 0,
        "scenes": [{"name": "Scene", "nodes": [0, root_joint_idx]}],
        "nodes": nodes,
        "meshes": [mesh_obj],
        "skins": [{
            "name": "Armature",
            "skeleton": root_joint_idx,
            "joints": joint_node_indices,
            "inverseBindMatrices": ibm_acc,
        }],
        "materials": materials,
        "accessors": accessors,
        "bufferViews": buffer_views,
        "buffers": [{"byteLength": len(bin_buf)}],
    }

    json_bytes = json.dumps(gltf, separators=(",", ":")).encode("utf-8")
    while len(json_bytes) % 4 != 0:
        json_bytes += b" "

    total_len = 12 + 8 + len(json_bytes) + 8 + len(bin_buf)
    os.makedirs(os.path.dirname(filepath), exist_ok=True)
    with open(filepath, "wb") as f:
        f.write(struct.pack("<3I", 0x46546C67, 2, total_len))
        f.write(struct.pack("<2I", len(json_bytes), 0x4E4F534A))
        f.write(json_bytes)
        f.write(struct.pack("<2I", len(bin_buf), 0x004E4942))
        f.write(bin_buf)
    return total_tris, os.path.getsize(filepath)


def build_manifest():
    def part_entry(slot, pid, label, rel_path):
        return {"id": pid, "label": label, "path": rel_path}

    parts = {
        "hairFront": [
            part_entry("hairFront", "side_swept", "Side Swept", "parts/hairFront/side_swept.glb"),
            part_entry("hairFront", "hime_bangs", "Hime Bangs", "parts/hairFront/hime_bangs.glb"),
            part_entry("hairFront", "center_part", "Center Part", "parts/hairFront/center_part.glb"),
            part_entry("hairFront", "spiky_shonen", "Spiky Shonen", "parts/hairFront/spiky_shonen.glb"),
            part_entry("hairFront", "curtain", "Curtain", "parts/hairFront/curtain.glb"),
        ],
        "hairBack": [
            part_entry("hairBack", "short_bob", "Short Bob", "parts/hairBack/short_bob.glb"),
            part_entry("hairBack", "medium_layered", "Medium Layered", "parts/hairBack/medium_layered.glb"),
            part_entry("hairBack", "long_flowing", "Long Flowing", "parts/hairBack/long_flowing.glb"),
            part_entry("hairBack", "short_crop", "Short Crop", "parts/hairBack/short_crop.glb"),
            part_entry("hairBack", "wolf_cut", "Wolf Cut", "parts/hairBack/wolf_cut.glb"),
        ],
        "hairAccent": [
            part_entry("hairAccent", "none", "None", ""),
            part_entry("hairAccent", "ahoge", "Ahoge", "parts/hairAccent/ahoge.glb"),
            part_entry("hairAccent", "ponytail", "Ponytail", "parts/hairAccent/ponytail.glb"),
            part_entry("hairAccent", "twintails", "Twintails", "parts/hairAccent/twintails.glb"),
            part_entry("hairAccent", "side_braid", "Side Braid", "parts/hairAccent/side_braid.glb"),
        ],
        "top": [
            part_entry("top", "school_blazer", "School Blazer", "parts/top/school_blazer.glb"),
            part_entry("top", "hoodie", "Hoodie", "parts/top/hoodie.glb"),
            part_entry("top", "tshirt_jacket", "T-Shirt & Jacket", "parts/top/tshirt_jacket.glb"),
            part_entry("top", "tunic_coat", "Tunic Coat", "parts/top/tunic_coat.glb"),
            part_entry("top", "tshirt", "T-Shirt", "parts/top/tshirt.glb"),
        ],
        "bottom": [
            part_entry("bottom", "pleated_skirt", "Pleated Skirt", "parts/bottom/pleated_skirt.glb"),
            part_entry("bottom", "shorts", "Shorts", "parts/bottom/shorts.glb"),
            part_entry("bottom", "slim_pants", "Slim Pants", "parts/bottom/slim_pants.glb"),
            part_entry("bottom", "cargo_pants", "Cargo Pants", "parts/bottom/cargo_pants.glb"),
        ],
        "shoes": [
            part_entry("shoes", "sneakers", "Sneakers", "parts/shoes/sneakers.glb"),
            part_entry("shoes", "loafers", "Loafers", "parts/shoes/loafers.glb"),
            part_entry("shoes", "boots", "Boots", "parts/shoes/boots.glb"),
        ],
        "accessory": [
            part_entry("accessory", "none", "None", ""),
            part_entry("accessory", "glasses", "Glasses", "parts/accessory/glasses.glb"),
            part_entry("accessory", "cat_ears", "Cat Ears", "parts/accessory/cat_ears.glb"),
            part_entry("accessory", "fin_ears", "Fin Ears", "parts/accessory/fin_ears.glb"),
            part_entry("accessory", "headphones", "Headphones", "parts/accessory/headphones.glb"),
            part_entry("accessory", "ribbon_bow", "Ribbon Bow", "parts/accessory/ribbon_bow.glb"),
            part_entry("accessory", "beret", "Beret", "parts/accessory/beret.glb"),
        ],
    }

    face_morphs = [
        {"id": mid, "label": label, "min": 0.0 if mid == "ear_elf" else -1.0, "max": 1.0, "default": 0.0}
        for mid, label, _fn in B.FACE_MORPHS
    ] + [{"id": mid, "label": label, "min": -1.0, "max": 1.0, "default": 0.0} for mid, label in B.CONTOUR_MORPHS]
    body_morphs = [
        {"id": mid, "label": label, "min": -1.0, "max": 1.0, "default": 0.0}
        for mid, label, _fn in B.BODY_MORPHS
    ]

    presets = [
        {
            "id": "heroine_school",
            "label": "Heroine School",
            "description": "Classic anime schoolgirl with hime bangs, long flowing hair, navy blazer, and pleated skirt.",
            "body": {"height": -0.1, "head_scale": 0.05, "shoulder_width": -0.15, "chest_size": 0.1, "waist_width": -0.15, "hip_width": 0.05, "limb_length": 0.0, "build_blend": -0.2},
            "face": {"face_roundness": 0.15, "jaw_width": -0.15, "chin_length": -0.05, "cheek_fullness": 0.1, "eye_size": 0.25, "eye_slant": 0.05, "eye_spacing": 0.0, "eye_height": 0.0, "nose_length": -0.1, "nose_width": -0.1, "nose_bridge": 0.0, "mouth_width": -0.05, "lip_fullness": 0.1, "brow_angle": 0.05, "brow_thickness": -0.1, "ear_elf": 0.0},
            "parts": {"hairFront": "hime_bangs", "hairBack": "long_flowing", "hairAccent": "ribbon_bow" if False else "ahoge", "top": "school_blazer", "bottom": "pleated_skirt", "shoes": "loafers", "accessory": "ribbon_bow"},
            "colors": {"skin": "#FCE1D0", "blush": "#F48A96", "eyePrimary": "#2F66D0", "eyeSecondary": "#7CD4FF", "hairRoot": "#1E223A", "hairTip": "#3D4778", "topPrimary": "#253152", "topSecondary": "#F5F6FA", "bottomPrimary": "#7B2438", "shoes": "#3B2822", "accessory": "#D93848"},
            "details": {"eyeStyle": "starry", "blushIntensity": 0.40, "eyeliner": 0.55, "freckles": 0.0, "lipTint": 0.35, "bottomPattern": "plaid", "topPattern": "solid"},
        },
        {
            "id": "shonen_casual",
            "label": "Shonen Casual",
            "description": "Energetic shonen protagonist with spiky hair, street hoodie, cargo pants, and sneakers.",
            "body": {"height": 0.35, "head_scale": -0.08, "shoulder_width": 0.35, "chest_size": -0.65, "waist_width": 0.15, "hip_width": -0.15, "limb_length": 0.15, "build_blend": 0.45},
            "face": {"face_roundness": -0.2, "jaw_width": 0.25, "chin_length": 0.15, "cheek_fullness": -0.15, "eye_size": -0.15, "eye_slant": 0.2, "eye_spacing": 0.0, "eye_height": 0.05, "nose_length": 0.15, "nose_width": 0.1, "nose_bridge": 0.2, "mouth_width": 0.15, "lip_fullness": -0.15, "brow_angle": -0.25, "brow_thickness": 0.35, "ear_elf": 0.0},
            "parts": {"hairFront": "spiky_shonen", "hairBack": "short_crop", "hairAccent": "ahoge", "top": "hoodie", "bottom": "cargo_pants", "shoes": "sneakers", "accessory": "headphones"},
            "colors": {"skin": "#F5D2BA", "blush": "#E88B84", "eyePrimary": "#C9521E", "eyeSecondary": "#FFB84D", "hairRoot": "#201D24", "hairTip": "#453A4A", "topPrimary": "#D94436", "topSecondary": "#F2EFE9", "bottomPrimary": "#2F353F", "shoes": "#F0F2F5", "accessory": "#222630"},
            "details": {"eyeStyle": "classic", "blushIntensity": 0.12, "eyeliner": 0.35, "freckles": 0.0, "lipTint": 0.10, "bottomPattern": "solid", "topPattern": "solid"},
        },
        {
            "id": "mage_fantasy",
            "label": "Mage Fantasy",
            "description": "Elven fantasy mage with silver-lavender hair, tunic coat, beret, and boots.",
            "body": {"height": 0.05, "head_scale": 0.0, "shoulder_width": -0.1, "chest_size": 0.0, "waist_width": -0.15, "hip_width": 0.05, "limb_length": 0.1, "build_blend": -0.25},
            "face": {"face_roundness": -0.05, "jaw_width": -0.2, "chin_length": 0.05, "cheek_fullness": -0.05, "eye_size": 0.2, "eye_slant": 0.1, "eye_spacing": 0.05, "eye_height": 0.0, "nose_length": 0.0, "nose_width": -0.15, "nose_bridge": 0.1, "mouth_width": -0.05, "lip_fullness": 0.15, "brow_angle": 0.1, "brow_thickness": -0.1, "ear_elf": 0.9},
            "parts": {"hairFront": "side_swept", "hairBack": "long_flowing", "hairAccent": "side_braid", "top": "tunic_coat", "bottom": "pleated_skirt", "shoes": "boots", "accessory": "beret"},
            "colors": {"skin": "#FFF0E6", "blush": "#F69AA8", "eyePrimary": "#7A3EC9", "eyeSecondary": "#E0A8FF", "hairRoot": "#C8C6E8", "hairTip": "#867BD4", "topPrimary": "#352866", "topSecondary": "#EBC86A", "bottomPrimary": "#261E4A", "shoes": "#4A3124", "accessory": "#3E2F78"},
            "details": {"eyeStyle": "starry", "blushIntensity": 0.28, "eyeliner": 0.60, "freckles": 0.0, "lipTint": 0.35, "bottomPattern": "gradient", "topPattern": "gradient"},
        },
        {
            "id": "cyber_street",
            "label": "Cyber Street",
            "description": "Neon-accented streetwear runner with wolf cut, open jacket, shorts, headphones, and sneakers.",
            "body": {"height": 0.1, "head_scale": 0.0, "shoulder_width": 0.05, "chest_size": -0.1, "waist_width": -0.1, "hip_width": 0.0, "limb_length": 0.15, "build_blend": 0.0},
            "face": {"face_roundness": -0.1, "jaw_width": -0.1, "chin_length": 0.0, "cheek_fullness": -0.05, "eye_size": 0.1, "eye_slant": 0.25, "eye_spacing": 0.0, "eye_height": 0.05, "nose_length": 0.0, "nose_width": -0.05, "nose_bridge": 0.1, "mouth_width": 0.05, "lip_fullness": 0.05, "brow_angle": -0.15, "brow_thickness": 0.05, "ear_elf": 0.0},
            "parts": {"hairFront": "curtain", "hairBack": "wolf_cut", "hairAccent": "ponytail", "top": "tshirt_jacket", "bottom": "shorts", "shoes": "sneakers", "accessory": "headphones"},
            "colors": {"skin": "#F7D9C6", "blush": "#F28098", "eyePrimary": "#00B8B8", "eyeSecondary": "#8CF7FF", "hairRoot": "#1C2430", "hairTip": "#00D6C6", "topPrimary": "#1F2430", "topSecondary": "#FF3C78", "bottomPrimary": "#2A303E", "shoes": "#1B202A", "accessory": "#00D6C6"},
            "details": {"eyeStyle": "classic", "blushIntensity": 0.22, "eyeliner": 0.70, "freckles": 0.0, "lipTint": 0.30, "bottomPattern": "stripe", "topPattern": "solid"},
        },
        {
            "id": "miko_shrine",
            "label": "Miko Shrine",
            "description": "Traditional shrine maiden inspired palette with white tunic, crimson pleated skirt, and twintails.",
            "body": {"height": -0.15, "head_scale": 0.05, "shoulder_width": -0.2, "chest_size": 0.05, "waist_width": -0.15, "hip_width": 0.05, "limb_length": -0.05, "build_blend": -0.25},
            "face": {"face_roundness": 0.2, "jaw_width": -0.15, "chin_length": -0.1, "cheek_fullness": 0.15, "eye_size": 0.3, "eye_slant": -0.05, "eye_spacing": 0.0, "eye_height": -0.05, "nose_length": -0.15, "nose_width": -0.1, "nose_bridge": -0.05, "mouth_width": -0.1, "lip_fullness": 0.1, "brow_angle": 0.15, "brow_thickness": -0.15, "ear_elf": 0.0},
            "parts": {"hairFront": "hime_bangs", "hairBack": "medium_layered", "hairAccent": "twintails", "top": "tunic_coat", "bottom": "pleated_skirt", "shoes": "loafers", "accessory": "ribbon_bow"},
            "colors": {"skin": "#FFF0E4", "blush": "#F78FA0", "eyePrimary": "#C2273A", "eyeSecondary": "#FF98A8", "hairRoot": "#18151E", "hairTip": "#2E2538", "topPrimary": "#F7F5F2", "topSecondary": "#C82333", "bottomPrimary": "#B81D2B", "shoes": "#36201D", "accessory": "#D92638"},
            "details": {"eyeStyle": "soft", "blushIntensity": 0.45, "eyeliner": 0.50, "freckles": 0.0, "lipTint": 0.35, "bottomPattern": "solid", "topPattern": "solid"},
        },
        {
            "id": "detective_coat",
            "label": "Detective Coat",
            "description": "Sharp anime investigator with center-part bob, glasses, long trench tunic, slim pants, and boots.",
            "body": {"height": 0.3, "head_scale": -0.05, "shoulder_width": 0.2, "chest_size": -0.45, "waist_width": 0.0, "hip_width": -0.1, "limb_length": 0.2, "build_blend": 0.2},
            "face": {"face_roundness": -0.2, "jaw_width": 0.1, "chin_length": 0.1, "cheek_fullness": -0.15, "eye_size": -0.1, "eye_slant": 0.15, "eye_spacing": 0.0, "eye_height": 0.05, "nose_length": 0.1, "nose_width": 0.0, "nose_bridge": 0.15, "mouth_width": 0.0, "lip_fullness": -0.05, "brow_angle": -0.1, "brow_thickness": 0.15, "ear_elf": 0.0},
            "parts": {"hairFront": "center_part", "hairBack": "short_bob", "hairAccent": "none", "top": "tunic_coat", "bottom": "slim_pants", "shoes": "boots", "accessory": "glasses"},
            "colors": {"skin": "#F7DCCB", "blush": "#E59595", "eyePrimary": "#2F7D63", "eyeSecondary": "#8CE0BA", "hairRoot": "#4B352A", "hairTip": "#7A5844", "topPrimary": "#A68462", "topSecondary": "#332822", "bottomPrimary": "#2A2C34", "shoes": "#2B1E18", "accessory": "#22242A"},
            "details": {"eyeStyle": "classic", "blushIntensity": 0.10, "eyeliner": 0.45, "freckles": 0.0, "lipTint": 0.15, "bottomPattern": "solid", "topPattern": "solid"},
        },
    ]

    extra = {"head": B.HEAD.manifest()} if B.V2 else {}
    return {**extra,
        "id": B.TEMPLATE,
        "name": "Anime Stylized v2" if B.V2 else "Anime Stylized v1",
        "version": 2 if B.V2 else 1,
        "baseMesh": "base_body.glb",
        "defaultHeightMeters": 1.615,
        "bones": [name for name, _p, _pos in B.SKELETON],
        "expressions": list(B.EXPRESSIONS),
        "eyeStyles": ["starry", "classic", "soft"],
        "patterns": ["solid", "plaid", "stripe", "gradient"],
        "faceMorphs": face_morphs,
        "bodyMorphs": body_morphs,
        "parts": parts,
        "presets": presets,
    }


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    print(f"Exporting {B.TEMPLATE} template pack to {OUT_DIR}")

    base_subs = B.build_base()
    base_tris, base_bytes = write_glb(
        os.path.join(OUT_DIR, "base_body.glb"),
        base_subs,
        include_face_morphs=True,
        include_expressions=True,
    )
    ys = [p[1] for s in base_subs for p in s.pos]
    print(f"  base_body.glb               : {base_tris:5d} tris, {base_bytes // 1024:4d} KB, y=[{min(ys):.4f}, {max(ys):.4f}]")

    part_tris = {}
    groups = [
        ("hairFront", H.HAIR_FRONT_BUILDERS),
        ("hairBack", H.HAIR_BACK_BUILDERS),
        ("hairAccent", H.HAIR_ACCENT_BUILDERS),
        ("accessory", H.ACCESSORY_BUILDERS),
        ("top", C.TOP_BUILDERS),
        ("bottom", C.BOTTOM_BUILDERS),
        ("shoes", C.SHOES_BUILDERS),
    ]
    for slot, builders in groups:
        for pid, fn in builders.items():
            subs = fn()
            out_path = os.path.join(OUT_DIR, "parts", slot, f"{pid}.glb")
            tris, sz = write_glb(out_path, subs, include_face_morphs=False, include_expressions=False)
            part_tris[(slot, pid)] = tris
            print(f"  parts/{slot}/{pid}.glb".ljust(38) + f": {tris:5d} tris, {sz // 1024:4d} KB")

    manifest = build_manifest()
    manifest_path = os.path.join(OUT_DIR, "manifest.json")
    with open(manifest_path, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)
    print(f"  manifest.json               : {os.path.getsize(manifest_path)} bytes ({len(manifest['presets'])} presets)")

    # Print assembled triangle count per preset
    print("\nAssembled preset triangle counts:")
    for pr in manifest["presets"]:
        t = base_tris
        for slot, pid in pr["parts"].items():
            if pid and pid != "none":
                t += part_tris.get((slot, pid), 0)
        print(f"  {pr['id']:18s}: {t:5d} tris")


if __name__ == "__main__":
    main()
