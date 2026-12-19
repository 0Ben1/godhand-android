#!/usr/bin/env python3
"""
Phase 8: GodlyHandMan (Godly Hand Man) Sakuga Combat & Fighting Moveset Overhaul!
Upgrades ALL fighting button combos, directional specials, dash attacks, Circle attacks,
4-way dodges, and R2 Serious Mode to Madhouse Season 1 GHM Sakuga standards:
  - Per-segment asymmetric anime easing ('windup', 'snap', 'overshoot', 'smooth', 'linear')
  - Unified full-body kinetic chains: pelvis/hips (b0/b17) -> waist (b1) -> chest (b2)
    -> clavicles (b5/b11) -> arms/elbows/wrists (b7..b10, b13..b16) + reactive neck/head (b3/b4)
  - Dynamic 2-bone Leg IK footwork (lunges, pivots, crouches, airborne launch lifts, high kicks)
    with ZERO Gene southpaw stiffness and ZERO ankle detachments!
  - High-acceleration torso snaps & weight drops so StickmanMod's live 3-link spring-damper
    cape physics whips, billows, and snaps explosively on every single punch and kick!
  - ZERO duplicate moves: Up+Tri (Jumping Meteor Double-Slam) and Up+X (Shockwave Palm Cannon)
    now have brand-new dedicated unique animations!
"""

from author_godly_hand_man_roulettes import (
    build_roulette_mot,
    STANCE_NEUTRAL,
    STANCE_HERO_WIDE,
    STANCE_HERO_DRIVE,
    STANCE_CROUCH_WIDE,
    STANCE_LUNGE_R_FWD,
    STANCE_LUNGE_L_FWD,
)


