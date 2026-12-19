#!/usr/bin/env python3
import argparse
import glob
import os
import struct

REPO_PATH_B = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
DEFAULT_COMPAT_DIR = os.path.join(REPO_PATH_B, "compat")

SPECIAL2 = {
    0x00: "ADDAx", 0x01: "ADDAy", 0x02: "ADDAz", 0x03: "ADDAw",
    0x04: "SUBAx", 0x05: "SUBAy", 0x06: "SUBAz", 0x07: "SUBAw",
    0x08: "MADDAx", 0x09: "MADDAy", 0x0A: "MADDAz", 0x0B: "MADDAw",
    0x0C: "MSUBAx", 0x0D: "MSUBAy", 0x0E: "MSUBAz", 0x0F: "MSUBAw",
    0x10: "ITOF0", 0x11: "ITOF4", 0x12: "ITOF12", 0x13: "ITOF15",
    0x14: "FTOI0", 0x15: "FTOI4", 0x16: "FTOI12", 0x17: "FTOI15",
    0x18: "MULAx", 0x19: "MULAy", 0x1A: "MULAz", 0x1B: "MULAw",
    0x1C: "MULAq", 0x1D: "ABS", 0x1E: "MULAi", 0x1F: "CLIP",
    0x20: "ADDAq", 0x21: "MADDAq", 0x22: "ADDAi", 0x23: "MADDAi",
    0x24: "SUBAq", 0x25: "MSUBAq", 0x26: "SUBAi", 0x27: "MSUBAi",
    0x28: "ADDA", 0x29: "MADDA", 0x2A: "MULA", 0x2F: "NOP",
    0x2C: "SUBA", 0x2D: "MSUBA", 0x2E: "OPMULA",
}

UPPER_BASE = {
    0x00: "ADDx", 0x01: "ADDy", 0x02: "ADDz", 0x03: "ADDw",
    0x04: "SUBx", 0x05: "SUBy", 0x06: "SUBz", 0x07: "SUBw",
    0x08: "MADDx", 0x09: "MADDy", 0x0A: "MADDz", 0x0B: "MADDw",
    0x0C: "MSUBx", 0x0D: "MSUBy", 0x0E: "MSUBz", 0x0F: "MSUBw",
    0x10: "MAXx", 0x11: "MAXy", 0x12: "MAXz", 0x13: "MAXw",
    0x14: "MINIx", 0x15: "MINIy", 0x16: "MINIz", 0x17: "MINIw",
    0x18: "MULx", 0x19: "MULy", 0x1A: "MULz", 0x1B: "MULw",
    0x1C: "MULq", 0x1D: "MAXi", 0x1E: "MULi", 0x1F: "MINIi",
    0x20: "ADDq", 0x21: "MADDq", 0x22: "ADDi", 0x23: "MADDi",
    0x24: "SUBq", 0x25: "MSUBq", 0x26: "SUBi", 0x27: "MSUBi",
    0x28: "ADD", 0x29: "MADD", 0x2A: "MUL", 0x2B: "MAX",
    0x2C: "SUB", 0x2D: "MSUB", 0x2E: "OPMSUB", 0x2F: "MINI",
}

LOWER_OP6 = {
    0x00: "LQ", 0x01: "SQ", 0x04: "ILW", 0x05: "ISW",
    0x08: "IADDIU", 0x09: "ISUBIU",
    0x10: "FCEQ", 0x11: "FCSET", 0x12: "FCAND", 0x13: "FCOR",
    0x14: "FSEQ", 0x15: "FSSET", 0x16: "FSAND", 0x17: "FSOR",
    0x18: "FMEQ", 0x1A: "FMAND", 0x1B: "FMOR",
    0x1C: "FCGET",
    0x20: "B", 0x21: "BAL", 0x24: "JR", 0x25: "JALR",
    0x28: "IBEQ", 0x29: "IBNE", 0x2C: "IBLTZ", 0x2D: "IBGTZ",
    0x2E: "IBLEZ", 0x2F: "IBGEZ",
}

LOWER_40_BASE = {
    0x30: "IADD", 0x31: "ISUB", 0x32: "IADDI",
    0x34: "IAND", 0x35: "IOR",
}

LOWER_40_SPEC = {
    0x30: "MOVE", 0x31: "MR32",
    0x34: "LQI", 0x35: "SQI", 0x36: "LQD", 0x37: "SQD",
    0x38: "DIV", 0x39: "SQRT", 0x3A: "RSQRT", 0x3B: "WAITQ",
    0x3C: "MTIR", 0x3D: "MFIR", 0x3E: "ILWR", 0x3F: "ISWR",
    0x40: "RNEXT", 0x41: "RGET", 0x42: "RINIT", 0x43: "RXOR",
    0x64: "MFP", 0x68: "XTOP", 0x69: "XITOP", 0x6C: "XGKICK",
    0x70: "ESADD", 0x71: "ERSADD", 0x72: "ELENG", 0x73: "ERLENG",
    0x74: "EATANxy", 0x75: "EATANxz", 0x76: "ESUM", 0x78: "ESQRT",
    0x79: "ERSQRT", 0x7A: "ERCPR", 0x7B: "WAITP", 0x7C: "ESIN",
    0x7D: "EATAN", 0x7E: "EEXP",
}

FMAC_UPPER = {
    "ADDx", "ADDy", "ADDz", "ADDw", "SUBx", "SUBy", "SUBz", "SUBw",
    "MADDx", "MADDy", "MADDz", "MADDw", "MSUBx", "MSUBy", "MSUBz", "MSUBw",
    "MULx", "MULy", "MULz", "MULw", "MULq", "MULi", "ADDq", "MADDq",
    "ADDi", "MADDi", "SUBq", "MSUBq", "SUBi", "MSUBi", "ADD", "MADD",
    "MUL", "SUB", "MSUB", "OPMSUB",
    "ADDAx", "ADDAy", "ADDAz", "ADDAw", "SUBAx", "SUBAy", "SUBAz", "SUBAw",
    "MADDAx", "MADDAy", "MADDAz", "MADDAw", "MSUBAx", "MSUBAy", "MSUBAz", "MSUBAw",
    "MULAx", "MULAy", "MULAz", "MULAw", "MULAq", "MULAi", "ADDAq", "MADDAq",
    "ADDAi", "MADDAi", "SUBAq", "MSUBAq", "SUBAi", "MSUBAi", "ADDA", "MADDA",
    "MULA", "SUBA", "MSUBA", "OPMULA",
}

BRANCH_OPS = {"B", "BAL", "JR", "JALR", "IBEQ", "IBNE", "IBLTZ", "IBGTZ", "IBLEZ", "IBGEZ"}


def fnv1a64(data: bytes) -> int:
    h = 0xCBF29CE484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def s11(v: int) -> int:
    v &= 0x7FF
    return v - 0x800 if (v & 0x400) else v


def s5(v: int) -> int:
    v &= 0x1F
    return v - 0x20 if (v & 0x10) else v


def decode_upper(hi: int):
    op = hi & 0x3F
    dest = (hi >> 21) & 0xF
    ft = (hi >> 16) & 0x1F
    fs = (hi >> 11) & 0x1F
    fd = (hi >> 6) & 0x1F
    if op >= 0x3C:
        sub2 = (fd << 2) | (op & 3)
        return SPECIAL2[sub2], dest, ft, fs, fd
    return UPPER_BASE[op], dest, ft, fs, fd


def decode_lower(lo: int, hi: int):
    if hi & 0x80000000:
        return "LOI", lo
    if lo == 0x8000033C:
        return "LNOP", lo
    op6 = (lo >> 25) & 0x7F
    if op6 in LOWER_OP6:
        return LOWER_OP6[op6], lo
    if op6 == 0x40:
        low6 = lo & 0x3F
        if low6 in LOWER_40_BASE:
            return LOWER_40_BASE[low6], lo
        if low6 >= 0x3C:
            fd = (lo >> 6) & 0x1F
            sub2 = (fd << 2) | (low6 & 3)
            return LOWER_40_SPEC[sub2], lo
    raise ValueError(f"Unknown lower op lo={lo:#010x}")


def find_mac_producers(insns: dict) -> set:
    preds = {pc: set() for pc in insns}
    delay_slots = set()
    for pc, (lo, hi, u, l) in insns.items():
        if ((hi >> 30) & 1) or (l[0] in BRANCH_OPS):
            ds = (pc + 8) & 0x3FF8
            if ds in preds:
                delay_slots.add(ds)
                preds[ds].add(pc)

    for pc, (lo, hi, u, l) in insns.items():
        if pc in delay_slots or ((hi >> 30) & 1):
            continue
        lname = l[0]
        if lname in ("B", "BAL", "IBEQ", "IBNE", "IBLTZ", "IBGTZ", "IBLEZ", "IBGEZ"):
            ds = (pc + 8) & 0x3FF8
            tgt = (pc + 8 + s11(lo) * 8) & 0x3FF8
            if tgt in preds:
                preds[tgt].add(ds)
            if lname not in ("B", "BAL") and ((pc + 16) & 0x3FF8) in preds:
                preds[(pc + 16) & 0x3FF8].add(ds)
        elif lname in ("JR", "JALR"):
            pass
        else:
            nxt = (pc + 8) & 0x3FF8
            if nxt in preds:
                preds[nxt].add(pc)

    fmands = [pc for pc, v in sorted(insns.items()) if v[3][0] in ("FMAND", "FMEQ", "FMOR")]
    reach = set()
    for fpc in fmands:
        frontier = {fpc}
        visited = {fpc}
        for _ in range(14):
            nxt = set()
            for cur in frontier:
                for pr in preds.get(cur, ()):
                    if pr not in visited:
                        visited.add(pr)
                        nxt.add(pr)
            frontier = nxt
        for vpc in visited:
            if vpc != fpc and insns[vpc][2][0] in FMAC_UPPER:
                reach.add(vpc)
    return reach


def vf_expr(r: int) -> str:
    return "vf0" if r == 0 else f"vf{r}"


def vi_expr(r: int) -> str:
    return "0" if r == 0 else f"vi{r}"


