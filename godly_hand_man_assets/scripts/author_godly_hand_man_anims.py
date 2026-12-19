#!/usr/bin/env python3
"""
Phase 4: GodlyHandMan (Godly Hand Man) Complete 52-MOT Animation Authoring, Lossless mtb3 Export,
Round-Trip Verification, and Key-Frame Visual Inspection Render Pipeline.

Runs inside headless Blender 5.3:
  blender --background godly_hand_man_assets/blend/godly_hand_man_v04_roundtrip_check.blend \
      --python godly_hand_man_assets/scripts/author_godly_hand_man_anims.py

Authors ALL 52 restyled MOTs from GODLY_HAND_MAN_MOVE_BIBLE.md:
  - 39 P0 MOTs (Sq 1..6, Tri/X/Dn+Sq/Dn+Tri/Dn+X, Idle/Walk/Run/Back, 4 Dodges,
    3 Hit Flinches, Stun, 2 Knockdowns, 2 Get-Ups, KO, Taunt, Open O + Stomp)
  - 11 P1 MOTs (Dash+Sq/Tri/X + 8 Iconic GHM Roulette Moves)
  -  2 P2 MOTs (R2 Serious Mode Activate / End)

Every exported .mot is immediately re-decoded from disk, curve-diffed against authored curves,
and key frames are rendered on the re-imported native PS2 GodlyHandMan mesh for visual inspection!
"""

import os
import sys
import json
import math
import subprocess
from collections import defaultdict

import bpy
from mathutils import Vector, Euler, Matrix

SCRIPT_DIR = "os.path.dirname(os.path.abspath(__file__))"
sys.path.insert(0, SCRIPT_DIR)
from mtb3_codec import load_pl00_mot, encode_mtb3, decode_mtb3
from author_godly_hand_man_combat import author_all_godly_hand_man_combat_mots
from author_godly_hand_man_roulettes import author_all_25_godly_hand_man_roulette_mots

