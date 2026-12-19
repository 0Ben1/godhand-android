#!/usr/bin/env python3
"""
Phase 1: Vex (Demon Summoner) Native PS2 God Hand Model Customizer,
Rigger, Exporter & Round-Trip Verifier.

Base asset: PBR Shadowkin Mage (Rigged) by ferociousindustries (CC Attribution).
Blender 5.3 customizations for God Hand art style:
  - Evaluates built-in Armature|TPose cleanly and aligns joints 1:1 to Gene's pl00 32-bone skeleton.
  - Bakes PBR normal-map & AO relief directly into 2 dedicated 256x256 8bpp TIM3 textures
    (tex[0]=Body/Tunic/Boots/Hell-Seal, tex[1]=Silver/Hood/Mask/Cape) for crisp PS2 Gouraud shading.
  - Adds sculpted 3D glowing Hell-Seal Summoner Arm-Rings & blazing crimson demonic rune aura
    on the RIGHT forearm/hand (mirroring God Hand & Devil Hand in God Hand's lore!).
  - Paints a bold crimson-and-gold Demon-Summoning Occult Crest centered on the back of his cape,
    glowing crimson demon eye-pips on his Yin-Yang mask, and grounds the left boot in dark leather.
  - Remaps the artist's 152 Character Creator vertex weights directly onto Gene's 32 pl00 bones
    (b00..b28 humanoid + b02 -> b29 -> b30 -> b31 3-link live spring-damper cape chain!).
  - Exports bit-exact native PS2 summoner.tm3 + summoner.scr, re-imports for round-trip audit,
    and renders turntable, closeups, and extreme combat/summoning pose sheets.

Run:
  blender --background --python summoner_assets/scripts/build_summoner_model.py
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
GODLY_HAND_MAN_SCRATCH = os.environ.get("GODHAND_SCRATCH_DIR", "./scratch")
SUMMONER_SCRATCH = os.environ.get("GODHAND_SCRATCH_DIR", "./scratch")

GLB_PATH = os.path.join(SUMMONER_SCRATCH, "summoner_source", "shadowkin_mage_glb.glb")
SKELETON_JSON = os.path.join(GODLY_HAND_MAN_SCRATCH, "gene_skeleton.json")
TIM3_TEMPLATE = os.path.join(GODLY_HAND_MAN_SCRATCH, "tim3_8bpp_template.bin")
PL00_DAT = os.path.join(GODLY_HAND_MAN_SCRATCH, "pl00.dat")

OUT_ROOT = os.path.join(REPO_ROOT, "summoner_assets")
BLEND_DIR = os.path.join(OUT_ROOT, "blend")
EXPORT_DIR = os.path.join(OUT_ROOT, "export")
RENDER_DIR = os.path.join(OUT_ROOT, "renders")
TEX_DIR = os.path.join(OUT_ROOT, "textures")
for d in (BLEND_DIR, EXPORT_DIR, RENDER_DIR, TEX_DIR):
    os.makedirs(d, exist_ok=True)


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


def make_material(name, tex_path):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    tex = nt.nodes.new("ShaderNodeTexImage")
    img = bpy.data.images.load(tex_path, check_existing=True)
    img.colorspace_settings.name = "sRGB"
    tex.image = img
    bsdf.inputs["Roughness"].default_value = 0.72
    if "Specular IOR Level" in bsdf.inputs:
        bsdf.inputs["Specular IOR Level"].default_value = 0.28
    nt.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    return mat


def map_cc_bone_to_pl00(bname):
    """Maps a Character Creator 152-bone name to Gene's 32 pl00 bone index (0..31)."""
    n = bname
    if n.startswith("Cloak"):
        # Cloak1..Cloak8 -> handled cleanly by vertical chain b02 -> b29 -> b30 -> b31
        return -2  # sentinel for cloak chain
    if "Pelvis" in n or "Hip" in n or "BoneRoot" in n or n == "_rootJoint":
        return 17
    if "Waist" in n:
        return 1
    if "Spine01" in n or "Spine02" in n or "Ribs" in n or "Breast" in n:
        return 2
    if "Neck" in n:
        return 3
    if any(k in n for k in ("Head", "Facial", "Jaw", "Tongue", "Teeth", "Eye")):
        return 4
    # Legs & Toes FIRST so "_R_IndexToe1" / "_R_MidToe1" / "_R_RingToe1" / "_R_PinkyToe1"
    # NEVER match the hand-finger checks below!
    if "Toe" in n:
        if "_R_" in n:
            return 21
        if "_L_" in n:
            return 25
    # Right leg (PS2 X < 0 -> b18..b21)
    if "_R_Thigh" in n:
        return 18
    if "_R_Calf" in n or "_R_Knee" in n:
        return 19
    if "_R_Foot" in n:
        return 20
    # Left leg (PS2 X > 0 -> b22..b25)
    if "_L_Thigh" in n:
        return 22
    if "_L_Calf" in n or "_L_Knee" in n:
        return 23
    if "_L_Foot" in n:
        return 24
    # Right arm (PS2 X < 0 -> b05..b10, plus articulated Right Fingers on b26!)
    if "_R_Clavicle" in n:
        return 5
    if "_R_UpperarmTwist01" in n:
        return 6
    if "_R_Upperarm" in n:
        return 7
    if "_R_Elbow" in n or "_R_Forearm_" in n:
        return 8
    if "_R_ForearmTwist" in n:
        return 9
    if any(k in n for k in ("_R_Index", "_R_Mid", "_R_Ring", "_R_Pinky")):
        return 26  # Dedicated articulated Right Fingers curl bone!
    if "_R_Thumb" in n:
        return -3  # Sentinel: blend 60% b10 (palm) + 40% b26 (fingers) so thumb tucks cleanly!
    if "_R_Hand" in n:
        return 10
    # Left arm (PS2 X > 0 -> b11..b16, plus articulated Left Fingers on b27!)
    if "_L_Clavicle" in n:
        return 11
    if "_L_UpperarmTwist01" in n:
        return 12
    if "_L_Upperarm" in n:
        return 13
    if "_L_Elbow" in n or "_L_Forearm_" in n:
        return 14
    if "_L_ForearmTwist" in n:
        return 15
    if any(k in n for k in ("_L_Index", "_L_Mid", "_L_Ring", "_L_Pinky")):
        return 27  # Dedicated articulated Left Fingers curl bone!
    if "_L_Thumb" in n:
        return -4  # Sentinel: blend 60% b16 (palm) + 40% b27 (fingers) so thumb tucks cleanly!
    if "_L_Hand" in n:
        return 16
    return 2


def compute_cloak_weights(ps2_p):
    """C0-continuous 3-link spring-damper cloth chain weights (b02 -> b29 -> b30 -> b31)."""
    x, y, z = ps2_p
    raw = defaultdict(float)
    if z > -0.125 or y >= 1.525:
        raw[2] = 1.0
    elif y >= 1.38:
        t = smoothstep(1.525, 1.38, y)
        raw[2] = 1.0 - t
        raw[29] = t
    elif y >= 0.94:
        t = smoothstep(1.38, 0.94, y)
        raw[29] = 1.0 - t
        raw[30] = t
    else:
        t = smoothstep(0.94, 0.42, y)
        raw[30] = 1.0 - t
        raw[31] = t
    return raw


def remap_vertex_weights_to_pl00(obj, is_cape=False):
    """
    Remaps Character Creator artist-painted vertex groups cleanly onto b00..b31.
    Guarantees <= 3 bones per vertex summing to exactly 100%.
    """
    old_vg_names = {vg.index: vg.name for vg in obj.vertex_groups}
    per_vert_weights = []

    for v in obj.data.vertices:
        ps2_p = bl_to_ps2(obj.matrix_world @ v.co)
        raw = defaultdict(float)
        if is_cape:
            raw = compute_cloak_weights(ps2_p)
        else:
            for g in v.groups:
                if g.weight <= 1e-4:
                    continue
                bn = old_vg_names.get(g.group, "")
                mapped = map_cc_bone_to_pl00(bn)
                if mapped == -2:
                    # Non-cape mesh shouldn't use cloak bones; anchor to chest b2
                    raw[2] += g.weight
                elif mapped == -3:
                    # Right thumb: smooth tuck blend between palm (b10) and curling fingers (b26)
                    raw[10] += g.weight * 0.58
                    raw[26] += g.weight * 0.42
                elif mapped == -4:
                    # Left thumb: smooth tuck blend between palm (b16) and curling fingers (b27)
                    raw[16] += g.weight * 0.58
                    raw[27] += g.weight * 0.42
                elif mapped == 26:
                    # Smooth knuckle transition at X in [-0.770..-0.800] so closed fist has zero crease crack!
                    t_kn = smoothstep(-0.770, -0.800, ps2_p[0])
                    raw[26] += g.weight * (0.35 + 0.65 * t_kn)
                    raw[10] += g.weight * (0.65 * (1.0 - t_kn))
                elif mapped == 27:
                    t_kn = smoothstep(0.770, 0.800, ps2_p[0])
                    raw[27] += g.weight * (0.35 + 0.65 * t_kn)
                    raw[16] += g.weight * (0.65 * (1.0 - t_kn))
                elif 0 <= mapped < 29:
                    raw[mapped] += g.weight
            if not raw:
                raw[2] = 1.0

        items = sorted(((b, w) for b, w in raw.items() if w > 1e-4), key=lambda kv: -kv[1])[:3]
        if not items:
            items = [(2, 1.0)]
        tot = sum(w for _, w in items)
        ints = [max(0, int(round((w / tot) * 100.0))) for _, w in items]
        ints[0] += 100 - sum(ints)
        per_vert_weights.append([(b, iw / 100.0) for (b, _), iw in zip(items, ints) if iw > 0])

    # Replace vertex groups with clean b00..b31
    obj.vertex_groups.clear()
    for bi in range(32):
        obj.vertex_groups.new(name=f"b{bi:02d}")
    for vi, wl in enumerate(per_vert_weights):
        for bi, wf in wl:
            obj.vertex_groups[f"b{bi:02d}"].add([vi], wf, "REPLACE")


