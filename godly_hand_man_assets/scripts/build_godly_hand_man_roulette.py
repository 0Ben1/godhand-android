#!/usr/bin/env python3
"""
Generate authentic PS2 TIM2 (128x64, 8bpp PSMT8, CSM1-swizzled 32-bit CLUT)
Roulette Wheel textures AND Bank 3 (0x30d1..0x30ef) God Hand native font strings
for GodlyHandMan (Godly Hand Man) in GH-port.

Outputs:
  - path-b/compat/GodlyHandManRouletteData.h
  - path-b/compat/GodlyHandManRouletteData.cpp
  - scratch preview contact sheet for visual verification against Capcom's originals
"""
import math
import os
import struct
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
ISO_PATH = os.environ.get("GODHAND_ISO", os.path.join(REPO_ROOT, "godhand_usa.iso"))
PREVIEW_DIR = os.environ.get("GODHAND_PREVIEW_DIR", os.path.join(REPO_ROOT, "scratch", "roulette_tm2"))

FONT_BOLD = "/usr/share/fonts/liberation/LiberationSans-Bold.ttf"
if not os.path.exists(FONT_BOLD):
    FONT_BOLD = "/usr/share/fonts/noto/NotoSans-Bold.ttf"

# Complete 31-entry GodlyHandMan Godly Hand Man Roulette Mapping
# Verified directly against SLUS_215.03 0x0042ad5c (God Reel master table),
# 0x0041c890 (core_usa.bin[0..30] TIM2 lookup), and 0x0041cb00 (cPl Roulette states).
#
# Tuple: (reel_id, msg_id, core_usa_tm2_idx, style, msg_color, gene_orig, godly_hand_man_name)
#   style: 'orb1' (gold/orange), 'orb2' (lavender/purple), 'orb3' (salmon/crimson),
#          'grovel' (silver stars), 'deadpan' (Capcom skulls + OK!)
#   msg_color: Bank 3 <b602><XXXX> color code (0x0002=1orb, 0x0003=2orb, 0x0001=3orb, 0=plain)
GODLY_HAND_MAN_ROULETTE_MOVES = [
    (0,  0x30d1,  0, "orb1",    0x0002, "GOD CHARGE",      "SERIOUS FOCUS"),
    (1,  0x30d2,  2, "orb1",    0x0002, "DIVINE SMASH",    "NORMAL UPPER"),
    (2,  0x30d3,  3, "orb1",    0x0002, "GOD STOMP",       "SERIOUS STOMP"),
    (3,  0x30d4,  4, "orb1",    0x0002, "LA BOMBA",        "SERIOUS HEADBUTT"),
    (4,  0x30d5,  5, "orb1",    0x0002, "DAISY CUTTER",    "SERIOUS FLIP"),
    (5,  0x30d6,  6, "orb2",    0x0003, "DRAGON KICK",     "TABLE FLIP"),
    (6,  0x30d7,  7, "orb3",    0x0001, "SHAOLIN BLAST",   "SERIOUS PUNCH"),
    (7,  0x30d8,  8, "orb1",    0x0002, "BALL BUSTER",     "CASUAL SLAP"),
    (8,  0x30d9,  9, "orb2",    0x0003, "ZEN REVIVAL",     "100 PUSH-UPS"),
    (9,  0x30da, 10, "orb3",    0x0001, "ENLIGHTENMENT",   "BARGAIN SALE"),
    (10, 0x30db, 11, "orb2",    0x0003, "100 FISTS",       "CONSECUTIVE PUNCH"),
    (11, 0x30dc, 12, "deadpan", 0x0000, "DEAD PAN",        "OK!"),
    (12, 0x30dd, 13, "orb2",    0x0003, "CRESCENT KICK",   "MOON JUMP"),
    (13, 0x30de, 14, "orb1",    0x0002, "HEAD SLICER",     "AIR PRESSURE"),
    (14, 0x30df, 15, "orb1",    0x0002, "SHOCKWAVE",       "SERIOUS SNEEZE"),
    (15, 0x30e0, 17, "grovel",  0x0002, "GROVEL",          "MISSED SALE"),
    (16, 0x30e1, 16, "orb1",    0x0002, "ONE INCH PUNCH",  "NORMAL PUNCH"),
    (17, 0x30e2, 18, "orb2",    0x0003, "HOME RUN GOD",    "SERIOUS SIDE HOPS"),
    (18, 0x30e3, 20, "orb1",    0x0002, "KUNG FU SAMBA",   "HERO SLAP"),
    (19, 0x30e4, 21, "orb1",    0x0002, "KUNG FU TANGO",   "SERIOUS SLAP"),
    (20, 0x30e5, 22, "orb1",    0x0002, "DISCOMBOBULATOR", "HERO CHOP"),
    (21, 0x30e6, 23, "orb1",    0x0002, "FACE RUNNER",     "HERO TACKLE"),
    (22, 0x30e7, 24, "orb1",    0x0002, "TYPHOON KICK",    "SERIOUS SPIN"),
    (23, 0x30e8, 25, "orb2",    0x0003, "WILD PITCH",      "ROCK FLICK"),
    (24, 0x30e9, 26, "orb3",    0x0001, "DOUBLE SHAOLIN",  "DEATH PUNCH"),
    (25, 0x30ea, 30, "orb1",    0x0002, "CHAIN YANKER",    "CAPE WHIP"),
    (26, 0x30eb, 27, "orb1",    0x0002, "DIVINE SMASH 2",  "NORMAL UPPER 2"),
    (27, 0x30ec, 19, "orb1",    0x0002, "GOD STOMP 2",     "SERIOUS STOMP 2"),
    (28, 0x30ed, 28, "orb2",    0x0003, "LA BOMBA 2",      "SERIOUS IMPACT"),
    (29, 0x30ee, 29, "orb1",    0x0002, "SHOCKWAVE 2",     "SERIOUS SNEEZE 2"),
    (30, 0x30ef,  1, "orb2",    0x0003, "SPIRIT OF GOD",   "LIMITER BREAK"),
]

