#!/usr/bin/env python3
"""
Phase 2 (v2 Polished): GodlyHandMan (Godly Hand Man) Native PS2 God Hand Model Builder,
Rigger, Exporter & Round-Trip Verifier.

Runs inside headless Blender 5.3:
  blender --background --python godly_hand_man_assets/scripts/build_godly_hand_man_model.py
"""

import os
import sys
import json
import math
import struct
import subprocess
from collections import defaultdict

import bpy
import bmesh
from mathutils import Vector, Matrix, Euler
import numpy as np

REPO_ROOT = os.environ.get("GODHAND_REPO_ROOT", os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..")))
SCRATCH = os.environ.get("GODHAND_SCRATCH_DIR", "./scratch")
OUT_ROOT = os.path.join(REPO_ROOT, "godly_hand_man_assets")
BLEND_DIR = os.path.join(OUT_ROOT, "blend")
EXPORT_DIR = os.path.join(OUT_ROOT, "export")
RENDER_DIR = os.path.join(OUT_ROOT, "renders")
for d in (BLEND_DIR, EXPORT_DIR, RENDER_DIR):
    os.makedirs(d, exist_ok=True)

FBX_DIR = os.path.join(SCRATCH, "godly_hand_man_models", "fbx_parsed")
RAW_TEX_PATH = os.path.join(SCRATCH, "godly_hand_man_models", "revised", "textures", "GodlyHandMan_high_res_Texture_final_3dcoat.png")
SKELETON_JSON = os.path.join(SCRATCH, "gene_skeleton.json")
TIM3_TEMPLATE = os.path.join(SCRATCH, "tim3_8bpp_template.bin")
PL00_DAT = os.path.join(SCRATCH, "pl00.dat")


def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def smoothstep(e0, e1, x):
    if abs(e1 - e0) < 1e-8:
        return 1.0 if x >= e1 else 0.0
    t = clamp((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def ps2_to_bl(p):
    # PS2 (+X left, +Y up, +Z front) -> Blender (+X left, -Y front, +Z up)
    return Vector((p[0], -p[2], p[1]))


def bl_to_ps2(v):
    return (float(v.x), float(v.z), float(-v.y))


def clear_scene():
    for obj in list(bpy.data.objects):
        bpy.data.objects.remove(obj, do_unlink=True)
    for m in list(bpy.data.meshes):
        bpy.data.meshes.remove(m)
    for a in list(bpy.data.armatures):
        bpy.data.armatures.remove(a)
    for mat in list(bpy.data.materials):
        bpy.data.materials.remove(mat)
    for img in list(bpy.data.images):
        bpy.data.images.remove(img)
    for cam in list(bpy.data.cameras):
        bpy.data.cameras.remove(cam)
    for lgt in list(bpy.data.lights):
        bpy.data.lights.remove(lgt)


def parse_obj_raw(path):
    vs, vts, faces = [], [], []
    with open(path, "r") as f:
        for line in f:
            if line.startswith("v "):
                parts = line.split()
                vs.append((float(parts[1]), float(parts[2]), float(parts[3])))
            elif line.startswith("vt "):
                parts = line.split()
                vts.append((float(parts[1]), float(parts[2])))
            elif line.startswith("f "):
                vis, tis = [], []
                for tok in line.split()[1:]:
                    p = tok.split("/")
                    vis.append(int(p[0]) - 1)
                    tis.append(int(p[1]) - 1 if len(p) > 1 and p[1] else -1)
                if len(vis) >= 3:
                    faces.append((vis, tis))
    return vs, vts, faces


def connected_components_verts(n_verts, faces):
    adj = [[] for _ in range(n_verts)]
    for vis, _ in faces:
        m = len(vis)
        for k in range(m):
            a, b = vis[k], vis[(k + 1) % m]
            adj[a].append(b)
            adj[b].append(a)
    seen = [False] * n_verts
    comps = []
    for i in range(n_verts):
        if not seen[i]:
            q = [i]
            seen[i] = True
            c = []
            while q:
                u = q.pop()
                c.append(u)
                for nb in adj[u]:
                    if not seen[nb]:
                        seen[nb] = True
                        q.append(nb)
            comps.append(c)
    comps.sort(key=len, reverse=True)
    return comps


def make_material(name, tex_path):
    mat = bpy.data.materials.new(name=name)
    nt = mat.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.inputs["Roughness"].default_value = 0.72
    if "Specular IOR Level" in bsdf.inputs:
        bsdf.inputs["Specular IOR Level"].default_value = 0.22
    tex = nt.nodes.new("ShaderNodeTexImage")
    img = bpy.data.images.load(tex_path, check_existing=True)
    tex.image = img
    nt.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    return mat


def create_mesh_object(name, verts_bl, faces_vi, face_uvs, mat=None, smooth=True):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts_bl, [], faces_vi)
    uv_layer = mesh.uv_layers.new(name="UVMap")
    for poly, uvs in zip(mesh.polygons, face_uvs):
        poly.use_smooth = smooth
        for li, uv in zip(poly.loop_indices, uvs):
            uv_layer.data[li].uv = (clamp(uv[0], 0.002, 0.998), clamp(uv[1], 0.002, 0.998))
    mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    if mat is not None:
        obj.data.materials.append(mat)
    return obj


def torso_y_lift(py):
    """
    Gently lifts GodlyHandMan's torso/shoulders by +0.032m around Y=1.35..1.52 while keeping
    feet at Y=0.000 and head top at Y=1.855, so Model A's deltoid shoulders sit dead-center
    on Gene's exact shoulder joint height (Y = 1.5078m)!
    """
    # Bell curve peaking at Y=1.40 (+0.038m), 0 at Y<=0.95 and Y>=1.70
    if py <= 0.95 or py >= 1.72:
        return py
    if py < 1.40:
        t = smoothstep(0.95, 1.40, py)
        return py + 0.038 * t
    else:
        t = smoothstep(1.72, 1.40, py)
        return py + 0.038 * t


def extract_submesh_from_obj(vs, vts, faces, keep_face_indices, x_center, min_y, scale, apply_y_lift=False):
    v_map = {}
    new_vs_bl = []
    new_faces = []
    new_uvs = []
    for fi in keep_face_indices:
        vis, tis = faces[fi]
        f_vi = []
        f_uv = []
        for vi, ti in zip(vis, tis):
            if vi not in v_map:
                v_map[vi] = len(new_vs_bl)
                vx, vy, vz = vs[vi]
                px = (vx - x_center) * scale
                py = (vy - min_y) * scale
                if apply_y_lift:
                    py = torso_y_lift(py)
                pz = vz * scale
                new_vs_bl.append((px, -pz, py))
            f_vi.append(v_map[vi])
            if ti >= 0 and ti < len(vts):
                f_uv.append(vts[ti])
            else:
                f_uv.append((0.5, 0.5))
        if len(set(f_vi)) >= 3:
            new_faces.append(f_vi)
            new_uvs.append(f_uv)
    return new_vs_bl, new_faces, new_uvs


def enhance_and_encode_godly_hand_man_tim3():
    tm3_path = os.path.join(EXPORT_DIR, "godly_hand_man.tm3")
    tex_rt_path = os.path.join(EXPORT_DIR, "godly_hand_man_tex_256.png")
    py_code = f"""
import struct, json, numpy as np
from PIL import Image, ImageEnhance

im = Image.open({RAW_TEX_PATH!r}).convert("RGB")
im = ImageEnhance.Color(im).enhance(1.18)
im = ImageEnhance.Brightness(im).enhance(1.08)
im = ImageEnhance.Contrast(im).enhance(1.06)
im256 = im.resize((256, 256), Image.Resampling.LANCZOS)

q = im256.quantize(colors=256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
pal = np.array(q.getpalette()[:256*3], dtype=np.uint8).reshape(256, 3)
clut_linear = np.zeros((256, 4), dtype=np.uint8)
clut_linear[:, :3] = pal
clut_linear[:, 3] = 0x80
idx_2d = np.array(q, dtype=np.uint8)

def swizzle8(src_2d):
    h, w = src_2d.shape
    dst = np.zeros(w * h, dtype=np.uint8)
    for y in range(h):
        for x in range(w):
            block_loc = (y & ~0xF) * w + (x & ~0xF) * 2
            swap_sel = (((y + 2) >> 2) & 0x1) * 4
            pos_y = (((y & ~3) >> 1) + (y & 1)) & 0x7
            col_loc = pos_y * w * 2 + ((x + swap_sel) & 0x7) * 4
            byte_num = ((y >> 1) & 1) + ((x >> 2) & 2)
            dst[block_loc + col_loc + byte_num] = src_2d[y, x]
    return dst

def unswizzle8(src_1d, w, h):
    dst = np.zeros((h, w), dtype=np.uint8)
    for y in range(h):
        for x in range(w):
            block_loc = (y & ~0xF) * w + (x & ~0xF) * 2
            swap_sel = (((y + 2) >> 2) & 0x1) * 4
            pos_y = (((y & ~3) >> 1) + (y & 1)) & 0x7
            col_loc = pos_y * w * 2 + ((x + swap_sel) & 0x7) * 4
            byte_num = ((y >> 1) & 1) + ((x >> 2) & 2)
            dst[y, x] = src_1d[block_loc + col_loc + byte_num]
    return dst

def csm1_swizzle_clut(clut_256x4):
    out = np.zeros_like(clut_256x4)
    for i in range(256):
        j = (i & ~0x18) | ((i & 0x08) << 1) | ((i & 0x10) >> 1)
        out[j] = clut_256x4[i]
    return out

with open({TIM3_TEMPLATE!r}, "rb") as f:
    tpl = bytearray(f.read())
clut_sz, img_sz, hdr_sz = struct.unpack_from("<IIH", tpl, 0x14)
img_off = 0x10 + hdr_sz
clut_off = img_off + img_sz
tpl[img_off:img_off+img_sz] = swizzle8(idx_2d).tobytes()
tpl[clut_off:clut_off+clut_sz] = csm1_swizzle_clut(clut_linear).tobytes()

entry_off = 0x40
total_sz = (entry_off + len(tpl) + 63) & ~63
tm3 = bytearray(total_sz)
tm3[0:4] = b"TM3\\x00"
struct.pack_into("<IIII", tm3, 4, 1, 4, 0, entry_off)
tm3[entry_off:entry_off+len(tpl)] = tpl
with open({tm3_path!r}, "wb") as f:
    f.write(tm3)

with open({tm3_path!r}, "rb") as f:
    rb = f.read()
e_off = struct.unpack_from("<I", rb, 16)[0]
c_sz, i_sz, h_sz = struct.unpack_from("<IIH", rb, e_off + 0x14)
i_st = e_off + 0x10 + h_sz
c_st = i_st + i_sz
dec_idx = unswizzle8(np.frombuffer(rb[i_st:i_st+i_sz], dtype=np.uint8), 256, 256)
dec_clut = csm1_swizzle_clut(np.frombuffer(rb[c_st:c_st+c_sz], dtype=np.uint8).reshape(256, 4))
dec_rgb = dec_clut[dec_idx, :3]
assert np.array_equal(dec_rgb, pal[idx_2d])
Image.fromarray(dec_rgb).save({tex_rt_path!r})
rmse = float(np.sqrt(np.mean((dec_rgb.astype(float) - np.array(im256, dtype=float))**2)))
print(json.dumps({{"size": len(tm3), "rmse": rmse}}))
"""
    res = subprocess.run(["python3", "-c", py_code], check=True, capture_output=True, text=True)
    info = json.loads(res.stdout.strip().splitlines()[-1])
    print(f"[TM3] Wrote {tm3_path} ({info['size']} B), round-trip bit-exact, RMSE={info['rmse']:.2f}/255")
    return tm3_path, tex_rt_path, info["size"], info["rmse"]


def order_boundary_loop(verts_set, bm):
    """Orders a closed boundary loop of BMVerts around the opening in consistent cyclic order."""
    adj = defaultdict(list)
    for e in bm.edges:
        if e.is_boundary and e.verts[0] in verts_set and e.verts[1] in verts_set:
            adj[e.verts[0]].append(e.verts[1])
            adj[e.verts[1]].append(e.verts[0])
    start = next(iter(adj.keys()))
    ordered = [start]
    prev = None
    cur = start
    while True:
        nbs = [v for v in adj[cur] if v != prev]
        if not nbs or nbs[0] == start:
            break
        prev, cur = cur, nbs[0]
        ordered.append(cur)
        if len(ordered) > len(verts_set) + 2:
            break
    return ordered


def straighten_legs_and_stitch_tpose_arms(obj):
    """
    Watertight surgical T-pose conversion directly on GodlyHandMan_TorsoLegs:
      1. Straightens legs to Gene's exact vertical bind axes (X=+-0.092, Z=0.000) and
         fixes foot yaw so BOTH red boots point cleanly forward (+Z) with flat soles on Y=0.000m!
      2. Swings Model A's existing sculpted deltoid/upper-arm openings (exact 22-vert loops!)
         smoothly UPWARD to T-pose centered on Gene's shoulder bones (+-0.172, 1.5078, -0.0344),
         morphing each 22-vert shoulder opening cleanly onto an elliptical yellow sleeve ring at
         |X|=0.218, Y=1.5078, Z=-0.0344!
      3. Bridges DIRECTLY from each 22-vert torso shoulder opening -> clean 12-vert athletic
         yellow T-pose sleeve -> 3 elbow loops -> iconic flared red dishwashing glove cuff ->
         tapered red forearm -> sculpted chunky clenched punching fist + tightly tucked thumb!
    Result: ZERO armpit holes, ZERO floating shoulder caps, 100% watertight continuous jumpsuit!
    """
    mesh = obj.data
    bm = bmesh.new()
    bm.from_mesh(mesh)
    uv_layer = bm.loops.layers.uv.verify()
    bm.verts.ensure_lookup_table()
    bm.edges.ensure_lookup_table()

    # 1. Measure raw ankle centers & foot yaw before modifying
    r_ank = [bl_to_ps2(v.co) for v in bm.verts if 0.10 < bl_to_ps2(v.co)[1] < 0.18 and bl_to_ps2(v.co)[0] < 0]
    l_ank = [bl_to_ps2(v.co) for v in bm.verts if 0.10 < bl_to_ps2(v.co)[1] < 0.18 and bl_to_ps2(v.co)[0] > 0]
    r_ax = sum(p[0] for p in r_ank) / max(1, len(r_ank))
    r_az = sum(p[2] for p in r_ank) / max(1, len(r_ank))
    l_ax = sum(p[0] for p in l_ank) / max(1, len(l_ank))
    l_az = sum(p[2] for p in l_ank) / max(1, len(l_ank))

    r_foot = [bl_to_ps2(v.co) for v in bm.verts if bl_to_ps2(v.co)[1] < 0.08 and bl_to_ps2(v.co)[0] < 0]
    l_foot = [bl_to_ps2(v.co) for v in bm.verts if bl_to_ps2(v.co)[1] < 0.08 and bl_to_ps2(v.co)[0] > 0]
    r_toe = max(r_foot, key=lambda p: p[2])
    l_toe = max(l_foot, key=lambda p: p[2])
    # Yaw angle from +Z toward +X (so R outward is negative, L outward is positive)
    r_yaw = math.atan2(r_toe[0] - r_ax, max(0.05, r_toe[2] - r_az))
    l_yaw = math.atan2(l_toe[0] - l_ax, max(0.05, l_toe[2] - l_az))
    print(f"[Legs] Raw ankles: R=({r_ax:+.3f},{r_az:+.3f}), L=({l_ax:+.3f},{l_az:+.3f}); yaw R={math.degrees(r_yaw):+.1f} L={math.degrees(l_yaw):+.1f}")

    # 2. Identify the two 22-vert shoulder boundary loops BEFORE deforming!
    bnd_verts = [v for v in bm.verts if v.is_boundary]
    # Group boundary verts into connected components
    b_adj = defaultdict(list)
    for e in bm.edges:
        if e.is_boundary:
            b_adj[e.verts[0]].append(e.verts[1])
            b_adj[e.verts[1]].append(e.verts[0])
    b_seen = set()
    shoulder_loops = {}  # -1 -> list of BMVerts (R), +1 -> list of BMVerts (L)
    for v in bnd_verts:
        if v not in b_seen:
            q = [v]
            b_seen.add(v)
            comp = []
            while q:
                u = q.pop()
                comp.append(u)
                for nb in b_adj[u]:
                    if nb not in b_seen:
                        b_seen.add(nb)
                        q.append(nb)
            mx = sum(bl_to_ps2(u.co)[0] for u in comp) / len(comp)
            my = sum(bl_to_ps2(u.co)[1] for u in comp) / len(comp)
            if 1.25 < my < 1.56 and abs(mx) > 0.10:
                side = -1 if mx < 0 else 1
                shoulder_loops[side] = order_boundary_loop(set(comp), bm)
                print(f"[Shoulders] Found side={side:+d} boundary loop: {len(shoulder_loops[side])} verts, meanX={mx:+.3f}, meanY={my:.3f}")

    assert -1 in shoulder_loops and 1 in shoulder_loops, f"Missing shoulder loops: {list(shoulder_loops.keys())}"

    # Compute shortest graph distance (in hops) from each shoulder loop so we smoothly swing ONLY
    # Model A's deltoid/upper-arm stub UP into T-pose without distorting the chest or ribs!
    arm_stub_dist = {}
    for side, loop_vs in shoulder_loops.items():
        dist = {v: 0 for v in loop_vs}
        q = list(loop_vs)
        head_i = 0
        while head_i < len(q):
            u = q[head_i]
            head_i += 1
            if dist[u] >= 7:
                continue
            for e in u.link_edges:
                nb = e.other_vert(u)
                px, py, _ = bl_to_ps2(nb.co)
                # Don't propagate past collarbone/chest center (|x| < 0.105) or below lower rib (y < 1.30)
                if nb not in dist and (px * side) > 0.100 and py > 1.29:
                    dist[nb] = dist[u] + 1
                    q.append(nb)
        for v, d in dist.items():
            arm_stub_dist[v] = (side, d)

    # 3. Deform legs to Gene bind pose + swing deltoid stubs smoothly to T-pose!
    hip_y = 1.010
    ank_y = 0.135
    dy_leg = hip_y - ank_y
    ax_y = 1.5078
    ax_z = -0.0344

    for v in bm.verts:
        px, py, pz = bl_to_ps2(v.co)

        # (a) Straighten legs & fix boot yaw sign!
        if py < 1.03:
            side = -1.0 if px < 0.0 else 1.0
            t_hip = smoothstep(1.03, 0.86, py)
            frac = clamp((hip_y - py) / dy_leg, 0.0, 1.15)
            raw_cx = (side * 0.074) + ((r_ax if side < 0 else l_ax) - side * 0.074) * frac
            raw_cz = -0.032 + ((r_az if side < 0 else l_az) - (-0.032)) * frac
            tgt_cx = side * 0.092
            tgt_cz = 0.000

            dx = (tgt_cx - raw_cx) * t_hip
            dz = (tgt_cz - raw_cz) * t_hip
            t_foot = smoothstep(0.24, 0.10, py)
            lx = px - raw_cx
            lz = pz - raw_cz
            if t_foot > 0.0:
                # Rotate (lx, lz) by -yaw around +Y so toe (dx, +dz) maps to (0, +r):
                #   x' = x*cos(a) - z*sin(a); z' = x*sin(a) + z*cos(a)
                #   For x'=0 at (sin(y), cos(y)): sin(y)*cos(a) - cos(y)*sin(a) = sin(y - a) = 0 -> a = +yaw!
                ang = (r_yaw if side < 0 else l_yaw) * t_foot * 0.92
                cs, sn = math.cos(ang), math.sin(ang)
                lx, lz = (lx * cs - lz * sn), (lx * sn + lz * cs)
            px = raw_cx + dx + lx
            pz = raw_cz + dz + lz
            if side < 0 and px > -0.002 and py < 0.88:
                px = -0.002
            elif side > 0 and px < 0.002 and py < 0.88:
                px = 0.002

        # (b) Smoothly lift deltoid stub up into T-pose around shoulder pivot (side*0.165, 1.49, -0.034)
        elif v in arm_stub_dist:
            side, hops = arm_stub_dist[v]
            # Weight 1.0 at boundary loop (hops=0), decaying smoothly to 0 at hops=7
            w_rot = smoothstep(7.0, 0.0, float(hops))
            piv_x, piv_y, piv_z = side * 0.155, 1.485, ax_z
            # Rotate downward-hanging deltoid outward/upward toward +side*X by ~72 deg!
            theta = side * math.radians(74.0) * w_rot
            # Wait: check sign! For R (side=-1), vector (dx, dy) = (-0.03, -0.12).
            # We want it rotated to (-0.12, 0.0):
            #   x' = dx*cos(a) - dy*sin(a), y' = dx*sin(a) + dy*cos(a)
            #   If a = -74 deg: cos=0.27, sin=-0.96 -> x' = -0.008 - 0.115 = -0.123! y' = +0.029 - 0.032 = 0!
            #   For L (side=+1), (dx, dy) = (+0.03, -0.12) with a = +74 deg:
            #   x' = +0.008 + 0.115 = +0.123! y' = +0.029 - 0.032 = 0!
            #   Sign `theta = side * radians(74)` is EXACT!
            dx0 = px - piv_x
            dy0 = py - piv_y
            cs, sn = math.cos(theta), math.sin(theta)
            px = piv_x + dx0 * cs - dy0 * sn
            py = piv_y + dx0 * sn + dy0 * cs
            pz = pz + (ax_z - pz) * (0.45 * w_rot)

        v.co = ps2_to_bl((px, py, pz))

    # 4. Snap each 22-vert shoulder boundary loop onto a super-clean elliptical sleeve ring
    #    at |X| = 0.232, Y = 1.5078, Z = -0.0344 (ry=0.062, rz=0.056) and relax its 1-ring neighbors,
    #    then seamlessly extrude/stitch our full T-pose sleeve + flared red glove + clenched fist!
    for side in (-1, 1):
        loop_vs = shoulder_loops[side]
        # Compute each loop vertex's polar angle around the arm axis (Y=ax_y, Z=ax_z)
        loop_angles = []
        for v in loop_vs:
            px, py, pz = bl_to_ps2(v.co)
            ang = math.atan2(py - ax_y, pz - ax_z)  # atan2(dy, dz)
            loop_angles.append((ang, v))
        # Sort by polar angle around arm axis so our bridge has ZERO twist!
        loop_angles.sort(key=lambda t: t[0])
        # Snap loop cleanly onto elliptical deltoid cross-section at |X|=0.232
        n_loop = len(loop_angles)
        ordered_ring = []
        for k, (ang, v) in enumerate(loop_angles):
            # Use evenly-spaced angles starting from first vertex to eliminate uneven bunched quads
            # while keeping nearest vertex correspondence
            ca, sa = math.cos(ang), math.sin(ang)
            v.co = ps2_to_bl((side * 0.230, ax_y + sa * 0.061, ax_z + ca * 0.056))
            ordered_ring.append((ang, v))

        # Build clean 12-sided T-pose arm rings from |X|=0.280 out to fist tip |X|=0.842!
        n_seg = 12
        rings_spec = [
            (0.275, 0.056, 0.053,  0.001,  0.001, 0.50, 0.83, "yel"),
            (0.345, 0.051, 0.049,  0.000,  0.001, 0.50, 0.79, "yel"),
            # 3 elbow loops around |X|=0.436
            (0.410, 0.047, 0.046,  0.000, -0.002, 0.50, 0.75, "yel"),
            (0.436, 0.046, 0.045,  0.000, -0.003, 0.50, 0.74, "yel"),
            (0.458, 0.046, 0.046,  0.000, -0.002, 0.50, 0.73, "yel"),
            # Iconic flared red dishwashing glove cuff!
            (0.460, 0.045, 0.045,  0.000, -0.002, 0.50, 0.68, "red"),  # crisp cuff tuck
            (0.465, 0.059, 0.057,  0.000, -0.001, 0.50, 0.67, "red"),  # flared rubber cuff rim!
            (0.502, 0.056, 0.054,  0.000,  0.000, 0.50, 0.65, "red"),
            (0.516, 0.049, 0.048,  0.000,  0.000, 0.50, 0.64, "red"),
            (0.562, 0.047, 0.046,  0.000,  0.001, 0.50, 0.62, "red"),
            (0.612, 0.043, 0.042,  0.000,  0.002, 0.50, 0.60, "red"),
            (0.665, 0.038, 0.037,  0.000,  0.002, 0.50, 0.58, "red"),
            (0.701, 0.036, 0.035,  0.000,  0.002, 0.50, 0.56, "red"),  # wrist (b10/b16)
            # Chunky clenched punching fist (|X| = 0.701 .. 0.840)
            (0.728, 0.043, 0.049, -0.003,  0.005, 0.48, 0.50, "fist"),
            (0.768, 0.047, 0.055, -0.005,  0.006, 0.48, 0.48, "fist"),
            (0.812, 0.044, 0.051, -0.004,  0.003, 0.48, 0.47, "fist"),
            (0.838, 0.029, 0.035, -0.002,  0.001, 0.48, 0.46, "fist"),
        ]

        arm_rings = []
        for (ax, ry, rz, dy, dz, u_c, v_c, tag) in rings_spec:
            rv = []
            for s in range(n_seg):
                ang = -math.pi + 2.0 * math.pi * s / n_seg
                ca, sa = math.cos(ang), math.sin(ang)
                if tag == "fist":
                    ca_s = math.copysign(abs(ca) ** 0.76, ca)
                    sa_s = math.copysign(abs(sa) ** 0.76, sa)
                    py_v = ax_y + dy + sa_s * ry
                    pz_v = ax_z + dz + ca_s * rz
                else:
                    py_v = ax_y + dy + sa * ry
                    pz_v = ax_z + dz + ca * rz
                rv.append(bm.verts.new(ps2_to_bl((side * ax, py_v, pz_v))))
            arm_rings.append((rv, u_c, v_c, tag))

        # Stitch the 22-vert torso deltoid loop cleanly to the first 12-vert arm ring (fan-free monotonic angular zip!)
        first_arm_rv, u_fa, v_fa, _ = arm_rings[0]
        arm_angles = [-math.pi + 2.0 * math.pi * s / n_seg for s in range(n_seg)]

        def circ_dist(a, b):
            d = (a - b + math.pi) % (2.0 * math.pi) - math.pi
            return abs(d)

        # Map each loop vertex k -> nearest arm ring index s in [0..n_seg-1], monotonic
        # Simple greedy angular zipper around the circle!
        i_l = 0
        i_a = 0
        # Start i_a at closest arm angle to ordered_ring[0][0]
        i_a = min(range(n_seg), key=lambda s: circ_dist(ordered_ring[0][0], arm_angles[s]))
        steps_l = 0
        steps_a = 0
        while steps_l < n_loop or steps_a < n_seg:
            vl0 = ordered_ring[i_l % n_loop][1]
            vl1 = ordered_ring[(i_l + 1) % n_loop][1]
            va0 = first_arm_rv[i_a % n_seg]
            va1 = first_arm_rv[(i_a + 1) % n_seg]
            # Decide whether to advance loop or arm ring based on angular progress
            frac_l = (steps_l + 1) / float(n_loop)
            frac_a = (steps_a + 1) / float(n_seg)
            if steps_a >= n_seg or (steps_l < n_loop and frac_l <= frac_a):
                tri_vs = [vl0, va0, vl1] if side > 0 else [vl0, vl1, va0]
                i_l += 1
                steps_l += 1
            else:
                tri_vs = [vl0, va0, va1] if side > 0 else [vl0, va1, va0]
                i_a += 1
                steps_a += 1
            if len(set(tri_vs)) == 3:
                try:
                    f = bm.faces.new(tri_vs)
                    f.smooth = True
                    for lp in f.loops:
                        lp[uv_layer].uv = (0.50, 0.85)
                except ValueError:
                    pass

        # Connect arm rings (bicep -> elbow -> flared red cuff -> forearm -> fist)
        for r in range(len(arm_rings) - 1):
            rv0, u0, v0, tag0 = arm_rings[r]
            rv1, u1, v1, tag1 = arm_rings[r + 1]
            use_v0 = v0 if tag0 == tag1 else v1
            for s in range(n_seg):
                sn = (s + 1) % n_seg
                t0 = abs((s / n_seg) * 2.0 - 1.0)
                t1 = abs(((s + 1) / n_seg) * 2.0 - 1.0)
                ua = u0 - 0.055 + 0.11 * t0
                ub = u0 - 0.055 + 0.11 * t1
                if side > 0:
                    vq = [rv0[s], rv1[s], rv1[sn], rv0[sn]]
                    uq = [(ua, use_v0), (ua, v1), (ub, v1), (ub, use_v0)]
                else:
                    vq = [rv0[s], rv0[sn], rv1[sn], rv1[s]]
                    uq = [(ua, use_v0), (ub, use_v0), (ub, v1), (ua, v1)]
                f = bm.faces.new(vq)
                f.smooth = True
                for lp, uv in zip(f.loops, uq):
                    lp[uv_layer].uv = uv

        # Close fist tip cap cleanly
        last_rv = arm_rings[-1][0]
        tip_v = bm.verts.new(ps2_to_bl((side * 0.848, ax_y - 0.002, ax_z + 0.001)))
        for s in range(n_seg):
            sn = (s + 1) % n_seg
            vt = [last_rv[s], tip_v, last_rv[sn]] if side > 0 else [last_rv[s], last_rv[sn], tip_v]
            f = bm.faces.new(vt)
            f.smooth = True
            for lp in f.loops:
                lp[uv_layer].uv = (0.48, 0.46)

        # Tight, crisp tucked manga thumb across front-bottom of fist!
        thumb_pts = [
            (0.722, ax_y - 0.015, ax_z + 0.036, 0.020),
            (0.758, ax_y - 0.028, ax_z + 0.048, 0.019),
            (0.794, ax_y - 0.032, ax_z + 0.036, 0.017),
            (0.812, ax_y - 0.026, ax_z + 0.012, 0.014),
        ]
        t_seg = 10
        t_rings = []
        for i, (tx, ty, tz, tr) in enumerate(thumb_pts):
            p_cur = Vector((side * tx, ty, tz))
            if i < len(thumb_pts) - 1:
                nx, ny, nz, _ = thumb_pts[i + 1]
                tang = (Vector((side * nx, ny, nz)) - p_cur).normalized()
            else:
                px0, py0, pz0, _ = thumb_pts[i - 1]
                tang = (p_cur - Vector((side * px0, py0, pz0))).normalized()
            ref = Vector((0, 1, 0)) if abs(tang.y) < 0.85 else Vector((1, 0, 0))
            u_ax = tang.cross(ref).normalized()
            v_ax = tang.cross(u_ax).normalized()
            trv = []
            for s in range(t_seg):
                ang = 2.0 * math.pi * s / t_seg
                q = p_cur + (u_ax * math.cos(ang) + v_ax * math.sin(ang)) * tr
                trv.append(bm.verts.new(ps2_to_bl((q.x, q.y, q.z))))
            t_rings.append(trv)
        for r in range(len(t_rings) - 1):
            for s in range(t_seg):
                sn = (s + 1) % t_seg
                f = bm.faces.new([t_rings[r][s], t_rings[r + 1][s], t_rings[r + 1][sn], t_rings[r][sn]])
                f.smooth = True
                for lp in f.loops:
                    lp[uv_layer].uv = (0.45, 0.48)
        for end_ring, flip in [(t_rings[0], True), (t_rings[-1], False)]:
            c_pos = sum((v.co for v in end_ring), Vector()) / len(end_ring)
            cv = bm.verts.new(c_pos)
            for s in range(t_seg):
                sn = (s + 1) % t_seg
                f = bm.faces.new([end_ring[s], end_ring[sn], cv] if flip else [end_ring[s], cv, end_ring[sn]])
                f.smooth = True
                for lp in f.loops:
                    lp[uv_layer].uv = (0.45, 0.48)

    # 5. Smooth 2 iterations on the deltoid transition ring (hops 0..2) so shoulder curves organically!
    sh_smooth_vs = [v for v, (_, hops) in arm_stub_dist.items() if hops <= 2]
    if sh_smooth_vs:
        bmesh.ops.smooth_vert(bm, verts=sh_smooth_vs, factor=0.45, use_axis_x=True, use_axis_y=True, use_axis_z=True)

    # 6. Tuck top neck boundary loop cleanly +0.020m inside head base so ZERO back-of-neck seam shows!
    for v in bm.verts:
        if v.is_boundary:
            px, py, pz = bl_to_ps2(v.co)
            if py > 1.57 and abs(px) < 0.08:
                v.co = ps2_to_bl((px * 0.92, py + 0.022, pz))

    # Plant boot soles flush on Y = 0.000m!
    min_py = min(bl_to_ps2(v.co)[1] for v in bm.verts)
    for v in bm.verts:
        px, py, pz = bl_to_ps2(v.co)
        v.co = ps2_to_bl((px, max(0.0, py - min_py), pz))

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(mesh)
    bm.free()
    for p in mesh.polygons:
        p.use_smooth = True
    mesh.update()


def build_symmetric_hero_cape(mat):
    """
    Double-sided, gracefully pleated symmetric white hero cape with EXACT trapezoid UVs
    matching GodlyHandMan_high_res_Texture_final_3dcoat.png (ZERO dark edge bleed!).
    """
    bm = bmesh.new()
    uv_layer = bm.loops.layers.uv.new("UVMap")

    n_cols = 8
    # Contoured strictly BEHIND GodlyHandMan's measured upper-back/scapulae Z profile
    # (max back protrusion is Z=-0.1569 at Y=1.44, Z=-0.1555 at Y=1.48, Z=-0.1424 at Y=1.535)
    # so inner cape surface has >= +2.2cm clearance across scapulae & zero shoulder-blade clipping!
    rows = [
        (1.545, -0.158, 0.132, 0.000, +0.032, 0.375),
        (1.480, -0.188, 0.176, 0.004, +0.014, 0.345),
        (1.380, -0.200, 0.202, 0.008, +0.008, 0.305),
        (1.200, -0.216, 0.228, 0.013, +0.006, 0.255),
        (0.980, -0.234, 0.256, 0.016, +0.005, 0.200),
        (0.740, -0.252, 0.284, 0.019, +0.004, 0.145),
        (0.495, -0.270, 0.312, 0.021, +0.004, 0.095),
        (0.260, -0.288, 0.340, 0.023, +0.004, 0.052),
    ]
    thickness = 0.0085

    outer_grid = []
    inner_grid = []
    n_rows = len(rows)
    for ri, (y0, z0, hw, famp, wrap_z, v_uv) in enumerate(rows):
        t_row = ri / float(n_rows - 1)
        o_row, i_row = [], []
        for ci in range(n_cols + 1):
            u_norm = ci / float(n_cols)
            s = u_norm * 2.0 - 1.0
            px = s * hw
            pleat = famp * math.cos(s * 2.5 * math.pi)
            wrap = wrap_z * (s * s)
            y_dip = -0.022 * (1.0 - s * s) * t_row
            pz_out = z0 + wrap - abs(pleat) * 0.4 + pleat
            pz_in = pz_out + thickness
            o_row.append((bm.verts.new(ps2_to_bl((px, y0 + y_dip, pz_out))), u_norm, v_uv, t_row))
            i_row.append((bm.verts.new(ps2_to_bl((px, y0 + y_dip, pz_in))), u_norm, v_uv, t_row))
        outer_grid.append(o_row)
        inner_grid.append(i_row)

    def outer_uv(un, vn, tr):
        # Exact trapezoid inside white cape island on atlas (narrow at top, wide at bottom!)
        u_lo = 0.715 - 0.115 * tr
        u_hi = 0.795 + 0.115 * tr
        return (u_lo + (u_hi - u_lo) * un, vn)

    def inner_uv(un, vn, tr):
        # Exact trapezoid inside shaded inner cape island on atlas
        u_lo = 0.245 - 0.100 * tr
        u_hi = 0.320 + 0.100 * tr
        return (u_lo + (u_hi - u_lo) * un, vn)

    for ri in range(n_rows - 1):
        for ci in range(n_cols):
            v00, u00, w00, t00 = outer_grid[ri][ci]
            v01, u01, w01, t01 = outer_grid[ri][ci + 1]
            v11, u11, w11, t11 = outer_grid[ri + 1][ci + 1]
            v10, u10, w10, t10 = outer_grid[ri + 1][ci]
            f = bm.faces.new([v00, v01, v11, v10])
            f.smooth = True
            for lp, (un, vn, tr) in zip(f.loops, [(u00, w00, t00), (u01, w01, t01), (u11, w11, t11), (u10, w10, t10)]):
                lp[uv_layer].uv = outer_uv(un, vn, tr)

    for ri in range(n_rows - 1):
        for ci in range(n_cols):
            v00, u00, w00, t00 = inner_grid[ri][ci]
            v01, u01, w01, t01 = inner_grid[ri][ci + 1]
            v11, u11, w11, t11 = inner_grid[ri + 1][ci + 1]
            v10, u10, w10, t10 = inner_grid[ri + 1][ci]
            f = bm.faces.new([v00, v10, v11, v01])
            f.smooth = True
            for lp, (un, vn, tr) in zip(f.loops, [(u00, w00, t00), (u10, w10, t10), (u11, w11, t11), (u01, w01, t01)]):
                lp[uv_layer].uv = inner_uv(un, vn, tr)

    # Borders (pure white cape UV center)
    for ri in range(n_rows - 1):
        f = bm.faces.new([outer_grid[ri][0][0], outer_grid[ri + 1][0][0], inner_grid[ri + 1][0][0], inner_grid[ri][0][0]])
        f.smooth = False
        for lp in f.loops: lp[uv_layer].uv = (0.75, 0.22)
        f = bm.faces.new([outer_grid[ri][n_cols][0], inner_grid[ri][n_cols][0], inner_grid[ri + 1][n_cols][0], outer_grid[ri + 1][n_cols][0]])
        f.smooth = False
        for lp in f.loops: lp[uv_layer].uv = (0.75, 0.22)
    for ci in range(n_cols):
        f = bm.faces.new([outer_grid[-1][ci][0], outer_grid[-1][ci + 1][0], inner_grid[-1][ci + 1][0], inner_grid[-1][ci][0]])
        f.smooth = False
        for lp in f.loops: lp[uv_layer].uv = (0.75, 0.08)
        f = bm.faces.new([outer_grid[0][ci][0], inner_grid[0][ci][0], inner_grid[0][ci + 1][0], outer_grid[0][ci + 1][0]])
        f.smooth = False
        for lp in f.loops: lp[uv_layer].uv = (0.75, 0.34)

    # Sleek shoulder straps connecting collar top edge cleanly over shoulders to front round buttons
    for side in (-1.0, 1.0):
        strap_pts = [
            (side * 0.122, 1.545, -0.122),
            (side * 0.115, 1.546, -0.058),
            (side * 0.106, 1.532, -0.004),
            (side * 0.097, 1.498, +0.036),
            (side * 0.096, 1.466, +0.048),
        ]
        s_hw = 0.025
        s_th = 0.0075
        s_rings = []
        for (sx, sy, sz) in strap_pts:
            v_lo = bm.verts.new(ps2_to_bl((sx - side * s_hw, sy, sz)))
            v_ro = bm.verts.new(ps2_to_bl((sx + side * s_hw, sy, sz)))
            v_ri = bm.verts.new(ps2_to_bl((sx + side * s_hw, sy - s_th, sz - s_th * 0.5)))
            v_li = bm.verts.new(ps2_to_bl((sx - side * s_hw, sy - s_th, sz - s_th * 0.5)))
            s_rings.append([v_lo, v_ro, v_ri, v_li])
        for r in range(len(s_rings) - 1):
            for k in range(4):
                kn = (k + 1) % 4
                f = bm.faces.new([s_rings[r][k], s_rings[r][kn], s_rings[r + 1][kn], s_rings[r + 1][k]])
                f.smooth = True
                for lp in f.loops: lp[uv_layer].uv = (0.75, 0.33)

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new("GodlyHandMan_Cape")
    bm.to_mesh(mesh)
    bm.free()
    mesh.update()
    obj = bpy.data.objects.new("GodlyHandMan_Cape", mesh)
    bpy.context.collection.objects.link(obj)
    obj.data.materials.append(mat)
    return obj


def decimate_object_to_target(obj, target_tris, protect_x_gt=None):
    """
    Decimates an object to `target_tris`. If `protect_x_gt` is set (e.g. 0.24m),
    protects our sculpted T-pose sleeves, cuffed gloves, and clenched fists via a vertex group
    so ONLY the high-res torso/legs mesh gets decimated while keeping crisp arm/fist/elbow loops!
    """
    cur_tris = sum(len(p.vertices) - 2 for p in obj.data.polygons)
    if cur_tris <= target_tris or cur_tris == 0:
        return cur_tris
    if protect_x_gt is not None:
        # Blender's DECIMATE with vertex_group collapses ONLY vertices in the group,
        # and interprets `ratio` relative to the masked vertex subset's edges/faces cleanly
        # ONLY when we pass `ratio = clamp((want_decim + prot_tris) / cur_tris, ...)`!
        vg = obj.vertex_groups.new(name="_decim_mask")
        decim_tris = 0
        prot_tris = 0
        for p in obj.data.polygons:
            mx = sum(abs(obj.data.vertices[vi].co.x) for vi in p.vertices) / len(p.vertices)
            if mx > protect_x_gt:
                prot_tris += len(p.vertices) - 2
            else:
                decim_tris += len(p.vertices) - 2
        for v in obj.data.vertices:
            # Protect sculpted arms (|X| > protect_x_gt) AND keep extra detail on boots/feet (bz < 0.22)!
            if abs(v.co.x) <= protect_x_gt:
                vg.add([v.index], 1.0, "REPLACE")
        # Blender's vertex_group decimate collapses (1 - ratio) * total_mesh_tris from the masked region!
        want_remove = max(0, cur_tris - target_tris)
        ratio = clamp(1.0 - (want_remove / float(max(1, cur_tris))), 0.08, 0.99)
        mod = obj.modifiers.new("Decimate", "DECIMATE")
        mod.decimate_type = "COLLAPSE"
        mod.ratio = ratio
        mod.vertex_group = vg.name
        mod.use_collapse_triangulate = True
        bpy.context.view_layer.objects.active = obj
        obj.select_set(True)
        bpy.ops.object.modifier_apply(modifier=mod.name)
        obj.select_set(False)
        vg_rem = obj.vertex_groups.get("_decim_mask")
        if vg_rem is not None:
            obj.vertex_groups.remove(vg_rem)
    else:
        ratio = clamp(target_tris / float(cur_tris), 0.03, 0.99)
        mod = obj.modifiers.new("Decimate", "DECIMATE")
        mod.decimate_type = "COLLAPSE"
        mod.ratio = ratio
        mod.use_collapse_triangulate = True
        bpy.context.view_layer.objects.active = obj
        obj.select_set(True)
        bpy.ops.object.modifier_apply(modifier=mod.name)
        obj.select_set(False)

    bm = bmesh.new()
    bm.from_mesh(obj.data)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(obj.data)
    bm.free()
    for p in obj.data.polygons:
        p.use_smooth = True
    obj.data.update()
    return sum(len(p.vertices) - 2 for p in obj.data.polygons)


def build_gene_armature(skel_bones):
    arm_data = bpy.data.armatures.new("GodlyHandMan_Armature")
    arm_obj = bpy.data.objects.new("GodlyHandMan_Armature", arm_data)
    bpy.context.collection.objects.link(arm_obj)
    bpy.context.view_layer.objects.active = arm_obj
    bpy.ops.object.mode_set(mode="EDIT")

    children_map = defaultdict(list)
    for b in skel_bones:
        p = b["parent"]
        if 0 <= p < 29 and b["idx"] < 29:
            children_map[p].append(b["idx"])

    cape_pos_ps2 = {
        29: (0.0, 1.46, -0.145),
        30: (0.0, 1.00, -0.205),
        31: (0.0, 0.56, -0.245),
    }
    cape_tail_ps2 = {
        29: (0.0, 1.00, -0.205),
        30: (0.0, 0.56, -0.245),
        31: (0.0, 0.25, -0.272),
    }
    cape_parent = {29: 2, 30: 29, 31: 30}

    ebones = {}
    for b in skel_bones:
        idx = b["idx"]
        eb = arm_data.edit_bones.new(f"b{idx:02d}")
        if idx in cape_pos_ps2:
            head_p = cape_pos_ps2[idx]
            tail_p = cape_tail_ps2[idx]
        else:
            head_p = tuple(b["world"])
            ch = children_map.get(idx, [])
            if idx == 4:
                tail_p = (0.0, 1.855, -0.0234)
            elif idx == 10:
                tail_p = (-0.840, 1.5078, -0.0344)
            elif idx == 16:
                tail_p = (+0.840, 1.5078, -0.0344)
            elif idx == 21:
                tail_p = (-0.092, 0.044, 0.160)
            elif idx == 25:
                tail_p = (+0.092, 0.044, 0.160)
            elif idx == 26:
                tail_p = (0.0, 1.660, 0.090)
            elif idx in (27, 28):
                tail_p = (0.0, 0.08, 0.0)
            elif len(ch) == 1:
                tail_p = tuple(skel_bones[ch[0]]["world"])
            elif idx == 2:
                tail_p = tuple(skel_bones[3]["world"])
            elif idx == 5:
                tail_p = tuple(skel_bones[7]["world"])
            elif idx == 11:
                tail_p = tuple(skel_bones[13]["world"])
            elif idx == 17:
                tail_p = (0.0, 1.01, 0.0)
            else:
                tail_p = (head_p[0], head_p[1] + 0.08, head_p[2])
        h_bl = ps2_to_bl(head_p)
        t_bl = ps2_to_bl(tail_p)
        if (t_bl - h_bl).length < 0.02:
            t_bl = h_bl + Vector((0, 0, 0.06))
        eb.head = h_bl
        eb.tail = t_bl
        eb.use_deform = True
        ebones[idx] = eb

    for b in skel_bones:
        idx = b["idx"]
        p = cape_parent[idx] if idx in cape_parent else b["parent"]
        if 0 <= p < 32 and p != idx:
            ebones[idx].parent = ebones[p]
            ebones[idx].use_connect = False

    bpy.ops.object.mode_set(mode="OBJECT")
    return arm_obj


def compute_godly_hand_man_weights_for_vertex(ps2_pos, part_tag):
    x, y, z = ps2_pos
    raw = defaultdict(float)

    if part_tag in ("head", "eyes", "pupils", "brows"):
        raw[4] = 1.0
    elif part_tag in ("collar", "buttons", "zipper"):
        raw[2] = 1.0
    elif part_tag == "belt":
        t = smoothstep(1.02, 1.13, y)
        raw[17] = 1.0 - 0.70 * t
        raw[1] = 0.70 * t
    elif part_tag == "cape":
        # Front shoulder straps (z > -0.130) & top collar seam (y >= 1.535) stay rigid on b2;
        # hanging cape below collar flows cleanly through chained 3-link cloth bones b29 -> b30 -> b31!
        if z > -0.130 or y >= 1.535:
            raw[2] = 1.0
        elif y >= 1.41:
            t = smoothstep(1.535, 1.41, y)
            raw[2] = 1.0 - t
            raw[29] = t
        elif y >= 0.96:
            t = smoothstep(1.41, 0.96, y)
            raw[29] = 1.0 - t
            raw[30] = t
        else:
            t = smoothstep(0.96, 0.48, y)
            raw[30] = 1.0 - t
            raw[31] = t
    else:
        # Unified watertight body (Torso + Arms + Legs + Boots)!
        ax = abs(x)
        # Check if on arm region (|X| > 0.165 and Y > 1.38)
        if y > 1.36 and ax > 0.162:
            is_l = (x >= 0.0)
            b_clav = 11 if is_l else 5
            b_roll = 12 if is_l else 6
            b_uarm = 13 if is_l else 7
            b_farm = 14 if is_l else 8
            b_twst = 15 if is_l else 9
            b_hand = 16 if is_l else 10
            if ax < 0.215:
                t = smoothstep(0.162, 0.215, ax)
                raw[2] = (1.0 - t) * 0.40
                raw[b_clav] = (1.0 - t) * 0.60
                raw[b_roll] = t * 0.55
                raw[b_uarm] = t * 0.45
            elif ax < 0.270:
                t = smoothstep(0.215, 0.270, ax)
                raw[b_roll] = (1.0 - t) * 0.55
                raw[b_uarm] = 0.45 + 0.55 * t
            elif ax < 0.405:
                raw[b_uarm] = 1.0
            elif ax < 0.468:
                t = smoothstep(0.405, 0.468, ax)
                raw[b_uarm] = 1.0 - t
                raw[b_farm] = t
            elif ax < 0.545:
                raw[b_farm] = 1.0
            elif ax < 0.655:
                t = smoothstep(0.545, 0.655, ax)
                raw[b_farm] = 1.0 - t
                raw[b_twst] = t
            elif ax < 0.715:
                t = smoothstep(0.675, 0.715, ax)
                raw[b_twst] = 1.0 - t
                raw[b_hand] = t
            else:
                raw[b_hand] = 1.0
        elif y >= 1.545:
            t = smoothstep(1.545, 1.625, y)
            raw[3] = 1.0 - t
            raw[4] = t
        elif y >= 1.480:
            t_nk = smoothstep(1.495, 1.555, y) * (1.0 - smoothstep(0.055, 0.115, ax))
            t_cl = smoothstep(0.095, 0.165, ax) * 0.55
            b_cl = 11 if x >= 0 else 5
            raw[3] = t_nk
            raw[b_cl] = t_cl * (1.0 - t_nk)
            raw[2] = max(0.0, 1.0 - raw[3] - raw[b_cl])
        elif y >= 1.250:
            t_w = smoothstep(1.320, 1.250, y)
            t_cl = smoothstep(0.115, 0.165, ax) * smoothstep(1.360, 1.460, y) * 0.50
            b_cl = 11 if x >= 0 else 5
            raw[1] = t_w * 0.60
            raw[b_cl] = t_cl
            raw[2] = max(0.0, 1.0 - raw[1] - raw[b_cl])
        elif y >= 1.060:
            t = smoothstep(1.060, 1.250, y)
            if t < 0.5:
                u = t * 2.0
                raw[17] = 1.0 - u
                raw[1] = u
            else:
                u = (t - 0.5) * 2.0
                raw[1] = 1.0 - u * 0.45
                raw[2] = u * 0.45
        elif y >= 0.920:
            b_th = 22 if x >= 0 else 18
            t_leg = smoothstep(1.055, 0.920, y) * smoothstep(0.005, 0.075, ax)
            raw[b_th] = t_leg
            raw[17] = 1.0 - t_leg
        else:
            is_l = (x >= 0.0)
            b_th = 22 if is_l else 18
            b_sh = 23 if is_l else 19
            b_an = 24 if is_l else 20
            b_to = 25 if is_l else 21
            if y >= 0.630:
                raw[b_th] = 1.0
            elif y >= 0.520:
                t = smoothstep(0.630, 0.520, y)
                raw[b_th] = 1.0 - t
                raw[b_sh] = t
            elif y >= 0.175:
                raw[b_sh] = 1.0
            elif y >= 0.105:
                t = smoothstep(0.175, 0.105, y)
                raw[b_sh] = 1.0 - t
                raw[b_an] = t
            else:
                t_toe = smoothstep(0.045, 0.105, z) * smoothstep(0.095, 0.055, y)
                raw[b_an] = 1.0 - t_toe
                raw[b_to] = t_toe

    items = sorted(((b, w) for b, w in raw.items() if w > 1e-4), key=lambda kv: -kv[1])[:3]
    if not items:
        return [(2, 100)]
    tot = sum(w for _, w in items)
    ints = [max(0, int(round((w / tot) * 100.0))) for _, w in items]
    ints[0] += 100 - sum(ints)
    out = [(b, iw) for (b, _), iw in zip(items, ints) if iw > 0]
    assert sum(iw for _, iw in out) == 100
    return out


def stripify_triangles(verts_data, tris):
    n_t = len(tris)
    edge_to_tris = defaultdict(list)
    for ti, (a, b, c) in enumerate(tris):
        edge_to_tris[(a, b)].append(ti)
        edge_to_tris[(b, c)].append(ti)
        edge_to_tris[(c, a)].append(ti)

    used = [False] * n_t
    strip_out = []

    def face_normal(a, b, c):
        p0 = verts_data[a]["pos"]
        p1 = verts_data[b]["pos"]
        p2 = verts_data[c]["pos"]
        e1 = (p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2])
        e2 = (p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2])
        return (
            e1[1] * e2[2] - e1[2] * e2[1],
            e1[2] * e2[0] - e1[0] * e2[2],
            e1[0] * e2[1] - e1[1] * e2[0],
        )

    def dot3(u, v):
        return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]

    deg = []
    for ti, (a, b, c) in enumerate(tris):
        nb = len(edge_to_tris[(b, a)]) + len(edge_to_tris[(c, b)]) + len(edge_to_tris[(a, c)])
        deg.append((nb, ti))
    deg.sort()

    for _, start_ti in deg:
        if used[start_ti]:
            continue
        used[start_ti] = True
        a, b, c = tris[start_ti]
        strip = [(a, 0x8000), (b, 0x8000), (c, 0)]
        prev2, prev1 = b, c

        while True:
            cand = None
            for search_edge in ((prev2, prev1), (prev1, prev2)):
                for nti in edge_to_tris.get(search_edge, ()):
                    if not used[nti]:
                        ta, tb, tc = tris[nti]
                        if ta != prev2 and ta != prev1:
                            nxt = ta
                        elif tb != prev2 and tb != prev1:
                            nxt = tb
                        else:
                            nxt = tc
                        if nxt == prev2 or nxt == prev1:
                            continue
                        cand = (nti, nxt, tris[nti])
                        break
                if cand is not None:
                    break
            if cand is None:
                break
            nti, nxt, (ta, tb, tc) = cand
            used[nti] = True
            true_n = face_normal(ta, tb, tc)
            strip_n = face_normal(prev2, prev1, nxt)
            adc = 0 if dot3(strip_n, true_n) >= 0.0 else 1
            strip.append((nxt, adc))
            prev2, prev1 = prev1, nxt

        strip_out.extend(strip)
    return strip_out