def upper_io(uname: str, udest: int, ft: int, fs: int, fd: int):
    vf_r = set()
    vf_w = set()
    acc_r = False
    acc_w = False
    reads_q = False
    reads_i = False
    uses_clip = False

    if uname == "NOP":
        return vf_r, vf_w, acc_r, acc_w, reads_q, reads_i, uses_clip
    if uname == "CLIP":
        if fs > 0: vf_r.add(fs)
        if ft > 0: vf_r.add(ft)
        return vf_r, vf_w, False, False, False, False, True
    if uname in ("ITOF0", "ITOF4", "ITOF12", "ITOF15", "FTOI0", "FTOI4", "FTOI12", "FTOI15", "ABS"):
        if fs > 0: vf_r.add(fs)
        if udest != 0 and ft > 0:
            vf_w.add(ft)
            if udest != 0xF:
                vf_r.add(ft)  # Partial lane write blends with old ft!
        return vf_r, vf_w, False, False, False, False, False

    is_acc = uname.startswith(("ADDA", "SUBA", "MULA", "MADDA", "MSUBA", "OPMULA"))
    uses_acc_in = uname.startswith(("MADD", "MSUB", "MADDA", "MSUBA", "OPMSUB"))
    if uses_acc_in:
        acc_r = True
    if uname.endswith("q"):
        reads_q = True
        if fs > 0: vf_r.add(fs)
    elif uname.endswith("i") and uname != "MINI":
        reads_i = True
        if fs > 0: vf_r.add(fs)
    else:
        if fs > 0: vf_r.add(fs)
        if ft > 0: vf_r.add(ft)

    if udest != 0:
        if is_acc:
            acc_w = True
            if udest != 0xF:
                acc_r = True
        elif fd > 0:
            vf_w.add(fd)
            if udest != 0xF:
                vf_r.add(fd)
    return vf_r, vf_w, acc_r, acc_w, reads_q, reads_i, uses_clip


def lower_io(lname: str, lo: int):
    vf_r = set()
    vf_w = set()
    vi_r = set()
    vi_w = {}  # reg -> latency
    ldest = (lo >> 21) & 0xF
    lit = (lo >> 16) & 0x1F
    lis = (lo >> 11) & 0x1F
    lid = (lo >> 6) & 0x1F
    flags = set()

    if lname in ("LNOP", "B"):
        pass
    elif lname == "LOI":
        flags.add("I_W")
    elif lname == "WAITQ":
        flags.add("Q_R")
    elif lname == "WAITP":
        flags.add("P_R")
    elif lname == "MFP":
        if lit > 0 and ldest != 0:
            vf_w.add(lit)
            if ldest != 0xF: vf_r.add(lit)
        flags.add("P_R")
    elif lname == "LQ":
        if lis > 0: vi_r.add(lis)
        if lit > 0 and ldest != 0:
            vf_w.add(lit)
            if ldest != 0xF: vf_r.add(lit)
    elif lname == "LQI":
        if lis > 0:
            vi_r.add(lis)
            vi_w[lis] = 1
        if lit > 0 and ldest != 0:
            vf_w.add(lit)
            if ldest != 0xF: vf_r.add(lit)
    elif lname == "SQ":
        if lis > 0: vf_r.add(lis)
        if lit > 0: vi_r.add(lit)
    elif lname in ("SQI", "SQD"):
        if lis > 0: vf_r.add(lis)
        if lit > 0:
            vi_r.add(lit)
            vi_w[lit] = 1
    elif lname in ("ILW", "ILWR"):
        if lis > 0: vi_r.add(lis)
        if lit > 0 and ldest != 0:
            vi_w[lit] = 4
    elif lname in ("ISW", "ISWR"):
        if lit > 0: vi_r.add(lit)
        if lis > 0: vi_r.add(lis)
    elif lname in ("IADD", "ISUB", "IAND", "IOR"):
        if lis > 0: vi_r.add(lis)
        if lit > 0: vi_r.add(lit)
        if lid > 0: vi_w[lid] = 1
    elif lname in ("IADDI", "IADDIU", "ISUBIU"):
        if lis > 0: vi_r.add(lis)
        if lit > 0: vi_w[lit] = 1
    elif lname in ("MOVE", "MR32"):
        if lis > 0: vf_r.add(lis)
        if lit > 0 and ldest != 0:
            vf_w.add(lit)
            if ldest != 0xF: vf_r.add(lit)
    elif lname == "MTIR":
        if lis > 0: vf_r.add(lis)
        if lit > 0: vi_w[lit] = 4
    elif lname == "DIV":
        if lis > 0: vf_r.add(lis)
        if lit > 0: vf_r.add(lit)
        flags.add("Q_W")
    elif lname == "ERLENG":
        if lis > 0: vf_r.add(lis)
        flags.add("P_W")
    elif lname == "XTOP":
        if lit > 0: vi_w[lit] = 1
    elif lname == "XGKICK":
        if lis > 0: vi_r.add(lis)
        flags.add("XGKICK")
    elif lname in ("FCAND", "FCOR"):
        vi_w[1] = 1
        flags.add("CLIP_R")
    elif lname == "FCGET":
        if lit > 0: vi_w[lit] = 1
        flags.add("CLIP_R")
    elif lname == "FMAND":
        if lis > 0: vi_r.add(lis)
        if lit > 0: vi_w[lit] = 1
        flags.add("MAC_R")
    elif lname == "BAL":
        if lit > 0: vi_w[lit] = 1
    elif lname in ("JR", "JALR"):
        if lis > 0: vi_r.add(lis)
        if lname == "JALR" and lit > 0: vi_w[lit] = 1
    elif lname in ("IBEQ", "IBNE"):
        if lis > 0: vi_r.add(lis)
        if lit > 0: vi_r.add(lit)
    elif lname in ("IBLTZ", "IBGTZ", "IBLEZ", "IBGEZ"):
        if lis > 0: vi_r.add(lis)
    else:
        raise ValueError(f"Unhandled lower_io {lname}")
    return vf_r, vf_w, vi_r, vi_w, flags


def raw_stall_io(uname, udest, ft, fs, fd, lname, lo):
    # Pure hardware RAW stall inputs/outputs (partial-write destination does NOT stall on old dest, only source operands stall)
    u_vfr = set()
    if uname != "NOP":
        if uname in ("ITOF0", "ITOF4", "ITOF12", "ITOF15", "FTOI0", "FTOI4", "FTOI12", "FTOI15", "ABS"):
            if fs > 0: u_vfr.add(fs)
        elif uname.endswith("q") or (uname.endswith("i") and uname != "MINI"):
            if fs > 0: u_vfr.add(fs)
        else:
            if fs > 0: u_vfr.add(fs)
            if ft > 0: u_vfr.add(ft)
    _, u_vfw, _, _, _, _, _ = upper_io(uname, udest, ft, fs, fd)
    _, l_vfw, l_vir, l_viw, _ = lower_io(lname, lo)
    l_vfr = set()
    lit = (lo >> 16) & 0x1F
    lis = (lo >> 11) & 0x1F
    if lname in ("SQ", "SQI", "SQD", "MOVE", "MR32", "MTIR", "ERLENG") and lis > 0:
        l_vfr.add(lis)
    elif lname == "DIV":
        if lis > 0: l_vfr.add(lis)
        if lit > 0: l_vfr.add(lit)
    return (u_vfr | l_vfr), l_vir, (u_vfw | l_vfw), l_viw