# Style RGB definitions sampled directly from Capcom's core_usa.bin[0..30]
STYLES = {
    "orb1": {
        "top_rgb": (255, 214, 96),     # Warm golden-yellow unselected text
        "glow_rgb": (255, 142, 12),    # Fiery amber-orange selected bloom
        "core_rgb": (255, 255, 255),   # Bright white core
    },
    "orb2": {
        "top_rgb": (182, 186, 255),    # Cool lavender-blue unselected text
        "glow_rgb": (158, 36, 255),    # Vivid violet-purple selected bloom
        "core_rgb": (255, 255, 255),
    },
    "orb3": {
        "top_rgb": (255, 148, 156),    # Rose-salmon unselected text
        "glow_rgb": (236, 12, 52),     # Intense crimson-red selected bloom
        "core_rgb": (255, 255, 255),
    },
    "grovel": {
        "top_rgb": (232, 236, 242),    # Crisp silver unselected text
        "glow_rgb": (168, 176, 190),   # Silver-gray selected bloom
        "core_rgb": (255, 255, 255),
    },
    "deadpan": {
        "top_rgb": (228, 230, 234),
        "glow_rgb": (168, 174, 184),
        "core_rgb": (255, 255, 255),
    },
}


def read_core_usa_tm2s():
    """Extract Capcom's exact 64-byte TIM2 header and TM2[12] (DEAD PAN skulls) from ISO."""
    with open(ISO_PATH, "rb") as f:
        f.seek(16 * 2048)
        pvd = f.read(2048)
        root_lba = struct.unpack_from("<I", pvd, 156 + 2)[0]
        root_size = struct.unpack_from("<I", pvd, 156 + 10)[0]
        f.seek(root_lba * 2048)
        data = f.read(root_size)
        root = {}
        off = 0
        while off < len(data):
            rlen = data[off]
            if rlen == 0:
                off = ((off // 2048) + 1) * 2048
                continue
            elba = struct.unpack_from("<I", data, off + 2)[0]
            esize = struct.unpack_from("<I", data, off + 10)[0]
            nlen = data[off + 32]
            name = data[off + 33 : off + 33 + nlen].decode("latin1").split(";")[0]
            root[name] = (elba, esize)
            off += rlen
        afs_lba, _ = root["_DATA.AFS"]
        f.seek(afs_lba * 2048)
        _, nfiles = struct.unpack("<4sI", f.read(8))
        toc = f.read(nfiles * 8 + 8)
        entries = [struct.unpack_from("<II", toc, i * 8) for i in range(nfiles)]
        off8, sz8 = entries[8]
        f.seek(afs_lba * 2048 + off8)
        core = f.read(sz8)
        n_sub = struct.unpack_from("<I", core, 0)[0]
        sub_offs = [struct.unpack_from("<I", core, 4 + i * 4)[0] for i in range(n_sub)]
        tm2s = [core[sub_offs[i] : sub_offs[i] + 9280] for i in range(31)]
        return tm2s


def csm1_swizzle_clut(unswiz_rgba):
    """Apply PS2 CSM1 256-entry CLUT swizzle (swap [8..15] <-> [16..23] per 32 colors)."""
    assert len(unswiz_rgba) == 256
    swiz = list(unswiz_rgba)
    for blk in range(0, 256, 32):
        swiz[blk + 8 : blk + 16] = unswiz_rgba[blk + 16 : blk + 24]
        swiz[blk + 16 : blk + 24] = unswiz_rgba[blk + 8 : blk + 16]
    out = bytearray(1024)
    for i, (r, g, b, a) in enumerate(swiz):
        out[i * 4 + 0] = r
        out[i * 4 + 1] = g
        out[i * 4 + 2] = b
        out[i * 4 + 3] = a
    return bytes(out)


def decode_tm2_to_rgba(blob):
    """Decode a 128x64 8bpp TIM2 into PIL RGBA image for visual verification / icon crop."""
    pix = blob[0x40 : 0x40 + 8192]
    clut_raw = blob[0x40 + 8192 : 0x40 + 8192 + 1024]
    cols = []
    for i in range(256):
        r, g, b, a = clut_raw[i * 4 : i * 4 + 4]
        cols.append((r, g, b, min(255, a * 2) if a < 128 else 255))
    unswiz = list(cols)
    for blk in range(0, 256, 32):
        unswiz[blk + 8 : blk + 16] = cols[blk + 16 : blk + 24]
        unswiz[blk + 16 : blk + 24] = cols[blk + 8 : blk + 16]
    im = Image.new("RGBA", (128, 64))
    px = im.load()
    for y in range(64):
        for x in range(128):
            px[x, y] = unswiz[pix[y * 128 + x]]
    return im


def draw_star(draw, cx, cy, r_outer, r_inner, fill):
    pts = []
    for i in range(10):
        ang = -math.pi / 2.0 + i * (math.pi / 5.0)
        r = r_outer if i % 2 == 0 else r_inner
        pts.append((cx + r * math.cos(ang), cy + r * math.sin(ang)))
    draw.polygon(pts, fill=fill)


def render_text_mask(text, max_w=118, target_h=17, is_grovel=False):
    """
    Render crisp supersampled (4x) white-on-black alpha mask (128x32) for one Roulette label.
    Dynamically condenses horizontally just like God Hand's native Roulette textures so long
    names (16-17 chars) stay bold, tall, and ultra-legible inside 128px width!
    """
    SS = 4
    W, H = 128 * SS, 32 * SS
    font_size = int(target_h * SS * 1.15)
    font = ImageFont.truetype(FONT_BOLD, font_size)

    # Measure raw text at 4x
    tmp = Image.new("L", (W * 3, H), 0)
    td = ImageDraw.Draw(tmp)
    bbox = td.textbbox((0, 0), text, font=font)
    tw = max(1, bbox[2] - bbox[0])
    th = max(1, bbox[3] - bbox[1])

    # Render tight text bitmap
    pad = 8
    txt_img = Image.new("L", (tw + pad * 2, th + pad * 2), 0)
    d = ImageDraw.Draw(txt_img)
    d.text((pad - bbox[0], pad - bbox[1]), text, fill=255, font=font)

    # Condense horizontally to fit Capcom's sleek tall condensed Roulette typography
    # Short names keep ~0.82x condensation (tall bold arcade feel); long names condense cleanly to fit!
    avail_w = (max_w - (24 if is_grovel else 0)) * SS
    natural_condense = 0.80 if len(text) >= 10 else 0.86
    scaled_w = int(round(tw * natural_condense))
    if scaled_w > avail_w:
        scaled_w = avail_w
    scaled_h = int(round(target_h * SS))

    crop = txt_img.crop((pad, pad, pad + tw, pad + th))
    resized = crop.resize((max(1, scaled_w), max(1, scaled_h)), Image.Resampling.LANCZOS)

    canvas = Image.new("L", (W, H), 0)
    ox = (W - scaled_w) // 2
    oy = (H - scaled_h) // 2
    canvas.paste(resized, (ox, oy))

    if is_grovel:
        cd = ImageDraw.Draw(canvas)
        star_r = 4.6 * SS
        star_ri = 1.9 * SS
        left_cx = max(int(6.5 * SS), ox - int(6.5 * SS))
        right_cx = min(W - int(6.5 * SS), ox + scaled_w + int(6.5 * SS))
        draw_star(cd, left_cx, H // 2, star_r, star_ri, 255)
        draw_star(cd, right_cx, H // 2, star_r, star_ri, 255)

    # Downsample 4x -> 128x32 with crisp Lanczos antialiasing
    mask = canvas.resize((128, 32), Image.Resampling.LANCZOS)
    return mask


def build_godly_hand_man_tm2(base_header, name, style, orig_deadpan_im=None):
    """
    Build a 9,264-byte 128x64 8bpp PSMT8 TIM2 with analytical 256-color CLUT:
      - Index 0: transparent (0,0,0,0)
      - Indices 1..63:    unselected top-half smooth alpha ramp (PS2 alpha 2..128)
      - Indices 64..159:  selected bottom-half outer neon glow alpha ramp (PS2 alpha 1..128)
      - Indices 160..255: selected bottom-half glow -> pure white core ramp (PS2 alpha 128)
    Reserved TIM2 header pad byte +0x0f is stamped 0x53 ('S') for O(1) save-state detection!
    """
    st = STYLES[style]
    top_rgb = st["top_rgb"]
    glow_rgb = st["glow_rgb"]
    core_rgb = st["core_rgb"]

    # Build analytical 256-color unswizzled CLUT (PS2 alpha 0..128!)
    clut = [(0, 0, 0, 0)] * 256
    # 1..63: unselected top half text (alpha ramp 2..128)
    for i in range(1, 64):
        t = i / 63.0
        a = max(1, min(128, int(round(t * 128))))
        clut[i] = (top_rgb[0], top_rgb[1], top_rgb[2], a)
    # 64..159: selected bottom half outer neon glow (alpha ramp 1..128)
    for i in range(64, 160):
        t = (i - 63) / 96.0
        a = max(1, min(128, int(round(t * 128))))
        clut[i] = (glow_rgb[0], glow_rgb[1], glow_rgb[2], a)
    # 160..255: selected bottom half neon -> pure white core (alpha 128)
    for i in range(160, 256):
        t = (i - 160) / 95.0
        r = int(round(glow_rgb[0] + (core_rgb[0] - glow_rgb[0]) * t))
        g = int(round(glow_rgb[1] + (core_rgb[1] - glow_rgb[1]) * t))
        b = int(round(glow_rgb[2] + (core_rgb[2] - glow_rgb[2]) * t))
        clut[i] = (r, g, b, 128)

    is_grovel = (style == "grovel")
    is_deadpan = (style == "deadpan")
    max_w = 76 if is_deadpan else 118
    target_h = 18 if is_deadpan else 16

    mask_top = render_text_mask(name, max_w=max_w, target_h=target_h, is_grovel=is_grovel)
    # Slightly bolder core on selected bottom half (matches Capcom's bold selected glow!)
    mask_bot_core = render_text_mask(name, max_w=max_w, target_h=target_h + 1, is_grovel=is_grovel)

    # Multi-layer Gaussian bloom for authentic PS2 neon glow
    bloom_wide = mask_bot_core.filter(ImageFilter.GaussianBlur(radius=3.4))
    bloom_mid = mask_bot_core.filter(ImageFilter.GaussianBlur(radius=1.7))

    pixels = bytearray(128 * 64)
    mt = mask_top.load()
    mc = mask_bot_core.load()
    bw = bloom_wide.load()
    bm = bloom_mid.load()

    # Fill top half (y = 0..31)
    for y in range(32):
        for x in range(128):
            v = mt[x, y]
            if v >= 4:
                idx = max(1, min(63, int(round((v / 255.0) * 63.0))))
                pixels[y * 128 + x] = idx

    # Fill bottom half (y = 32..63)
    for y in range(32):
        for x in range(128):
            core = mc[x, y] / 255.0
            glow = min(1.0, (bm[x, y] / 255.0) * 1.55 + (bw[x, y] / 255.0) * 1.15)
            # Combine bloom + white core smoothly
            if core > 0.08:
                # Transition from saturated glow (160) to crisp pure white (255)
                # Boost inner white core so letters pop sharply over glow!
                whiteness = min(1.0, pow(core, 0.72))
                idx = 160 + int(round(whiteness * 95.0))
                pixels[(y + 32) * 128 + x] = min(255, max(160, idx))
            elif glow > 0.03:
                # Smooth outer neon halo
                g_val = min(1.0, pow(glow, 0.85))
                idx = 64 + int(round(g_val * 95.0))
                pixels[(y + 32) * 128 + x] = min(159, max(64, idx))

    # For DEAD PAN (OK!), composite Capcom's exact pixel-art skull sprites onto left & right edges!
    if is_deadpan and orig_deadpan_im is not None:
        opx = orig_deadpan_im.load()
        # Skulls occupy x in [0..17] and [110..127] on both top & bottom halves (clean of old text bleed!)
        for y in range(64):
            for x in list(range(0, 18)) + list(range(110, 128)):
                r, g, b, a = opx[x, y]
                if a < 6:
                    continue
                lum = (r + g + b) / (3.0 * 255.0)
                if y < 32:
                    # Map grayscale skull into indices 1..63 (alpha+lum)
                    v = (a / 255.0) * (0.25 + 0.75 * lum)
                    pixels[y * 128 + x] = max(1, min(63, int(round(v * 63.0))))
                else:
                    if a >= 200 and lum > 0.45:
                        t = (lum - 0.45) / 0.55
                        pixels[y * 128 + x] = min(255, max(160, 160 + int(round(t * 95.0))))
                    else:
                        v = (a / 255.0) * (0.35 + 0.65 * lum)
                        pixels[y * 128 + x] = max(64, min(159, 64 + int(round(v * 95.0))))

    hdr = bytearray(base_header)
    hdr[0x0F] = 0x53  # 'S' signature marker (save-state-safe detection in StickmanMod.cpp!)
    clut_bytes = csm1_swizzle_clut(clut)
    blob = bytes(hdr) + bytes(pixels) + clut_bytes
    assert len(blob) == 9280
    return blob


def encode_gh_message(name, color_code):
    """
    Encode ASCII name into God Hand's native Bank 3 16-bit glyph stream.
    Verified from core_usa.bin[34]:
      0x35       = ' '
      0x36..0x3f = '0'..'9'
      0x40..0x59 = 'A'..'Z'
      0x5a..0x73 = 'a'..'z'
      0x001f     = '-'
      0x0021     = '.'
      0x0023     = '!'
      Prefix: {0xb602, color_code}, Suffix: {0xb301}, Terminator: {0x8001}
    """
    out = []
    if color_code != 0:
        out.append(0xB602)
        out.append(color_code)
    for ch in name:
        if ch == " ":
            out.append(0x0035)
        elif "0" <= ch <= "9":
            out.append(0x0036 + (ord(ch) - ord("0")))
        elif "A" <= ch <= "Z":
            out.append(0x0040 + (ord(ch) - ord("A")))
        elif "a" <= ch <= "z":
            out.append(0x005A + (ord(ch) - ord("a")))
        elif ch == "-":
            out.append(0x001F)
        elif ch == ".":
            out.append(0x0021)
        elif ch == "!":
            out.append(0x0023)
        else:
            raise ValueError(f"Unsupported glyph char {ch!r} in {name!r}")
    if color_code != 0:
        out.append(0xB301)
    out.append(0x8001)
    return out


def main():
    os.makedirs(PREVIEW_DIR, exist_ok=True)
    orig_tm2s = read_core_usa_tm2s()
    base_hdr = orig_tm2s[0][:0x40]
    orig_deadpan_im = decode_tm2_to_rgba(orig_tm2s[12])

    # Build all 31 TIM2s indexed by core_usa.bin subfile index [0..30]
    godly_hand_man_tm2_by_sub = [None] * 31
    godly_hand_man_msg_by_reel = [None] * 31
    names_by_sub = [""] * 31

    for reel_id, msg_id, sub_idx, style, color_code, gene_orig, godly_hand_man_name in GODLY_HAND_MAN_ROULETTE_MOVES:
        blob = build_godly_hand_man_tm2(base_hdr, godly_hand_man_name, style, orig_deadpan_im if style == "deadpan" else None)
        godly_hand_man_tm2_by_sub[sub_idx] = blob
        names_by_sub[sub_idx] = f"{godly_hand_man_name} (was {gene_orig})"
        godly_hand_man_msg_by_reel[reel_id] = encode_gh_message(godly_hand_man_name, color_code)

    assert all(b is not None and len(b) == 9280 for b in godly_hand_man_tm2_by_sub)
    assert all(m is not None for m in godly_hand_man_msg_by_reel)

    # Save visual verification contact sheet comparing ALL 31 GodlyHandMan textures!
    sheet = Image.new("RGBA", (128 * 2 + 20, ((31 + 1) // 2) * 68 + 10), (16, 16, 26, 255))
    for i in range(31):
        im = decode_tm2_to_rgba(godly_hand_man_tm2_by_sub[i])
        col = i % 2
        row = i // 2
        sheet.alpha_composite(im, (col * 138 + 5, row * 68 + 5))
    sheet_path = os.path.join(PREVIEW_DIR, "godly_hand_man_all_31_tm2.png")
    sheet.save(sheet_path)
    print(f"Saved preview contact sheet: {sheet_path} ({sheet.size})")

    # Emit path-b/compat/GodlyHandManRouletteData.h
    h_path = os.path.join(REPO_ROOT, "path-b", "compat", "GodlyHandManRouletteData.h")
    cpp_path = os.path.join(REPO_ROOT, "path-b", "compat", "GodlyHandManRouletteData.cpp")

    with open(h_path, "w") as hf:
        hf.write("""#pragma once

#include <cstddef>
#include <cstdint>

namespace pcsx2gs
{
    constexpr uint32_t kGodlyHandManRouletteCount = 31u;
    constexpr uint32_t kGodlyHandManRouletteTm2Size = 9280u;
    constexpr uint8_t kGodlyHandManRouletteTm2SigByte = 0x53u; // TIM2 pad byte +0x0f marker ('S')

    // Returns pointer to the 9,280-byte 128x64 8bpp TIM2 for core_usa.bin[subIdx] (0..30).
    const uint8_t *GetGodlyHandManRouletteTm2(uint32_t coreUsaSubIdx);

    // Returns pointer to God Hand Bank 3 native 16-bit glyph stream (0x8001-terminated)
    // for msgId = 0x30d1 + reelId (reelId 0..30). Writes glyph count (including 0x8001) to outLen.
    const uint16_t *GetGodlyHandManRouletteMsg(uint32_t reelId, size_t &outLen);
} // namespace pcsx2gs
""")

    with open(cpp_path, "w") as cf:
        cf.write('// Auto-generated by godly_hand_man_assets/scripts/build_godly_hand_man_roulette.py\n')
        cf.write('#include "GodlyHandManRouletteData.h"\n\n')
        cf.write("namespace pcsx2gs\n{\nnamespace\n{\n\n")

        # Write 31 TIM2 arrays
        for i in range(31):
            blob = godly_hand_man_tm2_by_sub[i]
            cf.write(f"// core_usa.bin[{i:2d}]: {names_by_sub[i]}\n")
            cf.write(f"alignas(16) constexpr uint8_t kTm2_{i:02d}[{len(blob)}] = {{\n")
            for row in range(0, len(blob), 24):
                chunk = blob[row : row + 24]
                cf.write("    " + ",".join(str(b) for b in chunk) + ",\n")
            cf.write("};\n\n")

        cf.write("constexpr const uint8_t *kAllTm2[kGodlyHandManRouletteCount] = {\n")
        for i in range(31):
            cf.write(f"    kTm2_{i:02d},\n")
        cf.write("};\n\n")

        # Write 31 Bank 3 glyph arrays (indexed by reelId 0..30 = msgId - 0x30d1)
        for reel_id, msg_id, sub_idx, style, color_code, gene_orig, godly_hand_man_name in GODLY_HAND_MAN_ROULETTE_MOVES:
            glyphs = godly_hand_man_msg_by_reel[reel_id]
            cf.write(f"// reel[{reel_id:2d}] 0x{msg_id:04x}: {godly_hand_man_name} (was {gene_orig})\n")
            cf.write(
                f"constexpr uint16_t kMsg_{reel_id:02d}[{len(glyphs)}] = {{ "
                + ", ".join(f"0x{g:04x}u" for g in glyphs)
                + " };\n"
            )

        cf.write("\nstruct MsgEntry { const uint16_t *ptr; size_t len; };\n")
        cf.write("constexpr MsgEntry kAllMsgs[kGodlyHandManRouletteCount] = {\n")
        for reel_id in range(31):
            cf.write(f"    {{ kMsg_{reel_id:02d}, sizeof(kMsg_{reel_id:02d}) / sizeof(uint16_t) }},\n")
        cf.write("};\n\n} // namespace\n\n")

        cf.write("""const uint8_t *GetGodlyHandManRouletteTm2(uint32_t coreUsaSubIdx)
{
    return (coreUsaSubIdx < kGodlyHandManRouletteCount) ? kAllTm2[coreUsaSubIdx] : nullptr;
}

const uint16_t *GetGodlyHandManRouletteMsg(uint32_t reelId, size_t &outLen)
{
    if (reelId >= kGodlyHandManRouletteCount)
    {
        outLen = 0u;
        return nullptr;
    }
    outLen = kAllMsgs[reelId].len;
    return kAllMsgs[reelId].ptr;
}
} // namespace pcsx2gs
""")

    print(f"Generated {h_path}")
    print(f"Generated {cpp_path} ({os.path.getsize(cpp_path):,} bytes)")


if __name__ == "__main__":
    main()