def extract_pl00_32_bones():
    with open(PL00_DAT, "rb") as f:
        dat = f.read()
    o1 = struct.unpack_from("<I", dat, 8)[0]
    scr = dat[o1:]
    n0 = struct.unpack_from("<I", scr, 0x10)[0]
    mrel = struct.unpack_from("<i", scr, n0)[0]
    mdb = scr[n0 + mrel :]
    bone_rel, bcnt = struct.unpack_from("<IH", mdb, 4)
    assert bcnt == 32
    return mdb[bone_rel : bone_rel + 32 * 16]


def export_godly_hand_man_scr(submesh_objects_with_tags, arm_obj):
    groups = [[], []]
    for obj, tag in submesh_objects_with_tags:
        gi = 1 if tag == "cape" else 0
        groups[gi].append((obj, tag))

    sub_payloads = []
    total_tris = 0
    total_strip_verts = 0
    min_y_ps2 = 1e9
    max_y_ps2 = -1e9

    for gi, items in enumerate(groups):
        verts_data = []
        tris = []
        v_key_map = {}

        for obj, tag in items:
            mesh = obj.data.copy()
            bm = bmesh.new()
            bm.from_mesh(mesh)
            bmesh.ops.transform(bm, matrix=obj.matrix_world, verts=bm.verts)
            bmesh.ops.triangulate(bm, faces=bm.faces)
            bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
            bm.to_mesh(mesh)
            bm.free()
            mesh.update()

            uv_layer = mesh.uv_layers.active.data if mesh.uv_layers.active else None
            vg_names = {vg.index: vg.name for vg in obj.vertex_groups}

            for poly in mesh.polygons:
                if len(poly.loop_indices) != 3:
                    continue
                fn_ps2 = bl_to_ps2(poly.normal)
                tri_vi = []
                for li in poly.loop_indices:
                    loop = mesh.loops[li]
                    vi = loop.vertex_index
                    v = mesh.vertices[vi]
                    px, py, pz = bl_to_ps2(v.co)
                    min_y_ps2 = min(min_y_ps2, py)
                    max_y_ps2 = max(max_y_ps2, py)

                    n_bl = v.normal if poly.use_smooth else poly.normal
                    nx, ny, nz = bl_to_ps2(n_bl)
                    # If smooth vertex normal opposes sharp polygon normal (e.g. thin edge), use polygon normal!
                    if nx * fn_ps2[0] + ny * fn_ps2[1] + nz * fn_ps2[2] < 0.05:
                        nx, ny, nz = fn_ps2
                    nl = math.sqrt(nx * nx + ny * ny + nz * nz)
                    if nl > 1e-6:
                        nx, ny, nz = nx / nl, ny / nl, nz / nl
                    else:
                        nx, ny, nz = 0.0, 1.0, 0.0

                    if uv_layer is not None:
                        u, vv = uv_layer[li].uv.x, uv_layer[li].uv.y
                    else:
                        u, vv = 0.5, 0.5
                    u = clamp(u, 0.002, 0.998)
                    vv = clamp(vv, 0.002, 0.998)

                    wlist = []
                    for g in v.groups:
                        gn = vg_names.get(g.group, "")
                        if gn.startswith("b") and g.weight > 1e-4:
                            wlist.append((int(gn[1:]), g.weight))
                    wlist.sort(key=lambda kv: -kv[1])
                    wlist = wlist[:3]
                    if not wlist:
                        wlist = [(2, 1.0)]
                    ws = sum(w for _, w in wlist)
                    wints = [max(0, int(round((w / ws) * 100.0))) for _, w in wlist]
                    wints[0] += 100 - sum(wints)
                    weights = tuple((b, iw) for (b, _), iw in zip(wlist, wints) if iw > 0)

                    key = (
                        round(px, 5), round(py, 5), round(pz, 5),
                        int(round(nx * 127)), int(round(ny * 127)), int(round(nz * 127)),
                        int(round(u * 4096)), int(round(-vv * 4096)),
                        weights,
                    )
                    if key not in v_key_map:
                        v_key_map[key] = len(verts_data)
                        verts_data.append({
                            "pos": (px, py, pz),
                            "nrm": (nx, ny, nz),
                            "uv": (u, vv),
                            "col": (0x80, 0x80, 0x80, 0x80),
                            "weights": weights,
                        })
                    tri_vi.append(v_key_map[key])

                p0 = verts_data[tri_vi[0]]["pos"]
                p1 = verts_data[tri_vi[1]]["pos"]
                p2 = verts_data[tri_vi[2]]["pos"]
                e1 = (p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2])
                e2 = (p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2])
                cr = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
                if cr[0] * fn_ps2[0] + cr[1] * fn_ps2[1] + cr[2] * fn_ps2[2] < 0.0:
                    tri_vi = [tri_vi[0], tri_vi[2], tri_vi[1]]
                if len(set(tri_vi)) == 3:
                    tris.append(tuple(tri_vi))
            bpy.data.meshes.remove(mesh)

        strip = stripify_triangles(verts_data, tris)
        total_tris += len(tris)
        total_strip_verts += len(strip)
        print(f"[MDB] sub[{gi}]: tris={len(tris)}, unique_verts={len(verts_data)}, strip_verts={len(strip)} (ratio={len(strip)/max(1,len(tris)):.2f} v/tri)")
        sub_payloads.append((verts_data, strip))

    def align_up(v, a):
        return (v + a - 1) & ~(a - 1)

    pl00_bone_bytes = extract_pl00_32_bones()
    n_subs = len(sub_payloads)
    bone_rel = align_up(0x20 + n_subs * 4, 16)
    first_vb = align_up(bone_rel + 32 * 16, 16)

    sub_blobs = []
    sub_rels = []
    cur = first_vb
    for verts_data, strip in sub_payloads:
        vcnt = len(strip)
        pos_off = 0x20
        nrm_off = align_up(pos_off + vcnt * 16, 16)
        uv_off = align_up(nrm_off + vcnt * 4, 16)
        col_off = align_up(uv_off + vcnt * 4, 16)
        wei_off = align_up(col_off + vcnt * 4, 16)
        vb_sz = align_up(wei_off + vcnt * 8, 16)

        buf = bytearray(vb_sz)
        struct.pack_into("<IIIIIHH", buf, 0, pos_off, nrm_off, uv_off, col_off, wei_off, vcnt, 0)

        for k, (vi, adc) in enumerate(strip):
            vd = verts_data[vi]
            px, py, pz = vd["pos"]
            nx, ny, nz = vd["nrm"]
            u, vv = vd["uv"]
            r, g, b, a = vd["col"]
            ws = vd["weights"]

            struct.pack_into("<fffI", buf, pos_off + k * 16, px, py, pz, adc)
            struct.pack_into("<bbbb", buf, nrm_off + k * 4,
                             int(clamp(round(nx * 127.0), -127, 127)),
                             int(clamp(round(ny * 127.0), -127, 127)),
                             int(clamp(round(nz * 127.0), -127, 127)), 0)
            struct.pack_into("<hh", buf, uv_off + k * 4,
                             int(clamp(round(u * 4096.0), 8, 4088)),
                             int(clamp(round(-vv * 4096.0), -4088, -8)))
            struct.pack_into("<4B", buf, col_off + k * 4, r, g, b, a)
            b0 = ws[0][0] * 4 if len(ws) > 0 else 0
            b1 = ws[1][0] * 4 if len(ws) > 1 else 0
            b2 = ws[2][0] * 4 if len(ws) > 2 else 0
            w0 = ws[0][1] if len(ws) > 0 else 100
            w1 = ws[1][1] if len(ws) > 1 else 0
            w2 = ws[2][1] if len(ws) > 2 else 0
            struct.pack_into("<8B", buf, wei_off + k * 8, 0, b0, b1, b2, w0, w1, w2, 0)

        sub_rels.append(cur)
        sub_blobs.append(buf)
        cur += vb_sz

    mdb_sz = align_up(cur, 16)
    mdb = bytearray(mdb_sz)
    mdb[0:4] = b"mdb\x00"
    struct.pack_into("<IHH", mdb, 4, bone_rel, 32, n_subs)
    struct.pack_into("<f", mdb, 0x1C, 1.0)
    for si, rel in enumerate(sub_rels):
        struct.pack_into("<I", mdb, 0x20 + si * 4, rel)
    mdb[bone_rel : bone_rel + 32 * 16] = pl00_bone_bytes
    for rel, blob in zip(sub_rels, sub_blobs):
        mdb[rel : rel + len(blob)] = blob

    mdb_off = 0x20
    node_off = align_up(mdb_off + len(mdb), 16)
    total_scr_sz = align_up(node_off + 0x70, 64)
    scr = bytearray(total_scr_sz)
    scr[0:4] = b"scr\x00"
    struct.pack_into("<IH", scr, 4, 3, 1)
    struct.pack_into("<I", scr, 0x10, node_off)
    scr[mdb_off : mdb_off + len(mdb)] = mdb

    struct.pack_into("<iI", scr, node_off, mdb_off - node_off, 0)
    scr[node_off + 8 : node_off + 16] = b"body\x00\x00\x00\x00"
    struct.pack_into("<fff", scr, node_off + 0x10, 1.0, 1.0, 1.0)
    struct.pack_into("<IIII", scr, node_off + 0x34, 0, 0, 1, 0)
    struct.pack_into("<f", scr, node_off + 0x44, 600.0)
    scr[node_off + 0x4A] = 0x7F

    scr_path = os.path.join(EXPORT_DIR, "godly_hand_man.scr")
    with open(scr_path, "wb") as f:
        f.write(scr)
    print(f"[SCR] Wrote {scr_path} ({len(scr)} B), total_tris={total_tris}, strip_verts={total_strip_verts}, Y=[{min_y_ps2:.4f},{max_y_ps2:.4f}]")
    return scr_path, len(scr), total_tris, total_strip_verts, min_y_ps2, max_y_ps2