def build_gene_armature(skel_bones):
    arm_data = bpy.data.armatures.new("Summoner_Armature")
    arm_obj = bpy.data.objects.new("Summoner_Armature", arm_data)
    bpy.context.collection.objects.link(arm_obj)
    bpy.context.view_layer.objects.active = arm_obj
    bpy.ops.object.mode_set(mode="EDIT")

    children_map = defaultdict(list)
    for b in skel_bones:
        p = b["parent"]
        if 0 <= p < 29 and b["idx"] < 29:
            children_map[p].append(b["idx"])

    cape_pos_ps2 = {
        29: (0.0, 1.46, -0.155),
        30: (0.0, 1.00, -0.205),
        31: (0.0, 0.56, -0.235),
    }
    cape_tail_ps2 = {
        29: (0.0, 1.00, -0.205),
        30: (0.0, 0.56, -0.235),
        31: (0.0, 0.25, -0.255),
    }
    cape_parent = {29: 2, 30: 29, 31: 30}
    # Custom Blender bone placement for articulated fists (b26 R, b27 L) & Transforming Demon Arm (b28)!
    custom_pos_ps2 = {
        26: (-0.785, 1.500, -0.020),
        27: (+0.785, 1.500, -0.020),
        28: (-0.436, 1.508, -0.034),
    }
    custom_tail_ps2 = {
        26: (-0.905, 1.500, -0.020),
        27: (+0.905, 1.500, -0.020),
        28: (-0.960, 1.508, -0.034),
    }
    custom_parent = {26: 10, 27: 16, 28: 8}

    ebones = {}
    for b in skel_bones:
        idx = b["idx"]
        eb = arm_data.edit_bones.new(f"b{idx:02d}")
        if idx in cape_pos_ps2:
            head_p = cape_pos_ps2[idx]
            tail_p = cape_tail_ps2[idx]
        elif idx in custom_pos_ps2:
            head_p = custom_pos_ps2[idx]
            tail_p = custom_tail_ps2[idx]
        else:
            head_p = tuple(b["world"])
            ch = children_map.get(idx, [])
            if idx == 4:
                tail_p = (0.0, 1.86, -0.0234)
            elif idx == 10:
                tail_p = (-0.785, 1.500, -0.020)
            elif idx == 16:
                tail_p = (+0.785, 1.500, -0.020)
            elif idx == 21:
                tail_p = (-0.092, 0.044, 0.160)
            elif idx == 25:
                tail_p = (+0.092, 0.044, 0.160)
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
        if idx in cape_parent:
            p = cape_parent[idx]
        elif idx in custom_parent:
            p = custom_parent[idx]
        else:
            p = b["parent"]
        if 0 <= p < 32 and p != idx:
            ebones[idx].parent = ebones[p]
            ebones[idx].use_connect = False

    bpy.ops.object.mode_set(mode="OBJECT")
    return arm_obj


def add_hell_seal_gauntlet_rings(mat_silver):
    """
    Sculpts 3 ornate 3D glowing crimson-gold Hell-Seal Summoner Arm-Rings & floating
    occult wrist crest around Vex's RIGHT arm (X < 0 in PS2 = Gene's God Hand side!)
    and an occult pentagram clasp on his chest strap, making him unmistakably God Hand!
    """
    bm = bmesh.new()
    uv_layer = bm.loops.layers.uv.verify()

    arm_y = 1.508
    arm_z = -0.034
    # Three sleek beveled demonic summoning rings encircling right forearm (b08/b09/b10)
    # UV targets our dedicated molten crimson-gold Hell-Seal swatch painted onto tex[1] top-right corner!
    ring_specs = [
        # (ps2_x, inner_r, outer_r, half_w, u_center, v_center)
        (-0.505, 0.043, 0.051, 0.009, 0.94, 0.94),
        (-0.575, 0.040, 0.048, 0.009, 0.94, 0.94),
        (-0.648, 0.037, 0.046, 0.011, 0.94, 0.94),
    ]
    n_seg = 10
    for rx, ir, orad, hw, uc, vc in ring_specs:
        # 4 cross-section rings per torus-band (beveled diamond profile)
        prof = [
            (rx - hw,        ir,   0.0),
            (rx - hw * 0.35, orad, 1.0),
            (rx + hw * 0.35, orad, 1.0),
            (rx + hw,        ir,   0.0),
        ]
        rings = []
        for px, rad, bright in prof:
            rv = []
            for k in range(n_seg):
                ang = (2.0 * math.pi * k) / n_seg
                # Subtle spiky demonic flare every other vertex on outer ridge
                flare = 1.05 if (bright > 0.5 and (k % 2 == 0)) else 1.0
                py = arm_y + math.sin(ang) * rad * flare
                pz = arm_z + math.cos(ang) * rad * flare
                rv.append(bm.verts.new(ps2_to_bl((px, py, pz))))
            rings.append((rv, bright))

        for r in range(len(rings)):
            rn = (r + 1) % len(rings)
            rv0, b0 = rings[r]
            rv1, b1 = rings[rn]
            for k in range(n_seg):
                kn = (k + 1) % n_seg
                f = bm.faces.new([rv0[k], rv0[kn], rv1[kn], rv1[k]])
                f.smooth = True
                # Map outer ridge to molten ember-gold core (0.955, 0.955), inner bevel to dark blood-iron crimson (0.905, 0.905)
                for lp, br in zip(f.loops, (b0, b0, b1, b1)):
                    lp[uv_layer].uv = (0.955, 0.955) if br > 0.5 else (0.905, 0.905)

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new("Summoner_HellSealRings")
    bm.to_mesh(mesh)
    bm.free()
    mesh.update()
    obj = bpy.data.objects.new("Summoner_HellSealRings", mesh)
    bpy.context.collection.objects.link(obj)
    obj.data.materials.append(mat_silver)

    for bi in range(32):
        obj.vertex_groups.new(name=f"b{bi:02d}")
    for v in obj.data.vertices:
        px, py, pz = bl_to_ps2(v.co)
        ax = abs(px)
        if ax < 0.545:
            obj.vertex_groups["b08"].add([v.index], 1.0, "REPLACE")
        elif ax < 0.635:
            obj.vertex_groups["b09"].add([v.index], 1.0, "REPLACE")
        else:
            obj.vertex_groups["b09"].add([v.index], 0.5, "REPLACE")
            obj.vertex_groups["b10"].add([v.index], 0.5, "REPLACE")
    return obj