def emit_pair_fast(pc: int, lo: int, hi: int, u, l, rel_sc: int, mac_producers: set, has_xgkick_in_sub: bool, indent: str = "    "):
    lines = []
    uname, udest, ft, fs, fd = u
    lname, _ = l
    sc_expr = f"(cyc + {rel_sc}u)" if rel_sc else "cyc"

    _, _, _, _, reads_q, _, _ = upper_io(uname, udest, ft, fs, fd)

    if lname == "WAITQ":
        lines.append(f"{indent}if ({sc_expr} < qReady) cyc = qReady - {rel_sc}u;")
        lines.append(f"{indent}qCur = qPipe;")
    elif lname == "DIV":
        lines.append(f"{indent}if ({sc_expr} < qReady) {{ cyc = qReady - {rel_sc}u; qCur = qPipe; }}")
        lines.append(f"{indent}else if ({sc_expr} >= qReady) {{ qCur = qPipe; }}")
    elif reads_q:
        lines.append(f"{indent}if ({sc_expr} >= qReady) qCur = qPipe;")

    if lname == "WAITP":
        lines.append(f"{indent}if ({sc_expr} < pReady) cyc = pReady - {rel_sc}u;")
        lines.append(f"{indent}pCur = pPipe;")
    elif lname == "ERLENG":
        lines.append(f"{indent}if ({sc_expr} < pReady) {{ cyc = pReady - {rel_sc}u; pCur = pPipe; }}")
        lines.append(f"{indent}else if ({sc_expr} >= pReady) {{ pCur = pPipe; }}")
    elif lname == "MFP":
        lines.append(f"{indent}if ({sc_expr} >= pReady) pCur = pPipe;")

    # Check if Upper and Lower have any register conflict requiring temp staging
    # (Always staging uRaw / lRaw in local block scope is zero-cost in SSA and 100% hazard-free!)
    lines.append(f"{indent}{{")
    ind = indent + "    "

    u_writes_vf = 0
    u_writes_acc = False
    is_mac_prod = pc in mac_producers
    s_expr = vf_expr(fs)
    t_expr = vf_expr(ft)

    if uname != "NOP":
        if uname == "CLIP":
            lines.append(f"{ind}PushClip(clipQ, clipCount, clipCur, {sc_expr} + 4u, VuClip6({s_expr}, {t_expr}));")
        elif uname in ("ITOF0", "ITOF4", "ITOF12", "ITOF15", "FTOI0", "FTOI4", "FTOI12", "FTOI15", "ABS"):
            if udest != 0 and ft != 0:
                u_writes_vf = ft
                conv_map = {
                    "ABS": f"VuAbs({s_expr})",
                    "ITOF0": f"vcvtq_f32_s32(vreinterpretq_s32_f32({s_expr}))",
                    "ITOF4": f"vcvtq_n_f32_s32(vreinterpretq_s32_f32({s_expr}), 4)",
                    "ITOF12": f"vcvtq_n_f32_s32(vreinterpretq_s32_f32({s_expr}), 12)",
                    "ITOF15": f"vcvtq_n_f32_s32(vreinterpretq_s32_f32({s_expr}), 15)",
                    "FTOI0": f"vreinterpretq_f32_s32(vcvtq_s32_f32({s_expr}))",
                    "FTOI4": f"vreinterpretq_f32_s32(vcvtq_n_s32_f32({s_expr}, 4))",
                    "FTOI12": f"vreinterpretq_f32_s32(vcvtq_n_s32_f32({s_expr}, 12))",
                    "FTOI15": f"vreinterpretq_f32_s32(vcvtq_n_s32_f32({s_expr}, 15))",
                }
                lines.append(f"{ind}const float32x4_t uRaw = {conv_map[uname]};")
        else:
            is_acc = uname.startswith(("ADDA", "SUBA", "MULA", "MADDA", "MSUBA", "OPMULA"))
            bc_map = {"x": 0, "y": 1, "z": 2, "w": 3}
            last_ch = uname[-1]
            has_bc = last_ch in bc_map and uname not in ("MAX", "SUBA")

            if uname == "OPMULA":
                expr = f"VuOpMul({s_expr}, {t_expr})"
            elif uname == "OPMSUB":
                expr = f"vsubq_f32(acc, VuOpMul({s_expr}, {t_expr}))"
            elif has_bc:
                bc = bc_map[last_ch]
                base = uname[:-1]
                if ft == 0 and bc < 3:
                    bvec = "vdupq_n_f32(0.0f)"
                elif ft == 0 and bc == 3:
                    bvec = "vdupq_n_f32(1.0f)"
                else:
                    bvec = f"vdupq_laneq_f32({t_expr}, {bc})"

                if base in ("ADD", "ADDA"):
                    expr = f"vaddq_f32({s_expr}, {bvec})"
                elif base in ("SUB", "SUBA"):
                    expr = f"vsubq_f32({s_expr}, {bvec})"
                elif base in ("MUL", "MULA"):
                    expr = f"VuZeroSign({s_expr})" if (ft == 0 and bc < 3) else f"vmulq_f32({s_expr}, {bvec})"
                elif base in ("MADD", "MADDA"):
                    if is_mac_prod or ft == 0:
                        prod = f"VuZeroSign({s_expr})" if (ft == 0 and bc < 3) else f"vmulq_f32({s_expr}, {bvec})"
                        expr = f"vaddq_f32(acc, {prod})"
                    else:
                        expr = f"vfmaq_laneq_f32(acc, {s_expr}, {t_expr}, {bc})"
                elif base in ("MSUB", "MSUBA"):
                    if is_mac_prod or ft == 0:
                        prod = f"VuZeroSign({s_expr})" if (ft == 0 and bc < 3) else f"vmulq_f32({s_expr}, {bvec})"
                        expr = f"vsubq_f32(acc, {prod})"
                    else:
                        expr = f"vfmsq_laneq_f32(acc, {s_expr}, {t_expr}, {bc})"
                elif base == "MAX":
                    expr = f"vmaxq_f32({s_expr}, {bvec})"
                elif base == "MINI":
                    expr = f"vminq_f32({s_expr}, {bvec})"
            elif uname.endswith(("q", "i")) and uname != "MINI":
                sv = "vdupq_n_f32(qCur)" if uname[-1] == "q" else "vdupq_n_f32(regI)"
                base = uname[:-1]
                if base in ("ADD", "ADDA"):
                    expr = f"vaddq_f32({s_expr}, {sv})"
                elif base in ("SUB", "SUBA"):
                    expr = f"vsubq_f32({s_expr}, {sv})"
                elif base in ("MUL", "MULA"):
                    expr = f"vmulq_f32({s_expr}, {sv})"
                elif base in ("MADD", "MADDA"):
                    expr = f"vaddq_f32(acc, vmulq_f32({s_expr}, {sv}))" if is_mac_prod else f"vfmaq_f32(acc, {s_expr}, {sv})"
                elif base in ("MSUB", "MSUBA"):
                    expr = f"vsubq_f32(acc, vmulq_f32({s_expr}, {sv}))" if is_mac_prod else f"vfmsq_f32(acc, {s_expr}, {sv})"
                elif base == "MAX":
                    expr = f"vmaxq_f32({s_expr}, {sv})"
                elif base == "MINI":
                    expr = f"vminq_f32({s_expr}, {sv})"
            else:
                if uname in ("ADD", "ADDA"):
                    expr = f"vaddq_f32({s_expr}, {t_expr})"
                elif uname in ("SUB", "SUBA"):
                    expr = f"vsubq_f32({s_expr}, {t_expr})"
                elif uname in ("MUL", "MULA"):
                    expr = f"vmulq_f32({s_expr}, {t_expr})"
                elif uname in ("MADD", "MADDA"):
                    expr = f"vaddq_f32(acc, vmulq_f32({s_expr}, {t_expr}))" if is_mac_prod else f"vfmaq_f32(acc, {s_expr}, {t_expr})"
                elif uname in ("MSUB", "MSUBA"):
                    expr = f"vsubq_f32(acc, vmulq_f32({s_expr}, {t_expr}))" if is_mac_prod else f"vfmsq_f32(acc, {s_expr}, {t_expr})"
                elif uname == "MAX":
                    expr = f"vmaxq_f32({s_expr}, {t_expr})"
                elif uname == "MINI":
                    expr = f"vminq_f32({s_expr}, {t_expr})"

            need_val = (udest != 0 and (is_acc or fd != 0)) or is_mac_prod
            if need_val:
                lines.append(f"{ind}float32x4_t uRaw = {expr};")
                if is_mac_prod:
                    lines.append(f"{ind}PushMac(macQ, macCount, macCur, {sc_expr} + 4u, ComputeMac<{udest}u>(uRaw));")
                if is_acc and udest != 0:
                    u_writes_acc = True
                elif (not is_acc) and udest != 0 and fd != 0:
                    u_writes_vf = fd

    l_writes_vf = 0
    ldest = (lo >> 21) & 0xF
    lit = (lo >> 16) & 0x1F
    lis = (lo >> 11) & 0x1F
    lid = (lo >> 6) & 0x1F
    br_info = None

    if lname in ("LNOP", "WAITQ", "WAITP"):
        pass
    elif lname == "MFP":
        if lit != 0 and ldest != 0:
            l_writes_vf = lit
            lines.append(f"{ind}const float32x4_t lRaw = vdupq_n_f32(pCur);")
    elif lname == "LOI":
        lines.append(f"{ind}regI = BitCastF32(0x{lo:08x}u);")
    elif lname == "LQ":
        imm = s11(lo)
        if lit != 0 and ldest != 0:
            l_writes_vf = lit
            lines.append(f"{ind}const uint32_t qw = static_cast<uint32_t>({vi_expr(lis)} + ({imm})) & 0x3ffu;")
            lines.append(f"{ind}const float32x4_t lRaw = vld1q_f32(reinterpret_cast<const float*>(vuMem + (qw << 4)));")
    elif lname == "LQI":
        if lit != 0 and ldest != 0:
            l_writes_vf = lit
            lines.append(f"{ind}const uint32_t qw = static_cast<uint32_t>({vi_expr(lis)}) & 0x3ffu;")
            lines.append(f"{ind}const float32x4_t lRaw = vld1q_f32(reinterpret_cast<const float*>(vuMem + (qw << 4)));")
        if lis != 0:
            lines.append(f"{ind}vi{lis} = static_cast<int32_t>(static_cast<int16_t>(vi{lis} + 1));")
    elif lname == "SQ":
        imm = s11(lo)
        if has_xgkick_in_sub:
            lines.append(f"{ind}if (UNLIKELY(xgActive)) AdvanceXgkick(vu, {sc_expr}, lastXgSync, xgActive);")
        lines.append(f"{ind}const uint32_t qw = static_cast<uint32_t>({vi_expr(lit)} + ({imm})) & 0x3ffu;")
        lines.append(f"{ind}StoreQword<{ldest}u>(vuMem + (qw << 4), {vf_expr(lis)});")
    elif lname == "SQI":
        if has_xgkick_in_sub:
            lines.append(f"{ind}if (UNLIKELY(xgActive)) AdvanceXgkick(vu, {sc_expr}, lastXgSync, xgActive);")
        lines.append(f"{ind}const uint32_t qw = static_cast<uint32_t>({vi_expr(lit)}) & 0x3ffu;")
        lines.append(f"{ind}StoreQword<{ldest}u>(vuMem + (qw << 4), {vf_expr(lis)});")
        if lit != 0:
            lines.append(f"{ind}vi{lit} = static_cast<int32_t>(static_cast<int16_t>(vi{lit} + 1));")
    elif lname == "SQD":
        if has_xgkick_in_sub:
            lines.append(f"{ind}if (UNLIKELY(xgActive)) AdvanceXgkick(vu, {sc_expr}, lastXgSync, xgActive);")
        if lit != 0:
            lines.append(f"{ind}vi{lit} = static_cast<int32_t>(static_cast<int16_t>(vi{lit} - 1));")
        lines.append(f"{ind}const uint32_t qw = static_cast<uint32_t>({vi_expr(lit)}) & 0x3ffu;")
        lines.append(f"{ind}StoreQword<{ldest}u>(vuMem + (qw << 4), {vf_expr(lis)});")
    elif lname in ("ILW", "ILWR"):
        imm = 0 if lname == "ILWR" else s11(lo)
        lane = 0 if (ldest & 8) else (1 if (ldest & 4) else (2 if (ldest & 2) else 3))
        if lit != 0 and ldest != 0:
            lines.append(f"{ind}const uint32_t qw = static_cast<uint32_t>({vi_expr(lis)} + ({imm})) & 0x3ffu;")
            lines.append(f"{ind}vi{lit} = static_cast<int32_t>(*reinterpret_cast<const int16_t*>(vuMem + (qw << 4) + {lane * 4}u));")
    elif lname in ("ISW", "ISWR"):
        imm = 0 if lname == "ISWR" else s11(lo)
        if has_xgkick_in_sub:
            lines.append(f"{ind}if (UNLIKELY(xgActive)) AdvanceXgkick(vu, {sc_expr}, lastXgSync, xgActive);")
        lines.append(f"{ind}const uint32_t qw = static_cast<uint32_t>({vi_expr(lis)} + ({imm})) & 0x3ffu;")
        lines.append(f"{ind}const uint32_t u16v = static_cast<uint16_t>({vi_expr(lit)});")
        lines.append(f"{ind}uint32_t *m32 = reinterpret_cast<uint32_t*>(vuMem + (qw << 4));")
        for ln, bit in ((0, 8), (1, 4), (2, 2), (3, 1)):
            if ldest & bit:
                lines.append(f"{ind}m32[{ln}] = u16v;")
    elif lname in ("IADD", "ISUB", "IAND", "IOR"):
        if lid != 0:
            op_map = {
                "IADD": f"static_cast<int32_t>(static_cast<int16_t>({vi_expr(lis)} + {vi_expr(lit)}))",
                "ISUB": f"static_cast<int32_t>(static_cast<int16_t>({vi_expr(lis)} - {vi_expr(lit)}))",
                "IAND": f"static_cast<int32_t>(static_cast<int16_t>({vi_expr(lis)} & {vi_expr(lit)}))",
                "IOR": f"static_cast<int32_t>(static_cast<int16_t>({vi_expr(lis)} | {vi_expr(lit)}))",
            }
            lines.append(f"{ind}vi{lid} = {op_map[lname]};")
    elif lname == "IADDI":
        imm5 = s5(lid)
        if lit != 0:
            lines.append(f"{ind}vi{lit} = static_cast<int32_t>(static_cast<int16_t>({vi_expr(lis)} + ({imm5})));")
    elif lname in ("IADDIU", "ISUBIU"):
        imm15 = (((lo >> 21) & 0xF) << 11) | (lo & 0x7FF)
        if lit != 0:
            op_ch = "+" if lname == "IADDIU" else "-"
            lines.append(f"{ind}vi{lit} = static_cast<int32_t>(static_cast<int16_t>({vi_expr(lis)} {op_ch} {imm15}));")
    elif lname in ("MOVE", "MR32"):
        if lit != 0 and ldest != 0:
            l_writes_vf = lit
            if lname == "MOVE":
                lines.append(f"{ind}const float32x4_t lRaw = {vf_expr(lis)};")
            else:
                lines.append(f"{ind}const float32x4_t lRaw = vextq_f32({vf_expr(lis)}, {vf_expr(lis)}, 1);")
    elif lname == "MTIR":
        fsf = (lo >> 21) & 3
        if lit != 0:
            lines.append(f"{ind}vi{lit} = static_cast<int32_t>(static_cast<int16_t>(vgetq_lane_u32(vreinterpretq_u32_f32({vf_expr(lis)}), {fsf}) & 0xffffu));")
    elif lname == "DIV":
        ftf = (lo >> 23) & 3
        fsf = (lo >> 21) & 3
        lines.append(f"{ind}qPipe = VuDiv(vgetq_lane_u32(vreinterpretq_u32_f32({vf_expr(lis)}), {fsf}), vgetq_lane_u32(vreinterpretq_u32_f32({vf_expr(lit)}), {ftf}));")
        lines.append(f"{ind}qReady = {sc_expr} + 7u;")
    elif lname == "ERLENG":
        lines.append(f"{ind}pPipe = VuErleng({vf_expr(lis)});")
        lines.append(f"{ind}pReady = {sc_expr} + 24u;")
    elif lname == "XTOP":
        if lit != 0:
            lines.append(f"{ind}vi{lit} = static_cast<int32_t>((*reinterpret_cast<const uint32_t*>(vu + 0x288)) & 0x3ffu);")
    elif lname == "XGKICK":
        lines.append(f"{ind}ExecuteXgkick(vu, {sc_expr}, lastXgSync, xgActive, static_cast<uint16_t>({vi_expr(lis)}));")
    elif lname == "FCAND":
        imm24 = lo & 0xFFFFFF
        lines.append(f"{ind}RetireClip(clipQ, clipCount, clipCur, {sc_expr});")
        lines.append(f"{ind}vi1 = ((clipCur & 0x{imm24:06x}u) != 0u) ? 1 : 0;")
    elif lname == "FCOR":
        imm24 = lo & 0xFFFFFF
        lines.append(f"{ind}RetireClip(clipQ, clipCount, clipCur, {sc_expr});")
        lines.append(f"{ind}vi1 = (((clipCur | 0x{imm24:06x}u) & 0xffffffu) == 0xffffffu) ? 1 : 0;")
    elif lname == "FCGET":
        lines.append(f"{ind}RetireClip(clipQ, clipCount, clipCur, {sc_expr});")
        if lit != 0:
            lines.append(f"{ind}vi{lit} = static_cast<int32_t>(clipCur & 0xfffu);")
    elif lname == "FMAND":
        lines.append(f"{ind}RetireMac(macQ, macCount, macCur, {sc_expr});")
        if lit != 0:
            lines.append(f"{ind}vi{lit} = static_cast<int32_t>(static_cast<uint16_t>({vi_expr(lis)}) & static_cast<uint16_t>(macCur));")
    elif lname == "B":
        tgt = (pc + 8 + s11(lo) * 8) & 0x3FF8
        br_info = ("UNCOND", tgt)
    elif lname == "BAL":
        tgt = (pc + 8 + s11(lo) * 8) & 0x3FF8
        if lit != 0:
            ret_qw = ((pc + 16) & 0x3FF8) >> 3
            lines.append(f"{ind}vi{lit} = {ret_qw};")
        br_info = ("UNCOND", tgt)
    elif lname == "JR":
        lines.append(f"{ind}jrTarget = (static_cast<uint32_t>({vi_expr(lis)}) << 3) & 0x3ff8u;")
        br_info = ("JR", lis)
    elif lname in ("IBEQ", "IBNE", "IBGTZ"):
        tgt = (pc + 8 + s11(lo) * 8) & 0x3FF8
        if lname == "IBEQ":
            cond = f"({vi_expr(lis)} == {vi_expr(lit)})"
        elif lname == "IBNE":
            cond = f"({vi_expr(lis)} != {vi_expr(lit)})"
        elif lname == "IBGTZ":
            cond = f"({vi_expr(lis)} > 0)"
        lines.append(f"{ind}brTaken = {cond};")
        br_info = ("COND", tgt, (pc + 16) & 0x3FF8)

    if l_writes_vf != 0:
        lines.append(f"{ind}vf{l_writes_vf} = BlendDest<{ldest}u>(vf{l_writes_vf}, lRaw);")
    if u_writes_acc:
        lines.append(f"{ind}acc = BlendDest<{udest}u>(acc, uRaw);")
    if u_writes_vf != 0:
        lines.append(f"{ind}vf{u_writes_vf} = BlendDest<{udest}u>(vf{u_writes_vf}, uRaw);")

    lines.append(f"{indent}}}")
    return lines, br_info


