#!/usr/bin/env python3
"""
Phase 7+: All 25 Unique Godly Hand Man Roulette MOT Animations (Covering ALL 31 Roulette Moves!).
Every single pl00.dat Roulette MOT slot, frame count, SEQ slow-mo window, hit frame, and root-motion
displacement is 100% binary-verified against SLUS_215.03 (JT @ 0x0041cb00 & cPl state table 0x003bd0f4)
and pl/pl00.dat.

Anti-slop animation craft:
  - Per-segment asymmetric anime easing ('windup', 'snap', 'overshoot', 'smooth', 'linear')
  - Full-body kinetic chains: pelvis/hips (b0/b17) -> waist (b1) -> chest (b2) -> clavicles (b5/b11)
    -> arms/wrists (b7..b10, b13..b16) + reactive neck/head lead-follow (b3/b4)
  - Dynamic 2-bone Leg IK footwork (b20/b24) — steps, lunges, high knee raises, deep crouches, jumps, spins
  - Living secondary micro-motion (charge tremor on slow-mo beats, breathing settle)
  - High-acceleration chest snaps so StickmanMod's live 3-link spring-damper cape physics whips & flares!
"""

import math
from collections import defaultdict


def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def ease_val(u, mode):
    u = clamp(u, 0.0, 1.0)
    if mode == "linear":
        return u
    if mode == "windup":
        # Slow-in gathering tension right into the slow-mo apex
        return u * u * math.sqrt(u)
    if mode == "snap":
        # Explosive fast-out anime strike burst!
        inv = 1.0 - u
        return 1.0 - inv * inv * inv * inv
    if mode == "overshoot":
        # Snappy spring overshoot + recoil settle
        c1 = 1.65
        c3 = c1 + 1.0
        t = u - 1.0
        return 1.0 + c3 * t * t * t + c1 * t * t
    if mode == "hold":
        return 0.0 if u < 1.0 else 1.0
    # Default "smooth": quintic S-curve (butter-smooth start & settle)
    return u * u * u * (u * (u * 6.0 - 15.0) + 10.0)


def eval_roulette_timeline(kf_list, frames, upper_bones, make_pose_fn):
    """
    Interpolates keyframes with per-segment easing:
      (frame, pose_dict[, dy[, extra_dict[, ease_to_this_kf]]])
    `ease_to_this_kf` controls the curve arriving INTO this keyframe from the previous keyframe!
    """
    norm = []
    for item in kf_list:
        f = int(item[0])
        pose = make_pose_fn(item[1])
        dy = float(item[2]) if len(item) > 2 else 0.0
        extra = dict(item[3]) if len(item) > 3 and item[3] is not None else {}
        ease = item[4] if len(item) > 4 else "smooth"
        norm.append((f, pose, dy, extra, ease))
    norm.sort(key=lambda x: x[0])

    rot_curves = {b: [(0.0, 0.0, 0.0)] * frames for b in upper_bones}
    dy_curve = [0.0] * frames
    extra_curves = defaultdict(lambda: [None] * frames)
    extra_keys = set()
    for _, _, _, ex, _ in norm:
        extra_keys.update(ex.keys())

    for fi in range(frames):
        if fi <= norm[0][0]:
            _, p0, dy0, ex0, _ = norm[0]
            for b in upper_bones:
                rot_curves[b][fi] = p0[b]
            dy_curve[fi] = dy0
            for ek in extra_keys:
                if ek in ex0:
                    extra_curves[ek][fi] = ex0[ek]
            continue
        if fi >= norm[-1][0]:
            _, p1, dy1, ex1, _ = norm[-1]
            for b in upper_bones:
                rot_curves[b][fi] = p1[b]
            dy_curve[fi] = dy1
            for ek in extra_keys:
                if ek in ex1:
                    extra_curves[ek][fi] = ex1[ek]
            continue
        for i in range(1, len(norm)):
            f0, p0, dy0, ex0, _ = norm[i - 1]
            f1, p1, dy1, ex1, ease_mode = norm[i]
            if f0 <= fi <= f1:
                u = (fi - f0) / float(max(1, f1 - f0))
                s = ease_val(u, ease_mode)
                for b in upper_bones:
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


def build_roulette_mot(load_pl00_mot_fn, pl00_dat, base_slot, target_frames, kf_list,
                       upper_bones, make_pose_fn,
                       keep_gene_root=True, root_z_scale=1.0, root_x_scale=1.0,
                       tremor_windows=None, breath_amp=0.012):
    """
    Builds a crisp, alive, full-body GodlyHandMan Roulette MOT synced to God Hand's exact `base_slot`
    frame count & root motion, with asymmetric easing, planted/dynamic 2-bone Leg IK, and
    subtle living secondary motion (slow-mo charge tremor + organic torso breathing).
    """
    base_mot = load_pl00_mot_fn(pl00_dat, base_slot)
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

    # Root displacement (-1)
    for ch in (0, 1, 2):
        if (-1, ch) not in out or not keep_gene_root:
            out[(-1, ch)] = [0.0] * target_frames
    if keep_gene_root:
        out[(-1, 0)] = [v * root_x_scale for v in out[(-1, 0)]]
        out[(-1, 2)] = [v * root_z_scale for v in out[(-1, 2)]]

    # Clean baseline upright stance for pelvis & 2-bone Leg IK feet (overridden smoothly by keyframes!)
    out[(0, 0)] = [0.0] * target_frames
    out[(0, 1)] = [1.125] * target_frames
    out[(0, 2)] = [0.0] * target_frames
    out[(17, 3)] = [0.0] * target_frames
    out[(17, 4)] = [-0.05] * target_frames
    out[(17, 5)] = [0.0] * target_frames
    out[(20, 0)] = [-0.118] * target_frames
    out[(20, 1)] = [0.044] * target_frames
    out[(20, 2)] = [-0.055] * target_frames
    out[(20, 3)] = [0.0] * target_frames
    out[(20, 4)] = [-0.08] * target_frames
    out[(20, 5)] = [0.0] * target_frames
    out[(24, 0)] = [0.118] * target_frames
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

    rot_curves, dy_curve, extra_curves = eval_roulette_timeline(kf_list, target_frames, upper_bones, make_pose_fn)

    out[(0, 1)] = [clamp(1.125 + dy_curve[f], 0.34, 1.88) for f in range(target_frames)]

    for b in upper_bones:
        for ci, ch in enumerate((3, 4, 5)):
            out[(b, ch)] = [rot_curves[b][f][ci] for f in range(target_frames)]

    for (eb, ech), vals in extra_curves.items():
        if any(v is not None for v in vals):
            base_arr = out.get((eb, ech), [0.0] * target_frames)
            out[(eb, ech)] = [vals[f] if vals[f] is not None else base_arr[f] for f in range(target_frames)]

    # Living secondary micro-motion: subtle organic chest breath + optional high-tension tremor during slow-mo charge!
    for f in range(target_frames):
        # Smooth envelope (0 at start/end so transitions into Idle stay seamless)
        env = min(1.0, f / 6.0, (target_frames - 1 - f) / 6.0)
        if breath_amp > 0.0 and env > 0.0:
            br = math.sin(2.0 * math.pi * f / 28.0) * breath_amp * env
            out[(2, 3)][f] += br
            out[(4, 3)][f] -= br * 0.7
            out[(5, 5)][f] += br * 0.45
            out[(11, 5)][f] -= br * 0.45

        if tremor_windows:
            for (t0, t1, amp) in tremor_windows:
                if t0 <= f <= t1:
                    # High-frequency restrained-power vibration on chest, shoulders, & right fist
                    tr = math.sin(f * 2.75) * amp
                    out[(2, 4)][f] += tr
                    out[(7, 3)][f] += tr * 1.4
                    out[(7, 5)][f] -= tr * 0.8
                    out[(13, 5)][f] += tr * 0.7

    for ch in (3, 4, 5):
        if (26, ch) in out:
            out[(26, ch)] = [0.0] * target_frames

    return out


# Reusable dynamic footwork stance dictionaries (guaranteed valid 2-bone Leg IK reach <= 0.84m!)
STANCE_NEUTRAL = {
    (17, 3): 0.0, (17, 4): -0.05, (17, 5): 0.0,
    (20, 0): -0.118, (20, 1): 0.044, (20, 2): -0.055, (20, 3): 0.0, (20, 4): -0.08,
    (24, 0):  0.118, (24, 1): 0.044, (24, 2):  0.055, (24, 3): 0.0, (24, 4):  0.08,
}
STANCE_HERO_WIDE = {
    (17, 3): 0.08, (17, 4): -0.18, (17, 5): 0.0,
    (20, 0): -0.20, (20, 1): 0.044, (20, 2): -0.32, (20, 3): 0.0, (20, 4): -0.24,
    (24, 0):  0.18, (24, 1): 0.044, (24, 2):  0.30, (24, 3): 0.0, (24, 4):  0.12,
}
STANCE_HERO_DRIVE = {
    (17, 3): 0.14, (17, 4): 0.24, (17, 5): 0.0,
    (20, 0): -0.20, (20, 1): 0.044, (20, 2): -0.34, (20, 3): 0.05, (20, 4): -0.12,
    (24, 0):  0.18, (24, 1): 0.044, (24, 2):  0.34, (24, 3): 0.0,  (24, 4):  0.10,
}
STANCE_CROUCH_WIDE = {
    (17, 3): 0.18, (17, 4): 0.0, (17, 5): 0.0,
    (20, 0): -0.24, (20, 1): 0.044, (20, 2): -0.14, (20, 3): 0.0, (20, 4): -0.18,
    (24, 0):  0.24, (24, 1): 0.044, (24, 2):  0.18, (24, 3): 0.0, (24, 4):  0.18,
}
STANCE_LUNGE_R_FWD = {
    (17, 3): 0.16, (17, 4): 0.28, (17, 5): 0.0,
    (20, 0): -0.17, (20, 1): 0.044, (20, 2):  0.34, (20, 3): 0.0,  (20, 4): -0.06,
    (24, 0):  0.17, (24, 1): 0.044, (24, 2): -0.34, (24, 3): 0.08, (24, 4):  0.18,
}
STANCE_LUNGE_L_FWD = {
    (17, 3): 0.16, (17, 4): -0.28, (17, 5): 0.0,
    (20, 0): -0.17, (20, 1): 0.044, (20, 2): -0.34, (20, 3): 0.08, (20, 4): -0.18,
    (24, 0):  0.17, (24, 1): 0.044, (24, 2):  0.34, (24, 3): 0.0,  (24, 4):  0.06,
}


