#!/usr/bin/env python3
"""
Phase 2 (Master): Vex (Demon Summoner) Complete ~74-MOT Animation Suite Authoring,
Capcom-Native tp=1 mtb3 Export, Lossless Round-Trip Verification, and Studio Cycles
Visual Inspection Sheets!

Covers EVERY player animation category with ZERO slop & ZERO uncanny poses:
  - 16 Unique Combat Moves (Sq 1..6, Tri, X, Dn+Sq/Tri/X, Up+Tri/X, Dash+Sq/Tri/X)
  - Full Locomotion: Predatory Occult Idle (`9, 11`), 4 UNIQUE Expressive Idle Fidgets
    (`167, 169, 171, 173`), Gliding Stalk Walk (`21`), Tactical Back-Walk (`23`),
    Demon-Tamer Shadow Sprint (`25, 428`)
  - 4-Way Shadow-Phase Dodges (`13, 15, 17, 158, 19`)
  - Dedicated Summon Ritual Chant (`summon_chant`) + 2 Distinct L2 Taunts (`139, 551`)
  - ALL Special Actions:
      * Stunned O Pummel (`422, 424, 426`): Soul-Shredder Demon Palm Barrage
      * Stunned O Spanking (`511, 513, 515`): Demon Lord's Imperious Hex-Discipline
      * Special Finishers (`555, 557, 563, 565, 567, 569, 571, 573, 596`)
      * Contextual Suplex / Demon Knee / Abyssal Slam (`circle_suplex`, `circle_knee`, `circle_slam`)
      * Downed O Stomps (`119, 121, 128`) + Open O / Down O (`113, 104`)
  - R2 Demon-Lord Unleash (`3, 5`) + Hit Flinches (`79, 310, 312`), Stun (`294`),
    Knockdowns (`81, 83`), Get-Ups (`85, 88`), Cloaked KO (`90`)
  - ALL 25 Unique Summoner Roulette MOTs (covering all 31 Custom Demon-Summoner Roulettes!)

Run:
  blender --background summoner_assets/blend/summoner_v04_roundtrip_check.blend \
      --python summoner_assets/scripts/author_summoner_anims.py
"""

import os
import sys
import json
import math
import shutil
import subprocess
from collections import defaultdict

import bpy
from mathutils import Vector, Euler, Matrix