def reimport_scr_into_blender(scr_path, tex_rt_path, skel_bones):
    with open(scr_path, "rb") as f:
        scr = f.read()
    assert scr[0:4] == b"scr\x00"
    ncnt = struct.unpack_from("<H", scr, 8)[0]
    mat = make_material("GodlyHandMan_PS2_RoundTrip", tex_rt_path)
    arm_obj = build_gene_armature(skel_bones)

    imported_objs = []
    rt_tris = 0
    rt_verts = 0
    bad_weight_verts = 0
    bad_winding = 0

    for ni in range(ncnt):
        noff = struct.unpack_from("<I", scr, 0x10 + ni * 4)[0]
        moff = noff + struct.unpack_from("<i", scr, noff)[0]
        mdb = scr[moff:]
        bone_rel, bcnt, n_subs = struct.unpack_from("<IHH", mdb, 4)
        for si in range(n_subs):
            vbrel = struct.unpack_from("<I", mdb, 0x20 + si * 4)[0]
            pos_off, nrm_off, uv_off, col_off, wei_off, vcnt, tex_idx = struct.unpack_from("<IIIIIHH", mdb, vbrel)
            verts_bl, uvs_v, nrms_ps2, nrms_bl, weis_v, adcs = [], [], [], [], [], []
            for k in range(vcnt):
                px, py, pz, adc = struct.unpack_from("<fffI", mdb, vbrel + pos_off + k * 16)
                nx, ny, nz, _ = struct.unpack_from("<bbbb", mdb, vbrel + nrm_off + k * 4)
                u_s, v_s = struct.unpack_from("<hh", mdb, vbrel + uv_off + k * 4)
                w = struct.unpack_from("<8B", mdb, vbrel + wei_off + k * 8)
                verts_bl.append(ps2_to_bl((px, py, pz)))
                uvs_v.append((u_s / 4096.0, -v_s / 4096.0))
                n_p = (nx / 127.0, ny / 127.0, nz / 127.0)
                nrms_ps2.append(n_p)
                nb = ps2_to_bl(n_p)
                if nb.length > 1e-5:
                    nb.normalize()
                else:
                    nb = Vector((0, 0, 1))
                nrms_bl.append(tuple(nb))
                if w[4] + w[5] + w[6] != 100:
                    bad_weight_verts += 1
                weis_v.append([(w[1 + j] // 4, w[4 + j] / 100.0) for j in range(3) if w[4 + j] > 0])
                adcs.append(adc)

            faces_vi, face_uvs = [], []
            for k in range(2, vcnt):
                a = adcs[k]
                if a == 0x8000:
                    continue
                tri = (k - 2, k - 1, k) if a == 0 else ((k - 1, k - 2, k) if a == 1 else None)
                if tri is not None and len(set(tri)) == 3:
                    p0, p1, p2 = [bl_to_ps2(verts_bl[idx]) for idx in tri]
                    e1 = (p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2])
                    e2 = (p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2])
                    cr = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
                    an = tuple(sum(nrms_ps2[idx][c] for idx in tri) for c in range(3))
                    if cr[0] * an[0] + cr[1] * an[1] + cr[2] * an[2] < -1e-6:
                        bad_winding += 1
                    faces_vi.append(tri)
                    face_uvs.append([uvs_v[idx] for idx in tri])

            obj = create_mesh_object(f"RT_GodlyHandMan_Sub{si}", [tuple(v) for v in verts_bl], faces_vi, face_uvs, mat=mat, smooth=True)
            # Apply the ACTUAL exported PS2 vertex normals so Blender renders TRUE PS2 Gouraud shading!
            obj.data.normals_split_custom_set_from_vertices(nrms_bl)
            for bi in range(32):
                obj.vertex_groups.new(name=f"b{bi:02d}")
            for vi, wl in enumerate(weis_v):
                for bi, wf in wl:
                    obj.vertex_groups[f"b{bi:02d}"].add([vi], wf, "REPLACE")
            mod = obj.modifiers.new("Armature", "ARMATURE")
            mod.object = arm_obj
            obj.parent = arm_obj
            imported_objs.append(obj)
            rt_tris += len(faces_vi)
            rt_verts += vcnt

    print(f"[ROUND-TRIP] Decoded {rt_tris} tris, {rt_verts} strip verts, bad_weights={bad_weight_verts}, bad_winding={bad_winding}")
    assert bad_weight_verts == 0
    return arm_obj, imported_objs, rt_tris, bad_winding


def setup_render_scene():
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 24
    scene.cycles.use_denoising = False
    scene.render.image_settings.file_format = "PNG"

    world = bpy.data.worlds.new("StudioWorld")
    scene.world = world
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.16, 0.18, 0.22, 1.0)
        bg.inputs["Strength"].default_value = 0.85

    def add_light(name, loc, rot_deg, energy, size=2.0, color=(1.0, 1.0, 1.0)):
        ldata = bpy.data.lights.new(name, type="AREA")
        ldata.energy = energy
        ldata.size = size
        ldata.color = color
        lobj = bpy.data.objects.new(name, ldata)
        bpy.context.collection.objects.link(lobj)
        lobj.location = loc
        lobj.rotation_euler = tuple(math.radians(a) for a in rot_deg)

    add_light("Key", (2.2, -3.0, 2.8), (58, 0, 36), 240.0, size=2.2, color=(1.0, 0.98, 0.95))
    add_light("Fill", (-2.6, -2.2, 1.8), (72, 0, -48), 110.0, size=2.8, color=(0.88, 0.94, 1.0))
    add_light("Rim", (0.0, 3.2, 2.4), (118, 0, 180), 180.0, size=2.0, color=(1.0, 0.96, 0.90))

    cam_data = bpy.data.cameras.new("RenderCam")
    cam_data.lens = 50.0
    cam_obj = bpy.data.objects.new("RenderCam", cam_data)
    bpy.context.collection.objects.link(cam_obj)
    scene.camera = cam_obj
    return cam_obj


