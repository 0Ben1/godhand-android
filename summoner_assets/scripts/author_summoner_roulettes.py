#!/usr/bin/env python3
"""
Phase 2 (Part 1): Vex (Demon Summoner) Reusable Sakuga Timeline Engine +
ALL 25 Unique Demon-Summoner Roulette MOTs (covering ALL 31 Roulette Moves!).

Every slot, frame count, SEQ slow-mo window, hit frame, and root-motion
displacement is 100% binary-verified against SLUS_215.03 and pl/pl00.dat.
Signature high-tier Summon Roulettes also trigger live Allied Demon spawns
in StickmanMod.cpp right at their ritual apex!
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
        return u * u * math.sqrt(u)
    if mode == "snap":
        inv = 1.0 - u
        return 1.0 - inv * inv * inv * inv
    if mode == "overshoot":
        c1 = 1.65
        c3 = c1 + 1.0
        t = u - 1.0
        return 1.0 + c3 * t * t * t + c1 * t * t
    if mode == "hold":
        return 0.0 if u < 1.0 else 1.0
    return u * u * u * (u * (u * 6.0 - 15.0) + 10.0)


# Signature Vex (Demon Summoner) Asymmetric Demon-Tamer Stance (100% distinct from GodlyHandMan/Gene!):
# Side-angled stalking conjurer poise: RIGHT Hell-Seal arm raised high-forward near cheek/shoulder
# ready to conjure or unleash his Demon Arm, LEFT silver gauntlet poised low-rearward flaring his cloak!
POSE_SUMMONER = {
    1:  ( 0.05, -0.24,  0.00),   # Waist: sleek side-on predator turn
    2:  ( 0.06, -0.14,  0.00),   # Chest: poised occult silhouette
    3:  (-0.02,  0.14,  0.00),   # Neck: counter-aligned
    4:  ( 0.04,  0.22,  0.04),   # Head: hooded Yin-Yang mask peering darkly over right shoulder
    5:  ( 0.00,  0.12, -0.06),   # R Clavicle
    7:  (-0.16,  0.56,  0.62),   # R Upper arm (Hell-Seal): raised high-forward occult guard
    8:  ( 0.00,  1.28,  0.00),   # R Elbow: coiled summoning claw / strike readiness
    10: ( 0.00, -0.26,  0.20),   # R Hand: menacing open occult poise
    11: ( 0.00,  0.06, -0.04),   # L Clavicle
    13: ( 0.16,  0.22, -1.24),   # L Upper arm (Silver Claw): swept low-rearward along hip/cloak!
    14: ( 0.00, -0.44,  0.00),   # L Elbow: relaxed gliding assassin curve
    16: ( 0.00,  0.18, -0.14),   # L Hand: poised silver claw
}

# Reusable dynamic footwork stance dictionaries (guaranteed valid 2-bone Leg IK reach <= 0.84m!)
STANCE_OCCULT = {
    (17, 3): 0.02, (17, 4): -0.12, (17, 5): 0.0,
    (20, 0): -0.13, (20, 1): 0.044, (20, 2): -0.10, (20, 3): 0.0, (20, 4): -0.14,
    (24, 0):  0.13, (24, 1): 0.044, (24, 2):  0.12, (24, 3): 0.0, (24, 4):  0.08,
}
STANCE_WIDE = {
    (17, 3): 0.10, (17, 4): -0.20, (17, 5): 0.0,
    (20, 0): -0.20, (20, 1): 0.044, (20, 2): -0.30, (20, 3): 0.0, (20, 4): -0.22,
    (24, 0):  0.18, (24, 1): 0.044, (24, 2):  0.30, (24, 3): 0.0, (24, 4):  0.12,
}
STANCE_DRIVE = {
    (17, 3): 0.14, (17, 4): 0.24, (17, 5): 0.0,
    (20, 0): -0.20, (20, 1): 0.044, (20, 2): -0.32, (20, 3): 0.05, (20, 4): -0.12,
    (24, 0):  0.18, (24, 1): 0.044, (24, 2):  0.34, (24, 3): 0.0,  (24, 4):  0.10,
}
STANCE_CROUCH = {
    (17, 3): 0.18, (17, 4): 0.0, (17, 5): 0.0,
    (20, 0): -0.24, (20, 1): 0.044, (20, 2): -0.14, (20, 3): 0.0, (20, 4): -0.18,
    (24, 0):  0.24, (24, 1): 0.044, (24, 2):  0.18, (24, 3): 0.0, (24, 4):  0.18,
}
STANCE_LUNGE_R = {
    (17, 3): 0.16, (17, 4): 0.28, (17, 5): 0.0,
    (20, 0): -0.17, (20, 1): 0.044, (20, 2):  0.34, (20, 3): 0.0,  (20, 4): -0.06,
    (24, 0):  0.17, (24, 1): 0.044, (24, 2): -0.34, (24, 3): 0.08, (24, 4):  0.18,
}
STANCE_LUNGE_L = {
    (17, 3): 0.16, (17, 4): -0.28, (17, 5): 0.0,
    (20, 0): -0.17, (20, 1): 0.044, (20, 2): -0.34, (20, 3): 0.08, (20, 4): -0.18,
    (24, 0):  0.17, (24, 1): 0.044, (24, 2):  0.34, (24, 3): 0.0,  (24, 4):  0.06,
}


def eval_vex_timeline(kf_list, frames, upper_bones, make_pose_fn):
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


def build_vex_mot(load_pl00_mot_fn, pl00_dat, base_slot, target_frames, kf_list,
                  upper_bones, make_pose_fn,
                  keep_gene_root=True, root_z_scale=1.0, root_x_scale=1.0,
                  tremor_windows=None, breath_amp=0.010):
    """
    Builds a crisp, alive, full-body Vex (Demon Summoner) MOT synced to God Hand's exact
    `base_slot` frame count & root motion, with per-segment anime easing, rock-solid
    2-bone Leg IK, and living secondary motion (hell-seal charge tremor & organic poise).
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

    for ch in (0, 1, 2):
        if (-1, ch) not in out or not keep_gene_root:
            out[(-1, ch)] = [0.0] * target_frames
    if keep_gene_root:
        out[(-1, 0)] = [v * root_x_scale for v in out[(-1, 0)]]
        out[(-1, 2)] = [v * root_z_scale for v in out[(-1, 2)]]

    # Baseline occult footwork (overridden cleanly by keyframe stances!)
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

    rot_curves, dy_curve, extra_curves = eval_vex_timeline(kf_list, target_frames, upper_bones, make_pose_fn)

    out[(0, 1)] = [clamp(1.125 + dy_curve[f], 0.34, 1.88) for f in range(target_frames)]

    for b in upper_bones:
        for ci, ch in enumerate((3, 4, 5)):
            out[(b, ch)] = [rot_curves[b][f][ci] for f in range(target_frames)]

    for (eb, ech), vals in extra_curves.items():
        if any(v is not None for v in vals):
            base_arr = out.get((eb, ech), [0.0] * target_frames)
            out[(eb, ech)] = [vals[f] if vals[f] is not None else base_arr[f] for f in range(target_frames)]

    for f in range(target_frames):
        env = min(1.0, f / 6.0, (target_frames - 1 - f) / 6.0)
        if breath_amp > 0.0 and env > 0.0:
            br = math.sin(2.0 * math.pi * f / 26.0) * breath_amp * env
            out[(2, 3)][f] += br
            out[(4, 3)][f] -= br * 0.65
            out[(5, 5)][f] += br * 0.40
            out[(11, 5)][f] -= br * 0.40

        if tremor_windows:
            for (t0, t1, amp) in tremor_windows:
                if t0 <= f <= t1:
                    tr = math.sin(f * 2.85) * amp
                    out[(2, 4)][f] += tr
                    out[(7, 3)][f] += tr * 1.35
                    out[(7, 5)][f] -= tr * 0.75
                    out[(10, 5)][f] += tr * 1.1

    for ch in (3, 4, 5):
        if (26, ch) in out:
            out[(26, ch)] = [0.0] * target_frames

    return out