class BasicBlock:
    def __init__(self, start_pc: int, pcs: list, insns: dict):
        self.start_pc = start_pc
        self.pcs = pcs
        self.rel_sc = []
        self.first_vf_read = {}
        self.first_vi_read = {}
        vf_rdy = {}
        vi_rdy = {}
        t = 0
        for pc in pcs:
            lo, hi, u, l = insns[pc]
            uname, udest, ft, fs, fd = u
            lname, _ = l
            vfr, vir, vfw, viw = raw_stall_io(uname, udest, ft, fs, fd, lname, lo)
            for r in vfr:
                if r not in vf_rdy:
                    self.first_vf_read.setdefault(r, t)
                else:
                    t = max(t, vf_rdy[r])
            for r in vir:
                if r not in vi_rdy:
                    self.first_vi_read.setdefault(r, t)
                else:
                    t = max(t, vi_rdy[r])
            self.rel_sc.append(t)
            for r in vfw:
                vf_rdy[r] = t + 4
            for r, lat in viw.items():
                vi_rdy[r] = t + lat
            t += 1
        self.total_cycles = t
        self.rem_vf = {r: rdy - t for r, rdy in vf_rdy.items() if rdy > t}
        self.rem_vi = {r: rdy - t for r, rdy in vi_rdy.items() if rdy > t}


def edge_stall(src: BasicBlock, dst: BasicBlock) -> int:
    st = 0
    for r, rem in src.rem_vf.items():
        if r in dst.first_vf_read and rem > dst.first_vf_read[r]:
            st = max(st, rem - dst.first_vf_read[r])
    for r, rem in src.rem_vi.items():
        if r in dst.first_vi_read and rem > dst.first_vi_read[r]:
            st = max(st, rem - dst.first_vi_read[r])
    return st