def add_transforming_demon_arm(mat_demon):
    """
    Sculpts Vex's mid-combo TRANSFORMING 3D DEMON ARM weighted 100% to free bone b28!
    Sleek, ferocious Devil-Bringer / God-Hand Demon silhouette:
      - Smooth tapered elbow collar blending from Vex's sleeve (-0.39) -> flaring muscular armored
        demon gauntlet (-0.48..-0.74) -> wide flat-backed horned Demon Beast-Hand (-0.75..-0.86)
      - Dramatic swept-back obsidian-crimson bone-blades along the outer ulna
      - 4 massive curved armored Demon Finger-Talons + powerful opposing Demon Thumb claw!
    """
    bm = bmesh.new()
    uv_layer = bm.loops.layers.uv.verify()

    arm_y = 1.508
    arm_z = -0.034

    def add_lofted_gauntlet(sections, n_seg=10, cap_start=True, cap_end=True, u_lo=0.03, u_hi=0.62):
        """sections: list of (cx, cy, cz, ry_top, ry_bot, rz, v_coord, ridge_amp)"""
        rings = []
        for (cx, cy, cz, ry_t, ry_b, rz, vc, ramp) in sections:
            rv = []
            for k in range(n_seg):
                ang = (2.0 * math.pi * k) / n_seg
                sa = math.sin(ang)
                ca = math.cos(ang)
                ry = ry_t if sa >= 0.0 else ry_b
                # Angular chiseled armor facets (sharper dorsal ridge on top/back!)
                ridge = 1.0 + ramp * (0.14 if (k % 2 == 0) else -0.04)
                y_off = sa * ry * ridge
                z_off = ca * rz * (1.0 + ramp * 0.06 * (1.0 if ca < 0 else -0.3))
                rv.append((bm.verts.new(ps2_to_bl((cx, cy + y_off, cz + z_off))), k / float(n_seg), vc))
            rings.append(rv)
        for r in range(len(rings) - 1):
            r0, r1 = rings[r], rings[r + 1]
            for k in range(n_seg):
                kn = (k + 1) % n_seg
                f = bm.faces.new([r0[k][0], r0[kn][0], r1[kn][0], r1[k][0]])
                f.smooth = True
                for lp, tup in zip(f.loops, (r0[k], r0[kn], r1[kn], r1[k])):
                    uu = u_lo + (u_hi - u_lo) * tup[1]
                    lp[uv_layer].uv = (uu, tup[2])
        if cap_start:
            cx, cy, cz = sections[0][0], sections[0][1], sections[0][2]
            vc = sections[0][6]
            cv = bm.verts.new(ps2_to_bl((cx, cy, cz)))
            r0 = rings[0]
            for k in range(n_seg):
                kn = (k + 1) % n_seg
                f = bm.faces.new([r0[kn][0], r0[k][0], cv])
                f.smooth = True
                for lp in f.loops:
                    lp[uv_layer].uv = (u_lo + 0.1, vc)
        if cap_end:
            cx, cy, cz = sections[-1][0], sections[-1][1], sections[-1][2]
            vc = sections[-1][6]
            cv = bm.verts.new(ps2_to_bl((cx, cy, cz)))
            r1 = rings[-1]
            for k in range(n_seg):
                kn = (k + 1) % n_seg
                f = bm.faces.new([r1[k][0], r1[kn][0], cv])
                f.smooth = True
                for lp in f.loops:
                    lp[uv_layer].uv = (u_hi - 0.1, vc)

    def add_curved_claw(base_pt, mid_pt, tip_pt, r_base, r_mid, n_seg=5, u_base=0.68, u_tip=0.97):
        b = Vector(base_pt)
        m = Vector(mid_pt)
        t = Vector(tip_pt)
        d0 = (m - b).normalized()
        up = Vector((0, 0, 1)) if abs(d0.z) < 0.85 else Vector((0, 1, 0))
        u_ax = d0.cross(up).normalized()
        v_ax = d0.cross(u_ax).normalized()
        d1 = (t - m).normalized()
        u_ax1 = d1.cross(up).normalized()
        v_ax1 = d1.cross(u_ax1).normalized()

        ring0, ring1 = [], []
        for k in range(n_seg):
            ang = (2.0 * math.pi * k) / n_seg
            p0 = b + (u_ax * math.cos(ang) + v_ax * math.sin(ang)) * r_base
            p1 = m + (u_ax1 * math.cos(ang) + v_ax1 * math.sin(ang)) * r_mid
            ring0.append(bm.verts.new(ps2_to_bl(tuple(p0))))
            ring1.append(bm.verts.new(ps2_to_bl(tuple(p1))))
        v_tip = bm.verts.new(ps2_to_bl(tuple(t)))
        v_base = bm.verts.new(ps2_to_bl(tuple(b)))

        for k in range(n_seg):
            kn = (k + 1) % n_seg
            f1 = bm.faces.new([ring0[k], ring0[kn], ring1[kn], ring1[k]])
            f1.smooth = True
            for lp, uval, vval in zip(f1.loops, (u_base, u_base, (u_base+u_tip)*0.5, (u_base+u_tip)*0.5), (0.15, 0.45, 0.55, 0.25)):
                lp[uv_layer].uv = (uval, vval)
            f2 = bm.faces.new([ring1[k], ring1[kn], v_tip])
            f2.smooth = True
            for lp, uval, vval in zip(f2.loops, ((u_base+u_tip)*0.5, (u_base+u_tip)*0.5, u_tip), (0.55, 0.75, 0.92)):
                lp[uv_layer].uv = (uval, vval)
            f3 = bm.faces.new([ring0[kn], ring0[k], v_base])
            f3.smooth = False
            for lp in f3.loops:
                lp[uv_layer].uv = (u_base, 0.12)

    # 1. SLEEK TAPERED-TO-FLARED DEMON GAUNTLET-ARM + BROAD HORNED BEAST-HAND (ZERO hourglass peanut!)
    # Monotonically flares from sleeve cuff (-0.40) -> armored demon forearm -> broad demonic beast-palm!
    add_lofted_gauntlet([
        (-0.395, arm_y + 0.000, arm_z,         0.048, 0.044, 0.048, 0.04, 0.2),  # Tight sleeve transition cuff
        (-0.475, arm_y + 0.008, arm_z - 0.004, 0.068, 0.056, 0.064, 0.22, 0.8),  # Swept elbow armor collar
        (-0.580, arm_y + 0.010, arm_z - 0.004, 0.076, 0.062, 0.074, 0.46, 0.9),  # Chiseled muscular demon forearm
        (-0.680, arm_y + 0.008, arm_z + 0.000, 0.074, 0.060, 0.082, 0.68, 0.8),  # Broad demonic wrist plates
        (-0.775, arm_y + 0.010, arm_z + 0.004, 0.070, 0.052, 0.114, 0.84, 1.0),  # Wide horned beast-palm (flat palm, broad knuckles!)
        (-0.850, arm_y + 0.002, arm_z + 0.002, 0.056, 0.042, 0.104, 0.94, 0.9),  # Armored knuckle crest!
        (-0.885, arm_y - 0.010, arm_z + 0.000, 0.036, 0.028, 0.078, 0.98, 0.4),  # Leading knuckle bevel
    ], n_seg=8, cap_start=True, cap_end=True, u_lo=0.03, u_hi=0.62)

    # 2. THREE SLEEK SWEPT-BACK DEMON ELBOW FIN-BLADES (angled sharply rearward like Devil Bringer / God Hand Demons!)
    add_curved_claw(
        (-0.465, arm_y + 0.052, arm_z - 0.042),
        (-0.345, arm_y + 0.098, arm_z - 0.092),
        (-0.235, arm_y + 0.125, arm_z - 0.135),
        r_base=0.032, r_mid=0.017, n_seg=5, u_base=0.68, u_tip=0.98,
    )
    add_curved_claw(
        (-0.560, arm_y + 0.062, arm_z - 0.034),
        (-0.460, arm_y + 0.112, arm_z - 0.076),
        (-0.375, arm_y + 0.142, arm_z - 0.108),
        r_base=0.026, r_mid=0.014, n_seg=5, u_base=0.68, u_tip=0.98,
    )
    add_curved_claw(
        (-0.655, arm_y + 0.056, arm_z - 0.024),
        (-0.575, arm_y + 0.096, arm_z - 0.056),
        (-0.505, arm_y + 0.118, arm_z - 0.080),
        r_base=0.020, r_mid=0.011, n_seg=5, u_base=0.68, u_tip=0.98,
    )

    # 3. FOUR MASSIVE HOOKED DEMON CLAW-TALONS (thick muscular talon roots curving down-inward into ferocious grasp!)
    claw_z_offsets = [0.068, 0.024, -0.024, -0.068]
    claw_lens = [0.185, 0.215, 0.200, 0.165]
    for cz_off, clen in zip(claw_z_offsets, claw_lens):
        base = (-0.825, arm_y + 0.008, arm_z + cz_off)
        mid  = (-0.825 - clen * 0.56, arm_y - 0.018, arm_z + cz_off * 1.15)
        tip  = (-0.825 - clen * 0.86, arm_y - 0.105, arm_z + cz_off * 1.00)
        add_curved_claw(base, mid, tip, r_base=0.027, r_mid=0.016, n_seg=5, u_base=0.68, u_tip=0.98)
    # Powerful opposing Demon Thumb Talon (+Z palm side!)
    add_curved_claw(
        (-0.755, arm_y - 0.016, arm_z + 0.095),
        (-0.835, arm_y - 0.064, arm_z + 0.148),
        (-0.890, arm_y - 0.122, arm_z + 0.095),
        r_base=0.030, r_mid=0.017, n_seg=5, u_base=0.68, u_tip=0.98,
    )

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new("Summoner_DemonArm")
    bm.to_mesh(mesh)
    bm.free()
    mesh.update()
    obj = bpy.data.objects.new("Summoner_DemonArm", mesh)
    bpy.context.collection.objects.link(obj)
    obj.data.materials.append(mat_demon)

    for bi in range(32):
        obj.vertex_groups.new(name=f"b{bi:02d}")
    for v in obj.data.vertices:
        obj.vertex_groups["b28"].add([v.index], 1.0, "REPLACE")
    return obj