def author_all_25_godly_hand_man_roulette_mots(add_anim, load_pl00_mot_fn, pl00_dat, upper_bones, make_pose_fn):
    """Authors ALL 25 unique pl00.dat Roulette MOT slots (covering all 31 Roulette moves!)."""

    # Tag every Roulette MOT with flags=2 (Roulette-only one-shot: mtb3 header gets 0,
    # StickmanMod.cpp gates override strictly to cPl Roulette states 0x18..0x2a so shared
    # pl00 slots like 135/130 NEVER hijack idle/turn or non-Roulette moves!).
    _orig_add_anim = add_anim
    def add_anim(name, pl00_slot, priority, frames, flags, dense_curves, preview_frames=None):
        _orig_add_anim(name, pl00_slot, priority, frames, 2, dense_curves, preview_frames=preview_frames)

    def B(slot, frames, kfs, **kw):
        return build_roulette_mot(
            load_pl00_mot_fn, pl00_dat, slot, frames, kfs, upper_bones, make_pose_fn, **kw
        )

    # =========================================================================
    # 1. state 0x18 — MOT[52] (60f): NORMAL UPPER / NORMAL UPPER 2 (was DIVINE SMASH)
    #    SEQ[53]: spd=[15..16]x0.10 (slow-mo dip!), [17..21]x2.00, hits=[21..29], rootZ=+5.81m!
    #    Deep coiled crouch during 0.10x beat -> rocket-lunging sky-splitting right uppercut!
    # =========================================================================
    rl_52 = B(
        52, 60,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Coiled low anticipation dipping down into 0.10x slow-mo beat (f=15..16)!
            (13, {1: (0.34, -0.36, 0.06), 2: (0.36, -0.40, 0.08), 3: (-0.20, 0.20, 0.0), 4: (-0.42, 0.56, -0.06),
                  5: (0.0, -0.22, 0.18), 7: (-1.10, 0.28, 1.24), 8: (0.0, 1.38, 0.0),
                  11: (0.0, -0.18, -0.05), 13: (0.14, -0.78, -0.68), 14: (0.0, -0.92, 0.0)},
                 -0.36, STANCE_HERO_WIDE, "windup"),
            (16, {1: (0.38, -0.42, 0.08), 2: (0.40, -0.46, 0.08), 3: (-0.22, 0.24, 0.0), 4: (-0.46, 0.64, -0.08),
                  5: (0.0, -0.25, 0.20), 7: (-1.18, 0.22, 1.30), 8: (0.0, 1.48, 0.0),
                  11: (0.0, -0.22, -0.05), 13: (0.16, -0.82, -0.62), 14: (0.0, -0.98, 0.0)},
                 -0.40, STANCE_HERO_WIDE, "linear"),
            # EXPLOSIVE sky-high rising uppercut launching on f=21..29 while rocketing forward!
            (21, {1: (-0.14, 0.28, -0.10), 2: (-0.20, 0.34, -0.12), 3: (0.08, -0.18, 0.04), 4: (0.12, -0.44, 0.08),
                  5: (0.0, 0.24, -0.32), 7: (-1.52, 0.96, -0.35), 8: (0.0, 0.92, 0.0), 10: (-0.10, 0.0, 0.0),
                  11: (0.0, 0.20, -0.08), 13: (0.16, 0.45, -1.16), 14: (0.0, -0.72, 0.0)},
                 +0.16, {
                     (17, 3): -0.12, (17, 4): 0.30, (17, 5): -0.08,
                     (20, 0): -0.17, (20, 1): 0.34, (20, 2): 0.32, (20, 3): 0.25,
                     (24, 0):  0.17, (24, 1): 0.20, (24, 2): -0.30, (24, 3): 0.30,
                 }, "snap"),
            # Sustained soaring uppercut apex through hit window [21..29] (fist punched to the clouds!)
            (29, {1: (-0.20, 0.36, -0.12), 2: (-0.26, 0.40, -0.14), 3: (0.10, -0.22, 0.05), 4: (0.16, -0.52, 0.10),
                  5: (0.0, 0.28, -0.38), 7: (-1.55, 1.02, -0.52), 8: (0.0, 0.65, 0.0),
                  11: (0.0, 0.22, -0.10), 13: (0.18, 0.50, -1.18), 14: (0.0, -0.62, 0.0)},
                 +0.18, {
                     (17, 3): -0.10, (17, 4): 0.34, (17, 5): -0.08,
                     (20, 0): -0.17, (20, 1): 0.32, (20, 2): 0.34, (20, 3): 0.22,
                     (24, 0):  0.17, (24, 1): 0.18, (24, 2): -0.32, (24, 3): 0.28,
                 }, "overshoot"),
            # Cushioned hero landing absorb (f=40)
            (40, {1: (0.20, 0.14, 0.0), 2: (0.22, 0.16, 0.0), 4: (-0.34, -0.28, 0.0),
                  7: (-0.45, 0.48, 0.72), 8: (0.0, 0.85, 0.0),
                  13: (0.10, -0.20, -1.18), 14: (0.0, -0.48, 0.0)},
                 -0.22, STANCE_LUNGE_R_FWD, "smooth"),
            (59, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(13, 17, 0.025)],
    )
    add_anim("rl_52_normal_upper", 52, "P1", 60, 0, rl_52, preview_frames=[15, 23])

    # =========================================================================
    # 2. state 0x19 — MOT[49] (94f): SERIOUS HEADBUTT / SERIOUS IMPACT (was LA BOMBA)
    #    SEQ[50]: hits=[29..30], se@22,25,28, rootZ=+1.16m, pelvY dips to 0.50!
    #    Awakened Garou canon: pulls torso & shiny skull way back, slams forward with
    #    explosive full-body headbutt shockwave at f=29..30, then casually rubs bald dome!
    # =========================================================================
    rl_49 = B(
        49, 94,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Plant wide boots & pull upper body + head WAY back (coiling neck & spine!)
            (16, {1: (-0.30, 0.0, 0.0), 2: (-0.38, 0.0, 0.0), 3: (-0.22, 0.0, 0.0), 4: (-0.36, 0.0, 0.0),
                  5: (0.0, -0.18, 0.10), 7: (0.16, -0.35, 1.18), 8: (0.0, 0.65, 0.0),
                  11: (0.0, 0.18, -0.10), 13: (0.16, 0.35, -1.18), 14: (0.0, -0.65, 0.0)},
                 -0.12, STANCE_CROUCH_WIDE, "windup"),
            (23, {1: (-0.36, 0.0, 0.0), 2: (-0.44, 0.0, 0.0), 3: (-0.26, 0.0, 0.0), 4: (-0.42, 0.0, 0.0),
                  5: (0.0, -0.22, 0.12), 7: (0.18, -0.45, 1.14), 8: (0.0, 0.78, 0.0),
                  11: (0.0, 0.22, -0.12), 13: (0.18, 0.45, -1.14), 14: (0.0, -0.78, 0.0)},
                 -0.16, STANCE_CROUCH_WIDE, "linear"),
            # VIOLENT SERIOUS HEADBUTT SLAM at f=29..30! (arms swept naturally down/back behind hips!)
            (29, {1: (0.56, 0.0, 0.0), 2: (0.62, 0.0, 0.0), 3: (0.28, 0.0, 0.0), 4: (0.34, 0.0, 0.0),
                  5: (0.0, -0.22, 0.18), 7: (0.22, -0.42, 1.18), 8: (0.0, 0.32, 0.0),
                  11: (0.0, 0.22, -0.18), 13: (0.22, 0.42, -1.18), 14: (0.0, -0.32, 0.0)},
                 -0.42, {
                     (17, 3): 0.34, (17, 4): 0.0, (17, 5): 0.0,
                     (20, 0): -0.24, (20, 1): 0.044, (20, 2): -0.24, (20, 3): 0.08,
                     (24, 0):  0.24, (24, 1): 0.044, (24, 2):  0.22, (24, 3): 0.0,
                 }, "snap"),
            # Impact hold + recoil bounce
            (35, {1: (0.52, 0.0, 0.0), 2: (0.58, 0.0, 0.0), 3: (0.24, 0.0, 0.0), 4: (0.30, 0.0, 0.0),
                  7: (0.18, -0.35, 1.22), 8: (0.0, 0.36, 0.0),
                  13: (0.18, 0.35, -1.22), 14: (0.0, -0.36, 0.0)},
                 -0.38, {
                     (17, 3): 0.30, (17, 4): 0.0, (17, 5): 0.0,
                     (20, 0): -0.24, (20, 1): 0.044, (20, 2): -0.22,
                     (24, 0):  0.24, (24, 1): 0.044, (24, 2):  0.22,
                 }, "overshoot"),
            # Stands back upright & casually rubs shiny bald forehead (classic GHM deadpan aftermath!)
            (54, {1: (0.04, -0.06, 0.0), 2: (0.02, -0.04, 0.0), 4: (-0.08, 0.14, 0.08),
                  5: (0.0, 0.14, -0.12), 7: (-1.15, 0.92, -0.10), 8: (0.0, 1.88, 0.0),
                  13: (0.06, -0.14, -1.28), 14: (0.0, -0.28, 0.0)},
                 -0.02, STANCE_NEUTRAL, "smooth"),
            (66, {1: (0.03, -0.05, 0.0), 2: (0.02, -0.04, 0.0), 4: (-0.06, -0.12, -0.06),
                  5: (0.0, 0.14, -0.10), 7: (-1.12, 0.88, -0.06), 8: (0.0, 1.78, 0.0),
                  13: (0.06, -0.14, -1.28), 14: (0.0, -0.28, 0.0)},
                 0.0, STANCE_NEUTRAL, "smooth"),
            (76, {1: (0.03, -0.04, 0.0), 2: (0.02, -0.02, 0.0), 4: (-0.04, 0.06, 0.0),
                  5: (0.0, 0.12, -0.08), 7: (-1.05, 0.82, 0.04), 8: (0.0, 1.70, 0.0)},
                 0.0, STANCE_NEUTRAL, "smooth"),
            (93, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(17, 23, 0.020)],
    )
    add_anim("rl_49_serious_headbutt", 49, "P1", 94, 0, rl_49, preview_frames=[21, 29, 60])

    # =========================================================================
    # 3. state 0x1a — MOT[102] (161f): TABLE FLIP (was DRAGON KICK)
    #    SEQ[103]: spd=[19..21]x0.20 (slow-mo grip!), hits=[23..24] (EXPLOSIVE RIP!), rootZ=+2.54m!
    #    Io/Garou canon: jams both gloved hands deep into the crust during 0.20x beat -> rips
    #    earth skyward on EXACT hit frame f=23..24 -> watches sky debris -> dusts off gloves!
    # =========================================================================
    rl_102 = B(
        102, 161,
        [
            (0,   {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Slam BOTH red gloves deep into the ground right as 0.20x slow-mo begins (f=16..21)!
            (14,  {1: (0.52, 0.0, 0.0), 2: (0.56, 0.0, 0.0), 3: (-0.24, 0.0, 0.0), 4: (-0.64, 0.0, 0.0),
                   5: (0.0, 0.22, 0.14), 7: (0.14, 1.15, 0.92), 8: (0.0, 0.18, 0.0),
                   11: (0.0, -0.22, -0.14), 13: (0.14, -1.15, -0.92), 14: (0.0, -0.18, 0.0)},
                  -0.46, STANCE_CROUCH_WIDE, "snap"),
            (20,  {1: (0.56, 0.0, 0.0), 2: (0.60, 0.0, 0.0), 3: (-0.28, 0.0, 0.0), 4: (-0.70, 0.0, 0.0),
                   5: (0.0, 0.26, 0.18), 7: (0.16, 1.22, 0.96), 8: (0.0, 0.12, 0.0),
                   11: (0.0, -0.26, -0.18), 13: (0.16, -1.22, -0.96), 14: (0.0, -0.12, 0.0)},
                  -0.50, STANCE_CROUCH_WIDE, "linear"),
            # EXPLOSIVE UPWARD TABLE FLIP right on EXACT hit frame f=23..24!!
            (24,  {1: (-0.30, 0.0, 0.0), 2: (-0.38, 0.0, 0.0), 3: (-0.12, 0.0, 0.0), 4: (-0.24, 0.0, 0.0),
                   5: (0.0, 0.18, -0.40), 7: (-0.20, 0.85, -1.28), 8: (0.0, 0.10, 0.0),
                   11: (0.0, -0.18, 0.40), 13: (-0.20, -0.85, 1.28), 14: (0.0, -0.10, 0.0)},
                  +0.14, {
                      (17, 3): -0.14, (17, 4): 0.0, (17, 5): 0.0,
                      (20, 0): -0.22, (20, 1): 0.16, (20, 2): -0.12,
                      (24, 0):  0.22, (24, 1): 0.16, (24, 2):  0.14,
                  }, "snap"),
            # Follow-through skyward reach + solid landing settle
            (38,  {1: (-0.22, 0.0, 0.0), 2: (-0.28, 0.0, 0.0), 4: (-0.32, 0.0, 0.0),
                   5: (0.0, 0.15, -0.35), 7: (-0.18, 0.80, -1.18), 8: (0.0, 0.18, 0.0),
                   11: (0.0, -0.15, 0.35), 13: (-0.18, -0.80, 1.18), 14: (0.0, -0.18, 0.0)},
                  -0.06, STANCE_CROUCH_WIDE, "overshoot"),
            # Watches flipped ground/enemy soar up in the sky (arms slowly relax, head looks skyward!)
            (72,  {1: (-0.04, 0.0, 0.0), 2: (-0.06, 0.0, 0.0), 3: (-0.14, 0.0, 0.0), 4: (-0.42, 0.06, 0.0),
                   7: (0.08, 0.25, 1.16), 8: (0.0, 0.42, 0.0),
                   13: (0.08, -0.25, -1.16), 14: (0.0, -0.42, 0.0)},
                  0.0, STANCE_NEUTRAL, "smooth"),
            # Casually claps/brushes dust off both red gloves (f=102..136)
            (108, {1: (0.06, 0.0, 0.0), 2: (0.08, 0.0, 0.0), 4: (0.14, 0.0, 0.0),
                   7: (-0.30, 0.92, 0.76), 8: (0.0, 1.25, 0.0),
                   13: (-0.30, -0.92, -0.76), 14: (0.0, -1.25, 0.0)},
                  0.0, STANCE_NEUTRAL, "smooth"),
            (116, {1: (0.06, 0.0, 0.0), 2: (0.08, 0.0, 0.0), 4: (0.14, 0.0, 0.0),
                   7: (-0.25, 0.72, 0.82), 8: (0.0, 1.05, 0.0),
                   13: (-0.25, -0.72, -0.82), 14: (0.0, -1.05, 0.0)},
                  0.0, STANCE_NEUTRAL, "snap"),
            (126, {1: (0.06, 0.0, 0.0), 2: (0.08, 0.0, 0.0), 4: (0.14, 0.0, 0.0),
                   7: (-0.30, 0.92, 0.76), 8: (0.0, 1.25, 0.0),
                   13: (-0.30, -0.92, -0.76), 14: (0.0, -1.25, 0.0)},
                  0.0, STANCE_NEUTRAL, "snap"),
            (160, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(15, 21, 0.032)],
    )
    add_anim("rl_102_table_flip", 102, "P1", 161, 0, rl_102, preview_frames=[19, 24])

    # =========================================================================
    # 4. state 0x1b — MOT[388] (223f): SERIOUS SIDE HOPS (was HOME RUN GOD)
    #    SEQ[389]: hits=[137..139], se@12,14,44,96,133,135,138!
    #    Sonic-fight canon: accelerating PE-class side hops -> supersonic blur -> shockwave halt at f=137!
    # =========================================================================
    hop_kfs = [
        (0, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        (12, {1: (0.18, 0.0, 0.0), 2: (0.20, 0.0, 0.0), 4: (-0.32, 0.0, 0.0),
              7: (0.08, 0.25, 1.02), 8: (0.0, 1.15, 0.0),
              13: (0.08, -0.25, -1.02), 14: (0.0, -1.15, 0.0)},
             -0.18, STANCE_CROUCH_WIDE, "smooth"),
    ]
    # Accelerating cadence: 12f -> 9f -> 6f -> 4f supersonic blur peaking right before f=137!
    hop_frames = [22, 34, 46, 56, 65, 74, 82, 90, 96, 102, 108, 113, 118, 122, 126, 130, 134]
    for idx, hf in enumerate(hop_frames):
        sgn = -1.0 if (idx % 2 == 0) else 1.0
        amp_x = 0.28 + 0.34 * (idx / float(len(hop_frames) - 1))
        bank = 0.14 + 0.16 * (idx / float(len(hop_frames) - 1))
        lift = 0.14 if (idx % 2 == 0) else 0.06
        hop_kfs.append((
            hf,
            {
                1: (0.18, sgn * 0.10, sgn * bank),
                2: (0.20, sgn * 0.12, sgn * bank * 1.1),
                4: (-0.34, -sgn * 0.20, -sgn * bank * 1.8),
                7: (0.06, 0.28 + sgn * 0.18, 1.02), 8: (0.0, 1.25, 0.0),
                13: (0.06, -0.28 + sgn * 0.18, -1.02), 14: (0.0, -1.25, 0.0),
            },
            -0.20,
            {
                (-1, 0): sgn * amp_x,
                (17, 3): 0.18, (17, 4): sgn * 0.10, (17, 5): sgn * bank * 0.8,
                (20, 0): -0.22, (20, 1): 0.044 + (lift if sgn > 0 else 0.0), (20, 2): -0.06,
                (24, 0):  0.22, (24, 1): 0.044 + (lift if sgn < 0 else 0.0), (24, 2):  0.06,
            },
            "snap",
        ))
    # EXPLOSIVE SUPERSONIC SIDE-HOP SHOCKWAVE BLAST right on f=137..139!
    hop_kfs.extend([
        (137, {1: (0.34, 0.0, 0.0), 2: (0.38, 0.0, 0.0), 4: (-0.58, 0.0, 0.0),
               5: (0.0, -0.20, 0.05), 7: (0.12, -0.55, 0.45), 8: (0.0, 0.35, 0.0),
               11: (0.0, 0.20, -0.05), 13: (0.12, 0.55, -0.45), 14: (0.0, -0.35, 0.0)},
              -0.30, {(-1, 0): 0.0, **STANCE_CROUCH_WIDE}, "snap"),
        (152, {1: (0.28, 0.0, 0.0), 2: (0.30, 0.0, 0.0), 4: (-0.48, 0.0, 0.0),
               7: (0.12, -0.40, 0.65), 8: (0.0, 0.45, 0.0),
               13: (0.12, 0.40, -0.65), 14: (0.0, -0.45, 0.0)},
              -0.24, {(-1, 0): 0.0, **STANCE_CROUCH_WIDE}, "overshoot"),
        # Casual deadpan stand-up & shoulder roll
        (188, {1: (0.04, 0.0, 0.0), 2: (0.04, 0.0, 0.0), 4: (-0.04, 0.14, 0.04),
               5: (0.0, 0.0, -0.10), 11: (0.0, 0.0, 0.10)},
              0.0, {(-1, 0): 0.0, **STANCE_NEUTRAL}, "smooth"),
        (222, {}, 0.0, {(-1, 0): 0.0, **STANCE_NEUTRAL}, "smooth"),
    ])
    rl_388 = B(388, 223, hop_kfs, keep_gene_root=True)
    add_anim("rl_388_serious_side_hops", 388, "P1", 223, 0, rl_388, preview_frames=[126, 138])

    # =========================================================================
    # 5. state 0x1c — MOT[111] (121f): SERIOUS FLIP (was DAISY CUTTER)
    #    SEQ[112]: spd=[16..18]x0.20, [19..33]x2.00, hits=[18..37], rootZ=+7.47m!
    #    High-speed charging low two-hand ground-scoop flip dashing through enemies!
    # =========================================================================
    rl_111 = B(
        111, 121,
        [
            (0,   {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (15,  {1: (0.48, -0.18, 0.0), 2: (0.52, -0.20, 0.0), 4: (-0.75, 0.34, 0.0),
                   7: (0.18, 1.05, 0.90), 8: (0.0, 0.25, 0.0),
                   13: (0.18, -1.05, -0.90), 14: (0.0, -0.25, 0.0)},
                  -0.44, STANCE_HERO_WIDE, "windup"),
            (18,  {1: (0.50, -0.20, 0.0), 2: (0.54, -0.22, 0.0), 4: (-0.78, 0.38, 0.0),
                   7: (0.20, 1.10, 0.94), 8: (0.0, 0.20, 0.0),
                   13: (0.20, -1.10, -0.94), 14: (0.0, -0.20, 0.0)},
                  -0.46, STANCE_HERO_WIDE, "linear"),
            # Sweeping double-arm upward earth-scoop while surging forward [19..37]!
            (25,  {1: (-0.18, 0.16, 0.0), 2: (-0.24, 0.20, 0.0), 4: (0.18, -0.32, 0.0),
                   5: (0.0, 0.22, -0.36), 7: (-0.18, 0.88, -1.18), 8: (0.0, 0.15, 0.0),
                   11: (0.0, -0.22, 0.36), 13: (-0.18, -0.88, 1.18), 14: (0.0, -0.15, 0.0)},
                  +0.08, STANCE_LUNGE_L_FWD, "snap"),
            (37,  {1: (-0.22, 0.22, 0.0), 2: (-0.28, 0.24, 0.0), 4: (0.20, -0.40, 0.0),
                   5: (0.0, 0.24, -0.40), 7: (-0.20, 0.82, -1.26), 8: (0.0, 0.12, 0.0),
                   11: (0.0, -0.24, 0.40), 13: (-0.20, -0.82, 1.26), 14: (0.0, -0.12, 0.0)},
                  +0.06, STANCE_LUNGE_R_FWD, "overshoot"),
            # Braced superhero deceleration skid (f=60) -> relaxed upright
            (62,  {1: (0.24, 0.08, 0.0), 2: (0.26, 0.08, 0.0), 4: (-0.38, -0.14, 0.0),
                   7: (0.10, 0.10, 1.05), 8: (0.0, 0.55, 0.0),
                   13: (0.10, -0.10, -1.05), 14: (0.0, -0.55, 0.0)},
                  -0.22, STANCE_HERO_DRIVE, "smooth"),
            (92,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (120, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(15, 18, 0.025)],
    )
    add_anim("rl_111_serious_flip", 111, "P1", 121, 0, rl_111)

    # =========================================================================
    # 6. state 0x1d — MOT[130] (96f): SERIOUS STOMP / SERIOUS STOMP 2 (was GOD STOMP)
    #    SEQ[131]: spd=[24..25]x0.20, hits=[31..32], [45..46], [55..56], [66..67], rootZ=+2.58m!
    #    High knee-raise in 0.20x slow-mo -> 4 earth-cracking deadpan stomps synced to ALL 4 hits!
    # =========================================================================
    def stomp_raise_R(h=0.58):
        return {
            (17, 3): -0.10, (17, 4): -0.16, (17, 5): -0.08,
            (20, 0): -0.16, (20, 1): h, (20, 2): 0.34, (20, 3): 0.42, (20, 4): -0.10,
            (24, 0):  0.14, (24, 1): 0.044, (24, 2): -0.08, (24, 3): 0.0, (24, 4): 0.08,
        }
    def stomp_raise_L(h=0.50):
        return {
            (17, 3): -0.08, (17, 4): 0.16, (17, 5): 0.08,
            (20, 0): -0.14, (20, 1): 0.044, (20, 2): -0.08, (20, 3): 0.0, (20, 4): -0.08,
            (24, 0):  0.16, (24, 1): h, (24, 2): 0.32, (24, 3): 0.40, (24, 4): 0.10,
        }
    def stomp_slam_R():
        return {
            (17, 3): 0.22, (17, 4): 0.12, (17, 5): 0.04,
            (20, 0): -0.18, (20, 1): 0.044, (20, 2): 0.26, (20, 3): 0.0, (20, 4): -0.10,
            (24, 0):  0.16, (24, 1): 0.044, (24, 2): -0.22, (24, 3): 0.0, (24, 4): 0.12,
        }
    def stomp_slam_L():
        return {
            (17, 3): 0.22, (17, 4): -0.12, (17, 5): -0.04,
            (20, 0): -0.16, (20, 1): 0.044, (20, 2): -0.22, (20, 3): 0.0, (20, 4): -0.12,
            (24, 0):  0.18, (24, 1): 0.044, (24, 2): 0.26, (24, 3): 0.0, (24, 4): 0.10,
        }
    rl_130 = B(
        130, 96,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Huge high right-boot raise held right on 0.20x slow-mo apex (f=22..26)!
            (22, {1: (-0.16, -0.14, -0.10), 2: (-0.18, -0.16, -0.10), 4: (0.28, 0.24, 0.12),
                  7: (0.04, 0.10, 0.62), 8: (0.0, 0.55, 0.0),
                  13: (0.04, -0.10, -0.62), 14: (0.0, -0.55, 0.0)},
                 +0.08, stomp_raise_R(0.60), "windup"),
            (26, {1: (-0.18, -0.16, -0.12), 2: (-0.20, -0.18, -0.12), 4: (0.32, 0.28, 0.14),
                  7: (0.04, 0.08, 0.55), 8: (0.0, 0.62, 0.0),
                  13: (0.04, -0.08, -0.55), 14: (0.0, -0.62, 0.0)},
                 +0.10, stomp_raise_R(0.64), "linear"),
            # STOMP #1 (MASSIVE!) at f=31..32!
            (31, {1: (0.34, 0.14, 0.06), 2: (0.36, 0.16, 0.06), 4: (-0.48, -0.24, -0.06),
                  7: (0.14, -0.24, 1.05), 8: (0.0, 0.45, 0.0),
                  13: (0.14, 0.24, -1.05), 14: (0.0, -0.45, 0.0)},
                 -0.30, stomp_slam_R(), "snap"),
            (34, {1: (0.30, 0.12, 0.05), 2: (0.32, 0.14, 0.05), 4: (-0.44, -0.20, -0.05),
                  7: (0.12, -0.18, 1.08), 8: (0.0, 0.40, 0.0),
                  13: (0.12, 0.18, -1.08), 14: (0.0, -0.40, 0.0)},
                 -0.26, stomp_slam_R(), "overshoot"),
            # STOMP #2 (Left boot) at f=45..46!
            (40, {1: (-0.08, 0.12, 0.08), 2: (-0.10, 0.14, 0.08), 4: (0.18, -0.20, -0.08),
                  7: (0.06, 0.12, 0.78), 13: (0.06, -0.12, -0.78)},
                 +0.02, stomp_raise_L(0.48), "smooth"),
            (45, {1: (0.26, -0.10, -0.05), 2: (0.28, -0.12, -0.05), 4: (-0.36, 0.18, 0.05),
                  7: (0.12, -0.12, 1.12), 13: (0.12, 0.12, -1.12)},
                 -0.22, stomp_slam_L(), "snap"),
            # STOMP #3 (Right boot) at f=55..56!
            (50, {1: (-0.08, -0.12, -0.08), 2: (-0.10, -0.14, -0.08), 4: (0.18, 0.20, 0.08),
                  7: (0.06, 0.12, 0.76), 13: (0.06, -0.12, -0.76)},
                 +0.02, stomp_raise_R(0.50), "smooth"),
            (55, {1: (0.26, 0.10, 0.05), 2: (0.28, 0.12, 0.05), 4: (-0.36, -0.18, -0.05),
                  7: (0.12, -0.12, 1.12), 13: (0.12, 0.12, -1.12)},
                 -0.22, stomp_slam_R(), "snap"),
            # STOMP #4 (Heavy crater finisher!) at f=66..67!
            (61, {1: (-0.16, 0.14, 0.10), 2: (-0.18, 0.16, 0.10), 4: (0.28, -0.24, -0.10),
                  7: (0.04, 0.08, 0.58), 13: (0.04, -0.08, -0.58)},
                 +0.08, stomp_raise_L(0.60), "windup"),
            (66, {1: (0.38, -0.16, -0.06), 2: (0.40, -0.18, -0.06), 4: (-0.52, 0.26, 0.06),
                  7: (0.16, -0.32, 0.98), 8: (0.0, 0.45, 0.0),
                  13: (0.16, 0.32, -0.98), 14: (0.0, -0.45, 0.0)},
                 -0.34, stomp_slam_L(), "snap"),
            (74, {1: (0.32, -0.12, -0.04), 2: (0.34, -0.14, -0.04), 4: (-0.44, 0.20, 0.04)},
                 -0.26, stomp_slam_L(), "overshoot"),
            (95, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(23, 26, 0.020)],
    )
    add_anim("rl_130_serious_stomp", 130, "P1", 96, 0, rl_130, preview_frames=[25, 31, 66])

    # =========================================================================
    # 7. state 0x1e — MOT[7] (176f): SERIOUS PUNCH / DEATH PUNCH (was SHAOLIN BLAST / DOUBLE SHAOLIN)
    #    SEQ[8]: spd=[10..50]x0.50 (HUGE cinematic half-speed windup!), hits=[82..84], se@8,42,75,80,133!
    #    Boros-fight canon: Killer Move: Serious Series — SERIOUS PUNCH!
    #    Ominous slow-mo fist coil (f=10..76) -> world-splitting straight +Z punch right on f=82..84!
    # =========================================================================
    rl_7 = B(
        7, 176,
        [
            (0,   {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Steps into rock-solid wide hero stance & begins pulling right fist to ribs (f=10..50 slow-mo!)
            (18,  {1: (0.14, -0.30, 0.0), 2: (0.16, -0.34, 0.0), 3: (-0.08, 0.22, 0.0), 4: (-0.18, 0.40, 0.0),
                   5: (0.0, -0.22, 0.08), 7: (0.08, -0.26, 0.72), 8: (0.0, 1.48, 0.0),
                   11: (0.0, -0.18, -0.04), 13: (0.02, -0.68, -0.45), 14: (0.0, -0.42, 0.0)},
                  -0.16, STANCE_HERO_WIDE, "smooth"),
            (50,  {1: (0.20, -0.48, 0.02), 2: (0.24, -0.54, 0.02), 3: (-0.12, 0.34, 0.0), 4: (-0.26, 0.64, -0.02),
                   5: (0.0, -0.34, 0.14), 7: (0.10, -0.38, 0.52), 8: (0.0, 1.70, 0.0),
                   11: (0.0, -0.26, -0.06), 13: (0.02, -0.78, -0.32), 14: (0.0, -0.30, 0.0)},
                  -0.24, STANCE_HERO_WIDE, "windup"),
            # Deepest coiled tension right before release (f=75 se@75!)
            (76,  {1: (0.24, -0.56, 0.04), 2: (0.28, -0.62, 0.04), 3: (-0.14, 0.40, 0.0), 4: (-0.30, 0.76, -0.04),
                   5: (0.0, -0.38, 0.16), 7: (0.12, -0.44, 0.46), 8: (0.0, 1.78, 0.0),
                   11: (0.0, -0.30, -0.06), 13: (0.02, -0.82, -0.24), 14: (0.0, -0.24, 0.0)},
                  -0.28, STANCE_HERO_WIDE, "windup"),
            # KILLER MOVE: SERIOUS PUNCH!! Blasts dead straight +Z right on EXACT hit frame f=82..84!
            (82,  {1: (0.24, 0.34, -0.04), 2: (0.28, 0.38, -0.04), 3: (-0.14, -0.24, 0.0), 4: (-0.30, -0.48, 0.04),
                   5: (0.0, 0.28, 0.0), 7: (0.00, 0.58, 0.00), 8: (0.0, 0.00, 0.0),
                   11: (0.0, 0.24, -0.08), 13: (0.16, 0.48, -1.04), 14: (0.0, -0.58, 0.0)},
                  -0.22, STANCE_HERO_DRIVE, "snap"),
            # Iconic anime 24-frame wind-parting impact hold (f=82..106) while 1500-dmg blast erupts!
            (106, {1: (0.22, 0.36, -0.04), 2: (0.26, 0.40, -0.04), 3: (-0.12, -0.26, 0.0), 4: (-0.28, -0.50, 0.04),
                   5: (0.0, 0.28, 0.0), 7: (0.00, 0.56, 0.00), 8: (0.0, 0.00, 0.0),
                   11: (0.0, 0.24, -0.08), 13: (0.16, 0.48, -1.06), 14: (0.0, -0.56, 0.0)},
                  -0.20, STANCE_HERO_DRIVE, "overshoot"),
            # Calm exhale & slow fist lowering (f=133 se@133!)
            (136, {1: (0.06, 0.12, 0.0), 2: (0.06, 0.12, 0.0), 4: (-0.10, -0.22, 0.0),
                   7: (0.08, 0.28, 1.05), 8: (0.0, 0.42, 0.0),
                   13: (0.06, -0.10, -1.24), 14: (0.0, -0.32, 0.0)},
                  -0.04, STANCE_NEUTRAL, "smooth"),
            (175, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(38, 76, 0.022)],
    )
    add_anim("rl_7_serious_punch", 7, "P1", 176, 0, rl_7, preview_frames=[70, 84])

    # =========================================================================
    # 8. state 0x1f — MOT[539] (273f): ROCK FLICK (was WILD PITCH)
    #    SEQ[540]: hits=[181..182], se@9,75,124,135,177,178,227, rootZ=[-0.82,+1.97]!
    #    Boros-ship Geryuganshoop canon: crouches to pick up pebble (f=20..65) -> inspects it
    #    deadpan (f=75..122) -> casual sidearm coil (f=135..174) -> relativistic ROCK FLICK on f=181!
    # =========================================================================
    rl_539 = B(
        539, 273,
        [
            (0,   {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Looks down casually at a pebble on the ground (f=14)
            (14,  {1: (0.14, 0.0, 0.0), 2: (0.16, 0.0, 0.0), 4: (0.42, -0.10, 0.0)}, -0.04, STANCE_NEUTRAL, "smooth"),
            # Crouches cleanly to pick up pebble with right red glove (f=36..60)
            (38,  {1: (0.48, 0.14, 0.0), 2: (0.50, 0.14, 0.0), 4: (0.22, -0.16, 0.0),
                   7: (0.12, 1.15, 0.98), 8: (0.0, 0.28, 0.0),
                   13: (0.10, -0.35, -1.16), 14: (0.0, -0.68, 0.0)},
                  -0.46, STANCE_CROUCH_WIDE, "smooth"),
            (58,  {1: (0.46, 0.16, 0.0), 2: (0.48, 0.16, 0.0), 4: (0.20, -0.18, 0.0),
                   7: (0.10, 1.12, 0.94), 8: (0.0, 0.42, 0.0),
                   13: (0.10, -0.35, -1.16), 14: (0.0, -0.68, 0.0)},
                  -0.44, STANCE_CROUCH_WIDE, "smooth"),
            # Stands upright holding pebble cleanly at chest/chin level deadpan ("Hmm, a pebble." f=76..118 se@75!)
            (78,  {1: (0.02, -0.06, 0.0), 2: (0.02, -0.06, 0.0), 4: (0.14, 0.14, 0.08),
                   5: (0.0, 0.14, 0.04), 7: (-0.18, 0.88, 0.84), 8: (0.0, 1.24, 0.0),
                   13: (0.06, -0.14, -1.28), 14: (0.0, -0.28, 0.0)},
                  0.0, STANCE_NEUTRAL, "smooth"),
            (102, {1: (0.02, -0.08, 0.0), 2: (0.02, -0.08, 0.0), 4: (0.12, 0.18, -0.08),
                   5: (0.0, 0.14, 0.04), 7: (-0.22, 0.94, 0.80), 8: (0.0, 1.18, 0.0),
                   13: (0.06, -0.14, -1.28), 14: (0.0, -0.28, 0.0)},
                  0.0, STANCE_NEUTRAL, "smooth"),
            (122, {1: (0.04, -0.14, 0.0), 2: (0.04, -0.16, 0.0), 4: (0.04, 0.26, 0.0),
                   7: (-0.12, 0.72, 0.86), 8: (0.0, 1.12, 0.0)},
                  -0.04, STANCE_NEUTRAL, "smooth"),
            # Casual pebble-flick coil (f=138..174, se@124,135 — steps back casually, left hand relaxed!)
            (142, {1: (0.08, -0.40, 0.04), 2: (0.10, -0.44, 0.06), 3: (-0.04, 0.28, 0.0), 4: (-0.10, 0.54, -0.06),
                   5: (0.0, -0.28, -0.10), 7: (-0.26, -0.48, -0.12), 8: (0.0, 1.38, 0.0),
                   11: (0.0, -0.16, -0.04), 13: (0.06, -0.35, -1.16), 14: (0.0, -0.38, 0.0)},
                  -0.12, {
                      (17, 3): 0.06, (17, 4): -0.28, (17, 5): 0.04,
                      (20, 0): -0.20, (20, 1): 0.044, (20, 2): -0.28,
                      (24, 0):  0.18, (24, 1): 0.22,  (24, 2):  0.22, (24, 3): 0.20,
                  }, "windup"),
            (174, {1: (0.10, -0.48, 0.06), 2: (0.12, -0.52, 0.08), 3: (-0.06, 0.34, 0.0), 4: (-0.12, 0.64, -0.08),
                   5: (0.0, -0.32, -0.14), 7: (-0.30, -0.54, -0.18), 8: (0.0, 1.48, 0.0),
                   11: (0.0, -0.18, -0.04), 13: (0.06, -0.38, -1.16), 14: (0.0, -0.35, 0.0)},
                  -0.14, STANCE_HERO_WIDE, "windup"),
            # EXPLOSIVE CASUAL SIDEARM ROCK FLICK right on EXACT hit frame f=181..182 (distinct flicked wrist + relaxed L arm!)
            (181, {1: (0.16, 0.36, -0.04), 2: (0.18, 0.40, -0.06), 3: (-0.08, -0.24, 0.0), 4: (-0.20, -0.48, 0.06),
                   5: (0.0, 0.28, -0.06), 7: (-0.08, 0.68, -0.10), 8: (0.0, 0.04, 0.0), 10: (0.34, -0.28, -0.18),
                   11: (0.0, 0.14, -0.06), 13: (0.08, 0.18, -1.24), 14: (0.0, -0.36, 0.0)},
                  -0.14, STANCE_HERO_DRIVE, "snap"),
            # Follow-through arm drop across hip while watching pebble vaporize target (f=192..234 se@227!)
            (196, {1: (0.24, 0.46, -0.04), 2: (0.26, 0.50, -0.06), 4: (-0.36, -0.88, 0.06),
                   5: (0.0, 0.30, 0.10), 7: (0.14, 0.78, 0.52), 8: (0.0, 0.22, 0.0),
                   13: (0.14, 0.40, -1.16), 14: (0.0, -0.45, 0.0)},
                  -0.16, STANCE_HERO_DRIVE, "overshoot"),
            # Stands upright casually peering downrange, brushes glove clean
            (230, {1: (0.02, 0.08, 0.0), 2: (0.02, 0.08, 0.0), 4: (-0.08, -0.14, 0.0),
                   7: (0.06, 0.22, 1.18), 8: (0.0, 0.42, 0.0)},
                  0.0, STANCE_NEUTRAL, "smooth"),
            (252, {1: (0.04, 0.0, 0.0), 2: (0.04, 0.0, 0.0), 4: (0.04, 0.0, 0.0),
                   7: (-0.25, 0.85, 0.80), 8: (0.0, 1.15, 0.0),
                   13: (-0.25, -0.85, -0.80), 14: (0.0, -1.15, 0.0)},
                  0.0, STANCE_NEUTRAL, "smooth"),
            (272, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(164, 175, 0.018)],
    )
    add_anim("rl_539_rock_flick", 539, "P1", 273, 0, rl_539, preview_frames=[50, 92, 181])

    # =========================================================================
    # 9. state 0x20 — MOT[133] (54f): CASUAL SLAP (was BALL BUSTER)
    #    SEQ[134]: spd=[8..10]x0.10 (slow-mo cock!), hits=[13..14], se@8,10!
    #    Mosquito-Girl / Snek canon: bored upright posture -> slow-mo backhand cock across chest
    #    (f=8..10) -> lightning-fast casual deadpan slap right on f=13..14!
    # =========================================================================
    rl_133 = B(
        133, 54,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Casually cocks right hand across left chest during 0.10x slow-mo beat (f=7..10)!
            # Left arm hangs completely lazily at his side!
            (7,  {1: (0.04, 0.34, 0.02), 2: (0.06, 0.40, 0.02), 3: (-0.02, -0.24, 0.0), 4: (-0.04, -0.48, 0.04),
                  5: (0.0, 0.24, 0.04), 7: (-0.18, 1.12, 0.36), 8: (0.0, 1.42, 0.0), 10: (0.0, 0.35, 0.0),
                  13: (0.06, -0.14, -1.28), 14: (0.0, -0.26, 0.0)},
                 -0.04, STANCE_LUNGE_R_FWD, "windup"),
            (10, {1: (0.04, 0.38, 0.02), 2: (0.06, 0.44, 0.02), 3: (-0.02, -0.26, 0.0), 4: (-0.04, -0.54, 0.04),
                  5: (0.0, 0.26, 0.04), 7: (-0.20, 1.18, 0.34), 8: (0.0, 1.50, 0.0), 10: (0.0, 0.40, 0.0),
                  13: (0.06, -0.14, -1.28), 14: (0.0, -0.26, 0.0)},
                 -0.05, STANCE_LUNGE_R_FWD, "linear"),
            # WHIPPING CASUAL BACKHAND SLAP right across +Z on EXACT hit frame f=13..14!
            (13, {1: (0.08, -0.32, -0.04), 2: (0.10, -0.38, -0.04), 3: (-0.04, 0.22, 0.0), 4: (-0.08, 0.48, -0.04),
                  5: (0.0, -0.22, 0.0), 7: (0.02, 0.46, 0.14), 8: (0.0, 0.04, 0.0), 10: (0.0, -0.32, 0.12),
                  13: (0.08, -0.22, -1.24), 14: (0.0, -0.30, 0.0)},
                 -0.06, STANCE_HERO_WIDE, "snap"),
            # Crisp 3f slap follow-through whip wide out to the right!
            (17, {1: (0.06, -0.44, -0.04), 2: (0.08, -0.48, -0.04), 3: (-0.04, 0.30, 0.0), 4: (-0.06, 0.62, -0.04),
                  5: (0.0, -0.28, -0.04), 7: (0.04, -0.12, 0.18), 8: (0.0, 0.06, 0.0), 10: (0.0, -0.38, 0.14),
                  13: (0.08, -0.24, -1.26), 14: (0.0, -0.28, 0.0)},
                 -0.04, STANCE_HERO_WIDE, "overshoot"),
            (28, {1: (0.04, -0.34, 0.0), 2: (0.06, -0.36, 0.0), 4: (-0.06, 0.66, 0.0),
                  7: (0.06, -0.05, 0.42), 8: (0.0, 0.18, 0.0),
                  13: (0.06, -0.16, -1.28), 14: (0.0, -0.28, 0.0)},
                 -0.02, STANCE_NEUTRAL, "smooth"),
            (53, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_133_casual_slap", 133, "P1", 54, 0, rl_133, preview_frames=[9, 13, 17])

    # =========================================================================
    # 10. state 0x21 — MOT[175] (241f): CONSECUTIVE PUNCH (was 100 FISTS)
    #     SEQ[176]: EXACT 21 hits=[15,22,26,30,34,38,42,47,51,55,59,64,69,74,79,84,89,95,99,104,109]
    #               spd=[121..124]x0.20 (finisher slow-mo!), FINISHER hits=[129..131]!!
    #     Every single punch lands on its EXACT SEQ[176] hit frame, ending in a monstrous
    #     straight finisher right on f=129..131 (fixed from old 60f-late f=190 bug!)!
    # =========================================================================
    cnp_hits = [15, 22, 26, 30, 34, 38, 42, 47, 51, 55, 59, 64, 69, 74, 79, 84, 89, 95, 99, 104, 109]
    elevs = [-0.22, 0.06, 0.20, -0.14, 0.14, -0.24, 0.00, 0.18, -0.10]
    cnp_kfs = [
        (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
        (10, {1: (0.16, 0.0, 0.0), 2: (0.18, 0.0, 0.0), 4: (-0.28, 0.0, 0.0),
              7: (0.08, -0.12, 0.92), 8: (0.0, 1.65, 0.0),
              13: (0.08, 0.12, -0.92), 14: (0.0, -1.65, 0.0)},
             -0.16, STANCE_HERO_WIDE, "snap"),
    ]
    for pi, pf in enumerate(cnp_hits):
        el = elevs[pi % len(elevs)]
        if pi % 2 == 0:  # Left punch dead straight +Z
            cnp_kfs.append((
                pf,
                {
                    1: (0.16, -0.24, -0.03), 2: (0.18, -0.28, -0.04), 4: (-0.28, 0.50, 0.04),
                    5: (0.0, -0.16, 0.06), 7: (0.08, -0.22, 1.04), 8: (0.0, 1.72, 0.0),
                    11: (0.0, -0.24, el * 0.35), 13: (el * 0.4, -0.84, el), 14: (0.0, -0.02, 0.0),
                },
                -0.16, STANCE_HERO_WIDE, "snap",
            ))
        else:  # Right punch dead straight +Z
            cnp_kfs.append((
                pf,
                {
                    1: (0.16, 0.24, 0.03), 2: (0.18, 0.28, 0.04), 4: (-0.28, -0.50, -0.04),
                    5: (0.0, 0.24, -el * 0.35), 7: (el * 0.4, 0.84, -el), 8: (0.0, 0.02, 0.0),
                    11: (0.0, 0.16, -0.06), 13: (0.08, 0.22, -1.04), 14: (0.0, -1.72, 0.0),
                },
                -0.16, STANCE_HERO_DRIVE, "snap",
            ))
    # Dramatic 0.20x slow-mo coil at f=119..124 -> EXPLOSIVE SERIOUS FINISHER on EXACT f=129..131!
    cnp_kfs.extend([
        (119, {1: (0.20, -0.48, 0.03), 2: (0.24, -0.54, 0.03), 3: (-0.12, 0.34, 0.0), 4: (-0.28, 0.64, -0.03),
               5: (0.0, -0.34, 0.14), 7: (0.10, -0.38, 0.52), 8: (0.0, 1.72, 0.0),
               11: (0.0, -0.26, -0.06), 13: (0.02, -0.78, -0.32), 14: (0.0, -0.32, 0.0)},
              -0.24, STANCE_HERO_WIDE, "windup"),
        (124, {1: (0.22, -0.54, 0.04), 2: (0.26, -0.60, 0.04), 3: (-0.14, 0.38, 0.0), 4: (-0.30, 0.72, -0.04),
               5: (0.0, -0.36, 0.16), 7: (0.12, -0.42, 0.48), 8: (0.0, 1.78, 0.0),
               11: (0.0, -0.28, -0.06), 13: (0.02, -0.82, -0.26), 14: (0.0, -0.26, 0.0)},
              -0.26, STANCE_HERO_WIDE, "linear"),
        # DECISIVE FINISHER PUNCH RIGHT ON f=129..131!!
        (129, {1: (0.24, 0.34, -0.04), 2: (0.28, 0.38, -0.04), 3: (-0.14, -0.24, 0.0), 4: (-0.30, -0.48, 0.04),
               5: (0.0, 0.28, 0.0), 7: (0.00, 0.58, 0.00), 8: (0.0, 0.00, 0.0),
               11: (0.0, 0.24, -0.08), 13: (0.16, 0.48, -1.04), 14: (0.0, -0.58, 0.0)},
              -0.22, STANCE_HERO_DRIVE, "snap"),
        (158, {1: (0.22, 0.36, -0.04), 2: (0.26, 0.40, -0.04), 4: (-0.36, -0.72, 0.04),
               5: (0.0, 0.28, 0.0), 7: (0.00, 0.56, 0.00), 8: (0.0, 0.00, 0.0),
               13: (0.16, 0.48, -1.06), 14: (0.0, -0.56, 0.0)},
              -0.20, STANCE_HERO_DRIVE, "overshoot"),
        # Casually shakes out his right glove (f=182..214) before relaxing!
        (186, {1: (0.04, 0.08, 0.0), 2: (0.04, 0.08, 0.0), 4: (-0.06, -0.14, 0.0),
               7: (0.10, 0.32, 0.96), 8: (0.0, 0.92, 0.0), 10: (0.0, 0.0, 0.28)},
              -0.02, STANCE_NEUTRAL, "smooth"),
        (194, {1: (0.04, 0.08, 0.0), 2: (0.04, 0.08, 0.0), 4: (-0.06, -0.14, 0.0),
               7: (0.10, 0.32, 1.06), 8: (0.0, 0.72, 0.0), 10: (0.0, 0.0, -0.28)},
              0.0, STANCE_NEUTRAL, "snap"),
        (202, {1: (0.04, 0.08, 0.0), 2: (0.04, 0.08, 0.0), 4: (-0.06, -0.14, 0.0),
               7: (0.10, 0.32, 0.96), 8: (0.0, 0.92, 0.0), 10: (0.0, 0.0, 0.24)},
              0.0, STANCE_NEUTRAL, "snap"),
        (240, {}, 0.0, STANCE_NEUTRAL, "smooth"),
    ])
    rl_175 = B(175, 241, cnp_kfs, keep_gene_root=True, tremor_windows=[(119, 125, 0.028)], breath_amp=0.008)
    add_anim("rl_175_consecutive_punch", 175, "P1", 241, 0, rl_175, preview_frames=[55, 129])

    # =========================================================================
    # 11. state 0x22 — MOT[296] (71f): AIR PRESSURE (was HEAD SLICER)
    #     SEQ[297]: spd=[15..18]x0.10, hits=[25..26], se@21,23,24, rootZ=+1.07m!
    #     Genos-spar canyon-splitter canon: coiled wind-up -> razor-sharp shockwave punch stop!
    # =========================================================================
    rl_296 = B(
        296, 71,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (15, {1: (0.16, -0.46, 0.04), 2: (0.18, -0.52, 0.04), 3: (-0.08, 0.32, 0.0), 4: (-0.22, 0.62, -0.04),
                  5: (0.0, -0.32, 0.12), 7: (0.10, -0.36, 0.56), 8: (0.0, 1.66, 0.0),
                  11: (0.0, -0.24, -0.05), 13: (0.02, -0.78, -0.34), 14: (0.0, -0.36, 0.0)},
                 -0.18, STANCE_HERO_WIDE, "windup"),
            (18, {1: (0.18, -0.50, 0.04), 2: (0.20, -0.56, 0.04), 3: (-0.10, 0.36, 0.0), 4: (-0.24, 0.68, -0.04),
                  5: (0.0, -0.35, 0.14), 7: (0.10, -0.40, 0.52), 8: (0.0, 1.72, 0.0),
                  11: (0.0, -0.26, -0.05), 13: (0.02, -0.82, -0.30), 14: (0.0, -0.32, 0.0)},
                 -0.20, STANCE_HERO_WIDE, "linear"),
            # Razor-clean straight air-pressure punch snapping dead stop on f=25..26!
            (25, {1: (0.20, 0.34, -0.03), 2: (0.24, 0.38, -0.04), 3: (-0.12, -0.24, 0.0), 4: (-0.26, -0.48, 0.04),
                  5: (0.0, 0.28, 0.0), 7: (0.00, 0.58, 0.00), 8: (0.0, 0.00, 0.0),
                  11: (0.0, 0.22, -0.08), 13: (0.14, 0.44, -1.08), 14: (0.0, -0.54, 0.0)},
                 -0.18, STANCE_HERO_DRIVE, "snap"),
            (40, {1: (0.18, 0.34, -0.03), 2: (0.22, 0.38, -0.03), 4: (-0.30, -0.68, 0.03),
                  5: (0.0, 0.28, 0.0), 7: (0.00, 0.58, 0.00), 8: (0.0, 0.00, 0.0),
                  13: (0.14, 0.44, -1.10), 14: (0.0, -0.50, 0.0)},
                 -0.16, STANCE_HERO_DRIVE, "overshoot"),
            (70, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(15, 19, 0.024)],
    )
    add_anim("rl_296_air_pressure", 296, "P1", 71, 0, rl_296)

    # =========================================================================
    # 12. state 0x23 — MOT[275] (104f): SERIOUS SNEEZE / SERIOUS SNEEZE 2 (was SHOCKWAVE)
    #     SEQ[276]: spd=[10..14]x0.20 (MASSIVE INHALE SLOW-MO!), [15..25]x1.50,
    #               hits=[25..27] (SHOCKWAVE BLAST!), se@20,22,50,58,62,93, rootZ=+1.31m!
    #     Jupiter-clearing canon: nose tickle -> giant skyward inhale on 0.20x slow-mo (f=10..14)
    #     -> explosive violent sneeze right on f=25..27 -> recoil -> casual deadpan nose wipe!
    # =========================================================================
    rl_275 = B(
        275, 104,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # HUGE tight-chest sneeze inhale right on 0.20x slow-mo (f=10..15): arms tucked tight against ribs, head tilted skyward!
            (9,  {1: (-0.22, 0.0, 0.0), 2: (-0.28, 0.0, 0.0), 3: (-0.24, 0.0, 0.0), 4: (-0.46, 0.0, 0.0),
                  5: (0.0, 0.06, -0.06), 7: (0.14, 0.16, 1.24), 8: (0.0, 1.05, 0.0),
                  11: (0.0, -0.06, 0.06), 13: (0.14, -0.16, -1.24), 14: (0.0, -1.05, 0.0)},
                 +0.02, STANCE_CROUCH_WIDE, "windup"),
            (15, {1: (-0.28, 0.0, 0.0), 2: (-0.34, 0.0, 0.0), 3: (-0.30, 0.0, 0.0), 4: (-0.56, 0.0, 0.0),
                  5: (0.0, 0.08, -0.08), 7: (0.16, 0.18, 1.22), 8: (0.0, 1.15, 0.0),
                  11: (0.0, -0.08, 0.08), 13: (0.16, -0.18, -1.22), 14: (0.0, -1.15, 0.0)},
                 +0.04, STANCE_CROUCH_WIDE, "linear"),
            # EXPLOSIVE JUPITER-CLEARING SERIOUS SNEEZE RIGHT ON EXACT HIT FRAME f=25..27!! (arms flung down/back cleanly!)
            (25, {1: (0.50, 0.0, 0.0), 2: (0.58, 0.0, 0.0), 3: (0.28, 0.0, 0.0), 4: (0.42, 0.0, 0.0),
                  5: (0.0, -0.22, 0.18), 7: (0.22, -0.44, 1.16), 8: (0.0, 0.28, 0.0),
                  11: (0.0, 0.22, -0.18), 13: (0.22, 0.44, -1.16), 14: (0.0, -0.28, 0.0)},
                 -0.36, {
                     (17, 3): 0.30, (17, 4): 0.0, (17, 5): 0.0,
                     (20, 0): -0.22, (20, 1): 0.044, (20, 2): -0.22,
                     (24, 0):  0.22, (24, 1): 0.044, (24, 2):  0.24,
                 }, "snap"),
            # Shockwave blast peak hold (f=25..33) -> blown-back recoil stagger (f=44)
            (33, {1: (0.46, 0.0, 0.0), 2: (0.52, 0.0, 0.0), 3: (0.24, 0.0, 0.0), 4: (0.36, 0.0, 0.0),
                  7: (0.18, -0.36, 1.20), 8: (0.0, 0.34, 0.0),
                  13: (0.18, 0.36, -1.20), 14: (0.0, -0.34, 0.0)},
                 -0.32, STANCE_CROUCH_WIDE, "overshoot"),
            (46, {1: (-0.10, 0.0, 0.0), 2: (-0.12, 0.0, 0.0), 4: (0.14, 0.0, 0.0),
                  7: (0.06, 0.18, 1.18), 8: (0.0, 0.42, 0.0),
                  13: (0.06, -0.18, -1.18), 14: (0.0, -0.42, 0.0)},
                 -0.06, STANCE_NEUTRAL, "smooth"),
            # Iconic deadpan GodlyHandMan aftermath: wipes NOSE cleanly (glove positioned right across nose, not forehead!)
            (62, {1: (0.02, -0.06, 0.0), 2: (0.02, -0.06, 0.0), 4: (0.08, 0.14, 0.06),
                  5: (0.0, 0.14, 0.04), 7: (-0.36, 0.88, 0.78), 8: (0.0, 1.68, 0.0),
                  13: (0.06, -0.14, -1.28), 14: (0.0, -0.28, 0.0)},
                 0.0, STANCE_NEUTRAL, "smooth"),
            (72, {1: (0.02, -0.06, 0.0), 2: (0.02, -0.06, 0.0), 4: (0.08, -0.06, -0.06),
                  5: (0.0, 0.12, 0.06), 7: (-0.30, 0.74, 0.84), 8: (0.0, 1.54, 0.0),
                  13: (0.06, -0.14, -1.28), 14: (0.0, -0.28, 0.0)},
                 0.0, STANCE_NEUTRAL, "snap"),
            (82, {1: (0.02, -0.04, 0.0), 2: (0.02, -0.04, 0.0), 4: (0.02, 0.04, 0.0),
                  7: (-0.10, 0.45, 1.02), 8: (0.0, 0.85, 0.0)},
                 0.0, STANCE_NEUTRAL, "smooth"),
            (103, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(10, 15, 0.026)],
    )
    add_anim("rl_275_serious_sneeze", 275, "P1", 104, 0, rl_275, preview_frames=[13, 25, 66])

    # =========================================================================
    # 13. state 0x24 sub 0 — MOT[196] (52f): MOON JUMP (was CRESCENT KICK)
    #     SEQ[197]: hits=[8..9], [15..16], [22..23], [34..35], rootZ=+5.98m, pelvY=[0.90..1.43]!
    #     Boros-fight Moon Jump: deep launch crouch -> soaring super-leap smashing through air ->
    #     crater-making meteor landing slam right on f=34..35!
    # =========================================================================
    rl_196 = B(
        196, 52,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (5,  {1: (0.42, 0.0, 0.0), 2: (0.46, 0.0, 0.0), 4: (-0.58, 0.0, 0.0),
                  7: (0.18, -0.35, 1.05), 8: (0.0, 0.68, 0.0),
                  13: (0.18, 0.35, -1.05), 14: (0.0, -0.68, 0.0)},
                 -0.38, STANCE_CROUCH_WIDE, "windup"),
            # Launch burst! Hit 1 [8..9]: soaring Superman-style right fist thrust skyward!
            (9,  {1: (0.14, 0.24, 0.0), 2: (0.18, 0.28, 0.0), 4: (-0.28, -0.44, 0.0),
                  5: (0.0, 0.22, -0.26), 7: (-1.38, 0.92, -0.32), 8: (0.0, 0.22, 0.0),
                  13: (0.14, 0.38, -1.16), 14: (0.0, -0.58, 0.0)},
                 +0.44, {
                     (17, 3): 0.24, (17, 4): 0.16, (17, 5): 0.0,
                     (20, 0): -0.16, (20, 1): 0.72, (20, 2): 0.24, (20, 3): 0.35,
                     (24, 0):  0.16, (24, 1): 0.56, (24, 2): -0.28, (24, 3): 0.45,
                 }, "snap"),
            # Mid-air surge! Hit 2 [15..16] (Left drive) -> Hit 3 [22..23] (Both fists cocked overhead!)
            (16, {1: (0.22, -0.24, 0.0), 2: (0.26, -0.28, 0.0), 4: (-0.36, 0.46, 0.0),
                  7: (0.14, -0.38, 1.12), 8: (0.0, 0.65, 0.0),
                  11: (0.0, -0.24, 0.24), 13: (-1.25, -0.88, 0.25), 14: (0.0, -0.22, 0.0)},
                 +0.52, {
                     (17, 3): 0.28, (17, 4): -0.16, (17, 5): 0.0,
                     (20, 0): -0.16, (20, 1): 0.68, (20, 2): -0.28, (20, 3): 0.42,
                     (24, 0):  0.16, (24, 1): 0.80, (24, 2): 0.26, (24, 3): 0.35,
                 }, "snap"),
            (23, {1: (-0.12, 0.0, 0.0), 2: (-0.16, 0.0, 0.0), 4: (0.24, 0.0, 0.0),
                  5: (0.0, 0.12, -0.34), 7: (-0.18, 0.85, -1.24), 8: (0.0, 0.28, 0.0),
                  11: (0.0, -0.12, 0.34), 13: (-0.18, -0.85, 1.24), 14: (0.0, -0.28, 0.0)},
                 +0.48, {
                     (17, 3): 0.22, (17, 4): 0.0, (17, 5): 0.0,
                     (20, 0): -0.18, (20, 1): 0.72, (20, 2): 0.12, (20, 3): 0.30,
                     (24, 0):  0.18, (24, 1): 0.72, (24, 2): -0.16, (24, 3): 0.30,
                 }, "snap"),
            # METEOR CRATER LANDING SLAM right on f=34..35!! (Hero 3-point fist-into-ground impact!)
            (34, {1: (0.52, 0.18, 0.0), 2: (0.56, 0.22, 0.0), 4: (-0.68, -0.34, 0.0),
                  5: (0.0, 0.26, 0.18), 7: (0.16, 1.08, 0.92), 8: (0.0, 0.10, 0.0),
                  11: (0.0, 0.20, -0.10), 13: (0.20, 0.62, -1.04), 14: (0.0, -0.35, 0.0)},
                 -0.46, STANCE_CROUCH_WIDE, "snap"),
            (40, {1: (0.48, 0.16, 0.0), 2: (0.50, 0.18, 0.0), 4: (-0.62, -0.28, 0.0),
                  7: (0.14, 1.04, 0.94), 8: (0.0, 0.14, 0.0),
                  13: (0.18, 0.56, -1.08), 14: (0.0, -0.38, 0.0)},
                 -0.42, STANCE_CROUCH_WIDE, "overshoot"),
            (51, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_196_moon_jump", 196, "P1", 52, 0, rl_196, preview_frames=[16, 34])

    # =========================================================================
    # 14. state 0x24 sub 1 — MOT[507] (121f): HERO SLAP (was KUNG FU SAMBA)
    #     SEQ[508]: hits=[23..24], [44..45], [50..51], [67..69],
    #               spd=[17..18]x0.10, [40..41]x0.10, [60..61]x0.10!
    #     4-beat rhythmic casual deadpan GodlyHandMan slap combo synced to all 3 slow-mo beats!
    # =========================================================================
    rl_507 = B(
        507, 121,
        [
            (0,   {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Beat 1 slow-mo windup [17..18] -> Right Forehand Slap [23..24]
            (17,  {1: (0.08, -0.36, 0.0), 2: (0.10, -0.42, 0.0), 4: (-0.14, 0.70, 0.0),
                   7: (0.04, -0.32, 0.28), 8: (0.0, 0.85, 0.0)}, -0.08, STANCE_HERO_WIDE, "windup"),
            (23,  {1: (0.12, 0.36, 0.0), 2: (0.14, 0.42, 0.0), 4: (-0.20, -0.72, 0.0),
                   5: (0.0, 0.24, 0.0), 7: (0.02, 0.96, 0.08), 8: (0.0, 0.14, 0.0)}, -0.10, STANCE_HERO_DRIVE, "snap"),
            # Beat 2 slow-mo windup [40..41] -> Left Backhand [44..45] -> Right Snap [50..51]
            (40,  {1: (0.08, -0.34, 0.0), 2: (0.10, -0.40, 0.0), 4: (-0.14, 0.68, 0.0),
                   13: (-0.16, -1.10, -0.36), 14: (0.0, -1.35, 0.0)}, -0.08, STANCE_LUNGE_L_FWD, "windup"),
            (44,  {1: (0.10, 0.32, 0.0), 2: (0.12, 0.38, 0.0), 4: (-0.18, -0.64, 0.0),
                   11: (0.0, 0.20, 0.0), 13: (0.02, -0.35, -0.14), 14: (0.0, -0.05, 0.0)}, -0.10, STANCE_HERO_DRIVE, "snap"),
            (50,  {1: (0.10, -0.32, 0.0), 2: (0.12, -0.38, 0.0), 4: (-0.18, 0.64, 0.0),
                   5: (0.0, -0.20, 0.0), 7: (0.02, 0.38, 0.14), 8: (0.0, 0.05, 0.0)}, -0.10, STANCE_HERO_WIDE, "snap"),
            # Beat 3 big slow-mo windup [60..61] -> Massive Sweeping Right Hero Slap [67..69]!
            (60,  {1: (0.14, -0.52, 0.04), 2: (0.16, -0.58, 0.04), 4: (-0.22, 0.98, -0.04),
                   5: (0.0, -0.32, 0.06), 7: (0.02, -0.52, 0.18), 8: (0.0, 0.42, 0.0),
                   13: (0.06, -0.65, -0.45), 14: (0.0, -0.45, 0.0)}, -0.16, STANCE_HERO_WIDE, "windup"),
            (67,  {1: (0.18, 0.46, -0.06), 2: (0.22, 0.52, -0.06), 4: (-0.30, -0.88, 0.06),
                   5: (0.0, 0.30, 0.0), 7: (0.00, 1.06, 0.05), 8: (0.0, 0.06, 0.0),
                   13: (0.14, 0.45, -1.08), 14: (0.0, -0.52, 0.0)}, -0.18, STANCE_HERO_DRIVE, "snap"),
            (84,  {1: (0.14, 0.48, -0.04), 2: (0.16, 0.52, -0.04), 4: (-0.24, -0.90, 0.04),
                   7: (0.04, 1.12, 0.25), 8: (0.0, 0.22, 0.0)}, -0.12, STANCE_HERO_DRIVE, "overshoot"),
            (120, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_507_hero_slap", 507, "P1", 121, 0, rl_507)

    # =========================================================================
    # 15. state 0x24 sub 2 — MOT[509] (104f): SERIOUS SLAP (was KUNG FU TANGO)
    #     SEQ[510]: hits=[15,24,35,40,45] + finisher [62..63], spd=[6..7]x0.10, [53..54]x0.10!
    #     5 rapid escalating slaps -> slow-mo windup [53..54] -> Mosquito-Girl wall-splatter slap!
    # =========================================================================
    rl_509 = B(
        509, 104,
        [
            (0,   {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (7,   {1: (0.10, -0.36, 0.0), 2: (0.12, -0.42, 0.0), 4: (-0.18, 0.70, 0.0),
                   7: (0.04, -0.35, 0.25), 8: (0.0, 0.72, 0.0)}, -0.10, STANCE_HERO_WIDE, "windup"),
            (15,  {1: (0.12, 0.34, 0.0), 2: (0.14, 0.38, 0.0), 4: (-0.20, -0.66, 0.0),
                   7: (0.02, 0.94, 0.06), 8: (0.0, 0.08, 0.0)}, -0.12, STANCE_HERO_DRIVE, "snap"),
            (24,  {1: (0.12, -0.34, 0.0), 2: (0.14, -0.38, 0.0), 4: (-0.20, 0.66, 0.0),
                   13: (0.02, -0.94, -0.06), 14: (0.0, -0.08, 0.0)}, -0.12, STANCE_LUNGE_L_FWD, "snap"),
            (35,  {1: (0.12, 0.30, 0.0), 2: (0.14, 0.34, 0.0), 4: (-0.20, -0.58, 0.0),
                   7: (0.02, 0.92, 0.04), 8: (0.0, 0.06, 0.0)}, -0.12, STANCE_HERO_DRIVE, "snap"),
            (40,  {1: (0.12, -0.30, 0.0), 2: (0.14, -0.34, 0.0), 4: (-0.20, 0.58, 0.0),
                   13: (0.02, -0.92, -0.04), 14: (0.0, -0.06, 0.0)}, -0.12, STANCE_LUNGE_L_FWD, "snap"),
            (45,  {1: (0.12, 0.32, 0.0), 2: (0.14, 0.36, 0.0), 4: (-0.20, -0.62, 0.0),
                   7: (0.02, 0.96, 0.04), 8: (0.0, 0.06, 0.0)}, -0.12, STANCE_HERO_DRIVE, "snap"),
            # Huge slow-mo windup [53..54] -> MOSQUITO-GIRL SERIOUS SLAP [62..63]!
            (54,  {1: (0.16, -0.58, 0.06), 2: (0.20, -0.64, 0.06), 4: (-0.26, 1.08, -0.06),
                   5: (0.0, -0.38, 0.04), 7: (0.00, -0.62, 0.14), 8: (0.0, 0.25, 0.0),
                   13: (0.04, -0.74, -0.38), 14: (0.0, -0.35, 0.0)}, -0.20, STANCE_HERO_WIDE, "windup"),
            (62,  {1: (0.22, 0.52, -0.08), 2: (0.26, 0.58, -0.08), 4: (-0.34, -0.96, 0.08),
                   5: (0.0, 0.34, 0.0), 7: (0.00, 1.12, 0.02), 8: (0.0, 0.04, 0.0),
                   13: (0.16, 0.50, -1.06), 14: (0.0, -0.52, 0.0)}, -0.20, STANCE_HERO_DRIVE, "snap"),
            (78,  {1: (0.18, 0.54, -0.06), 2: (0.20, 0.58, -0.06), 4: (-0.28, -0.98, 0.06),
                   7: (0.04, 1.16, 0.22), 8: (0.0, 0.18, 0.0)}, -0.14, STANCE_HERO_DRIVE, "overshoot"),
            (103, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(52, 56, 0.025)],
    )
    add_anim("rl_509_serious_slap", 509, "P1", 104, 0, rl_509)

    # =========================================================================
    # 16. state 0x24 sub 3 — MOT[517] (141f): HERO CHOP (was DISCOMBOBULATOR)
    #     SEQ[518]: 6 hits=[19,25,31,35,42,47] + finisher [57..60], spd=[14..15]x0.10, [51..52]x0.10!
    #     6 snappy deadpan karate chops -> slow-mo overhead raise [51..52] -> Garou-KO vertical chop!
    # =========================================================================
    rl_517 = B(
        517, 141,
        [
            (0,   {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (14,  {1: (0.08, -0.28, 0.0), 2: (0.10, -0.32, 0.0), 4: (-0.14, 0.54, 0.0),
                   7: (-0.30, 0.55, -0.65), 8: (0.0, 0.65, 0.0)}, -0.08, STANCE_HERO_WIDE, "windup"),
            (19,  {1: (0.14, 0.26, 0.0), 2: (0.16, 0.30, 0.0), 4: (-0.22, -0.50, 0.0),
                   7: (0.10, 0.88, 0.38), 8: (0.0, 0.04, 0.0)}, -0.14, STANCE_HERO_DRIVE, "snap"),
            (25,  {1: (0.14, -0.26, 0.0), 2: (0.16, -0.30, 0.0), 4: (-0.22, 0.50, 0.0),
                   13: (0.10, -0.88, -0.38), 14: (0.0, -0.04, 0.0)}, -0.14, STANCE_LUNGE_L_FWD, "snap"),
            (31,  {1: (0.14, 0.26, 0.0), 2: (0.16, 0.30, 0.0), 4: (-0.22, -0.50, 0.0),
                   7: (0.04, 0.86, 0.14), 8: (0.0, 0.04, 0.0)}, -0.14, STANCE_HERO_DRIVE, "snap"),
            (35,  {1: (0.14, -0.26, 0.0), 2: (0.16, -0.30, 0.0), 4: (-0.22, 0.50, 0.0),
                   13: (0.04, -0.86, -0.14), 14: (0.0, -0.04, 0.0)}, -0.14, STANCE_LUNGE_L_FWD, "snap"),
            (42,  {1: (0.14, 0.28, 0.0), 2: (0.16, 0.32, 0.0), 4: (-0.22, -0.54, 0.0),
                   7: (0.08, 0.90, 0.28), 8: (0.0, 0.04, 0.0)}, -0.14, STANCE_HERO_DRIVE, "snap"),
            (47,  {1: (0.14, -0.28, 0.0), 2: (0.16, -0.32, 0.0), 4: (-0.22, 0.54, 0.0),
                   13: (0.08, -0.90, -0.28), 14: (0.0, -0.04, 0.0)}, -0.14, STANCE_LUNGE_L_FWD, "snap"),
            # Iconic Garou-KO slow-mo overhead hand-blade raise [51..52] -> vertical neck chop [57..60]!
            (52,  {1: (-0.18, -0.18, 0.0), 2: (-0.22, -0.20, 0.0), 4: (0.28, 0.34, 0.0),
                   5: (0.0, 0.14, -0.36), 7: (-0.22, 0.72, -1.32), 8: (0.0, 0.28, 0.0),
                   13: (0.06, -0.35, -1.12), 14: (0.0, -0.45, 0.0)}, +0.04, STANCE_HERO_WIDE, "windup"),
            (58,  {1: (0.34, 0.28, 0.0), 2: (0.38, 0.32, 0.0), 4: (-0.52, -0.54, 0.0),
                   5: (0.0, 0.26, 0.14), 7: (0.16, 0.88, 0.62), 8: (0.0, 0.02, 0.0),
                   13: (0.14, 0.38, -1.16), 14: (0.0, -0.55, 0.0)}, -0.26, STANCE_HERO_DRIVE, "snap"),
            (76,  {1: (0.28, 0.26, 0.0), 2: (0.30, 0.28, 0.0), 4: (-0.44, -0.48, 0.0),
                   7: (0.16, 0.84, 0.68), 8: (0.0, 0.06, 0.0)}, -0.22, STANCE_HERO_DRIVE, "overshoot"),
            (112, {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (140, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_517_hero_chop", 517, "P1", 141, 0, rl_517)

    # =========================================================================
    # 17. state 0x24 sub 4 — MOT[519] (141f): HERO TACKLE (was FACE RUNNER)
    #     SEQ[520]: 5 hits=[10,16,21,28,35] + finisher [63..65], spd=[3..4]x0.10, [58..59]x0.10!
    #     Boros-ship hallway blitz: 5 relentless rushing blows -> slow-mo brace -> massive shoulder barge!
    # =========================================================================
    rl_519 = B(
        519, 141,
        [
            (0,   {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (4,   {1: (0.24, -0.28, 0.0), 2: (0.28, -0.32, 0.0), 4: (-0.38, 0.54, 0.0),
                   7: (0.08, -0.20, 0.92), 8: (0.0, 1.48, 0.0)}, -0.16, STANCE_HERO_WIDE, "windup"),
            (10,  {1: (0.26, 0.26, 0.0), 2: (0.28, 0.30, 0.0), 4: (-0.40, -0.50, 0.0),
                   7: (0.02, 0.78, 0.04), 8: (0.0, 0.02, 0.0)}, -0.18, STANCE_LUNGE_R_FWD, "snap"),
            (16,  {1: (0.26, -0.26, 0.0), 2: (0.28, -0.30, 0.0), 4: (-0.40, 0.50, 0.0),
                   13: (0.02, -0.78, -0.04), 14: (0.0, -0.02, 0.0)}, -0.18, STANCE_LUNGE_L_FWD, "snap"),
            (21,  {1: (0.26, 0.28, 0.0), 2: (0.28, 0.32, 0.0), 4: (-0.40, -0.54, 0.0),
                   7: (0.02, 0.76, 0.04), 8: (0.0, 0.02, 0.0)}, -0.18, STANCE_LUNGE_R_FWD, "snap"),
            (28,  {1: (0.26, -0.28, 0.0), 2: (0.28, -0.32, 0.0), 4: (-0.40, 0.54, 0.0),
                   13: (0.02, -0.76, -0.04), 14: (0.0, -0.02, 0.0)}, -0.18, STANCE_LUNGE_L_FWD, "snap"),
            (35,  {1: (0.28, 0.30, 0.0), 2: (0.30, 0.34, 0.0), 4: (-0.44, -0.58, 0.0),
                   7: (0.02, 0.72, 0.04), 8: (0.0, 0.02, 0.0)}, -0.20, STANCE_LUNGE_R_FWD, "snap"),
            # Slow-mo crouch brace [58..59] -> FULL-BODY HALLWAY SHOULDER BARGE [63..65]!
            (58,  {1: (0.32, 0.42, -0.10), 2: (0.36, 0.48, -0.12), 4: (-0.48, -0.82, 0.14),
                   5: (0.0, 0.24, -0.12), 7: (0.10, 0.34, 1.18), 8: (0.0, 1.48, 0.0),
                   13: (0.10, -0.28, -1.16), 14: (0.0, -0.95, 0.0)}, -0.30, STANCE_HERO_WIDE, "windup"),
            (64,  {1: (0.34, 0.62, -0.16), 2: (0.38, 0.68, -0.18), 4: (-0.52, -1.14, 0.20),
                   5: (0.0, 0.36, -0.18), 7: (0.10, 0.30, 1.24), 8: (0.0, 1.52, 0.0),
                   13: (0.16, 0.38, -1.12), 14: (0.0, -0.68, 0.0)}, -0.28, STANCE_LUNGE_R_FWD, "snap"),
            (84,  {1: (0.26, 0.56, -0.12), 2: (0.28, 0.60, -0.14), 4: (-0.40, -1.04, 0.14),
                   7: (0.10, 0.28, 1.22), 8: (0.0, 1.38, 0.0)}, -0.20, STANCE_LUNGE_R_FWD, "overshoot"),
            (116, {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (140, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_519_hero_tackle", 519, "P1", 141, 0, rl_519)

    # =========================================================================
    # 18. state 0x24 sub 5 — MOT[521] (67f): SERIOUS SPIN (was TYPHOON KICK)
    #     SEQ[522]: spd=[7..8]x0.10, AoE hits=[12..33] + [21..22], 3 full 360° whirlwind spins!
    #     Hilarious deadpan GodlyHandMan human-tornado spin: both red fists outstretched horizontally!
    # =========================================================================
    spin_kfs = [
        (0, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        # Slow-mo crouch & wind-up twist right before spin [7..8]!
        (8, {1: (0.14, 0.65, 0.0), 2: (0.16, 0.35, 0.0), 4: (-0.22, -0.85, 0.0),
             7: (0.0, 0.15, 0.12), 8: (0.0, 0.25, 0.0),
             13: (0.0, -0.15, -0.12), 14: (0.0, -0.25, 0.0)},
            -0.22, {(17, 4): 0.45, **STANCE_CROUCH_WIDE}, "windup"),
    ]
    # 3 full high-speed revolutions across f=12..42 (b1.ry + b17.ry + orbiting feet in perfect lockstep!)
    spin_steps = 12
    for si in range(spin_steps + 1):
        sf = 12 + int(round(30 * si / float(spin_steps)))
        ang = -6.0 * math.pi * (si / float(spin_steps))
        lift = 0.28 * math.sin(math.pi * si / float(spin_steps))
        r_f = 0.22
        rx, rz = -r_f * math.cos(ang), r_f * math.sin(ang)
        lx, lz =  r_f * math.cos(ang), -r_f * math.sin(ang)
        spin_kfs.append((
            sf,
            {
                1: (0.08, ang, 0.0),
                2: (0.08, 0.0, 0.0),
                4: (-0.12, 0.0, 0.0),
                5: (0.0, 0.0, -0.05), 7: (0.0, 0.0, 0.02), 8: (0.0, 0.02, 0.0),
                11: (0.0, 0.0, 0.05), 13: (0.0, 0.0, -0.02), 14: (0.0, -0.02, 0.0),
            },
            lift,
            {
                (17, 3): 0.08, (17, 4): ang, (17, 5): 0.0,
                (20, 0): rx, (20, 1): 0.044 + lift * 0.9, (20, 2): rz, (20, 4): ang,
                (24, 0): lx, (24, 1): 0.044 + lift * 0.9, (24, 2): lz, (24, 4): ang,
            },
            "linear",
        ))
    # Abrupt zero-dizzy deadpan stop landing at f=50 -> relaxed!
    end_ang = -6.0 * math.pi
    spin_kfs.extend([
        (50, {1: (0.14, end_ang, 0.0), 2: (0.16, 0.0, 0.0), 4: (-0.24, 0.0, 0.0),
              7: (0.06, 0.14, 1.18), 8: (0.0, 0.35, 0.0),
              13: (0.06, -0.14, -1.18), 14: (0.0, -0.35, 0.0)},
             -0.16, {
                 (17, 3): 0.12, (17, 4): end_ang, (17, 5): 0.0,
                 (20, 0): -0.18, (20, 1): 0.044, (20, 2): -0.06, (20, 4): end_ang,
                 (24, 0):  0.18, (24, 1): 0.044, (24, 2):  0.06, (24, 4): end_ang,
             }, "overshoot"),
        (66, {1: (0.02, end_ang - 0.08, 0.0)}, 0.0, {
            (17, 3): 0.0, (17, 4): end_ang - 0.05, (17, 5): 0.0,
            (20, 0): -0.118, (20, 1): 0.044, (20, 2): -0.055, (20, 4): end_ang - 0.08,
            (24, 0):  0.118, (24, 1): 0.044, (24, 2):  0.055, (24, 4): end_ang + 0.08,
        }, "smooth"),
    ])
    rl_521 = B(521, 67, spin_kfs, keep_gene_root=True, breath_amp=0.0)
    add_anim("rl_521_serious_spin", 521, "P1", 67, 0, rl_521, preview_frames=[24])

    # =========================================================================
    # 19. state 0x25 — MOT[386] (100f): NORMAL PUNCH (was ONE INCH PUNCH)
    #     SEQ[387]: spd=[38..40]x0.10 (deadpan pause!), hits=[44..46], se@15,41,44,89!
    #     THE iconic zero-effort Godly Punch: strolls up -> utterly relaxed deadpan stare on 0.10x
    #     beat (f=36..40) -> 1 effortless instant straight punch on f=44..46 -> bored turn-away!
    # =========================================================================
    rl_386 = B(
        386, 100,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Casual unbothered step-in (hands hanging completely relaxed low!)
            (18, {1: (0.03, -0.06, 0.0), 2: (0.04, 0.02, 0.0), 4: (-0.04, 0.02, 0.0)},
                 -0.02, STANCE_LUNGE_L_FWD, "smooth"),
            # Iconic deadpan pause during 0.10x slow-mo [38..40]: barely lifts right fist an inch!
            (38, {1: (0.04, -0.16, 0.0), 2: (0.05, -0.18, 0.0), 4: (-0.06, 0.32, 0.0),
                  5: (0.0, -0.08, 0.06), 7: (0.08, 0.24, 0.92), 8: (0.0, 1.32, 0.0),
                  13: (0.06, -0.14, -1.28), 14: (0.0, -0.26, 0.0)},
                 -0.05, STANCE_HERO_WIDE, "windup"),
            (40, {1: (0.04, -0.18, 0.0), 2: (0.05, -0.20, 0.0), 4: (-0.06, 0.36, 0.0),
                  5: (0.0, -0.10, 0.06), 7: (0.08, 0.20, 0.88), 8: (0.0, 1.38, 0.0),
                  13: (0.06, -0.14, -1.28), 14: (0.0, -0.26, 0.0)},
                 -0.06, STANCE_HERO_WIDE, "linear"),
            # ONE EFFORTLESS STRAIGHT NORMAL PUNCH right on f=44..46!
            (44, {1: (0.14, 0.28, 0.0), 2: (0.16, 0.32, 0.0), 4: (-0.24, -0.56, 0.0),
                  5: (0.0, 0.26, 0.0), 7: (0.00, 0.68, 0.00), 8: (0.0, 0.00, 0.0),
                  13: (0.10, 0.24, -1.22), 14: (0.0, -0.40, 0.0)},
                 -0.10, STANCE_HERO_DRIVE, "snap"),
            (60, {1: (0.12, 0.28, 0.0), 2: (0.14, 0.32, 0.0), 4: (-0.22, -0.56, 0.0),
                  5: (0.0, 0.26, 0.0), 7: (0.00, 0.68, 0.00), 8: (0.0, 0.00, 0.0),
                  13: (0.10, 0.22, -1.24), 14: (0.0, -0.38, 0.0)},
                 -0.08, STANCE_HERO_DRIVE, "overshoot"),
            # Sighs & drops arm lazily
            (82, {1: (0.03, 0.06, 0.0), 2: (0.04, 0.06, 0.0), 4: (-0.04, -0.16, 0.06)},
                 0.0, STANCE_NEUTRAL, "smooth"),
            (99, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_386_normal_punch", 386, "P1", 100, 0, rl_386, preview_frames=[39, 45])

    # =========================================================================
    # 20. state 0x26 — MOT[553] (103f): CAPE WHIP (was CHAIN YANKER)
    #     SEQ[554]: spd=[67..69]x0.20, hits=[75..77], se@30,34,67,72,74!
    #     Reaches back for cape shoulder -> theatrical sweeping whip toss -> sharp yank on f=75..77!
    # =========================================================================
    rl_553 = B(
        553, 103,
        [
            (0,   {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (28,  {1: (0.08, -0.42, 0.04), 2: (0.10, -0.48, 0.04), 4: (-0.14, 0.80, -0.04),
                   5: (0.0, -0.26, -0.14), 7: (-0.42, -0.48, -0.18), 8: (0.0, 1.25, 0.0),
                   13: (0.06, -0.22, -1.20), 14: (0.0, -0.35, 0.0)}, -0.08, STANCE_HERO_WIDE, "smooth"),
            # Wide sweeping cape-snap throw forward (f=42..64)
            (46,  {1: (0.18, 0.44, -0.06), 2: (0.22, 0.50, -0.06), 4: (-0.30, -0.84, 0.06),
                   5: (0.0, 0.32, 0.0), 7: (0.02, 0.62, 0.04), 8: (0.0, 0.06, 0.0)},
                  -0.14, STANCE_HERO_DRIVE, "snap"),
            # Slow-mo lock-on hold [67..69]
            (68,  {1: (0.20, 0.42, -0.04), 2: (0.22, 0.46, -0.04), 4: (-0.32, -0.80, 0.04),
                   5: (0.0, 0.30, 0.0), 7: (0.02, 0.68, 0.02), 8: (0.0, 0.08, 0.0)},
                  -0.16, STANCE_HERO_DRIVE, "linear"),
            # SHARP PULLING YANK right on f=75..77! (snaps torso backward & whips cape!)
            (75,  {1: (-0.22, -0.46, 0.06), 2: (-0.26, -0.52, 0.08), 4: (0.34, 0.88, -0.08),
                   5: (0.0, -0.34, 0.14), 7: (0.14, -0.44, 0.68), 8: (0.0, 1.56, 0.0),
                   11: (0.0, -0.20, -0.06), 13: (0.06, -0.68, -0.52), 14: (0.0, -0.48, 0.0)},
                  -0.18, STANCE_HERO_WIDE, "snap"),
            (86,  {1: (-0.14, -0.36, 0.04), 2: (-0.16, -0.40, 0.04), 4: (0.22, 0.68, -0.04),
                   7: (0.12, -0.30, 0.82), 8: (0.0, 1.32, 0.0)}, -0.10, STANCE_HERO_WIDE, "overshoot"),
            (102, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(66, 70, 0.020)],
    )
    add_anim("rl_553_cape_whip", 553, "P1", 103, 0, rl_553)

    # =========================================================================
    # 21. state 0x27 — MOT[27] (45f): SERIOUS FOCUS / LIMITER BREAK (was GOD CHARGE / SPIRIT OF GOD)
    #     SEQ[28]: hits=[14..15], se@6 (Tension / Heat-Up gauge burst!)
    #     Drops deadpan slouch -> snaps fists tightly at waist -> serious shadow-eyes burst at f=14!
    # =========================================================================
    rl_27 = B(
        27, 45,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (9,  {1: (0.18, 0.0, 0.0), 2: (0.20, 0.0, 0.0), 4: (-0.26, 0.0, 0.0),
                  5: (0.0, 0.16, 0.08), 7: (-0.52, 0.72, 0.82), 8: (0.0, 1.55, 0.0),
                  11: (0.0, -0.16, -0.08), 13: (-0.52, -0.72, -0.82), 14: (0.0, -1.55, 0.0)},
                 -0.18, STANCE_CROUCH_WIDE, "windup"),
            # LIMITER BREAK / SERIOUS FOCUS AURA BURST right on f=14..15! (chest pops open, cape explodes back!)
            (14, {1: (-0.14, 0.0, 0.0), 2: (-0.18, 0.0, 0.0), 3: (0.06, 0.0, 0.0), 4: (0.24, 0.0, 0.0),
                  5: (0.0, -0.26, 0.12), 7: (0.14, -0.45, 0.72), 8: (0.0, 1.42, 0.0),
                  11: (0.0, 0.26, -0.12), 13: (0.14, 0.45, -0.72), 14: (0.0, -1.42, 0.0)},
                 -0.12, STANCE_CROUCH_WIDE, "snap"),
            (28, {1: (-0.10, 0.0, 0.0), 2: (-0.14, 0.0, 0.0), 4: (0.20, 0.0, 0.0),
                  5: (0.0, -0.22, 0.10), 7: (0.12, -0.38, 0.78), 8: (0.0, 1.38, 0.0),
                  11: (0.0, 0.22, -0.10), 13: (0.12, 0.38, -0.78), 14: (0.0, -1.38, 0.0)},
                 -0.10, STANCE_CROUCH_WIDE, "overshoot"),
            (44, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(14, 28, 0.022)],
    )
    add_anim("rl_27_serious_focus", 27, "P1", 45, 0, rl_27, preview_frames=[15])

    # =========================================================================
    # 22. state 0x28 — MOT[164] (59f): 100 PUSH-UPS / BARGAIN SALE (was ZEN REVIVAL / ENLIGHTENMENT)
    #     SEQ[165]: Heal 30% / 100% HP!
    #     Drops into a TRUE horizontal athletic floor push-up plank and pumps 3 lightning-fast
    #     training push-ups, then pops effortlessly back upright completely healed!
    # =========================================================================
    PLANK_FEET = {
        (17, 3): 1.18, (17, 4): 0.0, (17, 5): 0.0,
        (20, 0): -0.15, (20, 1): 0.06, (20, 2): -0.74, (20, 3): 1.28,
        (24, 0):  0.15, (24, 1): 0.06, (24, 2): -0.74, (24, 3): 1.28,
    }
    PUSH_UP = {
        1: (1.02, 0.0, 0.0), 2: (0.36, 0.0, 0.0), 3: (-0.38, 0.0, 0.0), 4: (-0.96, 0.0, 0.0),
        5: (0.0, 0.14, 0.06), 7: (0.10, 1.22, 0.18), 8: (0.0, 0.12, 0.0),
        11: (0.0, -0.14, -0.06), 13: (0.10, -1.22, -0.18), 14: (0.0, -0.12, 0.0),
    }
    PUSH_DN = {
        1: (1.16, 0.0, 0.0), 2: (0.38, 0.0, 0.0), 3: (-0.42, 0.0, 0.0), 4: (-1.04, 0.0, 0.0),
        5: (0.0, 0.08, 0.16), 7: (0.16, 0.32, 0.24), 8: (0.0, 1.56, 0.0),
        11: (0.0, -0.08, -0.16), 13: (0.16, -0.32, -0.24), 14: (0.0, -1.56, 0.0),
    }
    rl_164 = B(
        164, 59,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (10, PUSH_UP, -0.66, PLANK_FEET, "snap"),
            (16, PUSH_DN, -0.78, PLANK_FEET, "snap"),
            (22, PUSH_UP, -0.66, PLANK_FEET, "snap"),
            (28, PUSH_DN, -0.78, PLANK_FEET, "snap"),
            (34, PUSH_UP, -0.66, PLANK_FEET, "snap"),
            (40, PUSH_DN, -0.78, PLANK_FEET, "snap"),
            (46, PUSH_UP, -0.64, PLANK_FEET, "snap"),
            # Effortless spring pop right back onto feet!
            (58, {}, 0.0, STANCE_NEUTRAL, "overshoot"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_164_100_pushups", 164, "P1", 59, 0, rl_164, preview_frames=[16, 22])

    # =========================================================================
    # 23 & 24. state 0x29 — MOT[135] (41f) + MOT[223] (55f): ☠ OK! ☠ (was DEAD PAN)
    #          135: looks curiously straight up at the sky deadpan
    #          223: bonk at f=23 -> barely nudges -> iconic deadpan "OK." fist nod!
    # =========================================================================
    rl_135 = B(
        135, 41,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (14, {1: (-0.08, 0.0, 0.0), 2: (-0.10, 0.0, 0.0), 3: (-0.22, 0.0, 0.0), 4: (-0.64, 0.0, 0.06)},
                 0.0, STANCE_NEUTRAL, "smooth"),
            (34, {1: (-0.10, 0.0, 0.0), 2: (-0.12, 0.0, 0.0), 3: (-0.24, 0.0, 0.0), 4: (-0.68, 0.0, -0.04)},
                 0.0, STANCE_NEUTRAL, "smooth"),
            (40, {1: (-0.08, 0.0, 0.0), 2: (-0.10, 0.0, 0.0), 3: (-0.20, 0.0, 0.0), 4: (-0.60, 0.0, 0.0)},
                 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_135_deadpan_up", 135, "P1", 41, 0, rl_135)

    rl_223 = B(
        223, 55,
        [
            (0,  {1: (-0.08, 0.0, 0.0), 2: (-0.10, 0.0, 0.0), 4: (-0.58, 0.0, 0.0)}, 0.0, STANCE_NEUTRAL, "smooth"),
            # BONK on shiny bald dome at f=23 (tiny deadpan crouch compression, completely unbothered!)
            (23, {1: (0.14, 0.0, 0.0), 2: (0.16, 0.0, 0.0), 4: (0.28, 0.0, 0.08)}, -0.14, STANCE_NEUTRAL, "snap"),
            # Raises right red glove into classic deadpan "OK." gesture (f=34..48)
            (34, {1: (0.02, -0.06, 0.0), 2: (0.02, -0.06, 0.0), 4: (-0.02, 0.08, 0.0),
                  5: (0.0, 0.10, 0.0), 7: (-0.82, 0.85, 0.56), 8: (0.0, 1.48, 0.0)},
                 0.0, STANCE_NEUTRAL, "overshoot"),
            (46, {1: (0.02, -0.06, 0.0), 2: (0.02, -0.06, 0.0), 4: (0.08, 0.08, 0.0),
                  5: (0.0, 0.10, 0.0), 7: (-0.82, 0.85, 0.56), 8: (0.0, 1.48, 0.0)},
                 0.0, STANCE_NEUTRAL, "smooth"),
            (54, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_223_deadpan_ok", 223, "P1", 55, 0, rl_223)

    # =========================================================================
    # 25. state 0x2a — MOT[384] (188f): ★MISSED SALE★ (was GROVEL)
    #     SEQ[385]: hits=[132..133], se@20,47,57,72,94,103,114,159,165,179, pelvY=[0.42..1.16]!
    #     Pure GHM Episode 3 Carnage Kabuto gag: drops to knees -> clutches bald head in panic
    #     realizing today is Saturday Bargain Day -> frantic bowing slam -> dusts knees & rises!
    # =========================================================================
    KNEEL_FEET = {
        (17, 3): 0.55, (17, 4): 0.0, (17, 5): 0.0,
        (20, 0): -0.16, (20, 1): 0.08, (20, 2): -0.44, (20, 3): 0.92,
        (24, 0):  0.16, (24, 1): 0.08, (24, 2): -0.44, (24, 3): 0.92,
    }
    BOW_LOW = {
        1: (0.78, 0.0, 0.0), 2: (0.72, 0.0, 0.0), 3: (0.24, 0.0, 0.0), 4: (0.36, 0.0, 0.0),
        5: (0.0, 0.22, 0.14), 7: (0.14, 1.25, 0.72), 8: (0.0, 0.28, 0.0),
        11: (0.0, -0.22, -0.14), 13: (0.14, -1.25, -0.72), 14: (0.0, -0.28, 0.0),
    }
    BOW_UP = {
        1: (0.34, 0.0, 0.0), 2: (0.32, 0.0, 0.0), 3: (-0.10, 0.0, 0.0), 4: (-0.28, 0.0, 0.0),
        5: (0.0, 0.18, 0.10), 7: (0.10, 1.12, 0.82), 8: (0.0, 0.45, 0.0),
        11: (0.0, -0.18, -0.10), 13: (0.10, -1.12, -0.82), 14: (0.0, -0.45, 0.0),
    }
    rl_384 = B(
        384, 188,
        [
            (0,   {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Drops dramatically onto knees clutching his bald head in supermarket-sale horror (f=24..60)!
            (22,  {1: (0.18, 0.0, 0.0), 2: (0.22, 0.0, 0.0), 4: (-0.28, 0.0, 0.0),
                   5: (0.0, 0.16, -0.22), 7: (-1.18, 0.82, -0.18), 8: (0.0, 1.88, 0.0),
                   11: (0.0, -0.16, 0.22), 13: (-1.18, -0.82, 0.18), 14: (0.0, -1.88, 0.0)},
                  -0.60, KNEEL_FEET, "snap"),
            (46,  {1: (0.10, 0.0, 0.10), 2: (0.14, 0.0, 0.12), 4: (-0.36, -0.14, 0.14),
                   5: (0.0, 0.16, -0.24), 7: (-1.22, 0.85, -0.20), 8: (0.0, 1.92, 0.0),
                   11: (0.0, -0.16, 0.24), 13: (-1.22, -0.85, 0.20), 14: (0.0, -1.92, 0.0)},
                  -0.62, KNEEL_FEET, "smooth"),
            (58,  {1: (0.10, 0.0, -0.10), 2: (0.14, 0.0, -0.12), 4: (-0.36, 0.14, -0.14),
                   5: (0.0, 0.16, -0.24), 7: (-1.22, 0.85, -0.20), 8: (0.0, 1.92, 0.0),
                   11: (0.0, -0.16, 0.24), 13: (-1.22, -0.85, 0.20), 14: (0.0, -1.92, 0.0)},
                  -0.62, KNEEL_FEET, "smooth"),
            # Frantic rhythmic supermarket-sale grovel bows synced to se@72,94,103,114,132!
            (72,  BOW_LOW, -0.68, KNEEL_FEET, "snap"),
            (84,  BOW_UP,  -0.60, KNEEL_FEET, "smooth"),
            (94,  BOW_LOW, -0.68, KNEEL_FEET, "snap"),
            (103, BOW_UP,  -0.60, KNEEL_FEET, "smooth"),
            (114, BOW_LOW, -0.68, KNEEL_FEET, "snap"),
            (123, BOW_UP,  -0.60, KNEEL_FEET, "smooth"),
            (132, BOW_LOW, -0.70, KNEEL_FEET, "snap"),
            (148, BOW_LOW, -0.68, KNEEL_FEET, "smooth"),
            # Slowly climbs back up & brushes off knees (f=162..187)
            (168, {1: (0.20, 0.0, 0.0), 2: (0.20, 0.0, 0.0), 4: (-0.28, 0.0, 0.0),
                   7: (0.10, 0.25, 1.15), 13: (0.10, -0.25, -1.15)}, -0.18, STANCE_CROUCH_WIDE, "smooth"),
            (187, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(24, 62, 0.028)],
    )
    add_anim("rl_384_missed_sale", 384, "P1", 188, 0, rl_384, preview_frames=[46, 132])
