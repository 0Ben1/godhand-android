#!/usr/bin/env python3
"""
Phase 3: Generate authentic PS2 TIM2 (128x64, 8bpp PSMT8, CSM1-swizzled 32-bit CLUT)
Roulette Wheel plaques AND Bank 3 (0x30d1..0x30ef) God Hand native 16-bit glyph strings
for Vex (Demon Summoner) in GH-port.

TIM2 header pad byte +0x0f is stamped 0x56 ('V') for O(1) save-state-safe detection
(distinct from Gene 0x00 and GodlyHandMan 0x53 'S')!

Outputs:
  - path-b/compat/SummonerRouletteData.h
  - path-b/compat/SummonerRouletteData.cpp
  - summoner_assets/renders/summoner_roulette_plaques.png (visual verification sheet)
"""
import math
import os
import struct
from PIL import Image, ImageDraw, ImageFilter, ImageFont

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
ISO_PATH = os.environ.get("GODHAND_ISO", os.path.join(REPO_ROOT, "godhand_usa.iso"))
PREVIEW_PNG = os.path.join(REPO_ROOT, "summoner_assets", "renders", "summoner_roulette_plaques.png")

FONT_BOLD = "/usr/share/fonts/liberation/LiberationSans-Bold.ttf"
if not os.path.exists(FONT_BOLD):
    FONT_BOLD = "/usr/share/fonts/noto/NotoSans-Bold.ttf"

# Complete 31-entry Vex (Demon Summoner) Roulette Mapping
# Tuple: (reel_id, msg_id, core_usa_tm2_idx, style, msg_color, gene_orig, vex_name)
SUMMONER_ROULETTE_MOVES = [
    (0,  0x30d1,  0, "orb1",    0x0002, "GOD CHARGE",      "DEMON PACT"),
    (1,  0x30d2,  2, "orb1",    0x0002, "DIVINE SMASH",    "ABYSSAL RISE"),
    (2,  0x30d3,  3, "orb1",    0x0002, "GOD STOMP",       "HELL STOMP"),
    (3,  0x30d4,  4, "orb1",    0x0002, "LA BOMBA",        "HELL SEAL NOVA"),
    (4,  0x30d5,  5, "orb1",    0x0002, "DAISY CUTTER",    "SHADOW REAP"),
    (5,  0x30d6,  6, "orb2",    0x0003, "DRAGON KICK",     "HELL GATE IMP"),
    (6,  0x30d7,  7, "orb3",    0x0001, "SHAOLIN BLAST",   "RED BRUTE RISE"),
    (7,  0x30d8,  8, "orb1",    0x0002, "BALL BUSTER",     "HEX BACKHAND"),
    (8,  0x30d9,  9, "orb2",    0x0003, "ZEN REVIVAL",     "SOUL HARVEST"),
    (9,  0x30da, 10, "orb3",    0x0001, "ENLIGHTENMENT",   "DARK RENEWAL"),
    (10, 0x30db, 11, "orb2",    0x0003, "100 FISTS",       "SOUL SHREDDER"),
    (11, 0x30dc, 12, "deadpan", 0x0000, "DEAD PAN",        "CURSED OMEN"),
    (12, 0x30dd, 13, "orb2",    0x0003, "CRESCENT KICK",   "PHANTOM LEAP"),
    (13, 0x30de, 14, "orb1",    0x0002, "HEAD SLICER",     "CRIMSON CLEAVE"),
    (14, 0x30df, 15, "orb1",    0x0002, "SHOCKWAVE",       "ABYSSAL SCREAM"),
    (15, 0x30e0, 17, "grovel",  0x0002, "GROVEL",          "DARK PLEA"),
    (16, 0x30e1, 16, "orb1",    0x0002, "ONE INCH PUNCH",  "DEATH SEAL PALM"),
    (17, 0x30e2, 18, "orb2",    0x0003, "HOME RUN GOD",    "PHANTOM BLITZ"),
    (18, 0x30e3, 20, "orb1",    0x0002, "KUNG FU SAMBA",   "DARK WALTZ"),
    (19, 0x30e4, 21, "orb1",    0x0002, "KUNG FU TANGO",   "CURSED FLURRY"),
    (20, 0x30e5, 22, "orb1",    0x0002, "DISCOMBOBULATOR", "REAPER CHOP"),
    (21, 0x30e6, 23, "orb1",    0x0002, "FACE RUNNER",     "DEMON CHARGE"),
    (22, 0x30e7, 24, "orb1",    0x0002, "TYPHOON KICK",    "SHADOW VORTEX"),
    (23, 0x30e8, 25, "orb2",    0x0003, "WILD PITCH",      "CURSED ORB"),
    (24, 0x30e9, 26, "orb3",    0x0001, "DOUBLE SHAOLIN",  "LEGION OF ANGRA"),
    (25, 0x30ea, 30, "orb1",    0x0002, "CHAIN YANKER",    "SOUL TETHER"),
    (26, 0x30eb, 27, "orb1",    0x0002, "DIVINE SMASH 2",  "HELLFIRE RISE"),
    (27, 0x30ec, 19, "orb1",    0x0002, "GOD STOMP 2",     "HELL STOMP 2"),
    (28, 0x30ed, 28, "orb2",    0x0003, "LA BOMBA 2",      "ABYSSAL NOVA"),
    (29, 0x30ee, 29, "orb1",    0x0002, "SHOCKWAVE 2",     "SOUL WAVE"),
    (30, 0x30ef,  1, "orb2",    0x0003, "SPIRIT OF GOD",   "BLOOD PACT"),
]