def build_enhanced_ps2_textures_and_tm3(raw_tex_dir, right_arm_uv_mask_pts, left_foot_uv_mask_pts, cape_back_uv_pts):
    """
    Creates two rich PS2 Clover Studio 256x256 diffuse textures (baking PBR normal-map relief + AO +
    custom God Hand Demon-Summoner artwork) and packs BOTH into a bit-exact dual-texture summoner.tm3!
      - tex[0]: Body / Tunic / Pants / Boots / Blazing Hell-Seal Right Gauntlet (from Image_3/4/5)
      - tex[1]: Silver / Hood / Yin-Yang Mask w/ Crimson Eyes / Obsidian Cape w/ Gold-Crimson Demon Crest (from Image_0/1/2)
    """
    tm3_path = os.path.join(EXPORT_DIR, "summoner.tm3")
    tex0_rt = os.path.join(EXPORT_DIR, "summoner_tex0_body_256.png")
    tex1_rt = os.path.join(EXPORT_DIR, "summoner_tex1_silver_256.png")
    tex2_rt = os.path.join(EXPORT_DIR, "summoner_tex2_demonarm_128.png")

    meta_json = os.path.join(TEX_DIR, "uv_regions.json")
    with open(meta_json, "w") as f:
        json.dump({
            "right_arm": right_arm_uv_mask_pts,
            "left_foot": left_foot_uv_mask_pts,
            "cape_back": cape_back_uv_pts,
        }, f)

    py_code = f"""
import os, struct, json, math
import numpy as np
from PIL import Image, ImageDraw, ImageEnhance, ImageFilter

raw_dir = {raw_tex_dir!r}
with open({meta_json!r}) as f:
    uv_reg = json.load(f)

def bake_pbr_to_ps2(albedo_path, mrao_path, norm_path, spec_w=0.22, gamma=0.94, gain=1.06):
    alb = np.array(Image.open(albedo_path).convert("RGB"), dtype=np.float32) / 255.0
    mrao = np.array(Image.open(mrao_path).convert("RGB"), dtype=np.float32) / 255.0
    nrm = np.array(Image.open(norm_path).convert("RGB"), dtype=np.float32) / 255.0 * 2.0 - 1.0
    # Normalize normal map and bake crisp PS2 studio key-light relief + AO + metallic sheen!
    nl = np.maximum(1e-4, np.linalg.norm(nrm, axis=2, keepdims=True))
    nrm = nrm / nl
    # Light from slightly above-front-right (tangent space: +Z out, +Y up, +X right)
    L = np.array([0.22, 0.34, 0.91], dtype=np.float32)
    L /= np.linalg.norm(L)
    ndotl = np.clip(np.sum(nrm * L[None, None, :], axis=2), 0.25, 1.0)
    # Subtle relief preserving gritty dark metal & hood contrast
    relief = 0.76 + 0.34 * ndotl
    # MRAO in glTF: G=roughness, B=metallic, R=AO (or fallback)
    rough = mrao[:, :, 1]
    metal = mrao[:, :, 2]
    # Controlled specular highlight bake on metallic silver/armor parts (no chalky washout!)
    spec = (metal * (1.0 - rough * 0.75)) * np.power(np.clip(ndotl, 0.0, 1.0), 4.0) * spec_w
    lit = alb * relief[:, :, None] + spec[:, :, None]
    lit = np.power(np.clip(lit, 0.0, 1.0), gamma) * gain
    lit = np.clip(lit * 255.0, 0, 255).astype(np.uint8)
    im = Image.fromarray(lit)
    im = ImageEnhance.Color(im).enhance(1.20)
    im = ImageEnhance.Contrast(im).enhance(1.12)
    return im

# --- TEXTURE 0: BODY / PANTS / BOOTS / BLAZING HELL-SEAL RIGHT GAUNTLET (Image_3, 4, 5) ---
im0 = bake_pbr_to_ps2(
    os.path.join(raw_dir, "Image_3.png"),
    os.path.join(raw_dir, "Image_4.png"),
    os.path.join(raw_dir, "Image_5.png"),
    spec_w=0.22, gamma=0.92, gain=1.08,
)
arr0 = np.array(im0, dtype=np.float32)

# 1. Ground the pale left foot into weathered dark charcoal leather with subtle crimson accent!
# Build pixel mask from actual left-foot UV triangles
lf_mask_im = Image.new("L", (1024, 1024), 0)
lf_draw = ImageDraw.Draw(lf_mask_im)
for tri in uv_reg["left_foot"]:
    pts = [(u * 1023.0, (1.0 - v) * 1023.0) for (u, v) in tri]
    lf_draw.polygon(pts, fill=255)
lf_mask_im = lf_mask_im.filter(ImageFilter.MaxFilter(5)).filter(ImageFilter.GaussianBlur(2))
lf_m = (np.array(lf_mask_im, dtype=np.float32) / 255.0)[:, :, None]
# Darken bright white pixels on left foot into dark oiled leather (matching right boot tone)
luma0 = 0.299 * arr0[:,:,0] + 0.587 * arr0[:,:,1] + 0.114 * arr0[:,:,2]
bright_lf = (lf_m[:, :, 0] > 0.1) & (luma0 > 110.0)
dark_boot = np.stack([
    arr0[:,:,0] * 0.28 + 18.0,
    arr0[:,:,1] * 0.24 + 14.0,
    arr0[:,:,2] * 0.25 + 16.0,
], axis=2)
blend_lf = lf_m * np.clip((luma0 - 95.0) / 80.0, 0.0, 1.0)[:, :, None]
arr0 = arr0 * (1.0 - blend_lf) + dark_boot * blend_lf

# 2. Infuse RIGHT forearm/hand (Summoner's Hand!) with blazing crimson-ember occult glow!
ra_mask_im = Image.new("L", (1024, 1024), 0)
ra_draw = ImageDraw.Draw(ra_mask_im)
for tri in uv_reg["right_arm"]:
    pts = [(u * 1023.0, (1.0 - v) * 1023.0) for (u, v) in tri]
    ra_draw.polygon(pts, fill=255)
ra_mask_im = ra_mask_im.filter(ImageFilter.MaxFilter(5)).filter(ImageFilter.GaussianBlur(3))
ra_m = (np.array(ra_mask_im, dtype=np.float32) / 255.0)
# Create glowing ember veins on right gauntlet/hand (higher glow on studs/ridges & darker folds!)
yy, xx = np.mgrid[0:1024, 0:1024]
rune_wave = 0.5 + 0.5 * np.sin(xx * 0.065 + yy * 0.045) * np.cos(xx * 0.035 - yy * 0.075)
ember_str = ra_m * (0.48 + 0.42 * np.power(rune_wave, 2.0))
hell_col = np.zeros_like(arr0)
hell_col[:, :, 0] = 235.0
hell_col[:, :, 1] = 48.0 + 95.0 * np.power(rune_wave, 2.5)
hell_col[:, :, 2] = 22.0
arr0 = np.clip(arr0 * (1.0 - ember_str[:, :, None] * 0.65) + hell_col * (ember_str[:, :, None] * 0.72), 0, 255)
im0 = Image.fromarray(arr0.astype(np.uint8))

# --- TEXTURE 1: SILVER / HOOD / YIN-YANG MASK / CAPE + DEMON SUMMONER CREST (Image_0, 1, 2) ---
im1 = bake_pbr_to_ps2(
    os.path.join(raw_dir, "Image_0.png"),
    os.path.join(raw_dir, "Image_1.png"),
    os.path.join(raw_dir, "Image_2.png"),
    spec_w=0.11, gamma=0.98, gain=1.01,
)

# Enhance crimson cape inner lining vibrancy & paint crisp Demon-Summoning Occult Crest on outer cape back!
arr1 = np.array(im1, dtype=np.float32)
# Boost crimson pixels (R significantly > G and B) so inner cape lining pops dramatically!
is_red = (arr1[:, :, 0] > arr1[:, :, 1] * 1.45 + 15.0) & (arr1[:, :, 0] > arr1[:, :, 2] * 1.45 + 15.0)
arr1[is_red, 0] = np.clip(arr1[is_red, 0] * 1.32 + 18.0, 0, 255)
arr1[is_red, 1] = np.clip(arr1[is_red, 1] * 0.90, 0, 255)
arr1[is_red, 2] = np.clip(arr1[is_red, 2] * 0.92, 0, 255)
im1 = Image.fromarray(arr1.astype(np.uint8))

draw1 = ImageDraw.Draw(im1)

# 1. Paint bold glowing crimson-and-gold Demon-Summoning Crest directly onto the outer cape back UV center!
# Compute exact centroid & axis of cape_back UV triangles!
cb_tris = uv_reg["cape_back"]
if cb_tris:
    all_u = [u for tri in cb_tris for (u, v) in tri]
    all_v = [v for tri in cb_tris for (u, v) in tri]
    # Center of upper-mid cape back (best visibility in 3rd-person God Hand camera!)
    u_min, u_max = min(all_u), max(all_u)
    v_min, v_max = min(all_v), max(all_v)
    cx = int(((u_min + u_max) * 0.50) * 1023.0)
    cy = int((1.0 - (v_min + v_max) * 0.50) * 1023.0)
    # The cape strip in Image_0 runs slightly tilted horizontally (u=0.05..0.90, v=0.25..0.65)
    # Place occult hexagram crest cleanly centered on the outer charcoal cape strip!
    R = 112
    # Outer double magic circle (crimson + antique gold)
    for dr, col in [(6, (150, 22, 26)), (0, (225, 170, 58)), (-14, (185, 28, 32)), (-22, (230, 175, 62))]:
        rr = R + dr
        draw1.ellipse([cx - rr, cy - rr, cx + rr, cy + rr], outline=col, width=7 if dr in (0, -22) else 5)
    # Inverted occult pentagram / 6-point demon seal inside circle
    for offset_deg, col, w in [(0, (230, 42, 36), 8), (180, (235, 185, 72), 7)]:
        pts = []
        for k in range(3):
            a = math.radians(offset_deg + k * 120 - 90)
            pts.append((cx + math.cos(a) * (R - 20), cy + math.sin(a) * (R - 20)))
        draw1.polygon(pts, outline=col)
        for i in range(3):
            draw1.line([pts[i], pts[(i + 1) % 3]], fill=col, width=w)
    # Glowing crimson demonic eye/core at crest center
    draw1.ellipse([cx - 26, cy - 26, cx + 26, cy + 26], fill=(175, 20, 26), outline=(245, 200, 90), width=5)
    draw1.ellipse([cx - 10, cy - 18, cx + 10, cy + 18], fill=(255, 195, 75))
    # Decorative crimson-gold border trim along the cape hem
    print(f"[TEX1] Painted Demon-Summoning Cape Crest at ({{cx}}, {{cy}}), R={{R}}")

# 2. Keep the iconic stark Obsidian & Bone Yin-Yang Mask crisp and razor-clean (no misplaced overlay dots)!

# 3. Paint dedicated burnished Hell-Seal Blood-Iron & Molten-Gold Swatch in top-right corner of tex[1]
#    (U=[0.88..0.99], V=[0.88..0.99] -> x=[900..1020], y=[0..124]) for our 3D Hell-Seal Arm-Rings!
draw1.rectangle([890, 0, 1024, 134], fill=(135, 18, 22))
draw1.rectangle([945, 0, 1024, 82], fill=(228, 104, 24))
draw1.rectangle([965, 12, 1012, 65], fill=(252, 178, 52))

# --- TEXTURE 2: TRANSFORMING 3D DEMON ARM (Sleek Capcom/Devil-Bringer Obsidian Carapace + Bold Molten Magma Veins!) ---
# Left 65% (x=0..166 of 256): Smooth charcoal-obsidian demonic plates with crisp glowing red-orange magma veins (ZERO speckled static!)
# Right 35% (x=166..256 of 256): Dark obsidian horn base -> vivid blood crimson -> incandescent molten-gold claw tips!
yy2, xx2 = np.mgrid[0:256, 0:256].astype(np.float32)
arr2 = np.zeros((256, 256, 3), dtype=np.float32)
# Smooth sculpted dark obsidian muscle/carapace base shading (deep black-burgundy plates + subtle longitudinal ridges)
ridge_long = 0.5 + 0.5 * np.cos(xx2 * (2.0 * math.pi / 26.0))
knuckle_heat = np.clip((68.0 - yy2) / 68.0, 0.0, 1.0)
arr2[:, :, 0] = 24.0 + 28.0 * ridge_long + 62.0 * np.power(knuckle_heat, 1.8)
arr2[:, :, 1] = 10.0 + 10.0 * ridge_long + 16.0 * np.power(knuckle_heat, 2.2)
arr2[:, :, 2] = 14.0 + 14.0 * ridge_long + 10.0 * knuckle_heat

# Draw crisp, bold, glowing volcanic magma veins & occult demonic runes with PIL + smooth bloom!
im2_base = Image.fromarray(np.clip(arr2, 0, 255).astype(np.uint8))
glow_layer = Image.new("RGB", (256, 256), (0, 0, 0))
gd = ImageDraw.Draw(glow_layer)
vein_paths = [
    [(18, 250), (26, 200), (14, 150), (30, 102), (20, 56), (34, 10)],
    [(56, 252), (48, 198), (64, 148), (50, 96), (62, 48), (52, 6)],
    [(94, 250), (104, 195), (86, 142), (102, 88), (90, 44), (100, 8)],
    [(132, 252), (122, 202), (140, 152), (126, 98), (144, 52), (132, 10)],
    # Branching hell-veins across wrist & knuckles!
    [(26, 200), (50, 172), (64, 148)],
    [(64, 148), (86, 142), (122, 126)],
    [(30, 102), (50, 96), (76, 74), (102, 88)],
    [(20, 56), (52, 42), (90, 44), (128, 36), (158, 48)],
    [(14, 22), (56, 16), (98, 22), (144, 16)],
]
# Pass 1: Wide crimson magma bloom
for pts in vein_paths:
    gd.line(pts, fill=(195, 24, 10), width=7)
glow_bloom = glow_layer.filter(ImageFilter.GaussianBlur(radius=4.5))
# Pass 2: Bright molten orange-red core
core_layer = Image.new("RGB", (256, 256), (0, 0, 0))
cd = ImageDraw.Draw(core_layer)
for pts in vein_paths:
    cd.line(pts, fill=(255, 88, 18), width=3)
    cd.line(pts, fill=(255, 210, 75), width=1)
core_soft = core_layer.filter(ImageFilter.GaussianBlur(radius=0.8))

arr2 = np.clip(
    np.array(im2_base, dtype=np.float32) +
    np.array(glow_bloom, dtype=np.float32) * 1.15 +
    np.array(core_soft, dtype=np.float32) * 1.10,
    0, 255,
)
# Right region (u > 0.65, x >= 166): sleek obsidian base -> vivid crimson -> white-hot molten gold claw tips!
t_claw = np.clip((xx2 - 166.0) / 88.0, 0.0, 1.0)
claw_mask = (xx2 >= 166.0)
tc_m = t_claw[claw_mask]
arr2[claw_mask, 0] = np.clip(32.0 + 223.0 * np.power(tc_m, 0.55), 0, 255)
arr2[claw_mask, 1] = np.clip(8.0 + 205.0 * np.power(tc_m, 1.75), 0, 255)
arr2[claw_mask, 2] = np.clip(12.0 + 88.0 * np.power(tc_m, 2.8), 0, 255)
im2 = Image.fromarray(arr2.astype(np.uint8))
im2.save(os.path.join({TEX_DIR!r}, "summoner_tex2_demonarm_256.png"))

# Save 1024 previews for debugging
im0.save(os.path.join({TEX_DIR!r}, "summoner_tex0_body_1024.png"))
im1.save(os.path.join({TEX_DIR!r}, "summoner_tex1_silver_1024.png"))

# Quantize & swizzle ALL 3 textures into ONE triple-texture native PS2 TM3!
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
    base_tpl = bytes(f.read())

def encode_one_tim3(im_rgb, rt_png_path):
    im256 = im_rgb.resize((256, 256), Image.Resampling.LANCZOS)
    q = im256.quantize(colors=256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    pal = np.array(q.getpalette()[:256*3], dtype=np.uint8).reshape(256, 3)
    clut_lin = np.zeros((256, 4), dtype=np.uint8)
    clut_lin[:, :3] = pal
    clut_lin[:, 3] = 0x80
    idx_2d = np.array(q, dtype=np.uint8)

    tpl = bytearray(base_tpl)
    clut_sz, img_sz, hdr_sz = struct.unpack_from("<IIH", tpl, 0x14)
    img_off = 0x10 + hdr_sz
    clut_off = img_off + img_sz
    tpl[img_off:img_off+img_sz] = swizzle8(idx_2d).tobytes()
    tpl[clut_off:clut_off+clut_sz] = csm1_swizzle_clut(clut_lin).tobytes()

    # Round-trip verify
    dec_idx = unswizzle8(np.frombuffer(tpl[img_off:img_off+img_sz], dtype=np.uint8), 256, 256)
    dec_clut = csm1_swizzle_clut(np.frombuffer(tpl[clut_off:clut_off+clut_sz], dtype=np.uint8).reshape(256, 4))
    dec_rgb = dec_clut[dec_idx, :3]
    assert np.array_equal(dec_rgb, pal[idx_2d])
    Image.fromarray(dec_rgb).save(rt_png_path)
    rmse = float(np.sqrt(np.mean((dec_rgb.astype(float) - np.array(im256, dtype=float))**2)))
    return bytes(tpl), rmse

tim0, rmse0 = encode_one_tim3(im0, {tex0_rt!r})
tim1, rmse1 = encode_one_tim3(im1, {tex1_rt!r})
tim2, rmse2 = encode_one_tim3(im2, {tex2_rt!r})

off0 = 0x40
off1 = (off0 + len(tim0) + 63) & ~63
off2 = (off1 + len(tim1) + 63) & ~63
total_sz = (off2 + len(tim2) + 63) & ~63
tm3 = bytearray(total_sz)
tm3[0:4] = b"TM3\\x00"
struct.pack_into("<IIIIII", tm3, 4, 3, 4, 0, off0, off1, off2)
tm3[off0:off0+len(tim0)] = tim0
tm3[off1:off1+len(tim1)] = tim1
tm3[off2:off2+len(tim2)] = tim2
with open({tm3_path!r}, "wb") as f:
    f.write(tm3)

print(json.dumps({{"size": len(tm3), "rmse0": rmse0, "rmse1": rmse1, "rmse2": rmse2}}))
"""
    res = subprocess.run(["python3", "-c", py_code], check=True, capture_output=True, text=True)
    for l in res.stdout.strip().splitlines()[:-1]:
        print(l)
    info = json.loads(res.stdout.strip().splitlines()[-1])
    print(f"[TM3] Wrote triple-texture {tm3_path} ({info['size']:,} B), bit-exact, RMSE0={info['rmse0']:.2f}, RMSE1={info['rmse1']:.2f}, RMSE2={info['rmse2']:.2f}")
    return tm3_path, tex0_rt, tex1_rt, tex2_rt, info["size"], info["rmse0"], info["rmse1"]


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
        p0, p1, p2 = verts_data[a]["pos"], verts_data[b]["pos"], verts_data[c]["pos"]
        e1 = (p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2])
        e2 = (p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2])
        return (
            e1[1] * e2[2] - e1[2] * e2[1],
            e1[2] * e2[0] - e1[0] * e2[2],
            e1[0] * e2[1] - e1[1] * e2[0],
        )

    def dot3(u, v):
        return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]

    deg = sorted(((len(edge_to_tris[(b, a)]) + len(edge_to_tris[(c, b)]) + len(edge_to_tris[(a, c)]), ti)
                  for ti, (a, b, c) in enumerate(tris)))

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
                        nxt = ta if (ta != prev2 and ta != prev1) else (tb if (tb != prev2 and tb != prev1) else tc)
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