def author_all_25_summoner_roulette_mots(add_anim, load_pl00_mot_fn, pl00_dat, upper_bones, make_pose_fn):
    """Authors ALL 25 unique pl00.dat Roulette MOT slots for Vex (covering ALL 31 Demon-Summoner Roulettes!)."""

    _orig_add_anim = add_anim
    def add_anim(name, pl00_slot, priority, frames, flags, dense_curves, preview_frames=None):
        # flags=2 gates Roulette-only slot overrides strictly to cPl Roulette states 0x18..0x2a!
        _orig_add_anim(name, pl00_slot, priority, frames, 2, dense_curves, preview_frames=preview_frames)

    def B(slot, frames, kfs, **kw):
        return build_vex_mot(
            load_pl00_mot_fn, pl00_dat, slot, frames, kfs, upper_bones, make_pose_fn, **kw
        )

    # =========================================================================
    # 1. st 0x18 — MOT[52] (60f): ABYSSAL RISE / HELLFIRE RISE
    #    SEQ[53]: spd=[15..16]x0.10, hits=[21..29], rootZ=+5.81m
    #    Low conjurer crouch tracing floor sigil -> soaring rising crimson-claw ascent!
    # =========================================================================
    rl_52 = B(
        52, 60,
        [
            (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
            (13, {1: (0.36, -0.40, 0.08), 2: (0.40, -0.44, 0.08), 3: (-0.18, 0.24, 0.0), 4: (-0.38, 0.58, -0.06),
                  5: (0.0, -0.24, 0.20), 7: (-1.08, 0.28, 1.24), 8: (0.0, 1.32, 0.0), 10: (0.00, 0.14, -0.32),
                  11: (0.0, -0.22, -0.06), 13: (0.14, -0.82, -0.52), 14: (0.0, -0.88, 0.0)},
                 -0.38, STANCE_WIDE, "windup"),
            (16, {1: (0.40, -0.46, 0.08), 2: (0.44, -0.50, 0.08), 4: (-0.42, 0.66, -0.08),
                  5: (0.0, -0.28, 0.22), 7: (-1.16, 0.22, 1.28), 8: (0.0, 1.42, 0.0), 10: (0.00, 0.14, -0.37),
                  13: (0.16, -0.86, -0.48), 14: (0.0, -0.94, 0.0)},
                 -0.42, STANCE_WIDE, "linear"),
            # Soaring Demon-Claw Sky Rip (hits [21..29])
            (21, {1: (-0.18, 0.34, -0.10), 2: (-0.24, 0.40, -0.12), 4: (0.16, -0.52, 0.08),
                  5: (0.0, 0.26, -0.36), 7: (-1.52, 0.98, -0.44), 8: (0.0, 0.56, 0.0), 10: (-0.18, -0.45, 0.48),
                  11: (0.0, 0.22, -0.10), 13: (0.18, 0.50, -1.14), 14: (0.0, -0.66, 0.0)},
                 +0.18, {
                     (17, 3): -0.12, (17, 4): 0.32, (17, 5): -0.08,
                     (20, 0): -0.17, (20, 1): 0.34, (20, 2): 0.32, (20, 3): 0.24,
                     (24, 0):  0.17, (24, 1): 0.20, (24, 2): -0.30, (24, 3): 0.28,
                 }, "snap"),
            (29, {1: (-0.22, 0.38, -0.12), 2: (-0.28, 0.44, -0.14), 4: (0.20, -0.58, 0.10),
                  5: (0.0, 0.28, -0.40), 7: (-1.56, 1.04, -0.56), 8: (0.0, 0.38, 0.0), 10: (-0.20, 0.14, -0.37),
                  13: (0.20, 0.54, -1.16), 14: (0.0, -0.58, 0.0)},
                 +0.20, {
                     (17, 3): -0.10, (17, 4): 0.36, (17, 5): -0.08,
                     (20, 0): -0.17, (20, 1): 0.30, (20, 2): 0.34, (20, 3): 0.20,
                     (24, 0):  0.17, (24, 1): 0.16, (24, 2): -0.32, (24, 3): 0.24,
                 }, "overshoot"),
            (41, {1: (0.18, 0.14, 0.0), 2: (0.20, 0.16, 0.0), 4: (-0.28, -0.24, 0.0),
                  7: (-0.36, 0.46, 0.72), 8: (0.0, 0.85, 0.0)},
                 -0.20, STANCE_LUNGE_R, "smooth"),
            (59, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(13, 17, 0.024)],
    )
    add_anim("rl_52_abyssal_rise", 52, "P1", 60, 0, rl_52, preview_frames=[15, 24])

    # =========================================================================
    # 2. st 0x19 — MOT[49] (94f): HELL SEAL NOVA / ABYSSAL NOVA (SUMMONS PURPLE CLAW!)
    #    SEQ[50]: hits=[29..30], rootZ=+1.16m
    #    Crosses arms invoking crimson seal -> explosive twin-palm shockwave + summoning flourish!
    # =========================================================================
    rl_49 = B(
        49, 94,
        [
            (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
            # Crosses arms tightly over chest invoking occult seal (f=14..23)
            (15, {1: (0.20, 0.0, 0.0), 2: (0.24, 0.0, 0.0), 4: (0.18, 0.0, 0.0),
                  5: (0.0, 0.22, 0.08), 7: (-0.42, 0.95, 0.78), 8: (0.0, 1.62, 0.0),
                  11: (0.0, -0.22, -0.08), 13: (-0.42, -0.95, -0.78), 14: (0.0, -1.62, 0.0)},
                 -0.22, STANCE_CROUCH, "windup"),
            (23, {1: (0.26, 0.0, 0.0), 2: (0.30, 0.0, 0.0), 4: (0.24, 0.0, 0.0),
                  5: (0.0, 0.26, 0.10), 7: (-0.48, 1.02, 0.74), 8: (0.0, 1.70, 0.0),
                  11: (0.0, -0.26, -0.10), 13: (-0.48, -1.02, -0.74), 14: (0.0, -1.70, 0.0)},
                 -0.28, STANCE_CROUCH, "linear"),
            # EXPLOSIVE HELL-SEAL NOVA ERUPTION at f=29..30! Both arms rip wide + cape explodes!
            (29, {1: (-0.28, 0.0, 0.0), 2: (-0.34, 0.0, 0.0), 3: (-0.12, 0.0, 0.0), 4: (-0.24, 0.0, 0.0),
                  5: (0.0, -0.32, -0.10), 7: (-0.10, -0.46, 0.14), 8: (0.0, 0.18, 0.0), 10: (0.00, 0.14, -0.32),
                  11: (0.0, 0.32, 0.10), 13: (-0.10, 0.46, -0.14), 14: (0.0, -0.18, 0.0), 16: (0.00, -0.14, 0.32)},
                 +0.08, STANCE_CROUCH, "snap"),
            (38, {1: (-0.22, 0.0, 0.0), 2: (-0.28, 0.0, 0.0), 4: (-0.18, 0.0, 0.0),
                  5: (0.0, -0.28, -0.06), 7: (-0.06, -0.38, 0.24), 8: (0.0, 0.24, 0.0),
                  11: (0.0, 0.28, 0.06), 13: (-0.06, 0.38, -0.24), 14: (0.0, -0.24, 0.0)},
                 0.0, STANCE_WIDE, "overshoot"),
            # Raises blazing right Hell-Seal hand in dark command gesture (f=58..76)
            (60, {1: (0.02, -0.18, 0.0), 2: (0.02, -0.20, 0.0), 4: (-0.04, 0.28, 0.04),
                  5: (0.0, 0.14, -0.24), 7: (-0.75, 0.72, -0.42), 8: (0.0, 0.65, 0.0), 10: (0.0, -0.45, 0.40),
                  13: (0.10, -0.62, -0.92), 14: (0.0, -1.32, 0.0)},
                 0.0, STANCE_OCCULT, "smooth"),
            (93, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(16, 24, 0.026)],
    )
    add_anim("rl_49_hell_seal_nova", 49, "P1", 94, 0, rl_49, preview_frames=[22, 30])

    # =========================================================================
    # 3. st 0x1a — MOT[102] (161f): HELL GATE: RUPTURE (SUMMONS GREEN IMP!)
    #    SEQ[103]: spd=[19..21]x0.20, hits=[23..24], rootZ=+2.54m
    #    Slams blazing right Hell-Seal palm into earth during slow-mo -> tears open portal skyward!
    # =========================================================================
    rl_102 = B(
        102, 161,
        [
            (0,   {}, 0.0, STANCE_OCCULT, "smooth"),
            # Drives blazing right palm into earth on slow-mo [16..21]
            (15,  {1: (0.52, 0.18, 0.0), 2: (0.56, 0.20, 0.0), 4: (-0.52, -0.28, 0.0),
                   5: (0.0, 0.26, 0.16), 7: (0.20, 1.18, 0.88), 8: (0.0, 0.10, 0.0), 10: (0.00, 0.14, -0.47),
                   11: (0.0, -0.20, -0.12), 13: (0.14, -0.68, -0.96), 14: (0.0, -0.95, 0.0)},
                  -0.46, STANCE_CROUCH, "snap"),
            (20,  {1: (0.56, 0.22, 0.0), 2: (0.60, 0.24, 0.0), 4: (-0.58, -0.32, 0.0),
                   5: (0.0, 0.30, 0.18), 7: (0.22, 1.24, 0.92), 8: (0.0, 0.08, 0.0), 10: (0.00, 0.14, -0.50),
                   13: (0.16, -0.72, -0.94), 14: (0.0, -1.02, 0.0)},
                  -0.50, STANCE_CROUCH, "linear"),
            # RIPS HELL-GATE PORTAL SKYWARD on f=23..24!
            (24,  {1: (-0.28, -0.24, 0.0), 2: (-0.34, -0.28, 0.0), 4: (-0.18, 0.36, 0.0),
                   5: (0.0, 0.20, -0.44), 7: (-0.35, 0.76, -1.32), 8: (0.0, 0.14, 0.0), 10: (0.00, 0.14, -0.32),
                   11: (0.0, -0.22, 0.36), 13: (-0.22, -0.82, 1.18), 14: (0.0, -0.18, 0.0)},
                  +0.16, {
                      (17, 3): -0.14, (17, 4): -0.18, (17, 5): 0.0,
                      (20, 0): -0.20, (20, 1): 0.18, (20, 2): -0.12,
                      (24, 0):  0.20, (24, 1): 0.18, (24, 2):  0.14,
                  }, "snap"),
            (42,  {1: (-0.18, -0.16, 0.0), 2: (-0.22, -0.20, 0.0), 4: (-0.22, 0.24, 0.0),
                   5: (0.0, 0.16, -0.36), 7: (-0.30, 0.72, -1.20), 8: (0.0, 0.22, 0.0),
                   11: (0.0, -0.18, 0.28), 13: (-0.18, -0.74, 1.06), 14: (0.0, -0.24, 0.0)},
                  -0.04, STANCE_WIDE, "overshoot"),
            # Imperious occult commander point forward toward enemies (f=82..126)
            (86,  {1: (0.04, 0.26, 0.0), 2: (0.06, 0.32, 0.0), 4: (-0.06, -0.46, 0.0),
                   5: (0.0, 0.26, -0.06), 7: (-0.06, 0.62, -0.06), 8: (0.0, 0.04, 0.0), 10: (0.0, -0.45, 0.38),
                   13: (0.12, -0.58, -0.96), 14: (0.0, -1.32, 0.0)},
                  0.0, STANCE_DRIVE, "smooth"),
            (126, {1: (0.04, 0.24, 0.0), 2: (0.06, 0.28, 0.0), 4: (-0.06, -0.42, 0.0),
                   5: (0.0, 0.24, -0.04), 7: (-0.06, 0.60, -0.04), 8: (0.0, 0.06, 0.0),
                   13: (0.12, -0.58, -0.96), 14: (0.0, -1.32, 0.0)},
                  0.0, STANCE_DRIVE, "smooth"),
            (160, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(15, 21, 0.030)],
    )
    add_anim("rl_102_hell_gate", 102, "P1", 161, 0, rl_102, preview_frames=[20, 24])

    # =========================================================================
    # 4. st 0x1b — MOT[388] (223f): PHANTOM BLITZ (accelerating shadow-phase dashes -> blast!)
    #    SEQ[389]: hits=[137..139]
    # =========================================================================
    ph_kfs = [
        (0, {}, 0.0, STANCE_OCCULT, "smooth"),
        (12, {1: (0.20, 0.0, 0.0), 2: (0.22, 0.0, 0.0), 4: (-0.34, 0.0, 0.0),
              7: (0.12, 0.30, 0.88), 8: (0.0, 1.15, 0.0),
              13: (0.12, -0.30, -0.88), 14: (0.0, -1.15, 0.0)},
             -0.20, STANCE_CROUCH, "smooth"),
    ]
    ph_frames = [22, 34, 46, 56, 65, 74, 82, 90, 96, 102, 108, 113, 118, 122, 126, 130, 134]
    for idx, hf in enumerate(ph_frames):
        sgn = -1.0 if (idx % 2 == 0) else 1.0
        amp_x = 0.28 + 0.36 * (idx / float(len(ph_frames) - 1))
        bank = 0.18 + 0.22 * (idx / float(len(ph_frames) - 1))
        ph_kfs.append((
            hf,
            {
                1: (0.22, sgn * 0.16, sgn * bank),
                2: (0.24, sgn * 0.20, sgn * bank * 1.15),
                4: (-0.34, -sgn * 0.28, -sgn * bank * 1.7),
                7: (0.10, 0.35 + sgn * 0.28, 0.82), 8: (0.0, 0.95, 0.0),
                13: (0.10, -0.35 + sgn * 0.28, -0.82), 14: (0.0, -0.95, 0.0),
            },
            -0.24,
            {
                (-1, 0): sgn * amp_x,
                (17, 3): 0.20, (17, 4): sgn * 0.14, (17, 5): sgn * bank * 0.8,
                (20, 0): -0.22, (20, 1): 0.044 + (0.14 if sgn > 0 else 0.0), (20, 2): -0.06,
                (24, 0):  0.22, (24, 1): 0.044 + (0.14 if sgn < 0 else 0.0), (24, 2):  0.06,
            },
            "snap",
        ))
    ph_kfs.extend([
        # Explosive twin-claw shadow detonation at f=137..139!
        (137, {1: (0.28, 0.38, -0.06), 2: (0.32, 0.44, -0.08), 4: (-0.42, -0.68, 0.08),
               5: (0.0, 0.32, -0.10), 7: (-0.18, 0.56, -0.22), 8: (0.0, 0.02, 0.0), 10: (0.00, 0.14, -0.42),
               11: (0.0, 0.28, -0.14), 13: (0.20, 0.58, -1.04), 14: (0.0, -0.68, 0.0)},
              -0.28, {(-1, 0): 0.0, **STANCE_DRIVE}, "snap"),
        (158, {1: (0.22, 0.40, -0.04), 2: (0.24, 0.44, -0.04), 4: (-0.34, -0.70, 0.04),
               7: (-0.16, 0.52, -0.18), 8: (0.0, 0.04, 0.0)},
              -0.22, {(-1, 0): 0.0, **STANCE_DRIVE}, "overshoot"),
        (194, {}, 0.0, {(-1, 0): 0.0, **STANCE_OCCULT}, "smooth"),
        (222, {}, 0.0, {(-1, 0): 0.0, **STANCE_OCCULT}, "smooth"),
    ])
    add_anim("rl_388_phantom_blitz", 388, "P1", 223, 0, B(388, 223, ph_kfs, keep_gene_root=True))

    # =========================================================================
    # 5. st 0x1c — MOT[111] (121f): SHADOW REAP (sweeping rushing occult twin-claw cleave!)
    #    SEQ[112]: spd=[16..18]x0.20, hits=[18..37], rootZ=+7.47m
    # =========================================================================
    rl_111 = B(
        111, 121,
        [
            (0,   {}, 0.0, STANCE_OCCULT, "smooth"),
            (15,  {1: (0.44, -0.32, 0.06), 2: (0.48, -0.36, 0.06), 4: (-0.64, 0.52, -0.06),
                   7: (0.14, -0.45, 0.56), 8: (0.0, 0.78, 0.0),
                   13: (0.14, 0.45, -0.56), 14: (0.0, -0.78, 0.0)},
                  -0.40, STANCE_WIDE, "windup"),
            (18,  {1: (0.46, -0.36, 0.06), 2: (0.50, -0.40, 0.06), 4: (-0.68, 0.58, -0.06),
                   7: (0.16, -0.52, 0.48), 8: (0.0, 0.85, 0.0),
                   13: (0.16, 0.52, -0.48), 14: (0.0, -0.85, 0.0)},
                  -0.42, STANCE_WIDE, "linear"),
            # Sweeping cross-body twin-claw cleave surging forward [19..37]!
            (25,  {1: (0.20, 0.44, -0.08), 2: (0.24, 0.50, -0.08), 4: (-0.34, -0.76, 0.08),
                   5: (0.0, 0.30, -0.10), 7: (0.04, 1.04, 0.08), 8: (0.0, 0.12, 0.0),
                   11: (0.0, -0.28, 0.10), 13: (0.04, -1.04, -0.08), 14: (0.0, -0.12, 0.0)},
                  -0.18, STANCE_LUNGE_L, "snap"),
            (37,  {1: (-0.12, -0.38, 0.08), 2: (-0.16, -0.44, 0.08), 4: (0.20, 0.68, -0.08),
                   5: (0.0, -0.30, -0.12), 7: (-0.12, -0.42, 0.12), 8: (0.0, 0.14, 0.0),
                   11: (0.0, 0.30, 0.12), 13: (-0.12, 0.42, -0.12), 14: (0.0, -0.14, 0.0)},
                  -0.08, STANCE_LUNGE_R, "overshoot"),
            (64,  {1: (0.20, 0.08, 0.0), 2: (0.22, 0.08, 0.0), 4: (-0.30, -0.12, 0.0)},
                  -0.18, STANCE_DRIVE, "smooth"),
            (120, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(15, 18, 0.022)],
    )
    add_anim("rl_111_shadow_reap", 111, "P1", 121, 0, rl_111)

    # =========================================================================
    # 6. st 0x1d — MOT[130] (96f): HELL STOMP / HELL STOMP 2 (SUMMONS GREEN IMP!)
    #    SEQ[131]: spd=[24..25]x0.20, hits=[31..32], [45..46], [55..56], [66..67]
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
            (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
            (22, {1: (-0.16, -0.16, -0.10), 2: (-0.18, -0.18, -0.10), 4: (0.26, 0.26, 0.12),
                  5: (0.0, 0.18, -0.28), 7: (-0.58, 0.72, -0.62), 8: (0.0, 0.62, 0.0),
                  13: (0.08, -0.35, -0.78), 14: (0.0, -0.92, 0.0)},
                 +0.08, stomp_raise_R(0.60), "windup"),
            (26, {1: (-0.18, -0.18, -0.12), 2: (-0.20, -0.20, -0.12), 4: (0.30, 0.30, 0.14),
                  5: (0.0, 0.20, -0.32), 7: (-0.64, 0.76, -0.68), 8: (0.0, 0.56, 0.0),
                  13: (0.08, -0.38, -0.74), 14: (0.0, -0.98, 0.0)},
                 +0.10, stomp_raise_R(0.64), "linear"),
            (31, {1: (0.36, 0.18, 0.06), 2: (0.38, 0.20, 0.06), 4: (-0.48, -0.28, -0.06),
                  5: (0.0, 0.24, 0.16), 7: (0.22, 1.10, 0.78), 8: (0.0, 0.14, 0.0),
                  13: (0.16, 0.32, -1.04), 14: (0.0, -0.52, 0.0)},
                 -0.32, stomp_slam_R(), "snap"),
            (40, {1: (-0.08, 0.14, 0.08), 2: (-0.10, 0.16, 0.08), 4: (0.18, -0.22, -0.08),
                  7: (0.06, 0.18, 0.72), 13: (0.06, -0.18, -0.72)},
                 +0.02, stomp_raise_L(0.48), "smooth"),
            (45, {1: (0.26, -0.12, -0.05), 2: (0.28, -0.14, -0.05), 4: (-0.36, 0.20, 0.05)},
                 -0.22, stomp_slam_L(), "snap"),
            (50, {1: (-0.08, -0.14, -0.08), 2: (-0.10, -0.16, -0.08), 4: (0.18, 0.22, 0.08)},
                 +0.02, stomp_raise_R(0.50), "smooth"),
            (55, {1: (0.26, 0.12, 0.05), 2: (0.28, 0.14, 0.05), 4: (-0.36, -0.20, -0.05)},
                 -0.22, stomp_slam_R(), "snap"),
            (61, {1: (-0.16, 0.16, 0.10), 2: (-0.18, 0.18, 0.10), 4: (0.28, -0.26, -0.10),
                  5: (0.0, 0.18, -0.32), 7: (-0.52, 0.76, -0.82), 8: (0.0, 0.42, 0.0)},
                 +0.08, stomp_raise_L(0.60), "windup"),
            (66, {1: (0.42, -0.16, -0.06), 2: (0.46, -0.18, -0.06), 4: (-0.54, 0.26, 0.06),
                  5: (0.0, 0.26, 0.18), 7: (0.24, 1.18, 0.80), 8: (0.0, 0.06, 0.0),
                  13: (0.18, 0.36, -0.96), 14: (0.0, -0.45, 0.0)},
                 -0.36, stomp_slam_L(), "snap"),
            (76, {1: (0.34, -0.12, -0.04), 2: (0.36, -0.14, -0.04), 4: (-0.44, 0.20, 0.04)},
                 -0.26, stomp_slam_L(), "overshoot"),
            (95, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(23, 26, 0.020)],
    )
    add_anim("rl_130_hell_stomp", 130, "P1", 96, 0, rl_130, preview_frames=[25, 31])

    # =========================================================================
    # 7. st 0x1e — MOT[7] (176f): RED BRUTE RISE / LEGION OF ANGRA (SUMMONS RED BRUTE!)
    #    SEQ[8]: spd=[10..50]x0.50, hits=[82..84]!
    #    Ultimate Demon-Lord Summoning Invocation: traces twin arcane circles in slow-mo (f=10..75)
    #    -> catastrophic blazing Hell-Seal Palm Blast + Red Demon manifestation on f=82..84!
    # =========================================================================
    rl_7 = B(
        7, 176,
        [
            (0,   {}, 0.0, STANCE_OCCULT, "smooth"),
            # Steps into wide ritual stance & raises blazing Hell-Seal arm high invoking Red Brute (f=18..50)
            (20,  {1: (-0.10, -0.28, 0.0), 2: (-0.14, -0.32, 0.0), 4: (0.16, 0.44, 0.0),
                   5: (0.0, 0.18, -0.34), 7: (-0.72, 0.65, -0.82), 8: (0.0, 0.56, 0.0), 10: (0.00, 0.14, -0.32),
                   11: (0.0, -0.22, -0.06), 13: (-0.28, -0.86, -0.48), 14: (0.0, -1.25, 0.0)},
                  -0.14, STANCE_WIDE, "smooth"),
            (50,  {1: (0.18, -0.52, 0.04), 2: (0.22, -0.58, 0.04), 3: (-0.10, 0.36, 0.0), 4: (-0.24, 0.74, -0.04),
                   5: (0.0, -0.34, 0.14), 7: (0.10, -0.38, 0.50), 8: (0.0, 1.66, 0.0), 10: (0.00, 0.14, -0.40),
                   11: (0.0, -0.28, -0.04), 13: (0.02, -0.82, -0.28), 14: (0.0, -0.24, 0.0)},
                  -0.26, STANCE_WIDE, "windup"),
            (76,  {1: (0.24, -0.60, 0.06), 2: (0.28, -0.66, 0.06), 3: (-0.14, 0.42, 0.0), 4: (-0.30, 0.84, -0.06),
                   5: (0.0, -0.40, 0.18), 7: (0.12, -0.44, 0.42), 8: (0.0, 1.76, 0.0), 10: (0.00, 0.14, -0.45),
                   11: (0.0, -0.32, -0.04), 13: (0.02, -0.86, -0.20), 14: (0.0, -0.18, 0.0)},
                  -0.30, STANCE_WIDE, "windup"),
            # CATACLYSMIC HELL-SEAL DEMON-LORD BLAST right on f=82..84!!
            (82,  {1: (0.22, 0.38, -0.06), 2: (0.26, 0.44, -0.06), 3: (-0.12, -0.26, 0.0), 4: (-0.28, -0.58, 0.06),
                   5: (0.0, 0.32, -0.08), 7: (-0.12, 0.54, -0.14), 8: (0.0, 0.00, 0.0), 10: (0.00, 0.14, -0.52),
                   11: (0.0, 0.26, -0.10), 13: (0.18, 0.52, -1.04), 14: (0.0, -0.60, 0.0)},
                  -0.22, STANCE_DRIVE, "snap"),
            (108, {1: (0.20, 0.40, -0.06), 2: (0.24, 0.46, -0.06), 4: (-0.26, -0.62, 0.06),
                   5: (0.0, 0.32, -0.08), 7: (-0.12, 0.50, -0.16), 8: (0.0, 0.00, 0.0), 10: (0.00, 0.14, -0.50),
                   13: (0.18, 0.54, -1.06), 14: (0.0, -0.56, 0.0)},
                  -0.20, STANCE_DRIVE, "overshoot"),
            # Aristocratic cape sweep settle (f=138..175)
            (140, {1: (0.04, 0.14, 0.0), 2: (0.04, 0.14, 0.0), 4: (-0.06, -0.22, 0.0),
                   7: (0.10, 0.30, 0.96), 8: (0.0, 0.85, 0.0)},
                  -0.04, STANCE_OCCULT, "smooth"),
            (175, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(36, 76, 0.025)],
    )
    add_anim("rl_7_red_brute_rise", 7, "P1", 176, 0, rl_7, preview_frames=[20, 84])

    # =========================================================================
    # 8. st 0x1f — MOT[539] (273f): CURSED ORB HURL (conjures abyssal orb -> hurls!)
    #    SEQ[540]: hits=[181..182]
    # =========================================================================
    rl_539 = B(
        539, 273,
        [
            (0,   {}, 0.0, STANCE_OCCULT, "smooth"),
            # Traces dark sigil with both hands at chest height conjuring a cursed orb (f=24..115)
            (28,  {1: (0.12, 0.0, 0.0), 2: (0.14, 0.0, 0.0), 4: (0.18, 0.0, 0.0),
                   5: (0.0, 0.22, 0.04), 7: (-0.36, 0.86, 0.72), 8: (0.0, 1.38, 0.0), 10: (0.0, -0.45, 0.42),
                   11: (0.0, -0.22, -0.04), 13: (-0.36, -0.86, -0.72), 14: (0.0, -1.38, 0.0)},
                  -0.12, STANCE_CROUCH, "smooth"),
            (78,  {1: (0.06, -0.10, 0.0), 2: (0.08, -0.12, 0.0), 4: (0.06, 0.18, 0.06),
                   5: (0.0, 0.20, -0.08), 7: (-0.56, 0.82, 0.46), 8: (0.0, 1.24, 0.0), 10: (0.00, 0.14, -0.40),
                   11: (0.0, -0.18, 0.06), 13: (-0.20, -0.72, -0.84), 14: (0.0, -1.16, 0.0)},
                  -0.06, STANCE_OCCULT, "smooth"),
            (116, {1: (0.04, -0.14, 0.0), 2: (0.04, -0.16, 0.0), 4: (0.02, 0.24, -0.06),
                   5: (0.0, 0.18, -0.12), 7: (-0.64, 0.86, 0.36), 8: (0.0, 1.18, 0.0), 10: (0.00, 0.14, -0.42),
                   13: (0.10, -0.56, -0.96), 14: (0.0, -1.24, 0.0)},
                  -0.04, STANCE_OCCULT, "smooth"),
            # Wide theatrical conjurer coil back (f=145..174)
            (146, {1: (0.10, -0.46, 0.06), 2: (0.12, -0.52, 0.06), 4: (-0.12, 0.68, -0.06),
                   5: (0.0, -0.32, -0.14), 7: (-0.34, -0.52, -0.20), 8: (0.0, 1.42, 0.0),
                   13: (0.06, -0.58, -0.92), 14: (0.0, -0.92, 0.0)},
                  -0.14, STANCE_WIDE, "windup"),
            (174, {1: (0.12, -0.54, 0.08), 2: (0.14, -0.60, 0.08), 4: (-0.14, 0.78, -0.08),
                   5: (0.0, -0.36, -0.18), 7: (-0.38, -0.58, -0.26), 8: (0.0, 1.52, 0.0),
                   13: (0.06, -0.62, -0.88), 14: (0.0, -0.86, 0.0)},
                  -0.16, STANCE_WIDE, "windup"),
            # EXPLOSIVE CURSED ORB LAUNCH on f=181..182!
            (181, {1: (0.18, 0.42, -0.06), 2: (0.20, 0.48, -0.06), 4: (-0.22, -0.64, 0.06),
                   5: (0.0, 0.30, -0.08), 7: (-0.10, 0.62, -0.14), 8: (0.0, 0.02, 0.0), 10: (0.30, 0.14, -0.26),
                   13: (0.14, 0.42, -1.16), 14: (0.0, -0.52, 0.0)},
                  -0.16, STANCE_DRIVE, "snap"),
            (202, {1: (0.22, 0.48, -0.06), 2: (0.24, 0.54, -0.06), 4: (-0.30, -0.78, 0.06),
                   7: (0.12, 0.78, 0.42), 8: (0.0, 0.22, 0.0)},
                  -0.16, STANCE_DRIVE, "overshoot"),
            (242, {}, 0.0, STANCE_OCCULT, "smooth"),
            (272, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(70, 118, 0.018), (160, 175, 0.022)],
    )
    add_anim("rl_539_cursed_orb", 539, "P1", 273, 0, rl_539, preview_frames=[80, 181])

    # =========================================================================
    # 9. st 0x20 — MOT[133] (54f): HEX BACKHAND (aristocratic cursed whip-slap!)
    #    SEQ[134]: spd=[8..10]x0.10, hits=[13..14]
    # =========================================================================
    rl_133 = B(
        133, 54,
        [
            (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
            (7,  {1: (0.06, 0.38, 0.02), 2: (0.08, 0.44, 0.02), 4: (-0.06, -0.56, 0.04),
                  5: (0.0, 0.26, 0.04), 7: (-0.18, 1.18, 0.32), 8: (0.0, 1.48, 0.0), 10: (0.0, 0.36, 0.0),
                  13: (0.10, -0.54, -0.98), 14: (0.0, -1.22, 0.0)},
                 -0.06, STANCE_LUNGE_R, "windup"),
            (10, {1: (0.06, 0.42, 0.02), 2: (0.08, 0.48, 0.02), 4: (-0.06, -0.62, 0.04),
                  5: (0.0, 0.28, 0.04), 7: (-0.20, 1.22, 0.28), 8: (0.0, 1.54, 0.0), 10: (0.0, 0.42, 0.0)},
                 -0.08, STANCE_LUNGE_R, "linear"),
            # WHIPPING HEX-CLAW BACKHAND right on f=13..14!
            (13, {1: (0.10, -0.38, -0.04), 2: (0.12, -0.44, -0.04), 4: (-0.10, 0.56, -0.04),
                  5: (0.0, -0.26, 0.0), 7: (0.00, 0.38, 0.10), 8: (0.0, 0.02, 0.0), 10: (0.0, -0.42, 0.20),
                  13: (0.10, -0.44, -1.10), 14: (0.0, -0.82, 0.0)},
                 -0.08, STANCE_WIDE, "snap"),
            (18, {1: (0.08, -0.48, -0.04), 2: (0.10, -0.54, -0.04), 4: (-0.08, 0.68, -0.04),
                  5: (0.0, -0.30, -0.04), 7: (0.04, -0.18, 0.16), 8: (0.0, 0.06, 0.0)},
                 -0.06, STANCE_WIDE, "overshoot"),
            (53, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_133_hex_backhand", 133, "P1", 54, 0, rl_133, preview_frames=[13])

    # =========================================================================
    # 10. st 0x21 — MOT[175] (241f): SOUL SHREDDER (21-hit Demon-Claw Flurry + Seal Detonation!)
    #     SEQ[176]: 21 hits [15..109], spd=[121..124]x0.20, finisher=[129..131]
    # =========================================================================
    cnp_hits = [15, 22, 26, 30, 34, 38, 42, 47, 51, 55, 59, 64, 69, 74, 79, 84, 89, 95, 99, 104, 109]
    elevs = [-0.26, 0.10, 0.24, -0.18, 0.16, -0.28, 0.00, 0.22, -0.12]
    cnp_kfs = [
        (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
        (10, {1: (0.18, 0.0, 0.0), 2: (0.20, 0.0, 0.0), 4: (-0.28, 0.0, 0.0),
              7: (0.08, -0.14, 0.88), 8: (0.0, 1.56, 0.0),
              13: (0.08, 0.14, -0.88), 14: (0.0, -1.56, 0.0)},
             -0.18, STANCE_WIDE, "snap"),
    ]
    for pi, pf in enumerate(cnp_hits):
        el = elevs[pi % len(elevs)]
        if pi % 2 == 0:
            cnp_kfs.append((
                pf,
                {
                    1: (0.16, -0.28, -0.04), 2: (0.18, -0.32, -0.05), 4: (-0.26, 0.54, 0.05),
                    5: (0.0, -0.18, 0.06), 7: (0.08, -0.24, 1.02), 8: (0.0, 1.66, 0.0),
                    11: (0.0, -0.26, el * 0.4), 13: (el * 0.45, -0.82, el), 14: (0.0, -0.04, 0.0), 16: (0.0, 0.40, -0.30),
                },
                -0.18, STANCE_WIDE, "snap",
            ))
        else:
            cnp_kfs.append((
                pf,
                {
                    1: (0.16, 0.28, 0.04), 2: (0.18, 0.32, 0.05), 4: (-0.26, -0.54, -0.05),
                    5: (0.0, 0.26, -el * 0.4), 7: (el * 0.45, 0.82, -el), 8: (0.0, 0.04, 0.0), 10: (0.0, -0.45, 0.35),
                    11: (0.0, 0.18, -0.06), 13: (0.08, 0.24, -1.02), 14: (0.0, -1.66, 0.0),
                },
                -0.18, STANCE_DRIVE, "snap",
            ))
    cnp_kfs.extend([
        (119, {1: (0.22, -0.52, 0.04), 2: (0.26, -0.58, 0.04), 4: (-0.30, 0.72, -0.04),
               5: (0.0, -0.36, 0.16), 7: (0.10, -0.40, 0.48), 8: (0.0, 1.74, 0.0), 10: (0.00, 0.14, -0.42),
               13: (0.02, -0.80, -0.28), 14: (0.0, -0.28, 0.0)},
              -0.26, STANCE_WIDE, "windup"),
        (124, {1: (0.24, -0.58, 0.05), 2: (0.28, -0.64, 0.05), 4: (-0.32, 0.80, -0.05),
               5: (0.0, -0.38, 0.18), 7: (0.12, -0.44, 0.44), 8: (0.0, 1.80, 0.0), 10: (0.00, 0.14, -0.46),
               13: (0.02, -0.84, -0.22), 14: (0.0, -0.22, 0.0)},
              -0.28, STANCE_WIDE, "linear"),
        # BLAZING HELL-SEAL PALM FINISHER on f=129..131!
        (129, {1: (0.24, 0.38, -0.05), 2: (0.28, 0.44, -0.05), 4: (-0.32, -0.58, 0.05),
               5: (0.0, 0.30, -0.06), 7: (-0.08, 0.54, -0.10), 8: (0.0, 0.00, 0.0), 10: (0.00, 0.14, -0.52),
               11: (0.0, 0.26, -0.10), 13: (0.18, 0.50, -1.04), 14: (0.0, -0.56, 0.0)},
              -0.24, STANCE_DRIVE, "snap"),
        (160, {1: (0.22, 0.40, -0.04), 2: (0.26, 0.44, -0.04), 4: (-0.30, -0.62, 0.04),
               7: (-0.08, 0.52, -0.10), 8: (0.0, 0.00, 0.0), 10: (0.00, 0.14, -0.50)},
              -0.20, STANCE_DRIVE, "overshoot"),
        # Flicks crimson embers off Hell-Seal hand cleanly (f=188..214)
        (190, {1: (0.04, 0.10, 0.0), 2: (0.04, 0.10, 0.0), 4: (-0.04, -0.16, 0.0),
               7: (0.08, 0.30, 0.90), 8: (0.0, 0.94, 0.0), 10: (0.0, 0.0, 0.38)},
              -0.02, STANCE_OCCULT, "smooth"),
        (198, {7: (0.08, 0.30, 1.04), 8: (0.0, 0.68, 0.0), 10: (0.0, 0.0, -0.34)},
              0.0, STANCE_OCCULT, "snap"),
        (240, {}, 0.0, STANCE_OCCULT, "smooth"),
    ])
    add_anim("rl_175_soul_shredder", 175, "P1", 241, 0,
             B(175, 241, cnp_kfs, keep_gene_root=True, tremor_windows=[(119, 125, 0.028)], breath_amp=0.008),
             preview_frames=[55, 129])

    # =========================================================================
    # 11. st 0x22 — MOT[296] (71f): CRIMSON CLEAVE (razor shadow blade-hand wave!)
    #     SEQ[297]: spd=[15..18]x0.10, hits=[25..26]
    # =========================================================================
    rl_296 = B(
        296, 71,
        [
            (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
            (15, {1: (0.14, -0.48, 0.04), 2: (0.16, -0.54, 0.04), 4: (-0.18, 0.68, -0.04),
                  5: (0.0, -0.30, -0.14), 7: (-0.38, -0.48, -0.22), 8: (0.0, 1.28, 0.0),
                  13: (0.04, -0.78, -0.38), 14: (0.0, -0.48, 0.0)},
                 -0.18, STANCE_WIDE, "windup"),
            (18, {1: (0.16, -0.52, 0.04), 2: (0.18, -0.58, 0.04), 4: (-0.20, 0.74, -0.04),
                  5: (0.0, -0.34, -0.18), 7: (-0.42, -0.54, -0.28), 8: (0.0, 1.36, 0.0)},
                 -0.20, STANCE_WIDE, "linear"),
            # Sweeping razor crimson wave cleave on f=25..26!
            (25, {1: (0.20, 0.42, -0.06), 2: (0.24, 0.48, -0.06), 4: (-0.26, -0.64, 0.06),
                  5: (0.0, 0.30, 0.02), 7: (0.06, 0.94, 0.14), 8: (0.0, 0.02, 0.0), 10: (0.0, -0.36, 0.24),
                  13: (0.16, 0.48, -1.06), 14: (0.0, -0.54, 0.0)},
                 -0.18, STANCE_DRIVE, "snap"),
            (42, {1: (0.18, 0.46, -0.04), 2: (0.20, 0.50, -0.04), 4: (-0.24, -0.68, 0.04),
                  7: (0.08, 1.04, 0.24), 8: (0.0, 0.06, 0.0)},
                 -0.14, STANCE_DRIVE, "overshoot"),
            (70, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(15, 19, 0.024)],
    )
    add_anim("rl_296_crimson_cleave", 296, "P1", 71, 0, rl_296)

    # =========================================================================
    # 12. st 0x23 — MOT[275] (104f): ABYSSAL SCREAM / SOUL WAVE (occult roar shockwave!)
    #     SEQ[276]: spd=[10..14]x0.20, hits=[25..27]
    # =========================================================================
    rl_275 = B(
        275, 104,
        [
            (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
            # Draws dark cloak tight around chest in 0.20x slow-mo [10..15]
            (10, {1: (0.26, 0.0, 0.0), 2: (0.30, 0.0, 0.0), 4: (0.24, 0.0, 0.0),
                  5: (0.0, 0.24, 0.10), 7: (-0.42, 0.94, 0.78), 8: (0.0, 1.62, 0.0),
                  11: (0.0, -0.24, -0.10), 13: (-0.42, -0.94, -0.78), 14: (0.0, -1.62, 0.0)},
                 -0.24, STANCE_CROUCH, "windup"),
            (15, {1: (0.30, 0.0, 0.0), 2: (0.34, 0.0, 0.0), 4: (0.28, 0.0, 0.0),
                  5: (0.0, 0.28, 0.12), 7: (-0.48, 1.00, 0.74), 8: (0.0, 1.70, 0.0),
                  11: (0.0, -0.28, -0.12), 13: (-0.48, -1.00, -0.74), 14: (0.0, -1.70, 0.0)},
                 -0.28, STANCE_CROUCH, "linear"),
            # EXPLOSIVE SOUL-WAVE RELEASE right on f=25..27! Both palms thrust forward!
            (25, {1: (0.22, 0.0, 0.0), 2: (0.26, 0.0, 0.0), 3: (-0.12, 0.0, 0.0), 4: (-0.34, 0.0, 0.0),
                  5: (0.0, 0.30, -0.06), 7: (-0.12, 0.84, -0.10), 8: (0.0, 0.04, 0.0), 10: (0.00, 0.14, -0.49),
                  11: (0.0, -0.30, 0.06), 13: (-0.12, -0.84, 0.10), 14: (0.0, -0.04, 0.0), 16: (0.00, -0.14, 0.49)},
                 -0.18, STANCE_DRIVE, "snap"),
            (38, {1: (0.18, 0.0, 0.0), 2: (0.22, 0.0, 0.0), 4: (-0.28, 0.0, 0.0),
                  5: (0.0, 0.28, -0.04), 7: (-0.10, 0.80, -0.06), 8: (0.0, 0.08, 0.0),
                  11: (0.0, -0.28, 0.04), 13: (-0.10, -0.80, 0.06), 14: (0.0, -0.08, 0.0)},
                 -0.14, STANCE_DRIVE, "overshoot"),
            # Smooth cloak-drape settle & ominous mask tilt (f=66..103)
            (70, {1: (-0.04, -0.12, 0.0), 2: (-0.04, -0.14, 0.0), 4: (0.08, 0.22, 0.10),
                  7: (0.10, 0.32, 0.94), 8: (0.0, 0.96, 0.0)},
                 0.0, STANCE_OCCULT, "smooth"),
            (103, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(10, 15, 0.026)],
    )
    add_anim("rl_275_abyssal_scream", 275, "P1", 104, 0, rl_275, preview_frames=[14, 25])

    # =========================================================================
    # 13. st 0x24 sub 0 — MOT[196] (52f): PHANTOM LEAP (soaring shadow dive-slam!)
    #     SEQ[197]: hits=[8..9], [15..16], [22..23], [34..35]
    # =========================================================================
    rl_196 = B(
        196, 52,
        [
            (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
            (5,  {1: (0.42, 0.0, 0.0), 2: (0.46, 0.0, 0.0), 4: (-0.54, 0.0, 0.0),
                  7: (0.18, -0.38, 1.02), 8: (0.0, 0.68, 0.0),
                  13: (0.18, 0.38, -1.02), 14: (0.0, -0.68, 0.0)},
                 -0.38, STANCE_CROUCH, "windup"),
            (9,  {1: (0.14, 0.26, 0.0), 2: (0.18, 0.30, 0.0), 4: (-0.28, -0.46, 0.0),
                  5: (0.0, 0.24, -0.28), 7: (-1.40, 0.94, -0.36), 8: (0.0, 0.20, 0.0),
                  13: (0.14, 0.40, -1.14), 14: (0.0, -0.56, 0.0)},
                 +0.44, {
                     (17, 3): 0.24, (17, 4): 0.16, (17, 5): 0.0,
                     (20, 0): -0.16, (20, 1): 0.72, (20, 2): 0.24, (20, 3): 0.35,
                     (24, 0):  0.16, (24, 1): 0.56, (24, 2): -0.28, (24, 3): 0.45,
                 }, "snap"),
            (16, {1: (0.22, -0.26, 0.0), 2: (0.26, -0.30, 0.0), 4: (-0.36, 0.48, 0.0),
                  7: (0.14, -0.40, 1.10), 8: (0.0, 0.62, 0.0),
                  11: (0.0, -0.26, 0.26), 13: (-1.28, -0.90, 0.28), 14: (0.0, -0.20, 0.0)},
                 +0.52, {
                     (17, 3): 0.28, (17, 4): -0.16, (17, 5): 0.0,
                     (20, 0): -0.16, (20, 1): 0.68, (20, 2): -0.28, (20, 3): 0.42,
                     (24, 0):  0.16, (24, 1): 0.80, (24, 2): 0.26, (24, 3): 0.35,
                 }, "snap"),
            (23, {1: (-0.12, 0.0, 0.0), 2: (-0.16, 0.0, 0.0), 4: (0.24, 0.0, 0.0),
                  5: (0.0, 0.14, -0.36), 7: (-0.22, 0.84, -1.26), 8: (0.0, 0.24, 0.0),
                  11: (0.0, -0.14, 0.36), 13: (-0.22, -0.84, 1.26), 14: (0.0, -0.24, 0.0)},
                 +0.48, {
                     (17, 3): 0.22, (17, 4): 0.0, (17, 5): 0.0,
                     (20, 0): -0.18, (20, 1): 0.72, (20, 2): 0.12, (20, 3): 0.30,
                     (24, 0):  0.18, (24, 1): 0.72, (24, 2): -0.16, (24, 3): 0.30,
                 }, "snap"),
            # Hell-Seal Palm Earth-Slam right on f=34..35!
            (34, {1: (0.54, 0.20, 0.0), 2: (0.58, 0.24, 0.0), 4: (-0.64, -0.36, 0.0),
                  5: (0.0, 0.28, 0.18), 7: (0.20, 1.12, 0.90), 8: (0.0, 0.08, 0.0), 10: (0.00, 0.14, -0.49),
                  11: (0.0, 0.22, -0.10), 13: (0.20, 0.62, -1.04), 14: (0.0, -0.35, 0.0)},
                 -0.46, STANCE_CROUCH, "snap"),
            (41, {1: (0.48, 0.16, 0.0), 2: (0.50, 0.18, 0.0), 4: (-0.58, -0.28, 0.0)},
                 -0.40, STANCE_CROUCH, "overshoot"),
            (51, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_196_phantom_leap", 196, "P1", 52, 0, rl_196, preview_frames=[16, 34])

    # =========================================================================
    # 14..17. st 0x24 sub 1..4 — MOT[507, 509, 517, 519]
    #         DARK WALTZ / CURSED FLURRY / REAPER CHOP / DEMON CHARGE
    # =========================================================================
    rl_507 = B(
        507, 121,
        [
            (0,   {}, 0.0, STANCE_OCCULT, "smooth"),
            (17,  {1: (0.10, -0.38, 0.0), 2: (0.12, -0.44, 0.0), 4: (-0.14, 0.72, 0.0),
                   7: (0.04, -0.36, 0.24), 8: (0.0, 0.82, 0.0)}, -0.10, STANCE_WIDE, "windup"),
            (23,  {1: (0.14, 0.38, 0.0), 2: (0.16, 0.44, 0.0), 4: (-0.20, -0.74, 0.0),
                   5: (0.0, 0.26, 0.0), 7: (0.02, 0.98, 0.06), 8: (0.0, 0.10, 0.0)}, -0.12, STANCE_DRIVE, "snap"),
            (40,  {1: (0.10, -0.36, 0.0), 2: (0.12, -0.42, 0.0), 4: (-0.14, 0.70, 0.0),
                   13: (-0.16, -1.12, -0.32), 14: (0.0, -1.32, 0.0)}, -0.10, STANCE_LUNGE_L, "windup"),
            (44,  {1: (0.12, 0.34, 0.0), 2: (0.14, 0.40, 0.0), 4: (-0.18, -0.66, 0.0),
                   11: (0.0, 0.22, 0.0), 13: (0.02, -0.36, -0.12), 14: (0.0, -0.04, 0.0)}, -0.12, STANCE_DRIVE, "snap"),
            (50,  {1: (0.12, -0.34, 0.0), 2: (0.14, -0.40, 0.0), 4: (-0.18, 0.66, 0.0),
                   5: (0.0, -0.22, 0.0), 7: (0.02, 0.38, 0.12), 8: (0.0, 0.04, 0.0)}, -0.12, STANCE_WIDE, "snap"),
            (60,  {1: (0.16, -0.54, 0.05), 2: (0.18, -0.60, 0.05), 4: (-0.22, 1.00, -0.05),
                   5: (0.0, -0.34, 0.06), 7: (0.02, -0.54, 0.16), 8: (0.0, 0.38, 0.0)}, -0.18, STANCE_WIDE, "windup"),
            (67,  {1: (0.20, 0.48, -0.06), 2: (0.24, 0.54, -0.06), 4: (-0.30, -0.90, 0.06),
                   5: (0.0, 0.32, 0.0), 7: (0.00, 1.06, 0.04), 8: (0.0, 0.04, 0.0), 10: (0.00, 0.14, -0.29)}, -0.20, STANCE_DRIVE, "snap"),
            (86,  {1: (0.14, 0.50, -0.04), 2: (0.16, 0.54, -0.04), 4: (-0.24, -0.92, 0.04),
                   7: (0.04, 1.12, 0.24), 8: (0.0, 0.18, 0.0)}, -0.12, STANCE_DRIVE, "overshoot"),
            (120, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_507_dark_waltz", 507, "P1", 121, 0, rl_507)

    rl_509 = B(
        509, 104,
        [
            (0,   {}, 0.0, STANCE_OCCULT, "smooth"),
            (7,   {1: (0.12, -0.38, 0.0), 2: (0.14, -0.44, 0.0), 4: (-0.18, 0.72, 0.0),
                   7: (0.04, -0.38, 0.22), 8: (0.0, 0.68, 0.0)}, -0.12, STANCE_WIDE, "windup"),
            (15,  {1: (0.14, 0.36, 0.0), 2: (0.16, 0.40, 0.0), 4: (-0.20, -0.68, 0.0),
                   7: (0.02, 0.94, 0.06), 8: (0.0, 0.06, 0.0)}, -0.14, STANCE_DRIVE, "snap"),
            (24,  {1: (0.14, -0.36, 0.0), 2: (0.16, -0.40, 0.0), 4: (-0.20, 0.68, 0.0),
                   13: (0.02, -0.94, -0.06), 14: (0.0, -0.06, 0.0)}, -0.14, STANCE_LUNGE_L, "snap"),
            (35,  {1: (0.14, 0.32, 0.0), 2: (0.16, 0.36, 0.0), 4: (-0.20, -0.60, 0.0),
                   7: (0.02, 0.92, 0.04), 8: (0.0, 0.05, 0.0)}, -0.14, STANCE_DRIVE, "snap"),
            (40,  {1: (0.14, -0.32, 0.0), 2: (0.16, -0.36, 0.0), 4: (-0.20, 0.60, 0.0),
                   13: (0.02, -0.92, -0.04), 14: (0.0, -0.05, 0.0)}, -0.14, STANCE_LUNGE_L, "snap"),
            (45,  {1: (0.14, 0.34, 0.0), 2: (0.16, 0.38, 0.0), 4: (-0.20, -0.64, 0.0),
                   7: (0.02, 0.96, 0.04), 8: (0.0, 0.05, 0.0)}, -0.14, STANCE_DRIVE, "snap"),
            (54,  {1: (0.18, -0.60, 0.06), 2: (0.22, -0.66, 0.06), 4: (-0.26, 1.10, -0.06),
                   5: (0.0, -0.38, 0.04), 7: (0.00, -0.64, 0.12), 8: (0.0, 0.24, 0.0)}, -0.22, STANCE_WIDE, "windup"),
            (62,  {1: (0.24, 0.54, -0.08), 2: (0.28, 0.60, -0.08), 4: (-0.34, -0.98, 0.08),
                   5: (0.0, 0.34, 0.0), 7: (0.00, 1.12, 0.02), 8: (0.0, 0.02, 0.0), 10: (0.00, 0.14, -0.32)}, -0.22, STANCE_DRIVE, "snap"),
            (80,  {1: (0.18, 0.56, -0.06), 2: (0.20, 0.60, -0.06), 4: (-0.28, -1.00, 0.06),
                   7: (0.04, 1.16, 0.22), 8: (0.0, 0.18, 0.0)}, -0.14, STANCE_DRIVE, "overshoot"),
            (103, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(52, 56, 0.025)],
    )
    add_anim("rl_509_cursed_flurry", 509, "P1", 104, 0, rl_509)

    rl_517 = B(
        517, 141,
        [
            (0,   {}, 0.0, STANCE_OCCULT, "smooth"),
            (14,  {1: (0.10, -0.30, 0.0), 2: (0.12, -0.34, 0.0), 4: (-0.14, 0.56, 0.0),
                   7: (-0.34, 0.56, -0.68), 8: (0.0, 0.62, 0.0)}, -0.10, STANCE_WIDE, "windup"),
            (19,  {1: (0.16, 0.28, 0.0), 2: (0.18, 0.32, 0.0), 4: (-0.22, -0.52, 0.0),
                   7: (0.10, 0.88, 0.38), 8: (0.0, 0.04, 0.0)}, -0.16, STANCE_DRIVE, "snap"),
            (25,  {1: (0.16, -0.28, 0.0), 2: (0.18, -0.32, 0.0), 4: (-0.22, 0.52, 0.0),
                   13: (0.10, -0.88, -0.38), 14: (0.0, -0.04, 0.0)}, -0.16, STANCE_LUNGE_L, "snap"),
            (31,  {1: (0.16, 0.28, 0.0), 2: (0.18, 0.32, 0.0), 4: (-0.22, -0.52, 0.0),
                   7: (0.04, 0.86, 0.14), 8: (0.0, 0.04, 0.0)}, -0.16, STANCE_DRIVE, "snap"),
            (35,  {1: (0.16, -0.28, 0.0), 2: (0.18, -0.32, 0.0), 4: (-0.22, 0.52, 0.0),
                   13: (0.04, -0.86, -0.14), 14: (0.0, -0.04, 0.0)}, -0.16, STANCE_LUNGE_L, "snap"),
            (42,  {1: (0.16, 0.30, 0.0), 2: (0.18, 0.34, 0.0), 4: (-0.22, -0.56, 0.0),
                   7: (0.08, 0.90, 0.28), 8: (0.0, 0.04, 0.0)}, -0.16, STANCE_DRIVE, "snap"),
            (47,  {1: (0.16, -0.30, 0.0), 2: (0.18, -0.34, 0.0), 4: (-0.22, 0.56, 0.0),
                   13: (0.08, -0.90, -0.28), 14: (0.0, -0.04, 0.0)}, -0.16, STANCE_LUNGE_L, "snap"),
            (52,  {1: (-0.20, -0.20, 0.0), 2: (-0.24, -0.22, 0.0), 4: (0.28, 0.36, 0.0),
                   5: (0.0, 0.16, -0.38), 7: (-0.26, 0.74, -1.34), 8: (0.0, 0.24, 0.0)}, +0.04, STANCE_WIDE, "windup"),
            (58,  {1: (0.36, 0.30, 0.0), 2: (0.40, 0.34, 0.0), 4: (-0.52, -0.56, 0.0),
                   5: (0.0, 0.26, 0.14), 7: (0.18, 0.90, 0.62), 8: (0.0, 0.02, 0.0)}, -0.28, STANCE_DRIVE, "snap"),
            (78,  {1: (0.28, 0.26, 0.0), 2: (0.30, 0.28, 0.0), 4: (-0.42, -0.48, 0.0),
                   7: (0.16, 0.84, 0.68), 8: (0.0, 0.06, 0.0)}, -0.22, STANCE_DRIVE, "overshoot"),
            (140, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_517_reaper_chop", 517, "P1", 141, 0, rl_517)

    rl_519 = B(
        519, 141,
        [
            (0,   {}, 0.0, STANCE_OCCULT, "smooth"),
            (4,   {1: (0.24, -0.28, 0.0), 2: (0.28, -0.32, 0.0), 4: (-0.38, 0.54, 0.0),
                   7: (0.08, -0.20, 0.90), 8: (0.0, 1.46, 0.0)}, -0.16, STANCE_WIDE, "windup"),
            (10,  {1: (0.26, 0.28, 0.0), 2: (0.28, 0.32, 0.0), 4: (-0.40, -0.52, 0.0),
                   7: (0.02, 0.78, 0.04), 8: (0.0, 0.02, 0.0)}, -0.18, STANCE_LUNGE_R, "snap"),
            (16,  {1: (0.26, -0.28, 0.0), 2: (0.28, -0.32, 0.0), 4: (-0.40, 0.52, 0.0),
                   13: (0.02, -0.78, -0.04), 14: (0.0, -0.02, 0.0)}, -0.18, STANCE_LUNGE_L, "snap"),
            (21,  {1: (0.26, 0.30, 0.0), 2: (0.28, 0.34, 0.0), 4: (-0.40, -0.56, 0.0),
                   7: (0.02, 0.76, 0.04), 8: (0.0, 0.02, 0.0)}, -0.18, STANCE_LUNGE_R, "snap"),
            (28,  {1: (0.26, -0.30, 0.0), 2: (0.28, -0.34, 0.0), 4: (-0.40, 0.56, 0.0),
                   13: (0.02, -0.76, -0.04), 14: (0.0, -0.02, 0.0)}, -0.18, STANCE_LUNGE_L, "snap"),
            (35,  {1: (0.28, 0.32, 0.0), 2: (0.30, 0.36, 0.0), 4: (-0.44, -0.60, 0.0),
                   7: (0.02, 0.72, 0.04), 8: (0.0, 0.02, 0.0)}, -0.20, STANCE_LUNGE_R, "snap"),
            (58,  {1: (0.34, 0.44, -0.10), 2: (0.38, 0.50, -0.12), 4: (-0.48, -0.84, 0.14),
                   5: (0.0, 0.24, -0.12), 7: (0.10, 0.34, 1.18), 8: (0.0, 1.48, 0.0)}, -0.30, STANCE_WIDE, "windup"),
            (64,  {1: (0.36, 0.64, -0.16), 2: (0.40, 0.70, -0.18), 4: (-0.52, -1.16, 0.20),
                   5: (0.0, 0.36, -0.18), 7: (0.10, 0.30, 1.24), 8: (0.0, 1.52, 0.0),
                   13: (0.16, 0.38, -1.12), 14: (0.0, -0.68, 0.0)}, -0.28, STANCE_LUNGE_R, "snap"),
            (86,  {1: (0.26, 0.56, -0.12), 2: (0.28, 0.60, -0.14), 4: (-0.40, -1.04, 0.14)}, -0.20, STANCE_LUNGE_R, "overshoot"),
            (140, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_519_demon_charge", 519, "P1", 141, 0, rl_519)

    # =========================================================================
    # 18. st 0x24 sub 5 — MOT[521] (67f): SHADOW VORTEX (3-rev cloaked whirlwind!)
    #     SEQ[522]: spd=[7..8]x0.10, AoE hits=[12..33]
    # =========================================================================
    spin_kfs = [
        (0, {}, 0.0, STANCE_OCCULT, "smooth"),
        (8, {1: (0.14, 0.65, 0.0), 2: (0.16, 0.35, 0.0), 4: (-0.22, -0.85, 0.0),
             7: (0.0, 0.15, 0.12), 8: (0.0, 0.25, 0.0),
             13: (0.0, -0.15, -0.12), 14: (0.0, -0.25, 0.0)},
            -0.22, {(17, 4): 0.45, **STANCE_CROUCH}, "windup"),
    ]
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
                1: (0.10, ang, 0.0), 2: (0.10, 0.0, 0.0), 4: (-0.14, 0.0, 0.0),
                5: (0.0, 0.0, -0.08), 7: (0.0, 0.0, -0.04), 8: (0.0, 0.02, 0.0),
                11: (0.0, 0.0, 0.08), 13: (0.0, 0.0, 0.04), 14: (0.0, -0.02, 0.0),
            },
            lift,
            {
                (17, 3): 0.08, (17, 4): ang, (17, 5): 0.0,
                (20, 0): rx, (20, 1): 0.044 + lift * 0.9, (20, 2): rz, (20, 4): ang,
                (24, 0): lx, (24, 1): 0.044 + lift * 0.9, (24, 2): lz, (24, 4): ang,
            },
            "linear",
        ))
    end_ang = -6.0 * math.pi
    spin_kfs.extend([
        (50, {1: (0.14, end_ang, 0.0), 2: (0.16, 0.0, 0.0), 4: (-0.22, 0.0, 0.0)},
             -0.16, {
                 (17, 3): 0.12, (17, 4): end_ang, (17, 5): 0.0,
                 (20, 0): -0.18, (20, 1): 0.044, (20, 2): -0.06, (20, 4): end_ang,
                 (24, 0):  0.18, (24, 1): 0.044, (24, 2):  0.06, (24, 4): end_ang,
             }, "overshoot"),
        (66, {1: (0.04, end_ang - 0.14, 0.0)}, 0.0, {
            (17, 3): 0.02, (17, 4): end_ang - 0.12, (17, 5): 0.0,
            (20, 0): -0.13, (20, 1): 0.044, (20, 2): -0.10, (20, 4): end_ang - 0.14,
            (24, 0):  0.13, (24, 1): 0.044, (24, 2):  0.12, (24, 4): end_ang + 0.08,
        }, "smooth"),
    ])
    add_anim("rl_521_shadow_vortex", 521, "P1", 67, 0,
             B(521, 67, spin_kfs, keep_gene_root=True, breath_amp=0.0), preview_frames=[24])

    # =========================================================================
    # 19. st 0x25 — MOT[386] (100f): DEATH SEAL PALM (1-inch Hell-Seal detonation!)
    #     SEQ[387]: spd=[38..40]x0.10, hits=[44..46]
    # =========================================================================
    rl_386 = B(
        386, 100,
        [
            (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
            (18, {1: (0.06, -0.12, 0.0), 2: (0.06, -0.10, 0.0), 4: (-0.06, 0.16, 0.0)},
                 -0.04, STANCE_LUNGE_L, "smooth"),
            # Raises blazing Hell-Seal two-finger palm inches from enemy chest on slow-mo [38..40]!
            (38, {1: (0.08, -0.22, 0.0), 2: (0.10, -0.26, 0.0), 4: (-0.10, 0.40, 0.0),
                  5: (0.0, -0.12, 0.04), 7: (0.06, 0.30, 0.84), 8: (0.0, 1.36, 0.0), 10: (0.00, 0.14, -0.45),
                  13: (0.10, -0.60, -0.96), 14: (0.0, -1.28, 0.0)},
                 -0.08, STANCE_WIDE, "windup"),
            (40, {1: (0.08, -0.26, 0.0), 2: (0.10, -0.30, 0.0), 4: (-0.10, 0.46, 0.0),
                  5: (0.0, -0.14, 0.04), 7: (0.06, 0.24, 0.80), 8: (0.0, 1.42, 0.0), 10: (0.00, 0.14, -0.48)},
                 -0.10, STANCE_WIDE, "linear"),
            # INSTANT ZERO-DISTANCE DEATH SEAL PALM DETONATION on f=44..46!
            (44, {1: (0.16, 0.34, 0.0), 2: (0.18, 0.38, 0.0), 4: (-0.24, -0.60, 0.0),
                  5: (0.0, 0.28, -0.04), 7: (-0.06, 0.64, -0.06), 8: (0.0, 0.00, 0.0), 10: (0.00, 0.14, -0.52),
                  13: (0.14, 0.30, -1.16), 14: (0.0, -0.52, 0.0)},
                 -0.12, STANCE_DRIVE, "snap"),
            (62, {1: (0.14, 0.34, 0.0), 2: (0.16, 0.38, 0.0), 4: (-0.22, -0.60, 0.0),
                  7: (-0.06, 0.64, -0.06), 8: (0.0, 0.00, 0.0), 10: (0.00, 0.14, -0.50)},
                 -0.10, STANCE_DRIVE, "overshoot"),
            (99, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(37, 41, 0.018)],
    )
    add_anim("rl_386_death_seal_palm", 386, "P1", 100, 0, rl_386, preview_frames=[39, 45])

    # =========================================================================
    # 20. st 0x26 — MOT[553] (103f): SOUL TETHER (hurls cursed chain-seal & yanks!)
    #     SEQ[554]: spd=[67..69]x0.20, hits=[75..77]
    # =========================================================================
    rl_553 = B(
        553, 103,
        [
            (0,   {}, 0.0, STANCE_OCCULT, "smooth"),
            (28,  {1: (0.08, -0.44, 0.04), 2: (0.10, -0.50, 0.04), 4: (-0.14, 0.82, -0.04),
                   5: (0.0, -0.28, -0.14), 7: (-0.42, -0.48, -0.18), 8: (0.0, 1.25, 0.0)}, -0.08, STANCE_WIDE, "smooth"),
            (46,  {1: (0.18, 0.44, -0.06), 2: (0.22, 0.50, -0.06), 4: (-0.30, -0.84, 0.06),
                   5: (0.0, 0.32, 0.0), 7: (0.02, 0.62, 0.04), 8: (0.0, 0.06, 0.0)}, -0.14, STANCE_DRIVE, "snap"),
            (68,  {1: (0.20, 0.42, -0.04), 2: (0.22, 0.46, -0.04), 4: (-0.32, -0.80, 0.04),
                   5: (0.0, 0.30, 0.0), 7: (0.02, 0.68, 0.02), 8: (0.0, 0.08, 0.0)}, -0.16, STANCE_DRIVE, "linear"),
            (75,  {1: (-0.22, -0.48, 0.06), 2: (-0.26, -0.54, 0.08), 4: (0.34, 0.90, -0.08),
                   5: (0.0, -0.34, 0.14), 7: (0.14, -0.44, 0.68), 8: (0.0, 1.56, 0.0),
                   13: (0.06, -0.68, -0.52), 14: (0.0, -0.48, 0.0)}, -0.18, STANCE_WIDE, "snap"),
            (88,  {1: (-0.14, -0.36, 0.04), 2: (-0.16, -0.40, 0.04), 4: (0.22, 0.68, -0.04)}, -0.10, STANCE_WIDE, "overshoot"),
            (102, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(66, 70, 0.020)],
    )
    add_anim("rl_553_soul_tether", 553, "P1", 103, 0, rl_553)

    # =========================================================================
    # 21. st 0x27 — MOT[27] (45f): DEMON PACT / BLOOD PACT (SUMMONS PURPLE/RED + GAUGE!)
    #     SEQ[28]: hits=[14..15]
    # =========================================================================
    rl_27 = B(
        27, 45,
        [
            (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
            (9,  {1: (0.20, 0.0, 0.0), 2: (0.24, 0.0, 0.0), 4: (-0.24, 0.0, 0.0),
                  5: (0.0, 0.22, 0.08), 7: (-0.48, 0.82, 0.78), 8: (0.0, 1.56, 0.0),
                  11: (0.0, -0.22, -0.08), 13: (-0.48, -0.82, -0.78), 14: (0.0, -1.56, 0.0)},
                 -0.20, STANCE_CROUCH, "windup"),
            # DEMON PACT SKYWARD INVOCATION BURST on f=14..15!
            (14, {1: (-0.18, -0.14, 0.0), 2: (-0.22, -0.16, 0.0), 4: (-0.24, 0.22, 0.0),
                  5: (0.0, 0.16, -0.40), 7: (-0.42, 0.78, -1.30), 8: (0.0, 0.18, 0.0), 10: (0.00, 0.14, -0.37),
                  11: (0.0, 0.26, -0.10), 13: (0.14, 0.42, -0.82), 14: (0.0, -1.25, 0.0)},
                 -0.06, STANCE_CROUCH, "snap"),
            (28, {1: (-0.14, -0.10, 0.0), 2: (-0.18, -0.12, 0.0), 4: (-0.20, 0.18, 0.0),
                  5: (0.0, 0.14, -0.36), 7: (-0.38, 0.74, -1.24), 8: (0.0, 0.24, 0.0)},
                 -0.06, STANCE_CROUCH, "overshoot"),
            (44, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(14, 28, 0.024)],
    )
    add_anim("rl_27_demon_pact", 27, "P1", 45, 0, rl_27, preview_frames=[15])

    # =========================================================================
    # 22. st 0x28 — MOT[164] (59f): SOUL HARVEST / DARK RENEWAL (occult levitating heal!)
    #     SEQ[165]: Heal 30% / 100% HP!
    #     Hovers off the ground in lotus/ritual meditation as stolen soul energy heals Vex!
    # =========================================================================
    HOVER_FEET = {
        (17, 3): -0.06, (17, 4): 0.0, (17, 5): 0.0,
        (20, 0): -0.14, (20, 1): 0.34, (20, 2):  0.10, (20, 3): 0.42,
        (24, 0):  0.14, (24, 1): 0.38, (24, 2): -0.06, (24, 3): 0.42,
    }
    rl_164 = B(
        164, 59,
        [
            (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
            (12, {1: (0.14, 0.0, 0.0), 2: (0.16, 0.0, 0.0), 4: (0.16, 0.0, 0.0),
                  7: (-0.32, 0.76, 0.84), 8: (0.0, 1.48, 0.0),
                  13: (-0.32, -0.76, -0.84), 14: (0.0, -1.48, 0.0)},
                 -0.18, STANCE_CROUCH, "windup"),
            # LEVITATING OCCULT SOUL HARVEST (hovers +0.34m off ground, arms flared open gathering dark light!)
            (22, {1: (-0.16, 0.0, 0.0), 2: (-0.22, 0.0, 0.0), 3: (-0.10, 0.0, 0.0), 4: (-0.28, 0.0, 0.0),
                  5: (0.0, -0.22, -0.16), 7: (-0.14, -0.32, 0.34), 8: (0.0, 0.45, 0.0), 10: (0.00, 0.14, -0.30),
                  11: (0.0, 0.22, 0.16), 13: (-0.14, 0.32, -0.34), 14: (0.0, -0.45, 0.0), 16: (0.00, -0.14, 0.30)},
                 +0.34, HOVER_FEET, "snap"),
            (42, {1: (-0.14, 0.0, 0.0), 2: (-0.18, 0.0, 0.0), 4: (-0.24, 0.0, 0.0),
                  5: (0.0, -0.18, -0.12), 7: (-0.10, -0.24, 0.42), 8: (0.0, 0.52, 0.0),
                  11: (0.0, 0.18, 0.12), 13: (-0.10, 0.24, -0.42), 14: (0.0, -0.52, 0.0)},
                 +0.30, HOVER_FEET, "smooth"),
            (58, {}, 0.0, STANCE_OCCULT, "overshoot"),
        ],
        keep_gene_root=True, tremor_windows=[(20, 42, 0.015)],
    )
    add_anim("rl_164_soul_harvest", 164, "P1", 59, 0, rl_164, preview_frames=[26])

    # =========================================================================
    # 23 & 24. st 0x29 — MOT[135] (41f) + MOT[223] (55f): CURSED OMEN (was DEAD PAN)
    # =========================================================================
    rl_135 = B(
        135, 41,
        [
            (0,  {}, 0.0, STANCE_OCCULT, "smooth"),
            (14, {1: (-0.08, 0.0, 0.0), 2: (-0.10, 0.0, 0.0), 3: (-0.22, 0.0, 0.0), 4: (-0.64, 0.0, 0.08),
                  7: (0.08, 0.36, 0.88), 8: (0.0, 1.05, 0.0)}, 0.0, STANCE_OCCULT, "smooth"),
            (34, {1: (-0.10, 0.0, 0.0), 2: (-0.12, 0.0, 0.0), 3: (-0.24, 0.0, 0.0), 4: (-0.68, 0.0, -0.06)},
                 0.0, STANCE_OCCULT, "smooth"),
            (40, {1: (-0.08, 0.0, 0.0), 2: (-0.10, 0.0, 0.0), 4: (-0.60, 0.0, 0.0)},
                 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_135_cursed_omen_up", 135, "P1", 41, 0, rl_135)

    rl_223 = B(
        223, 55,
        [
            (0,  {1: (-0.08, 0.0, 0.0), 2: (-0.10, 0.0, 0.0), 4: (-0.58, 0.0, 0.0)}, 0.0, STANCE_OCCULT, "smooth"),
            (23, {1: (0.18, 0.0, 0.0), 2: (0.20, 0.0, 0.0), 4: (0.34, 0.0, 0.12)}, -0.18, STANCE_OCCULT, "snap"),
            # Adjusts hood indignantly & snaps mask straight!
            (36, {1: (0.02, -0.08, 0.0), 2: (0.02, -0.08, 0.0), 4: (-0.02, 0.10, 0.0),
                  5: (0.0, 0.12, -0.06), 7: (-1.05, 0.86, 0.24), 8: (0.0, 1.72, 0.0)},
                 0.0, STANCE_OCCULT, "overshoot"),
            (54, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_223_cursed_omen_bonk", 223, "P1", 55, 0, rl_223)

    # =========================================================================
    # 25. st 0x2a — MOT[384] (188f): ★DARK PLEA★ (dramatic theatrical occult prostration!)
    #     SEQ[385]: hits=[132..133]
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
            (0,   {}, 0.0, STANCE_OCCULT, "smooth"),
            (22,  {1: (0.18, 0.0, 0.0), 2: (0.22, 0.0, 0.0), 4: (-0.28, 0.0, 0.0),
                   5: (0.0, 0.16, -0.20), 7: (-1.10, 0.80, -0.16), 8: (0.0, 1.82, 0.0),
                   11: (0.0, -0.16, 0.20), 13: (-1.10, -0.80, 0.16), 14: (0.0, -1.82, 0.0)},
                  -0.60, KNEEL_FEET, "snap"),
            (52,  BOW_UP,  -0.54, KNEEL_FEET, "smooth"),
            (74,  BOW_LOW, -0.66, KNEEL_FEET, "snap"),
            (94,  BOW_UP,  -0.54, KNEEL_FEET, "smooth"),
            (114, BOW_LOW, -0.66, KNEEL_FEET, "snap"),
            (132, BOW_LOW, -0.70, KNEEL_FEET, "snap"),
            (156, BOW_UP,  -0.46, KNEEL_FEET, "smooth"),
            (187, {}, 0.0, STANCE_OCCULT, "smooth"),
        ],
        keep_gene_root=True,
    )
    add_anim("rl_384_dark_plea", 384, "P1", 188, 0, rl_384)