# Occult Demon-Summoner palette (high-contrast hellfire amber, abyssal violet, blood crimson!)
STYLES = {
    "orb1": {
        "top_rgb": (255, 198, 86),
        "glow_rgb": (255, 96, 18),
        "core_rgb": (255, 252, 238),
    },
    "orb2": {
        "top_rgb": (204, 168, 255),
        "glow_rgb": (172, 28, 255),
        "core_rgb": (255, 248, 255),
    },
    "orb3": {
        "top_rgb": (255, 134, 146),
        "glow_rgb": (244, 12, 42),
        "core_rgb": (255, 250, 246),
    },
    "grovel": {
        "top_rgb": (232, 236, 244),
        "glow_rgb": (162, 174, 194),
        "core_rgb": (255, 255, 255),
    },
    "deadpan": {
        "top_rgb": (228, 230, 236),
        "glow_rgb": (190, 48, 62),
        "core_rgb": (255, 255, 255),
    },
}


def read_core_usa_tm2s():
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
        return [core[sub_offs[i] : sub_offs[i] + 9280] for i in range(31)]


def csm1_swizzle_clut(unswiz_rgba):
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
    SS = 4
    W, H = 128 * SS, 32 * SS
    font = ImageFont.truetype(FONT_BOLD, int(target_h * SS * 1.15))
    tmp = Image.new("L", (W * 3, H), 0)
    td = ImageDraw.Draw(tmp)
    bbox = td.textbbox((0, 0), text, font=font)
    tw = max(1, bbox[2] - bbox[0])
    th = max(1, bbox[3] - bbox[1])
    pad = 8
    txt_img = Image.new("L", (tw + pad * 2, th + pad * 2), 0)
    ImageDraw.Draw(txt_img).text((pad - bbox[0], pad - bbox[1]), text, fill=255, font=font)
    avail_w = (max_w - (24 if is_grovel else 0)) * SS
    natural_condense = 0.80 if len(text) >= 10 else 0.86
    scaled_w = min(avail_w, int(round(tw * natural_condense)))
    scaled_h = int(round(target_h * SS))
    crop = txt_img.crop((pad, pad, pad + tw, pad + th))
    resized = crop.resize((max(1, scaled_w), max(1, scaled_h)), Image.Resampling.LANCZOS)
    canvas = Image.new("L", (W, H), 0)
    ox = (W - scaled_w) // 2
    oy = (H - scaled_h) // 2
    canvas.paste(resized, (ox, oy))
    if is_grovel:
        cd = ImageDraw.Draw(canvas)
        draw_star(cd, max(int(6.5 * SS), ox - int(6.5 * SS)), H // 2, 4.6 * SS, 1.9 * SS, 255)
        draw_star(cd, min(W - int(6.5 * SS), ox + scaled_w + int(6.5 * SS)), H // 2, 4.6 * SS, 1.9 * SS, 255)
    return canvas.resize((128, 32), Image.Resampling.LANCZOS)


def build_summoner_tm2(base_header, name, style, orig_deadpan_im=None):
    st = STYLES[style]
    top_rgb, glow_rgb, core_rgb = st["top_rgb"], st["glow_rgb"], st["core_rgb"]

    clut = [(0, 0, 0, 0)] * 256
    for i in range(1, 64):
        clut[i] = (top_rgb[0], top_rgb[1], top_rgb[2], max(1, min(128, int(round((i / 63.0) * 128)))))
    for i in range(64, 160):
        clut[i] = (glow_rgb[0], glow_rgb[1], glow_rgb[2], max(1, min(128, int(round(((i - 63) / 96.0) * 128)))))
    for i in range(160, 256):
        t = (i - 160) / 95.0
        clut[i] = (
            int(round(glow_rgb[0] + (core_rgb[0] - glow_rgb[0]) * t)),
            int(round(glow_rgb[1] + (core_rgb[1] - glow_rgb[1]) * t)),
            int(round(glow_rgb[2] + (core_rgb[2] - glow_rgb[2]) * t)),
            128,
        )

    is_grovel = (style == "grovel")
    is_deadpan = (style == "deadpan")
    max_w = 82 if is_deadpan else 118
    target_h = 17 if is_deadpan else 16

    mask_top = render_text_mask(name, max_w=max_w, target_h=target_h, is_grovel=is_grovel)
    mask_bot_core = render_text_mask(name, max_w=max_w, target_h=target_h + 1, is_grovel=is_grovel)
    bloom_wide = mask_bot_core.filter(ImageFilter.GaussianBlur(radius=3.4))
    bloom_mid = mask_bot_core.filter(ImageFilter.GaussianBlur(radius=1.7))

    pixels = bytearray(128 * 64)
    mt, mc, bw, bm = mask_top.load(), mask_bot_core.load(), bloom_wide.load(), bloom_mid.load()
    for y in range(32):
        for x in range(128):
            v = mt[x, y]
            if v >= 4:
                pixels[y * 128 + x] = max(1, min(63, int(round((v / 255.0) * 63.0))))
    for y in range(32):
        for x in range(128):
            core = mc[x, y] / 255.0
            glow = min(1.0, (bm[x, y] / 255.0) * 1.55 + (bw[x, y] / 255.0) * 1.15)
            if core > 0.08:
                pixels[(y + 32) * 128 + x] = min(255, max(160, 160 + int(round(min(1.0, pow(core, 0.72)) * 95.0))))
            elif glow > 0.03:
                pixels[(y + 32) * 128 + x] = min(159, max(64, 64 + int(round(min(1.0, pow(glow, 0.85)) * 95.0))))

    if is_deadpan and orig_deadpan_im is not None:
        opx = orig_deadpan_im.load()
        for y in range(64):
            for x in list(range(0, 18)) + list(range(110, 128)):
                r, g, b, a = opx[x, y]
                if a < 6:
                    continue
                lum = (r + g + b) / (3.0 * 255.0)
                if y < 32:
                    pixels[y * 128 + x] = max(1, min(63, int(round((a / 255.0) * (0.25 + 0.75 * lum) * 63.0))))
                else:
                    if a >= 200 and lum > 0.45:
                        pixels[y * 128 + x] = min(255, max(160, 160 + int(round(((lum - 0.45) / 0.55) * 95.0))))
                    else:
                        pixels[y * 128 + x] = max(64, min(159, 64 + int(round((a / 255.0) * (0.35 + 0.65 * lum) * 95.0))))

    hdr = bytearray(base_header)
    hdr[0x0F] = 0x56  # 'V' signature marker for Vex (distinct from Gene 0x00 and GodlyHandMan 0x53 'S')
    blob = bytes(hdr) + bytes(pixels) + csm1_swizzle_clut(clut)
    assert len(blob) == 9280
    return blob


def encode_gh_message(name, color_code):
    out = []
    if color_code != 0:
        out.extend([0xB602, color_code])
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
    orig_tm2s = read_core_usa_tm2s()
    base_hdr = orig_tm2s[0][:0x40]
    orig_deadpan_im = decode_tm2_to_rgba(orig_tm2s[12])

    tm2_by_sub = [None] * 31
    msg_by_reel = [None] * 31
    names_by_sub = [""] * 31

    for reel_id, msg_id, sub_idx, style, msg_col, gene_orig, vex_name in SUMMONER_ROULETTE_MOVES:
        tm2_by_sub[sub_idx] = build_summoner_tm2(base_hdr, vex_name, style, orig_deadpan_im)
        msg_by_reel[reel_id] = encode_gh_message(vex_name, msg_col)
        names_by_sub[sub_idx] = vex_name

    assert all(b is not None for b in tm2_by_sub)
    assert all(m is not None for m in msg_by_reel)

    # Render visual verification contact sheet
    cols, rows = 4, 8
    sheet = Image.new("RGB", (cols * 144, rows * 80), (14, 12, 18))
    for idx in range(31):
        im = decode_tm2_to_rgba(tm2_by_sub[idx])
        r, c = idx // cols, idx % cols
        bg = Image.new("RGBA", (128, 64), (16, 14, 22, 255))
        bg.alpha_composite(im)
        sheet.paste(bg.convert("RGB"), (c * 144 + 8, r * 80 + 8))
    os.makedirs(os.path.dirname(PREVIEW_PNG), exist_ok=True)
    sheet.save(PREVIEW_PNG)
    print(f"[ROULETTE] Saved preview sheet {PREVIEW_PNG}")

    out_h = os.path.join(REPO_ROOT, "path-b", "compat", "SummonerRouletteData.h")
    out_cpp = os.path.join(REPO_ROOT, "path-b", "compat", "SummonerRouletteData.cpp")

    with open(out_h, "w") as f:
        f.write("""#pragma once

#include <cstddef>
#include <cstdint>

namespace pcsx2gs
{
    constexpr uint32_t kSummonerRouletteCount = 31u;
    constexpr uint32_t kSummonerRouletteTm2Size = 9280u;
    constexpr uint8_t kSummonerRouletteTm2SigByte = 0x56u; // 'V' in reserved TIM2 header byte +0x0f

    const uint8_t *GetSummonerRouletteTm2(uint32_t coreUsaSubIdx);
    const uint16_t *GetSummonerRouletteMsg(uint32_t reelId, size_t &outUnitCount);
} // namespace pcsx2gs
""")

    lines = [
        "// Auto-generated by summoner_assets/scripts/build_summoner_roulette.py — DO NOT HAND-EDIT.",
        '#include "SummonerRouletteData.h"',
        "",
        "namespace pcsx2gs",
        "{",
        "    namespace",
        "    {",
        "        alignas(16) static const uint8_t kSummonerRouletteTm2[31][9280] = {",
    ]
    for si in range(31):
        blob = tm2_by_sub[si]
        lines.append(f"            {{ // sub[{si}]: {names_by_sub[si]}")
        for i in range(0, len(blob), 16):
            lines.append("                " + ",".join(f"0x{b:02x}" for b in blob[i:i+16]) + ",")
        lines.append("            },")
    lines.append("        };")
    lines.append("")

    for ri in range(31):
        arr = msg_by_reel[ri]
        lines.append(f"        static const uint16_t kSummonerMsg_{ri:02d}[{len(arr)}] = {{ " +
                     ", ".join(f"0x{u:04x}u" for u in arr) + " };")
    lines.append("")
    lines.append("        struct MsgRef { const uint16_t *data; size_t len; };")
    lines.append("        static const MsgRef kSummonerMsgs[31] = {")
    for ri in range(31):
        lines.append(f"            {{ kSummonerMsg_{ri:02d}, {len(msg_by_reel[ri])}u }},")
    lines.append("        };")
    lines.append("    } // namespace")
    lines.append("")
    lines.append("    const uint8_t *GetSummonerRouletteTm2(uint32_t coreUsaSubIdx)")
    lines.append("    {")
    lines.append("        return (coreUsaSubIdx < kSummonerRouletteCount) ? kSummonerRouletteTm2[coreUsaSubIdx] : nullptr;")
    lines.append("    }")
    lines.append("")
    lines.append("    const uint16_t *GetSummonerRouletteMsg(uint32_t reelId, size_t &outUnitCount)")
    lines.append("    {")
    lines.append("        if (reelId >= kSummonerRouletteCount) { outUnitCount = 0u; return nullptr; }")
    lines.append("        outUnitCount = kSummonerMsgs[reelId].len;")
    lines.append("        return kSummonerMsgs[reelId].data;")
    lines.append("    }")
    lines.append("} // namespace pcsx2gs")
    lines.append("")

    with open(out_cpp, "w") as f:
        f.write("\n".join(lines))
    print(f"[ROULETTE] Wrote {out_h} and {out_cpp} (31 TIM2 plaques + 31 Bank 3 glyph messages)")


if __name__ == "__main__":
    main()