def export_summoner_scr(submesh_specs):
    """
    Exports native PS2 SCR/MDB with 3 submeshes:
      sub[0]: Body/Tunic/Pants/Boots (tex_idx = 0)
      sub[1]: Hood/Mask/Chestplate/Left Gauntlet/Hell-Seal Rings (tex_idx = 1)
      sub[2]: Dynamic Cape (tex_idx = 1, driven by b02 -> b29 -> b30 -> b31!)
    """
    sub_payloads = []
    total_tris = 0
    total_strip_verts = 0
    min_y_ps2 = 1e9
    max_y_ps2 = -1e9

    for gi, (objs, tex_idx, label) in enumerate(submesh_specs):
        verts_data = []
        tris = []
        v_key_map = {}

        for obj in objs:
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

                    # Brighten vertex color slightly on Hell-Seal Rings & Demon Arm so they glow vividly on PS2!
                    if "DemonArm" in obj.name:
                        vcol = (0xB8, 0x94, 0x86, 0x80)
                    elif "HellSeal" in obj.name:
                        vcol = (0xA8, 0x90, 0x80, 0x80)
                    else:
                        vcol = (0x80, 0x80, 0x80, 0x80)

                    key = (
                        round(px, 5), round(py, 5), round(pz, 5),
                        int(round(nx * 127)), int(round(ny * 127)), int(round(nz * 127)),
                        int(round(u * 4096)), int(round(-vv * 4096)),
                        weights, vcol,
                    )
                    if key not in v_key_map:
                        v_key_map[key] = len(verts_data)
                        verts_data.append({
                            "pos": (px, py, pz),
                            "nrm": (nx, ny, nz),
                            "uv": (u, vv),
                            "col": vcol,
                            "weights": weights,
                        })
                    tri_vi.append(v_key_map[key])

                p0, p1, p2 = verts_data[tri_vi[0]]["pos"], verts_data[tri_vi[1]]["pos"], verts_data[tri_vi[2]]["pos"]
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
        print(f"[MDB] sub[{gi}] ({label}, tex={tex_idx}): tris={len(tris)}, uniq={len(verts_data)}, strip={len(strip)} ({len(strip)/max(1,len(tris)):.2f} v/tri)")
        sub_payloads.append((verts_data, strip, tex_idx))

    def align_up(v, a):
        return (v + a - 1) & ~(a - 1)

    pl00_bone_bytes = extract_pl00_32_bones()
    n_subs = len(sub_payloads)
    bone_rel = align_up(0x20 + n_subs * 4, 16)
    first_vb = align_up(bone_rel + 32 * 16, 16)

    sub_blobs, sub_rels = [], []
    cur = first_vb
    for verts_data, strip, tex_idx in sub_payloads:
        vcnt = len(strip)
        pos_off = 0x20
        nrm_off = align_up(pos_off + vcnt * 16, 16)
        uv_off = align_up(nrm_off + vcnt * 4, 16)
        col_off = align_up(uv_off + vcnt * 4, 16)
        wei_off = align_up(col_off + vcnt * 4, 16)
        vb_sz = align_up(wei_off + vcnt * 8, 16)

        buf = bytearray(vb_sz)
        struct.pack_into("<IIIIIHH", buf, 0, pos_off, nrm_off, uv_off, col_off, wei_off, vcnt, tex_idx)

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

    # Exact 16-byte aligned SCR header (verified in GodlyHandMan atomic hot-swap fix!)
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

    scr_path = os.path.join(EXPORT_DIR, "summoner.scr")
    with open(scr_path, "wb") as f:
        f.write(scr)
    print(f"[SCR] Wrote {scr_path} ({len(scr):,} B), total_tris={total_tris}, strip_verts={total_strip_verts}, Y=[{min_y_ps2:.4f},{max_y_ps2:.4f}]")
    return scr_path, len(scr), total_tris, total_strip_verts, min_y_ps2, max_y_ps2