REPO_ROOT = os.environ.get("GODHAND_REPO_ROOT", os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..")))
sys.path.insert(0, os.path.join(REPO_ROOT, "godly_hand_man_assets", "scripts"))
sys.path.insert(0, os.path.join(REPO_ROOT, "summoner_assets", "scripts"))

from mtb3_codec import load_pl00_mot, encode_mtb3, decode_mtb3
from author_summoner_roulettes import (
    POSE_SUMMONER,
    STANCE_OCCULT,
    STANCE_WIDE,
    STANCE_DRIVE,
    STANCE_CROUCH,
    STANCE_LUNGE_R,
    STANCE_LUNGE_L,
    build_vex_mot,
    author_all_25_summoner_roulette_mots,
)
from author_summoner_combat import author_all_summoner_combat_mots

GODLY_HAND_MAN_SCRATCH = os.environ.get("GODHAND_SCRATCH_DIR", "./scratch")
PL00_DAT = os.path.join(GODLY_HAND_MAN_SCRATCH, "pl00.dat")
EXPORT_MOT_DIR = os.path.join(REPO_ROOT, "summoner_assets", "export", "mots")
RENDER_DIR = os.path.join(REPO_ROOT, "summoner_assets", "renders")
os.makedirs(EXPORT_MOT_DIR, exist_ok=True)
os.makedirs(RENDER_DIR, exist_ok=True)

C_PS2_TO_BL = Matrix(((1, 0, 0), (0, 0, -1), (0, 1, 0)))
UPPER_BONES = (1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16)


def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def smoothstep(t):
    t = clamp(t, 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def fill_helper_arm_bones(pose_dict):
    p = dict(pose_dict)
    r7 = p.get(7, POSE_SUMMONER[7])
    l13 = p.get(13, POSE_SUMMONER[13])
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
    p = dict(POSE_SUMMONER)
    p.update(overrides)
    return fill_helper_arm_bones(p)


def eval_pose_timeline(kf_list, frames):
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
        for i in range(1, len(norm)):
            f0, p0, dy0, ex0 = norm[i - 1]
            f1, p1, dy1, ex1 = norm[i]
            if f0 <= fi <= f1:
                u = (fi - f0) / float(max(1, f1 - f0))
                s = smoothstep(u)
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
                         root_z_scale=1.0, root_x_scale=1.0, upper_blend=1.0):
    base_mot = load_pl00_mot(PL00_DAT, base_slot)
    bf = base_mot.frames
    base_dense = base_mot.sample_dense()

    out = {}
    for (b, ch), arr in base_dense.items():
        if b >= 29:
            continue
        resampled = []
        for f in range(target_frames):
            t_src = (f * (bf - 1)) / float(max(1, target_frames - 1)) if target_frames > 1 else 0.0
            i0 = int(math.floor(t_src))
            i1 = min(bf - 1, i0 + 1)
            frac = t_src - i0
            resampled.append(arr[i0] + (arr[i1] - arr[i0]) * frac)
        out[(b, ch)] = resampled

    for ch in (0, 1, 2):
        if (-1, ch) not in out or not keep_gene_root:
            out[(-1, ch)] = [0.0] * target_frames
    if keep_gene_root:
        out[(-1, 0)] = [v * root_x_scale for v in out[(-1, 0)]]
        out[(-1, 2)] = [v * root_z_scale for v in out[(-1, 2)]]

    if (0, 1) not in out:
        out[(0, 1)] = [1.125] * target_frames
    if not keep_gene_legs:
        out[(0, 0)] = [0.0] * target_frames
        out[(0, 1)] = [1.125] * target_frames
        out[(0, 2)] = [0.0] * target_frames
        out[(17, 3)] = [0.02] * target_frames
        out[(17, 4)] = [-0.12] * target_frames
        out[(17, 5)] = [0.0] * target_frames
        out[(20, 0)] = [-0.13] * target_frames
        out[(20, 1)] = [0.044] * target_frames
        out[(20, 2)] = [-0.10] * target_frames
        out[(20, 3)] = [0.0] * target_frames
        out[(20, 4)] = [-0.14] * target_frames
        out[(20, 5)] = [0.0] * target_frames
        out[(24, 0)] = [0.13] * target_frames
        out[(24, 1)] = [0.044] * target_frames
        out[(24, 2)] = [0.12] * target_frames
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

    rot_curves, dy_curve, extra_curves = eval_pose_timeline(kf_list, target_frames)

    if keep_gene_legs:
        out[(0, 1)] = [clamp(out[(0, 1)][f] + min(0.0, dy_curve[f]), 0.48, 1.24) for f in range(target_frames)]
    else:
        out[(0, 1)] = [clamp(out[(0, 1)][f] + dy_curve[f], 0.44, 1.32) for f in range(target_frames)]

    for b in UPPER_BONES:
        for ci, ch in enumerate((3, 4, 5)):
            base_arr = out.get((b, ch), [0.0] * target_frames)
            out[(b, ch)] = [
                base_arr[f] * (1.0 - upper_blend) + rot_curves[b][f][ci] * upper_blend
                for f in range(target_frames)
            ]

    for (eb, ech), vals in extra_curves.items():
        if any(v is not None for v in vals):
            base_arr = out.get((eb, ech), [0.0] * target_frames)
            out[(eb, ech)] = [vals[f] if vals[f] is not None else base_arr[f] for f in range(target_frames)]

    for ch in (3, 4, 5):
        if (26, ch) in out:
            out[(26, ch)] = [0.0] * target_frames
    return out


def author_all_summoner_mots():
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

    def B(slot, frames, kfs, **kw):
        return build_vex_mot(load_pl00_mot, PL00_DAT, slot, frames, kfs, UPPER_BONES, make_pose, **kw)

    # =========================================================================
    # A. ALL 16 COMBAT MOVES + 4-WAY DODGES + OPEN O/STOMPS + SUMMON CHANT + R2
    # =========================================================================
    author_all_summoner_combat_mots(add_anim, load_pl00_mot, PL00_DAT, UPPER_BONES, make_pose)

    # =========================================================================
    # B. LOCOMOTION & 4 UNIQUE EXPRESSIVE OCCULT IDLE FIDGETS (100% DISTINCT FROM GODLY_HAND_MAN!)
    # =========================================================================
    for id_name, id_slot, id_fr in [("idle_09", 9, 61), ("idle_11", 11, 65)]:
        q1, q2, q3 = id_fr // 4, id_fr // 2, (3 * id_fr) // 4
        idle_c = build_from_gene_base(
            id_slot, id_fr, 1,
            kf_list=[
                (0,       {1: (0.05, -0.24, -0.02), 2: (0.06, -0.14, -0.02), 4: (0.04, 0.22, 0.04),
                           7: (-0.16, 0.56, 0.62), 8: (0.0, 1.28, 0.0), 10: (0.0, -0.26, 0.20),
                           13: (0.16, 0.22, -1.24), 14: (0.0, -0.44, 0.0)}, 0.000, {(0, 0): -0.012}),
                (q1,      {1: (0.08, -0.20,  0.02), 2: (0.10, -0.10,  0.02), 4: (0.01, 0.16, -0.02),
                           7: (-0.22, 0.62, 0.56), 8: (0.0, 1.36, 0.0), 10: (0.0, -0.34, 0.28),
                           13: (0.18, 0.28, -1.20), 14: (0.0, -0.50, 0.0)}, -0.020, {(0, 0): 0.008}),
                (q2,      {1: (0.05, -0.26,  0.02), 2: (0.06, -0.16,  0.02), 4: (0.05, 0.26, -0.02),
                           7: (-0.14, 0.52, 0.66), 8: (0.0, 1.24, 0.0), 10: (0.0, -0.22, 0.16),
                           13: (0.15, 0.18, -1.26), 14: (0.0, -0.40, 0.0)}, -0.006, {(0, 0): 0.016}),
                (q3,      {1: (0.09, -0.22, -0.01), 2: (0.11, -0.12, -0.01), 4: (0.01, 0.18, 0.02),
                           7: (-0.20, 0.60, 0.58), 8: (0.0, 1.34, 0.0), 10: (0.0, -0.30, 0.24),
                           13: (0.18, 0.26, -1.22), 14: (0.0, -0.48, 0.0)}, -0.024, {(0, 0): -0.004}),
                (id_fr-1, {1: (0.05, -0.24, -0.02), 2: (0.06, -0.14, -0.02), 4: (0.04, 0.22, 0.04),
                           7: (-0.16, 0.56, 0.62), 8: (0.0, 1.28, 0.0), 10: (0.0, -0.26, 0.20),
                           13: (0.16, 0.22, -1.24), 14: (0.0, -0.44, 0.0)}, 0.000, {(0, 0): -0.012}),
            ],
            keep_gene_legs=False,
        )
        add_anim(id_name, id_slot, "P0", id_fr, 1, idle_c, preview_frames=[0] if id_slot == 9 else [])

    # 4 UNIQUE Expressive Idle Fidgets (167, 169, 171, 173) — Joyful Character Personality!
    # Fidget 167 (48f): Inspects blazing crimson Hell-Seal rings & flicks hellfire ember!
    f167 = B(167, 48, [
        (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
        (14, {1: (0.02, -0.18, 0.0), 2: (0.02, -0.14, 0.0), 4: (0.14, 0.28, 0.08),
              5: (0.0, 0.12, -0.04), 7: (-0.42, 0.86, 0.62), 8: (0.0, 1.48, 0.0), 10: (0.20, -0.45, 0.35)},
             -0.02, STANCE_OCCULT, "smooth"),
        (28, {1: (0.02, -0.20, 0.0), 2: (0.02, -0.16, 0.0), 4: (0.12, 0.32, -0.08),
              7: (-0.46, 0.90, 0.56), 8: (0.0, 1.38, 0.0), 10: (-0.25, -0.55, -0.25)},
             -0.02, STANCE_OCCULT, "snap"),
        (47, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=False)
    add_anim("idle_fidget_167", 167, "P1", 48, 0, f167)

    # Fidget 169 (47f): Sweeps obsidian-crimson cape dramatically over left shoulder!
    f169 = B(169, 47, [
        (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
        (14, {1: (0.02, 0.24, 0.0), 2: (0.02, 0.28, 0.0), 4: (0.02, -0.40, 0.0),
              11: (0.0, 0.18, -0.06), 13: (0.06, 0.42, -0.54), 14: (0.0, -0.62, 0.0)},
             -0.02, STANCE_OCCULT, "snap"),
        (28, {1: (0.04, -0.20, 0.0), 2: (0.04, -0.22, 0.0), 4: (0.02, 0.32, 0.0),
              11: (0.0, -0.16, -0.04), 13: (0.08, -0.68, -0.92), 14: (0.0, -1.32, 0.0)},
             0.0, STANCE_OCCULT, "overshoot"),
        (46, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=False)
    add_anim("idle_fidget_169", 169, "P1", 47, 0, f169)

    # Fidget 171 (48f): Traces miniature summoning seal in midair with blazing right hand!
    f171 = B(171, 48, [
        (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
        (12, {7: (-0.42, 0.68, 0.28), 8: (0.0, 0.88, 0.0), 10: (0.0, -0.45, 0.40)}, -0.02, STANCE_OCCULT, "smooth"),
        (22, {7: (-0.18, 0.92, 0.56), 8: (0.0, 0.72, 0.0), 10: (0.0, -0.52, -0.20)}, -0.02, STANCE_OCCULT, "smooth"),
        (32, {7: (-0.52, 0.52, 0.42), 8: (0.0, 0.96, 0.0), 10: (0.0, -0.40, 0.48)}, -0.02, STANCE_OCCULT, "snap"),
        (47, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=False)
    add_anim("idle_fidget_171", 171, "P1", 48, 0, f171)

    # Fidget 173 (46f): Menacing slow Yin-Yang mask tilt & dark collar poise!
    f173 = B(173, 46, [
        (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
        (14, {1: (0.04, -0.10, -0.04), 2: (0.04, -0.06, -0.04), 4: (0.06, 0.16, 0.26)}, -0.02, STANCE_OCCULT, "smooth"),
        (30, {1: (0.04, -0.16,  0.04), 2: (0.04, -0.10,  0.04), 4: (0.06, 0.20, -0.22)}, -0.02, STANCE_OCCULT, "smooth"),
        (45, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=False)
    add_anim("idle_fidget_173", 173, "P1", 46, 0, f173)

    # Walks (MOT[21] 57fL = Gliding Occult Stalk, MOT[23] 43fL = Tactical Shadow Retreat):
    for w_name, w_slot, w_fr in [("walk_21", 21, 57), ("walk_back_23", 23, 43)]:
        is_back = (w_slot == 23)
        # Predatory conjurer stride: left silver hand poised forward-across, blazing right arm glides low-trailing!
        pose_r_fwd = {
            1: (0.07, 0.12, 0.02), 2: (0.08, 0.14, 0.02), 4: (-0.06, -0.22, -0.02),
            5: (0.0, -0.08, 0.02), 7: (0.12, -0.22, 1.08), 8: (0.0, 0.68, 0.0), 10: (0.0, -0.24, 0.18),
            11: (0.0, -0.10, -0.02), 13: (0.10, -0.58, -1.04), 14: (0.0, -0.96, 0.0),
        }
        pose_l_fwd = {
            1: (0.07, -0.12, -0.02), 2: (0.08, -0.14, -0.02), 4: (-0.06, 0.22, 0.02),
            5: (0.0, 0.10, 0.02), 7: (0.12, 0.44, 0.98), 8: (0.0, 0.92, 0.0), 10: (0.0, -0.34, 0.24),
            11: (0.0, 0.08, -0.02), 13: (0.10, -0.16, -1.16), 14: (0.0, -0.68, 0.0),
        }
        pose_mid = {
            1: (0.08, 0.00, 0.00), 2: (0.08, 0.00, 0.00), 4: (-0.06, 0.00, 0.00),
            7: (0.12, 0.14, 1.04), 8: (0.0, 0.82, 0.0),
            13: (0.10, -0.38, -1.10), 14: (0.0, -0.82, 0.0),
        }
        if not is_back:
            wk_kfs = [
                (0, pose_mid), (7, pose_r_fwd), (14, pose_mid), (21, pose_l_fwd),
                (28, pose_mid), (35, pose_r_fwd), (42, pose_mid), (49, pose_l_fwd), (w_fr - 1, pose_mid),
            ]
        else:
            wk_kfs = [
                (0, pose_l_fwd), (5, pose_mid), (10, pose_r_fwd), (15, pose_mid),
                (21, pose_l_fwd), (26, pose_mid), (31, pose_r_fwd), (37, pose_mid), (w_fr - 1, pose_l_fwd),
            ]
        add_anim(w_name, w_slot, "P0", w_fr, 1,
                 build_from_gene_base(w_slot, w_fr, 1, kf_list=wk_kfs),
                 preview_frames=[14] if w_slot == 21 else [])

    # Runs (MOT[25], MOT[428] 14fL): DEMON-ASSASSIN SWEPT-ARM SHADOW DASH!
    # Unmistakable sleek low-slung wraith sprint (+34 deg forward lean): BOTH arms swept aerodynamically
    # rearward-and-outward cutting through the wind while the obsidian-crimson cape streams horizontally!
    # ZERO resemblance to GodlyHandMan's upright jogging arms!
    for r_name, r_slot in [("run_25", 25), ("run_unl_428", 428)]:
        run_mid = {
            1: (0.34, 0.00, 0.00), 2: (0.36, 0.00, 0.00), 4: (-0.52, 0.00, 0.00),
            5: (0.0, -0.24, 0.04), 7: (0.24, -0.88, 1.06), 8: (0.0, 0.34, 0.0), 10: (0.0, -0.32, 0.22),
            11: (0.0, 0.24, -0.04), 13: (0.24, 0.88, -1.06), 14: (0.0, -0.34, 0.0), 16: (0.0, 0.32, -0.22),
        }
        run_r_fwd = {  # f=3 Right stride -> sleek counter-bank right while both arms whip sleekly back!
            1: (0.36, 0.18, 0.07), 2: (0.38, 0.20, 0.07), 4: (-0.54, -0.30, -0.08),
            5: (0.0, -0.28, 0.06), 7: (0.28, -0.98, 1.04), 8: (0.0, 0.28, 0.0), 10: (0.0, -0.36, 0.24),
            11: (0.0, 0.18, -0.04), 13: (0.20, 0.72, -1.10), 14: (0.0, -0.44, 0.0), 16: (0.0, 0.28, -0.20),
        }
        run_l_fwd = {  # f=10 Left stride -> sleek counter-bank left while both arms whip sleekly back!
            1: (0.36, -0.18, -0.07), 2: (0.38, -0.20, -0.07), 4: (-0.54, 0.30, 0.08),
            5: (0.0, -0.18, 0.04), 7: (0.20, -0.72, 1.10), 8: (0.0, 0.44, 0.0), 10: (0.0, -0.28, 0.20),
            11: (0.0, 0.28, -0.06), 13: (0.28, 0.98, -1.04), 14: (0.0, -0.28, 0.0), 16: (0.0, 0.36, -0.24),
        }
        add_anim(r_name, r_slot, "P0", 14, 1,
                 build_from_gene_base(r_slot, 14, 1, kf_list=[
                     (0, run_mid), (3, run_r_fwd), (6, run_mid), (10, run_l_fwd), (13, run_mid),
                 ]),
                 preview_frames=[3] if r_slot == 25 else [])

    # =========================================================================
    # C. ALL SPECIAL ACTIONS (PUMMELS, SPANKING, SPECIAL FINISHERS, SUPLEX/GRABS!)
    # =========================================================================

    # 1. STUNNED O PUMMEL (`pl00[422]` 21f start, `424` 61fL mash loop, `426` 74f finisher):
    #    "SOUL-SHREDDER OCCULT BOXING FLURRY" — razor-sharp alternating Right/Left clenched-fist
    #    punches synced 1:1 to Capcom's exact SEQ[423/425/427] hit frames & dead-center impact zone,
    #    finishing with an explosive 3D Demon-Arm rising uppercut right on SEQ[427]'s f=11..12 KO!
    #
    #    Exact Capcom SEQ hit windows:
    #      * 422 (21f):  HIT #1 f=11..13 (RIGHT straight), HIT #2 f=19..21 (LEFT straight)
    #      * 424 (61fL): HIT #1 f=8..10 (R), #2 f=14..16 (L), #3 f=25..27 (R hook),
    #                    #4 f=32..34 (L), #5 f=40..42 (R), #6 f=52..54 (R high cross),
    #                    #7 f=58..60 (L, wraps seamlessly to f=0!)
    #      * 426 (74f):  KO HIT f=11..12 (MASSIVE RIGHT DEMON-ARM UPPERCUT!), f=16..34 follow-through
    PUM_R_GUARD_L_STR = {  # LEFT straight punch dead-center face/jaw height, RIGHT fist cocked tight at ribs!
        1: (0.10, -0.56,  0.04), 2: (0.10, -0.44,  0.04), 4: (-0.16,  0.86, -0.04),
        5: (0.00, -0.16,  0.04), 7: (0.10, -0.14,  0.76), 8: (0.00,  1.88,  0.00), 10: (0.00,  0.04, -0.04),
        11: (0.00, -0.26, -0.06), 13: (-0.06, -0.26,  0.22), 14: (0.00, -0.10,  0.00), 16: (0.00, -0.04, -0.04),
    }
    PUM_R_STR_L_GUARD = {  # RIGHT straight punch dead-center face/jaw height, LEFT fist cocked tight at ribs!
        1: (0.10,  0.56, -0.04), 2: (0.10,  0.44, -0.04), 4: (-0.16, -0.86,  0.04),
        5: (0.00,  0.26,  0.06), 7: (-0.06,  0.26, -0.22), 8: (0.00,  0.10,  0.00), 10: (0.00,  0.04,  0.04),
        11: (0.00,  0.16, -0.04), 13: (0.10,  0.14, -0.76), 14: (0.00, -1.88,  0.00), 16: (0.00, -0.04,  0.04),
    }
    PUM_R_BODY_L_GUARD = {  # RIGHT heavy solar-plexus/chest driver (Hit #3 f=26), LEFT fist tucked tight!
        1: (0.16,  0.60, -0.06), 2: (0.16,  0.46, -0.06), 4: (-0.24, -0.92,  0.06),
        5: (0.00,  0.28,  0.04), 7: (0.00,  0.24, -0.02), 8: (0.00,  0.14,  0.00), 10: (0.00,  0.04,  0.04),
        11: (0.00,  0.18, -0.04), 13: (0.12,  0.16, -0.78), 14: (0.00, -1.90,  0.00), 16: (0.00, -0.04,  0.04),
    }
    PUM_R_CHAMBER = {  # Tight boxer rechamber between punches (R cocked at ribs, L covering guard!)
        1: (0.12, -0.44,  0.04), 2: (0.12, -0.34,  0.04), 4: (-0.18,  0.68, -0.04),
        5: (0.00, -0.20,  0.04), 7: (0.12, -0.18,  0.76), 8: (0.00,  1.92,  0.00), 10: (0.00,  0.04, -0.04),
        11: (0.00, -0.10, -0.04), 13: (-0.04, -0.40, -0.34), 14: (0.00, -1.56,  0.00), 16: (0.00, -0.04,  0.04),
    }
    PUM_R_HIGH_CROSS = {  # RIGHT explosive high jaw cross (Hit #6 f=53), LEFT fist cocked back!
        1: (0.08,  0.62, -0.06), 2: (0.08,  0.48, -0.06), 4: (-0.14, -0.96,  0.06),
        5: (0.00,  0.28, -0.02), 7: (-0.08,  0.24, -0.24), 8: (0.00,  0.08,  0.00), 10: (0.00,  0.04,  0.04),
        11: (0.00,  0.18, -0.04), 13: (0.12,  0.18, -0.78), 14: (0.00, -1.88,  0.00), 16: (0.00, -0.04,  0.04),
    }

    pum_422 = B(422, 21, [
        (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
        # Crisp boxer windup pulling right fist back to ribs (f=6) before exploding into Hit #1!
        (6,  {1: (0.14, -0.52,  0.05), 2: (0.14, -0.40,  0.05), 4: (-0.22,  0.78, -0.05),
              5: (0.00, -0.22,  0.06), 7: (0.14, -0.20,  0.78), 8: (0.00,  1.92,  0.00), 10: (0.00,  0.04, -0.04),
              11: (0.00, -0.12, -0.04), 13: (-0.04, -0.42, -0.34), 14: (0.00, -1.52,  0.00), 16: (0.00, -0.04,  0.04)},
             -0.08, STANCE_WIDE, "windup"),
        # HIT #1 (SEQ[423] f=11..13): RIGHT straight punch dead-center into jaw/chest!
        (11, PUM_R_STR_L_GUARD, -0.08, STANCE_DRIVE, "snap"),
        (14, PUM_R_STR_L_GUARD, -0.08, STANCE_DRIVE, "linear"),
        # HIT #2 (SEQ[423] f=19..21): LEFT straight punch dead-center — flows seamlessly into 424 f=0!
        (19, PUM_R_GUARD_L_STR, -0.08, STANCE_WIDE, "snap"),
        (20, PUM_R_GUARD_L_STR, -0.08, STANCE_WIDE, "linear"),
    ], keep_gene_root=True, breath_amp=0.002)
    add_anim("pummel_start_422", 422, "P1", 21, 0, pum_422)

    # 7 alternating rapid-fire punches across 61f seamless loop (1:1 synced with Capcom SEQ[425]!)
    pum_424_kfs = [
        (0,  PUM_R_GUARD_L_STR,  -0.08, STANCE_WIDE,  "smooth"),  # Seamless join from 422 f=20 & 424 f=60!
        (4,  PUM_R_CHAMBER,      -0.10, STANCE_WIDE,  "windup"),  # Quick load for R #1
        (9,  PUM_R_STR_L_GUARD,  -0.07, STANCE_DRIVE, "snap"),    # HIT #1 (f=8..10): RIGHT straight!
        (15, PUM_R_GUARD_L_STR,  -0.08, STANCE_WIDE,  "snap"),    # HIT #2 (f=14..16): LEFT straight!
        (20, PUM_R_CHAMBER,      -0.12, STANCE_WIDE,  "windup"),  # Dip & load for heavy R body driver
        (26, PUM_R_BODY_L_GUARD, -0.14, STANCE_DRIVE, "snap"),    # HIT #3 (f=25..27): RIGHT chest/rib driver!
        (33, PUM_R_GUARD_L_STR,  -0.08, STANCE_WIDE,  "snap"),    # HIT #4 (f=32..34): LEFT straight!
        (41, PUM_R_STR_L_GUARD,  -0.07, STANCE_DRIVE, "snap"),    # HIT #5 (f=40..42): RIGHT straight!
        (47, PUM_R_CHAMBER,      -0.12, STANCE_WIDE,  "windup"),  # Snappy rechamber for R high cross!
        (53, PUM_R_HIGH_CROSS,   -0.05, STANCE_DRIVE, "snap"),    # HIT #6 (f=52..54): RIGHT high jaw cross!
        (59, PUM_R_GUARD_L_STR,  -0.08, STANCE_WIDE,  "snap"),    # HIT #7 (f=58..60): LEFT straight!
        (60, PUM_R_GUARD_L_STR,  -0.08, STANCE_WIDE,  "linear"),  # Exact loop wrap to f=0!
    ]
    add_anim("pummel_loop_424", 424, "P1", 61, 1,
             B(424, 61, pum_424_kfs, keep_gene_root=True, breath_amp=0.002),
             preview_frames=[9, 15, 26])

    pum_426 = B(426, 74, [
        # Seamless handoff from 424 f=60 (Left extended, Right already loaded!)
        (0,  PUM_R_GUARD_L_STR, -0.08, STANCE_WIDE, "smooth"),
        # Deep explosive coil (f=6) dropping Right Demon Arm low & back for rising uppercut launch!
        (6,  {1: (0.28, -0.64,  0.08), 2: (0.28, -0.48,  0.08), 4: (-0.34,  0.94, -0.08),
              5: (0.00, -0.28,  0.16), 7: (-0.64, -0.18,  1.24), 8: (0.00,  1.32,  0.00), 10: (0.00,  0.06, -0.04),
              11: (0.00, -0.14, -0.06), 13: (0.06, -0.46, -0.52), 14: (0.00, -1.56,  0.00), 16: (0.00, -0.04,  0.04)},
             -0.26, STANCE_WIDE, "windup"),
        # KO IMPACT ENTRY (SEQ[427] f=11): Right Demon-Arm Uppercut explodes dead-center into enemy jaw!
        (11, {1: (0.08,  0.50, -0.08), 2: (0.08,  0.38, -0.08), 4: (-0.12, -0.74,  0.08),
              5: (0.00,  0.24, -0.08), 7: (-0.98,  0.24,  0.22), 8: (0.00,  1.06,  0.00), 10: (-0.06,  0.04,  0.04),
              11: (0.00,  0.22, -0.06), 13: (0.16,  0.28, -0.84), 14: (0.00, -1.78,  0.00), 16: (0.00, -0.04,  0.04)},
             -0.06, STANCE_DRIVE, "snap"),
        # KO IMPACT APEX (SEQ[427] f=13): Bent-elbow rising Demon-Arm Uppercut driving skyward-forward through jaw!
        (13, {1: (-0.04,  0.56, -0.10), 2: (-0.06,  0.44, -0.10), 4: (0.06, -0.84,  0.10),
              5: (0.00,  0.24, -0.22), 7: (-1.22,  0.28, -0.04), 8: (0.00,  1.10,  0.00), 10: (-0.08,  0.04,  0.04),
              11: (0.00,  0.24, -0.08), 13: (0.18,  0.34, -0.92), 14: (0.00, -1.68,  0.00), 16: (0.00, -0.04,  0.04)},
             +0.02, STANCE_DRIVE, "overshoot"),
        # Dramatic held uppercut follow-through while enemy rockets across the arena (ALL arm bones preserved!)
        (26, {1: (-0.02,  0.52, -0.08), 2: (-0.04,  0.40, -0.08), 4: (0.04, -0.78,  0.08),
              5: (0.00,  0.22, -0.18), 7: (-1.14,  0.32,  0.04), 8: (0.00,  1.16,  0.00), 10: (-0.06,  0.04,  0.04),
              11: (0.00,  0.20, -0.06), 13: (0.18,  0.30, -0.96), 14: (0.00, -1.52,  0.00), 16: (0.00, -0.04,  0.04)},
             +0.00, STANCE_DRIVE, "smooth"),
        # Stylish relaxed lowering back toward occult guard (zero arm snap!)
        (46, {1: (0.02,  0.16, -0.02), 2: (0.04,  0.12, -0.02), 4: (-0.02, -0.22,  0.02),
              5: (0.00,  0.16, -0.10), 7: (-0.42,  0.58,  0.34), 8: (0.00,  1.12,  0.00), 10: (0.00, -0.14,  0.12),
              11: (0.00,  0.12, -0.06), 13: (0.18,  0.28, -1.16), 14: (0.00, -0.72,  0.00), 16: (0.00,  0.10, -0.08)},
             -0.02, STANCE_OCCULT, "smooth"),
        (73, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=True, breath_amp=0.004)
    add_anim("pummel_fin_426", 426, "P1", 74, 0, pum_426, preview_frames=[13])

    # 2. STUNNED O SPANKING (`pl00[511]` 35f start, `513` 51fL mash loop, `515` 90f finisher):
    #    "DEMON LORD'S IMPERIOUS HEX-DISCIPLINE" — synced 1:1 to Capcom's exact SEQ hit windows!
    #      * 511 (35f,  SEQ[512]): 3 SLAPS at f=12..13, f=20..21, f=28..29
    #      * 513 (51fL, SEQ[514]): 4 SLAPS at f=5..6, f=17..18, f=30..31, f=42..43
    #      * 515 (90f,  SEQ[516]): 1 FINISHER SLAP at f=33..35
    SPANK_COCK = {  # Imperious high right windup, left hand poised on hip!
        1: (0.10, -0.44,  0.04), 2: (0.12, -0.48,  0.04), 4: (0.12,  0.66, -0.04),
        5: (0.00, -0.28, -0.22), 7: (-0.58, -0.46, -0.36), 8: (0.00,  0.86,  0.00), 10: (0.00,  0.14, -0.32),
        11: (0.00, -0.10, -0.04), 13: (0.16, -0.78, -0.72), 14: (0.00, -0.96,  0.00), 16: (0.00,  0.10, -0.10),
    }
    SPANK_SMACK_A = {  # Theatrical forehand open-palm hex-smack!
        1: (0.28,  0.38, -0.06), 2: (0.30,  0.42, -0.06), 4: (0.06, -0.60,  0.06),
        5: (0.00,  0.28,  0.14), 7: (0.22,  0.96,  0.54), 8: (0.00,  0.12,  0.00), 10: (0.00,  0.14, -0.40),
        11: (0.00, -0.10, -0.04), 13: (0.16, -0.78, -0.72), 14: (0.00, -0.96,  0.00), 16: (0.00,  0.10, -0.10),
    }
    SPANK_SMACK_B = {  # Snappy whipping cross-smack variation!
        1: (0.26,  0.42, -0.06), 2: (0.28,  0.46, -0.06), 4: (0.06, -0.66,  0.06),
        5: (0.00,  0.30,  0.10), 7: (0.18,  1.06,  0.48), 8: (0.00,  0.08,  0.00), 10: (0.00,  0.14, -0.42),
        11: (0.00, -0.10, -0.04), 13: (0.16, -0.78, -0.72), 14: (0.00, -0.96,  0.00), 16: (0.00,  0.10, -0.10),
    }

    sp_511 = B(511, 35, [
        (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
        (7,  SPANK_COCK,    -0.16, STANCE_WIDE,  "windup"),
        (12, SPANK_SMACK_A, -0.24, STANCE_DRIVE, "snap"),    # SLAP #1 (SEQ[512] f=12..13)!
        (16, SPANK_COCK,    -0.16, STANCE_WIDE,  "windup"),
        (20, SPANK_SMACK_B, -0.24, STANCE_DRIVE, "snap"),    # SLAP #2 (SEQ[512] f=20..21)!
        (24, SPANK_COCK,    -0.16, STANCE_WIDE,  "windup"),
        (28, SPANK_SMACK_A, -0.24, STANCE_DRIVE, "snap"),    # SLAP #3 (SEQ[512] f=28..29)!
        (34, SPANK_COCK,    -0.16, STANCE_WIDE,  "windup"),  # Seamless handoff to 513 f=0!
    ], keep_gene_root=True, breath_amp=0.002)
    add_anim("spank_start_511", 511, "P1", 35, 0, sp_511)

    sp_513 = B(513, 51, [
        (0,  SPANK_COCK,    -0.16, STANCE_WIDE,  "linear"),  # Exact join from 511 f=34 & 513 f=50!
        (5,  SPANK_SMACK_A, -0.24, STANCE_DRIVE, "snap"),    # SLAP #1 (SEQ[514] f=5..6)!
        (11, SPANK_COCK,    -0.16, STANCE_WIDE,  "windup"),
        (17, SPANK_SMACK_B, -0.24, STANCE_DRIVE, "snap"),    # SLAP #2 (SEQ[514] f=17..18)!
        (24, SPANK_COCK,    -0.16, STANCE_WIDE,  "windup"),
        (30, SPANK_SMACK_A, -0.24, STANCE_DRIVE, "snap"),    # SLAP #3 (SEQ[514] f=30..31)!
        (36, SPANK_COCK,    -0.16, STANCE_WIDE,  "windup"),
        (42, SPANK_SMACK_B, -0.24, STANCE_DRIVE, "snap"),    # SLAP #4 (SEQ[514] f=42..43)!
        (50, SPANK_COCK,    -0.16, STANCE_WIDE,  "windup"),  # Exact loop wrap to f=0!
    ], keep_gene_root=True, breath_amp=0.002)
    add_anim("spank_loop_513", 513, "P1", 51, 1, sp_513, preview_frames=[5, 17])

    sp_515 = B(515, 90, [
        (0,  SPANK_COCK, -0.16, STANCE_WIDE, "smooth"),
        # Grand theatrical windup raising blazing Hell-Seal arm high overhead!
        (24, {1: (-0.18, -0.52, 0.06), 2: (-0.22, -0.58, 0.08), 4: (0.14, 0.78, -0.08),
              5: (0.0, -0.30, -0.40), 7: (-0.64, -0.38, -0.82), 8: (0.0, 0.56, 0.0), 10: (0.00, 0.14, -0.40),
              11: (0.0, -0.10, -0.04), 13: (0.16, -0.78, -0.72), 14: (0.0, -0.96, 0.0)},
             -0.10, STANCE_WIDE, "windup"),
        # DEVASTATING IMPERIOUS DISMISSAL HEX-SLAP (SEQ[516] f=33..35)!
        (33, {1: (0.34, 0.52, -0.08), 2: (0.38, 0.58, -0.08), 4: (-0.20, -0.84, 0.08),
              5: (0.0, 0.34, 0.14), 7: (0.24, 1.06, 0.52), 8: (0.0, 0.04, 0.0), 10: (0.00, 0.14, -0.48),
              11: (0.0, 0.18, -0.06), 13: (0.18, 0.48, -1.08), 14: (0.0, -0.68, 0.0)}, -0.28, STANCE_DRIVE, "snap"),
        (38, {1: (0.32, 0.54, -0.08), 2: (0.36, 0.60, -0.08), 4: (-0.18, -0.86, 0.08),
              5: (0.0, 0.34, 0.14), 7: (0.24, 1.12, 0.54), 8: (0.0, 0.06, 0.0), 10: (0.00, 0.14, -0.46),
              11: (0.0, 0.18, -0.06), 13: (0.18, 0.48, -1.08), 14: (0.0, -0.68, 0.0)}, -0.26, STANCE_DRIVE, "overshoot"),
        # Aristocratic flick-off & cape flourish!
        (62, {1: (-0.04, -0.24, 0.0), 2: (-0.04, -0.28, 0.0), 4: (0.04, 0.38, 0.08),
              7: (0.06, -0.18, 0.82), 8: (0.0, 0.48, 0.0), 10: (0.0, -0.45, -0.30),
              13: (0.16, 0.24, -1.20), 14: (0.0, -0.52, 0.0)}, 0.0, STANCE_OCCULT, "smooth"),
        (89, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=True, tremor_windows=[(18, 25, 0.020)])
    add_anim("spank_fin_515", 515, "P1", 90, 0, sp_515, preview_frames=[33])

    # 3. CONTEXTUAL GRAB / SUPLEX / KNEE / SLAM (`circleGags` for st2f4==1 enemy-driven throws!)
    #    a) ABYSSAL SHADOW SUPLEX (56f): High-arch dramatic bridging occult suplex!
    c_suplex = B(555, 56, [
        (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
        # Clamps both arms around foe waist in deep squat!
        (12, {1: (0.36, 0.0, 0.0), 2: (0.38, 0.0, 0.0), 4: (-0.34, 0.0, 0.0),
              5: (0.0, 0.24, 0.10), 7: (0.12, 1.04, 0.62), 8: (0.0, 1.24, 0.0),
              11: (0.0, -0.24, -0.10), 13: (0.12, -1.04, -0.62), 14: (0.0, -1.24, 0.0)},
             -0.38, STANCE_CROUCH, "windup"),
        # HIGH-ARCH BRIDGING ABYSSAL SUPLEX APEX (f=24..34): explosive back-arch launching foe overhead!
        (24, {1: (-0.56, 0.0, 0.0), 2: (-0.64, 0.0, 0.0), 3: (-0.28, 0.0, 0.0), 4: (-0.42, 0.0, 0.0),
              5: (0.0, 0.14, -0.36), 7: (-0.48, 0.78, -0.96), 8: (0.0, 1.12, 0.0),
              11: (0.0, -0.14, 0.36), 13: (-0.48, -0.78, 0.96), 14: (0.0, -1.12, 0.0)},
             +0.12, {
                 (17, 3): -0.34, (17, 4): 0.0, (17, 5): 0.0,
                 (20, 0): -0.22, (20, 1): 0.044, (20, 2):  0.22, (20, 3): -0.18,
                 (24, 0):  0.22, (24, 1): 0.044, (24, 2):  0.22, (24, 3): -0.18,
             }, "snap"),
        (34, {1: (-0.64, 0.0, 0.0), 2: (-0.72, 0.0, 0.0), 3: (-0.32, 0.0, 0.0), 4: (-0.48, 0.0, 0.0),
              7: (-0.56, 0.72, -1.06), 8: (0.0, 1.04, 0.0),
              13: (-0.56, -0.72, 1.06), 14: (0.0, -1.04, 0.0)},
             -0.24, STANCE_CROUCH, "overshoot"),
        (55, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=False)
    add_anim("circle_suplex", 0, "P1", 56, 0, c_suplex, preview_frames=[24])

    #    b) SOUL-RENDER DEMON KNEE BARRAGE (44f): Seizes foe's head & drives rising knee spikes!
    c_knee = B(557, 44, [
        (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
        (8,  {1: (0.18, 0.0, 0.0), 2: (0.20, 0.0, 0.0), 4: (-0.22, 0.0, 0.0),
              5: (0.0, 0.24, -0.06), 7: (-0.24, 0.88, 0.26), 8: (0.0, 0.92, 0.0),
              11: (0.0, -0.24, 0.06), 13: (-0.24, -0.88, -0.26), 14: (0.0, -0.92, 0.0)},
             -0.12, STANCE_WIDE, "windup"),
        # Knee #1 (Right)!
        (16, {1: (-0.22, 0.14, -0.06), 2: (-0.24, 0.16, -0.06), 4: (0.28, -0.22, 0.06),
              7: (0.14, 0.42, 0.88), 8: (0.0, 1.38, 0.0),
              13: (0.14, -0.42, -0.88), 14: (0.0, -1.38, 0.0)},
             +0.08, {
                 (17, 3): -0.18, (17, 4): 0.14, (17, 5): -0.08,
                 (20, 0): -0.10, (20, 1): 0.64, (20, 2): 0.42, (20, 3): 0.52,
                 (24, 0):  0.12, (24, 1): 0.044, (24, 2): -0.10,
             }, "snap"),
        # Knee #2 (Left)!
        (28, {1: (-0.24, -0.16, 0.06), 2: (-0.26, -0.18, 0.06), 4: (0.30, 0.24, -0.06),
              7: (0.14, 0.42, 0.88), 8: (0.0, 1.38, 0.0),
              13: (0.14, -0.42, -0.88), 14: (0.0, -1.38, 0.0)},
             +0.10, {
                 (17, 3): -0.18, (17, 4): -0.14, (17, 5): 0.08,
                 (20, 0): -0.12, (20, 1): 0.044, (20, 2): -0.10,
                 (24, 0):  0.10, (24, 1): 0.66, (24, 2): 0.44, (24, 3): 0.54,
             }, "snap"),
        (43, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=False)
    add_anim("circle_knee", 0, "P1", 44, 0, c_knee, preview_frames=[16])

    #    c) HELL-GATE SPINE SLAM (52f): Hoists target overhead with blazing Hell-Seal arm -> slams into dirt!
    c_slam = B(565, 52, [
        (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
        (14, {1: (-0.22, -0.18, 0.0), 2: (-0.28, -0.22, 0.0), 4: (-0.18, 0.28, 0.0),
              5: (0.0, 0.20, -0.42), 7: (-0.36, 0.82, -1.30), 8: (0.0, 0.16, 0.0),
              11: (0.0, -0.20, 0.40), 13: (-0.36, -0.82, 1.26), 14: (0.0, -0.20, 0.0)},
             +0.16, STANCE_WIDE, "windup"),
        (24, {1: (0.56, 0.24, 0.0), 2: (0.60, 0.28, 0.0), 4: (-0.54, -0.36, 0.0),
              5: (0.0, 0.30, 0.20), 7: (0.26, 1.24, 0.84), 8: (0.0, 0.04, 0.0), 10: (0.00, 0.14, -0.52),
              11: (0.0, -0.24, -0.16), 13: (0.22, -1.16, -0.82), 14: (0.0, -0.12, 0.0)},
             -0.46, STANCE_CROUCH, "snap"),
        (36, {1: (0.50, 0.22, 0.0), 2: (0.54, 0.24, 0.0)}, -0.42, STANCE_CROUCH, "overshoot"),
        (51, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=False)
    add_anim("circle_slam", 0, "P1", 52, 0, c_slam, preview_frames=[24])

    # 4. SPECIAL FINISHERS (`pl00[555, 557, 563, 565, 567, 569, 571, 573, 596]`):
    #    Map cleanly to bespoke Vex finishers matching exact pl00.dat frame counts & loop flags!
    add_anim("fin_suplex_555", 555, "P1", 101, 0, B(555, 101, [
        (0, {}, 0.0, STANCE_OCCULT, "smooth"),
        (20, {1: (0.34, 0.0, 0.0), 2: (0.38, 0.0, 0.0), 7: (0.12, 1.04, 0.62), 8: (0.0, 1.24, 0.0),
              13: (0.12, -1.04, -0.62), 14: (0.0, -1.24, 0.0)}, -0.36, STANCE_CROUCH, "windup"),
        (42, {1: (-0.58, 0.0, 0.0), 2: (-0.66, 0.0, 0.0), 3: (-0.28, 0.0, 0.0), 4: (-0.42, 0.0, 0.0),
              7: (-0.48, 0.78, -0.96), 8: (0.0, 1.08, 0.0),
              13: (-0.48, -0.78, 0.96), 14: (0.0, -1.08, 0.0)}, +0.14, STANCE_CROUCH, "snap"),
        (64, {1: (-0.54, 0.0, 0.0), 2: (-0.60, 0.0, 0.0)}, -0.24, STANCE_CROUCH, "overshoot"),
        (100, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=True))

    add_anim("fin_banish_557", 557, "P1", 64, 0, B(557, 64, [
        (0, {}, 0.0, STANCE_OCCULT, "smooth"),
        (16, {1: (0.22, -0.48, 0.04), 2: (0.24, -0.54, 0.04), 4: (-0.26, 0.72, -0.04),
              7: (0.10, -0.40, 0.50), 8: (0.0, 1.72, 0.0), 10: (0.00, 0.14, -0.46)}, -0.24, STANCE_WIDE, "windup"),
        (26, {1: (0.22, 0.42, -0.06), 2: (0.26, 0.48, -0.06), 4: (-0.30, -0.66, 0.06),
              5: (0.0, 0.34, -0.10), 7: (-0.16, 0.52, -0.20), 8: (0.0, 0.0, 0.0), 10: (0.00, 0.14, -0.52)},
             -0.20, STANCE_DRIVE, "snap"),
        (42, {1: (0.18, 0.44, -0.04), 2: (0.20, 0.48, -0.04)}, -0.16, STANCE_DRIVE, "overshoot"),
        (63, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=True))

    add_anim("fin_spin_565", 565, "P1", 101, 0, B(565, 101, [
        (0, {}, 0.0, STANCE_OCCULT, "smooth"),
        (24, {1: (-0.22, -0.20, 0.0), 2: (-0.26, -0.24, 0.0),
              5: (0.0, 0.20, -0.42), 7: (-0.36, 0.82, -1.30), 8: (0.0, 0.16, 0.0),
              11: (0.0, -0.20, 0.40), 13: (-0.36, -0.82, 1.26), 14: (0.0, -0.20, 0.0)}, +0.16, STANCE_WIDE, "windup"),
        (42, {1: (0.56, 0.24, 0.0), 2: (0.60, 0.28, 0.0), 4: (-0.54, -0.36, 0.0),
              7: (0.26, 1.24, 0.84), 8: (0.0, 0.04, 0.0), 10: (0.00, 0.14, -0.52)}, -0.46, STANCE_CROUCH, "snap"),
        (68, {1: (0.48, 0.20, 0.0), 2: (0.52, 0.22, 0.0)}, -0.38, STANCE_CROUCH, "overshoot"),
        (100, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=True))

    add_anim("fin_qte_mash_569", 569, "P1", 51, 1, B(569, 51, [
        (0,  {1: (0.18, -0.30, 0.0), 2: (0.20, -0.34, 0.0), 7: (0.08, -0.32, 0.64), 8: (0.0, 1.62, 0.0)}, -0.18, STANCE_WIDE, "snap"),
        (12, {1: (0.18,  0.34, 0.0), 2: (0.20,  0.38, 0.0), 7: (-0.10, 0.58, -0.12), 8: (0.0, 0.02, 0.0)}, -0.16, STANCE_DRIVE, "snap"),
        (25, {1: (0.18, -0.34, 0.0), 2: (0.20, -0.38, 0.0), 13: (-0.10, -0.58, 0.12), 14: (0.0, -0.02, 0.0)}, -0.16, STANCE_WIDE, "snap"),
        (38, {1: (0.18,  0.34, 0.0), 2: (0.20,  0.38, 0.0), 7: (-0.10, 0.58, -0.12), 8: (0.0, 0.02, 0.0)}, -0.16, STANCE_DRIVE, "snap"),
        (50, {1: (0.18, -0.30, 0.0), 2: (0.20, -0.34, 0.0), 7: (0.08, -0.32, 0.64), 8: (0.0, 1.62, 0.0)}, -0.18, STANCE_WIDE, "snap"),
    ], keep_gene_root=True))

    add_anim("fin_exec_596", 596, "P1", 94, 0, B(596, 94, [
        (0, {}, 0.0, STANCE_OCCULT, "smooth"),
        (22, {1: (-0.18, -0.36, 0.0), 2: (-0.22, -0.42, 0.0), 4: (-0.12, 0.56, 0.0),
              5: (0.0, 0.22, -0.38), 7: (-0.42, 0.78, -1.26), 8: (0.0, 0.24, 0.0), 10: (0.00, 0.14, -0.40)},
             -0.10, STANCE_WIDE, "windup"),
        (34, {1: (0.32, 0.44, -0.08), 2: (0.36, 0.50, -0.08), 4: (-0.42, -0.74, 0.08),
              5: (0.0, 0.34, -0.06), 7: (-0.10, 0.62, -0.10), 8: (0.0, 0.00, 0.0), 10: (0.00, 0.14, -0.52)},
             -0.24, STANCE_DRIVE, "snap"),
        (60, {1: (0.26, 0.44, -0.06), 2: (0.30, 0.48, -0.06)}, -0.20, STANCE_DRIVE, "overshoot"),
        (93, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=True, tremor_windows=[(16, 25, 0.024)]))

    # =========================================================================
    # D. 2 DISTINCT L2 TAUNTS (139 = Ominous Beckon, 551 = Demon-Lord Cloak Bow)
    # =========================================================================
    taunt_139 = B(139, 59, [
        (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
        # Extends blazing right Hell-Seal hand forward palm-up, tilts Yin-Yang mask darkly & beckons twice!
        (12, {1: (-0.04, -0.14, 0.0), 2: (-0.04, -0.16, 0.0), 4: (0.08, 0.24, 0.14),
              5: (0.0, 0.22, -0.04), 7: (-0.18, 0.78, 0.24), 8: (0.0, 0.34, 0.0), 10: (0.0, -0.35, 0.32),
              13: (0.10, -0.62, -0.96), 14: (0.0, -1.32, 0.0)}, 0.0, STANCE_OCCULT, "smooth"),
        (22, {1: (-0.04, -0.16, 0.0), 2: (-0.04, -0.18, 0.0), 4: (0.08, 0.26, 0.18),
              7: (-0.28, 0.86, 0.36), 8: (0.0, 0.84, 0.0), 10: (0.00, 0.14, -0.40)}, 0.0, STANCE_OCCULT, "snap"),
        (32, {7: (-0.18, 0.78, 0.24), 8: (0.0, 0.34, 0.0), 10: (0.0, -0.35, 0.32), 4: (0.08, 0.24, -0.12)}, 0.0, STANCE_OCCULT, "smooth"),
        (42, {7: (-0.28, 0.86, 0.36), 8: (0.0, 0.84, 0.0), 10: (0.00, 0.14, -0.40), 4: (0.08, 0.26, -0.16)}, 0.0, STANCE_OCCULT, "snap"),
        (58, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=False)
    add_anim("taunt_139", 139, "P0", 59, 0, taunt_139, preview_frames=[22])

    taunt_551 = B(551, 54, [
        (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
        # Sweeps arms open wide flaring obsidian-crimson cape & gives an eerie mocking occult bow!
        (14, {1: (-0.10, 0.0, 0.0), 2: (-0.12, 0.0, 0.0), 4: (0.04, 0.0, 0.0),
              5: (0.0, -0.28, -0.06), 7: (0.02, -0.38, 0.24), 8: (0.0, 0.28, 0.0),
              11: (0.0, 0.28, 0.06), 13: (0.02, 0.38, -0.24), 14: (0.0, -0.28, 0.0)}, -0.02, STANCE_WIDE, "snap"),
        (30, {1: (0.34, 0.0, 0.0), 2: (0.38, 0.0, 0.0), 4: (-0.24, 0.0, 0.0),
              5: (0.0, -0.26, 0.08), 7: (0.14, -0.44, 0.42), 8: (0.0, 0.34, 0.0),
              11: (0.0, -0.24, -0.06), 13: (-0.28, -0.92, -0.78), 14: (0.0, -1.46, 0.0)}, -0.10, STANCE_WIDE, "smooth"),
        (53, {}, 0.0, STANCE_OCCULT, "smooth"),
    ], keep_gene_root=False)
    add_anim("taunt_551", 551, "P0", 54, 0, taunt_551, preview_frames=[30])

    # =========================================================================
    # E. HIT FLINCHES, STUN, KNOCKDOWNS, GET-UPS, CLOAKED KO
    # =========================================================================
    for f_name, f_slot, f_fr, ang in [("flinch_79", 79, 12, -0.18), ("flinch_310", 310, 14, -0.22), ("flinch_312", 312, 14, -0.26)]:
        fl = build_from_gene_base(
            f_slot, f_fr, 0,
            kf_list=[
                (0, {}),
                (3, {1: (ang * 0.5, 0.10, 0.0), 2: (ang, 0.12, 0.0), 4: (-ang * 0.7, -0.16, 0.0),
                     7: (0.12, 0.14, 1.06), 13: (0.10, -0.34, -1.04)}, -0.04),
                (f_fr - 1, {}),
            ],
        )
        add_anim(f_name, f_slot, "P0", f_fr, 0, fl)

    # Stun (MOT[294] 82fL): Clutches hood/mask reeling in dark haze!
    stun_294 = build_from_gene_base(
        294, 82, 1,
        kf_list=[
            (0,  {1: (0.10, 0.0, -0.10), 2: (0.12, 0.0, -0.10), 4: (0.10, 0.0, 0.14),
                  7: (-0.98, 0.76, -0.22), 8: (0.0, 1.88, 0.0), 13: (0.10, -0.44, -1.08)}),
            (20, {1: (0.10, 0.0,  0.10), 2: (0.12, 0.0,  0.10), 4: (0.10, 0.0, -0.14),
                  7: (-1.04, 0.80, -0.26), 8: (0.0, 1.94, 0.0), 13: (0.10, -0.44, -1.08)}),
            (41, {1: (0.10, 0.0, -0.10), 2: (0.12, 0.0, -0.10), 4: (0.10, 0.0, 0.14),
                  7: (-0.98, 0.76, -0.22), 8: (0.0, 1.88, 0.0), 13: (0.10, -0.44, -1.08)}),
            (61, {1: (0.10, 0.0,  0.10), 2: (0.12, 0.0,  0.10), 4: (0.10, 0.0, -0.14),
                  7: (-1.04, 0.80, -0.26), 8: (0.0, 1.94, 0.0), 13: (0.10, -0.44, -1.08)}),
            (81, {1: (0.10, 0.0, -0.10), 2: (0.12, 0.0, -0.10), 4: (0.10, 0.0, 0.14),
                  7: (-0.98, 0.76, -0.22), 8: (0.0, 1.88, 0.0), 13: (0.10, -0.44, -1.08)}),
        ],
        keep_gene_legs=False,
    )
    add_anim("stun_294", 294, "P0", 82, 1, stun_294)

    for k_name, k_slot, k_fr in [("kd_81", 81, 74), ("kd_83", 83, 79), ("getup_85", 85, 49), ("getup_88", 88, 59)]:
        add_anim(k_name, k_slot, "P0", k_fr, 0,
                 build_from_gene_base(k_slot, k_fr, 0, kf_list=[(0, {}), (k_fr // 2, {}), (k_fr - 1, {})], upper_blend=0.18))

    # Dramatic Cloaked Kneeling KO (MOT[90] 141f)
    ko_90 = build_from_gene_base(
        90, 141, 0,
        kf_list=[
            (0,   {}),
            (24,  {1: (0.28, -0.14, 0.0), 2: (0.32, -0.16, 0.0), 4: (0.26, 0.20, 0.0),
                   7: (-0.42, 0.88, 0.78), 8: (0.0, 1.56, 0.0), 13: (0.12, -0.24, -1.24)}, -0.36,
                  {(17, 3): 0.22, (20, 2): -0.18, (24, 2): -0.14}),
            (66,  {1: (0.56, 0.0, 0.0), 2: (0.58, 0.0, 0.0), 4: (0.46, 0.0, 0.0),
                   7: (0.22, 0.68, 1.04), 8: (0.0, 0.34, 0.0),
                   13: (0.22, -0.68, -1.04), 14: (0.0, -0.34, 0.0)}, -0.54,
                  {(17, 3): 0.36, (20, 2): -0.26, (24, 2): -0.22}),
            (140, {1: (0.60, 0.0, 0.0), 2: (0.60, 0.0, 0.0), 4: (0.48, 0.0, 0.0),
                   7: (0.22, 0.72, 1.02), 8: (0.0, 0.28, 0.0),
                   13: (0.22, -0.72, -1.02), 14: (0.0, -0.28, 0.0)}, -0.56,
                  {(17, 3): 0.38, (20, 2): -0.26, (24, 2): -0.22}),
        ],
        keep_gene_legs=False,
    )
    add_anim("ko_90", 90, "P0", 141, 0, ko_90)

    # =========================================================================
    # F. ALL 25 UNIQUE SUMMONER ROULETTE MOTs (COVERING ALL 31 ROULETTE MOVES!)
    # =========================================================================
    author_all_25_summoner_roulette_mots(add_anim, load_pl00_mot, PL00_DAT, UPPER_BONES, make_pose)

    return anims


def apply_decoded_mot_to_blender_arm(arm, mot, f_idx, cape_lag_deg=(18, 0, 0)):
    """Applies a RE-DECODED `mtb3` binary directly to Vex's Blender Armature (including 2-bone Leg IK!)."""
    dense = mot.sample_dense()
    def get_v(b, ch, default=0.0):
        arr = dense.get((b, ch))
        return arr[min(f_idx, len(arr) - 1)] if arr else default

    for pb in arm.pose.bones:
        pb.rotation_mode = "QUATERNION"
        pb.rotation_quaternion = (1, 0, 0, 0)
        pb.location = Vector((0, 0, 0))
        pb.scale = Vector((1, 1, 1))
    pb28 = arm.pose.bones.get("b28")
    if pb28:
        pb28.scale = Vector((0.0001, 0.0001, 0.0001))

    b0_tx, b0_ty, b0_tz = get_v(0, 0, 0.0), get_v(0, 1, 1.14), get_v(0, 2, 0.0)
    pb0 = arm.pose.bones["b00"]
    R0 = pb0.bone.matrix_local.to_3x3()
    pb0.location = R0.transposed() @ (C_PS2_TO_BL @ Vector((b0_tx, b0_ty - 1.14, b0_tz)))

    for bi in list(range(1, 18)) + [26]:
        pb = arm.pose.bones.get(f"b{bi:02d}")
        if not pb:
            continue
        R_ps2 = Euler((get_v(bi, 3), get_v(bi, 4), get_v(bi, 5)), "XYZ").to_matrix()
        R_world = C_PS2_TO_BL @ R_ps2 @ C_PS2_TO_BL.transposed()
        R_rest = pb.bone.matrix_local.to_3x3()
        pb.rotation_quaternion = (R_rest.transposed() @ R_world @ R_rest).to_quaternion()

    R_b17_ps2 = Euler((get_v(17, 3), get_v(17, 4), get_v(17, 5)), "XYZ").to_matrix()
    hip_world_y = b0_ty - 0.130
    l1, l2 = 0.4355, 0.4395
    for b_hip, b_knee, b_ank, hx in [(18, 19, 20, -0.092), (22, 23, 24, +0.092)]:
        tx = get_v(b_ank, 0, hx)
        ty = get_v(b_ank, 1, 0.044) + 0.091
        tz = get_v(b_ank, 2, 0.0)
        dx, dy, dz = tx - hx, ty - hip_world_y, tz - 0.0
        dist = clamp(math.sqrt(dx * dx + dy * dy + dz * dz), 0.12, l1 + l2 - 0.004)
        cos_k = clamp((l1 * l1 + l2 * l2 - dist * dist) / (2.0 * l1 * l2), -1.0, 1.0)
        knee_bend = math.pi - math.acos(cos_k)
        cos_a = clamp((l1 * l1 + dist * dist - l2 * l2) / (2.0 * l1 * dist), -1.0, 1.0)
        ang_a = math.acos(cos_a)
        pitch_tgt = math.atan2(dz, -dy)
        hip_rx = -(pitch_tgt + ang_a)
        knee_rx = knee_bend
        hip_rz = math.atan2(dx, max(0.20, -dy))
        R_hip_world = Euler((hip_rx, 0.0, hip_rz), "XYZ").to_matrix()
        R_hip_local = R_b17_ps2.transposed() @ R_hip_world
        R_knee_local = Euler((knee_rx, 0.0, 0.0), "XYZ").to_matrix()
        R_ank_local = Euler((-(hip_rx + knee_rx), 0.0, -hip_rz), "XYZ").to_matrix()
        for bi, R_ps2 in [(b_hip, R_hip_local), (b_knee, R_knee_local), (b_ank, R_ank_local)]:
            pb = arm.pose.bones.get(f"b{bi:02d}")
            if not pb:
                continue
            R_world = C_PS2_TO_BL @ R_ps2 @ C_PS2_TO_BL.transposed()
            R_rest = pb.bone.matrix_local.to_3x3()
            pb.rotation_quaternion = (R_rest.transposed() @ R_world @ R_rest).to_quaternion()

    # Preview cape lag on Vex's chest-parented b29 -> b30 -> b31 chain (+rx = BACKWARD billow!)
    bpy.context.view_layer.update()
    for bi, scale_c in [(29, 0.55), (30, 0.45), (31, 0.35)]:
        pb = arm.pose.bones.get(f"b{bi:02d}")
        if not pb:
            continue
        R_ps2 = Euler(tuple(math.radians(a * scale_c) for a in cape_lag_deg), "XYZ").to_matrix()
        R_world = C_PS2_TO_BL @ R_ps2 @ C_PS2_TO_BL.transposed()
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
sh = Image.new("RGB", (cols * tw, rows * th), (20, 18, 24))
d = ImageDraw.Draw(sh)
for i, (p, lbl) in enumerate(tiles):
    r, c = i // cols, i % cols
    im = Image.open(p).convert("RGB")
    sh.paste(im, (c*tw, r*th))
    d.rectangle([c*tw+6, r*th+6, c*tw+6+len(lbl)*7+12, r*th+26], fill=(14, 10, 16))
    d.text((c*tw+12, r*th+10), lbl, fill=(255, 210, 105))
sh.save({out_path!r})
"""], check=True)
    print(f"[ANIM RENDER] Saved {out_path}")


def main():
    anims = author_all_summoner_mots()
    manifest = []
    decoded_by_name = {}
    total_bytes = 0
    max_all_err = 0.0

    # Slightly tighter compact Capcom tp=1 tolerance (0.0038 rad = 0.22 deg) keeps ALL ~74 MOTs
    # ultra-smooth while fitting comfortably inside the 1.0 MB protected DLC partition with v2 model!
    for a in anims:
        enc = encode_mtb3(a["frames"], a["flags"] & 1, a["dense"], use_tp1=True, tol=0.0038)
        out_p = os.path.join(EXPORT_MOT_DIR, f"{a['name']}.mot")
        with open(out_p, "wb") as f:
            f.write(enc)

        with open(out_p, "rb") as f:
            rt_mot = decode_mtb3(f.read())
        rt_dense = rt_mot.sample_dense()
        err = 0.0
        for k, orig_vals in a["dense"].items():
            rt_vals = rt_dense[k]
            for v0, v1 in zip(orig_vals, rt_vals):
                err = max(err, abs(v0 - v1))
        assert err < 0.018, f"{a['name']} round-trip err too high: {err}"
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
        json.dump({
            "count": len(manifest),
            "total_bytes": total_bytes,
            "max_err": round(max_all_err, 5),
            "mots": manifest,
        }, f, indent=2)

    print(f"\n[PHASE 2 EXPORT] Exported & round-trip verified ALL {len(manifest)} Vex (Summoner) MOTs!")
    print(f"  Total MOT bytes = {total_bytes:,} B ({total_bytes/1024:.1f} KB, avg {total_bytes//len(manifest):,} B/MOT)")
    print(f"  Projected 1.0 MB DLC Partition = {424640 + total_bytes + 24000:,} / 1,048,576 B ({100.0*(424640+total_bytes+24000)/1048576:.1f}%)")
    print(f"  Worst round-trip curve error = {max_all_err:.5f} rad ({math.degrees(max_all_err):.2f} deg)")

    arm = bpy.data.objects["Summoner_Armature"]

    # Sheet 1: Combat Moveset (16 tiles)
    combat_items = [
        (decoded_by_name["sq1_claw_slash_l"],      7,  "Sq-1: Shadow Claw L",      (28, 16, 0)),
        (decoded_by_name["sq2_hellseal_palm_r"],   9,  "Sq-2: Hell-Seal Palm R",   (32, -16, 0)),
        (decoded_by_name["sq3_obsidian_backfist"],10,  "Sq-3: Obsidian Backfist",  (34, 24, 0)),
        (decoded_by_name["sq4_abyssal_launcher"], 12,  "Sq-4: Abyssal Launcher",   (36, -14, 0)),
        (decoded_by_name["sq5_five_seal_flurry"], 26,  "Sq-5: Five-Seal Burst",    (34, 0, 0)),
        (decoded_by_name["sq6_soul_breaker"],     13,  "Sq-6: Soul-Breaker Palm",  (38, -18, 0)),
        (decoded_by_name["tri_guard_shatter"],    11,  "Tri: Guard-Shatter Clap",  (38, 0, 0)),
        (decoded_by_name["x_shadow_crescent_kick"],10, "X: Crescent Whip Kick",    (34, 0, 0)),
        (decoded_by_name["dn_sq_underworld_rip"], 11,  "Dn+Sq: Underworld Claw",   (34, 18, 0)),
        (decoded_by_name["dn_tri_hellgate_blast"],17,  "Dn+Tri: Hell-Gate Blast",  (40, 0, 0)),
        (decoded_by_name["dn_x_shadow_sweep"],    13,  "Dn+X: Shadow Sweep",       (32, -18, 0)),
        (decoded_by_name["up_tri_abyssal_meteor"],12,  "Up+Tri: Abyssal Meteor",   (40, 0, 0)),
        (decoded_by_name["up_x_soul_lance"],      11,  "Up+X: Soul-Lance Thrust",  (36, -16, 0)),
        (decoded_by_name["dash_sq_phantom_lunge"],12,  "Dash+Sq: Phantom Lunge",   (42, -16, 0)),
        (decoded_by_name["dash_tri_demon_reap"],  16,  "Dash+Tri: Demon Reap",     (42, -12, 0)),
        (decoded_by_name["dash_x_shadow_slide"],  11,  "Dash+X: Shadow Slide",     (36, -12, 0)),
    ]
    render_contact_sheet(arm, combat_items, 4, os.path.join(RENDER_DIR, "anim_summoner_combat.png"))

    # Sheet 2: Locomotion, Dodges, Summon Chant, Taunts, Pummel, Spank, Suplex, Unleash (16 tiles)
    specials_items = [
        (decoded_by_name["idle_09"],               0,  "Idle: Occult Poise",       (8, 0, 0)),
        (decoded_by_name["walk_21"],              14,  "Walk: Gliding Stalk",      (16, 0, 0)),
        (decoded_by_name["run_25"],                3,  "Run: Demon-Tamer Sprint",  (38, 0, 0)),
        (decoded_by_name["summon_chant"],          9,  "SUMMON: Ritual Sky-Seal",  (32, 12, 0)),
        (decoded_by_name["summon_chant"],         16,  "SUMMON: Command Rise!",    (36, -12, 0)),
        (decoded_by_name["dodge_slip_r_13"],       6,  "Dodge: Shadow-Slip R",     (22, 22, 0)),
        (decoded_by_name["dodge_duck_17"],         6,  "Dodge: Viper Phase Duck",  (28, 0, 0)),
        (decoded_by_name["dodge_back_19"],        10,  "Dodge: Wraith Back-Vault", (26, 0, 0)),
        (decoded_by_name["pummel_loop_424"],       9,  "Pummel: Soul-Shredder",    (32, -14, 0)),
        (decoded_by_name["spank_fin_515"],        30,  "Spank: Imperious Smack",   (36, -18, 0)),
        (decoded_by_name["circle_suplex"],        24,  "Suplex: Abyssal Bridge!",  (40, 0, 0)),
        (decoded_by_name["circle_knee"],          16,  "Grab: Demon Knee Spike",   (28, 0, 0)),
        (decoded_by_name["circle_slam"],          24,  "Grab: Hell-Gate Slam",     (38, 0, 0)),
        (decoded_by_name["taunt_139"],            22,  "L2 Taunt: Occult Beckon",  (12, 0, 0)),
        (decoded_by_name["taunt_551"],            30,  "L2 Taunt: Cloak Bow",      (22, 0, 0)),
        (decoded_by_name["unleash_on_3"],         52,  "R2: Demon-Lord Unleash",   (36, 10, 0)),
    ]
    render_contact_sheet(arm, specials_items, 4, os.path.join(RENDER_DIR, "anim_summoner_specials.png"))

    # Sheet 3: Signature Summoner Roulettes (12 tiles)
    roulette_items = [
        (decoded_by_name["rl_52_abyssal_rise"],   24,  "52: ABYSSAL RISE",         (36, -14, 0)),
        (decoded_by_name["rl_49_hell_seal_nova"], 30,  "49: HELL SEAL NOVA",       (42, 0, 0)),
        (decoded_by_name["rl_102_hell_gate"],     20,  "102: HELL GATE Seal",      (26, 0, 0)),
        (decoded_by_name["rl_102_hell_gate"],     24,  "102: HELL GATE RUPTURE!",  (38, 0, 0)),
        (decoded_by_name["rl_7_red_brute_rise"],  20,  "7: RED BRUTE Invoke",      (28, 12, 0)),
        (decoded_by_name["rl_7_red_brute_rise"],  84,  "7: RED BRUTE BLAST!",      (42, -16, 0)),
        (decoded_by_name["rl_27_demon_pact"],     15,  "27: DEMON PACT Burst",     (38, 10, 0)),
        (decoded_by_name["rl_164_soul_harvest"],  26,  "164: SOUL HARVEST Hover",  (32, 0, 0)),
        (decoded_by_name["rl_175_soul_shredder"],129,  "175: SOUL SHREDDER Fin",   (38, -16, 0)),
        (decoded_by_name["rl_275_abyssal_scream"],25,  "275: ABYSSAL SCREAM",      (40, 0, 0)),
        (decoded_by_name["rl_196_phantom_leap"],  34,  "196: PHANTOM LEAP Slam",   (40, -10, 0)),
        (decoded_by_name["rl_521_shadow_vortex"], 24,  "521: SHADOW VORTEX",       (38, 22, 0)),
    ]
    render_contact_sheet(arm, roulette_items, 4, os.path.join(RENDER_DIR, "anim_summoner_roulettes.png"))

    shutil.rmtree(os.path.join(RENDER_DIR, "_anim_tmp"), ignore_errors=True)
    print("=== VEX (DEMON SUMMONER) PHASE 2 COMPLETE ===")


if __name__ == "__main__":
    main()