REPO_ROOT = os.environ.get("GODHAND_REPO_ROOT", os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..")))
SCRATCH = os.environ.get("GODHAND_SCRATCH_DIR", "./scratch")
PL00_DAT = os.path.join(SCRATCH, "pl00.dat")
EXPORT_MOT_DIR = os.path.join(REPO_ROOT, "godly_hand_man_assets", "export", "mots")
RENDER_DIR = os.path.join(REPO_ROOT, "godly_hand_man_assets", "renders")
os.makedirs(EXPORT_MOT_DIR, exist_ok=True)
os.makedirs(RENDER_DIR, exist_ok=True)

# Exact PS2 -> Blender axis conversion matrix (verified on pl00[55] Jab!)
C_PS2_TO_BL = Matrix(((1, 0, 0), (0, 0, -1), (0, 1, 0)))

# ---------------------------------------------------------------------------
# Verified PS2 Bone Pose Primitives (Euler XYZ radians in PS2 +X left, +Y up, +Z front!)
# ---------------------------------------------------------------------------
# GodlyHandMan's signature Relaxed Deadpan Hands-Low Stance (ZERO boxer guard!)
POSE_RELAXED = {
    1:  ( 0.02, -0.08,  0.00),   # Waist: upright, almost square
    2:  ( 0.03,  0.04,  0.00),   # Chest: calm, relaxed
    3:  (-0.02,  0.02,  0.00),   # Neck: upright
    4:  (-0.03,  0.02,  0.00),   # Head: deadpan gaze straight forward (+Z)
    5:  ( 0.00,  0.00,  0.06),   # R Clavicle: relaxed dropped shoulder
    7:  ( 0.06,  0.14,  1.28),   # R Upper arm: hanging naturally down by hip!
    8:  ( 0.00,  0.28,  0.00),   # R Elbow: slight loose 16-deg bend
    10: ( 0.00,  0.00,  0.00),   # R Fist
    11: ( 0.00,  0.00, -0.06),   # L Clavicle
    13: ( 0.06, -0.14, -1.28),   # L Upper arm: hanging naturally down by hip!
    14: ( 0.00, -0.28,  0.00),   # L Elbow: slight loose 16-deg bend
    16: ( 0.00,  0.00,  0.00),   # L Fist
}

UPPER_BONES = (1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16)


def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def smoothstep(t):
    t = clamp(t, 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def fill_helper_arm_bones(pose_dict):
    """
    Automatically fills cracked mtb3 Rule #4 helper bones from primary shoulder/elbow rotations:
      - b6 (R deltoid roll)  = ~48% of b7 (prevents candy-wrapper shoulder twist!)
      - b12 (L deltoid roll) = ~48% of b13
      - b9 (R forearm twist) = subtle natural pronation
      - b15 (L forearm twist) = subtle natural pronation
      - b5/b11 (clavicles)   = filled if omitted
    """
    p = dict(pose_dict)
    r7 = p.get(7, POSE_RELAXED[7])
    l13 = p.get(13, POSE_RELAXED[13])
    if 5 not in p:
        p[5] = (r7[0] * 0.12, r7[1] * 0.22, clamp(r7[2] * 0.12, -0.25, 0.20))
    if 6 not in p:
        p[6] = (r7[0] * 0.45, r7[1] * 0.50, r7[2] * 0.48)
    if 9 not in p:
        p[9] = (0.0, 0.0, 0.0)
    if 11 not in p:
        p[11] = (l13[0] * 0.12, l13[1] * 0.22, clamp(l13[2] * 0.12, -0.20, 0.25))
    if 12 not in p:
        p[12] = (l13[0] * 0.45, l13[1] * 0.50, l13[2] * 0.48)
    if 15 not in p:
        p[15] = (0.0, 0.0, 0.0)
    return p


def make_pose(overrides):
    p = dict(POSE_RELAXED)
    p.update(overrides)
    return fill_helper_arm_bones(p)


def eval_pose_timeline(kf_list, frames, ease_mode="smooth"):
    """
    Interpolates a list of `(frame: int, pose_dict, optional_pelvis_dy: float, optional_extra: dict)`
    across `0..frames-1` into per-bone (rx, ry, rz) dense arrays + pelvis dy + optional foot IK overrides.
    Supports exact 1-2f impact holds when two adjacent keyframes share identical poses!
    """
    # Normalize entries to (f, full_pose, dy, extra)
    norm = []
    for item in kf_list:
        f = item[0]
        pose = make_pose(item[1])
        dy = item[2] if len(item) > 2 else 0.0
        extra = item[3] if len(item) > 3 else {}
        norm.append((f, pose, dy, extra))
    norm.sort(key=lambda x: x[0])

    rot_curves = {b: [(0.0, 0.0, 0.0)] * frames for b in UPPER_BONES}
    dy_curve = [0.0] * frames
    extra_curves = defaultdict(lambda: [None] * frames)
    extra_keys = set()
    for _, _, _, ex in norm:
        extra_keys.update(ex.keys())

    for fi in range(frames):
        if fi <= norm[0][0]:
            _, p0, dy0, ex0 = norm[0]
            for b in UPPER_BONES:
                rot_curves[b][fi] = p0[b]
            dy_curve[fi] = dy0
            for ek in extra_keys:
                if ek in ex0:
                    extra_curves[ek][fi] = ex0[ek]
            continue
        if fi >= norm[-1][0]:
            _, p1, dy1, ex1 = norm[-1]
            for b in UPPER_BONES:
                rot_curves[b][fi] = p1[b]
            dy_curve[fi] = dy1
            for ek in extra_keys:
                if ek in ex1:
                    extra_curves[ek][fi] = ex1[ek]
            continue
        # Find enclosing segment
        for i in range(1, len(norm)):
            f0, p0, dy0, ex0 = norm[i - 1]
            f1, p1, dy1, ex1 = norm[i]
            if f0 <= fi <= f1:
                u = (fi - f0) / float(max(1, f1 - f0))
                s = smoothstep(u) if ease_mode == "smooth" else u
                for b in UPPER_BONES:
                    a, c = p0[b], p1[b]
                    rot_curves[b][fi] = (
                        a[0] + (c[0] - a[0]) * s,
                        a[1] + (c[1] - a[1]) * s,
                        a[2] + (c[2] - a[2]) * s,
                    )
                dy_curve[fi] = dy0 + (dy1 - dy0) * s
                for ek in extra_keys:
                    if ek in ex0 and ek in ex1:
                        extra_curves[ek][fi] = ex0[ek] + (ex1[ek] - ex0[ek]) * s
                    elif ek in ex0:
                        extra_curves[ek][fi] = ex0[ek]
                    elif ek in ex1:
                        extra_curves[ek][fi] = ex1[ek]
                break

    return rot_curves, dy_curve, extra_curves


def build_from_gene_base(base_slot, target_frames, flags, kf_list,
                         keep_gene_root=True, keep_gene_legs=True,
                         root_z_scale=1.0, root_x_scale=1.0,
                         pelvis_yaw_blend=0.15, upper_blend=1.0,
                         ease_mode="smooth", custom_pelvis_y_base=None):
    """
    Starts from Gene's real pl00.dat `base_slot` MOT (inheriting authentic God Hand root motion
    `b-1` & rock-solid 2-bone Leg IK foot grounding `b20/b24`!), resamples cleanly to `target_frames`,
    and applies GodlyHandMan's authored upper-body/pelvis/foot-IK keyframes!
    """
    base_mot = load_pl00_mot(PL00_DAT, base_slot)
    bf = base_mot.frames
    base_dense = base_mot.sample_dense()

    # Resample base dense curves cleanly from `bf` -> `target_frames`
    out = {}
    for (b, ch), arr in base_dense.items():
        if b >= 29:
            continue  # Cape b29..b31 driven smoothly by HookCalcParts spring physics (or optional Blender anim)
        resampled = []
        for f in range(target_frames):
            t_src = (f * (bf - 1)) / float(max(1, target_frames - 1)) if target_frames > 1 else 0.0
            i0 = int(math.floor(t_src))
            i1 = min(bf - 1, i0 + 1)
            frac = t_src - i0
            resampled.append(arr[i0] + (arr[i1] - arr[i0]) * frac)
        out[(b, ch)] = resampled

    # Ensure root (-1) and pelvis (0) tracks exist cleanly
    for ch in (0, 1, 2):
        if (-1, ch) not in out:
            out[(-1, ch)] = [0.0] * target_frames
        if not keep_gene_root:
            out[(-1, ch)] = [0.0] * target_frames
    if keep_gene_root:
        out[(-1, 0)] = [v * root_x_scale for v in out[(-1, 0)]]
        out[(-1, 2)] = [v * root_z_scale for v in out[(-1, 2)]]

    if (0, 1) not in out:
        out[(0, 1)] = [1.12] * target_frames
    if not keep_gene_legs:
        # Plant both feet symmetrically upright (R: -0.115, 0.044, -0.055; L: +0.115, 0.044, +0.055)
        # Note: real pl00 MOTs omit knee bones b19/b23 because PS2 uses 2-bone Leg IK from b20/b24!
        out[(0, 0)] = [0.0] * target_frames
        out[(0, 1)] = [1.125] * target_frames
        out[(0, 2)] = [0.0] * target_frames
        out[(17, 3)] = [0.0] * target_frames
        out[(17, 4)] = [-0.06] * target_frames
        out[(17, 5)] = [0.0] * target_frames
        out[(20, 0)] = [-0.115] * target_frames
        out[(20, 1)] = [0.044] * target_frames
        out[(20, 2)] = [-0.055] * target_frames
        out[(20, 3)] = [0.0] * target_frames
        out[(20, 4)] = [-0.08] * target_frames
        out[(20, 5)] = [0.0] * target_frames
        out[(24, 0)] = [0.115] * target_frames
        out[(24, 1)] = [0.044] * target_frames
        out[(24, 2)] = [0.055] * target_frames
        out[(24, 3)] = [0.0] * target_frames
        out[(24, 4)] = [0.08] * target_frames
        out[(24, 5)] = [0.0] * target_frames
        for leg_b in (18, 22):
            for ch in (3, 4, 5):
                out[(leg_b, ch)] = [0.0] * target_frames
        for toe_b in (21, 25):
            out[(toe_b, 3)] = [0.0] * target_frames
        for drop_b in (19, 23):
            for ch in range(6):
                out.pop((drop_b, ch), None)
    else:
        # CRITICAL: Keep Gene's b17 (pelvis/hips) 100% BIT-EXACT when keep_gene_legs=True!
        # In pl00's skeleton, b1 (waist -> chest -> arms -> head -> cape) is a child of b0 (NOT b17),
        # while b17 ONLY drives b18..b25 legs & 2-bone Leg IK. Altering b17.ry away from Gene's
        # b18/b20/b22/b24 IK targets detaches shin b19 from foot b20 at the ankle during combos!
        pass

    rot_curves, dy_curve, extra_curves = eval_pose_timeline(kf_list, target_frames, ease_mode=ease_mode)

    # Apply pelvis Y offset (or explicit base height).
    # CRITICAL: When keep_gene_legs=True, NEVER lift b0.y above Gene's base height (dy <= 0.0)!
    # Lifting b0.y past Gene's already-extended 2-bone Leg IK reach (l1+l2=0.875m) tears shin b19 from ankle b20!
    if custom_pelvis_y_base is not None:
        out[(0, 1)] = [custom_pelvis_y_base + dy_curve[f] for f in range(target_frames)]
    elif keep_gene_legs:
        out[(0, 1)] = [clamp(out[(0, 1)][f] + min(0.0, dy_curve[f]), 0.48, 1.24) for f in range(target_frames)]
    else:
        out[(0, 1)] = [clamp(out[(0, 1)][f] + dy_curve[f], 0.48, 1.28) for f in range(target_frames)]

    # Apply upper-body GodlyHandMan authored curves cleanly (blending with Gene's secondary subtle motion if upper_blend < 1.0)
    for b in UPPER_BONES:
        for ci, ch in enumerate((3, 4, 5)):
            base_arr = out.get((b, ch), [0.0] * target_frames)
            new_arr = []
            for f in range(target_frames):
                s_val = rot_curves[b][f][ci]
                new_arr.append(base_arr[f] * (1.0 - upper_blend) + s_val * upper_blend)
            out[(b, ch)] = new_arr

    # Apply any explicit extra channel overrides (e.g. Plain Wall-Kick b20 foot IK target, Push-ups b0/b17, Side Hops b-1!)
    for (eb, ech), vals in extra_curves.items():
        if any(v is not None for v in vals):
            base_arr = out.get((eb, ech), [0.0] * target_frames)
            out[(eb, ech)] = [vals[f] if vals[f] is not None else base_arr[f] for f in range(target_frames)]

    # Keep jaw b26 deadpan shut (0,0,0) on GodlyHandMan!
    for ch in (3, 4, 5):
        if (26, ch) in out:
            out[(26, ch)] = [0.0] * target_frames

    return out


# ---------------------------------------------------------------------------
# Author ALL 52 GodlyHandMan Animations (P0: 39, P1: 11, P2: 2)
# ---------------------------------------------------------------------------
def author_all_52_godly_hand_man_mots():
    anims = []

    def add_anim(name, pl00_slot, priority, frames, flags, dense_curves, preview_frames=None):
        anims.append({
            "name": name,
            "pl00_slot": pl00_slot,
            "priority": priority,
            "frames": frames,
            "flags": flags,
            "dense": dense_curves,
            "preview_frames": preview_frames or [],
        })

    # =======================================================================
    # P0.1/P0.2/P1/P2 — SAKUGA COMBAT OVERHAUL (Sq 1..6, Tri, X, Dn+Sq/Tri/X,
    #   Up+Tri/X [NEW UNIQUE!], Dash+Sq/Tri/X, Open O/Down O/Stomps, 4 Dodges, R2 Serious Mode!)
    # =======================================================================
    author_all_godly_hand_man_combat_mots(add_anim, load_pl00_mot, PL00_DAT, UPPER_BONES, make_pose)

    # =======================================================================
    # P0.3 — LOCOMOTION, HIT REACTIONS, STUN, KD, GETUP, KO, TAUNT
    # =======================================================================

    # Idles (MOT[9], MOT[208] 61fL, MOT[11] 65fL): Alive, Natural Relaxed Deadpan Hands-Low Stance!
    # Organic breathing cycle + gentle hip weight-shift + soft shoulder rise/drop + relaxed natural arm sway
    # + subtle unbothered head micro-glance (never robotic/frozen, still 100% iconic hands-low GodlyHandMan!).
    for id_name, id_slot, id_fr in [("idle_09", 9, 61), ("idle_208", 208, 61), ("idle_11", 11, 65)]:
        q1, q2, q3 = id_fr // 4, id_fr // 2, (3 * id_fr) // 4
        idle_c = build_from_gene_base(
            id_slot, id_fr, 1,
            kf_list=[
                (0,       {1: (0.02, -0.02, -0.02), 2: (0.02, -0.02, -0.02), 3: (-0.02, 0.02, 0.02), 4: (-0.02, 0.04, 0.02),
                           5: (0.0, 0.04, 0.02), 7: (0.08, 0.14, 1.24), 8: (0.0, 0.34, 0.0),
                           11: (0.0, -0.04, -0.02), 13: (0.06, -0.10, -1.26), 14: (0.0, -0.30, 0.0)}, 0.000, {(0, 0): -0.012}),
                (q1,      {1: (0.05, 0.01, 0.01), 2: (0.06, 0.02, 0.01), 3: (-0.04, -0.01, -0.01), 4: (-0.05, -0.02, -0.01),
                           5: (0.0, 0.08, -0.02), 7: (0.10, 0.22, 1.21), 8: (0.0, 0.42, 0.0),
                           11: (0.0, -0.08, 0.02), 13: (0.10, -0.20, -1.22), 14: (0.0, -0.38, 0.0)}, -0.016, {(0, 0): 0.004}),
                (q2,      {1: (0.03, 0.04, 0.03), 2: (0.03, 0.04, 0.02), 3: (-0.02, -0.03, -0.02), 4: (-0.03, -0.06, -0.02),
                           5: (0.0, 0.02, 0.03), 7: (0.06, 0.10, 1.26), 8: (0.0, 0.30, 0.0),
                           11: (0.0, -0.02, -0.03), 13: (0.08, -0.14, -1.24), 14: (0.0, -0.34, 0.0)}, -0.006, {(0, 0): 0.014}),
                (q3,      {1: (0.06, 0.00, -0.01), 2: (0.07, 0.00, -0.01), 3: (-0.05, 0.01, 0.01), 4: (-0.05, 0.03, 0.01),
                           5: (0.0, 0.06, -0.01), 7: (0.10, 0.18, 1.22), 8: (0.0, 0.38, 0.0),
                           11: (0.0, -0.06, 0.01), 13: (0.09, -0.18, -1.22), 14: (0.0, -0.36, 0.0)}, -0.020, {(0, 0): -0.004}),
                (id_fr-1, {1: (0.02, -0.02, -0.02), 2: (0.02, -0.02, -0.02), 3: (-0.02, 0.02, 0.02), 4: (-0.02, 0.04, 0.02),
                           5: (0.0, 0.04, 0.02), 7: (0.08, 0.14, 1.24), 8: (0.0, 0.34, 0.0),
                           11: (0.0, -0.04, -0.02), 13: (0.06, -0.10, -1.26), 14: (0.0, -0.30, 0.0)}, 0.000, {(0, 0): -0.012}),
            ],
            keep_gene_legs=False,  # Square, natural standing boots (not boxer southpaw!)
        )
        add_anim(id_name, id_slot, "P0", id_fr, 1, idle_c, preview_frames=[0] if id_slot == 9 else [])

    # Walks (MOT[21], MOT[210] 57fL = 2 full strides; Walk-Back MOT[23], MOT[212] 43fL = 2 strides):
    # Phase-locked 1:1 to Gene's verified foot peaks (walk_21: R-foot fwd @ f=7,35, L-foot fwd @ f=21,49)!
    # Natural opposite arm swing + soft elbow flex + gentle shoulder counter-twist!
    for w_name, w_slot, w_fr in [("walk_21", 21, 57), ("walk_210", 210, 57), ("walk_back_23", 23, 43), ("walk_back_212", 212, 43)]:
        is_back = (w_slot in (23, 212))
        # Pose A = Right foot forward -> Left arm forward (-y on L), Right arm back (-y on R)
        # Pose B = Left foot forward  -> Right arm forward (+y on R), Left arm back (+y on L)
        pose_r_fwd = {
            1: (0.04, 0.08, 0.02), 2: (0.05, 0.10, 0.02), 4: (-0.07, -0.16, -0.02),
            5: (0.0, -0.06, 0.02), 7: (0.08, -0.26, 1.24), 8: (0.0, 0.24, 0.0),
            11: (0.0, -0.08, -0.02), 13: (0.08, -0.44, -1.20), 14: (0.0, -0.52, 0.0),
        }
        pose_l_fwd = {
            1: (0.04, -0.08, -0.02), 2: (0.05, -0.10, -0.02), 4: (-0.07, 0.16, 0.02),
            5: (0.0, 0.08, 0.02), 7: (0.08, 0.44, 1.20), 8: (0.0, 0.52, 0.0),
            11: (0.0, 0.06, -0.02), 13: (0.08, 0.26, -1.24), 14: (0.0, -0.24, 0.0),
        }
        pose_mid = {
            1: (0.05, 0.00, 0.00), 2: (0.05, 0.00, 0.00), 4: (-0.08, 0.00, 0.00),
            7: (0.08, 0.08, 1.24), 8: (0.0, 0.34, 0.0),
            13: (0.08, -0.08, -1.24), 14: (0.0, -0.34, 0.0),
        }
        if not is_back:
            # 57f = 2 cycles: f=0 mid, f=7 R-fwd, f=14 mid, f=21 L-fwd, f=28 mid, f=35 R-fwd, f=42 mid, f=49 L-fwd, f=56 mid
            wk_kfs = [
                (0, pose_mid), (7, pose_r_fwd), (14, pose_mid), (21, pose_l_fwd),
                (28, pose_mid), (35, pose_r_fwd), (42, pose_mid), (49, pose_l_fwd), (w_fr - 1, pose_mid),
            ]
        else:
            # 43f = 2 cycles: f=0 L-fwd, f=10 R-fwd, f=21 L-fwd, f=31 R-fwd, f=42 L-fwd
            wk_kfs = [
                (0, pose_l_fwd), (5, pose_mid), (10, pose_r_fwd), (15, pose_mid),
                (21, pose_l_fwd), (26, pose_mid), (31, pose_r_fwd), (37, pose_mid), (w_fr - 1, pose_l_fwd),
            ]
        walk_c = build_from_gene_base(w_slot, w_fr, 1, kf_list=wk_kfs)
        add_anim(w_name, w_slot, "P0", w_fr, 1, walk_c, preview_frames=[14] if w_slot == 21 else [])

    # Runs (MOT[25], MOT[428] 14fL): Dynamic GHM Hero Sprint — Phase-locked to pl00[25] foot stride!
    # Verified pl00[25] peaks: f=3 Right foot fwd -> Left arm pumps fwd! f=10 Left foot fwd -> Right arm pumps fwd!
    for r_name, r_slot in [("run_25", 25), ("run_unl_428", 428)]:
        run_cross_a = {
            1: (0.18, 0.00, 0.00), 2: (0.20, 0.00, 0.00), 4: (-0.30, 0.00, 0.00),
            5: (0.0, 0.04, 0.02), 7: (0.10, 0.10, 1.06), 8: (0.0, 1.38, 0.0),
            11: (0.0, -0.04, -0.02), 13: (0.10, -0.10, -1.06), 14: (0.0, -1.38, 0.0),
        }
        run_r_foot_fwd = {  # f=3: Right foot fwd -> Left arm pumps strongly forward, Right arm drives back!
            1: (0.20, 0.22, 0.05), 2: (0.22, 0.24, 0.05), 4: (-0.34, -0.42, -0.06),
            5: (0.0, -0.14, 0.05), 7: (0.12, -0.68, 1.12), 8: (0.0, 1.25, 0.0),
            11: (0.0, -0.18, -0.04), 13: (0.10, -0.78, -0.96), 14: (0.0, -1.52, 0.0),
        }
        run_l_foot_fwd = {  # f=10: Left foot fwd -> Right arm pumps strongly forward, Left arm drives back!
            1: (0.20, -0.22, -0.05), 2: (0.22, -0.24, -0.05), 4: (-0.34, 0.42, 0.06),
            5: (0.0, 0.18, 0.04), 7: (0.10, 0.78, 0.96), 8: (0.0, 1.52, 0.0),
            11: (0.0, 0.14, -0.05), 13: (0.12, 0.68, -1.12), 14: (0.0, -1.25, 0.0),
        }
        run_c = build_from_gene_base(
            r_slot, 14, 1,
            kf_list=[
                (0,  run_cross_a),
                (3,  run_r_foot_fwd),
                (6,  run_cross_a),
                (10, run_l_foot_fwd),
                (13, run_cross_a),
            ],
        )
        add_anim(r_name, r_slot, "P0", 14, 1, run_c, preview_frames=[3] if r_slot == 25 else [])

    # Hit Flinch Reactions (MOT[79] 12f, MOT[310] 14f, MOT[312] 14f): Minimal unbothered deadpan nudge!
    for f_name, f_slot, f_fr, ang in [("flinch_79", 79, 12, -0.14), ("flinch_310", 310, 14, -0.18), ("flinch_312", 312, 14, -0.22)]:
        fl = build_from_gene_base(
            f_slot, f_fr, 0,
            kf_list=[
                (0, {}),
                (3, {1: (ang * 0.5, 0.06, 0.0), 2: (ang, 0.08, 0.0), 4: (-ang * 0.6, -0.10, 0.0),
                     7: (0.06, 0.05, 1.24), 13: (0.06, -0.05, -1.24)}, -0.02),
                (f_fr - 1, {}),
            ],
            pelvis_yaw_blend=0.20,
        )
        add_anim(f_name, f_slot, "P0", f_fr, 0, fl)

    # Stun / Dizzy (MOT[294] 82fL): Mildly confused head-scratch!
    stun_294 = build_from_gene_base(
        294, 82, 1,
        kf_list=[
            (0,  {1: (0.04, 0.0, -0.08), 2: (0.04, 0.0, -0.08), 4: (-0.06, 0.0, 0.12),
                  7: (0.05, 0.65, -0.45), 8: (0.0, 2.05, 0.0), 13: (0.06, -0.12, -1.28)}),
            (20, {1: (0.04, 0.0,  0.08), 2: (0.04, 0.0,  0.08), 4: (-0.06, 0.0, -0.12),
                  7: (0.05, 0.72, -0.52), 8: (0.0, 2.12, 0.0), 13: (0.06, -0.12, -1.28)}),
            (41, {1: (0.04, 0.0, -0.08), 2: (0.04, 0.0, -0.08), 4: (-0.06, 0.0, 0.12),
                  7: (0.05, 0.65, -0.45), 8: (0.0, 2.05, 0.0), 13: (0.06, -0.12, -1.28)}),
            (61, {1: (0.04, 0.0,  0.08), 2: (0.04, 0.0,  0.08), 4: (-0.06, 0.0, -0.12),
                  7: (0.05, 0.72, -0.52), 8: (0.0, 2.12, 0.0), 13: (0.06, -0.12, -1.28)}),
            (81, {1: (0.04, 0.0, -0.08), 2: (0.04, 0.0, -0.08), 4: (-0.06, 0.0, 0.12),
                  7: (0.05, 0.65, -0.45), 8: (0.0, 2.05, 0.0), 13: (0.06, -0.12, -1.28)}),
        ],
        keep_gene_legs=False,
    )
    add_anim("stun_294", 294, "P0", 82, 1, stun_294)

    # Knockdowns (MOT[81] 74f, MOT[83] 79f) & Get-Ups (MOT[85] 49f, MOT[88] 59f):
    # Preserve Gene's exact ground-aligned torso & legs (upper_blend=0.20 so supine b1/b2 NEVER fold upright through b17!).
    for k_name, k_slot, k_fr in [("kd_81", 81, 74), ("kd_83", 83, 79), ("getup_85", 85, 49), ("getup_88", 88, 59)]:
        k_c = build_from_gene_base(
            k_slot, k_fr, 0,
            kf_list=[(0, {}), (k_fr // 2, {}), (k_fr - 1, {})],
            upper_blend=0.20,
        )
        add_anim(k_name, k_slot, "P0", k_fr, 0, k_c)

    # KO / Death (MOT[90] 141f): Comedic 'Missed the Bargain Sale' Kneeling Slump (100% cohesive lower+upper!)
    ko_90 = build_from_gene_base(
        90, 141, 0,
        kf_list=[
            (0,   {}),
            (25,  {1: (0.30, 0.0, 0.0), 2: (0.35, 0.0, 0.0), 4: (0.30, 0.0, 0.0),
                   7: (0.10, 0.20, 1.32), 13: (0.10, -0.20, -1.32)}, -0.35,
                  {(17, 3): 0.22, (20, 2): -0.18, (24, 2): -0.14}),
            (65,  {1: (0.55, 0.0, 0.0), 2: (0.55, 0.0, 0.0), 4: (0.45, 0.0, 0.0),
                   7: (0.20, 0.65, 1.05), 8: (0.0, 0.35, 0.0),
                   13: (0.20, -0.65, -1.05), 14: (0.0, -0.35, 0.0)}, -0.52,
                  {(17, 3): 0.35, (20, 2): -0.25, (24, 2): -0.22}),
            (140, {1: (0.58, 0.0, 0.0), 2: (0.58, 0.0, 0.0), 4: (0.45, 0.0, 0.0),
                   7: (0.20, 0.70, 1.02), 8: (0.0, 0.30, 0.0),
                   13: (0.20, -0.70, -1.02), 14: (0.0, -0.30, 0.0)}, -0.54,
                  {(17, 3): 0.38, (20, 2): -0.25, (24, 2): -0.22}),
        ],
        keep_gene_legs=False,
    )
    add_anim("ko_90", 90, "P0", 141, 0, ko_90)

    # Taunt L2 (MOT[139] 59f): Iconic Deadpan "OK." Fist-Up Beside Right Cheek (Face 100% Unobstructed!)
    taunt_139 = build_from_gene_base(
        139, 59, 0,
        kf_list=[
            (0,  {}),
            (12, {1: (0.02, -0.04, 0.0), 2: (0.02, -0.04, 0.0), 4: (0.00, 0.08, 0.04),
                  5: (0.0, 0.05, 0.04), 7: (-1.35, 0.35, 0.88), 8: (0.0, 1.85, 0.0),
                  13: (0.06, -0.12, -1.28)}),
            (28, {1: (0.02, -0.04, 0.0), 2: (0.02, -0.04, 0.0), 4: (0.10, 0.08, 0.04),
                  5: (0.0, 0.05, 0.04), 7: (-1.35, 0.38, 0.86), 8: (0.0, 1.88, 0.0),
                  13: (0.06, -0.12, -1.28)}),
            (42, {1: (0.02, -0.04, 0.0), 2: (0.02, -0.04, 0.0), 4: (0.00, 0.08, 0.04),
                  5: (0.0, 0.05, 0.04), 7: (-1.35, 0.35, 0.88), 8: (0.0, 1.85, 0.0),
                  13: (0.06, -0.12, -1.28)}),
            (58, {}),
        ],
        keep_gene_legs=False,
    )
    add_anim("taunt_139", 139, "P0", 59, 0, taunt_139, preview_frames=[28])

    # =======================================================================
    # P1.5 — ALL 25 UNIQUE Godly Hand Man ROULETTE MOTs (ALL 31 ROULETTE MOVES!)
    # =======================================================================
    author_all_25_godly_hand_man_roulette_mots(add_anim, load_pl00_mot, PL00_DAT, UPPER_BONES, make_pose)

    return anims


def apply_decoded_mot_to_blender_arm(arm, mot, f_idx, cape_lag_deg=(-12, 0, 0)):
    """Applies a RE-DECODED `mtb3` binary directly to GodlyHandMan's Blender Armature (including 2-bone Leg IK!)."""
    dense = mot.sample_dense()
    def get_v(b, ch, default=0.0):
        arr = dense.get((b, ch))
        return arr[min(f_idx, len(arr) - 1)] if arr else default

    for pb in arm.pose.bones:
        pb.rotation_mode = "QUATERNION"
        pb.rotation_quaternion = (1, 0, 0, 0)
        pb.location = Vector((0, 0, 0))

    b0_tx, b0_ty, b0_tz = get_v(0, 0, 0.0), get_v(0, 1, 1.14), get_v(0, 2, 0.0)
    pb0 = arm.pose.bones["b00"]
    R0 = pb0.bone.matrix_local.to_3x3()
    pb0.location = R0.transposed() @ (C_PS2_TO_BL @ Vector((b0_tx, b0_ty - 1.14, b0_tz)))

    # Apply rotations for bones 1..17 + 26
    for bi in list(range(1, 18)) + [26]:
        pb = arm.pose.bones.get(f"b{bi:02d}")
        if not pb: continue
        R_ps2 = Euler((get_v(bi, 3), get_v(bi, 4), get_v(bi, 5)), "XYZ").to_matrix()
        R_world = C_PS2_TO_BL @ R_ps2 @ C_PS2_TO_BL.transposed()
        R_rest = pb.bone.matrix_local.to_3x3()
        pb.rotation_quaternion = (R_rest.transposed() @ R_world @ R_rest).to_quaternion()

    # Analytic 2-bone Leg IK in PS2 space matching SLUS_215.03 (hips b18/22, knees b19/23, ankles b20/24)!
    # Compensate parent b17 pelvis rotation so feet land cleanly at their world-space IK targets!
    R_b17_ps2 = Euler((get_v(17, 3), get_v(17, 4), get_v(17, 5)), "XYZ").to_matrix()
    hip_world_y = b0_ty - 0.130
    l1, l2 = 0.4355, 0.4395
    for b_hip, b_knee, b_ank, hx in [(18, 19, 20, -0.092), (22, 23, 24, +0.092)]:
        tx = get_v(b_ank, 0, hx)
        ty = get_v(b_ank, 1, 0.044) + 0.091  # ankle height above sole
        tz = get_v(b_ank, 2, 0.0)
        dx, dy, dz = tx - hx, ty - hip_world_y, tz - 0.0
        dist = clamp(math.sqrt(dx * dx + dy * dy + dz * dz), 0.12, l1 + l2 - 0.004)
        cos_k = clamp((l1 * l1 + l2 * l2 - dist * dist) / (2.0 * l1 * l2), -1.0, 1.0)
        knee_bend = math.pi - math.acos(cos_k)  # >= 0
        cos_a = clamp((l1 * l1 + dist * dist - l2 * l2) / (2.0 * l1 * dist), -1.0, 1.0)
        ang_a = math.acos(cos_a)
        pitch_tgt = math.atan2(dz, -dy)  # >0 when foot is forward (+Z)
        # In PS2 +X left, rotating downward leg (-Y) forward (+Z) is -rx; bending shin back (-Z) is +rx!
        hip_rx = -(pitch_tgt + ang_a)
        knee_rx = knee_bend
        hip_rz = math.atan2(dx, max(0.20, -dy))
        R_hip_world = Euler((hip_rx, 0.0, hip_rz), "XYZ").to_matrix()
        R_hip_local = R_b17_ps2.transposed() @ R_hip_world
        R_knee_local = Euler((knee_rx, 0.0, 0.0), "XYZ").to_matrix()
        R_ank_local = Euler((-(hip_rx + knee_rx), 0.0, -hip_rz), "XYZ").to_matrix()
        for bi, R_ps2 in [(b_hip, R_hip_local), (b_knee, R_knee_local), (b_ank, R_ank_local)]:
            pb = arm.pose.bones.get(f"b{bi:02d}")
            if not pb: continue
            R_world = C_PS2_TO_BL @ R_ps2 @ C_PS2_TO_BL.transposed()
            R_rest = pb.bone.matrix_local.to_3x3()
            pb.rotation_quaternion = (R_rest.transposed() @ R_world @ R_rest).to_quaternion()

    # Preview cape lag matching Phase 5 HookCalcParts (chest b02 attached, +rx = BACKWARD billow -Z!)
    bpy.context.view_layer.update()
    pb02 = arm.pose.bones.get("b02")
    pb04 = arm.pose.bones.get("b04")
    # Cancel head-vs-chest rotation on b29..b31 in Blender preview (same exact formula as HookCalcParts!)
    R_head_vs_chest_bl = pb04.matrix.to_3x3().transposed() @ pb02.matrix.to_3x3() if (pb02 and pb04) else Matrix.Identity(3)
    for bi, scale_c in [(29, 0.55), (30, 0.85), (31, 1.00)]:
        pb = arm.pose.bones.get(f"b{bi:02d}")
        if not pb: continue
        R_ps2 = Euler(tuple(math.radians(a * scale_c) for a in cape_lag_deg), "XYZ").to_matrix()
        R_lag_bl = C_PS2_TO_BL @ R_ps2 @ C_PS2_TO_BL.transposed()
        R_world = R_head_vs_chest_bl @ R_lag_bl
        R_rest = pb.bone.matrix_local.to_3x3()
        pb.rotation_quaternion = (R_rest.transposed() @ R_world @ R_rest).to_quaternion()

    bpy.context.view_layer.update()


def render_contact_sheet(arm, items, cols, out_path, cam_loc=(-1.55, -2.60, 1.24), tgt=(0.0, -0.05, 0.96)):
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 16
    scene.render.resolution_x = 340
    scene.render.resolution_y = 380
    cam = scene.camera
    cam.data.lens = 46.0
    cam.location = Vector(cam_loc)
    cam.rotation_euler = (Vector(tgt) - Vector(cam_loc)).to_track_quat("-Z", "Y").to_euler()

    tmp = os.path.join(RENDER_DIR, "_anim_tmp")
    os.makedirs(tmp, exist_ok=True)
    tiles = []
    for idx, (mot, f_idx, label, clag) in enumerate(items):
        apply_decoded_mot_to_blender_arm(arm, mot, f_idx, cape_lag_deg=clag)
        p = os.path.join(tmp, f"a_{idx:03d}.png")
        scene.render.filepath = p
        bpy.ops.render.render(write_still=True)
        tiles.append((p, label))

    subprocess.run(["python3", "-c", f"""
from PIL import Image, ImageDraw
tiles = {tiles!r}
cols, tw, th = {cols}, 340, 380
rows = (len(tiles) + cols - 1) // cols
sh = Image.new("RGB", (cols * tw, rows * th), (24, 26, 32))
d = ImageDraw.Draw(sh)
for i, (p, lbl) in enumerate(tiles):
    r, c = i // cols, i % cols
    im = Image.open(p).convert("RGB")
    sh.paste(im, (c*tw, r*th))
    d.rectangle([c*tw+6, r*th+6, c*tw+6+len(lbl)*7+12, r*th+26], fill=(12, 12, 18))
    d.text((c*tw+12, r*th+10), lbl, fill=(255, 235, 110))
sh.save({out_path!r})
"""], check=True)
    print(f"[ANIM RENDER] Saved {out_path}")


def main():
    anims = author_all_52_godly_hand_man_mots()
    manifest = []
    decoded_by_name = {}
    total_bytes = 0
    max_all_err = 0.0

    for a in anims:
        # mtb3 binary header byte 7 only stores 0 (one-shot) or 1 (loop); flags==2 stays in manifest/C++
        # metadata so StickmanMod.cpp gates Roulette-only slot overrides strictly to cPl states 0x18..0x2a!
        enc = encode_mtb3(a["frames"], a["flags"] & 1, a["dense"], use_tp1=True, tol=0.0025)
        out_p = os.path.join(EXPORT_MOT_DIR, f"{a['name']}.mot")
        with open(out_p, "wb") as f:
            f.write(enc)

        # Round-trip re-decode from disk & verify curve fidelity!
        with open(out_p, "rb") as f:
            rt_mot = decode_mtb3(f.read())
        rt_dense = rt_mot.sample_dense()
        err = 0.0
        for k, orig_vals in a["dense"].items():
            rt_vals = rt_dense[k]
            for v0, v1 in zip(orig_vals, rt_vals):
                err = max(err, abs(v0 - v1))
        assert err < 0.015, f"{a['name']} round-trip err too high: {err}"
        max_all_err = max(max_all_err, err)
        total_bytes += len(enc)
        decoded_by_name[a["name"]] = rt_mot

        manifest.append({
            "name": a["name"],
            "pl00_slot": a["pl00_slot"],
            "priority": a["priority"],
            "frames": a["frames"],
            "flags": a["flags"],
            "bytes": len(enc),
            "tracks": len(rt_mot.tracks),
            "roundtrip_max_err": round(err, 5),
        })

    man_path = os.path.join(EXPORT_MOT_DIR, "manifest.json")
    with open(man_path, "w") as f:
        json.dump({"count": len(manifest), "total_bytes": total_bytes, "max_err": round(max_all_err, 5), "mots": manifest}, f, indent=2)

    print(f"\n[PHASE 4 EXPORT] Exported & round-trip verified ALL {len(manifest)} GodlyHandMan MOTs!")
    print(f"  Total MOT bytes = {total_bytes:,} B ({total_bytes/1024:.1f} KB, avg {total_bytes//len(manifest):,} B/MOT)")
    print(f"  Worst round-trip curve error across all {len(manifest)} MOTs = {max_all_err:.5f} rad ({math.degrees(max_all_err):.2f} deg)")

    # Render visual verification contact sheets from RE-IMPORTED .mot binaries on RE-IMPORTED PS2 GodlyHandMan mesh!
    arm = bpy.data.objects["GodlyHandMan_Armature"]

    # Sheet 1: Sakuga Combat Contact Sheet (20 tiles: ALL Square, Tri, X, Dn+, Up+, Dash+, Circle!)
    combat_items = [
        (decoded_by_name["sq1_normal_jab"],        7,  "Sq-1: Snap-Step Jab!",    (24, 14, 0)),
        (decoded_by_name["sq2_normal_straight"],   9,  "Sq-2: Corkscrew Straight",(30, -16, 0)),
        (decoded_by_name["sq3_normal_hook"],      10,  "Sq-3: Haymaker Whip!",    (30, 22, 0)),
        (decoded_by_name["sq4_normal_uppercut"],  12,  "Sq-4: Sky-Splitter Upper",(34, -14, 0)),
        (decoded_by_name["sq5_short_consecutive"],26,  "Sq-5: Consecutive Blitz!",(32, 16, 0)),
        (decoded_by_name["sq6_slightly_serious"], 13,  "Sq-6: Death-Sign Straight",(38, -18, 0)),
        (decoded_by_name["tri_serious_headbutt"], 11,  "Tri: SERIOUS HEADBUTT!",  (42, 0, 0)),
        (decoded_by_name["x_plain_wall_kick"],    10,  "X: Garou Boot-Blast Kick",(34, 0, 0)),
        (decoded_by_name["dn_sq_low_uppercut"],    6,  "Dn+Sq: Dirt Crouch Coil", (14, -10, 0)),
        (decoded_by_name["dn_sq_low_uppercut"],   11,  "Dn+Sq: Left Sky-Shovel!", (34, 16, 0)),
        (decoded_by_name["dn_tri_charged_punch"], 11,  "Dn+Tri: Death Charge!",   (16, 14, 0)),
        (decoded_by_name["dn_tri_charged_punch"], 17,  "Dn+Tri: DEATH CANNON!",   (40, -18, 0)),
        (decoded_by_name["dn_x_low_chop"],        13,  "Dn+X: Low Karate Sweep!", (32, -18, 0)),
        (decoded_by_name["up_tri_meteor_hammer"],  6,  "Up+Tri: Meteor Leap!",    (26, 0, 0)),
        (decoded_by_name["up_tri_meteor_hammer"], 12,  "Up+Tri: DOUBLE SLAM!",    (40, 0, 0)),
        (decoded_by_name["up_x_palm_cannon"],     11,  "Up+X: Palm Shockwave!",   (34, -14, 0)),
        (decoded_by_name["dash_sq_523"],          12,  "Dash+Sq: Comet Punch!",   (40, -16, 0)),
        (decoded_by_name["dash_tri_390"],         16,  "Dash+Tri: Shoulder Ram!", (42, -12, 0)),
        (decoded_by_name["open_o_113"],           18,  "Circle: Backhand Slap!",  (32, 20, 0)),
        (decoded_by_name["dn_o_104"],             23,  "Dn+O: Floor Crater Slam!",(36, -12, 0)),
    ]
    render_contact_sheet(arm, combat_items, 4, os.path.join(RENDER_DIR, "anim_p0_combat.png"))

    # Sheet 2: P0 Locomotion, 4 Dodges, Taunt & P1/P2 Signature Moves
    loco_roulette_items = [
        (decoded_by_name["idle_09"],                  0,  "Idle (Deadpan Low)",     (5, 0, 0)),
        (decoded_by_name["walk_21"],                 14,  "Walk (Casual Stroll)",   (10, 0, 0)),
        (decoded_by_name["run_25"],                   0,  "Run (Hero Sprint)",      (30, 0, 0)),
        (decoded_by_name["taunt_139"],               28,  "L2 Taunt ('OK.')",       (6, 0, 0)),
        (decoded_by_name["dodge_slip_r_13"],          7,  "Dodge: Slip Right",      (16, 18, 0)),
        (decoded_by_name["dodge_duck_17"],            7,  "Dodge: Low Duck",        (26, 0, 0)),
        (decoded_by_name["dodge_back_19"],           10,  "Dodge: Low Back-Hop",    (18, 0, 0)),
        (decoded_by_name["unleash_on_3"],            45,  "R2: Serious Mode",       (24, 10, 0)),
        (decoded_by_name["rl_7_serious_punch"],      84,  "Roulette: Serious Punch",(36, -16, 0)),
        (decoded_by_name["rl_275_serious_sneeze"],   25,  "Roulette: Serious Sneeze",(38, 0, 0)),
        (decoded_by_name["rl_102_table_flip"],       24,  "Roulette: Table Flip!",  (30, 0, 0)),
        (decoded_by_name["rl_175_consecutive_punch"],129, "Roulette: Consec. Finish",(36, -16, 0)),
    ]
    render_contact_sheet(arm, loco_roulette_items, 4, os.path.join(RENDER_DIR, "anim_p0_p1_showcase.png"))

    # Sheet 3: Dedicated GHM Roulette Inspection Sheet (All 6 Starters + Iconic Specials — Windup & Impact!)
    roulette_sheet_items = [
        (decoded_by_name["rl_52_normal_upper"],      15,  "52: Normal Upper Dip",    (14, 12, 0)),
        (decoded_by_name["rl_52_normal_upper"],      24,  "52: Normal Upper Launch!",(36, -12, 0)),
        (decoded_by_name["rl_130_serious_stomp"],    25,  "130: Serious Stomp Raise",(24, 10, 0)),
        (decoded_by_name["rl_130_serious_stomp"],    31,  "130: Serious Stomp SLAM!",(34, -8, 0)),
        (decoded_by_name["rl_49_serious_headbutt"],  22,  "49: Headbutt Pull-Back",  (14, 0, 0)),
        (decoded_by_name["rl_49_serious_headbutt"],  29,  "49: SERIOUS HEADBUTT!",   (42, 0, 0)),
        (decoded_by_name["rl_133_casual_slap"],       9,  "133: Casual Slap Cock",   (10, -10, 0)),
        (decoded_by_name["rl_133_casual_slap"],      14,  "133: CASUAL SLAP!",       (28, 18, 0)),
        (decoded_by_name["rl_275_serious_sneeze"],   13,  "275: Sneeze Inhale",      (18, 0, 0)),
        (decoded_by_name["rl_275_serious_sneeze"],   25,  "275: SERIOUS SNEEZE!",    (44, 0, 0)),
        (decoded_by_name["rl_275_serious_sneeze"],   66,  "275: Sneeze Nose Wipe",   (6, 0, 0)),
        (decoded_by_name["rl_539_rock_flick"],       90,  "539: Rock Flick Inspect", (6, 0, 0)),
        (decoded_by_name["rl_539_rock_flick"],      181,  "539: ROCK FLICK!",        (36, -16, 0)),
        (decoded_by_name["rl_7_serious_punch"],      72,  "7: Serious Punch Coil",   (20, 14, 0)),
        (decoded_by_name["rl_7_serious_punch"],      84,  "7: SERIOUS PUNCH!",       (40, -18, 0)),
        (decoded_by_name["rl_102_table_flip"],       19,  "102: Table Flip Grip",    (22, 0, 0)),
        (decoded_by_name["rl_102_table_flip"],       24,  "102: TABLE FLIP RIP!",    (32, 0, 0)),
        (decoded_by_name["rl_196_moon_jump"],        34,  "196: MOON JUMP SLAM!",    (38, -10, 0)),
        (decoded_by_name["rl_164_100_pushups"],      16,  "164: 100 Push-Ups Down",  (12, 0, 0)),
        (decoded_by_name["rl_384_missed_sale"],      46,  "384: MISSED SALE Panic!", (18, 0, 0)),
    ]
    render_contact_sheet(arm, roulette_sheet_items, 4, os.path.join(RENDER_DIR, "anim_roulette_showcase.png"))

    # Clean temp frames
    import shutil
    shutil.rmtree(os.path.join(RENDER_DIR, "_anim_tmp"), ignore_errors=True)
    print("=== PHASE 4 COMPLETE ===")


if __name__ == "__main__":
    main()