def reimport_scr_into_blender(scr_path, tex0_path, tex1_path, tex2_path, skel_bones):
    with open(scr_path, "rb") as f:
        scr = f.read()
    assert scr[0:4] == b"scr\x00"
    ncnt = struct.unpack_from("<H", scr, 8)[0]
    mats = [make_material("RT_Body", tex0_path), make_material("RT_Silver", tex1_path), make_material("RT_DemonArm", tex2_path)]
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
                nb = nb.normalized() if nb.length > 1e-5 else Vector((0, 0, 1))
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

            mesh = bpy.data.meshes.new(f"RT_Summoner_Sub{si}")
            mesh.from_pydata([tuple(v) for v in verts_bl], [], faces_vi)
            uv_layer = mesh.uv_layers.new(name="UVMap")
            for poly, uvs in zip(mesh.polygons, face_uvs):
                poly.use_smooth = True
                for li, uv in zip(poly.loop_indices, uvs):
                    uv_layer.data[li].uv = uv
            mesh.update()
            mesh.normals_split_custom_set_from_vertices(nrms_bl)
            obj = bpy.data.objects.new(f"RT_Summoner_Sub{si}", mesh)
            bpy.context.collection.objects.link(obj)
            obj.data.materials.append(mats[min(tex_idx, len(mats) - 1)])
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
        bg.inputs["Color"].default_value = (0.14, 0.14, 0.18, 1.0)
        bg.inputs["Strength"].default_value = 0.95

    def add_light(name, loc, rot_deg, energy, size=2.0, color=(1.0, 1.0, 1.0)):
        ldata = bpy.data.lights.new(name, type="AREA")
        ldata.energy = energy
        ldata.size = size
        ldata.color = color
        lobj = bpy.data.objects.new(name, ldata)
        bpy.context.collection.objects.link(lobj)
        lobj.location = loc
        lobj.rotation_euler = tuple(math.radians(a) for a in rot_deg)

    add_light("Key", (2.2, -3.0, 2.8), (58, 0, 36), 280.0, size=2.2, color=(1.0, 0.96, 0.92))
    add_light("Fill", (-2.6, -2.2, 1.8), (72, 0, -48), 140.0, size=2.8, color=(0.86, 0.92, 1.0))
    add_light("Rim", (0.0, 3.2, 2.4), (118, 0, 180), 220.0, size=2.0, color=(1.0, 0.88, 0.82))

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
sheet = Image.new("RGB", (cols * tw, rows * th), (22, 22, 28))
draw = ImageDraw.Draw(sheet)
for idx, (tp, label) in enumerate(tiles):
    r, c = idx // cols, idx % cols
    im = Image.open(tp).convert("RGB").resize((tw, th), Image.Resampling.LANCZOS)
    sheet.paste(im, (c * tw, r * th))
    draw.rectangle([c * tw + 6, r * th + 6, c * tw + 6 + len(label) * 7 + 12, r * th + 26], fill=(15, 12, 18))
    draw.text((c * tw + 12, r * th + 10), label, fill=(255, 215, 110))