def emit_subregion_fn(fn_name: str, sub_insns: dict, entry_pcs: list, mac_producers: set) -> str:
    # Identify leaders within sub_insns
    leaders = set(entry_pcs)
    bal_returns_by_reg = {}
    backward_targets = set()
    delay_slots = set()

    for pc, (lo, hi, u, l) in sorted(sub_insns.items()):
        ebit = (hi >> 30) & 1
        lname = l[0]
        if ebit or lname in BRANCH_OPS:
            delay_slots.add((pc + 8) & 0x3FF8)
            nxt = (pc + 16) & 0x3FF8
            if nxt in sub_insns:
                leaders.add(nxt)
        if lname in ("B", "BAL", "IBEQ", "IBNE", "IBLTZ", "IBGTZ", "IBLEZ", "IBGEZ"):
            tgt = (pc + 8 + s11(lo) * 8) & 0x3FF8
            if tgt in sub_insns:
                leaders.add(tgt)
            if tgt <= pc:
                backward_targets.add(tgt)
            if lname == "BAL":
                lit = (lo >> 16) & 0x1F
                ret_pc = (pc + 16) & 0x3FF8
                if lit > 0 and ret_pc in sub_insns:
                    bal_returns_by_reg.setdefault(lit, set()).add(ret_pc)

    # Also any PC preceded by a missing PC in sub_insns is a leader
    for pc in sorted(sub_insns.keys()):
        if pc not in delay_slots and ((pc - 8) not in sub_insns):
            leaders.add(pc)

    sorted_leaders = sorted(leaders)
    blocks = {}
    for b_start in sorted_leaders:
        pcs = []
        cur = b_start
        while cur in sub_insns:
            pcs.append(cur)
            lo, hi, u, l = sub_insns[cur]
            ebit = (hi >> 30) & 1
            lname = l[0]
            if ebit or lname in BRANCH_OPS:
                ds = (cur + 8) & 0x3FF8
                pcs.append(ds)
                break
            nxt = (cur + 8) & 0x3FF8
            if nxt in leaders or nxt not in sub_insns:
                break
            cur = nxt
        blocks[b_start] = BasicBlock(b_start, pcs, sub_insns)

    # Collect exact live registers & pipelines used in this subregion
    vfs_r, vfs_w = set(), set()
    vis_r, vis_w = set(), set()
    acc_r = acc_w = False
    uses_q = uses_p = uses_i = uses_clip = uses_mac = uses_xg = False
    has_jr = False

    for pc, (lo, hi, u, l) in sub_insns.items():
        uname, udest, ft, fs, fd = u
        lname, _ = l
        ur, uw, ar, aw, rq, ri, uc = upper_io(uname, udest, ft, fs, fd)
        lr, lw, vir, viw, lflags = lower_io(lname, lo)
        vfs_r |= ur | lr
        vfs_w |= uw | lw
        vis_r |= vir
        vis_w |= set(viw.keys())
        acc_r = acc_r or ar
        acc_w = acc_w or aw
        if rq or ("Q_R" in lflags) or ("Q_W" in lflags):
            uses_q = True
        if ("P_R" in lflags) or ("P_W" in lflags):
            uses_p = True
        if ri or ("I_W" in lflags):
            uses_i = True
        if uc or ("CLIP_R" in lflags):
            uses_clip = True
        if (pc in mac_producers) or ("MAC_R" in lflags):
            uses_mac = True
        if "XGKICK" in lflags:
            uses_xg = True
        if lname in ("JR", "JALR"):
            has_jr = True

    vf_load = sorted(vfs_r | vfs_w)
    vf_store = sorted(vfs_w)
    vi_load = sorted(vis_r | vis_w)
    vi_store = sorted(vis_w)

    out = []
    out.append(f"__attribute__((noinline)) StepResult {fn_name}(uint8_t * __restrict vu, const uint8_t * __restrict args, uint32_t curPc)")
    out.append("{")
    out.append("    uint8_t * __restrict const vuMem = *reinterpret_cast<uint8_t* const*>(args + 0x00);")
    out.append("    const uint64_t cycleBudget = *reinterpret_cast<const uint64_t*>(args + 0x28);")
    out.append("    uint64_t cyc = *reinterpret_cast<const uint64_t*>(vu + 0x278);")
    out.append("    const uint64_t entryCyc = cyc;")
    if uses_xg:
        out.append("    uint64_t lastXgSync = cyc;")
        out.append("    bool xgActive = (vu[0x30a50] != 0);")
    if 0 in vfs_r or any(u[2] == 0 or u[3] == 0 for _, _, u, _ in sub_insns.values()):
        out.append("    const float32x4_t vf0 = {0.0f, 0.0f, 0.0f, 1.0f};")
    for r in vf_load:
        out.append(f"    float32x4_t vf{r} = vld1q_f32(reinterpret_cast<const float*>(vu + {0x008 + r * 16:#x}));")
    if acc_r or acc_w:
        out.append("    float32x4_t acc = vld1q_f32(reinterpret_cast<const float*>(vu + 0x248));")
    for r in vi_load:
        out.append(f"    int32_t vi{r} = *reinterpret_cast<const int32_t*>(vu + {0x208 + r * 4:#x});")
    if uses_q:
        out.append("    float qCur = *reinterpret_cast<const float*>(vu + 0x258);")
        out.append("    float qPipe = qCur;")
        out.append("    uint64_t qReady = 0;")
    if uses_p:
        out.append("    float pCur = *reinterpret_cast<const float*>(vu + 0x25c);")
        out.append("    float pPipe = pCur;")
        out.append("    uint64_t pReady = 0;")
    if uses_i:
        out.append("    float regI = *reinterpret_cast<const float*>(vu + 0x260);")
    if uses_mac:
        out.append("    uint32_t macCur = *reinterpret_cast<const uint32_t*>(vu + 0x26c);")
        out.append("    PipeEntry macQ[4];")
        out.append("    uint32_t macCount = 0;")
    if uses_clip:
        out.append("    uint32_t clipCur = *reinterpret_cast<const uint32_t*>(vu + 0x270) & 0xffffffu;")
        out.append("    PipeEntry clipQ[4];")
        out.append("    uint32_t clipCount = 0;")
    if has_jr:
        out.append("    uint32_t jrTarget = 0;")
    out.append("    bool brTaken = false;")
    out.append("    StepResult exitRes = StepResult::Halted;")
    out.append("")

    if len(sorted_leaders) == 1:
        only_pc = sorted_leaders[0]
        out.append(f"    if (UNLIKELY(curPc != 0x{only_pc:04x}u)) {{ exitRes = StepResult::Fallback; goto CommitAndExit; }}")
        out.append(f"    goto L_{only_pc:04x};")
    else:
        out.append("    DispatchLeader:")
        out.append("    switch (curPc)")
        out.append("    {")
        for lpc in sorted_leaders:
            out.append(f"    case 0x{lpc:04x}u: goto L_{lpc:04x};")
        out.append("    default: exitRes = StepResult::Fallback; goto CommitAndExit;")
        out.append("    }")
    out.append("")

    for b_start in sorted_leaders:
        blk = blocks[b_start]
        out.append(f"L_{b_start:04x}:")
        if b_start in backward_targets:
            out.append("    if (UNLIKELY(cyc >= cycleBudget))")
            out.append("    {")
            if uses_xg:
                out.append("        if (xgActive && cyc > lastXgSync) AdvanceXgkick(vu, cyc, lastXgSync, xgActive);")
            if uses_clip:
                out.append("        RetireClip(clipQ, clipCount, clipCur, cyc);")
            if uses_mac:
                out.append("        RetireMac(macQ, macCount, macCur, cyc);")
            if uses_q:
                out.append("        if (cyc >= qReady) qCur = qPipe;")
            if uses_p:
                out.append("        if (cyc >= pReady) pCur = pPipe;")
            conds = []
            if uses_xg: conds.append("!xgActive")
            if uses_q: conds.append("cyc >= qReady")
            if uses_p: conds.append("cyc >= pReady")
            if uses_clip: conds.append("clipCount == 0")
            if uses_mac: conds.append("macCount == 0")
            c_str = " && ".join(conds) if conds else "true"
            out.append(f"        if ({c_str})")
            out.append("        {")
            out.append(f"            curPc = 0x{b_start:04x}u;")
            out.append("            exitRes = StepResult::BudgetReached;")
            out.append("            goto CommitAndExit;")
            out.append("        }")
            out.append("    }")

        # Emit instructions in blk
        term_pc = blk.pcs[-1]
        has_delay = len(blk.pcs) >= 2 and (
            ((sub_insns[blk.pcs[-2]][1] >> 30) & 1) or (sub_insns[blk.pcs[-2]][3][0] in BRANCH_OPS)
        )
        ctrl_idx = len(blk.pcs) - 2 if has_delay else -1
        saved_br_info = None
        saved_ebit = False
        ctrl_pc = 0

        for i, pc in enumerate(blk.pcs):
            lo, hi, u, l = sub_insns[pc]
            p_lines, br_info = emit_pair_fast(pc, lo, hi, u, l, blk.rel_sc[i], mac_producers, uses_xg, indent="    ")
            out.extend(p_lines)
            if i == ctrl_idx:
                ctrl_pc = pc
                saved_ebit = bool((hi >> 30) & 1)
                saved_br_info = br_info

        if saved_ebit:
            out.append(f"    cyc += {blk.total_cycles}u;")
            out.append(f"    curPc = 0x{(ctrl_pc + 16) & 0x3ff8:04x}u;")
            out.append("    exitRes = StepResult::Halted;")
            out.append("    goto CommitAndExit;")
        elif saved_br_info is not None:
            kind = saved_br_info[0]
            if kind == "UNCOND":
                tgt = saved_br_info[1]
                if tgt in blocks:
                    st = edge_stall(blk, blocks[tgt])
                    out.append(f"    cyc += {blk.total_cycles + st}u;")
                    out.append(f"    goto L_{tgt:04x};")
                else:
                    out.append(f"    cyc += {blk.total_cycles}u;")
                    out.append(f"    curPc = 0x{tgt:04x}u; exitRes = StepResult::Fallback; goto CommitAndExit;")
            elif kind == "COND":
                tgt, fall = saved_br_info[1], saved_br_info[2]
                st_t = edge_stall(blk, blocks[tgt]) if tgt in blocks else 0
                st_f = edge_stall(blk, blocks[fall]) if fall in blocks else 0
                out.append("    if (brTaken)")
                out.append("    {")
                out.append(f"        cyc += {blk.total_cycles + st_t}u;")
                if tgt in blocks:
                    out.append(f"        goto L_{tgt:04x};")
                else:
                    out.append(f"        curPc = 0x{tgt:04x}u; exitRes = StepResult::Fallback; goto CommitAndExit;")
                out.append("    }")
                out.append("    else")
                out.append("    {")
                out.append(f"        cyc += {blk.total_cycles + st_f}u;")
                if fall in blocks:
                    out.append(f"        goto L_{fall:04x};")
                else:
                    out.append(f"        curPc = 0x{fall:04x}u; exitRes = StepResult::Fallback; goto CommitAndExit;")
                out.append("    }")
            elif kind == "JR":
                jreg = saved_br_info[1]
                cand_pcs = sorted(bal_returns_by_reg.get(jreg, set()))
                out.append("    switch (jrTarget)")
                out.append("    {")
                for cpc in cand_pcs:
                    st_c = edge_stall(blk, blocks[cpc])
                    out.append(f"    case 0x{cpc:04x}u: cyc += {blk.total_cycles + st_c}u; goto L_{cpc:04x};")
                out.append(f"    default: cyc += {blk.total_cycles}u; curPc = jrTarget; goto DispatchLeader;")
                out.append("    }")
        else:
            nxt_pc = (blk.pcs[-1] + 8) & 0x3FF8
            if nxt_pc in blocks:
                st = edge_stall(blk, blocks[nxt_pc])
                out.append(f"    cyc += {blk.total_cycles + st}u;")
                out.append(f"    goto L_{nxt_pc:04x};")
            else:
                out.append(f"    cyc += {blk.total_cycles}u;")
                out.append(f"    curPc = 0x{nxt_pc:04x}u; exitRes = StepResult::Fallback; goto CommitAndExit;")

    out.append("")
    out.append("CommitAndExit:")
    out.append("    if (exitRes == StepResult::Halted)")
    out.append("    {")
    if uses_q: out.append("        qCur = qPipe;")
    if uses_p: out.append("        pCur = pPipe;")
    if uses_clip: out.append("        if (clipCount > 0) { clipCur = clipQ[clipCount - 1].val; clipCount = 0; }")
    if uses_mac: out.append("        if (macCount > 0) { macCur = macQ[macCount - 1].val; macCount = 0; }")
    out.append("    }")
    out.append("    else")
    out.append("    {")
    if uses_q: out.append("        if (cyc >= qReady) qCur = qPipe;")
    if uses_p: out.append("        if (cyc >= pReady) pCur = pPipe;")
    if uses_clip: out.append("        RetireClip(clipQ, clipCount, clipCur, cyc);")
    if uses_mac: out.append("        RetireMac(macQ, macCount, macCur, cyc);")
    out.append("    }")
    for r in vf_store:
        out.append(f"    vst1q_f32(reinterpret_cast<float*>(vu + {0x008 + r * 16:#x}), vf{r});")
    if acc_w:
        out.append("    vst1q_f32(reinterpret_cast<float*>(vu + 0x248), acc);")
    for r in vi_store:
        out.append(f"    *reinterpret_cast<int32_t*>(vu + {0x208 + r * 4:#x}) = vi{r};")
    if uses_q:
        out.append("    *reinterpret_cast<float*>(vu + 0x258) = qCur;")
    if uses_p:
        out.append("    *reinterpret_cast<float*>(vu + 0x25c) = pCur;")
    if uses_i:
        out.append("    *reinterpret_cast<float*>(vu + 0x260) = regI;")
    out.append("    *reinterpret_cast<uint32_t*>(vu + 0x268) = curPc;")
    if uses_mac:
        out.append("    *reinterpret_cast<uint32_t*>(vu + 0x26c) = macCur;")
    if uses_clip:
        out.append("    *reinterpret_cast<uint32_t*>(vu + 0x270) = clipCur & 0xffffffu;")
    out.append("    *reinterpret_cast<uint64_t*>(vu + 0x278) = cyc;")
    out.append("    *reinterpret_cast<uint64_t*>(vu + 0x31398) = cyc;")
    if vf_store or acc_w:
        out.append("    if (g_vu1NormShadow)")
        out.append("        g_vu1NormShadow[8] = 0;")
    if uses_xg:
        out.append("    if (xgActive)")
        out.append("    {")
        out.append("        if (exitRes == StepResult::Halted)")
        out.append("            g_xgkickAdvance(vu, 0x7fffffffffffffffULL);")
        out.append("        else if (cyc > lastXgSync)")
        out.append("            g_xgkickAdvance(vu, cyc - lastXgSync);")
        out.append("    }")
    out.append("    g_statCalls.fetch_add(1, std::memory_order_relaxed);")
    out.append("    if (cyc > entryCyc)")
    out.append("        g_statCycles.fetch_add(cyc - entryCyc, std::memory_order_relaxed);")
    out.append("    if (exitRes == StepResult::Fallback)")
    out.append("        g_statFallbacks.fetch_add(1, std::memory_order_relaxed);")
    out.append("    return exitRes;")
    out.append("}")
    return "\n".join(out)