def author_all_godly_hand_man_combat_mots(add_anim, load_pl00_mot_fn, pl00_dat, upper_bones, make_pose_fn):
    """Authors all 27 upgraded GodlyHandMan combat, dash, circle, dodge, and R2 Serious Mode MOTs."""

    def B(slot, frames, kfs, **kw):
        return build_roulette_mot(
            load_pl00_mot_fn, pl00_dat, slot, frames, kfs, upper_bones, make_pose_fn, **kw
        )

    # Extra athletic combat stances (guaranteed valid 2-bone Leg IK reach <= 0.84m!)
    STANCE_STEP_L = {
        (17, 3): 0.12, (17, 4): -0.24, (17, 5): 0.0,
        (20, 0): -0.18, (20, 1): 0.044, (20, 2): -0.28, (20, 3): 0.06, (20, 4): -0.18,
        (24, 0):  0.16, (24, 1): 0.044, (24, 2):  0.32, (24, 3): 0.00, (24, 4):  0.08,
    }
    STANCE_STEP_R = {
        (17, 3): 0.12, (17, 4): 0.24, (17, 5): 0.0,
        (20, 0): -0.16, (20, 1): 0.044, (20, 2):  0.32, (20, 3): 0.00, (20, 4): -0.08,
        (24, 0):  0.18, (24, 1): 0.044, (24, 2): -0.28, (24, 3): 0.06, (24, 4):  0.18,
    }
    STANCE_DEEP_COIL_R = {
        (17, 3): 0.22, (17, 4): -0.30, (17, 5): 0.0,
        (20, 0): -0.22, (20, 1): 0.044, (20, 2): -0.34, (20, 3): 0.04, (20, 4): -0.28,
        (24, 0):  0.20, (24, 1): 0.044, (24, 2):  0.32, (24, 3): 0.00, (24, 4):  0.14,
    }
    STANCE_DEEP_COIL_L = {
        (17, 3): 0.22, (17, 4): 0.30, (17, 5): 0.0,
        (20, 0): -0.20, (20, 1): 0.044, (20, 2):  0.32, (20, 3): 0.00, (20, 4): -0.14,
        (24, 0):  0.22, (24, 1): 0.044, (24, 2): -0.34, (24, 3): 0.04, (24, 4):  0.28,
    }

    # =========================================================================
    # 1. SQUARE COMBO CHAIN (Sq-1..Sq-6) — Madhouse Season 1 Sakuga Escalation!
    # =========================================================================

    # Sq-1 (22f, hit [6..9] L-fist): EFFORTLESS STEPPING SNAP-JAB!
    # Quick crouched shoulder drop -> explosive forward lunge snap -> laser-straight +Z left fist
    # with right arm thrown back for torque & elastic recoil settle ready for Sq-2!
    sq1 = B(
        55, 22,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Tight coiled anticipation (f=0..3)
            (3,  {1: (0.14, 0.20, -0.04), 2: (0.16, 0.24, -0.04), 3: (-0.08, -0.14, 0.0), 4: (-0.18, -0.32, 0.04),
                  5: (0.0, -0.10, 0.08), 7: (0.10, -0.18, 1.18), 8: (0.0, 0.65, 0.0),
                  11: (0.0, 0.14, -0.10), 13: (0.08, 0.12, -0.78), 14: (0.0, -1.42, 0.0)},
                 -0.12, STANCE_HERO_WIDE, "windup"),
            # EXPLOSIVE SNAP-JAB IMPACT (f=6..9): hips+waist+chest whip -0.44, L-fist dead straight +Z!
            (6,  {1: (0.16, -0.32, 0.05), 2: (0.18, -0.36, 0.06), 3: (-0.10, 0.22, 0.0), 4: (-0.22, 0.50, -0.06),
                  5: (0.0, -0.22, 0.14), 7: (0.18, -0.48, 1.08), 8: (0.0, 0.72, 0.0),
                  11: (0.0, -0.28, -0.02), 13: (0.00, -0.61, -0.02), 14: (0.0, -0.01, 0.0), 16: (0.0, 0.10, 0.0)},
                 -0.14, STANCE_STEP_L, "snap"),
            (9,  {1: (0.16, -0.34, 0.05), 2: (0.18, -0.38, 0.06), 3: (-0.10, 0.24, 0.0), 4: (-0.22, 0.54, -0.06),
                  5: (0.0, -0.24, 0.14), 7: (0.20, -0.52, 1.06), 8: (0.0, 0.74, 0.0),
                  11: (0.0, -0.30, -0.02), 13: (0.00, -0.57, -0.02), 14: (0.0, -0.01, 0.0)},
                 -0.14, STANCE_STEP_L, "overshoot"),
            # Crisp whipping recoil back toward neutral (pre-loads Sq-2 right coil naturally!)
            (15, {1: (0.08, -0.14, 0.0), 2: (0.10, -0.16, 0.0), 4: (-0.12, 0.26, 0.0),
                  7: (0.10, -0.12, 1.18), 8: (0.0, 0.52, 0.0),
                  13: (0.06, -0.38, -0.92), 14: (0.0, -0.78, 0.0)},
                 -0.05, STANCE_NEUTRAL, "smooth"),
            (21, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, root_z_scale=1.10, breath_amp=0.006,
    )
    add_anim("sq1_normal_jab", 55, "P0", 22, 0, sq1, preview_frames=[3, 7])

    # Sq-2 (24f, hit [8..11] R-fist): CORKSCREW CROSS-BODY RIGHT STRAIGHT!
    # Flows right off Sq-1's right-turned ribs -> deep hip-load -> massive right cannon blast +Z!
    sq2 = B(
        32, 24,
        [
            (0,  {1: (0.10, -0.22, 0.0), 2: (0.12, -0.26, 0.0), 4: (-0.14, 0.40, 0.0),
                  7: (0.10, -0.20, 1.05), 8: (0.0, 1.15, 0.0),
                  13: (0.04, -0.52, -0.52), 14: (0.0, -0.45, 0.0)},
                 -0.08, STANCE_STEP_L, "smooth"),
            # Deep right-hip coil (f=4): left arm extended forward sighting, right fist loaded tight!
            (4,  {1: (0.18, -0.40, 0.06), 2: (0.20, -0.44, 0.06), 3: (-0.10, 0.26, 0.0), 4: (-0.24, 0.62, -0.06),
                  5: (0.0, -0.28, 0.12), 7: (0.10, -0.32, 0.66), 8: (0.0, 1.62, 0.0),
                  11: (0.0, -0.24, -0.04), 13: (0.02, -0.76, -0.32), 14: (0.0, -0.35, 0.0)},
                 -0.18, STANCE_DEEP_COIL_R, "windup"),
            # EXPLOSIVE CORKSCREW RIGHT STRAIGHT (f=8..11): aggressive forward lean + DEAD-LEVEL HORIZONTAL chest/face cannon!
            (8,  {1: (0.20, 0.36, -0.06), 2: (0.24, 0.40, -0.06), 3: (-0.12, -0.24, 0.0), 4: (-0.28, -0.56, 0.06),
                  5: (0.0, 0.30, -0.10), 7: (-0.18, 0.56, -0.22), 8: (0.0, 0.00, 0.0), 10: (0.0, -0.10, 0.0),
                  11: (0.0, 0.24, -0.12), 13: (0.18, 0.52, -1.04), 14: (0.0, -0.78, 0.0)},
                 -0.18, STANCE_HERO_DRIVE, "snap"),
            (11, {1: (0.20, 0.40, -0.06), 2: (0.24, 0.44, -0.06), 3: (-0.12, -0.26, 0.0), 4: (-0.28, -0.62, 0.06),
                  5: (0.0, 0.32, -0.10), 7: (-0.18, 0.48, -0.24), 8: (0.0, 0.00, 0.0),
                  11: (0.0, 0.26, -0.14), 13: (0.20, 0.56, -1.02), 14: (0.0, -0.82, 0.0)},
                 -0.18, STANCE_HERO_DRIVE, "overshoot"),
            (17, {1: (0.10, 0.18, 0.0), 2: (0.12, 0.20, 0.0), 4: (-0.14, -0.34, 0.0),
                  7: (0.06, 0.44, 0.78), 8: (0.0, 0.68, 0.0)},
                 -0.06, STANCE_NEUTRAL, "smooth"),
            (23, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, root_z_scale=1.15, breath_amp=0.006,
    )
    add_anim("sq2_normal_straight", 32, "P0", 24, 0, sq2, preview_frames=[4, 9])

    # Sq-3 (28f, hit [9..12] L-fist): BRUTAL WHIPPING HAYMAKER HOOK (110-DEG TORSO TORQUE + CAPE SNAP!)
    # Drops low & opens wide to the left -> rips massive sweeping left haymaker across centerline!
    sq3 = B(
        59, 28,
        [
            (0,  {1: (0.12, 0.24, 0.0), 2: (0.14, 0.28, 0.0), 4: (-0.16, -0.44, 0.0),
                  7: (0.08, 0.45, 0.72), 8: (0.0, 0.55, 0.0)},
                 -0.08, STANCE_HERO_DRIVE, "smooth"),
            # Wide coiled left-arm load slung open behind left hip (f=4..5)!
            (5,  {1: (0.20, 0.46, -0.10), 2: (0.22, 0.52, -0.12), 3: (-0.10, -0.32, 0.0), 4: (-0.26, -0.72, 0.12),
                  5: (0.0, 0.20, 0.06), 7: (0.12, 0.58, 0.88), 8: (0.0, 1.10, 0.0),
                  11: (0.0, 0.26, -0.10), 13: (0.06, 0.34, -0.26), 14: (0.0, -1.05, 0.0)},
                 -0.22, STANCE_DEEP_COIL_L, "windup"),
            # EXPLOSIVE WHIPPING HAYMAKER HOOK CRASHING THROUGH +Z (f=9..12)!
            (9,  {1: (0.22, -0.38, 0.10), 2: (0.24, -0.44, 0.10), 3: (-0.10, 0.28, 0.0), 4: (-0.28, 0.62, -0.10),
                  5: (0.0, -0.26, 0.14), 7: (0.18, -0.48, 1.12), 8: (0.0, 0.76, 0.0),
                  11: (0.0, -0.28, -0.06), 13: (0.00, -0.82, -0.06), 14: (0.0, -1.28, 0.0)},
                 -0.20, STANCE_LUNGE_L_FWD, "snap"),
            # Heavy follow-through whip past right shoulder (cape explodes 180 deg around back!)
            (13, {1: (0.20, -0.52, 0.12), 2: (0.22, -0.58, 0.12), 3: (-0.08, 0.36, 0.0), 4: (-0.24, 0.78, -0.12),
                  5: (0.0, -0.30, 0.16), 7: (0.20, -0.58, 1.16), 8: (0.0, 0.72, 0.0),
                  11: (0.0, -0.32, -0.06), 13: (0.04, -1.16, -0.24), 14: (0.0, -1.12, 0.0)},
                 -0.16, STANCE_LUNGE_L_FWD, "overshoot"),
            (21, {1: (0.08, -0.18, 0.0), 2: (0.10, -0.20, 0.0), 4: (-0.12, 0.34, 0.0),
                  13: (0.06, -0.42, -0.92), 14: (0.0, -0.62, 0.0)},
                 -0.04, STANCE_NEUTRAL, "smooth"),
            (27, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, root_z_scale=1.12, breath_amp=0.006,
    )
    add_anim("sq3_normal_hook", 59, "P0", 28, 0, sq3, preview_frames=[5, 10])

    # Sq-4 (30f, hit [11..14] R-fist, LAUNCHER!): SKY-SPLITTING RISING DRAGON UPPERCUT!
    # TOTAL OVERHAUL: Deep coiled dirt-crouch -> airborne leaping uppercut punching the clouds -> hero landing!
    sq4 = B(
        251, 30,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Deep coiled low crouch (f=5..6): right fist dropped by right knee, eyes glaring up!
            (6,  {1: (0.34, -0.40, 0.08), 2: (0.38, -0.44, 0.08), 3: (-0.20, 0.24, 0.0), 4: (-0.44, 0.62, -0.08),
                  5: (0.0, -0.24, 0.20), 7: (-1.16, 0.24, 1.28), 8: (0.0, 1.44, 0.0),
                  11: (0.0, -0.22, -0.06), 13: (0.16, -0.80, -0.64), 14: (0.0, -0.95, 0.0)},
                 -0.36, STANCE_DEEP_COIL_R, "windup"),
            # EXPLOSIVE AIRBORNE SKY-UPPERCUT LAUNCH (f=11..14): heels leave dirt, fist rips straight to sky!
            (11, {1: (-0.16, 0.32, -0.10), 2: (-0.22, 0.36, -0.12), 3: (0.08, -0.20, 0.04), 4: (0.12, -0.48, 0.08),
                  5: (0.0, 0.26, -0.34), 7: (-1.54, 0.98, -0.42), 8: (0.0, 0.80, 0.0), 10: (-0.12, 0.0, 0.0),
                  11: (0.0, 0.22, -0.08), 13: (0.18, 0.48, -1.16), 14: (0.0, -0.68, 0.0)},
                 +0.14, {
                     (17, 3): -0.12, (17, 4): 0.30, (17, 5): -0.08,
                     (20, 0): -0.17, (20, 1): 0.28, (20, 2): 0.30, (20, 3): 0.24,
                     (24, 0):  0.17, (24, 1): 0.16, (24, 2): -0.28, (24, 3): 0.26,
                 }, "snap"),
            (15, {1: (-0.20, 0.36, -0.12), 2: (-0.26, 0.40, -0.14), 3: (0.10, -0.22, 0.05), 4: (0.16, -0.54, 0.10),
                  5: (0.0, 0.28, -0.38), 7: (-1.56, 1.02, -0.54), 8: (0.0, 0.62, 0.0),
                  11: (0.0, 0.24, -0.10), 13: (0.20, 0.52, -1.18), 14: (0.0, -0.60, 0.0)},
                 +0.16, {
                     (17, 3): -0.10, (17, 4): 0.34, (17, 5): -0.08,
                     (20, 0): -0.17, (20, 1): 0.24, (20, 2): 0.32, (20, 3): 0.20,
                     (24, 0):  0.17, (24, 1): 0.12, (24, 2): -0.28, (24, 3): 0.22,
                 }, "overshoot"),
            # Cushioned hero-boot landing absorb (f=21) -> deadpan stand
            (21, {1: (0.18, 0.12, 0.0), 2: (0.20, 0.14, 0.0), 4: (-0.30, -0.22, 0.0),
                  7: (-0.42, 0.48, 0.76), 8: (0.0, 0.88, 0.0),
                  13: (0.10, -0.18, -1.20), 14: (0.0, -0.45, 0.0)},
                 -0.18, STANCE_STEP_R, "smooth"),
            (29, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, root_z_scale=1.10, breath_amp=0.006,
    )
    add_anim("sq4_normal_uppercut", 251, "P0", 30, 0, sq4, preview_frames=[6, 12])

    # Sq-5 (40f, 5 hits [6,11,16,21,26]): CONSECUTIVE NORMAL PUNCHES BLITZ!
    # Low aggressive power-crouch with violent +/-0.42 rad shoulder whipping at 5 distinct target heights!
    sq5 = B(
        535, 40,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (3,  {1: (0.22, 0.18, 0.0), 2: (0.24, 0.20, 0.0), 4: (-0.36, -0.32, 0.0),
                  7: (0.10, -0.20, 0.92), 8: (0.0, 1.65, 0.0),
                  13: (0.10, 0.20, -0.92), 14: (0.0, -1.65, 0.0)},
                 -0.22, STANCE_HERO_WIDE, "windup"),
            # Hit 1 (f=6): High Left Snap
            (6,  {1: (0.20, -0.34, 0.06), 2: (0.22, -0.38, 0.06), 4: (-0.34, 0.62, -0.06),
                  5: (0.0, -0.22, 0.10), 7: (0.12, -0.28, 1.04), 8: (0.0, 1.72, 0.0),
                  11: (0.0, -0.28, -0.08), 13: (-0.12, -0.58, -0.24), 14: (0.0, -0.02, 0.0)},
                 -0.22, STANCE_STEP_L, "snap"),
            # Hit 2 (f=11): Mid Right Cannon
            (11, {1: (0.22, 0.36, -0.06), 2: (0.24, 0.40, -0.06), 4: (-0.36, -0.66, 0.06),
                  5: (0.0, 0.28, 0.02), 7: (0.00, 0.54, 0.02), 8: (0.0, 0.01, 0.0),
                  11: (0.0, 0.22, -0.10), 13: (0.12, 0.28, -1.04), 14: (0.0, -1.72, 0.0)},
                 -0.24, STANCE_HERO_DRIVE, "snap"),
            # Hit 3 (f=16): Low Body-Ripping Left
            (16, {1: (0.28, -0.36, 0.06), 2: (0.30, -0.40, 0.06), 4: (-0.46, 0.66, -0.06),
                  5: (0.0, -0.24, 0.12), 7: (0.12, -0.30, 1.06), 8: (0.0, 1.76, 0.0),
                  11: (0.0, -0.28, 0.06), 13: (0.20, -0.56, 0.26), 14: (0.0, -0.03, 0.0)},
                 -0.28, STANCE_STEP_L, "snap"),
            # Hit 4 (f=21): Overhand Crushing Right
            (21, {1: (0.20, 0.38, -0.08), 2: (0.22, 0.42, -0.08), 4: (-0.34, -0.70, 0.08),
                  5: (0.0, 0.28, -0.10), 7: (-0.16, 0.52, -0.22), 8: (0.0, 0.02, 0.0),
                  11: (0.0, 0.24, -0.10), 13: (0.12, 0.30, -1.04), 14: (0.0, -1.74, 0.0)},
                 -0.22, STANCE_HERO_DRIVE, "snap"),
            # Hit 5 (f=26..29): Lunging Dead-Straight HORIZONTAL Left Blitz Finisher!
            (26, {1: (0.22, -0.40, 0.08), 2: (0.26, -0.44, 0.08), 4: (-0.38, 0.74, -0.08),
                  5: (0.0, -0.28, 0.16), 7: (0.20, -0.54, 1.12), 8: (0.0, 0.85, 0.0),
                  11: (0.0, -0.32, 0.12), 13: (-0.22, -0.48, 0.26), 14: (0.0, 0.00, 0.0)},
                 -0.24, STANCE_LUNGE_L_FWD, "snap"),
            (30, {1: (0.22, -0.42, 0.08), 2: (0.26, -0.46, 0.08), 4: (-0.38, 0.78, -0.08),
                  5: (0.0, -0.28, 0.16), 7: (0.20, -0.56, 1.12), 8: (0.0, 0.82, 0.0),
                  11: (0.0, -0.32, 0.12), 13: (-0.22, -0.44, 0.28), 14: (0.0, 0.00, 0.0)},
                 -0.24, STANCE_LUNGE_L_FWD, "overshoot"),
            (39, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, breath_amp=0.006,
    )
    add_anim("sq5_short_consecutive", 535, "P0", 40, 0, sq5, preview_frames=[11, 26])

    # Sq-6 (36f, hit [12..15] R-fist): DEATH-SIGN SLIGHTLY SERIOUS FINISHER!
    # Left glove sights straight at enemy while right hip coils deep with power tremor -> dead-level monstrous straight!
    sq6 = B(
        380, 36,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (7,  {1: (0.22, -0.50, 0.06), 2: (0.26, -0.56, 0.06), 3: (-0.14, 0.34, 0.0), 4: (-0.32, 0.78, -0.06),
                  5: (0.0, -0.34, 0.16), 7: (0.12, -0.40, 0.56), 8: (0.0, 1.74, 0.0),
                  11: (0.0, -0.28, 0.08), 13: (-0.18, -0.78, 0.14), 14: (0.0, -0.22, 0.0)},
                 -0.26, STANCE_DEEP_COIL_R, "windup"),
            (9,  {1: (0.24, -0.54, 0.06), 2: (0.28, -0.60, 0.06), 3: (-0.16, 0.38, 0.0), 4: (-0.34, 0.84, -0.06),
                  5: (0.0, -0.36, 0.18), 7: (0.14, -0.44, 0.52), 8: (0.0, 1.78, 0.0),
                  11: (0.0, -0.30, 0.10), 13: (-0.20, -0.80, 0.18), 14: (0.0, -0.18, 0.0)},
                 -0.28, STANCE_DEEP_COIL_R, "linear"),
            # EXPLOSIVE DEATH-SIGN HORIZONTAL STRAIGHT DRIVE (f=12..16)!
            (12, {1: (0.24, 0.40, -0.06), 2: (0.28, 0.46, -0.06), 3: (-0.14, -0.28, 0.0), 4: (-0.34, -0.64, 0.06),
                  5: (0.0, 0.32, -0.14), 7: (-0.26, 0.44, -0.30), 8: (0.0, 0.00, 0.0),
                  11: (0.0, 0.28, -0.12), 13: (0.20, 0.58, -1.04), 14: (0.0, -0.72, 0.0)},
                 -0.24, STANCE_HERO_DRIVE, "snap"),
            (17, {1: (0.24, 0.44, -0.06), 2: (0.28, 0.48, -0.06), 3: (-0.14, -0.30, 0.0), 4: (-0.34, -0.68, 0.06),
                  5: (0.0, 0.34, -0.14), 7: (-0.26, 0.40, -0.32), 8: (0.0, 0.00, 0.0),
                  11: (0.0, 0.30, -0.14), 13: (0.22, 0.62, -1.02), 14: (0.0, -0.68, 0.0)},
                 -0.22, STANCE_HERO_DRIVE, "overshoot"),
            (25, {1: (0.10, 0.18, 0.0), 2: (0.12, 0.20, 0.0), 4: (-0.16, -0.34, 0.0),
                  7: (0.06, 0.48, 0.74), 8: (0.0, 0.45, 0.0)},
                 -0.06, STANCE_NEUTRAL, "smooth"),
            (35, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, root_z_scale=1.18, tremor_windows=[(5, 9, 0.022)], breath_amp=0.006,
    )
    add_anim("sq6_slightly_serious", 380, "P0", 36, 0, sq6, preview_frames=[8, 13])

    # =========================================================================
    # 2. SIGNATURE SPECIALS (Tri, X, Dn+Sq, Dn+Tri, Dn+X, Up+Tri, Up+X)
    #    ZERO DUPLICATES! Every button has an unforgettable GHM Sakuga identity!
    # =========================================================================

    # Triangle (30f, hit [10..13], GUARD BREAKER): VIOLENT AWAKENED-GAROU HEADBUTT SLAM!
    # Deep full-spine backward arch -> explosive horizontal skull-smash with arms flung behind hips!
    tri_hb = B(
        36, 30,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Plant boots wide & cock chest + shiny bald skull WAY back (f=5..6)!
            (6,  {1: (-0.32, 0.0, 0.0), 2: (-0.40, 0.0, 0.0), 3: (-0.22, 0.0, 0.0), 4: (-0.36, 0.0, 0.0),
                  5: (0.0, -0.20, 0.12), 7: (0.18, -0.40, 1.18), 8: (0.0, 0.72, 0.0),
                  11: (0.0, 0.20, -0.12), 13: (0.18, 0.40, -1.18), 14: (0.0, -0.72, 0.0)},
                 -0.14, STANCE_CROUCH_WIDE, "windup"),
            # EXPLOSIVE GUARD-SHATTERING HEADBUTT SLAM (f=10..13)!
            (10, {1: (0.54, 0.0, 0.0), 2: (0.60, 0.0, 0.0), 3: (0.28, 0.0, 0.0), 4: (0.34, 0.0, 0.0),
                  5: (0.0, -0.24, 0.18), 7: (0.22, -0.44, 1.18), 8: (0.0, 0.30, 0.0),
                  11: (0.0, 0.24, -0.18), 13: (0.22, 0.44, -1.18), 14: (0.0, -0.30, 0.0)},
                 -0.38, {
                     (17, 3): 0.32, (17, 4): 0.0, (17, 5): 0.0,
                     (20, 0): -0.24, (20, 1): 0.044, (20, 2): -0.24, (20, 3): 0.08,
                     (24, 0):  0.24, (24, 1): 0.044, (24, 2):  0.22, (24, 3): 0.0,
                 }, "snap"),
            (14, {1: (0.50, 0.0, 0.0), 2: (0.56, 0.0, 0.0), 3: (0.24, 0.0, 0.0), 4: (0.30, 0.0, 0.0),
                  7: (0.18, -0.36, 1.22), 8: (0.0, 0.36, 0.0),
                  13: (0.18, 0.36, -1.22), 14: (0.0, -0.36, 0.0)},
                 -0.34, STANCE_CROUCH_WIDE, "overshoot"),
            (21, {1: (0.12, 0.0, 0.0), 2: (0.14, 0.0, 0.0), 4: (-0.18, 0.0, 0.0)},
                 -0.06, STANCE_NEUTRAL, "smooth"),
            (29, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, root_z_scale=1.12, breath_amp=0.006,
    )
    add_anim("tri_serious_headbutt", 36, "P0", 30, 0, tri_hb, preview_frames=[6, 11])

    # Cross X (28f, hit [9..12], KNOCKBACK): ATHLETIC GAROU SPARTAN WALL-KICK!
    # TOTAL OVERHAUL: Snappy high knee chamber -> full straight-leg thrust kick with dramatic
    # torso counter-lean, flared balance arms, and whipping cape!
    x_kick = B(
        67, 28,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # High chambered right knee + compact hip load (f=4)
            (4,  {1: (-0.10, -0.18, -0.06), 2: (-0.12, -0.20, -0.06), 3: (0.06, 0.14, 0.0), 4: (0.16, 0.28, 0.06),
                  5: (0.0, 0.10, 0.02), 7: (0.10, 0.42, 0.92), 8: (0.0, 1.15, 0.0),
                  11: (0.0, -0.10, -0.04), 13: (0.08, -0.45, -0.96), 14: (0.0, -0.95, 0.0)},
                 -0.06, {
                     (17, 3): -0.08, (17, 4): -0.18, (17, 5): -0.08,
                     (20, 0): -0.10, (20, 1): 0.56, (20, 2): 0.34, (20, 3): 0.28, (20, 4): 0.0,
                     (24, 0):  0.10, (24, 1): 0.044, (24, 2): -0.06, (24, 3): 0.0, (24, 4): 0.22,
                 }, "windup"),
            # EXPLOSIVE STRAIGHT-LEG BOOT-BLAST PUSH KICK (f=9..12)!
            (9,  {1: (-0.28, 0.24, -0.14), 2: (-0.30, 0.26, -0.14), 3: (0.18, -0.16, 0.06), 4: (0.36, -0.34, 0.14),
                  5: (0.0, -0.20, 0.12), 7: (0.16, -0.52, 0.96), 8: (0.0, 0.48, 0.0),
                  11: (0.0, -0.18, -0.10), 13: (0.06, -0.72, -0.68), 14: (0.0, -0.82, 0.0)},
                 -0.08, {
                     (17, 3): -0.24, (17, 4): 0.22, (17, 5): -0.14,
                     (20, 0): -0.06, (20, 1): 0.94, (20, 2): 0.86, (20, 3): -0.88, (20, 4): 0.05,
                     (24, 0):  0.10, (24, 1): 0.044, (24, 2): -0.12, (24, 3): 0.0, (24, 4): 0.28,
                 }, "snap"),
            (12, {1: (-0.30, 0.26, -0.15), 2: (-0.32, 0.28, -0.15), 3: (0.20, -0.18, 0.06), 4: (0.38, -0.36, 0.15),
                  5: (0.0, -0.22, 0.14), 7: (0.18, -0.56, 0.94), 8: (0.0, 0.42, 0.0),
                  11: (0.0, -0.20, -0.10), 13: (0.06, -0.76, -0.64), 14: (0.0, -0.78, 0.0)},
                 -0.08, {
                     (17, 3): -0.26, (17, 4): 0.24, (17, 5): -0.15,
                     (20, 0): -0.05, (20, 1): 0.96, (20, 2): 0.88, (20, 3): -0.92, (20, 4): 0.05,
                     (24, 0):  0.10, (24, 1): 0.044, (24, 2): -0.12, (24, 3): 0.0, (24, 4): 0.28,
                 }, "overshoot"),
            # Crisp knee rechamber (f=19) -> solid boot plant
            (19, {1: (-0.06, 0.06, 0.0), 2: (-0.06, 0.06, 0.0), 4: (0.10, -0.10, 0.0),
                  7: (0.08, -0.12, 1.18), 13: (0.06, -0.24, -1.14)},
                 -0.04, {
                     (17, 3): -0.04, (17, 4): 0.06, (17, 5): 0.0,
                     (20, 0): -0.11, (20, 1): 0.34, (20, 2): 0.26, (20, 3): 0.15,
                     (24, 0):  0.11, (24, 1): 0.044, (24, 2): -0.04,
                 }, "smooth"),
            (27, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, root_z_scale=0.95, breath_amp=0.006,
    )
    add_anim("x_plain_wall_kick", 67, "P0", 28, 0, x_kick, preview_frames=[4, 10])

    # Down+Square (34f, hit [10..13], LAUNCHER!): SUBTERRANEAN LEFT-HANDED EARTH-SHOVEL UPPERCUT!
    # 100% distinct from Sq-4! Drops all the way to the dirt (dy=-0.44) -> rips LEFT fist straight
    # skyward from the floor with a dynamic cross-body twist & front-boot hop!
    dn_sq = B(
        40, 34,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Super-low ground-scraping crouch (f=5..6): LEFT knuckles brushing the dirt!
            (6,  {1: (0.42, 0.42, -0.08), 2: (0.44, 0.46, -0.10), 3: (-0.22, -0.24, 0.0), 4: (-0.48, -0.66, 0.08),
                  5: (0.0, 0.22, 0.06), 7: (0.16, 0.78, 0.66), 8: (0.0, 0.96, 0.0),
                  11: (0.0, 0.26, -0.20), 13: (-1.18, -0.22, -1.30), 14: (0.0, -1.46, 0.0)},
                 -0.44, STANCE_DEEP_COIL_L, "windup"),
            # EXPLOSIVE LEFT SKY-SHOVEL LAUNCH (f=10..14): bursts off the floor, left fist tearing skyward!
            (10, {1: (-0.18, -0.34, 0.12), 2: (-0.24, -0.38, 0.14), 3: (0.08, 0.22, -0.04), 4: (0.14, 0.52, -0.10),
                  5: (0.0, -0.22, 0.10), 7: (0.18, -0.50, 1.16), 8: (0.0, 0.72, 0.0),
                  11: (0.0, -0.26, 0.34), 13: (-1.54, -0.98, 0.44), 14: (0.0, -0.78, 0.0)},
                 +0.12, {
                     (17, 3): -0.10, (17, 4): -0.32, (17, 5): 0.08,
                     (20, 0): -0.18, (20, 1): 0.18, (20, 2): -0.30, (20, 3): 0.24,
                     (24, 0):  0.18, (24, 1): 0.26, (24, 2):  0.30, (24, 3): 0.22,
                 }, "snap"),
            (15, {1: (-0.22, -0.38, 0.14), 2: (-0.28, -0.42, 0.14), 3: (0.10, 0.24, -0.05), 4: (0.18, 0.56, -0.12),
                  5: (0.0, -0.24, 0.12), 7: (0.20, -0.54, 1.18), 8: (0.0, 0.64, 0.0),
                  11: (0.0, -0.28, 0.38), 13: (-1.56, -1.02, 0.56), 14: (0.0, -0.58, 0.0)},
                 +0.14, {
                     (17, 3): -0.08, (17, 4): -0.34, (17, 5): 0.08,
                     (20, 0): -0.18, (20, 1): 0.12, (20, 2): -0.30, (20, 3): 0.20,
                     (24, 0):  0.18, (24, 1): 0.20, (24, 2):  0.32, (24, 3): 0.18,
                 }, "overshoot"),
            # Cushioned landing settle (f=23)
            (23, {1: (0.18, -0.12, 0.0), 2: (0.20, -0.14, 0.0), 4: (-0.28, 0.22, 0.0),
                  13: (-0.42, -0.48, -0.76), 14: (0.0, -0.88, 0.0)},
                 -0.18, STANCE_STEP_L, "smooth"),
            (33, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, root_z_scale=1.10, breath_amp=0.006,
    )
    add_anim("dn_sq_low_uppercut", 40, "P0", 34, 0, dn_sq, preview_frames=[6, 11])

    # Down+Triangle (46f, charge [4..13], hit [16..19]): SERIOUS SERIES CHARGED DEATH CANNON!
    # Low hero crouch + trembling restrained-power coil + sighting left hand -> catastrophic straight!
    dn_tri = B(
        44, 46,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Deep trembling Serious Series charge coil (f=5..13)!
            (5,  {1: (0.22, -0.50, 0.06), 2: (0.26, -0.56, 0.06), 3: (-0.14, 0.34, 0.0), 4: (-0.30, 0.78, -0.06),
                  5: (0.0, -0.34, 0.16), 7: (0.12, -0.40, 0.56), 8: (0.0, 1.72, 0.0),
                  11: (0.0, -0.28, -0.04), 13: (0.00, -0.80, -0.22), 14: (0.0, -0.24, 0.0)},
                 -0.26, STANCE_DEEP_COIL_R, "windup"),
            (13, {1: (0.26, -0.58, 0.08), 2: (0.30, -0.64, 0.08), 3: (-0.16, 0.40, 0.0), 4: (-0.36, 0.90, -0.08),
                  5: (0.0, -0.38, 0.20), 7: (0.14, -0.46, 0.48), 8: (0.0, 1.82, 0.0),
                  11: (0.0, -0.32, -0.04), 13: (0.00, -0.84, -0.14), 14: (0.0, -0.14, 0.0)},
                 -0.30, STANCE_DEEP_COIL_R, "linear"),
            # CATASTROPHIC 3-FRAME HORIZONTAL CANNON RELEASE (f=16..21)!
            (16, {1: (0.26, 0.42, -0.06), 2: (0.30, 0.48, -0.08), 3: (-0.16, -0.28, 0.0), 4: (-0.36, -0.68, 0.08),
                  5: (0.0, 0.34, -0.16), 7: (-0.28, 0.40, -0.32), 8: (0.0, 0.00, 0.0),
                  11: (0.0, 0.30, -0.14), 13: (0.22, 0.62, -1.02), 14: (0.0, -0.72, 0.0)},
                 -0.24, STANCE_HERO_DRIVE, "snap"),
            (22, {1: (0.26, 0.46, -0.06), 2: (0.30, 0.50, -0.08), 3: (-0.16, -0.30, 0.0), 4: (-0.36, -0.72, 0.08),
                  5: (0.0, 0.36, -0.16), 7: (-0.28, 0.36, -0.34), 8: (0.0, 0.00, 0.0),
                  11: (0.0, 0.32, -0.14), 13: (0.24, 0.66, -1.00), 14: (0.0, -0.66, 0.0)},
                 -0.22, STANCE_HERO_DRIVE, "overshoot"),
            (33, {1: (0.10, 0.18, 0.0), 2: (0.12, 0.20, 0.0), 4: (-0.16, -0.34, 0.0),
                  7: (0.06, 0.46, 0.76), 8: (0.0, 0.48, 0.0)},
                 -0.06, STANCE_NEUTRAL, "smooth"),
            (45, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, root_z_scale=1.22, tremor_windows=[(5, 13, 0.028)], breath_amp=0.008,
    )
    add_anim("dn_tri_charged_punch", 44, "P0", 46, 0, dn_tri, preview_frames=[11, 17])

    # Down+Cross (34f, hit [12..15], LOW SWEEP/TRIP): SONIC LOW-LUNGE SWEEPING KARATE CHOP!
    # Razor-low split crouch -> crisp horizontal knee/shin-level karate sweep slicing wide across front!
    dn_x = B(
        59, 34,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Low split lunge coiled wide right (f=6)
            (6,  {1: (0.28, -0.48, 0.10), 2: (0.30, -0.52, 0.10), 3: (-0.14, 0.30, 0.0), 4: (-0.36, 0.72, -0.10),
                  5: (0.0, -0.32, 0.04), 7: (0.04, -0.42, 0.20), 8: (0.0, 0.48, 0.0),
                  11: (0.0, -0.22, -0.08), 13: (0.14, -0.78, -0.62), 14: (0.0, -0.95, 0.0)},
                 -0.38, STANCE_DEEP_COIL_R, "windup"),
            # EXPLOSIVE 140-DEG HORIZONTAL LOW CHOP SWEEP (arm slices horizontally out in front, NOT down into boot!)
            (12, {1: (0.28, 0.44, -0.10), 2: (0.30, 0.50, -0.10), 3: (-0.14, -0.28, 0.0), 4: (-0.36, -0.70, 0.10),
                  5: (0.0, 0.32, -0.08), 7: (-0.18, 0.66, -0.18), 8: (0.0, 0.04, 0.0), 10: (0.0, -0.18, -0.15),
                  11: (0.0, 0.28, -0.14), 13: (0.20, 0.58, -1.04), 14: (0.0, -0.72, 0.0)},
                 -0.40, STANCE_LUNGE_R_FWD, "snap"),
            (17, {1: (0.26, 0.54, -0.10), 2: (0.28, 0.58, -0.12), 3: (-0.14, -0.34, 0.0), 4: (-0.34, -0.80, 0.12),
                  5: (0.0, 0.34, -0.08), 7: (-0.16, 0.88, -0.16), 8: (0.0, 0.04, 0.0),
                  11: (0.0, 0.30, -0.14), 13: (0.22, 0.62, -1.02), 14: (0.0, -0.68, 0.0)},
                 -0.38, STANCE_LUNGE_R_FWD, "overshoot"),
            (25, {1: (0.14, 0.16, 0.0), 2: (0.16, 0.18, 0.0), 4: (-0.22, -0.28, 0.0)},
                 -0.12, STANCE_NEUTRAL, "smooth"),
            (33, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, root_z_scale=1.10, breath_amp=0.006,
    )
    add_anim("dn_x_low_chop", 348, "P0", 34, 0, dn_x, preview_frames=[6, 13])

    # Up+Triangle (BRAND NEW UNIQUE MOT! 32f, hit [11..14], GUARD-CRUSH OVERHEAD):
    # JUMPING METEOR DOUBLE-FIST SLEDGEHAMMER (Boros / Deep Sea King crushing overhead slam!)
    up_tri = B(
        380, 32,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Explosive vertical leap with BOTH red fists clasped high overhead, spine arched back (f=5..6)!
            (6,  {1: (-0.26, 0.0, 0.0), 2: (-0.34, 0.0, 0.0), 3: (-0.12, 0.0, 0.0), 4: (0.22, 0.0, 0.0),
                  5: (0.0, 0.18, -0.42), 7: (-0.24, 0.86, -1.28), 8: (0.0, 0.22, 0.0),
                  11: (0.0, -0.18, 0.42), 13: (-0.24, -0.86, 1.28), 14: (0.0, -0.22, 0.0)},
                 +0.20, {
                     (17, 3): -0.16, (17, 4): 0.0, (17, 5): 0.0,
                     (20, 0): -0.18, (20, 1): 0.34, (20, 2): -0.22, (20, 3): 0.35,
                     (24, 0):  0.18, (24, 1): 0.30, (24, 2):  0.18, (24, 3): 0.28,
                 }, "windup"),
            # CRUSHING TWO-FISTED METEOR CRATER SLAM INTO THE DIRT (f=11..15)!
            (11, {1: (0.50, 0.0, 0.0), 2: (0.56, 0.0, 0.0), 3: (-0.18, 0.0, 0.0), 4: (-0.54, 0.0, 0.0),
                  5: (0.0, 0.28, 0.18), 7: (0.20, 1.22, 0.82), 8: (0.0, 0.12, 0.0),
                  11: (0.0, -0.28, -0.18), 13: (0.20, -1.22, -0.82), 14: (0.0, -0.12, 0.0)},
                 -0.42, STANCE_CROUCH_WIDE, "snap"),
            (16, {1: (0.54, 0.0, 0.0), 2: (0.58, 0.0, 0.0), 3: (-0.20, 0.0, 0.0), 4: (-0.58, 0.0, 0.0),
                  5: (0.0, 0.30, 0.20), 7: (0.22, 1.26, 0.86), 8: (0.0, 0.10, 0.0),
                  11: (0.0, -0.30, -0.20), 13: (0.22, -1.26, -0.86), 14: (0.0, -0.10, 0.0)},
                 -0.44, STANCE_CROUCH_WIDE, "overshoot"),
            (23, {1: (0.18, 0.0, 0.0), 2: (0.20, 0.0, 0.0), 4: (-0.28, 0.0, 0.0),
                  7: (0.10, 0.45, 1.05), 8: (0.0, 0.42, 0.0),
                  13: (0.10, -0.45, -1.05), 14: (0.0, -0.42, 0.0)},
                 -0.12, STANCE_NEUTRAL, "smooth"),
            (31, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, root_z_scale=1.18, breath_amp=0.006,
    )
    add_anim("up_tri_meteor_hammer", 0, "P0", 32, 0, up_tri, preview_frames=[6, 12])

    # Up+Cross (BRAND NEW UNIQUE MOT! 28f, hit [10..13], LAUNCHER / AIR-BLAST):
    # SHOCKWAVE RISING PALM CANNON! (Effortless high-impact one-handed palm blast sending enemies flying!)
    up_x = B(
        251, 28,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Athletic low step-in coil with right wrist cocked open at chest/ribs (f=5)!
            (5,  {1: (0.22, -0.42, 0.06), 2: (0.24, -0.46, 0.06), 3: (-0.12, 0.28, 0.0), 4: (-0.30, 0.66, -0.06),
                  5: (0.0, -0.28, 0.12), 7: (0.08, -0.28, 0.72), 8: (0.0, 1.66, 0.0), 10: (0.0, -0.48, 0.45),
                  11: (0.0, -0.22, -0.04), 13: (0.04, -0.74, -0.42), 14: (0.0, -0.46, 0.0)},
                 -0.22, STANCE_DEEP_COIL_R, "windup"),
            # EXPLOSIVE CHEST-HIGH RISING OPEN-PALM SHOCKWAVE CANNON (distinct 25-deg forward thrust, NOT vertical uppercut!)
            (10, {1: (0.12, 0.38, -0.06), 2: (0.14, 0.44, -0.06), 3: (-0.06, -0.26, 0.04), 4: (-0.18, -0.60, 0.06),
                  5: (0.0, 0.32, -0.12), 7: (-0.18, 0.48, -0.28), 8: (0.0, 0.02, 0.0), 10: (0.0, -0.70, 0.68),
                  11: (0.0, 0.28, -0.12), 13: (0.20, 0.58, -1.08), 14: (0.0, -0.64, 0.0)},
                 -0.08, {
                     (17, 3): 0.06, (17, 4): 0.30, (17, 5): -0.04,
                     (20, 0): -0.18, (20, 1): 0.044, (20, 2): -0.34, (20, 3): 0.14, (20, 4): -0.10,
                     (24, 0):  0.18, (24, 1): 0.044, (24, 2):  0.34, (24, 3): 0.00, (24, 4):  0.08,
                 }, "snap"),
            (14, {1: (0.10, 0.42, -0.06), 2: (0.12, 0.48, -0.06), 3: (-0.06, -0.28, 0.04), 4: (-0.16, -0.64, 0.06),
                  5: (0.0, 0.34, -0.14), 7: (-0.20, 0.42, -0.32), 8: (0.0, 0.02, 0.0), 10: (0.0, -0.74, 0.72),
                  11: (0.0, 0.30, -0.14), 13: (0.22, 0.62, -1.06), 14: (0.0, -0.60, 0.0)},
                 -0.06, STANCE_HERO_DRIVE, "overshoot"),
            (21, {1: (0.04, 0.14, 0.0), 2: (0.06, 0.16, 0.0), 4: (-0.08, -0.24, 0.0),
                  7: (-0.10, 0.42, 0.68), 8: (0.0, 0.52, 0.0)},
                 -0.02, STANCE_NEUTRAL, "smooth"),
            (27, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, root_z_scale=1.15, breath_amp=0.006,
    )
    add_anim("up_x_palm_cannon", 0, "P0", 28, 0, up_x, preview_frames=[5, 11])

    # =========================================================================
    # 3. DASH ATTACKS (Dash+Sq, Dash+Tri, Dash+X) — Explosive Full-Speed Sakuga!
    # =========================================================================

    # Dash+Sq (MOT[523] 38f, hit [11..15]): SUPERMAN COMET FLYING-FIST LUNGE!
    # Rear boot lifts off the dirt as GodlyHandMan rockets forward in a low aerodynamic power punch!
    dash_sq = B(
        523, 38,
        [
            (0,  {1: (0.22, -0.20, -0.04), 2: (0.24, -0.22, -0.04), 4: (-0.36, 0.36, 0.04),
                  5: (0.0, -0.10, 0.06), 7: (0.10, -0.32, 0.96), 8: (0.0, 1.48, 0.0),
                  11: (0.0, -0.14, -0.04), 13: (0.06, -0.56, -0.92), 14: (0.0, -1.05, 0.0)},
                 -0.12, STANCE_STEP_L, "smooth"),
            (5,  {1: (0.28, -0.44, 0.06), 2: (0.30, -0.48, 0.06), 3: (-0.14, 0.28, 0.0), 4: (-0.42, 0.72, -0.06),
                  5: (0.0, -0.28, 0.14), 7: (0.10, -0.48, 0.76), 8: (0.0, 1.72, 0.0),
                  11: (0.0, -0.24, -0.04), 13: (0.04, -0.78, -0.52), 14: (0.0, -0.62, 0.0)},
                 -0.22, STANCE_DEEP_COIL_R, "windup"),
            # EXPLOSIVE AIRBORNE-REAR-BOOT DEAD-LEVEL COMET PUNCH (f=11..16)!
            (11, {1: (0.28, 0.38, -0.08), 2: (0.32, 0.42, -0.08), 3: (-0.14, -0.26, 0.0), 4: (-0.42, -0.62, 0.08),
                  5: (0.0, 0.32, -0.18), 7: (-0.32, 0.48, -0.38), 8: (0.0, 0.00, 0.0),
                  11: (0.0, 0.28, -0.12), 13: (0.20, 0.60, -1.06), 14: (0.0, -0.68, 0.0)},
                 -0.14, {
                     (17, 3): 0.28, (17, 4): 0.30, (17, 5): -0.06,
                     (20, 0): -0.18, (20, 1): 0.26, (20, 2): -0.46, (20, 3): 0.32, (20, 4): -0.12,
                     (24, 0):  0.18, (24, 1): 0.044, (24, 2): 0.44, (24, 3): 0.00, (24, 4):  0.08,
                 }, "snap"),
            (17, {1: (0.26, 0.40, -0.06), 2: (0.30, 0.44, -0.08), 3: (-0.14, -0.28, 0.0), 4: (-0.40, -0.66, 0.08),
                  5: (0.0, 0.32, -0.18), 7: (-0.30, 0.46, -0.34), 8: (0.0, 0.02, 0.0),
                  11: (0.0, 0.28, -0.12), 13: (0.20, 0.58, -1.08), 14: (0.0, -0.62, 0.0)},
                 -0.22, STANCE_HERO_DRIVE, "overshoot"),
            # Skid-brake hero landing absorb (f=26) -> deadpan stand
            (26, {1: (0.14, 0.12, 0.0), 2: (0.16, 0.14, 0.0), 4: (-0.24, -0.22, 0.0),
                  7: (0.08, 0.28, 1.08), 8: (0.0, 0.55, 0.0)},
                 -0.10, STANCE_STEP_R, "smooth"),
            (37, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, breath_amp=0.006,
    )
    add_anim("dash_sq_523", 523, "P1", 38, 0, dash_sq, preview_frames=[12])

    # Dash+Tri (MOT[390] 52f, hit [12..24]): FREIGHT-TRAIN CAPE-BILLOW SHOULDER RAM!
    dash_tri = B(
        390, 52,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (6,  {1: (0.26, -0.18, 0.06), 2: (0.28, -0.20, 0.06), 4: (-0.40, 0.32, -0.06),
                  7: (0.10, 0.18, 1.15), 8: (0.0, 1.25, 0.0),
                  13: (0.10, -0.22, -1.15), 14: (0.0, -1.15, 0.0)},
                 -0.22, STANCE_CROUCH_WIDE, "windup"),
            # JUGGERNAUT HORIZONTAL RIGHT-SHOULDER RAM (f=12..26)!
            (12, {1: (0.32, 0.58, -0.16), 2: (0.36, 0.64, -0.18), 3: (-0.16, -0.36, 0.08), 4: (-0.46, -0.96, 0.22),
                  5: (0.0, 0.34, -0.16), 7: (0.10, 0.34, 1.24), 8: (0.0, 1.56, 0.0),
                  11: (0.0, 0.26, -0.10), 13: (0.18, 0.44, -1.10), 14: (0.0, -0.76, 0.0)},
                 -0.28, {
                     (17, 3): 0.24, (17, 4): 0.48, (17, 5): -0.10,
                     (20, 0): -0.18, (20, 1): 0.044, (20, 2): -0.38, (20, 3): 0.12,
                     (24, 0):  0.18, (24, 1): 0.044, (24, 2):  0.44, (24, 3): 0.00,
                 }, "snap"),
            (25, {1: (0.30, 0.62, -0.16), 2: (0.34, 0.68, -0.18), 3: (-0.16, -0.38, 0.08), 4: (-0.44, -1.02, 0.22),
                  5: (0.0, 0.36, -0.18), 7: (0.10, 0.34, 1.24), 8: (0.0, 1.56, 0.0),
                  11: (0.0, 0.28, -0.10), 13: (0.20, 0.48, -1.08), 14: (0.0, -0.72, 0.0)},
                 -0.26, STANCE_HERO_DRIVE, "overshoot"),
            (37, {1: (0.10, 0.16, 0.0), 2: (0.12, 0.18, 0.0), 4: (-0.18, -0.30, 0.0)},
                 -0.08, STANCE_NEUTRAL, "smooth"),
            (51, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, breath_amp=0.006,
    )
    add_anim("dash_tri_390", 390, "P1", 52, 0, dash_tri, preview_frames=[16])

    # Dash+X (MOT[525] 33f, hit [9..14]): LOW DUST-SKIMMING DIVING UPPER-CUT LUNGE!
    dash_x = B(
        525, 33,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (4,  {1: (0.34, -0.36, 0.08), 2: (0.38, -0.40, 0.08), 4: (-0.48, 0.62, -0.08),
                  5: (0.0, -0.24, 0.18), 7: (-1.06, 0.28, 1.24), 8: (0.0, 1.48, 0.0),
                  13: (0.14, -0.72, -0.72), 14: (0.0, -0.88, 0.0)},
                 -0.36, STANCE_DEEP_COIL_R, "windup"),
            # EXPLOSIVE LOW-TO-HIGH DIVING CUT (f=9..15)!
            (9,  {1: (0.24, 0.36, -0.08), 2: (0.26, 0.40, -0.08), 3: (-0.12, -0.22, 0.0), 4: (-0.36, -0.60, 0.08),
                  5: (0.0, 0.30, -0.14), 7: (-0.98, 0.78, -0.08), 8: (0.0, 0.52, 0.0),
                  11: (0.0, 0.26, -0.12), 13: (0.20, 0.56, -1.08), 14: (0.0, -0.70, 0.0)},
                 -0.24, STANCE_HERO_DRIVE, "snap"),
            (15, {1: (0.12, 0.40, -0.08), 2: (0.12, 0.44, -0.08), 4: (-0.18, -0.66, 0.08),
                  5: (0.0, 0.30, -0.22), 7: (-1.34, 0.90, -0.28), 8: (0.0, 0.64, 0.0),
                  11: (0.0, 0.26, -0.12), 13: (0.20, 0.58, -1.10), 14: (0.0, -0.66, 0.0)},
                 -0.12, STANCE_HERO_DRIVE, "overshoot"),
            (24, {1: (0.08, 0.12, 0.0), 2: (0.08, 0.14, 0.0), 4: (-0.12, -0.22, 0.0)},
                 -0.06, STANCE_NEUTRAL, "smooth"),
            (32, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, breath_amp=0.006,
    )
    add_anim("dash_x_525", 525, "P1", 33, 0, dash_x, preview_frames=[11])

    # =========================================================================
    # 4. CIRCLE ATTACKS (Open O Backhand Slap, Down O Earth-Crack Punch, Stomp O)
    # =========================================================================

    # Open Circle O (MOT[113] 59f): MOSQUITO-GIRL WHIPPING BACKHAND SLAP + DEADPAN SHAKE!
    open_o = B(
        113, 59,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (10, {1: (0.10, 0.38, -0.06), 2: (0.12, 0.44, -0.06), 3: (-0.06, -0.24, 0.0), 4: (-0.14, -0.64, 0.06),
                  5: (0.0, 0.24, -0.06), 7: (0.08, 1.56, 0.24), 8: (0.0, 1.24, 0.0), 10: (0.0, 0.34, -0.18),
                  13: (0.08, -0.22, -1.24), 14: (0.0, -0.40, 0.0)},
                 -0.10, STANCE_STEP_R, "windup"),
            # WHIP-CRACK BACKHAND SLAP (f=17..22)!
            (17, {1: (0.12, -0.44, 0.08), 2: (0.14, -0.50, 0.08), 3: (-0.06, 0.30, 0.0), 4: (-0.16, 0.72, -0.08),
                  5: (0.0, -0.32, -0.06), 7: (0.02, -0.16, 0.14), 8: (0.0, 0.04, 0.0), 10: (0.0, -0.42, 0.18),
                  13: (0.12, -0.34, -1.20), 14: (0.0, -0.48, 0.0)},
                 -0.12, STANCE_HERO_WIDE, "snap"),
            (23, {1: (0.10, -0.50, 0.08), 2: (0.12, -0.56, 0.08), 4: (-0.14, 0.80, -0.08),
                  5: (0.0, -0.34, -0.06), 7: (0.04, -0.26, 0.18), 8: (0.0, 0.06, 0.0), 10: (0.0, -0.44, 0.18)},
                 -0.10, STANCE_HERO_WIDE, "overshoot"),
            (40, {1: (0.04, -0.12, 0.0), 2: (0.04, -0.14, 0.0), 4: (-0.06, 0.22, 0.0),
                  7: (0.08, 0.20, 1.02), 8: (0.0, 0.56, 0.0)},
                 -0.02, STANCE_NEUTRAL, "smooth"),
            (58, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, breath_amp=0.008,
    )
    add_anim("open_o_113", 113, "P0", 59, 0, open_o, preview_frames=[18])

    # Down Circle O (MOT[104] 75f): KNEELING ONE-ARM EARTH-CRACKING FLOOR PUNCH!
    dn_o = B(
        104, 75,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (13, {1: (-0.14, -0.34, 0.06), 2: (-0.16, -0.38, 0.06), 4: (0.22, 0.56, -0.06),
                  5: (0.0, -0.22, -0.28), 7: (-0.45, 0.42, -0.96), 8: (0.0, 0.92, 0.0),
                  13: (0.12, -0.55, -0.82), 14: (0.0, -0.85, 0.0)},
                 -0.14, STANCE_DEEP_COIL_R, "windup"),
            # CRATER-MAKING VERTICAL FIST SLAM INTO THE FLOOR (f=21..27)!
            (21, {1: (0.52, 0.28, -0.06), 2: (0.56, 0.32, -0.08), 3: (-0.18, -0.18, 0.0), 4: (-0.42, -0.44, 0.06),
                  5: (0.0, 0.28, 0.20), 7: (0.26, 1.24, 0.78), 8: (0.0, 0.04, 0.0),
                  11: (0.0, 0.26, -0.14), 13: (0.22, 0.56, -1.04), 14: (0.0, -0.65, 0.0)},
                 -0.46, STANCE_LUNGE_L_FWD, "snap"),
            (31, {1: (0.54, 0.30, -0.06), 2: (0.58, 0.34, -0.08), 4: (-0.44, -0.48, 0.06),
                  5: (0.0, 0.30, 0.20), 7: (0.28, 1.26, 0.80), 8: (0.0, 0.04, 0.0),
                  13: (0.22, 0.58, -1.04), 14: (0.0, -0.62, 0.0)},
                 -0.46, STANCE_LUNGE_L_FWD, "overshoot"),
            (52, {1: (0.14, 0.08, 0.0), 2: (0.16, 0.10, 0.0), 4: (-0.20, -0.14, 0.0)},
                 -0.10, STANCE_NEUTRAL, "smooth"),
            (74, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, breath_amp=0.008,
    )
    add_anim("dn_o_104", 104, "P0", 75, 0, dn_o, preview_frames=[23])

    # Downed-Enemy Circle Stomps (MOT[119], MOT[121] loop, MOT[128] finisher):
    # High crisp knee-raise + heavy downward stomp snap (finisher 128 slams right fist straight into enemy!)
    for st_name, st_slot, st_fr, st_fl in [("stomp_119", 119, 23, 0), ("stomp_121", 121, 21, 1), ("stomp_128", 128, 32, 0)]:
        mid_st = st_fr // 2
        raise_f = max(3, mid_st - 4)
        st_kfs = [
            (0, {1: (0.12, 0.0, 0.0), 2: (0.12, 0.0, 0.0), 4: (0.20, 0.0, 0.0)}, -0.04, STANCE_NEUTRAL, "smooth"),
            (raise_f, {1: (-0.08, -0.12, -0.08), 2: (-0.10, -0.12, -0.08), 4: (0.34, 0.16, 0.06),
                       7: (0.08, -0.18, 0.96), 8: (0.0, 0.72, 0.0),
                       13: (0.08, 0.18, -0.96), 14: (0.0, -0.72, 0.0)},
             -0.06, {
                 (17, 3): -0.08, (17, 4): -0.12, (17, 5): -0.08,
                 (20, 0): -0.14, (20, 1): 0.56, (20, 2): 0.28, (20, 3): 0.34,
                 (24, 0):  0.14, (24, 1): 0.044, (24, 2): -0.06,
             }, "windup"),
            (mid_st,
             ({1: (0.46, 0.24, -0.06), 2: (0.50, 0.28, -0.06), 4: (-0.18, -0.36, 0.06),
               5: (0.0, 0.26, 0.18), 7: (0.26, 1.24, 0.80), 8: (0.0, 0.04, 0.0),
               13: (0.20, 0.52, -1.06), 14: (0.0, -0.62, 0.0)} if st_slot == 128 else
              {1: (0.26, 0.12, 0.06), 2: (0.28, 0.14, 0.06), 4: (0.18, -0.18, -0.06),
               7: (0.14, -0.26, 1.12), 8: (0.0, 0.45, 0.0),
               13: (0.14, 0.26, -1.12), 14: (0.0, -0.45, 0.0)}),
             -0.36 if st_slot == 128 else -0.18,
             {
                 (17, 3): 0.22 if st_slot == 128 else 0.14, (17, 4): 0.14, (17, 5): 0.0,
                 (20, 0): -0.16, (20, 1): 0.044, (20, 2): 0.32, (20, 3): 0.0,
                 (24, 0):  0.16, (24, 1): 0.044, (24, 2): -0.18,
             }, "snap"),
            (st_fr - 1, {1: (0.12, 0.0, 0.0), 2: (0.12, 0.0, 0.0), 4: (0.20, 0.0, 0.0)}, -0.04, STANCE_NEUTRAL, "smooth"),
        ]
        st_c = B(st_slot, st_fr, st_kfs, keep_gene_root=True, breath_amp=0.0)
        add_anim(st_name, st_slot, "P0", st_fr, st_fl, st_c)

    # =========================================================================
    # 5. CRISP ATHLETIC 4-WAY DODGES (Slip R, Slip L, Low Duck, Crisp Back-Hop)
    # =========================================================================
    slip_r = B(
        13, 16,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (4,  {1: (0.14, -0.22, -0.34), 2: (0.14, -0.24, -0.34), 3: (-0.06, 0.14, 0.16), 4: (-0.18, 0.34, 0.48),
                  7: (0.10, -0.10, 1.18), 8: (0.0, 0.42, 0.0),
                  13: (0.10, -0.26, -1.04), 14: (0.0, -0.52, 0.0)},
                 -0.18, {
                     (17, 3): 0.10, (17, 4): -0.18, (17, 5): -0.14,
                     (20, 0): -0.24, (20, 1): 0.044, (20, 2): -0.10,
                     (24, 0):  0.16, (24, 1): 0.044, (24, 2):  0.10,
                 }, "snap"),
            (9,  {1: (0.12, -0.20, -0.30), 2: (0.12, -0.22, -0.30), 4: (-0.16, 0.30, 0.44),
                  7: (0.08, -0.08, 1.20), 13: (0.08, -0.22, -1.08)},
                 -0.16, STANCE_CROUCH_WIDE, "overshoot"),
            (15, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, breath_amp=0.0,
    )
    add_anim("dodge_slip_r_13", 13, "P0", 16, 0, slip_r, preview_frames=[6])

    slip_l = B(
        15, 16,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (4,  {1: (0.14, 0.22, 0.34), 2: (0.14, 0.24, 0.34), 3: (-0.06, -0.14, -0.16), 4: (-0.18, -0.34, -0.48),
                  7: (0.10, 0.26, 1.04), 8: (0.0, 0.52, 0.0),
                  13: (0.10, 0.10, -1.18), 14: (0.0, -0.42, 0.0)},
                 -0.18, {
                     (17, 3): 0.10, (17, 4): 0.18, (17, 5): 0.14,
                     (20, 0): -0.16, (20, 1): 0.044, (20, 2):  0.10,
                     (24, 0):  0.24, (24, 1): 0.044, (24, 2): -0.10,
                 }, "snap"),
            (9,  {1: (0.12, 0.20, 0.30), 2: (0.12, 0.22, 0.30), 4: (-0.16, -0.30, -0.44),
                  7: (0.08, 0.22, 1.08), 13: (0.08, 0.08, -1.20)},
                 -0.16, STANCE_CROUCH_WIDE, "overshoot"),
            (15, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, breath_amp=0.0,
    )
    add_anim("dodge_slip_l_15", 15, "P0", 16, 0, slip_l, preview_frames=[6])

    duck_17 = B(
        17, 16,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (4,  {1: (0.36, 0.0, 0.0), 2: (0.34, 0.0, 0.0), 3: (-0.18, 0.0, 0.0), 4: (-0.48, 0.0, 0.0),
                  7: (0.16, -0.18, 1.18), 8: (0.0, 0.52, 0.0),
                  13: (0.16, 0.18, -1.18), 14: (0.0, -0.52, 0.0)},
                 -0.42, STANCE_CROUCH_WIDE, "snap"),
            (10, {1: (0.34, 0.0, 0.0), 2: (0.32, 0.0, 0.0), 4: (-0.46, 0.0, 0.0),
                  7: (0.14, -0.14, 1.20), 8: (0.0, 0.48, 0.0),
                  13: (0.14, 0.14, -1.20), 14: (0.0, -0.48, 0.0)},
                 -0.40, STANCE_CROUCH_WIDE, "overshoot"),
            (15, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, breath_amp=0.0,
    )
    add_anim("dodge_duck_17", 17, "P0", 16, 0, duck_17, preview_frames=[6])

    # In-place front duck/weave (cPl state 0x2f5=9: Right Stick UP -> pl00[158, 160, 162]).
    # Built on Gene's pl00[158] (15 frames, zero forward rootZ) so GodlyHandMan ducks/weaves IN PLACE
    # mechanically identical to Gene instead of inheriting pl00[17]'s +2.99m forward dash!
    weave_158 = B(
        158, 15,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (4,  {1: (0.34, 0.0, 0.0), 2: (0.32, 0.0, 0.0), 3: (-0.18, 0.0, 0.0), 4: (-0.46, 0.0, 0.0),
                  7: (0.14, -0.18, 1.18), 8: (0.0, 0.50, 0.0),
                  13: (0.14, 0.18, -1.18), 14: (0.0, -0.50, 0.0)},
                 -0.38, STANCE_CROUCH_WIDE, "snap"),
            (9,  {1: (0.30, 0.0, 0.0), 2: (0.28, 0.0, 0.0), 4: (-0.42, 0.0, 0.0),
                  7: (0.12, -0.14, 1.20), 8: (0.0, 0.46, 0.0),
                  13: (0.12, 0.14, -1.20), 14: (0.0, -0.46, 0.0)},
                 -0.34, STANCE_CROUCH_WIDE, "overshoot"),
            (14, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, breath_amp=0.0,
    )
    add_anim("dodge_weave_158", 158, "P0", 15, 0, weave_158, preview_frames=[6])

    back_19 = B(
        19, 22,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            (4,  {1: (0.20, 0.0, 0.0), 2: (0.22, 0.0, 0.0), 4: (-0.34, 0.0, 0.0),
                  7: (0.14, -0.22, 1.16), 8: (0.0, 0.52, 0.0),
                  13: (0.14, 0.22, -1.16), 14: (0.0, -0.52, 0.0)},
                 -0.20, STANCE_CROUCH_WIDE, "windup"),
            (10, {1: (0.14, 0.0, 0.0), 2: (0.14, 0.0, 0.0), 4: (-0.22, 0.0, 0.0),
                  7: (0.08, 0.18, 1.04), 8: (0.0, 0.45, 0.0),
                  13: (0.08, -0.18, -1.04), 14: (0.0, -0.45, 0.0)},
                 +0.18, {
                     (17, 3): 0.08, (17, 4): 0.0, (17, 5): 0.0,
                     (20, 0): -0.16, (20, 1): 0.30, (20, 2):  0.14, (20, 3): 0.24,
                     (24, 0):  0.16, (24, 1): 0.26, (24, 2): -0.14, (24, 3): 0.24,
                 }, "snap"),
            (16, {1: (0.20, 0.0, 0.0), 2: (0.22, 0.0, 0.0), 4: (-0.34, 0.0, 0.0)},
                 -0.16, STANCE_CROUCH_WIDE, "smooth"),
            (21, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, breath_amp=0.0,
    )
    add_anim("dodge_back_19", 19, "P0", 22, 0, back_19, preview_frames=[10])

    # =========================================================================
    # 6. R2 SERIOUS MODE ACTIVATE (MOT[3] 90f) & END (MOT[5] 49f)
    #    Iconic Serious Series clenched fist snap + trembling power aura + glare!
    # =========================================================================
    unl_on = B(
        3, 90,
        [
            (0,  {}, 0.0, STANCE_NEUTRAL, "smooth"),
            # Low open gather (f=12): whips elbows down/back to pop the cape!
            (12, {1: (0.10, 0.10, 0.0), 2: (0.12, 0.12, 0.0), 4: (-0.16, -0.16, 0.0),
                  5: (0.0, -0.18, 0.10), 7: (0.16, -0.32, 1.14), 8: (0.0, 0.85, 0.0),
                  11: (0.0, 0.18, -0.10), 13: (0.16, 0.32, -1.14), 14: (0.0, -0.85, 0.0)},
                 -0.16, STANCE_CROUCH_WIDE, "windup"),
            # SNAP into iconic Serious GodlyHandMan clenched right fist across chest + shadowed glare (f=22..66)!
            (22, {1: (0.20, -0.22, 0.0), 2: (0.22, -0.24, 0.0), 3: (-0.08, 0.14, 0.0), 4: (-0.16, 0.34, 0.0),
                  5: (0.0, 0.16, 0.04), 7: (-1.18, 0.78, 0.82), 8: (0.0, 1.72, 0.0),
                  11: (0.0, 0.16, -0.06), 13: (0.14, -0.24, -1.12), 14: (0.0, -0.82, 0.0)},
                 -0.22, STANCE_HERO_WIDE, "snap"),
            (66, {1: (0.22, -0.24, 0.0), 2: (0.24, -0.26, 0.0), 3: (-0.08, 0.16, 0.0), 4: (-0.18, 0.38, 0.0),
                  5: (0.0, 0.18, 0.04), 7: (-1.20, 0.82, 0.80), 8: (0.0, 1.76, 0.0),
                  11: (0.0, 0.18, -0.06), 13: (0.16, -0.28, -1.10), 14: (0.0, -0.86, 0.0)},
                 -0.24, STANCE_HERO_WIDE, "linear"),
            (89, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, tremor_windows=[(22, 66, 0.018)], breath_amp=0.010,
    )
    add_anim("unleash_on_3", 3, "P2", 90, 0, unl_on, preview_frames=[45])

    unl_off = B(
        5, 49,
        [
            (0,  {1: (0.16, -0.22, 0.0), 2: (0.18, -0.24, 0.0), 4: (-0.22, 0.40, 0.0),
                  7: (-0.92, 0.56, 0.88), 8: (0.0, 1.42, 0.0)},
                 -0.14, STANCE_HERO_WIDE, "smooth"),
            (24, {1: (0.04, 0.0, 0.0), 2: (0.06, 0.0, 0.0), 4: (-0.08, 0.0, 0.0)},
                 -0.02, STANCE_NEUTRAL, "smooth"),
            (48, {}, 0.0, STANCE_NEUTRAL, "smooth"),
        ],
        keep_gene_root=True, breath_amp=0.008,
    )
    add_anim("unleash_off_5", 5, "P2", 49, 0, unl_off)