sheet.save({out_path!r})
"""
    subprocess.run(["python3", "-c", py_code], check=True)
    print(f"[RENDER] Saved contact sheet {out_path}")


def pose_bone_ps2(arm_obj, bname, bl_euler_deg, ps2_loc_delta=(0, 0, 0)):
    pb = arm_obj.pose.bones.get(bname)
    if pb is None:
        return
    R_world = Euler(tuple(math.radians(a) for a in bl_euler_deg), "XYZ").to_matrix()
    R_rest = pb.bone.matrix_local.to_3x3()
    R_local = R_rest.transposed() @ R_world @ R_rest
    pb.rotation_mode = "QUATERNION"
    pb.rotation_quaternion = R_local.to_quaternion()
    loc_w = Vector((ps2_loc_delta[0], -ps2_loc_delta[2], ps2_loc_delta[1]))
    pb.location = R_rest.transposed() @ loc_w


def reset_pose(arm_obj):
    for pb in arm_obj.pose.bones:
        pb.rotation_mode = "QUATERNION"
        pb.rotation_quaternion = (1, 0, 0, 0)
        pb.location = Vector((0, 0, 0))
        pb.scale = Vector((1, 1, 1))


def decimate_preserve_weights(obj, target_tris):
    cur_tris = sum(len(p.vertices) - 2 for p in obj.data.polygons)
    if cur_tris <= target_tris or cur_tris == 0:
        return cur_tris
    ratio = clamp(target_tris / float(cur_tris), 0.05, 0.99)
    mod = obj.modifiers.new("Decimate", "DECIMATE")
    mod.decimate_type = "COLLAPSE"
    mod.ratio = ratio
    mod.use_collapse_triangulate = True
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    bpy.ops.object.modifier_apply(modifier=mod.name)
    obj.select_set(False)
    for p in obj.data.polygons:
        p.use_smooth = True
    obj.data.update()
    return sum(len(p.vertices) - 2 for p in obj.data.polygons)


def main():
    with open(SKELETON_JSON, "r") as f:
        skel_bones = json.load(f)["bones"]

    # ------------------------------------------------------------------
    # STAGE 1: Import Shadowkin Mage GLB in Built-in Armature|TPose
    # ------------------------------------------------------------------
    clear_scene()
    bpy.ops.import_scene.gltf(filepath=GLB_PATH)
    for o in list(bpy.data.objects):
        if o.name.startswith("Icosphere"):
            bpy.data.objects.remove(o, do_unlink=True)

    # Save raw PBR textures to TEX_DIR/raw
    raw_tex_dir = os.path.join(TEX_DIR, "raw")
    os.makedirs(raw_tex_dir, exist_ok=True)
    for im in bpy.data.images:
        p = os.path.join(raw_tex_dir, f"{im.name}.png")
        im.filepath_raw = p
        im.file_format = "PNG"
        im.save()

    arm_src = next(o for o in bpy.data.objects if o.type == "ARMATURE")
    arm_src.animation_data.action = bpy.data.actions["Armature|TPose"]
    bpy.context.scene.frame_set(0)
    bpy.context.view_layer.update()

    # Bake evaluated TPose world-space mesh copies (preserving all 152 CC vertex weights & UVs!)
    deps = bpy.context.evaluated_depsgraph_get()
    baked_objs = {}
    for o in list(bpy.data.objects):
        if o.type != "MESH":
            continue
        mat_name = o.data.materials[0].name if o.data.materials and o.data.materials[0] else o.name
        eo = o.evaluated_get(deps)
        me_eval = eo.to_mesh()
        new_me = bpy.data.meshes.new(f"Baked_{mat_name}")
        new_me.from_pydata(
            [tuple(eo.matrix_world @ v.co) for v in me_eval.vertices],
            [],
            [list(p.vertices) for p in me_eval.polygons],
        )
        # Copy active UVMap
        src_uv = me_eval.uv_layers.active.data
        dst_uv = new_me.uv_layers.new(name="UVMap").data
        for li in range(len(new_me.loops)):
            dst_uv[li].uv = (src_uv[li].uv.x, src_uv[li].uv.y)
        for p in new_me.polygons:
            p.use_smooth = True
        new_me.update()

        new_obj = bpy.data.objects.new(f"Baked_{mat_name}", new_me)
        bpy.context.collection.objects.link(new_obj)
        # Copy all 152 CC vertex groups cleanly
        src_vg_names = [vg.name for vg in o.vertex_groups]
        for gn in src_vg_names:
            new_obj.vertex_groups.new(name=gn)
        for vi, v in enumerate(me_eval.vertices):
            for g in v.groups:
                if g.weight > 1e-4:
                    new_obj.vertex_groups[g.group].add([vi], g.weight, "REPLACE")
        eo.to_mesh_clear()
        baked_objs[mat_name] = new_obj

    # Remove raw glTF hierarchy
    for o in list(bpy.data.objects):
        if o not in baked_objs.values():
            bpy.data.objects.remove(o, do_unlink=True)

    obj_pants = baked_objs["Pants"]
    obj_silver = baked_objs["Silver"]

    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(BLEND_DIR, "summoner_v01_base.blend"))
    print("[v01] Saved summoner_v01_base.blend")

    # ------------------------------------------------------------------
    # STAGE 2: Align Proportionally 1:1 to Gene's pl00 Skeleton + Collect UV Masks
    # ------------------------------------------------------------------
    # Measure raw min Z (ground) & wrist X & shoulder Y/Z
    all_v_ps2 = [bl_to_ps2(v.co) for o in (obj_pants, obj_silver) for v in o.data.vertices]
    raw_min_y = min(p[1] for p in all_v_ps2)
    raw_max_y = max(p[1] for p in all_v_ps2)
    print(f"[Align] Raw TPose Y=[{raw_min_y:.4f}, {raw_max_y:.4f}] (h={raw_max_y - raw_min_y:.4f})")

    # Smooth joint-matching warp onto Gene's exact pl00 skeleton:
    #   - Feet grounded flush at Y = 0.0004
    #   - Height scaled cleanly so head/hood sits at Y = 1.88m (shoulders dead-center at Y = 1.508m!)
    #   - Arm span X scaled 0.955x (wrists at +-0.701m matching b10/b16!)
    #   - Arms Z gently nudged +0.025m from -0.060 -> -0.035m matching b07..b10 / b13..b16!
    #   - Legs Z gently aligned to 0.000m (ankles at X=+-0.092, Z=0.000!)
    y_scale = 1.880 / max(0.1, (raw_max_y - raw_min_y))
    for o in (obj_pants, obj_silver):
        for v in o.data.vertices:
            px, py, pz = bl_to_ps2(v.co)
            py = (py - raw_min_y) * y_scale + 0.0004
            # Slight upper-torso & arm alignment to Gene's shoulder/wrist axis
            t_arm = smoothstep(0.16, 0.28, abs(px)) * smoothstep(1.32, 1.44, py)
            px = px * (0.955 if abs(px) > 0.14 else 0.975)
            # Nudge shoulder/arm centerline from Z=-0.060 -> Z=-0.034 matching pl00!
            pz = pz * 0.97 + 0.026 * t_arm
            # Pull arms Y gently onto exact 1.508 axis
            py = py + (1.508 - 1.488) * 0.45 * t_arm
            # Keep soles completely flat on ground
            if py < 0.004:
                py = 0.0004
            # Solid gloved-hand knuckle shaping & natural pre-curve on fingers (|x| > 0.775, y > 1.44):
            # Keeps fingers thick, meaty & compact (never paper-thin needles!) so b26/b27 folds flush into a SOLID FIST!
            ax = abs(px)
            if ax > 0.775 and py > 1.44:
                sx = -1.0 if px < 0.0 else 1.0
                dx1 = min(ax - 0.775, 0.095) * 0.84
                dy1 = (py - 1.500) * 1.55  # Thicken gloved digits vertically so they NEVER decimate to thin needles!
                ang1 = math.radians(24.0) * smoothstep(0.0, 0.045, dx1) + math.radians(32.0) * smoothstep(0.040, 0.080, dx1)
                ca, sa = math.cos(ang1), math.sin(ang1)
                nx_rel = dx1 * ca + dy1 * sa
                ny_rel = -dx1 * sa + dy1 * ca
                px = sx * (0.775 + nx_rel)
                py = 1.500 + ny_rel
            v.co = ps2_to_bl((px, py, pz))
        o.data.update()

    # Collect exact UV triangles for right forearm/hand (tex0), left foot (tex0), and cape back (tex1)!
    def collect_uv_tris(obj, pred):
        uv_data = obj.data.uv_layers.active.data
        vg_names = {vg.index: vg.name for vg in obj.vertex_groups}
        out_tris = []
        for p in obj.data.polygons:
            c_ps2 = tuple(sum(bl_to_ps2(obj.data.vertices[vi].co)[k] for vi in p.vertices) / len(p.vertices) for k in range(3))
            fn_ps2 = bl_to_ps2(p.normal)
            cw = max((g.weight for vi in p.vertices for g in obj.data.vertices[vi].groups if vg_names.get(g.group, "").startswith("Cloak")), default=0.0)
            if pred(c_ps2, fn_ps2, cw):
                vis = list(p.loop_indices)
                for k in range(1, len(vis) - 1):
                    out_tris.append([
                        (float(uv_data[vis[0]].uv.x), float(uv_data[vis[0]].uv.y)),
                        (float(uv_data[vis[k]].uv.x), float(uv_data[vis[k]].uv.y)),
                        (float(uv_data[vis[k + 1]].uv.x), float(uv_data[vis[k + 1]].uv.y)),
                    ])
        return out_tris

    ra_tris = collect_uv_tris(obj_pants, lambda c, n, cw: c[0] < -0.45 and c[1] > 1.36)
    lf_tris = collect_uv_tris(obj_pants, lambda c, n, cw: c[0] > 0.01 and c[1] < 0.16)
    cb_tris = collect_uv_tris(obj_silver, lambda c, n, cw: cw > 0.30 and n[2] < -0.25 and 0.45 < c[1] < 1.48)
    print(f"[UV Regions] right_arm={len(ra_tris)} tris, left_foot={len(lf_tris)} tris, cape_back={len(cb_tris)} tris")

    # Build enhanced PS2 Clover Studio triple-texture TM3 (Body, Silver/Cape, Transforming 3D Demon Arm)!
    tm3_path, tex0_rt, tex1_rt, tex2_rt, tm3_size, rmse0, rmse1 = build_enhanced_ps2_textures_and_tm3(
        raw_tex_dir, ra_tris, lf_tris, cb_tris
    )
    mat_body = make_material("Summoner_PS2_Body", tex0_rt)
    mat_silver = make_material("Summoner_PS2_Silver", tex1_rt)
    mat_demon = make_material("Summoner_PS2_DemonArm", tex2_rt)

    # ------------------------------------------------------------------
    # STAGE 3: Split Cape into Dedicated Dynamic Submesh + Remap 152 -> 32 Bones + Add Hell-Seal Rings
    # ------------------------------------------------------------------
    # Split obj_silver into obj_armor (mask/hood/chest/silver gauntlet) and obj_cape (Cloak1..Cloak8 faces!)
    cloak_vgs = {vg.index for vg in obj_silver.vertex_groups if vg.name.startswith("Cloak")}
    cape_face_idxs = set()
    for p in obj_silver.data.polygons:
        cw = sum(
            max((g.weight for g in obj_silver.data.vertices[vi].groups if g.group in cloak_vgs), default=0.0)
            for vi in p.vertices
        ) / len(p.vertices)
        # Also catch lower hanging cloak verts behind Z < -0.135 below shoulders
        c_ps2 = tuple(sum(bl_to_ps2(obj_silver.data.vertices[vi].co)[k] for vi in p.vertices) / len(p.vertices) for k in range(3))
        if cw > 0.20 or (c_ps2[2] < -0.145 and c_ps2[1] < 1.50 and abs(c_ps2[0]) < 0.38):
            cape_face_idxs.add(p.index)

    def extract_subset_object(src_obj, name, keep_face_set, mat):
        bm = bmesh.new()
        bm.from_mesh(src_obj.data)
        bm.faces.ensure_lookup_table()
        del_faces = [f for f in bm.faces if f.index not in keep_face_set]
        bmesh.ops.delete(bm, geom=del_faces, context="FACES")
        # Remove loose verts
        loose = [v for v in bm.verts if not v.link_faces]
        if loose:
            bmesh.ops.delete(bm, geom=loose, context="VERTS")
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        me = bpy.data.meshes.new(name)
        bm.to_mesh(me)
        bm.free()
        for p in me.polygons:
            p.use_smooth = True
        me.update()
        ob = bpy.data.objects.new(name, me)
        bpy.context.collection.objects.link(ob)
        ob.data.materials.append(mat)
        for vg in src_obj.vertex_groups:
            ob.vertex_groups.new(name=vg.name)
        # Re-read vertex weights from bmesh deform layer? Easier: duplicate object and delete unwanted faces so Blender preserves 100% of vertex groups!
        bpy.data.objects.remove(ob, do_unlink=True)
        bpy.data.meshes.remove(me)

        dup = src_obj.copy()
        dup.data = src_obj.data.copy()
        dup.name = name
        bpy.context.collection.objects.link(dup)
        bm2 = bmesh.new()
        bm2.from_mesh(dup.data)
        bm2.faces.ensure_lookup_table()
        del2 = [f for f in bm2.faces if f.index not in keep_face_set]
        bmesh.ops.delete(bm2, geom=del2, context="FACES")
        loose2 = [v for v in bm2.verts if not v.link_faces]
        if loose2:
            bmesh.ops.delete(bm2, geom=loose2, context="VERTS")
        bmesh.ops.recalc_face_normals(bm2, faces=bm2.faces)
        bm2.to_mesh(dup.data)
        bm2.free()
        for p in dup.data.polygons:
            p.use_smooth = True
        dup.data.materials.clear()
        dup.data.materials.append(mat)
        dup.data.update()
        return dup

    all_silver_faces = set(range(len(obj_silver.data.polygons)))
    obj_cape = extract_subset_object(obj_silver, "Summoner_Cape", cape_face_idxs, mat_silver)
    obj_armor = extract_subset_object(obj_silver, "Summoner_ArmorMask", all_silver_faces - cape_face_idxs, mat_silver)
    bpy.data.objects.remove(obj_silver, do_unlink=True)

    obj_body = obj_pants
    obj_body.name = "Summoner_Body"
    obj_body.data.materials.clear()
    obj_body.data.materials.append(mat_body)

    # Contour upper cape slightly behind scapulae so ZERO body clipping occurs during punches/dodges!
    for v in obj_cape.data.vertices:
        px, py, pz = bl_to_ps2(v.co)
        if py < 1.48 and pz > -0.175:
            t_back = smoothstep(1.48, 1.10, py)
            pz = min(pz, -0.165 - 0.025 * t_back)
        # Keep cape hem cleanly above ground (Y >= 0.16m)
        if py < 0.16:
            py = 0.16
        v.co = ps2_to_bl((px, py, pz))
    obj_cape.data.update()

    # Remap artist 152-bone CC weights -> exact 32 pl00 bones BEFORE decimation (Blender preserves VG weights during Decimate!)
    remap_vertex_weights_to_pl00(obj_body, is_cape=False)
    remap_vertex_weights_to_pl00(obj_armor, is_cape=False)
    remap_vertex_weights_to_pl00(obj_cape, is_cape=True)

    # Hard anatomical weight-spike guard: verify ZERO foot/leg verts mapped to arm/head bones & vice versa!
    for chk_obj in (obj_body, obj_armor):
        vg_map = {vg.index: int(vg.name[1:]) for vg in chk_obj.vertex_groups if vg.name.startswith("b")}
        bad_low = 0
        bad_high = 0
        for v in chk_obj.data.vertices:
            px, py, pz = bl_to_ps2(chk_obj.matrix_world @ v.co)
            for g in v.groups:
                if g.weight <= 1e-3:
                    continue
                bi = vg_map.get(g.group, -1)
                if py < 0.70 and (3 <= bi <= 16 or bi >= 29):
                    bad_low += 1
                if py > 1.25 and (18 <= bi <= 25):
                    bad_high += 1
        print(f"[WEIGHT AUDIT] {chk_obj.name}: low_arm_spikes={bad_low}, high_leg_spikes={bad_high}")
        assert bad_low == 0 and bad_high == 0, f"Anatomical weight mismatch in {chk_obj.name}!"

    # Targeted per-part decimation to fit comfortably under Gene's 3,823 tri & 470,656 B budget!
    # Keep extra density on mask/hood/chestplate/hands and clean smooth silhouette on body + cape + 3D Demon Arm!
    t_body = decimate_preserve_weights(obj_body, 1580)
    t_armor = decimate_preserve_weights(obj_armor, 900)
    t_cape = decimate_preserve_weights(obj_cape, 280)
    obj_rings = add_hell_seal_gauntlet_rings(mat_silver)
    t_rings = sum(len(p.vertices) - 2 for p in obj_rings.data.polygons)
    obj_demon_arm = add_transforming_demon_arm(mat_demon)
    t_demon = sum(len(p.vertices) - 2 for p in obj_demon_arm.data.polygons)
    tot_t = t_body + t_armor + t_cape + t_rings + t_demon
    print(f"[v02] Decimated tris: body={t_body}, armor_mask={t_armor}, cape={t_cape}, hell_seal_rings={t_rings}, demon_arm={t_demon} -> TOTAL={tot_t} tris")

    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(BLEND_DIR, "summoner_v02_modified_retopo.blend"))
    print("[v02] Saved summoner_v02_modified_retopo.blend")

    # ------------------------------------------------------------------
    # STAGE 4: Attach to Gene's 32-Bone Armature -> summoner_v03_rigged.blend
    # ------------------------------------------------------------------
    arm_obj = build_gene_armature(skel_bones)
    for o in (obj_body, obj_armor, obj_cape, obj_rings, obj_demon_arm):
        mod = o.modifiers.new("Armature", "ARMATURE")
        mod.object = arm_obj
        o.parent = arm_obj

    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(BLEND_DIR, "summoner_v03_rigged.blend"))
    print("[v03] Saved summoner_v03_rigged.blend")

    # ------------------------------------------------------------------
    # STAGE 5: Export Native PS2 SCR/MDB -> summoner.scr
    # ------------------------------------------------------------------
    scr_path, scr_size, exp_tris, exp_strip_verts, min_y_ps2, max_y_ps2 = export_summoner_scr([
        ([obj_body], 0, "body_tunic_boots_fists"),
        ([obj_armor, obj_rings], 1, "armor_mask_hellseal"),
        ([obj_cape], 1, "cape_b29_b31"),
        ([obj_demon_arm], 2, "transforming_demon_arm_b28"),
    ])
    combined_sz = tm3_size + scr_size
    print(f"[BUDGET] TM3={tm3_size:,} B + SCR={scr_size:,} B = {combined_sz:,} B / 470,656 B ({100.0*combined_sz/470656.0:.1f}%, {470656-combined_sz:,} B spare!)")
    assert combined_sz <= 465000, f"Exceeded pl00 budget: {combined_sz}"

    # ------------------------------------------------------------------
    # STAGE 6: Round-Trip Re-Import Audit & Studio Visual Verification Renders
    # ------------------------------------------------------------------
    clear_scene()
    rt_arm, rt_objs, rt_tris, rt_bad_winding = reimport_scr_into_blender(scr_path, tex0_rt, tex1_rt, tex2_rt, skel_bones)
    cam_obj = setup_render_scene()
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(BLEND_DIR, "summoner_v04_roundtrip_check.blend"))

    tmp_dir = os.path.join(RENDER_DIR, "_tmp")
    os.makedirs(tmp_dir, exist_ok=True)

    # Collapse b28 (Demon Arm) during standard turntable/fists inspection so we see normal Vex cleanly!
    def set_demon_arm_scale(arm, s):
        pb = arm.pose.bones.get("b28")
        if pb:
            pb.scale = Vector((s, s, s))

    # 6a. 4-Card Close-Up Sheet: Clenched Fist (b26 curled!) vs Open Claw, and Normal Arm vs Transformed 3D Demon Arm (b28)!
    v2_tiles = []
    # Tile 1: Open Occult Hand (b26=0 deg, b28 hidden)
    reset_pose(rt_arm)
    set_demon_arm_scale(rt_arm, 0.0001)
    bpy.context.view_layer.update()
    tp = os.path.join(tmp_dir, "v2_hand_open.png")
    render_tile(cam_obj, (-0.82, -0.58, 1.56), (-0.80, 0.02, 1.50), 420, 420, tp, lens=65.0)
    v2_tiles.append((tp, "1. Open Occult Hand (b26=0)"))

    # Tile 2: TIGHT CLENCHED FIST (b26 curled +118 deg + palm-tuck scale!)
    reset_pose(rt_arm)
    set_demon_arm_scale(rt_arm, 0.0001)
    # In Blender coords: PS2 +Z is Blender -Y, so PS2 Rz(+118 deg) -> Blender Ry(-118 deg)!
    pose_bone_ps2(rt_arm, "b26", (0, -118, 0), (0.012, 0.0, 0.010))
    rt_arm.pose.bones["b26"].scale = Vector((1.0, 0.86, 1.0))
    bpy.context.view_layer.update()
    tp = os.path.join(tmp_dir, "v2_hand_fist.png")
    render_tile(cam_obj, (-0.79, -0.52, 1.53), (-0.77, 0.02, 1.49), 420, 420, tp, lens=68.0)
    v2_tiles.append((tp, "2. CLENCHED FIST (b26=118 deg)"))

    # Tile 3: 3D TRANSFORMING DEMON ARM Close-Up (b28 active at 1.15x!)
    reset_pose(rt_arm)
    set_demon_arm_scale(rt_arm, 1.15)
    bpy.context.view_layer.update()
    tp = os.path.join(tmp_dir, "v2_demon_arm_cu.png")
    render_tile(cam_obj, (-0.74, -1.18, 1.56), (-0.70, 0.02, 1.50), 420, 420, tp, lens=48.0)
    v2_tiles.append((tp, "3. 3D Demon Arm Transform (b28)"))

    # Tile 4: Mid-Combo Critical Strike with 3D Demon Arm Erupting!
    reset_pose(rt_arm)
    set_demon_arm_scale(rt_arm, 1.25)
    pose_bone_ps2(rt_arm, "b00", (0, 0, 0), (0, -0.14, 0))
    pose_bone_ps2(rt_arm, "b01", (16, 0, 28))
    pose_bone_ps2(rt_arm, "b02", (18, 0, 34))
    pose_bone_ps2(rt_arm, "b04", (-20, 0, -52))
    pose_bone_ps2(rt_arm, "b05", (0, -6, 18))
    pose_bone_ps2(rt_arm, "b06", (0, -4, 34))
    pose_bone_ps2(rt_arm, "b07", (0, -8, 62))
    pose_bone_ps2(rt_arm, "b08", (0, 0, 8))
    pose_bone_ps2(rt_arm, "b13", (0, 56, -24))
    pose_bone_ps2(rt_arm, "b14", (0, 0, -86))
    pose_bone_ps2(rt_arm, "b27", (0, 125, 0))
    pose_bone_ps2(rt_arm, "b29", (30, 0, -18))
    pose_bone_ps2(rt_arm, "b30", (26, 0, -14))
    pose_bone_ps2(rt_arm, "b31", (20, 0, -10))
    bpy.context.view_layer.update()
    tp = os.path.join(tmp_dir, "v2_demon_arm_strike.png")
    render_tile(cam_obj, (-1.95, -2.35, 1.32), (0.0, -0.22, 1.00), 420, 420, tp, lens=45.0)
    v2_tiles.append((tp, "4. Mid-Combo Demon Arm Crit!"))
    make_contact_sheet(v2_tiles, 2, 420, 420, os.path.join(RENDER_DIR, "summoner_v2_fists_demonarm.png"))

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
        "tex0_256_rmse": rmse0,
        "tex1_256_rmse": rmse1,
    }
    with open(os.path.join(EXPORT_DIR, "summoner_model_stats.json"), "w") as f:
        json.dump(stats, f, indent=2)
    print("\n=== VEX (DEMON SUMMONER) v2 MODEL PIPELINE COMPLETE ===")
    print(json.dumps(stats, indent=2))


if __name__ == "__main__":
    main()