def generate_program_bundle(idx: int, h: int, raw: bytes) -> str:
    insns = {}
    for pc in range(0, len(raw), 8):
        lo, hi = struct.unpack_from("<II", raw, pc)
        if lo or hi:
            insns[pc] = (lo, hi, decode_upper(hi), decode_lower(lo, hi))

    mac_producers = find_mac_producers(insns)
    first_ebit = min(pc for pc, (lo, hi, u, l) in insns.items() if (hi >> 30) & 1)
    init_end = first_ebit + 8

    init_insns = {pc: v for pc, v in insns.items() if pc <= init_end}
    main_insns = {pc: v for pc, v in insns.items() if init_end < pc < 0x2000}
    hi_insns = {pc: v for pc, v in insns.items() if pc >= 0x2000}

    parts = []
    parts.append(emit_subregion_fn(f"RunInit_{h:016x}", init_insns, [0x0000], mac_producers))
    parts.append("")
    main_entries = [init_end + 8] + [
        (pc + 16) & 0x3FF8 for pc, (lo, hi, u, l) in main_insns.items() if (hi >> 30) & 1 and ((pc + 16) & 0x3FF8) in main_insns
    ]
    parts.append(emit_subregion_fn(f"RunMain_{h:016x}", main_insns, sorted(set(main_entries)), mac_producers))
    parts.append("")
    if hi_insns:
        hi_entries = [0x2000] + [
            (pc + 16) & 0x3FF8 for pc, (lo, hi, u, l) in hi_insns.items() if (hi >> 30) & 1 and ((pc + 16) & 0x3FF8) in hi_insns
        ]
        parts.append(emit_subregion_fn(f"RunHi_{h:016x}", hi_insns, sorted(set(hi_entries)), mac_producers))
        parts.append("")

    # Top-level dispatcher
    disp = []
    disp.append(f"StepResult RunVu1Neon_{h:016x}(void *vuPtr, const void *argsPtr)")
    disp.append("{")
    disp.append("    uint8_t * const vu = static_cast<uint8_t*>(vuPtr);")
    disp.append("    const uint8_t * const args = static_cast<const uint8_t*>(argsPtr);")
    disp.append("    if (UNLIKELY(!PrepareVuForEntry(vu, args)))")
    disp.append("    {")
    disp.append("        g_statFallbacks.fetch_add(1, std::memory_order_relaxed);")
    disp.append(f"        return g_origFns[{idx}] ? g_origFns[{idx}](vuPtr, argsPtr) : StepResult::Fallback;")
    disp.append("    }")
    disp.append("    ScopedFpcrFz fpcrGuard;")
    disp.append("    const uint32_t curPc = *reinterpret_cast<const uint32_t*>(vu + 0x268) & 0x3ff8u;")
    disp.append(f"    if (curPc <= 0x{init_end:04x}u)")
    disp.append(f"        return RunInit_{h:016x}(vu, args, curPc);")
    if hi_insns:
        disp.append("    if (curPc >= 0x2000u)")
        disp.append(f"        return RunHi_{h:016x}(vu, args, curPc);")
    disp.append(f"    return RunMain_{h:016x}(vu, args, curPc);")
    disp.append("}")
    parts.append("\n".join(disp))
    return "\n".join(parts)