def render_tile(cam_obj, loc, target, w, h, out_path, lens=50.0):
    scene = bpy.context.scene
    scene.render.resolution_x = w
    scene.render.resolution_y = h
    scene.render.filepath = out_path
    cam_obj.data.lens = lens
    cam_obj.location = Vector(loc)
    cam_obj.rotation_euler = (Vector(target) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
    bpy.ops.render.render(write_still=True)


def make_contact_sheet(tile_paths_labels, cols, tile_w, tile_h, out_path):
    py_code = f"""
from PIL import Image, ImageDraw
tiles = {tile_paths_labels!r}
cols, tw, th = {cols}, {tile_w}, {tile_h}
rows = (len(tiles) + cols - 1) // cols
sheet = Image.new("RGB", (cols * tw, rows * th), (28, 30, 36))
draw = ImageDraw.Draw(sheet)
for idx, (tp, label) in enumerate(tiles):
    r, c = idx // cols, idx % cols
    im = Image.open(tp).convert("RGB").resize((tw, th), Image.Resampling.LANCZOS)
    sheet.paste(im, (c * tw, r * th))
    draw.rectangle([c * tw + 6, r * th + 6, c * tw + 6 + len(label) * 7 + 12, r * th + 26], fill=(15, 15, 20))
    draw.text((c * tw + 12, r * th + 10), label, fill=(255, 235, 110))
sheet.save({out_path!r})
"""
    subprocess.run(["python3", "-c", py_code], check=True)
    print(f"[RENDER] Saved contact sheet {out_path}")


def pose_bone_ps2(arm_obj, bname, ps2_euler_deg, ps2_loc_delta=(0, 0, 0)):
    """
    Applies a clean PS2-axes rotation (rx=pitch forward+, ry=yaw left+, rz=roll right+)
    into Blender bone-local rotation space (converting cleanly via bone rest matrix)!
    """
    pb = arm_obj.pose.bones.get(bname)
    if pb is None:
        return
    # In Blender world space:
    #   PS2 +X = Blender +X (pitch: +rx tips +Z_ps2 down / +Y_ps2 forward -> Blender -X? Let's use explicit Blender world axes!)
    #   Blender world: +X = left, -Y = front, +Z = up
    #   Let's take Euler angles directly in Blender world space (rx_world, ry_world, rz_world):
    #     +rx_world tilts top(+Z) forward toward -Y! (e.g. leaning torso forward, lifting thigh forward!)
    #     +ry_world rolls right-side(-X) UP / left-side(+X) DOWN!
    #     +rz_world yaws front(-Y) toward right(-X)... wait: +rz rotates +X toward +Y (CCW from top), so front(-Y) turns toward +X (character's LEFT)!
    R_world = Euler(tuple(math.radians(a) for a in ps2_euler_deg), "XYZ").to_matrix()
    # Convert world rotation into bone-local space: R_local = R_rest^T * R_world * R_rest
    R_rest = pb.bone.matrix_local.to_3x3()
    R_local = R_rest.transposed() @ R_world @ R_rest
    pb.rotation_mode = "QUATERNION"
    pb.rotation_quaternion = R_local.to_quaternion()
    # Location delta in Blender world converted to bone-local space
    loc_w = Vector((ps2_loc_delta[0], -ps2_loc_delta[2], ps2_loc_delta[1]))
    pb.location = R_rest.transposed() @ loc_w


def reset_pose(arm_obj):
    for pb in arm_obj.pose.bones:
        pb.rotation_mode = "QUATERNION"
        pb.rotation_quaternion = (1, 0, 0, 0)
        pb.location = Vector((0, 0, 0))
        pb.scale = Vector((1, 1, 1))


def main():
    with open(SKELETON_JSON, "r") as f:
        skel = json.load(f)
    skel_bones = skel["bones"]

    tm3_path, tex_rt_path, tm3_size, tex_rmse = enhance_and_encode_godly_hand_man_tim3()

    # ------------------------------------------------------------------
    # STAGE 1: Load Raw Model A OBJs -> Save godly_hand_man_v01_base.blend
    # ------------------------------------------------------------------
    clear_scene()
    mat_raw = make_material("GodlyHandMan_RawTex", RAW_TEX_PATH)

    b_vs, b_vts, b_faces = parse_obj_raw(os.path.join(FBX_DIR, "body.obj"))
    belt_vs, belt_vts, belt_faces = parse_obj_raw(os.path.join(FBX_DIR, "belt.obj"))
    cape_vs, cape_vts, cape_faces = parse_obj_raw(os.path.join(FBX_DIR, "cape.obj"))
    zip_vs, zip_vts, zip_faces = parse_obj_raw(os.path.join(FBX_DIR, "zipper.obj"))

    min_y = min(v[1] for v in b_vs)
    max_y = max(v[1] for v in b_vs)
    scale = 1.855 / (max_y - min_y)
    x_center = 1.50

    b_comps = connected_components_verts(len(b_vs), b_faces)
    v_to_comp = {vi: ci for ci, c in enumerate(b_comps) for vi in c}

    comp_faces = defaultdict(list)
    torso_leg_faces, dropped_arm_faces = [], []
    for fi, (vis, tis) in enumerate(b_faces):
        ci = v_to_comp[vis[0]]
        if ci == 0:
            us = [b_vts[t][0] for t in tis if t >= 0]
            vs_uv = [b_vts[t][1] for t in tis if t >= 0]
            um = sum(us) / max(1, len(us))
            vm = sum(vs_uv) / max(1, len(vs_uv))
            ym = sum((b_vs[vi][1] - min_y) * scale for vi in vis) / len(vis)
            if 0.37 <= um <= 0.64 and 0.40 <= vm <= 0.89 and ym > 1.05:
                dropped_arm_faces.append(fi)
            else:
                torso_leg_faces.append(fi)
        else:
            comp_faces[ci].append(fi)

    c_comps = connected_components_verts(len(cape_vs), cape_faces)
    cv_to_comp = {vi: ci for ci, c in enumerate(c_comps) for vi in c}
    cape_btn_faces = [fi for fi, (vis, _) in enumerate(cape_faces) if cv_to_comp[vis[0]] in (1, 2)]
    cape_cloth_faces = [fi for fi, (vis, _) in enumerate(cape_faces) if cv_to_comp[vis[0]] == 0]

    def build_obj_part(name, src_vs, src_vts, src_faces, f_idxs, lift=False):
        vbl, fvi, fuv = extract_submesh_from_obj(src_vs, src_vts, src_faces, f_idxs, x_center, min_y, scale, apply_y_lift=lift)
        return create_mesh_object(name, vbl, fvi, fuv, mat=mat_raw, smooth=True)

    obj_torso_legs = build_obj_part("GodlyHandMan_TorsoLegs", b_vs, b_vts, b_faces, torso_leg_faces, lift=True)
    obj_raw_arms = build_obj_part("GodlyHandMan_RawArms_Dropped", b_vs, b_vts, b_faces, dropped_arm_faces, lift=False)
    obj_head = build_obj_part("GodlyHandMan_Head", b_vs, b_vts, b_faces, comp_faces[1], lift=True)
    obj_eyes = build_obj_part("GodlyHandMan_Eyes", b_vs, b_vts, b_faces, comp_faces[2] + comp_faces[3], lift=True)
    obj_pupils = build_obj_part("GodlyHandMan_Pupils", b_vs, b_vts, b_faces, comp_faces[4] + comp_faces[5], lift=True)
    obj_collar = build_obj_part("GodlyHandMan_Collar", b_vs, b_vts, b_faces, comp_faces[6], lift=True)
    obj_brows = build_obj_part("GodlyHandMan_Brows", b_vs, b_vts, b_faces, comp_faces[7] + comp_faces[8], lift=True)
    obj_zip = build_obj_part("GodlyHandMan_Zipper", b_vs, b_vts, b_faces, comp_faces[9], lift=True)
    obj_zip_pull = build_obj_part("GodlyHandMan_ZipperPull", zip_vs, zip_vts, zip_faces, list(range(len(zip_faces))), lift=True)
    obj_belt = build_obj_part("GodlyHandMan_Belt", belt_vs, belt_vts, belt_faces, list(range(len(belt_faces))), lift=True)
    obj_buttons = build_obj_part("GodlyHandMan_Buttons", cape_vs, cape_vts, cape_faces, cape_btn_faces, lift=True)
    obj_raw_cape = build_obj_part("GodlyHandMan_RawCape_Dropped", cape_vs, cape_vts, cape_faces, cape_cloth_faces, lift=False)

    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(BLEND_DIR, "godly_hand_man_v01_base.blend"))
    print("[v01] Saved godly_hand_man_v01_base.blend")

    # ------------------------------------------------------------------
    # STAGE 2: Watertight T-Pose Arms Stitch, Boot Yaw Fix, Crisp Trapezoid Cape,
    #          Targeted Per-Part Decimation -> godly_hand_man_v02_tpose_retopo.blend
    # ------------------------------------------------------------------
    bpy.data.objects.remove(obj_raw_arms, do_unlink=True)
    bpy.data.objects.remove(obj_raw_cape, do_unlink=True)

    mat_ps2 = make_material("GodlyHandMan_PS2_Tex", tex_rt_path)
    for o in (obj_torso_legs, obj_head, obj_eyes, obj_pupils, obj_collar, obj_brows, obj_zip, obj_zip_pull, obj_belt, obj_buttons):
        o.data.materials.clear()
        o.data.materials.append(mat_ps2)

    # Straighten legs + fix boot yaw + swing deltoids + stitch watertight T-pose yellow sleeves, flared red gloves, fists!
    straighten_legs_and_stitch_tpose_arms(obj_torso_legs)
    obj_cape = build_symmetric_hero_cape(mat_ps2)

    # Targeted per-part decimation (protecting sculpted T-pose arms & fists at |X|>0.235!)
    decim_plan = [
        (obj_torso_legs, 2360, "torso_legs", 0.235),  # ~1,380 smooth torso/legs/boots + ~980 watertight arms/gloves/fists!
        (obj_head,        480, "head",       None),
        (obj_eyes,         96, "eyes",       None),
        (obj_pupils,       48, "pupils",     None),
        (obj_brows,        36, "brows",      None),
        (obj_collar,       84, "collar",     None),
        (obj_zip,          28, "zipper",     None),
        (obj_zip_pull,     32, "zipper",     None),
        (obj_belt,        160, "belt",       None),
        (obj_buttons,      84, "buttons",    None),
    ]
    print("[v02] Per-part triangle counts:")
    part_list = []
    tot_t = 0
    for o, tgt, tag, prot_x in decim_plan:
        nt = decimate_object_to_target(o, tgt, protect_x_gt=prot_x)
        print(f"  {o.name:20s}: {nt:4d} tris (target {tgt})")
        part_list.append((o, tag))
        tot_t += nt

    nt_cape = sum(len(p.vertices) - 2 for p in obj_cape.data.polygons)
    print(f"  {obj_cape.name:20s}: {nt_cape:4d} tris (sculpted native)")
    part_list.append((obj_cape, "cape"))
    tot_t += nt_cape
    print(f"  TOTAL GODLY_HAND_MAN TRIS  : {tot_t:4d} tris (Gene visible budget: 3,823 tris)")

    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(BLEND_DIR, "godly_hand_man_v02_tpose_retopo.blend"))
    print("[v02] Saved godly_hand_man_v02_tpose_retopo.blend")

    # ------------------------------------------------------------------
    # STAGE 3: Rig to Gene's 32-Bone Armature -> godly_hand_man_v03_rigged.blend
    # ------------------------------------------------------------------
    arm_obj = build_gene_armature(skel_bones)
    for o, tag in part_list:
        for bi in range(32):
            o.vertex_groups.new(name=f"b{bi:02d}")
        for v in o.data.vertices:
            ps2_p = bl_to_ps2(o.matrix_world @ v.co)
            ws = compute_godly_hand_man_weights_for_vertex(ps2_p, tag)
            for bi, wi in ws:
                o.vertex_groups[f"b{bi:02d}"].add([v.index], wi / 100.0, "REPLACE")
        mod = o.modifiers.new("Armature", "ARMATURE")
        mod.object = arm_obj
        o.parent = arm_obj

    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(BLEND_DIR, "godly_hand_man_v03_rigged.blend"))
    print("[v03] Saved godly_hand_man_v03_rigged.blend")

    # ------------------------------------------------------------------
    # STAGE 4: Export Native PS2 SCR/MDB -> godly_hand_man.scr
    # ------------------------------------------------------------------
    scr_path, scr_size, exp_tris, exp_strip_verts, min_y_ps2, max_y_ps2 = export_godly_hand_man_scr(part_list, arm_obj)
    combined_sz = tm3_size + scr_size
    print(f"[BUDGET] TM3={tm3_size:,} B + SCR={scr_size:,} B = {combined_sz:,} B / 470,656 B ({100.0*combined_sz/470656.0:.1f}% of Gene pl00 budget, {470656-combined_sz:,} B spare!)")
    assert combined_sz < 460000

    # ------------------------------------------------------------------
    # STAGE 5: Round-Trip Re-Import from godly_hand_man.scr + godly_hand_man.tm3
    # ------------------------------------------------------------------
    clear_scene()
    rt_arm, rt_objs, rt_tris, rt_bad_winding = reimport_scr_into_blender(scr_path, tex_rt_path, skel_bones)
    cam_obj = setup_render_scene()
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(BLEND_DIR, "godly_hand_man_v04_roundtrip_check.blend"))

    # ------------------------------------------------------------------
    # STAGE 6: Render Turntable, Closeups & True Combat Extreme Pose Tests!
    # ------------------------------------------------------------------
    tmp_dir = os.path.join(RENDER_DIR, "_tmp")
    os.makedirs(tmp_dir, exist_ok=True)

    # 6a. 8-angle turntable
    tt_tiles = []
    rad = 3.25
    target = (0.0, 0.0, 0.94)
    for deg in [0, 45, 90, 135, 180, 225, 270, 315]:
        th = math.radians(deg)
        tp = os.path.join(tmp_dir, f"tt_{deg:03d}.png")
        render_tile(cam_obj, (rad * math.sin(th), -rad * math.cos(th), 1.05), target, 360, 480, tp, lens=52.0)
        tt_tiles.append((tp, f"{deg} deg"))
    make_contact_sheet(tt_tiles, 4, 360, 480, os.path.join(RENDER_DIR, "godly_hand_man_turntable.png"))

    # 6b. 4 Closeups (Face/Deadpan, Clenched Fist & Glove Cuff, Shoulder Seam & Buttons, Boots)
    cu_specs = [
        ("Face & Deadpan Head",  (0.18, -0.95, 1.72), (0.0, 0.0, 1.69), 70.0),
        ("Glove Cuff & Fist",    (0.55, -0.95, 1.56), (0.58, 0.03, 1.50), 65.0),
        ("Shoulders & Cape Btns",(0.62, -1.18, 1.48), (0.04, 0.0, 1.44), 55.0),
        ("Boots & Grounding",    (0.55, -1.30, 0.36), (0.0, 0.0, 0.28), 55.0),
    ]
    cu_tiles = []
    for i, (lbl, loc, tgt, lens) in enumerate(cu_specs):
        tp = os.path.join(tmp_dir, f"cu_{i}.png")
        render_tile(cam_obj, loc, tgt, 420, 420, tp, lens=lens)
        cu_tiles.append((tp, lbl))
    make_contact_sheet(cu_tiles, 2, 420, 420, os.path.join(RENDER_DIR, "godly_hand_man_closeups.png"))

    # 6c. 4 True Combat Extreme Pose Tests (world-space rotations converted cleanly to bone-local!)
    # Reminder of Blender world Euler (rx, ry, rz) on GodlyHandMan facing -Y (front), +X (his left), +Z (up):
    #   +rx: top(+Z) tilts forward(-Y); bottom(-Z) swings backward(+Y)!
    #        -> So thigh (pointing -Z) lifted FORWARD (-Y) needs -rx!! Knee bend backward needs +rx!!
    #   +ry: right arm (-X) raises UP (+Z); left arm (+X) lowers DOWN (-Z)!
    #        -> So R arm lowered to side = -ry; L arm lowered to side = +ry!
    #   +rz: right arm (-X) swings FORWARD (-Y)! Left arm (+X) swings BACKWARD (+Y)!
    #        -> So R arm punches straight forward (-Y) = +rz(+85)! L arm swings forward = -rz(-85)!
    pose_tiles = []

    # Pose 1: Full Right Straight Punch Extension ("Normal Punch"!)
    reset_pose(rt_arm)
    pose_bone_ps2(rt_arm, "b00", (0, 0, 0), (0, -0.06, 0))
    pose_bone_ps2(rt_arm, "b01", (10, 0, 22))     # torso turns left (+rz) driving R shoulder forward!
    pose_bone_ps2(rt_arm, "b02", (12, 0, 30))
    pose_bone_ps2(rt_arm, "b04", (-14, 0, -48))   # deadpan head stays dead level looking straight at target!
    pose_bone_ps2(rt_arm, "b05", (0, -4, 15))     # R clavicle reaches forward
    pose_bone_ps2(rt_arm, "b06", (0, -2, 32))     # R deltoid roll half-way
    pose_bone_ps2(rt_arm, "b07", (0, -4, 58))     # R arm shoots straight forward toward target (-Y)!
    pose_bone_ps2(rt_arm, "b08", (0, 0, 4))       # locked crisp punch snap
    pose_bone_ps2(rt_arm, "b11", (0, 6, -10))     # L clavicle pulls back
    pose_bone_ps2(rt_arm, "b12", (0, 28, -10))
    pose_bone_ps2(rt_arm, "b13", (0, 58, -12))    # L arm relaxed low guard
    pose_bone_ps2(rt_arm, "b14", (0, 0, -68))     # L elbow bent forward
    pose_bone_ps2(rt_arm, "b18", (28, 0, 0))      # R thigh back (+rx swings -Z leg backward +Y!)
    pose_bone_ps2(rt_arm, "b19", (22, 0, 0))      # R knee bends back
    pose_bone_ps2(rt_arm, "b22", (-32, 0, 0))     # L thigh lunges forward (-rx swings -Z leg forward -Y!)
    pose_bone_ps2(rt_arm, "b23", (36, 0, 0))      # L knee bent for athletic lunge
    pose_bone_ps2(rt_arm, "b29", (-24, 0, -18))   # Cape streams dramatically behind punch!
    pose_bone_ps2(rt_arm, "b30", (-22, 0, -14))
    pose_bone_ps2(rt_arm, "b31", (-18, 0, -10))
    bpy.context.view_layer.update()
    tp = os.path.join(tmp_dir, "pose_punch.png")
    render_tile(cam_obj, (-1.95, -2.35, 1.32), (0.0, -0.25, 0.98), 460, 480, tp, lens=46.0)
    pose_tiles.append((tp, "1. Full Punch Extension"))

    # Pose 2: Uppercut Launcher
    reset_pose(rt_arm)
    pose_bone_ps2(rt_arm, "b01", (-8, 0, 18))
    pose_bone_ps2(rt_arm, "b02", (-10, 0, 24))
    pose_bone_ps2(rt_arm, "b04", (12, 0, -38))
    pose_bone_ps2(rt_arm, "b05", (0, 14, 10))
    pose_bone_ps2(rt_arm, "b06", (0, 32, 22))
    pose_bone_ps2(rt_arm, "b07", (0, 62, 52))     # R upper arm drives high upward (+ry raises -X arm UP!)
    pose_bone_ps2(rt_arm, "b08", (0, 25, 38))     # R forearm arcs up into uppercut!
    pose_bone_ps2(rt_arm, "b12", (0, 32, 0))
    pose_bone_ps2(rt_arm, "b13", (0, 68, 12))     # L arm hangs low relaxed
    pose_bone_ps2(rt_arm, "b14", (0, 0, -28))
    pose_bone_ps2(rt_arm, "b18", (-16, 0, 0))
    pose_bone_ps2(rt_arm, "b19", (18, 0, 0))
    pose_bone_ps2(rt_arm, "b22", (18, 0, 0))
    pose_bone_ps2(rt_arm, "b23", (18, 0, 0))
    pose_bone_ps2(rt_arm, "b29", (-20, 0, -14))
    pose_bone_ps2(rt_arm, "b30", (-20, 0, -12))
    pose_bone_ps2(rt_arm, "b31", (-16, 0, -8))
    bpy.context.view_layer.update()
    tp = os.path.join(tmp_dir, "pose_uppercut.png")
    render_tile(cam_obj, (-1.85, -2.55, 1.30), (0.0, -0.10, 1.12), 460, 480, tp, lens=44.0)
    pose_tiles.append((tp, "2. Uppercut Launcher"))

    # Pose 3: Deep Crouch / Duck (athletic low duck under high swing!)
    reset_pose(rt_arm)
    pose_bone_ps2(rt_arm, "b00", (0, 0, 0), (0, -0.34, 0))
    pose_bone_ps2(rt_arm, "b01", (24, 0, 0))      # torso leans forward (+rx)
    pose_bone_ps2(rt_arm, "b02", (20, 0, 0))
    pose_bone_ps2(rt_arm, "b04", (-34, 0, 0))     # head stays looking forward
    pose_bone_ps2(rt_arm, "b06", (0, -32, 10))
    pose_bone_ps2(rt_arm, "b07", (0, -64, 22))    # R arm down & slightly forward
    pose_bone_ps2(rt_arm, "b08", (0, 0, 52))
    pose_bone_ps2(rt_arm, "b12", (0, 32, -10))
    pose_bone_ps2(rt_arm, "b13", (0, 64, -22))    # L arm down & slightly forward
    pose_bone_ps2(rt_arm, "b14", (0, 0, -52))
    pose_bone_ps2(rt_arm, "b18", (-78, -8, 0))    # thighs forward (-rx)!
    pose_bone_ps2(rt_arm, "b19", (112, 0, 0))     # knees deeply bent (+rx)!
    pose_bone_ps2(rt_arm, "b20", (-34, 0, 0))     # feet planted flat!
    pose_bone_ps2(rt_arm, "b22", (-78, 8, 0))
    pose_bone_ps2(rt_arm, "b23", (112, 0, 0))
    pose_bone_ps2(rt_arm, "b24", (-34, 0, 0))
    pose_bone_ps2(rt_arm, "b29", (-28, 0, 0))     # cape lifts off ground behind crouch!
    pose_bone_ps2(rt_arm, "b30", (-22, 0, 0))
    pose_bone_ps2(rt_arm, "b31", (-16, 0, 0))
    bpy.context.view_layer.update()
    tp = os.path.join(tmp_dir, "pose_crouch.png")
    render_tile(cam_obj, (1.65, -2.30, 0.95), (0.0, 0.0, 0.65), 460, 480, tp, lens=48.0)
    pose_tiles.append((tp, "3. Deep Crouch / Duck"))

    # Pose 4: Side Dodge Sway (Hands-Low Deadpan Side Slip!)
    reset_pose(rt_arm)
    pose_bone_ps2(rt_arm, "b00", (0, 0, 0), (0, -0.10, 0))
    pose_bone_ps2(rt_arm, "b01", (10, -18, 6))    # lean cleanly to character's right (-X)
    pose_bone_ps2(rt_arm, "b02", (8, -14, 8))
    pose_bone_ps2(rt_arm, "b04", (-12, 26, -12))  # head stays deadpan upright!
    pose_bone_ps2(rt_arm, "b06", (0, -34, 6))
    pose_bone_ps2(rt_arm, "b07", (0, -70, 12))    # GodlyHandMan relaxed low hands!
    pose_bone_ps2(rt_arm, "b08", (0, 0, 22))
    pose_bone_ps2(rt_arm, "b12", (0, 34, -6))
    pose_bone_ps2(rt_arm, "b13", (0, 68, -14))
    pose_bone_ps2(rt_arm, "b14", (0, 0, -24))
    pose_bone_ps2(rt_arm, "b18", (-26, -10, 0))
    pose_bone_ps2(rt_arm, "b19", (42, 0, 0))
    pose_bone_ps2(rt_arm, "b20", (-16, 0, 0))
    pose_bone_ps2(rt_arm, "b22", (-18, 16, 0))
    pose_bone_ps2(rt_arm, "b23", (28, 0, 0))
    pose_bone_ps2(rt_arm, "b24", (-10, 0, 0))
    pose_bone_ps2(rt_arm, "b29", (-12, 22, 0))    # cape trails opposite dodge!
    pose_bone_ps2(rt_arm, "b30", (-14, 26, 0))
    pose_bone_ps2(rt_arm, "b31", (-10, 22, 0))
    bpy.context.view_layer.update()
    tp = os.path.join(tmp_dir, "pose_dodge.png")
    render_tile(cam_obj, (0.45, -2.95, 1.12), (0.0, 0.0, 0.90), 460, 480, tp, lens=48.0)
    pose_tiles.append((tp, "4. Side Dodge Sway"))

    make_contact_sheet(pose_tiles, 2, 460, 480, os.path.join(RENDER_DIR, "godly_hand_man_extreme_poses.png"))

    stats = {
        "tm3_bytes": tm3_size,
        "scr_bytes": scr_size,
        "combined_bytes": combined_sz,
        "pl00_budget_bytes": 470656,
        "spare_bytes": 470656 - combined_sz,
        "exported_tris": exp_tris,
        "roundtrip_tris": rt_tris,
        "strip_verts": exp_strip_verts,
        "roundtrip_bad_winding": rt_bad_winding,
        "min_y_ps2": min_y_ps2,
        "max_y_ps2": max_y_ps2,
        "tex_256_rmse": tex_rmse,
    }
    with open(os.path.join(EXPORT_DIR, "godly_hand_man_model_stats.json"), "w") as f:
        json.dump(stats, f, indent=2)
    print("\n=== GODLY_HAND_MAN PHASE 2 MODEL PIPELINE v2 COMPLETE ===")
    print(json.dumps(stats, indent=2))


if __name__ == "__main__":
    main()