def main():
    parser = argparse.ArgumentParser(description="Generate static-scheduled ARM64 NEON VU1 microprogram overrides.")
    parser.add_argument("--capture-dir", required=True, help="Directory containing captured vu1_*.bin microprograms")
    parser.add_argument("--out-dir", default=DEFAULT_COMPAT_DIR, help="Output directory for Vu1NeonOverrides.{h,cpp}")
    cli_args = parser.parse_args()

    out_h = os.path.join(cli_args.out_dir, "Vu1NeonOverrides.h")
    out_cpp = os.path.join(cli_args.out_dir, "Vu1NeonOverrides.cpp")

    bins = sorted(glob.glob(os.path.join(cli_args.capture_dir, "vu1_*.bin")))
    if not bins:
        raise SystemExit(f"No vu1_*.bin files found in {cli_args.capture_dir}")

    entries = []
    for p in bins:
        raw = open(p, "rb").read()
        entries.append((fnv1a64(raw), raw, os.path.basename(p)))

    h_text = """#pragma once

#include <cstdint>

namespace pcsx2gs
{
    void InitVu1NeonOverrides();
    void EnsureVu1NeonOverridesRegistered();
    void LogVu1NeonStats(uint64_t fields);
    const char *GetVu1NeonStatus();
}
"""
    with open(out_h, "w") as f:
        f.write(h_text)

    cpp = []
    cpp.append('// Auto-generated by gen_vu1_neon.py — Register-pinned static-scheduled ARM64 NEON VU1 microprograms.')
    cpp.append('#include "Vu1NeonOverrides.h"')
    cpp.append('')
    cpp.append('#include <arm_acle.h>')
    cpp.append('#include <arm_neon.h>')
    cpp.append('#include <atomic>')
    cpp.append('#include <cmath>')
    cpp.append('#include <cstdio>')
    cpp.append('#include <cstdlib>')
    cpp.append('#include <cstring>')
    cpp.append('#include <dlfcn.h>')
    cpp.append('#include <mutex>')
    cpp.append('')
    cpp.append('#define LIKELY(x)   __builtin_expect(!!(x), 1)')
    cpp.append('#define UNLIKELY(x) __builtin_expect(!!(x), 0)')
    cpp.append('')
    cpp.append('namespace')
    cpp.append('{')
    cpp.append('    enum class StepResult : uint8_t')
    cpp.append('    {')
    cpp.append('        Continue = 0,')
    cpp.append('        Halted = 1,')
    cpp.append('        BudgetReached = 2,')
    cpp.append('        Fallback = 3,')
    cpp.append('    };')
    cpp.append('')
    cpp.append('    using CompiledVu1Fn = StepResult (*)(void *, const void *);')
    cpp.append('    using RegisterGeneratedFn = void (*)();')
    cpp.append('    using FindCompiledFn = CompiledVu1Fn (*)(unsigned long);')
    cpp.append('    using RegisterCompiledFn = void (*)(unsigned long, CompiledVu1Fn);')
    cpp.append('    using StartXgkickFn = void (*)(void *, uint32_t);')
    cpp.append('    using XgkickAdvanceFn = void (*)(void *, unsigned long);')
    cpp.append('    using MaterializeWritesFn = void (*)(void *);')
    cpp.append('')
    cpp.append(f'    constexpr size_t kProgramCount = {len(entries)};')
    cpp.append('    constexpr unsigned long kProgramHashes[kProgramCount] = {')
    for h, _, bname in entries:
        cpp.append(f'        0x{h:016x}ULL, // {bname}')
    cpp.append('    };')
    cpp.append('')
    cpp.append('    FindCompiledFn g_findCompiled = nullptr;')
    cpp.append('    RegisterCompiledFn g_registerCompiled = nullptr;')
    cpp.append('    StartXgkickFn g_startXgkick = nullptr;')
    cpp.append('    XgkickAdvanceFn g_xgkickAdvance = nullptr;')
    cpp.append('    MaterializeWritesFn g_materializeWrites = nullptr;')
    cpp.append('    uint8_t *g_vu1NormShadow = nullptr;')
    cpp.append('    CompiledVu1Fn g_origFns[kProgramCount] = {};')
    cpp.append('    bool g_ready = false;')
    cpp.append('    bool g_disabled = false;')
    cpp.append('    std::mutex g_initMutex;')
    cpp.append('    char g_status[160] = "uninitialized";')
    cpp.append('')
    cpp.append('    std::atomic<uint64_t> g_statCalls{0};')
    cpp.append('    std::atomic<uint64_t> g_statFallbacks{0};')
    cpp.append('    std::atomic<uint64_t> g_statCycles{0};')
    cpp.append('')
    cpp.append('    struct ScopedFpcrFz')
    cpp.append('    {')
    cpp.append('        uint64_t prev;')
    cpp.append('        bool changed;')
    cpp.append('        ScopedFpcrFz() noexcept')
    cpp.append('        {')
    cpp.append('            prev = __arm_rsr64("fpcr");')
    cpp.append('            constexpr uint64_t kFzBit = (1ULL << 24);')
    cpp.append('            changed = ((prev & kFzBit) == 0ULL);')
    cpp.append('            if (UNLIKELY(changed))')
    cpp.append('                __arm_wsr64("fpcr", prev | kFzBit);')
    cpp.append('        }')
    cpp.append('        ~ScopedFpcrFz() noexcept')
    cpp.append('        {')
    cpp.append('            if (UNLIKELY(changed))')
    cpp.append('                __arm_wsr64("fpcr", prev);')
    cpp.append('        }')
    cpp.append('    };')
    cpp.append('')
    cpp.append('    struct PipeEntry')
    cpp.append('    {')
    cpp.append('        uint64_t ready;')
    cpp.append('        uint32_t val;')
    cpp.append('    };')
    cpp.append('')
    cpp.append('    inline float BitCastF32(uint32_t u) noexcept')
    cpp.append('    {')
    cpp.append('        float f;')
    cpp.append('        std::memcpy(&f, &u, sizeof(f));')
    cpp.append('        return f;')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline uint32_t BitCastU32(float f) noexcept')
    cpp.append('    {')
    cpp.append('        uint32_t u;')
    cpp.append('        std::memcpy(&u, &f, sizeof(u));')
    cpp.append('        return u;')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline bool PrepareVuForEntry(uint8_t *vu, const uint8_t *args) noexcept')
    cpp.append('    {')
    cpp.append('        if (*reinterpret_cast<void* const*>(args + 0x00) == nullptr ||')
    cpp.append('            *reinterpret_cast<const uint32_t*>(args + 0x08) != 0x4000u ||')
    cpp.append('            *reinterpret_cast<const uint32_t*>(args + 0x20) != 0x4000u)')
    cpp.append('            return false;')
    cpp.append('        if (vu[0x290] != 0 || vu[0x280] != 0 || vu[0x281] != 0 ||')
    cpp.append('            vu[0x313e0] != 0 || *reinterpret_cast<const uint32_t*>(vu + 0x209d4) != 0u)')
    cpp.append('            return false;')
    cpp.append('        if (UNLIKELY(vu[0x20418] != 0 || vu[0x20430] != 0 || vu[0x20448] != 0 ||')
    cpp.append('                     *reinterpret_cast<const uint32_t*>(vu + 0x209d0) != 0u ||')
    cpp.append('                     *reinterpret_cast<const uint32_t*>(vu + 0x209d8) != 0u))')
    cpp.append('        {')
    cpp.append('            g_materializeWrites(vu);')
    cpp.append('        }')
    cpp.append('        if (vu[0x30a50] != 0 || vu[0x20418] != 0 || vu[0x20430] != 0 || vu[0x20448] != 0 ||')
    cpp.append('            *reinterpret_cast<const uint32_t*>(vu + 0x209d0) != 0u ||')
    cpp.append('            *reinterpret_cast<const uint32_t*>(vu + 0x209d8) != 0u)')
    cpp.append('            return false;')
    cpp.append('        return true;')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    template <uint8_t Dest>')
    cpp.append('    inline float32x4_t BlendDest(float32x4_t oldV, float32x4_t newV) noexcept')
    cpp.append('    {')
    cpp.append('        if constexpr (Dest == 0xfu)')
    cpp.append('            return newV;')
    cpp.append('        else if constexpr (Dest == 0x0u)')
    cpp.append('            return oldV;')
    cpp.append('        else')
    cpp.append('            return __builtin_shufflevector(')
    cpp.append('                oldV, newV,')
    cpp.append('                (Dest & 8u) ? 4 : 0,')
    cpp.append('                (Dest & 4u) ? 5 : 1,')
    cpp.append('                (Dest & 2u) ? 6 : 2,')
    cpp.append('                (Dest & 1u) ? 7 : 3);')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    template <uint8_t Dest>')
    cpp.append('    inline void StoreQword(uint8_t *dst, float32x4_t v) noexcept')
    cpp.append('    {')
    cpp.append('        if constexpr (Dest == 0xfu)')
    cpp.append('        {')
    cpp.append('            vst1q_f32(reinterpret_cast<float*>(dst), v);')
    cpp.append('        }')
    cpp.append('        else if constexpr (Dest != 0x0u)')
    cpp.append('        {')
    cpp.append('            const float32x4_t cur = vld1q_f32(reinterpret_cast<const float*>(dst));')
    cpp.append('            vst1q_f32(reinterpret_cast<float*>(dst), BlendDest<Dest>(cur, v));')
    cpp.append('        }')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline float32x4_t VuAbs(float32x4_t v) noexcept')
    cpp.append('    {')
    cpp.append('        return vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(v), vdupq_n_u32(0x7fffffffu)));')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline float32x4_t VuZeroSign(float32x4_t v) noexcept')
    cpp.append('    {')
    cpp.append('        return vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(v), vdupq_n_u32(0x80000000u)));')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline float32x4_t VuOpMul(float32x4_t fs, float32x4_t ft) noexcept')
    cpp.append('    {')
    cpp.append('        const float32x4_t fs_yzx = __builtin_shufflevector(fs, fs, 1, 2, 0, 3);')
    cpp.append('        const float32x4_t ft_zxy = __builtin_shufflevector(ft, ft, 2, 0, 1, 3);')
    cpp.append('        return vmulq_f32(fs_yzx, ft_zxy);')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline uint32_t FlushPs2Bits(uint32_t b) noexcept')
    cpp.append('    {')
    cpp.append('        const uint32_t exp = b & 0x7f800000u;')
    cpp.append('        if (exp == 0u)')
    cpp.append('            return b & 0x80000000u;')
    cpp.append('        if (exp == 0x7f800000u)')
    cpp.append('            return (b & 0x80000000u) | 0x7f7fffffu;')
    cpp.append('        return b;')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline float VuDiv(uint32_t numBitsRaw, uint32_t denBitsRaw) noexcept')
    cpp.append('    {')
    cpp.append('        const uint32_t nb = FlushPs2Bits(numBitsRaw);')
    cpp.append('        const uint32_t db = FlushPs2Bits(denBitsRaw);')
    cpp.append('        const uint32_t sign = (nb ^ db) & 0x80000000u;')
    cpp.append('        if ((db & 0x7fffffffu) == 0u)')
    cpp.append('            return BitCastF32(sign | 0x7f7fffffu);')
    cpp.append('        const float res = BitCastF32(nb) / BitCastF32(db);')
    cpp.append('        return BitCastF32(FlushPs2Bits(BitCastU32(res)));')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline float VuErleng(float32x4_t v) noexcept')
    cpp.append('    {')
    cpp.append('        const uint32x4_t u = vreinterpretq_u32_f32(v);')
    cpp.append('        const float x = BitCastF32(FlushPs2Bits(vgetq_lane_u32(u, 0)));')
    cpp.append('        const float y = BitCastF32(FlushPs2Bits(vgetq_lane_u32(u, 1)));')
    cpp.append('        const float z = BitCastF32(FlushPs2Bits(vgetq_lane_u32(u, 2)));')
    cpp.append('        const float len2 = x * x + y * y + z * z;')
    cpp.append('        const float len = std::sqrt(len2);')
    cpp.append('        if (len == 0.0f)')
    cpp.append('            return 0.0f;')
    cpp.append('        const float res = 1.0f / len;')
    cpp.append('        return BitCastF32(FlushPs2Bits(BitCastU32(res)));')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline int32_t Ps2OrderedInt(uint32_t b) noexcept')
    cpp.append('    {')
    cpp.append('        return (b & 0x80000000u) ? -static_cast<int32_t>(b & 0x7fffffffu) : static_cast<int32_t>(b & 0x7fffffffu);')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline uint32_t VuClip6(float32x4_t fs, float32x4_t ft) noexcept')
    cpp.append('    {')
    cpp.append('        const uint32x4_t us = vreinterpretq_u32_f32(fs);')
    cpp.append('        const uint32_t xb = FlushPs2Bits(vgetq_lane_u32(us, 0));')
    cpp.append('        const uint32_t yb = FlushPs2Bits(vgetq_lane_u32(us, 1));')
    cpp.append('        const uint32_t zb = FlushPs2Bits(vgetq_lane_u32(us, 2));')
    cpp.append('        const uint32_t wbRaw = vgetq_lane_u32(vreinterpretq_u32_f32(ft), 3);')
    cpp.append('        const int32_t aw = static_cast<int32_t>((wbRaw & 0x7f800000u) ? ((wbRaw & 0x7f800000u) == 0x7f800000u ? 0x7f7fffffu : (wbRaw & 0x7fffffffu)) : 0u);')
    cpp.append('        const int32_t x = Ps2OrderedInt(xb);')
    cpp.append('        const int32_t y = Ps2OrderedInt(yb);')
    cpp.append('        const int32_t z = Ps2OrderedInt(zb);')
    cpp.append('        uint32_t c = 0;')
    cpp.append('        if (x > aw)  c |= 0x01u;')
    cpp.append('        if (-x > aw) c |= 0x02u;')
    cpp.append('        if (y > aw)  c |= 0x04u;')
    cpp.append('        if (-y > aw) c |= 0x08u;')
    cpp.append('        if (z > aw)  c |= 0x10u;')
    cpp.append('        if (-z > aw) c |= 0x20u;')
    cpp.append('        return c;')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    template <uint8_t Dest>')
    cpp.append('    inline uint32_t ComputeMac(float32x4_t &v) noexcept')
    cpp.append('    {')
    cpp.append('        // Branchless NEON MAC flag computation + PS2 denormal/overflow clamping.')
    cpp.append('        // Lane mapping: ln=0 (X)->bit 3, ln=1 (Y)->bit 2, ln=2 (Z)->bit 1, ln=3 (W)->bit 0.')
    cpp.append('        // Zero bits [3..0], Sign bits [7..4], Overflow bits [15..12] are disjoint across lanes.')
    cpp.append('        static constexpr uint32_t kZeroBits[4] = {')
    cpp.append('            (Dest & 8u) ? (1u << 3) : 0u, (Dest & 4u) ? (1u << 2) : 0u,')
    cpp.append('            (Dest & 2u) ? (1u << 1) : 0u, (Dest & 1u) ? (1u << 0) : 0u,')
    cpp.append('        };')
    cpp.append('        static constexpr uint32_t kSignBits[4] = {')
    cpp.append('            (Dest & 8u) ? (1u << 7) : 0u, (Dest & 4u) ? (1u << 6) : 0u,')
    cpp.append('            (Dest & 2u) ? (1u << 5) : 0u, (Dest & 1u) ? (1u << 4) : 0u,')
    cpp.append('        };')
    cpp.append('        static constexpr uint32_t kOvfBits[4] = {')
    cpp.append('            (Dest & 8u) ? (1u << 15) : 0u, (Dest & 4u) ? (1u << 14) : 0u,')
    cpp.append('            (Dest & 2u) ? (1u << 13) : 0u, (Dest & 1u) ? (1u << 12) : 0u,')
    cpp.append('        };')
    cpp.append('        static constexpr uint32_t kDestMask[4] = {')
    cpp.append('            (Dest & 8u) ? 0xffffffffu : 0u, (Dest & 4u) ? 0xffffffffu : 0u,')
    cpp.append('            (Dest & 2u) ? 0xffffffffu : 0u, (Dest & 1u) ? 0xffffffffu : 0u,')
    cpp.append('        };')
    cpp.append('        const uint32x4_t u = vreinterpretq_u32_f32(v);')
    cpp.append('        const uint32x4_t exp = vandq_u32(u, vdupq_n_u32(0x7f800000u));')
    cpp.append('        const uint32x4_t sign = vandq_u32(u, vdupq_n_u32(0x80000000u));')
    cpp.append('        const uint32x4_t isZero = vceqzq_u32(exp);')
    cpp.append('        const uint32x4_t isOvf = vceqq_u32(exp, vdupq_n_u32(0x7f800000u));')
    cpp.append('        const uint32x4_t isNeg = vtstq_u32(u, vdupq_n_u32(0x80000000u));')
    cpp.append('')
    cpp.append('        const uint32x4_t dm = vld1q_u32(kDestMask);')
    cpp.append('        uint32x4_t out = vbslq_u32(vandq_u32(isZero, dm), sign, u);')
    cpp.append('        out = vbslq_u32(vandq_u32(isOvf, dm), vorrq_u32(sign, vdupq_n_u32(0x7f7fffffu)), out);')
    cpp.append('        v = vreinterpretq_f32_u32(out);')
    cpp.append('')
    cpp.append('        const uint32x4_t macVec = vorrq_u32(')
    cpp.append('            vorrq_u32(vandq_u32(isZero, vld1q_u32(kZeroBits)),')
    cpp.append('                      vandq_u32(isNeg, vld1q_u32(kSignBits))),')
    cpp.append('            vandq_u32(isOvf, vld1q_u32(kOvfBits)));')
    cpp.append('        return vaddvq_u32(macVec);')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline void RetireClip(PipeEntry *q, uint32_t &cnt, uint32_t &cur, uint64_t cyc) noexcept')
    cpp.append('    {')
    cpp.append('        uint32_t i = 0;')
    cpp.append('        while (i < cnt && q[i].ready <= cyc) { cur = q[i].val; ++i; }')
    cpp.append('        if (i > 0)')
    cpp.append('        {')
    cpp.append('            for (uint32_t j = i; j < cnt; ++j) q[j - i] = q[j];')
    cpp.append('            cnt -= i;')
    cpp.append('        }')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline void PushClip(PipeEntry *q, uint32_t &cnt, uint32_t &cur, uint64_t ready, uint32_t bits6) noexcept')
    cpp.append('    {')
    cpp.append('        const uint32_t prev = (cnt > 0) ? q[cnt - 1].val : cur;')
    cpp.append('        const uint32_t next = ((prev << 6) | (bits6 & 0x3fu)) & 0xffffffu;')
    cpp.append('        if (cnt == 4) { cur = q[0].val; q[0] = q[1]; q[1] = q[2]; q[2] = q[3]; cnt = 3; }')
    cpp.append('        q[cnt++] = {ready, next};')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline void RetireMac(PipeEntry *q, uint32_t &cnt, uint32_t &cur, uint64_t cyc) noexcept')
    cpp.append('    {')
    cpp.append('        uint32_t i = 0;')
    cpp.append('        while (i < cnt && q[i].ready <= cyc) { cur = q[i].val; ++i; }')
    cpp.append('        if (i > 0)')
    cpp.append('        {')
    cpp.append('            for (uint32_t j = i; j < cnt; ++j) q[j - i] = q[j];')
    cpp.append('            cnt -= i;')
    cpp.append('        }')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    inline void PushMac(PipeEntry *q, uint32_t &cnt, uint32_t &cur, uint64_t ready, uint32_t mac16) noexcept')
    cpp.append('    {')
    cpp.append('        if (cnt == 4) { cur = q[0].val; q[0] = q[1]; q[1] = q[2]; q[2] = q[3]; cnt = 3; }')
    cpp.append('        q[cnt++] = {ready, mac16};')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    __attribute__((noinline)) void AdvanceXgkick(uint8_t *vu, uint64_t cyc, uint64_t &lastXgSync, bool &xgActive) noexcept')
    cpp.append('    {')
    cpp.append('        if (cyc > lastXgSync)')
    cpp.append('        {')
    cpp.append('            g_xgkickAdvance(vu, cyc - lastXgSync);')
    cpp.append('            lastXgSync = cyc;')
    cpp.append('            xgActive = (vu[0x30a50] != 0);')
    cpp.append('        }')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    __attribute__((noinline)) void ExecuteXgkick(uint8_t *vu, uint64_t sc, uint64_t &lastXgSync, bool &xgActive, uint16_t qwAddr) noexcept')
    cpp.append('    {')
    cpp.append('        if (xgActive)')
    cpp.append('        {')
    cpp.append('            if (sc > lastXgSync)')
    cpp.append('                g_xgkickAdvance(vu, sc - lastXgSync);')
    cpp.append('            if (vu[0x30a50] != 0)')
    cpp.append('                g_xgkickAdvance(vu, 0x7fffffffffffffffULL);')
    cpp.append('        }')
    cpp.append('        *reinterpret_cast<uint64_t*>(vu + 0x278) = sc;')
    cpp.append('        *reinterpret_cast<uint64_t*>(vu + 0x31398) = sc;')
    cpp.append('        g_startXgkick(vu, static_cast<uint32_t>(qwAddr));')
    cpp.append('        lastXgSync = sc;')
    cpp.append('        xgActive = (vu[0x30a50] != 0);')
    cpp.append('    }')
    cpp.append('')

    for idx, (h, raw, bname) in enumerate(entries):
        cpp.append(f'    // === {bname} ===')
        cpp.append(generate_program_bundle(idx, h, raw))
        cpp.append('')

    cpp.append('    constexpr CompiledVu1Fn kNeonFns[kProgramCount] = {')
    for h, _, _ in entries:
        cpp.append(f'        &RunVu1Neon_{h:016x},')
    cpp.append('    };')
    cpp.append('')
    cpp.append('    void *LookupGhSymbol(void *ghHandle, const char *name)')
    cpp.append('    {')
    cpp.append('        if (ghHandle)')
    cpp.append('        {')
    cpp.append('            if (void *p = dlsym(ghHandle, name))')
    cpp.append('                return p;')
    cpp.append('        }')
    cpp.append('        return dlsym(RTLD_DEFAULT, name);')
    cpp.append('    }')
    cpp.append('} // namespace')
    cpp.append('')
    cpp.append('namespace pcsx2gs')
    cpp.append('{')
    cpp.append('    void InitVu1NeonOverrides()')
    cpp.append('    {')
    cpp.append('        std::lock_guard<std::mutex> lock(g_initMutex);')
    cpp.append('        if (g_ready || g_disabled)')
    cpp.append('            return;')
    cpp.append('        const char *noEnv = std::getenv("PS2X_NO_VU1_NEON");')
    cpp.append('        if (noEnv && *noEnv == \'1\')')
    cpp.append('        {')
    cpp.append('            g_disabled = true;')
    cpp.append('            std::snprintf(g_status, sizeof(g_status), "disabled via PS2X_NO_VU1_NEON");')
    cpp.append('            return;')
    cpp.append('        }')
    cpp.append('        void *gh = dlopen("libgodhand.so", RTLD_NOLOAD | RTLD_NOW);')
    cpp.append('        auto regGen = reinterpret_cast<RegisterGeneratedFn>(LookupGhSymbol(gh, "_Z28registerGeneratedVu1Programsv"));')
    cpp.append('        g_findCompiled = reinterpret_cast<FindCompiledFn>(LookupGhSymbol(gh, "_Z28findCompiledVu1ProgramByHashm"));')
    cpp.append('        g_registerCompiled = reinterpret_cast<RegisterCompiledFn>(LookupGhSymbol(gh, "_Z26registerVu1CompiledProgrammPFN20VU1InterpreterAccess10StepResultER14VU1InterpreterRK10Vu1RunArgsE"));')
    cpp.append('        g_startXgkick = reinterpret_cast<StartXgkickFn>(LookupGhSymbol(gh, "_ZN14VU1Interpreter11startXgkickEj"));')
    cpp.append('        g_xgkickAdvance = reinterpret_cast<XgkickAdvanceFn>(LookupGhSymbol(gh, "_ZN20VU1InterpreterAccess13xgkickAdvanceER14VU1Interpreterm"));')
    cpp.append('        g_materializeWrites = reinterpret_cast<MaterializeWritesFn>(LookupGhSymbol(gh, "_ZN20VU1InterpreterAccess17materializeWritesER14VU1Interpreter"));')
    cpp.append('        g_vu1NormShadow = reinterpret_cast<uint8_t*>(LookupGhSymbol(gh, "vu1NormShadow"));')
    cpp.append('')
    cpp.append('        if (!g_findCompiled || !g_registerCompiled || !g_startXgkick || !g_xgkickAdvance || !g_materializeWrites)')
    cpp.append('        {')
    cpp.append('            std::snprintf(g_status, sizeof(g_status), "missing symbols (find=%d reg=%d xgk=%d xga=%d mat=%d)",')
    cpp.append('                          g_findCompiled != nullptr, g_registerCompiled != nullptr,')
    cpp.append('                          g_startXgkick != nullptr, g_xgkickAdvance != nullptr, g_materializeWrites != nullptr);')
    cpp.append('            return;')
    cpp.append('        }')
    cpp.append('        if (regGen)')
    cpp.append('            regGen();')
    cpp.append('        size_t installed = 0;')
    cpp.append('        for (size_t i = 0; i < kProgramCount; ++i)')
    cpp.append('        {')
    cpp.append('            CompiledVu1Fn cur = g_findCompiled(kProgramHashes[i]);')
    cpp.append('            if (cur && cur != kNeonFns[i])')
    cpp.append('                g_origFns[i] = cur;')
    cpp.append('            g_registerCompiled(kProgramHashes[i], kNeonFns[i]);')
    cpp.append('            if (g_findCompiled(kProgramHashes[i]) == kNeonFns[i])')
    cpp.append('                ++installed;')
    cpp.append('        }')
    cpp.append('        g_ready = (installed == kProgramCount);')
    cpp.append('        std::snprintf(g_status, sizeof(g_status), "active (%zu/%zu programs, shadow=%s)",')
    cpp.append('                      installed, kProgramCount, g_vu1NormShadow ? "ok" : "null");')
    cpp.append('        std::fprintf(stderr, "[pcsx2-gs] vu1-neon: %s\\n", g_status);')
    cpp.append('        std::fflush(stderr);')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    void EnsureVu1NeonOverridesRegistered()')
    cpp.append('    {')
    cpp.append('        std::lock_guard<std::mutex> lock(g_initMutex);')
    cpp.append('        if (g_disabled || !g_findCompiled || !g_registerCompiled)')
    cpp.append('            return;')
    cpp.append('        size_t rehooked = 0;')
    cpp.append('        for (size_t i = 0; i < kProgramCount; ++i)')
    cpp.append('        {')
    cpp.append('            CompiledVu1Fn cur = g_findCompiled(kProgramHashes[i]);')
    cpp.append('            if (cur != kNeonFns[i])')
    cpp.append('            {')
    cpp.append('                if (cur && !g_origFns[i])')
    cpp.append('                    g_origFns[i] = cur;')
    cpp.append('                g_registerCompiled(kProgramHashes[i], kNeonFns[i]);')
    cpp.append('                ++rehooked;')
    cpp.append('            }')
    cpp.append('        }')
    cpp.append('        if (rehooked > 0)')
    cpp.append('        {')
    cpp.append('            std::fprintf(stderr, "[pcsx2-gs] vu1-neon: re-registered %zu/%zu programs after lazy init\\n", rehooked, kProgramCount);')
    cpp.append('            std::fflush(stderr);')
    cpp.append('        }')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    void LogVu1NeonStats(uint64_t fields)')
    cpp.append('    {')
    cpp.append('        if (!g_ready)')
    cpp.append('            return;')
    cpp.append('        const uint64_t calls = g_statCalls.exchange(0, std::memory_order_relaxed);')
    cpp.append('        const uint64_t fb = g_statFallbacks.exchange(0, std::memory_order_relaxed);')
    cpp.append('        const uint64_t cycs = g_statCycles.exchange(0, std::memory_order_relaxed);')
    cpp.append('        std::fprintf(stderr, "[pcsx2-gs] vu1-neon: fields=%llu calls=%llu fallbacks=%llu vcyc=%llu\\n",')
    cpp.append('                     static_cast<unsigned long long>(fields),')
    cpp.append('                     static_cast<unsigned long long>(calls),')
    cpp.append('                     static_cast<unsigned long long>(fb),')
    cpp.append('                     static_cast<unsigned long long>(cycs));')
    cpp.append('        std::fflush(stderr);')
    cpp.append('    }')
    cpp.append('')
    cpp.append('    const char *GetVu1NeonStatus()')
    cpp.append('    {')
    cpp.append('        return g_status;')
    cpp.append('    }')
    cpp.append('} // namespace pcsx2gs')
    cpp.append('')

    with open(out_cpp, "w") as f:
        f.write("\n".join(cpp))

    print(f"Generated static-scheduled {out_h} and {out_cpp}")


if __name__ == "__main__":
    main()
